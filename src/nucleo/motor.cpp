//
//  motor.cpp — captura maestra, transporte AV/C y orquestación de la división
//
#include "nucleo/motor.h"
#include "nucleo/vista_previa.h"

#include "AVCVideoServices.h"

#include <algorithm>
#include <cerrno>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <ctime>
#include <fcntl.h>
#include <sys/stat.h>
#include <sys/types.h>
#include <unistd.h>

using namespace AVS;

namespace tp {
namespace {

// AV/C: opcodes y operandos para la subunidad Tape Recorder/Player
static const UInt8 kOpPlay       = 0xC3;
static const UInt8 kOpWind       = 0xC4;
static const UInt8 kOpPlayFwd    = 0x75;
static const UInt8 kOpPlayRev    = 0x65;
static const UInt8 kOpStop       = 0x60;
static const UInt8 kOpPlayPause  = 0x7D;
static const UInt8 kOpWindPause  = 0x62;
static const UInt8 kOpFastFwd    = 0x75;
static const UInt8 kOpRewind     = 0x65;

enum FmtDetectado { FMT_DESCONOCIDO = 0, FMT_DV = 1, FMT_HDV = 2 };

static void frameworkLogNulo(char * /*s*/) {}

struct SenalesDispositivo
{
    std::atomic<bool> *parar = nullptr;
    std::atomic<bool> *ido = nullptr;
};

// ---------------------------------------------------------------------------
// Utilidades de dispositivo
// ---------------------------------------------------------------------------
static void esperarDispositivos(AVCDeviceController *controller, int timeoutMs)
{
    const int stepMs = 100;
    int waited = 0;
    while (waited < timeoutMs)
    {
        if (CFArrayGetCount(controller->avcDeviceArray) > 0) break;
        usleep(stepMs * 1000);
        waited += stepMs;
    }
    usleep(400 * 1000);
}

static AVCDevice *seleccionarDispositivo(AVCDeviceController *controller, uint64_t wantGuid)
{
    CFIndex count = CFArrayGetCount(controller->avcDeviceArray);
    if (wantGuid != 0)
        return controller->findDeviceByGuid((UInt64)wantGuid);

    AVCDevice *first = nullptr;
    for (CFIndex i = 0; i < count; i++)
    {
        AVCDevice *d = (AVCDevice *)CFArrayGetValueAtIndex(controller->avcDeviceArray, i);
        if (!first) first = d;
        if (d->hasTapeSubunit || d->isDVDevice || d->isMPEGDevice)
            return d;
    }
    return first;
}

static const char *nombreFormatoCapacidad(AVCDevice *d)
{
    if (d->isMPEGDevice) return "HDV / MPEG-TS";
    if (d->isDVDevice)   return "DV";
    return "desconocido";
}

static FmtDetectado leerFormatoPlug(AVCDevice *dev, UInt8 plug, UInt8 *outDvMode = nullptr)
{
    if (outDvMode) *outDvMode = 0xFF;
    UInt8 cmd[8]  = { kAVCStatusInquiryCommand, kAVCUnitAddress,
                      kAVCOutputPlugSignalFormatOpcode, plug, 0xFF, 0xFF, 0xFF, 0xFF };
    UInt8 resp[8] = { 0 };
    UInt32 rlen   = sizeof(resp);
    if (dev->AVCCommand(cmd, sizeof(cmd), resp, &rlen) != kIOReturnSuccess)
        return FMT_DESCONOCIDO;
    if (resp[0] != kAVCImplementedStatus || rlen < 8)
        return FMT_DESCONOCIDO;
    UInt32 fmt = ((UInt32)resp[4] << 24) | ((UInt32)resp[5] << 16) |
                 ((UInt32)resp[6] << 8)  |  (UInt32)resp[7];
    if ((fmt & 0xFF000000) == kAVCPlugSignalFormatMPEGTS) return FMT_HDV;
    if ((fmt & 0xFF000000) == kAVCPlugSignalFormatNTSCDV)
    {
        if (outDvMode) *outDvMode = (UInt8)((fmt & 0x00FF0000) >> 16);
        return FMT_DV;
    }
    return FMT_DESCONOCIDO;
}

static FmtDetectado detectarFormato(AVCDevice *dev)
{
    FmtDetectado f = leerFormatoPlug(dev, 0);
    if (f != FMT_DESCONOCIDO) return f;
    if (dev->isMPEGDevice) return FMT_HDV;
    if (dev->isDVDevice)   return FMT_DV;
    return FMT_DESCONOCIDO;
}

static bool enviarAvc(AVCDevice *dev, UInt8 opcode, UInt8 operando, std::string *detalle)
{
    UInt8 cmd[4]  = { kAVCControlCommand, IOAVCAddress(kAVCTapeRecorder, 0), opcode, operando };
    UInt8 resp[8] = { 0 };
    UInt32 rlen  = sizeof(resp);
    IOReturn r = dev->AVCCommand(cmd, sizeof(cmd), resp, &rlen);
    UInt8 response = rlen > 0 ? resp[0] : 0xFF;
    if (r != kIOReturnSuccess || response != kAVCAcceptedStatus)
    {
        char b[160];
        snprintf(b, sizeof(b), "IOReturn 0x%08X, respuesta AV/C 0x%02X", (unsigned)r, response);
        if (detalle) *detalle = b;
        return false;
    }
    return true;
}

static bool leerTimecodeTexto(AVCDevice *dev, std::string *out)
{
    UInt8 cmd[8]  = { kAVCStatusInquiryCommand, IOAVCAddress(kAVCTapeRecorder, 0),
                      0x51, 0x71, 0xFF, 0xFF, 0xFF, 0xFF };
    UInt8 resp[8] = { 0 };
    UInt32 rlen = sizeof(resp);
    if (dev->AVCCommand(cmd, sizeof(cmd), resp, &rlen) == kIOReturnSuccess &&
        resp[0] == kAVCImplementedStatus)
    {
        auto bcd = [](unsigned v) { return ((v >> 4) * 10) + (v & 0x0F); };
        char b[32];
        snprintf(b, sizeof(b), "%02u:%02u:%02u.%02u",
                 bcd(resp[7]), bcd(resp[6]), bcd(resp[5]), bcd(resp[4]));
        *out = b;
        return true;
    }
    return false;
}

static std::string leerEstadoTransporte(AVCDevice *dev)
{
    UInt8 cmd[4]  = { kAVCStatusInquiryCommand, IOAVCAddress(kAVCTapeRecorder, 0), 0xD0, 0x7F };
    UInt8 resp[8] = { 0 };
    UInt32 rlen = sizeof(resp);
    if (dev->AVCCommand(cmd, sizeof(cmd), resp, &rlen) != kIOReturnSuccess || rlen < 4)
        return "no reportado";
    if (resp[0] != kAVCImplementedStatus && resp[0] != kAVCInTransitionStatus)
        return "no reportado";
    UInt8 modo = resp[2];
    UInt8 sub  = resp[3];
    std::string s;
    switch (modo)
    {
        case 0xC1: s = "Cargando"; break;
        case 0xC2: s = "Grabando"; break;
        case 0xC3: s = "Reproduciendo"; break;
        case 0xC4: s = "Bobinando"; break;
        default:   s = "Detenida"; break;
    }
    if (modo == 0xC4)
    {
        if (sub == kOpRewind) s += " (rebobinando)";
        else if (sub == kOpFastFwd) s += " (adelantando)";
        else if (sub == kOpStop) s += " (detenida)";
    }
    if (resp[0] == kAVCInTransitionStatus) s += " (en transición)";
    return s;
}

static std::string guidHex(uint64_t guid)
{
    char b[32];
    snprintf(b, sizeof(b), "0x%016llX", (unsigned long long)guid);
    return b;
}

static IOReturn DeviceMessageProcMotor(AVCDevice * /*dev*/, natural_t messageType,
                                        void * /*arg*/, void *refcon)
{
    switch (messageType)
    {
        case kIOMessageServiceIsTerminated:
        case kIOMessageServiceIsRequestingClose:
            if (refcon)
            {
                SenalesDispositivo *s = static_cast<SenalesDispositivo *>(refcon);
                if (s->ido) s->ido->store(true);
                if (s->parar) s->parar->store(true);
            }
            break;
        default:
            break;
    }
    return kIOReturnSuccess;
}

static double nowMono()
{
    struct timespec ts;
    clock_gettime(CLOCK_MONOTONIC, &ts);
    return (double)ts.tv_sec + (double)ts.tv_nsec / 1e9;
}

// ---------------------------------------------------------------------------
// Datos de una sesión de captura (callbacks de AVCVideoServices)
// ---------------------------------------------------------------------------
struct SesionDatos
{
    FILE *out = nullptr;
    VistaPrevia *vista = nullptr;
    bool isHdv = false;
    std::atomic<bool> *parar = nullptr;

