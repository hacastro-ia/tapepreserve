//
//  motor_linux.cpp — implementación de Motor para Linux (Linux Mint) usando
//  libraw1394 + libiec61883 + libavc1394.
//
//  Equivalencias con la versión macOS (AVCVideoServices de Apple):
//    - AVCDeviceController / AVCDevice  -> libraw1394 + rom1394
//    - DVReceiver                        -> iec61883_dv_fb_* (DIF completo)
//    - MPEG2Receiver                     -> iec61883_mpeg2_recv_* (TS 188 bytes)
//    - AVCDevice::AVCCommand (transporte) -> libavc1394 avc1394_transaction()
//    - Conexión de plug / canal          -> iec61883_cmp_connect / cmp_disconnect
//
//  Igual que en macOS:
//    - el maestro se escribe en .part y se renombra al cerrar correctamente;
//    - los bytes se escriben tal cual (DV: fotogramas DIF; HDV: paquetes TS);
//    - la vista previa va por una cola acotada y no bloquea la captura.
//
#include "nucleo/motor.h"
#include "nucleo/vista_previa.h"

#include <libraw1394/raw1394.h>
#include <libiec61883/iec61883.h>
#include <libavc1394/avc1394.h>
#include <libavc1394/avc1394_vcr.h>
#include <libavc1394/rom1394.h>

#include <algorithm>
#include <atomic>
#include <cerrno>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <ctime>
#include <fcntl.h>
#include <mutex>
#include <sys/select.h>
#include <sys/stat.h>
#include <sys/types.h>
#include <thread>
#include <unistd.h>
#include <vector>