    std::atomic<unsigned long long> bytes{0};
    std::atomic<unsigned long long> frames{0};
    std::atomic<unsigned long long> dropped{0};
    std::atomic<unsigned long long> wrongMode{0};
    std::atomic<unsigned int> firstWrongMode{0x100};
    std::atomic<size_t> ultimoFrameLen{0};
    std::atomic<bool> noData{false};
    bool writeError = false;

    tapecap::HdvTsParser hdvParser;
    mutable std::mutex metaMutex;
    tapecap::TapeMeta latestMeta;
    bool haveLatestMeta = false;
    tapecap::HdvStats hdvStats;
    bool haveHdvStats = false;

    void publicarMeta(const tapecap::TapeMeta &m)
    {
        std::lock_guard<std::mutex> lk(metaMutex);
        latestMeta = m;
        haveLatestMeta = true;
    }
    void publicarStats(const tapecap::HdvStats &s)
    {
        std::lock_guard<std::mutex> lk(metaMutex);
        hdvStats = s;
        haveHdvStats = true;
    }
};

static IOReturn cbNoData(void *refcon)
{
    SesionDatos *st = static_cast<SesionDatos *>(refcon);
    if (st) st->noData.store(true);
    return kIOReturnSuccess;
}

static IOReturn cbMpeg(UInt32 tsPacketCount, UInt32 **ppBuf, void *refcon)
{
    SesionDatos *st = static_cast<SesionDatos *>(refcon);
    for (UInt32 i = 0; i < tsPacketCount; i++)
    {
        size_t n = fwrite(ppBuf[i], 1, kMPEG2TSPacketSize, st->out);
        if (n != (size_t)kMPEG2TSPacketSize)
        {
            st->writeError = true;
            if (st->parar) st->parar->store(true);
            return kIOReturnError;
        }
        st->bytes.fetch_add(kMPEG2TSPacketSize);
        const unsigned char *pkt = reinterpret_cast<const unsigned char *>(ppBuf[i]);
        st->hdvParser.Feed(pkt);
        if (st->vista) st->vista->empujar(pkt, kMPEG2TSPacketSize);
    }
    st->frames.fetch_add(tsPacketCount);

    tapecap::TapeMeta m;
    if (st->hdvParser.Latest(&m)) st->publicarMeta(m);
    st->publicarStats(st->hdvParser.Stats());
    return kIOReturnSuccess;
}

static IOReturn cbDv(DVFrameReceiveMessage msg, DVReceiveFrame *pFrame, void *refcon)
{
    SesionDatos *st = static_cast<SesionDatos *>(refcon);

    if (msg == kDVFrameDropped)
    {
        st->dropped.fetch_add(1);
        return kIOReturnSuccess;
    }
    if (msg == kDVFrameWrongMode)
    {
        st->wrongMode.fetch_add(1);
        if (pFrame)
        {
            unsigned int esperado = 0x100;
            st->firstWrongMode.compare_exchange_strong(esperado, pFrame->frameMode);
        }
        return kIOReturnSuccess;
    }

    if (pFrame && pFrame->pFrameData && pFrame->frameLen)
    {
        size_t n = fwrite(pFrame->pFrameData, 1, pFrame->frameLen, st->out);
        if (n != pFrame->frameLen)
        {
            st->writeError = true;
            if (st->parar) st->parar->store(true);
            return kIOReturnError;
        }
        st->bytes.fetch_add(pFrame->frameLen);
        st->frames.fetch_add(1);
        st->ultimoFrameLen.store(pFrame->frameLen);
        if (msg == kDVFrameCorrupted) st->dropped.fetch_add(1);
        if (st->vista) st->vista->empujar(pFrame->pFrameData, pFrame->frameLen);

        tapecap::TapeMeta m;
        if (tapecap::DvParseFrame(pFrame->pFrameData, pFrame->frameLen, &m))
            st->publicarMeta(m);

        pFrame->pDVReceiver->releaseFrame(pFrame);
    }
    return kIOReturnSuccess;
}

} // namespace

// ---------------------------------------------------------------------------
// Motor
// ---------------------------------------------------------------------------
Motor::Motor() {}
Motor::~Motor()
{
    pedir_parar_.store(true);
    if (hilo_.joinable()) hilo_.join();
}

void Motor::log(const std::string &linea)
{
    time_t t = time(nullptr);
    struct tm tmv;
    localtime_r(&t, &tmv);
    char h[16];
    snprintf(h, sizeof(h), "%02d:%02d:%02d", tmv.tm_hour, tmv.tm_min, tmv.tm_sec);
    std::lock_guard<std::mutex> lk(estado_mtx_);
    estado_.registro += "[";
    estado_.registro += h;
    estado_.registro += "] ";
    estado_.registro += linea;
    estado_.registro += "\n";
}

void Motor::actualizar(const std::function<void(EstadoMotor &)> &fn)
{
    std::lock_guard<std::mutex> lk(estado_mtx_);
    fn(estado_);
}

EstadoMotor Motor::estado() const
{
    std::lock_guard<std::mutex> lk(estado_mtx_);
    return estado_;
}

void Motor::set_callback_vista(std::function<void(const unsigned char *, size_t)> cb)
{
    std::lock_guard<std::mutex> lk(cb_mtx_);
    cb_vista_ = cb;
}

void Motor::detener_captura() { pedir_parar_.store(true); }
void Motor::pausar() { if (ocupado_.load()) orden_.store(1); }
void Motor::reanudar() { if (ocupado_.load()) orden_.store(2); }

std::vector<InfoDispositivo> Motor::listar_dispositivos()
{
    std::vector<InfoDispositivo> out;
    std::lock_guard<std::mutex> hw(hw_mtx_);
    AVCDeviceController *controller = nullptr;
    if (CreateAVCDeviceController(&controller, nullptr, nullptr) != kIOReturnSuccess || !controller)
        return out;
    esperarDispositivos(controller, 2500);
    CFIndex count = CFArrayGetCount(controller->avcDeviceArray);
    for (CFIndex i = 0; i < count; i++)
    {
        AVCDevice *d = (AVCDevice *)CFArrayGetValueAtIndex(controller->avcDeviceArray, i);
        InfoDispositivo info;
        info.guid = (uint64_t)d->guid;
        info.nombre = d->deviceName[0] ? d->deviceName : "Desconocido";
        info.fabricante = d->vendorName[0] ? d->vendorName : "?";
        info.formato_capacidad = nombreFormatoCapacidad(d);
        info.subunidad_cinta = d->hasTapeSubunit;
        info.conectada = d->isAttached;
        info.soporta_fcp = d->supportsFCP;
        info.plugs_entrada = (unsigned)d->numInputPlugs;
        info.plugs_salida = (unsigned)d->numOutputPlugs;
        out.push_back(info);
    }
    DestroyAVCDeviceController(controller);
    return out;
}

bool Motor::consultar_dispositivo(uint64_t guid, InfoDispositivo *out, std::string *error)
{
    if (!out) return false;
    std::lock_guard<std::mutex> hw(hw_mtx_);
    if (ocupado_.load())
    {
        if (error) *error = "Hay una captura o un proceso en curso.";
        return false;
    }

    AVCDeviceController *controller = nullptr;
    if (CreateAVCDeviceController(&controller, nullptr, nullptr) != kIOReturnSuccess || !controller)
    {
        if (error) *error = "No se pudo crear el controlador de dispositivos AVC.";
        return false;
    }
    esperarDispositivos(controller, 2500);

    AVCDevice *dev = seleccionarDispositivo(controller, guid);
    if (!dev)
    {
        DestroyAVCDeviceController(controller);
        if (error) *error = "No se encontró ninguna cámara/grabadora por FireWire.";
        return false;
    }

    out->guid = (uint64_t)dev->guid;
    out->nombre = dev->deviceName[0] ? dev->deviceName : "Desconocido";
    out->fabricante = dev->vendorName[0] ? dev->vendorName : "?";
    out->formato_capacidad = nombreFormatoCapacidad(dev);
    out->subunidad_cinta = dev->hasTapeSubunit;
    out->conectada = dev->isAttached;
    out->soporta_fcp = dev->supportsFCP;
    out->plugs_entrada = (unsigned)dev->numInputPlugs;
    out->plugs_salida = (unsigned)dev->numOutputPlugs;
    out->info_ok = false;
    out->formato_actual = FORMATO_AUTO;
    out->timecode = "--:--:--:--";
    out->estado_transporte = "no reportado";
    out->detalle.clear();

    dev->discoverAVCDeviceCapabilities();

    if (dev->openDevice(DeviceMessageProcMotor, nullptr) == kIOReturnSuccess)
    {
        UInt8 dvMode = 0xFF;
        FmtDetectado op = leerFormatoPlug(dev, 0, &dvMode);
        if (op == FMT_HDV) out->formato_actual = FORMATO_HDV;
        else if (op == FMT_DV) out->formato_actual = FORMATO_DV;
        else if (dev->isMPEGDevice) out->formato_actual = FORMATO_HDV;
        else if (dev->isDVDevice) out->formato_actual = FORMATO_DV;

        std::string tc;
        if (leerTimecodeTexto(dev, &tc)) out->timecode = tc;
        out->estado_transporte = leerEstadoTransporte(dev);
        out->info_ok = true;
        dev->closeDevice();
    }
    else
    {
        out->detalle = "No se pudo abrir la cámara (¿otro programa la está usando?).";
    }

    DestroyAVCDeviceController(controller);
    return true;
}

bool Motor::comando_transporte(const std::string &comando, uint64_t guid, std::string *error)
{
    std::lock_guard<std::mutex> hw(hw_mtx_);
    if (ocupado_.load())
    {
        if (error) *error = "Detén la captura antes de usar el transporte.";
        return false;
    }

    std::string cmd = comando;
    for (size_t i = 0; i < cmd.size(); i++)
        if (cmd[i] >= 'A' && cmd[i] <= 'Z') cmd[i] = (char)(cmd[i] - 'A' + 'a');

    AVCDeviceController *controller = nullptr;
    if (CreateAVCDeviceController(&controller, nullptr, nullptr) != kIOReturnSuccess || !controller)
    {
        if (error) *error = "No se pudo crear el controlador de dispositivos AVC.";
        return false;
    }
    esperarDispositivos(controller, 2500);

    AVCDevice *dev = seleccionarDispositivo(controller, guid);
    if (!dev)
    {
        DestroyAVCDeviceController(controller);
        if (error) *error = "No se encontró ninguna cámara/grabadora por FireWire.";
        return false;
    }

    if (dev->openDevice(DeviceMessageProcMotor, nullptr) != kIOReturnSuccess)
    {
        DestroyAVCDeviceController(controller);
        if (error) *error = "No se pudo abrir la cámara (¿otro programa la está usando?).";
        return false;
    }

    bool ok = false;
    std::string detalle;
    if (cmd == "play" || cmd == "reproducir")
        ok = enviarAvc(dev, kOpPlay, kOpPlayFwd, &detalle);
    else if (cmd == "atras" || cmd == "reversa" || cmd == "reverse")
        ok = enviarAvc(dev, kOpPlay, kOpPlayRev, &detalle);
    else if (cmd == "stop" || cmd == "parar" || cmd == "detener")
        ok = enviarAvc(dev, kOpWind, kOpStop, &detalle);
    else if (cmd == "pausa" || cmd == "pause")
    {
        ok = enviarAvc(dev, kOpPlay, kOpPlayPause, &detalle);
        if (!ok)
        {
            std::string det2;
            ok = enviarAvc(dev, kOpWind, kOpWindPause, &det2);
            if (ok) detalle.clear();
            else detalle = "PLAY pausa: " + detalle + " | WIND pausa: " + det2;
        }
    }
    else if (cmd == "rebobinar" || cmd == "rew" || cmd == "rewind")
        ok = enviarAvc(dev, kOpWind, kOpRewind, &detalle);
    else if (cmd == "adelantar" || cmd == "ff" || cmd == "fastforward")
        ok = enviarAvc(dev, kOpWind, kOpFastFwd, &detalle);
    else
    {
        detalle = "Comando de transporte desconocido: " + comando;
        ok = false;
    }

    dev->closeDevice();
    DestroyAVCDeviceController(controller);

    if (!ok && error) *error = detalle;
    return ok;
}

bool Motor::iniciar_captura(const OpcionesMotor &op, std::string *error)
{
    if (op.destino.empty())
    {
        if (error) *error = "Selecciona primero una carpeta de destino.";
        return false;
    }
    bool esperado = false;
    if (!ocupado_.compare_exchange_strong(esperado, true))
    {
        if (error) *error = "Ya hay una captura o un proceso en curso.";
        return false;
    }
    pedir_parar_.store(false);
    dispositivo_gone_.store(false);
    orden_.store(0);
    if (hilo_.joinable()) hilo_.join();

    hilo_ = std::thread([this, op]()
    {
        std::string e;
        this->ejecutar_captura(op, &e);
        this->ocupado_.store(false);
    });
    return true;
}

bool Motor::ejecutar_captura(const OpcionesMotor &op, std::string *errorSalida)
{
    {
        std::lock_guard<std::mutex> lk(estado_mtx_);
        EstadoMotor e;
        e.fase = "capturando";
        e.capturando = true;
        e.etiqueta = op.etiqueta;
        estado_ = e;
    }
    log("Buscando cámara FireWire…");

    AVCDeviceController *controller = nullptr;
    AVCDevice *dev = nullptr;
    AVCDeviceStream *stream = nullptr;
    bool abierto = false;
    FILE *out = nullptr;
    VistaPrevia vista;
    bool vistaActiva = false;
    std::string part;
    SesionDatos sesion;
    SenalesDispositivo senales;
    senales.parar = &pedir_parar_;
    senales.ido = &dispositivo_gone_;

    auto fallar = [&](const std::string &msg) -> bool
    {
        if (out) { fclose(out); out = nullptr; }
        if (stream && dev) { dev->DestroyAVCDeviceStream(stream); stream = nullptr; }
        if (abierto && dev) { dev->closeDevice(); abierto = false; }
        if (controller) { DestroyAVCDeviceController(controller); controller = nullptr; }
        vista.detener();
        if (!part.empty() && sesion.bytes.load() == 0) remove(part.c_str());
        {
            std::lock_guard<std::mutex> lk(estado_mtx_);
            estado_.fase = "error";
            estado_.capturando = false;
            estado_.procesando = false;
            estado_.terminado = true;
            estado_.con_error = true;
            estado_.mensaje = msg;
        }
        log("ERROR: " + msg);
        if (errorSalida) *errorSalida = msg;
        return false;
    };

    std::unique_lock<std::mutex> hwLock(hw_mtx_);

    if (CreateAVCDeviceController(&controller, nullptr, nullptr) != kIOReturnSuccess || !controller)
        return fallar("No se pudo crear el controlador de dispositivos AVC (¿driver FireWire ausente?).");
    esperarDispositivos(controller, 3000);

    dev = seleccionarDispositivo(controller, op.guid);
    if (!dev)
        return fallar("No se encontró ninguna cámara/grabadora DV/HDV por FireWire.");

    dev->discoverAVCDeviceCapabilities();
    if (dev->openDevice(DeviceMessageProcMotor, &senales) != kIOReturnSuccess)
        return fallar("No se pudo abrir la cámara. ¿Otro programa la está usando?");
    abierto = true;

    const std::string deviceLabel = dev->deviceName[0] ? dev->deviceName : "Desconocido";
    const std::string guidStr = guidHex((uint64_t)dev->guid);
    log("Cámara: " + deviceLabel + " (" + guidStr + ")");

    // Formato: auto (oPCR), con arranque breve de reproducción si aún no se reporta.
    Formato formato = op.formato;
    bool playStarted = false;
    if (formato == FORMATO_AUTO)
    {
        FmtDetectado det = detectarFormato(dev);
        if (det == FMT_DESCONOCIDO && op.control)
        {
            log("El formato aún no está reportado; se inicia la reproducción para detectarlo…");
            std::string detalle;
            if (enviarAvc(dev, kOpPlay, kOpPlayFwd, &detalle))
            {
                playStarted = true;
                usleep(1500 * 1000);
                det = detectarFormato(dev);
                log("Aviso: si hubo que arrancar la reproducción para detectar el formato, los primeros ~1,5 s pueden no estar en el archivo.");
            }
            else
            {
                log("No se pudo iniciar la reproducción para detectar el formato: " + detalle);
            }
        }
        if (det == FMT_HDV) formato = FORMATO_HDV;
        else if (det == FMT_DV) formato = FORMATO_DV;
        else return fallar("No se pudo detectar el formato. Pon la cámara en modo Play/VTR o elige DV/HDV manualmente.");
    }

    const bool useHdv = (formato == FORMATO_HDV);
    {
        std::lock_guard<std::mutex> lk(estado_mtx_);
        estado_.formato = formato;
        estado_.dispositivo = deviceLabel;
        estado_.guid = guidStr;
    }
    log(std::string("Formato: ") + (useHdv ? "HDV (MPEG-2 TS bruto → .m2t)" : "DV/Digital8 (DIF bruto → .dv)"));

    // Carpeta de la cinta: <destino>/<etiqueta>_<AAAAMMDD-HHMMSS>/
    const std::string etiqueta = op.etiqueta.empty() ? std::string("Cinta") : op.etiqueta;
    const std::string etiquetaSegura = sanitizarEtiqueta(etiqueta);
    const std::string ts = fechaCompactaLocal();
    const std::string base = etiquetaSegura + "_" + ts;
    std::string carpeta = op.destino + "/" + base;
    for (int n = 2; existeDirectorio(carpeta); n++)
        carpeta = op.destino + "/" + base + "_" + std::to_string(n);

    std::string errDir;
    if (!crearDirectorios(carpeta + "/maestro", &errDir) || !crearDirectorios(carpeta + "/escenas", &errDir))
        return fallar("No se pudo crear la carpeta de salida: " + errDir);

    const std::string ext = useHdv ? ".m2t" : ".dv";
    const std::string maestro = carpeta + "/maestro/MAESTRO_" + etiquetaSegura + "_" + ts + ext;
    part = maestro + ".part";

    unsigned long long libreAntes = 0;
    bool hayLibreAntes = libreEnRuta(carpeta, &libreAntes, nullptr);
    if (hayLibreAntes && libreAntes < (unsigned long long)(600ULL * 1024 * 1024))
        log("Aviso: queda poco espacio libre en el destino (" + humanSize(libreAntes) + ").");

    out = fopen(part.c_str(), "wb");
    if (!out)
        return fallar("No se pudo crear el archivo de captura: " + std::string(strerror(errno)));
    static char ioBuffer[4 * 1024 * 1024];
    setvbuf(out, ioBuffer, _IOFBF, sizeof(ioBuffer));
    fcntl(fileno(out), F_SETFD, FD_CLOEXEC);   // que ffmpeg no herede el archivo maestro

    {
        std::lock_guard<std::mutex> lk(estado_mtx_);
        estado_.ruta_maestro = maestro;
        estado_.ruta_maestro_parcial = part;
        estado_.carpeta_cinta = carpeta;
    }

    // Vista previa opcional (nunca bloquea la captura)
    if (op.vista_previa)
    {
        std::function<void(const unsigned char *, size_t)> cb;
        {
            std::lock_guard<std::mutex> lk(cb_mtx_);
            cb = cb_vista_;
        }
        if (cb)
        {
            std::string ferr;
            vistaActiva = vista.iniciar(op.ruta_ffmpeg, useHdv, cb, &ferr);
            if (vistaActiva) log("Vista previa activa (640×360, proceso ffmpeg aparte).");
            else              log("Vista previa no disponible: " + ferr);
        }
        else
        {
            log("Vista previa no configurada; se captura sin vista previa.");
        }
    }
    {
        std::lock_guard<std::mutex> lk(estado_mtx_);
        estado_.preview_activa = vistaActiva;
    }

    sesion.out = out;
    sesion.vista = vistaActiva ? &vista : nullptr;
    sesion.isHdv = useHdv;
    sesion.parar = &pedir_parar_;

    StringLogger logger(frameworkLogNulo);
    const int eotMs = op.eot_timeout_ms;
    if (useHdv)
    {
        stream = dev->CreateMPEGReceiverForDevicePlug(0, cbMpeg, &sesion, nullptr, &sesion, &logger);
        if (stream && stream->pMPEGReceiver && eotMs > 0)
            stream->pMPEGReceiver->registerNoDataNotificationCallback(cbNoData, &sesion, (UInt32)eotMs);
    }
    else
    {
        UInt8 dvMode = dev->dvMode;
        UInt8 opDvMode = 0xFF;
        if (leerFormatoPlug(dev, 0, &opDvMode) == FMT_DV && opDvMode != 0xFF)
            dvMode = opDvMode;
        if (dvMode == 0xFF) dvMode = kDVModeSD_525_60;
        stream = dev->CreateDVReceiverForDevicePlug(0, cbDv, &sesion, nullptr, &sesion, &logger,
                                                    kCyclesPerDVReceiveSegment * 2,
                                                    kNumDVReceiveSegments, dvMode);
        if (stream && stream->pDVReceiver && eotMs > 0)
            stream->pDVReceiver->registerNoDataNotificationCallback(cbNoData, &sesion, (UInt32)eotMs);
    }
    if (!stream)
        return fallar("No se pudo crear el flujo de recepción en el plug de salida 0.");

    if (op.control && !playStarted)
    {
        std::string detalle;
        if (!enviarAvc(dev, kOpPlay, kOpPlayFwd, &detalle))
            log("Aviso: la cámara no aceptó PLAY (" + detalle + "). Puedes pulsar PLAY en la cámara.");
    }

    if (dev->StartAVCDeviceStream(stream) != kIOReturnSuccess)
    {
        if (op.control) { std::string d; enviarAvc(dev, kOpWind, kOpStop, &d); }
        return fallar("No se pudo iniciar la recepción isócrona.");
    }

    hwLock.unlock();

    log("Capturando… pulsa «Detener» para terminar la cinta.");

    const double inicioMono = nowMono();
    const std::string inicioIso = fechaIsoLocal();
    bool pausado = false;
    bool anunciadoStreams = false, anunciadoVideo = false;
    double ultimaActualizacion = -1.0;
    double ultimoAviso = inicioMono;
    std::string motivo = "detenida por el usuario";

    while (true)
    {
        usleep(50 * 1000);
        const double ahora = nowMono();
        const double transcurrido = ahora - inicioMono;

        if (pedir_parar_.load())
        {
            motivo = sesion.writeError ? "error de escritura"
                   : (dispositivo_gone_.load() ? "dispositivo desconectado" : "detenida por el usuario");
            break;
        }
        if (sesion.noData.load())
        {
            motivo = "sin datos (fin de cinta)";
            break;
        }
        if (op.duracion_max_s > 0 && transcurrido >= (double)op.duracion_max_s)
        {
            motivo = "duración máxima alcanzada";
            break;
        }

        int ord = orden_.exchange(0);
        if (ord == 1)
        {
            std::string detalle;
            if (enviarAvc(dev, kOpPlay, kOpPlayPause, &detalle))
            {
                pausado = true;
                log("Cinta en pausa (la captura continúa; la reanudación puede marcar un salto de timecode).");
            }
            else
            {
                std::string det2;
                if (enviarAvc(dev, kOpWind, kOpWindPause, &det2)) { pausado = true; log("Cinta en pausa."); }
                else log("La cámara no aceptó la pausa (" + detalle + ").");
            }
        }
        else if (ord == 2)
        {
            std::string detalle;
            if (enviarAvc(dev, kOpPlay, kOpPlayFwd, &detalle))
            {
                pausado = false;
                log("Reproducción reanudada.");
            }
            else log("La cámara no aceptó reanudar la reproducción (" + detalle + ").");
        }

        if (ahora - ultimaActualizacion >= 0.2)
        {
            ultimaActualizacion = ahora;

            tapecap::TapeMeta meta;
            bool hayMeta = false;
            tapecap::HdvStats hs;
            bool hayStats = false;
            {
                std::lock_guard<std::mutex> lk(sesion.metaMutex);
                hayMeta = sesion.haveLatestMeta;
                if (hayMeta) meta = sesion.latestMeta;
                hayStats = sesion.haveHdvStats;
                if (hayStats) hs = sesion.hdvStats;
            }

            if (hayStats && !anunciadoStreams && hs.haveStreams)
            {
                anunciadoStreams = true;
                std::string linea = "Flujos HDV: video=" + std::string(hs.haveVideo ? "sí" : "no") +
                    " audio=" + std::string(hs.haveAudio ? "sí" : "no") +
                    " AUX-timecode=" + std::string(hs.haveAux ? "sí" : "no");
                log(linea);
            }
            if (hayStats && !anunciadoVideo && hs.haveSeq)
            {
                anunciadoVideo = true;
                char b[128];
                snprintf(b, sizeof(b), "Vídeo HDV: %dx%d @ %.2f fps", hs.width, hs.height, hs.frameRate);
                log(b);
            }

            const uint64_t bytes = sesion.bytes.load();
            const uint64_t frames = sesion.frames.load();
            const uint64_t dropped = sesion.dropped.load();
            const uint64_t wrongMode = sesion.wrongMode.load();
            double fps = 0.0, dur = 0.0;
            int w = 0, h = 0, hat = 0;
            uint64_t pics = 0, cc = 0;
            bool hv = false, ha = false, hx = false;
            if (useHdv)
            {
                if (hayStats)
                {
                    pics = hs.pictures; fps = hs.frameRate; w = hs.width; h = hs.height;
                    hv = hs.haveVideo; ha = hs.haveAudio; hx = hs.haveAux; hat = hs.audioStreamType;
                    cc = hs.ccErrors;
                    if (hs.haveSeq && hs.frameRate > 0) dur = (double)hs.pictures / hs.frameRate;
                }
            }
            else
            {
                const size_t fl = sesion.ultimoFrameLen.load();
                const bool pal = (fl == 144000);
                fps = pal ? 25.0 : (30000.0 / 1001.0);
                dur = (double)frames / fps;
                w = 720; h = pal ? 576 : 480;
            }

            unsigned long long libre = 0;
            const bool hayLibre = libreEnRuta(carpeta, &libre, nullptr);
            if (hayLibre && libre < (unsigned long long)(256ULL * 1024 * 1024))
            {
                motivo = "espacio en disco insuficiente";
                log("Aviso: queda menos de 256 MB libres; se detiene la captura de forma segura.");
                break;
            }

            actualizar([&](EstadoMotor &e)
            {
                e.bytes = bytes;
                e.frames = frames;
                e.pictures = pics;
                e.dropped = dropped;
                e.wrong_mode = wrongMode;
                e.cc_errors = cc;
                e.duracion_s = dur;
                e.velocidad_mb_s = transcurrido > 0.2 ? (double)bytes / transcurrido / 1e6 : 0.0;
                e.pausado = pausado;
                e.preview_activa = vistaActiva;
                e.preview_dropped = vista.descartados();
                e.fps = fps; e.ancho = w; e.alto = h;
                e.hdv_video = hv; e.hdv_audio = ha; e.hdv_aux = hx; e.hdv_audio_type = hat;
                if (hayMeta)
                {
                    e.timecode = metaTimecode(meta);
                    e.fecha_hora = metaFecha(meta);
                }
                if (hayLibre) { e.libre_bytes = libre; e.libre_ok = true; }
            });
        }
    }

    // Cierre ordenado
    dev->StopAVCDeviceStream(stream);
    if (op.control) { std::string d; enviarAvc(dev, kOpWind, kOpStop, &d); }
    dev->DestroyAVCDeviceStream(stream);
    stream = nullptr;
    dev->closeDevice();
    abierto = false;
    DestroyAVCDeviceController(controller);
    controller = nullptr;

    fflush(out);
    fsync(fileno(out));
    fclose(out);
    out = nullptr;
    vista.detener();
    actualizar([](EstadoMotor &e) { e.preview_activa = false; });

    const uint64_t bytes = sesion.bytes.load();
    const uint64_t frames = sesion.frames.load();
    const uint64_t dropped = sesion.dropped.load();
    const uint64_t wrongMode = sesion.wrongMode.load();

    tapecap::HdvStats hsFinal;
    bool hayHsFinal = false;
    {
        std::lock_guard<std::mutex> lk(sesion.metaMutex);
        hayHsFinal = sesion.haveHdvStats;
        if (hayHsFinal) hsFinal = sesion.hdvStats;
    }

    if (bytes == 0)
    {
        remove(part.c_str());
        return fallar(std::string("No se recibieron datos (") + motivo + "). No se creó ningún archivo.");
    }
    if (sesion.writeError)
    {
        {
            std::lock_guard<std::mutex> lk(estado_mtx_);
            estado_.fase = "error"; estado_.capturando = false; estado_.procesando = false;
            estado_.terminado = true; estado_.con_error = true;
            estado_.mensaje = "Error de escritura durante la captura. Se conserva el archivo temporal: " + part;
        }
        log("ERROR: fallo de escritura; se conserva " + part);
        if (errorSalida) *errorSalida = "Error de escritura durante la captura";
        return false;
    }

    if (rename(part.c_str(), maestro.c_str()) != 0)
        return fallar("No se pudo renombrar el archivo temporal: " + std::string(strerror(errno)));

    unsigned long long libreDespues = 0;
    bool hayLibreDespues = libreEnRuta(carpeta, &libreDespues, nullptr);

    log("Captura terminada: " + humanSize(bytes) + " (" + std::to_string(bytes) + " bytes).");

    {
        std::lock_guard<std::mutex> lk(estado_mtx_);
        estado_.fase = "procesando";
        estado_.capturando = false;
        estado_.procesando = true;
        estado_.pausado = false;
        estado_.motivo_parada = motivo;
        estado_.bytes = bytes;
        estado_.ruta_maestro = maestro;
        estado_.ruta_maestro_parcial.clear();
        estado_.carpeta_cinta = carpeta;
        if (hayLibreDespues) { estado_.libre_bytes = libreDespues; estado_.libre_ok = true; }
    }
    log("Dividiendo en escenas sin recodificar (DV por fotograma / HDV por GOP)…");

    DatosCaptura dc;
    dc.etiqueta = etiqueta;
    dc.dispositivo = deviceLabel;
    dc.guid = guidStr;
    dc.inicio = inicioIso;
    dc.fin = fechaIsoLocal();
    dc.motivo_parada = motivo;
    dc.bytes_escritos = bytes;
    dc.dv_corruptos = dropped;
    dc.dv_modo_incorrecto = wrongMode;
    dc.hdv_cc_errores = useHdv && hayHsFinal ? hsFinal.ccErrors : 0;
    dc.libre_antes = hayLibreAntes ? (uint64_t)libreAntes : 0;
    dc.tiene_libre_antes = hayLibreAntes;
    dc.libre_despues = hayLibreDespues ? (uint64_t)libreDespues : 0;
    dc.tiene_libre_despues = hayLibreDespues;
    dc.es_redivision = false;

    ResultadoDivision res;
    if (!procesar_maestro(maestro, formato, carpeta, op.division, dc, &res))
    {
        const std::string msg = "La captura se guardó, pero falló la división en escenas: " + res.error;
        {
            std::lock_guard<std::mutex> lk(estado_mtx_);
            estado_.fase = "error"; estado_.procesando = false; estado_.terminado = true;
            estado_.con_error = true; estado_.mensaje = msg;
        }
        log("ERROR: " + msg);
        if (errorSalida) *errorSalida = msg;
        return false;
    }

    {
        std::lock_guard<std::mutex> lk(estado_mtx_);
        estado_.fase = "terminado";
        estado_.capturando = false;
        estado_.procesando = false;
        estado_.terminado = true;
        estado_.con_error = false;
        estado_.mensaje = res.resumen;
        estado_.resumen = res.resumen;
        estado_.ruta_maestro = maestro;
        estado_.carpeta_cinta = carpeta;
        estado_.ruta_informe_txt = res.ruta_informe_txt;
        estado_.ruta_informe_json = res.ruta_informe_json;
        estado_.ruta_manifiesto = res.ruta_manifiesto;
        estado_.formato = res.maestro.formato;
        estado_.bytes = res.maestro.bytes;
        estado_.duracion_s = res.maestro.duracion_s;
        estado_.escenas = res.escenas;
        estado_.preview_activa = false;
    }
    log(res.resumen);
    for (size_t i = 0; i < res.avisos.size(); i++) log("Aviso: " + res.avisos[i]);
    return true;
}

bool Motor::iniciar_redivision(const std::string &ruta_maestro, Formato formato,
                                 const std::string &carpeta_cinta,
                                 const OpcionesDivision &division, std::string *error)
{
    if (!existeArchivo(ruta_maestro))
    {
        if (error) *error = "El maestro no existe: " + ruta_maestro;
        return false;
    }
    bool esperado = false;
    if (!ocupado_.compare_exchange_strong(esperado, true))
    {
        if (error) *error = "Ya hay una captura o un proceso en curso.";
        return false;
    }
    if (hilo_.joinable()) hilo_.join();

    DatosCaptura cap;
    DatosMaestro md;
    leerCapturaTxt(carpeta_cinta, &cap, &md);
    if (cap.etiqueta.empty()) cap.etiqueta = sanitizarEtiqueta(basenameDe(carpeta_cinta));
    cap.es_redivision = true;
    if (cap.motivo_parada.empty()) cap.motivo_parada = "redivisión desde el maestro (sin recaptura)";

    {
        std::lock_guard<std::mutex> lk(estado_mtx_);
        EstadoMotor e;
        e.fase = "procesando";
        e.procesando = true;
        e.etiqueta = cap.etiqueta;
        e.ruta_maestro = ruta_maestro;
        e.carpeta_cinta = carpeta_cinta;
        e.formato = formato;
        estado_ = e;
    }
    log("Redivisión desde el maestro: " + ruta_maestro);
    log("Leyendo el maestro y detectando escenas (sin recapturar)…");

    hilo_ = std::thread([this, ruta_maestro, formato, carpeta_cinta, division, cap]()
    {
        ResultadoDivision res;
        if (!procesar_maestro(ruta_maestro, formato, carpeta_cinta, division, cap, &res))
        {
            const std::string msg = "Falló la redivisión: " + res.error;
            {
                std::lock_guard<std::mutex> lk(estado_mtx_);
                estado_.fase = "error"; estado_.procesando = false; estado_.terminado = true;
                estado_.con_error = true; estado_.mensaje = msg;
            }
            log("ERROR: " + msg);
        }
        else
        {
            {
                std::lock_guard<std::mutex> lk(estado_mtx_);
                estado_.fase = "terminado";
                estado_.procesando = false;
                estado_.terminado = true;
                estado_.con_error = false;
                estado_.mensaje = res.resumen;
                estado_.resumen = res.resumen;
                estado_.ruta_maestro = res.maestro.ruta;
                estado_.carpeta_cinta = carpeta_cinta;
                estado_.ruta_informe_txt = res.ruta_informe_txt;
                estado_.ruta_informe_json = res.ruta_informe_json;
                estado_.ruta_manifiesto = res.ruta_manifiesto;
                estado_.formato = res.maestro.formato;
                estado_.bytes = res.maestro.bytes;
                estado_.duracion_s = res.maestro.duracion_s;
                estado_.escenas = res.escenas;
            }
            log(res.resumen);
            for (size_t i = 0; i < res.avisos.size(); i++) log("Aviso: " + res.avisos[i]);
        }
        this->ocupado_.store(false);
    });
    return true;
}

} // namespace tp