namespace tp {
namespace {

static const uint32_t kCtlVcr = AVC1394_CTYPE_CONTROL |
                                 AVC1394_SUBUNIT_TYPE_TAPE_RECORDER |
                                 AVC1394_SUBUNIT_ID_0;
static const uint32_t kStatVcr = AVC1394_CTYPE_STATUS |
                                  AVC1394_SUBUNIT_TYPE_TAPE_RECORDER |
                                  AVC1394_SUBUNIT_ID_0;

struct NodoFW
{
    int puerto = 0;
    int nodo = 0;
    uint64_t guid = 0;
    std::string nombre;
    std::string fabricante;
    bool tiene_vcr = false;
};

static double nowMono()
{
    struct timespec ts;
    clock_gettime(CLOCK_MONOTONIC, &ts);
    return (double)ts.tv_sec + (double)ts.tv_nsec / 1e9;
}

static std::string guidHex(uint64_t guid)
{
    char b[32];
    snprintf(b, sizeof(b), "0x%016llX", (unsigned long long)guid);
    return b;
}

static raw1394handle_t abrirPuerto(int puerto)
{
    return raw1394_new_handle_on_port(puerto);
}

// Enumera los nodos AV/C del bus local. Si hay nodos con subunidad VCR se
// devuelven solo esos (cámaras/grabadoras); si no, todos los AV/C para que el
// usuario vea al menos el dispositivo.
static std::vector<NodoFW> enumerarNodos(raw1394handle_t handle, int puerto)
{
    std::vector<NodoFW> todos;
    if (!handle) return todos;
    const int n = raw1394_get_nodecount(handle);
    const int local = (int)(raw1394_get_local_id(handle) & 0x3f);

    for (int i = 0; i < n; i++)
    {
        if (i == local) continue;
        rom1394_directory dir;
        memset(&dir, 0, sizeof(dir));
        if (rom1394_get_directory(handle, (nodeid_t)i, &dir) < 0)
        {
            rom1394_free_directory(&dir);
            continue;
        }
        const bool esAvc = (rom1394_get_node_type(&dir) == ROM1394_NODE_TYPE_AVC);
        if (!esAvc)
        {
            rom1394_free_directory(&dir);
            continue;
        }

        NodoFW nodo;
        nodo.puerto = puerto;
        nodo.nodo = i;
        nodo.guid = (uint64_t)rom1394_get_guid(handle, (nodeid_t)i);

        if (dir.label && dir.label[0])
        {
            nodo.nombre = dir.label;
        }
        else
        {
            char b[64];
            snprintf(b, sizeof(b), "Cámara AV/C (modelo 0x%06X)", (unsigned)(dir.model_id & 0xFFFFFF));
            nodo.nombre = b;
        }
        {
            char b[64];
            snprintf(b, sizeof(b), "Fabricante 0x%06X", (unsigned)(dir.vendor_id & 0xFFFFFF));
            nodo.fabricante = b;
        }
        nodo.tiene_vcr = (avc1394_check_subunit_type(handle, (nodeid_t)i, AVC1394_SUBUNIT_TYPE_VCR) > 0);
        rom1394_free_directory(&dir);
        todos.push_back(nodo);
    }

    bool hayVcr = false;
    for (size_t i = 0; i < todos.size(); i++) if (todos[i].tiene_vcr) hayVcr = true;
    if (hayVcr)
    {
        todos.erase(std::remove_if(todos.begin(), todos.end(),
                                    [](const NodoFW &x) { return !x.tiene_vcr; }),
                     todos.end());
    }
    return todos;
}

static int elegirNodo(const std::vector<NodoFW> &nodos, uint64_t guid)
{
    if (guid != 0)
    {
        for (size_t i = 0; i < nodos.size(); i++)
            if (nodos[i].guid == guid) return (int)i;
        return -1;
    }
    return nodos.empty() ? -1 : 0;
}

// Consulta AV/C OUTPUT SIGNAL MODE (opcode 0x78): 0x10/0x90/0x1A/0x9A = HDV.
// Es la misma consulta que usa dvgrab (AVC::isHDV). Algunos modelos pueden
// reportar DV aunque estén en HDV; por eso la interfaz permite forzar el formato.
static bool detectarHdv(raw1394handle_t h, nodeid_t nodo, bool *consultado)
{
    if (consultado) *consultado = false;
    if (!h) return false;
    uint32_t cmd = kStatVcr | AVC1394_VCR_COMMAND_OUTPUT_SIGNAL_MODE | 0xFF;
    quadlet_t resp = avc1394_transaction(h, nodo, cmd, 2);
    if (resp == (quadlet_t)-1 || resp == 0) return false;
    if (consultado) *consultado = true;
    const unsigned op0 = AVC1394_GET_OPERAND0(resp);
    return (op0 == 0x10 || op0 == 0x90 || op0 == 0x1A || op0 == 0x9A);
}

static bool enviarControl(raw1394handle_t h, nodeid_t nodo, uint32_t comando, std::string *detalle)
{
    if (!h)
    {
        if (detalle) *detalle = "sin handle AV/C";
        return false;
    }
    quadlet_t resp = avc1394_transaction(h, nodo, comando, 2);
    if (resp == (quadlet_t)-1 || resp == 0)
    {
        if (detalle) *detalle = "sin respuesta AV/C";
        return false;
    }
    if (AVC1394_MASK_RESPONSE(resp) != AVC1394_RESPONSE_ACCEPTED)
    {
        if (detalle)
        {
            char b[96];
            snprintf(b, sizeof(b), "respuesta AV/C 0x%08X", (unsigned)resp);
            *detalle = b;
        }
        return false;
    }
    return true;
}

static bool enviarPlay(raw1394handle_t h, nodeid_t nodo, std::string *detalle)
{
    return enviarControl(h, nodo,
        kCtlVcr | AVC1394_VCR_COMMAND_PLAY | AVC1394_VCR_OPERAND_PLAY_FORWARD, detalle);
}

static bool enviarStop(raw1394handle_t h, nodeid_t nodo, std::string *detalle)
{
    return enviarControl(h, nodo,
        kCtlVcr | AVC1394_VCR_COMMAND_WIND | AVC1394_VCR_OPERAND_WIND_STOP, detalle);
}

static bool enviarPausa(raw1394handle_t h, nodeid_t nodo, std::string *detalle)
{
    if (enviarControl(h, nodo,
        kCtlVcr | AVC1394_VCR_COMMAND_PLAY | AVC1394_VCR_OPERAND_PLAY_FORWARD_PAUSE, detalle))
        return true;
    // Respaldo: WIND / pause (0x62)
    return enviarControl(h, nodo, kCtlVcr | AVC1394_VCR_COMMAND_WIND | 0x62, detalle);
}

static std::string leerEstadoTransporte(raw1394handle_t h, nodeid_t nodo)
{
    if (!h) return "no reportado";
    quadlet_t resp = avc1394_vcr_status(h, nodo);
    if (resp == (quadlet_t)-1 || resp == 0) return "no reportado";
    const unsigned modo = (resp >> 16) & 0xFF;
    const unsigned sub = resp & 0xFF;
    switch (modo)
    {
        case 0xC1: return "Cargando";
        case 0xC2: return "Grabando";
        case 0xC3: return (sub == 0x7D) ? "En pausa" : "Reproduciendo";
        case 0xC4: return "Bobinando";
        default:    return "Detenida";
    }
}

// ---------------------------------------------------------------------------
// Sesión de captura (callbacks de libiec61883)
// ---------------------------------------------------------------------------
struct SesionLinux
{
    FILE *out = nullptr;
    VistaPrevia *vista = nullptr;
    bool isHdv = false;
    std::atomic<bool> *parar = nullptr;

    std::atomic<unsigned long long> bytes{0};
    std::atomic<unsigned long long> frames{0};      // fotogramas DV o paquetes TS
    std::atomic<unsigned long long> dropped{0};     // fotogramas DV incompletos
    std::atomic<unsigned long long> hdvDropped{0};  // paquetes TS perdidos (libiec61883)
    std::atomic<size_t> ultimoFrameLen{0};
    std::atomic<bool> writeError{false};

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

// DV: callback de fotograma completo. Devuelve 0 si todo va bien, -1 si falla.
static int cbDvLinux(unsigned char *data, int len, int complete, void *refcon)
{
    SesionLinux *st = static_cast<SesionLinux *>(refcon);
    if (!complete)
    {
        st->dropped.fetch_add(1);
        return 0;
    }
    if (!data || len <= 0)
    {
        st->dropped.fetch_add(1);
        return 0;
    }
    if (fwrite(data, 1, (size_t)len, st->out) != (size_t)len)
    {
        st->writeError.store(true);
        if (st->parar) st->parar->store(true);
        return -1;
    }
    st->bytes.fetch_add((unsigned long long)len);
    st->frames.fetch_add(1);
    st->ultimoFrameLen.store((size_t)len);
    if (st->vista) st->vista->empujar(data, (size_t)len);

    tapecap::TapeMeta m;
    if (tapecap::DvParseFrame(data, (size_t)len, &m))
        st->publicarMeta(m);
    return 0;
}

// HDV: callback de paquetes TS. libiec61883 entrega normalmente 188 bytes por llamada.
static int cbMpegLinux(unsigned char *data, int len, unsigned int dropped, void *refcon)
{
    SesionLinux *st = static_cast<SesionLinux *>(refcon);
    if (dropped) st->hdvDropped.fetch_add(dropped);
    if (!data || len <= 0) return 0;

    if (fwrite(data, 1, (size_t)len, st->out) != (size_t)len)
    {
        st->writeError.store(true);
        if (st->parar) st->parar->store(true);
        return -1;
    }
    st->bytes.fetch_add((unsigned long long)len);

    for (int off = 0; off + 188 <= len; off += 188)
    {
        const unsigned char *pkt = data + off;
        st->hdvParser.Feed(pkt);
        if (st->vista) st->vista->empujar(pkt, 188);
    }
    st->frames.fetch_add((unsigned long long)(len / 188));

    tapecap::TapeMeta m;
    if (st->hdvParser.Latest(&m)) st->publicarMeta(m);
    st->publicarStats(st->hdvParser.Stats());
    return 0;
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
    std::vector<InfoDispositivo> res;
    std::lock_guard<std::mutex> hw(hw_mtx_);
    raw1394handle_t h = abrirPuerto(0);
    if (!h) return res;
    std::vector<NodoFW> nodos = enumerarNodos(h, 0);
    for (size_t i = 0; i < nodos.size(); i++)
    {
        InfoDispositivo info;
        info.guid = nodos[i].guid;
        info.nombre = nodos[i].nombre;
        info.fabricante = nodos[i].fabricante;
        info.formato_capacidad = "DV/HDV";
        info.subunidad_cinta = nodos[i].tiene_vcr;
        info.conectada = true;
        info.soporta_fcp = true;
        res.push_back(info);
    }
    raw1394_destroy_handle(h);
    return res;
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

    raw1394handle_t h = abrirPuerto(0);
    if (!h)
    {
        if (error) *error = "No se pudo abrir el FireWire (/dev/fw0). Comprueba el cable, el módulo firewire-ohci y los permisos del grupo video.";
        return false;
    }

    std::vector<NodoFW> nodos = enumerarNodos(h, 0);
    const int idx = elegirNodo(nodos, guid);
    if (idx < 0)
    {
        raw1394_destroy_handle(h);
        if (error) *error = "No se encontró ninguna cámara/grabadora AV/C en el bus FireWire.";
        return false;
    }
    const NodoFW &nodo = nodos[idx];

    out->guid = nodo.guid;
    out->nombre = nodo.nombre;
    out->fabricante = nodo.fabricante;
    out->formato_capacidad = "DV/HDV";
    out->subunidad_cinta = nodo.tiene_vcr;
    out->conectada = true;
    out->soporta_fcp = true;
    out->info_ok = true;
    out->timecode = "--:--:--:--";
    out->detalle.clear();

    bool consultado = false;
    bool esHdv = detectarHdv(h, (nodeid_t)nodo.nodo, &consultado);
    if (consultado)
        out->formato_actual = esHdv ? FORMATO_HDV : FORMATO_DV;
    else
        out->formato_actual = FORMATO_AUTO;

    out->estado_transporte = leerEstadoTransporte(h, (nodeid_t)nodo.nodo);
    if (!consultado)
        out->detalle = "La cámara no respondió a la consulta de formato; elige DV o HDV manualmente.";
    raw1394_destroy_handle(h);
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

    raw1394handle_t h = abrirPuerto(0);
    if (!h)
    {
        if (error) *error = "No se pudo abrir el FireWire (/dev/fw0).";
        return false;
    }
    std::vector<NodoFW> nodos = enumerarNodos(h, 0);
    const int idx = elegirNodo(nodos, guid);
    if (idx < 0)
    {
        raw1394_destroy_handle(h);
        if (error) *error = "No se encontró ninguna cámara/grabadora AV/C por FireWire.";
        return false;
    }
    const nodeid_t nodo = (nodeid_t)nodos[idx].nodo;

    bool ok = false;
    std::string detalle;
    if (cmd == "play" || cmd == "reproducir")
        ok = enviarControl(h, nodo, kCtlVcr | AVC1394_VCR_COMMAND_PLAY | AVC1394_VCR_OPERAND_PLAY_FORWARD, &detalle);
    else if (cmd == "atras" || cmd == "reversa" || cmd == "reverse")
        ok = enviarControl(h, nodo, kCtlVcr | AVC1394_VCR_COMMAND_PLAY | AVC1394_VCR_OPERAND_PLAY_REVERSE, &detalle);
    else if (cmd == "stop" || cmd == "parar" || cmd == "detener")
        ok = enviarStop(h, nodo, &detalle);
    else if (cmd == "pausa" || cmd == "pause")
        ok = enviarPausa(h, nodo, &detalle);
    else if (cmd == "rebobinar" || cmd == "rew" || cmd == "rewind")
        ok = enviarControl(h, nodo, kCtlVcr | AVC1394_VCR_COMMAND_WIND | AVC1394_VCR_OPERAND_WIND_REWIND, &detalle);
    else if (cmd == "adelantar" || cmd == "ff" || cmd == "fastforward")
        ok = enviarControl(h, nodo, kCtlVcr | AVC1394_VCR_COMMAND_WIND | AVC1394_VCR_OPERAND_WIND_FAST_FORWARD, &detalle);
    else
    {
        detalle = "Comando de transporte desconocido: " + comando;
        ok = false;
    }

    raw1394_destroy_handle(h);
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
    log("Buscando cámara/grabadora FireWire (libraw1394, puerto " + std::to_string(op.puerto_firewire) + ")…");

    raw1394handle_t hIso = nullptr;
    raw1394handle_t hAvc = nullptr;
    iec61883_dv_fb_t dv = nullptr;
    iec61883_mpeg2_t mpeg = nullptr;
    bool conectadoCmp = false;
    int canal = -1, oplug = -1, iplug = -1, bandwidth = -1;
    nodeid_t nodoCmp = 0;
    FILE *out = nullptr;
    VistaPrevia vista;
    bool vistaActiva = false;
    std::string part;
    SesionLinux sesion;
    sesion.parar = &pedir_parar_;

    auto fallar = [&](const std::string &msg) -> bool
    {
        if (dv) { iec61883_dv_fb_close(dv); dv = nullptr; }
        if (mpeg) { iec61883_mpeg2_close(mpeg); mpeg = nullptr; }
        if (out) { fclose(out); out = nullptr; }
        if (vistaActiva) { vista.detener(); vistaActiva = false; }
        if (conectadoCmp && hIso)
        {
            iec61883_cmp_disconnect(hIso, nodoCmp, oplug, raw1394_get_local_id(hIso),
                                     iplug, (unsigned)canal, (unsigned)bandwidth);
            conectadoCmp = false;
        }
        if (hAvc) { raw1394_destroy_handle(hAvc); hAvc = nullptr; }
        if (hIso) { raw1394_destroy_handle(hIso); hIso = nullptr; }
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

    hIso = abrirPuerto(op.puerto_firewire);
    if (!hIso)
        return fallar("No se pudo abrir el FireWire (/dev/fw0). Comprueba el cable, el módulo firewire-ohci y que tu usuario esté en el grupo video.");
    hAvc = abrirPuerto(op.puerto_firewire);
    if (!hAvc)
        return fallar("No se pudo abrir un segundo handle AV/C de FireWire.");

    std::vector<NodoFW> nodos = enumerarNodos(hIso, op.puerto_firewire);
    const int idxNodo = elegirNodo(nodos, op.guid);
    if (idxNodo < 0)
        return fallar("No se encontró ninguna cámara/grabadora DV/HDV por FireWire.");
    const NodoFW &nodo = nodos[(size_t)idxNodo];
    const nodeid_t nodoFisico = (nodeid_t)nodo.nodo;

    const std::string deviceLabel = nodo.nombre;
    const std::string guidStr = guidHex(nodo.guid);
    log("Cámara: " + deviceLabel + " (" + guidStr + ")");

    // Formato
    Formato formato = op.formato;
    if (formato == FORMATO_AUTO)
    {
        bool consultado = false;
        bool esHdv = detectarHdv(hAvc, nodoFisico, &consultado);
        if (consultado)
        {
            formato = esHdv ? FORMATO_HDV : FORMATO_DV;
            log(std::string("Formato detectado por AV/C (modo de señal de salida): ") + (esHdv ? "HDV" : "DV/Digital8"));
        }
        else
        {
            formato = FORMATO_DV;
            log("Aviso: la cámara no respondió a la consulta de formato; se intenta DV. Si no llegan datos, elige HDV manualmente.");
        }
    }
    const bool useHdv = (formato == FORMATO_HDV);
    {
        std::lock_guard<std::mutex> lk(estado_mtx_);
        estado_.formato = formato;
        estado_.dispositivo = deviceLabel;
        estado_.guid = guidStr;
    }
    log(std::string("Formato a capturar: ") + (useHdv ? "HDV (MPEG-2 TS bruto → .m2t)" : "DV/Digital8 (DIF bruto → .dv)"));

    // Carpeta y archivo maestro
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
    fcntl(fileno(out), F_SETFD, FD_CLOEXEC);
    sesion.out = out;

    {
        std::lock_guard<std::mutex> lk(estado_mtx_);
        estado_.ruta_maestro = maestro;
        estado_.ruta_maestro_parcial = part;
        estado_.carpeta_cinta = carpeta;
    }

    // Vista previa opcional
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
            if (vistaActiva) log("Vista previa activa (proceso ffmpeg aparte).");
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
    sesion.vista = vistaActiva ? &vista : nullptr;
    sesion.isHdv = useHdv;

    // Conexión CMP (canal isócrono + ancho de banda)
    const nodeid_t localId = raw1394_get_local_id(hIso);
    nodoCmp = (nodeid_t)((localId & ~0x3f) | nodoFisico);
    canal = iec61883_cmp_connect(hIso, nodoCmp, &oplug, localId, &iplug, &bandwidth);
    if (canal >= 0)
    {
        conectadoCmp = true;
        log("Conexión isócrona establecida (CMP) en el canal " + std::to_string(canal) + ".");
    }
    else
    {
        canal = 63;
        log("Aviso: no se pudo establecer la conexión CMP; se intenta el canal broadcast 63.");
    }

    // Receptor
    if (useHdv)
    {
        mpeg = iec61883_mpeg2_recv_init(hIso, cbMpegLinux, &sesion);
        if (!mpeg)
            return fallar("No se pudo inicializar el receptor MPEG-2 TS (libiec61883).");
        if (iec61883_mpeg2_recv_start(mpeg, canal) < 0)
            return fallar("No se pudo iniciar la recepción HDV en el canal " + std::to_string(canal) + ".");
    }
    else
    {
        dv = iec61883_dv_fb_init(hIso, cbDvLinux, &sesion);
        if (!dv)
            return fallar("No se pudo inicializar el receptor DV (libiec61883).");
        if (iec61883_dv_fb_start(dv, canal) < 0)
            return fallar("No se pudo iniciar la recepción DV en el canal " + std::to_string(canal) + ".");
    }

    {
        std::string det;
        if (!enviarPlay(hAvc, nodoFisico, &det))
            log("Aviso: la cámara no aceptó PLAY (" + det + "). Pulsa PLAY en la cámara.");
    }

    log("Capturando… pulsa «Detener» para terminar la cinta.");

    const double inicioMono = nowMono();
    const std::string inicioIso = fechaIsoLocal();
    bool pausado = false;
    double ultimaActualizacion = -1.0;
    std::string motivo = "detenida por el usuario";
    const int fdIso = raw1394_get_fd(hIso);

    while (true)
    {
        fd_set rfds;
        FD_ZERO(&rfds);
        FD_SET(fdIso, &rfds);
        struct timeval tv;
        tv.tv_sec = 0;
        tv.tv_usec = 20000;   // 20 ms
        const int sel = select(fdIso + 1, &rfds, nullptr, nullptr, &tv);
        if (sel > 0 && FD_ISSET(fdIso, &rfds))
        {
            const int rr = raw1394_loop_iterate(hIso);
            if (rr < 0 && errno != EINTR)
            {
                motivo = "error en el bus FireWire";
                break;
            }
        }

        const double ahora = nowMono();
        const double transcurrido = ahora - inicioMono;

        if (pedir_parar_.load())
        {
            motivo = sesion.writeError.load() ? "error de escritura" : "detenida por el usuario";
            break;
        }
        if (op.duracion_max_s > 0 && transcurrido >= (double)op.duracion_max_s)
        {
            motivo = "duración máxima alcanzada";
            break;
        }

        const int ord = orden_.exchange(0);
        if (ord == 1)
        {
            std::string det;
            if (enviarPausa(hAvc, nodoFisico, &det))
            {
                pausado = true;
                log("Cinta en pausa (la captura continúa; al reanudar puede haber un salto de timecode).");
            }
            else
            {
                log("La cámara no aceptó la pausa (" + det + ").");
            }
        }
        else if (ord == 2)
        {
            std::string det;
            if (enviarPlay(hAvc, nodoFisico, &det))
            {
                pausado = false;
                log("Reproducción reanudada.");
            }
            else
            {
                log("La cámara no aceptó reanudar la reproducción (" + det + ").");
            }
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

            const uint64_t bytes = sesion.bytes.load();
            const uint64_t frames = sesion.frames.load();
            const uint64_t dropped = sesion.dropped.load();
            const uint64_t hdvDropped = sesion.hdvDropped.load();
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
                e.wrong_mode = 0;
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
            (void)hdvDropped;
        }
    }

    // Cierre ordenado
    if (dv) { iec61883_dv_fb_close(dv); dv = nullptr; }
    if (mpeg) { iec61883_mpeg2_close(mpeg); mpeg = nullptr; }
    if (op.control) { std::string d; enviarStop(hAvc, nodoFisico, &d); }
    if (conectadoCmp)
    {
        iec61883_cmp_disconnect(hIso, nodoCmp, oplug, raw1394_get_local_id(hIso),
                                 iplug, (unsigned)canal, (unsigned)bandwidth);
        conectadoCmp = false;
    }
    if (hAvc) { raw1394_destroy_handle(hAvc); hAvc = nullptr; }
    if (hIso) { raw1394_destroy_handle(hIso); hIso = nullptr; }

    fflush(out);
    fsync(fileno(out));
    fclose(out);
    out = nullptr;
    vista.detener();
    vistaActiva = false;
    actualizar([](EstadoMotor &e) { e.preview_activa = false; });

    const uint64_t bytes = sesion.bytes.load();
    const uint64_t frames = sesion.frames.load();
    const uint64_t dropped = sesion.dropped.load();
    const uint64_t hdvDropped = sesion.hdvDropped.load();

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
    if (sesion.writeError.load())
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
    dc.dv_modo_incorrecto = 0;
    dc.hdv_cc_errores = useHdv && hayHsFinal ? hsFinal.ccErrors : 0;
    dc.hdv_paquetes_perdidos = useHdv ? hdvDropped : 0;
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
