//
//  sonda_main.cpp — TapePreserve: prueba mínima de captura FireWire DV/HDV
//
//  Basado en tapecap 0.4.0 (https://github.com/xingrz/tapecap),
//  Copyright (c) tapecap contributors, licencia MIT (ver third_party/tapecap/LICENSE).
//
//  Este archivo conserva la ruta de captura en bruto de tapecap (AVCVideoServices
//  de Apple sobre IOKit FireWire) y añade:
//    - comandos en español: list / info / capturar / validar
//    - captura a un archivo .part que se renombra al cerrar correctamente
//    - validación posterior (DV: frames y cabeceras; HDV: paquetes TS, PES/GOP,
//      continuidad y flujos del PMT) y SHA-256
//    - salida en español y marcas de tiempo con reloj monotónico
//
//  Objetivo: compilar y probar en macOS 10.13 High Sierra x86_64 con Xcode 10.1.
//
//  NADA de lo que hay aquí transcodifica ni reescribe el flujo: se escriben los
//  bytes recibidos del receptor tal cual (DIF de DV / TS de 188 bytes de HDV).
//

#include "AVCVideoServices.h"
#include "dvmeta.h"

#include <CommonCrypto/CommonDigest.h>

#include <atomic>
#include <cerrno>
#include <csignal>
#include <cstdarg>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <ctime>
#include <mutex>
#include <string>
#include <sys/mount.h>
#include <sys/stat.h>
#include <sys/types.h>
#include <unistd.h>

using namespace AVS;

// ---------------------------------------------------------------------------
// Versión
// ---------------------------------------------------------------------------
static const char *kSondaVersion = "0.1.0";

// ---------------------------------------------------------------------------
// Operandos AV/C para el transporte de cinta (subunidad Tape Recorder/Player)
// ---------------------------------------------------------------------------
static const UInt8 kTapePlayForward = 0x75;  // PLAY  opcode 0xC3, avance normal
static const UInt8 kTapeWindStop    = 0x60;  // WIND  opcode 0xC4, detener

// ---------------------------------------------------------------------------
// Señales globales (manejador de señales y callbacks)
// ---------------------------------------------------------------------------
static std::atomic<bool> gStopRequested{false};   // Ctrl-C / SIGTERM
static std::atomic<bool> gNoData{false};          // sin datos durante el tiempo configurado
static std::atomic<bool> gDeviceGone{false};      // dispositivo desconectado

static void HandleSignal(int /*sig*/)
{
    gStopRequested.store(true);
}

// ---------------------------------------------------------------------------
// Estado compartido por la captura y la línea de estado
// ---------------------------------------------------------------------------
struct CaptureState
{
    FILE       *out          = nullptr;
    bool        verbose      = false;

    std::atomic<unsigned long long> bytesWritten{0};
    std::atomic<unsigned long long> framesOrPackets{0};
    std::atomic<unsigned long long> dropped{0};
    std::atomic<unsigned long long> wrongMode{0};
    std::atomic<unsigned int>       firstWrongMode{0x100};
    bool        writeError   = false;

    tapecap::HdvTsParser     hdvParser;
    bool                     isHdv = false;
    mutable std::mutex     metaMutex;
    tapecap::TapeMeta      latestMeta;
    bool                     haveLatestMeta = false;
    tapecap::TapeMeta      firstMeta;
    bool                     haveFirstMeta = false;
    tapecap::HdvStats      hdvStats;
    bool                     haveHdvStats = false;

    void recordMeta(const tapecap::TapeMeta &m)
    {
        std::lock_guard<std::mutex> lk(metaMutex);
        latestMeta = m;
        haveLatestMeta = true;
        if (!haveFirstMeta && m.haveDate)
        {
            firstMeta = m;
            haveFirstMeta = true;
        }
    }

    void recordHdvStats(const tapecap::HdvStats &s)
    {
        std::lock_guard<std::mutex> lk(metaMutex);
        hdvStats = s;
        haveHdvStats = true;
    }

    bool getHdvStats(tapecap::HdvStats *out) const
    {
        std::lock_guard<std::mutex> lk(metaMutex);
        if (!haveHdvStats) return false;
        *out = hdvStats;
        return true;
    }
};

// ---------------------------------------------------------------------------
// Registro
// ---------------------------------------------------------------------------
static void Info(const char *fmt, ...)
{
    va_list ap;
    va_start(ap, fmt);
    vfprintf(stderr, fmt, ap);
    va_end(ap);
    fputc('\n', stderr);
    fflush(stderr);
}

static bool gVerboseLog = false;
static void FrameworkLog(char *s)
{
    if (gVerboseLog)
        fputs(s, stderr);
}

// ---------------------------------------------------------------------------
// Callbacks de datos de los receptores
// ---------------------------------------------------------------------------

// HDV: lote de paquetes TS completos de 188 bytes. Se escriben tal cual.
static IOReturn MpegDataProc(UInt32 tsPacketCount, UInt32 **ppBuf, void *refcon)
{
    CaptureState *st = static_cast<CaptureState *>(refcon);
    for (UInt32 i = 0; i < tsPacketCount; i++)
    {
        size_t n = fwrite(ppBuf[i], 1, kMPEG2TSPacketSize, st->out);
        if (n != (size_t)kMPEG2TSPacketSize)
        {
            st->writeError = true;
            gStopRequested.store(true);
            return kIOReturnError;
        }
        st->bytesWritten.fetch_add(kMPEG2TSPacketSize);
        st->hdvParser.Feed(reinterpret_cast<const uint8_t *>(ppBuf[i]));
    }
    st->framesOrPackets.fetch_add(tsPacketCount);

    tapecap::TapeMeta m;
    if (st->hdvParser.Latest(&m))
        st->recordMeta(m);
    st->recordHdvStats(st->hdvParser.Stats());
    return kIOReturnSuccess;
}

// DV: un fotograma DIF completo. Se escriben también los fotogramas corruptos:
// son datos reales de la cinta y forman parte de la copia fiel.
static IOReturn DvFrameProc(DVFrameReceiveMessage msg, DVReceiveFrame *pFrame, void *refcon)
{
    CaptureState *st = static_cast<CaptureState *>(refcon);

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
            unsigned int expected = 0x100;
            st->firstWrongMode.compare_exchange_strong(expected, pFrame->frameMode);
        }
        return kIOReturnSuccess;
    }

    if (pFrame && pFrame->pFrameData && pFrame->frameLen)
    {
        size_t n = fwrite(pFrame->pFrameData, 1, pFrame->frameLen, st->out);
        if (n != pFrame->frameLen)
        {
            st->writeError = true;
            gStopRequested.store(true);
            return kIOReturnError;
        }
        st->bytesWritten.fetch_add(pFrame->frameLen);
        st->framesOrPackets.fetch_add(1);
        if (msg == kDVFrameCorrupted)
            st->dropped.fetch_add(1);

        tapecap::TapeMeta m;
        if (tapecap::DvParseFrame(pFrame->pFrameData, pFrame->frameLen, &m))
            st->recordMeta(m);

        // El DVReceiver presta los buffers de fotograma: se devuelven en cuanto
        // se han copiado los bytes al maestro.
        pFrame->pDVReceiver->releaseFrame(pFrame);
    }
    return kIOReturnSuccess;
}

static IOReturn NoDataProc(void * /*refcon*/)
{
    gNoData.store(true);
    return kIOReturnSuccess;
}

static IOReturn DeviceMessageProc(AVCDevice * /*dev*/, natural_t messageType,
                                   void * /*arg*/, void * /*refcon*/)
{
    switch (messageType)
    {
        case kIOMessageServiceIsTerminated:
        case kIOMessageServiceIsRequestingClose:
            gDeviceGone.store(true);
            gStopRequested.store(true);
            break;
        default:
            break;
    }
    return kIOReturnSuccess;
}

// ---------------------------------------------------------------------------
// Descubrimiento de dispositivos
// ---------------------------------------------------------------------------
static void WaitForDevices(AVCDeviceController *controller, int timeoutMs)
{
    const int stepMs = 100;
    int waited = 0;
    while (waited < timeoutMs)
    {
        if (CFArrayGetCount(controller->avcDeviceArray) > 0)
            break;
        usleep(stepMs * 1000);
        waited += stepMs;
    }
    usleep(400 * 1000);
}

static UInt64 ParseGuid(const char *s)
{
    if (!s) return 0;
    return (UInt64)strtoull(s, nullptr, 16);
}

static AVCDevice *SelectDevice(AVCDeviceController *controller, UInt64 wantGuid)
{
    CFIndex count = CFArrayGetCount(controller->avcDeviceArray);
    if (wantGuid != 0)
        return controller->findDeviceByGuid(wantGuid);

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

static const char *FormatName(AVCDevice *d)
{
    if (d->isMPEGDevice) return "HDV / MPEG-TS";
    if (d->isDVDevice)   return "DV";
    return "desconocido";
}

// ---------------------------------------------------------------------------
// Ayudas AV/C
// ---------------------------------------------------------------------------
static const char *AvcResponseName(UInt8 response)
{
    switch (response)
    {
        case kAVCAcceptedStatus:       return "aceptado";
        case kAVCRejectedStatus:       return "rechazado";
        case kAVCNotImplementedStatus: return "no implementado";
        case kAVCImplementedStatus:    return "implementado/estado";
        case kAVCInTransitionStatus:   return "en transición";
        default:                       return "desconocido";
    }
}

static IOReturn SendTransport(AVCDevice *dev, UInt8 opcode, UInt8 operand,
                               UInt8 *outResponse = nullptr)
{
    UInt8 cmd[4]   = { kAVCControlCommand, IOAVCAddress(kAVCTapeRecorder, 0), opcode, operand };
    UInt8 resp[8]  = { 0 };
    UInt32 respLen = sizeof(resp);
    IOReturn r = dev->AVCCommand(cmd, sizeof(cmd), resp, &respLen);
    UInt8 response = respLen > 0 ? resp[0] : 0xFF;
    if (outResponse) *outResponse = response;
    if (r != kIOReturnSuccess) return r;
    return response == kAVCAcceptedStatus ? kIOReturnSuccess : kIOReturnError;
}

static bool SendTransportOrWarn(AVCDevice *dev, UInt8 opcode, UInt8 operand,
                                 const char *name)
{
    UInt8 response = 0xFF;
    IOReturn r = SendTransport(dev, opcode, operand, &response);
    if (r == kIOReturnSuccess) return true;
    Info("aviso: el comando %s no fue aceptado (IOReturn 0x%08X, AV/C 0x%02X %s).",
         name, (unsigned)r, response, AvcResponseName(response));
    return false;
}

static unsigned BcdToBin(unsigned v) { return ((v >> 4) * 10) + (v & 0x0F); }

static bool ReadTimecode(AVCDevice *dev, char *buf, size_t buflen)
{
    UInt8 cmd[8]   = { kAVCStatusInquiryCommand, IOAVCAddress(kAVCTapeRecorder, 0),
                        0x51 /* TIME CODE */, 0x71, 0xFF, 0xFF, 0xFF, 0xFF };
    UInt8 resp[8]  = { 0 };
    UInt32 respLen = sizeof(resp);
    if (dev->AVCCommand(cmd, sizeof(cmd), resp, &respLen) == kIOReturnSuccess &&
        resp[0] == kAVCImplementedStatus)
    {
        snprintf(buf, buflen, "%02u:%02u:%02u.%02u",
                 BcdToBin(resp[7]), BcdToBin(resp[6]), BcdToBin(resp[5]), BcdToBin(resp[4]));
        return true;
    }
    return false;
}

static bool ReadTapeTcSeconds(AVCDevice *dev, long *outSec)
{
    UInt8 cmd[8]   = { kAVCStatusInquiryCommand, IOAVCAddress(kAVCTapeRecorder, 0),
                        0x51 /* TIME CODE */, 0x71, 0xFF, 0xFF, 0xFF, 0xFF };
    UInt8 resp[8]  = { 0 };
    UInt32 respLen = sizeof(resp);
    if (dev->AVCCommand(cmd, sizeof(cmd), resp, &respLen) == kIOReturnSuccess &&
        resp[0] == kAVCImplementedStatus)
    {
        unsigned h = BcdToBin(resp[7]), m = BcdToBin(resp[6]), s = BcdToBin(resp[5]);
        if (h > 23 || m > 59 || s > 59) return false;
        *outSec = (long)h * 3600 + (long)m * 60 + (long)s;
        return true;
    }
    return false;
}

static std::string JsonEscape(const char *s)
{
    std::string out;
    if (!s) return out;
    for (const unsigned char *p = (const unsigned char *)s; *p; ++p)
    {
        switch (*p)
        {
            case '"':  out += "\\\""; break;
            case '\\': out += "\\\\"; break;
            case '\b': out += "\\b";  break;
            case '\f': out += "\\f";  break;
            case '\n': out += "\\n";  break;
            case '\r': out += "\\r";  break;
            case '\t': out += "\\t";  break;
            default:
                if (*p < 0x20)
                {
                    char b[8];
                    snprintf(b, sizeof b, "\\u%04x", *p);
                    out += b;
                }
                else
                {
                    out += (char)*p;
                }
        }
    }
    return out;
}

static const char *JsonBool(bool v) { return v ? "true" : "false"; }

static double NowMono()
{
    struct timespec ts;
    clock_gettime(CLOCK_MONOTONIC, &ts);
    return (double)ts.tv_sec + (double)ts.tv_nsec / 1e9;
}

// ---------------------------------------------------------------------------
// Detección de formato (DV / HDV)
// ---------------------------------------------------------------------------
enum DetectedFormat { kFmtUnknown, kFmtDV, kFmtHDV };

static const char *DetectedFormatName(DetectedFormat f)
{
    switch (f)
    {
        case kFmtHDV: return "HDV / MPEG-TS";
        case kFmtDV:  return "DV";
        default:      return "no reportado";
    }
}

// Lee el formato real del plug de salida 0 (oPCR). Requiere el dispositivo abierto.
static DetectedFormat ReadOutputPlugFormat(AVCDevice *dev, UInt8 plug,
                                            UInt8 *outDvMode = nullptr,
                                            UInt32 *outRawFormat = nullptr)
{
    if (outDvMode) *outDvMode = 0xFF;
    if (outRawFormat) *outRawFormat = 0;
    UInt8 cmd[8]  = { kAVCStatusInquiryCommand, kAVCUnitAddress,
                      kAVCOutputPlugSignalFormatOpcode, plug, 0xFF, 0xFF, 0xFF, 0xFF };
    UInt8 resp[8] = { 0 };
    UInt32 rlen   = sizeof(resp);
    if (dev->AVCCommand(cmd, sizeof(cmd), resp, &rlen) != kIOReturnSuccess)
        return kFmtUnknown;
    if (resp[0] != kAVCImplementedStatus || rlen < 8)
        return kFmtUnknown;
    UInt32 fmt = ((UInt32)resp[4] << 24) | ((UInt32)resp[5] << 16) |
                 ((UInt32)resp[6] << 8)  |  (UInt32)resp[7];
    if (outRawFormat) *outRawFormat = fmt;
    if ((fmt & 0xFF000000) == kAVCPlugSignalFormatMPEGTS) return kFmtHDV;
    if ((fmt & 0xFF000000) == kAVCPlugSignalFormatNTSCDV)
    {
        if (outDvMode) *outDvMode = (UInt8)((fmt & 0x00FF0000) >> 16);
        return kFmtDV;
    }
    return kFmtUnknown;
}

static DetectedFormat DetectFormat(AVCDevice *dev)
{
    DetectedFormat f = ReadOutputPlugFormat(dev, 0);
    if (f != kFmtUnknown) return f;
    if (dev->isMPEGDevice) return kFmtHDV;
    if (dev->isDVDevice)   return kFmtDV;
    return kFmtUnknown;
}

// ---------------------------------------------------------------------------
// Utilidades de disco y formato
// ---------------------------------------------------------------------------
static std::string HumanSize(unsigned long long bytes)
{
    char b[32];
    double mb = bytes / 1e6;
    if (mb >= 1000.0) snprintf(b, sizeof(b), "%.2f GB", mb / 1000.0);
    else               snprintf(b, sizeof(b), "%.1f MB", mb);
    return b;
}

static std::string FormatDuration(double seconds)
{
    if (seconds < 0) seconds = 0;
    long total = (long)(seconds + 0.5);
    char b[32];
    snprintf(b, sizeof(b), "%02ld:%02ld:%02ld", total / 3600, (total / 60) % 60, total % 60);
    return b;
}

// Busca la carpeta existente más cercana hacia arriba y consulta statfs().
static bool FreeBytesAtPath(const std::string &path, unsigned long long *freeBytes,
                             std::string *fsType = nullptr)
{
    std::string p = path;
    struct stat st;
    while (!p.empty() && stat(p.c_str(), &st) != 0)
    {
        size_t slash = p.find_last_of('/');
        if (slash == std::string::npos) { p = "."; break; }
        if (slash == 0) { p = "/"; break; }
        p = p.substr(0, slash);
    }
    if (p.empty()) p = ".";
    struct statfs s;
    if (statfs(p.c_str(), &s) != 0) return false;
    *freeBytes = (unsigned long long)s.f_bavail * (unsigned long long)s.f_bsize;
    if (fsType) *fsType = s.f_fstypename;
    return true;
}

static bool Sha256File(const char *path, char outHex[65], unsigned long long *outSize = nullptr)
{
    FILE *f = fopen(path, "rb");
    if (!f) return false;
    CC_SHA256_CTX ctx;
    CC_SHA256_Init(&ctx);
    unsigned char buf[65536];
    size_t n;
    unsigned long long total = 0;
    while ((n = fread(buf, 1, sizeof(buf), f)) > 0)
    {
        CC_SHA256_Update(&ctx, buf, (CC_LONG)n);
        total += n;
    }
    bool ok = !ferror(f);
    fclose(f);
    unsigned char digest[CC_SHA256_DIGEST_LENGTH];
    CC_SHA256_Final(digest, &ctx);
    static const char *hex = "0123456789abcdef";
    for (int i = 0; i < CC_SHA256_DIGEST_LENGTH; i++)
    {
        outHex[i * 2]     = hex[digest[i] >> 4];
        outHex[i * 2 + 1] = hex[digest[i] & 0x0F];
    }
    outHex[64] = '\0';
    if (outSize) *outSize = total;
    return ok;
}

static void FormatMeta(const tapecap::TapeMeta &m, char *dateBuf, size_t dn,
                        char *tcBuf, size_t tn)
{
    if (m.haveDate)
        snprintf(dateBuf, dn, "%04d-%02d-%02d %02d:%02d:%02d",
                 m.year, m.month, m.day, m.hour, m.minute, m.second);
    else
        snprintf(dateBuf, dn, "(sin fecha/hora)");
    if (m.haveTc)
        snprintf(tcBuf, tn, "%02d:%02d:%02d:%02d", m.tcH, m.tcM, m.tcS, m.tcF);
    else
        snprintf(tcBuf, tn, "--:--:--:--");
}

// ---------------------------------------------------------------------------
// Validación de archivos capturados (solo lectura, no modifica nada)
// ---------------------------------------------------------------------------
static int ValidateDvFile(FILE *f, unsigned long long fileSize, const char *path, bool echoHeader)
{
    unsigned char hdr[16];
    if (fread(hdr, 1, sizeof(hdr), f) != sizeof(hdr) ||
        hdr[0] != 0x1f || hdr[1] != 0x07 || hdr[2] != 0x00)
    {
        printf("  Tipo: DV (DIF bruto)\n");
        printf("  ERROR: el archivo no empieza con una cabecera DIF válida (1F 07 00).\n");
        return 1;
    }

    // DSF (bit 7 del byte 3): 0 = 525/60 (29,97 fps, 120000 bytes), 1 = 625/50 (25 fps, 144000 bytes).
    unsigned long long frameSize = (hdr[3] & 0x80) ? 144000ULL : 120000ULL;
    unsigned long long altSize = (frameSize == 120000ULL) ? 144000ULL : 120000ULL;
    // Comprobación de seguridad: si el segundo fotograma no empieza donde debería,
    // se prueba el otro tamaño DV25 (útil si la cinta es PAL/NTSC y el bit DSF no cuadra).
    if (fileSize > frameSize)
    {
        unsigned char h2[3] = { 0, 0, 0 };
        bool ok2 = (fseeko(f, (off_t)frameSize, SEEK_SET) == 0 && fread(h2, 1, 3, f) == 3 &&
                    h2[0] == 0x1f && h2[1] == 0x07 && h2[2] == 0x00);
        if (!ok2 && fileSize % altSize == 0)
        {
            unsigned char h3[3] = { 0, 0, 0 };
            bool ok3 = (fseeko(f, (off_t)altSize, SEEK_SET) == 0 && fread(h3, 1, 3, f) == 3 &&
                        h3[0] == 0x1f && h3[1] == 0x07 && h3[2] == 0x00);
            if (ok3) frameSize = altSize;
        }
    }
    const double fps = (frameSize == 144000ULL) ? 25.0 : (30000.0 / 1001.0);

    if (echoHeader) printf("  Tipo: DV (DIF bruto)\n");
    printf("  Tamaño: %llu bytes (%s)\n", fileSize, HumanSize(fileSize).c_str());
    printf("  Tamaño de fotograma detectado: %llu bytes (%.3f fps)\n", frameSize, fps);

    if (fseeko(f, 0, SEEK_SET) != 0)
    {
        printf("  ERROR: no se pudo reposicionar el archivo.\n");
        return 1;
    }

    unsigned char *buf = (unsigned char *)malloc((size_t)frameSize);
    if (!buf)
    {
        printf("  ERROR: sin memoria para el búfer de validación.\n");
        return 1;
    }

    unsigned long long frames = 0, badHeaders = 0, withDate = 0, withTc = 0;
    bool haveFirst = false, haveFirstTc = false, haveLast = false;
    tapecap::TapeMeta firstMeta = {}, firstTc = {}, lastMeta = {};

    size_t n;
    while ((n = fread(buf, 1, (size_t)frameSize, f)) == (size_t)frameSize)
    {
        frames++;
        if (buf[0] != 0x1f || buf[1] != 0x07 || buf[2] != 0x00)
            badHeaders++;

        tapecap::TapeMeta m;
        if (tapecap::DvParseFrame(buf, (size_t)frameSize, &m))
        {
            if (m.haveDate)
            {
                withDate++;
                if (!haveFirst) { firstMeta = m; haveFirst = true; }
            }
            if (m.haveTc)
            {
                withTc++;
                if (!haveFirstTc) { firstTc = m; haveFirstTc = true; }
            }
            lastMeta = m;
            haveLast = true;
        }
    }
    free(buf);

    unsigned long long rest = fileSize - frames * frameSize;
    double seconds = frames / fps;

    char d1[32], t1[24], d2[32], t2[24];
    if (haveFirst) FormatMeta(firstMeta, d1, sizeof d1, t1, sizeof t1);
    else { snprintf(d1, sizeof d1, "(sin fecha/hora)"); snprintf(t1, sizeof t1, "--:--:--:--"); }
    if (haveFirstTc) { t1[0] = '\0'; snprintf(t1, sizeof t1, "%02d:%02d:%02d:%02d", firstTc.tcH, firstTc.tcM, firstTc.tcS, firstTc.tcF); }
    else snprintf(t1, sizeof t1, "--:--:--:--");
    if (haveLast) FormatMeta(lastMeta, d2, sizeof d2, t2, sizeof t2);
    else { snprintf(d2, sizeof d2, "(sin fecha/hora)"); snprintf(t2, sizeof t2, "--:--:--:--"); }

    printf("  Fotogramas DV: %llu\n", frames);
    printf("  Duración: %s (%.3f s)\n", FormatDuration(seconds).c_str(), seconds);
    printf("  Cabeceras DV inválidas: %llu\n", badHeaders);
    printf("  Bytes sobrantes al final: %llu\n", rest);
    printf("  Fotogramas con fecha/hora: %llu\n", withDate);
    printf("  Fotogramas con timecode: %llu\n", withTc);
    printf("  Primera fecha/hora: %s\n", d1);
    printf("  Primer timecode:    %s\n", t1);
    printf("  Última fecha/hora:  %s\n", d2);
    printf("  Último timecode:    %s\n", t2);

    char hex[65];
    if (Sha256File(path, hex))
        printf("  SHA-256: %s\n", hex);
    else
        printf("  SHA-256: ERROR al leer el archivo\n");

    int rc;
    if (frames == 0)
    {
        printf("  Resultado: INVÁLIDO (no hay fotogramas completos)\n");
        rc = 1;
    }
    else if (badHeaders > 0 || rest > 0)
    {
        printf("  Resultado: VÁLIDO CON ADVERTENCIAS (hay cabeceras inválidas o bytes sobrantes)\n");
        rc = 2;
    }
    else
    {
        printf("  Resultado: VÁLIDO\n");
        rc = 0;
    }
    return rc;
}

static int ValidateTsFile(FILE *f, unsigned long long fileSize, const char *path, bool echoHeader)
{
    if (echoHeader) printf("  Tipo: HDV (MPEG-2 Transport Stream bruto)\n");
    printf("  Tamaño: %llu bytes (%s)\n", fileSize, HumanSize(fileSize).c_str());

    if (fseeko(f, 0, SEEK_SET) != 0)
    {
        printf("  ERROR: no se pudo reposicionar el archivo.\n");
        return 1;
    }

    tapecap::HdvTsParser parser;
    unsigned char pkt[188];
    unsigned long long packets = 0, syncErrors = 0;
    bool haveFirst = false, haveFirstTc = false, haveLast = false;
    tapecap::TapeMeta firstMeta = {}, firstTc = {}, lastMeta = {};

    while (fread(pkt, 1, sizeof(pkt), f) == sizeof(pkt))
    {
        packets++;
        if (pkt[0] != 0x47)
        {
            syncErrors++;
            continue;
        }
        parser.Feed(pkt);
        tapecap::TapeMeta m;
        if (parser.Latest(&m))
        {
            if (m.haveDate && !haveFirst) { firstMeta = m; haveFirst = true; }
            if (m.haveTc && !haveFirstTc) { firstTc = m; haveFirstTc = true; }
            lastMeta = m;
            haveLast = true;
        }
    }

    tapecap::HdvStats s = parser.Stats();
    unsigned long long rest = fileSize % 188;
    double seconds = (s.haveSeq && s.frameRate > 0) ? (double)s.pictures / s.frameRate : 0.0;

    printf("  Paquetes TS de 188 bytes: %llu\n", packets);
    printf("  Errores de sincronismo (falta 0x47): %llu\n", syncErrors);
    printf("  Bytes sobrantes al final: %llu\n", rest);
    printf("  Errores de continuidad (CC): %llu\n", s.ccErrors);
    printf("  Flujos del PMT: %s  video=%s  audio=%s%s  AUX-timecode=%s\n",
           s.haveStreams ? "sí" : "no",
           s.haveVideo ? "sí" : "no",
           s.haveAudio ? "sí" : "no",
           s.haveAudio ? (s.audioStreamType == 0x03 ? " (MPEG-1 Layer II)" :
                           s.audioStreamType == 0x04 ? " (MPEG-2 audio)" : "") : "",
           s.haveAux ? "sí" : "no");
    if (s.haveSeq)
        printf("  Vídeo: %dx%d  %.2f fps  ~%.1f Mbit/s\n",
               s.width, s.height, s.frameRate, s.bitRate / 1e6);
    else
        printf("  Vídeo: cabecera de secuencia no encontrada\n");
    printf("  Cuadros codificados (picture_header): %llu\n", s.pictures);
    printf("  GOPs: %llu\n", s.gops);
    if (s.haveSeq && s.frameRate > 0)
        printf("  Duración estimada: %s (%.3f s)\n", FormatDuration(seconds).c_str(), seconds);
    else
        printf("  Duración estimada: desconocida\n");

    char d1[32], t1[24], d2[32], t2[24];
    if (haveFirst) FormatMeta(firstMeta, d1, sizeof d1, t1, sizeof t1);
    else { snprintf(d1, sizeof d1, "(sin fecha/hora)"); snprintf(t1, sizeof t1, "--:--:--:--"); }
    if (haveFirstTc) snprintf(t1, sizeof t1, "%02d:%02d:%02d:%02d", firstTc.tcH, firstTc.tcM, firstTc.tcS, firstTc.tcF);
    else snprintf(t1, sizeof t1, "--:--:--:--");
    if (haveLast) FormatMeta(lastMeta, d2, sizeof d2, t2, sizeof t2);
    else { snprintf(d2, sizeof d2, "(sin fecha/hora)"); snprintf(t2, sizeof t2, "--:--:--:--"); }

    printf("  Primera fecha/hora: %s\n", d1);
    printf("  Primer timecode:    %s\n", t1);
    printf("  Última fecha/hora:  %s\n", d2);
    printf("  Último timecode:    %s\n", t2);

    char hex[65];
    if (Sha256File(path, hex))
        printf("  SHA-256: %s\n", hex);
    else
        printf("  SHA-256: ERROR al leer el archivo\n");

    int rc;
    if (packets == 0 || s.pictures == 0)
    {
        printf("  Resultado: INVÁLIDO (no se encontraron cuadros de vídeo MPEG-2)\n");
        rc = 1;
    }
    else if (syncErrors > 0 || rest > 0 || s.ccErrors > 0)
    {
        printf("  Resultado: VÁLIDO CON ADVERTENCIAS (errores de sincronismo, continuidad o bytes sobrantes)\n");
        rc = 2;
    }
    else
    {
        printf("  Resultado: VÁLIDO\n");
        rc = 0;
    }
    return rc;
}

static int CmdValidar(const char *path, const std::string &forcedFormat)
{
    FILE *f = fopen(path, "rb");
    if (!f)
    {
        Info("error: no se puede abrir '%s': %s", path, strerror(errno));
        return 1;
    }
    if (fseeko(f, 0, SEEK_END) != 0)
    {
        Info("error: no se puede leer el tamaño de '%s'", path);
        fclose(f);
        return 1;
    }
    unsigned long long fileSize = (unsigned long long)ftello(f);
    fseeko(f, 0, SEEK_SET);

    unsigned char head[189] = { 0 };
    size_t n = fread(head, 1, sizeof(head), f);
    fseeko(f, 0, SEEK_SET);

    printf("======================================================================\n");
    printf("VALIDACIÓN DE ARCHIVO\n");
    printf("Archivo: %s\n", path);
    printf("======================================================================\n");

    int rc = 1;
    bool esDv  = (n >= 3 && head[0] == 0x1f && head[1] == 0x07 && head[2] == 0x00);
    bool esTs  = (n >= 1 && head[0] == 0x47 && (n < 189 || head[188] == 0x47));

    if (forcedFormat == "dv")
        rc = ValidateDvFile(f, fileSize, path, true);
    else if (forcedFormat == "hdv")
        rc = ValidateTsFile(f, fileSize, path, true);
    else if (esDv)
        rc = ValidateDvFile(f, fileSize, path, true);
    else if (esTs)
        rc = ValidateTsFile(f, fileSize, path, true);
    else
    {
        printf("  ERROR: no se reconoce el formato (ni cabecera DV 1F 07 00 ni TS 0x47/188).\n");
        rc = 1;
    }

    fclose(f);
    fflush(stdout);
    return rc;
}

// ---------------------------------------------------------------------------
// Comando list
// ---------------------------------------------------------------------------
static int CmdList()
{
    AVCDeviceController *controller = nullptr;
    if (CreateAVCDeviceController(&controller, nullptr, nullptr) != kIOReturnSuccess || !controller)
    {
        Info("error: no se pudo crear el controlador de dispositivos AVC (¿falta el driver FireWire?)");
        return 1;
    }

    WaitForDevices(controller, 2500);

    CFIndex count = CFArrayGetCount(controller->avcDeviceArray);
    printf("======================================================================\n");
    printf("CÁMARAS / GRABADORAS FIREWIRE DETECTADAS: %ld\n", (long)count);
    printf("======================================================================\n");
    if (count == 0)
    {
        printf("No se encontró ningún dispositivo AV/C por FireWire.\n");
        printf("Comprueba:\n");
        printf("  - que la cámara está encendida y en modo VTR/PLAY;\n");
        printf("  - que el cable FireWire está conectado (en estos Mac es el puerto integrado);\n");
        printf("  - que no hay otro programa usando la cámara (iMovie, Final Cut, QuickTime…).\n");
    }
    else
    {
        for (CFIndex i = 0; i < count; i++)
        {
            AVCDevice *d = (AVCDevice *)CFArrayGetValueAtIndex(controller->avcDeviceArray, i);
            printf("  [%ld] %s\n", (long)i, d->deviceName[0] ? d->deviceName : "Desconocido");
            printf("       Fabricante:      %s\n", d->vendorName[0] ? d->vendorName : "?");
            printf("       GUID:            0x%016llX\n", (unsigned long long)d->guid);
            printf("       Formato (cap.):  %s\n", FormatName(d));
            printf("       Subunidad cinta: %s   FCP: %s   Entradas/Salidas: %u/%u\n",
                   d->hasTapeSubunit ? "sí" : "no",
                   d->supportsFCP ? "sí" : "no",
                   (unsigned)d->numInputPlugs, (unsigned)d->numOutputPlugs);
            printf("       Conectada:       %s\n", d->isAttached ? "sí" : "no");
            printf("\n");
        }
    }
    fflush(stdout);

    DestroyAVCDeviceController(controller);
    return count > 0 ? 0 : 2;
}

// ---------------------------------------------------------------------------
// Comando info
// ---------------------------------------------------------------------------
static int CmdInfo(UInt64 guid, bool json)
{
    AVCDeviceController *controller = nullptr;
    if (CreateAVCDeviceController(&controller, nullptr, nullptr) != kIOReturnSuccess || !controller)
    {
        Info("error: no se pudo crear el controlador de dispositivos AVC");
        return 1;
    }
    WaitForDevices(controller, 2500);

    AVCDevice *dev = SelectDevice(controller, guid);
    if (!dev)
    {
        Info("No se encontró el dispositivo solicitado.");
        DestroyAVCDeviceController(controller);
        return 2;
    }

    dev->discoverAVCDeviceCapabilities();

    if (!json)
    {
        printf("======================================================================\n");
        printf("INFORMACIÓN DE LA CÁMARA / GRABADORA\n");
        printf("======================================================================\n");
        printf("  Dispositivo:     %s\n", dev->deviceName[0] ? dev->deviceName : "Desconocido");
        printf("  Fabricante:      %s\n", dev->vendorName[0] ? dev->vendorName : "?");
        printf("  GUID:             0x%016llX\n", (unsigned long long)dev->guid);
        printf("  Formato (cap.):  %s\n", FormatName(dev));
        if (dev->isMPEGDevice) printf("  Modo MPEG:       0x%02X\n", dev->mpegMode);
        if (dev->isDVDevice)   printf("  Modo DV:         0x%02X\n", dev->dvMode);
        printf("  Subunidad cinta: %s\n", dev->hasTapeSubunit ? "sí" : "no");
        printf("  Soporta FCP:     %s\n", dev->supportsFCP ? "sí" : "no");
        printf("  Plugs de salida: %u\n", (unsigned)dev->numOutputPlugs);
    }

    bool openOk = false;
    DetectedFormat op = kFmtUnknown;
    UInt8 opDvMode = 0xFF;
    UInt32 rawSignalFormat = 0;
    bool haveTc = false;
    bool haveTcRaw = false;
    long tcSec = 0;
    char tcRaw[32] = { 0 };
    IOReturn openResult = dev->openDevice(DeviceMessageProc, nullptr);
    if (openResult == kIOReturnSuccess)
    {
        openOk = true;
        op = ReadOutputPlugFormat(dev, 0, &opDvMode, &rawSignalFormat);
        haveTcRaw = ReadTimecode(dev, tcRaw, sizeof(tcRaw));
        haveTc = ReadTapeTcSeconds(dev, &tcSec);
        dev->closeDevice();
        if (!json)
        {
            if (op == kFmtDV && opDvMode != 0xFF)
                printf("  Plug de salida 0: DV (modo 0x%02X, bruto 0x%08X)\n", opDvMode, (unsigned)rawSignalFormat);
            else
                printf("  Plug de salida 0: %s\n", DetectedFormatName(op));

            if (haveTcRaw)
                printf("  Timecode actual:  %s\n", tcRaw);
            else
                printf("  Timecode actual:  --:--:-- (cinta en blanco o sin timecode)\n");
        }
    }
    else if (!json)
    {
        printf("  Apertura: FALLÓ (0x%08X)\n", (unsigned)openResult);
        printf("  ¿Otro programa está usando la cámara o falta permiso de cámara?\n");
    }

    if (json)
    {
        char guidBuf[32];
        snprintf(guidBuf, sizeof(guidBuf), "0x%016llX", (unsigned long long)dev->guid);
        printf("{");
        printf("\"device\":\"%s\"", JsonEscape(dev->deviceName[0] ? dev->deviceName : "Desconocido").c_str());
        printf(",\"guid\":\"%s\"", guidBuf);
        printf(",\"vendor\":\"%s\"", JsonEscape(dev->vendorName[0] ? dev->vendorName : "?").c_str());
        printf(",\"format\":\"%s\"", JsonEscape(FormatName(dev)).c_str());
        printf(",\"tape_subunit\":%s", JsonBool(dev->hasTapeSubunit));
        printf(",\"open\":%s", JsonBool(openOk));
        if (!openOk)
            printf(",\"open_error\":\"0x%08X\"", (unsigned)openResult);
        printf(",\"output_plug_0\":\"%s\"", JsonEscape(DetectedFormatName(op)).c_str());
        printf(",\"timecode_readable\":%s", JsonBool(haveTc));
        if (haveTc)
        {
            char pos[16];
            long s = tcSec;
            snprintf(pos, sizeof(pos), "%02ld:%02ld:%02ld", s / 3600, (s / 60) % 60, s % 60);
            printf(",\"timecode\":\"%s\"", pos);
        }
        else
        {
            printf(",\"timecode\":null");
        }
        printf("}\n");
    }

    fflush(stdout);
    DestroyAVCDeviceController(controller);
    return 0;
}

// ---------------------------------------------------------------------------
// Línea de estado en vivo
// ---------------------------------------------------------------------------
static void PrintLiveStatus(CaptureState &st, double startMono)
{
    tapecap::TapeMeta m;
    tapecap::HdvStats s;
    bool haveMeta = false, haveStats = false;
    {
        std::lock_guard<std::mutex> lk(st.metaMutex);
        haveMeta = st.haveLatestMeta;
        if (haveMeta) m = st.latestMeta;
        haveStats = st.haveHdvStats;
        if (haveStats) s = st.hdvStats;
    }
    char tcbuf[16]  = "--:--:--:--";
    char recbuf[24] = "------------------";
    if (haveMeta && m.haveTc)
        snprintf(tcbuf, sizeof(tcbuf), "%02d:%02d:%02d:%02d", m.tcH, m.tcM, m.tcS, m.tcF);
    if (haveMeta && m.haveDate)
        snprintf(recbuf, sizeof(recbuf), "%04d-%02d-%02d %02d:%02d:%02d",
                 m.year, m.month, m.day, m.hour, m.minute, m.second);

    unsigned long long errs = st.isHdv ? (haveStats ? s.ccErrors : 0)
                                       : st.dropped.load() + st.wrongMode.load();
    unsigned long long frames = st.isHdv ? (haveStats ? s.pictures : 0)
                                         : st.framesOrPackets.load();
    long el = (long)(NowMono() - startMono);
    std::string sz = HumanSize(st.bytesWritten.load());
    fprintf(stderr, "\r  tc %s   rec %s   %s   %llu fr   err %llu   (%ld:%02ld)        ",
            tcbuf, recbuf, sz.c_str(), frames, errs, el / 60, el % 60);
    fflush(stderr);
}

static void ClearStatusLine()
{
    if (isatty(fileno(stderr)))
        fprintf(stderr, "\r%100s\r", "");
}

static bool AnnounceHdvStreams(const CaptureState &st)
{
    tapecap::HdvStats s;
    if (!st.getHdvStats(&s) || !s.haveStreams) return false;

    const char *audioName = s.audioStreamType == 0x03 ? "MPEG-1 Layer II"
                          : s.audioStreamType == 0x04 ? "MPEG-2 audio"
                          : "audio";
    std::string line = "  Flujos:  ";
    line += s.haveVideo ? "video" : "(sin video)";
    if (s.haveAudio) { line += " + audio ("; line += audioName; line += ")"; }
    else             { line += " + (sin audio en el PMT)"; }
    line += s.haveAux ? " + AUX de timecode" : " + (sin AUX de timecode)";
    ClearStatusLine();
    Info("%s", line.c_str());
    return true;
}

static bool AnnounceHdvVideo(const CaptureState &st)
{
    tapecap::HdvStats s;
    if (!st.getHdvStats(&s) || !s.haveSeq) return false;

    char line[128];
    int n = snprintf(line, sizeof(line), "  Vídeo:    %dx%d", s.width, s.height);
    if (s.frameRate > 0)
        n += snprintf(line + n, sizeof(line) - n, "  %.2f fps", s.frameRate);
    if (s.bitRate > 0)
        snprintf(line + n, sizeof(line) - n, "  ~%.1f Mbit/s", s.bitRate / 1e6);
    ClearStatusLine();
    Info("%s", line);
    return true;
}

// ---------------------------------------------------------------------------
// Comando capturar
// ---------------------------------------------------------------------------
struct CaptureOptions
{
    UInt64       guid        = 0;
    std::string  format      = "auto";   // auto | dv | hdv
    std::string  outPath;                // ruta de salida (obligatoria)
    int          durationSec = 60;       // 60 s por defecto para la prueba
    int          eotTimeoutMs = 0;       // 0 = no parar por silencio (cinta con leader en blanco)
    bool         control     = true;
    bool         verbose     = false;
};

static int CmdCapturar(const CaptureOptions &opt)
{
    if (opt.outPath.empty())
    {
        Info("error: falta --salida <archivo> (o la ruta como último argumento)");
        return 2;
    }

    CaptureState st;
    st.verbose = opt.verbose;
    const int eotTimeoutMs = opt.eotTimeoutMs;

    // Se escribe primero en .part; solo se renombra al cerrar correctamente.
    const std::string partPath = opt.outPath + ".part";
    st.out = fopen(partPath.c_str(), "wb");
    if (!st.out)
    {
        Info("error: no se puede crear '%s': %s", partPath.c_str(), strerror(errno));
        return 1;
    }
    static char ioBuffer[4 * 1024 * 1024];
    setvbuf(st.out, ioBuffer, _IOFBF, sizeof(ioBuffer));

    auto cleanupOut = [&]()
    {
        if (st.out)
        {
            fclose(st.out);
            st.out = nullptr;
            if (st.bytesWritten.load() == 0)
                remove(partPath.c_str());
        }
    };

    // Espacio libre antes de empezar
    {
        unsigned long long freeBytes = 0;
        std::string fsType;
        if (FreeBytesAtPath(opt.outPath, &freeBytes, &fsType))
        {
            Info("Disco de destino: %s libres (sistema de archivos: %s)",
                 HumanSize(freeBytes).c_str(), fsType.c_str());
            if (fsType == "msdos")
                Info("aviso: el destino parece FAT32 (límite de 4 GB por archivo); usa un disco HFS+ o APFS.");
        }
    }

    StringLogger logger(FrameworkLog);
    AVCDeviceController *controller = nullptr;
    if (CreateAVCDeviceController(&controller, nullptr, nullptr) != kIOReturnSuccess || !controller)
    {
        Info("error: no se pudo crear el controlador de dispositivos AVC (¿driver FireWire ausente?)");
        cleanupOut();
        return 1;
    }
    WaitForDevices(controller, 3000);

    AVCDevice *dev = SelectDevice(controller, opt.guid);
    if (!dev)
    {
        Info("error: no se encontró ninguna cámara/grabadora DV/HDV. Prueba primero: sonda list");
        DestroyAVCDeviceController(controller);
        cleanupOut();
        return 2;
    }

    dev->discoverAVCDeviceCapabilities();

    if (dev->openDevice(DeviceMessageProc, nullptr) != kIOReturnSuccess)
    {
        Info("error: no se pudo abrir el dispositivo '%s'.", dev->deviceName);
        Info("       Puede que otro programa esté usando la cámara o que falte permiso de cámara.");
        DestroyAVCDeviceController(controller);
        cleanupOut();
        return 1;
    }

    const std::string deviceLabel = dev->deviceName[0] ? dev->deviceName : "Desconocido";
    Info("Dispositivo: %s (GUID 0x%016llX)", deviceLabel.c_str(), (unsigned long long)dev->guid);

    // Decidir DV vs HDV
    bool useHdv = false;
    bool playStarted = false;
    if (opt.format == "dv")       useHdv = false;
    else if (opt.format == "hdv") useHdv = true;
    else
    {
        DetectedFormat det = DetectFormat(dev);
        if (det == kFmtUnknown && opt.control)
        {
            Info("El formato aún no está reportado: se inicia la reproducción para detectarlo…");
            if (SendTransportOrWarn(dev, kAVCTapePlayOpcode, kTapePlayForward, "PLAY"))
            {
                playStarted = true;
                usleep(1500 * 1000);
                det = DetectFormat(dev);
            }
        }
        if (det == kFmtHDV)      useHdv = true;
        else if (det == kFmtDV)  useHdv = false;
        else
        {
            Info("error: no se pudo detectar automáticamente el formato del flujo.");
            Info("       Pon la cámara en modo Play/VTR o fuerza: --formato dv  /  --formato hdv");
            if (playStarted) SendTransportOrWarn(dev, kAVCTapeWindOpcode, kTapeWindStop, "STOP");
            dev->closeDevice();
            DestroyAVCDeviceController(controller);
            cleanupOut();
            return 2;
        }
    }

    st.isHdv = useHdv;
    const char *extEsperada = useHdv ? "m2t" : "dv";
    Info("Formato a capturar: %s (se escribe %s sin modificar)",
         useHdv ? "HDV — MPEG-2 TS bruto" : "DV/Digital8 — DIF bruto",
         useHdv ? ".m2t" : ".dv");
    Info("Salida: %s  (temporal: %s)", opt.outPath.c_str(), partPath.c_str());
    Info("Duración pedida: %d s.  Destino recomendado: .%s", opt.durationSec, extEsperada);

    // Receptor
    AVCDeviceStream *stream = nullptr;
    if (useHdv)
    {
        stream = dev->CreateMPEGReceiverForDevicePlug(0, MpegDataProc, &st, nullptr, &st, &logger);
        if (stream && stream->pMPEGReceiver && eotTimeoutMs > 0)
            stream->pMPEGReceiver->registerNoDataNotificationCallback(NoDataProc, &st, (UInt32)eotTimeoutMs);
    }
    else
    {
        UInt8 dvMode = dev->dvMode;
        UInt8 opDvMode = 0xFF;
        if (ReadOutputPlugFormat(dev, 0, &opDvMode) == kFmtDV && opDvMode != 0xFF)
        {
            if (dvMode != opDvMode)
                Info("Modo DV: se usa el del plug de salida 0x%02X en lugar del de la cámara 0x%02X.",
                     opDvMode, dvMode);
            dvMode = opDvMode;
        }
        if (dvMode == 0xFF)
        {
            dvMode = kDVModeSD_525_60;  // 0x00
            Info("aviso: modo DV desconocido; se asume NTSC SD (DV25, 525/60).");
        }
        stream = dev->CreateDVReceiverForDevicePlug(0, DvFrameProc, &st, nullptr, &st, &logger,
                                                    kCyclesPerDVReceiveSegment * 2,
                                                    kNumDVReceiveSegments, dvMode);
        if (stream && stream->pDVReceiver && eotTimeoutMs > 0)
            stream->pDVReceiver->registerNoDataNotificationCallback(NoDataProc, &st, (UInt32)eotTimeoutMs);
    }
    if (!stream)
    {
        Info("error: no se pudo crear el flujo de recepción en el plug de salida 0.");
        dev->closeDevice();
        DestroyAVCDeviceController(controller);
        cleanupOut();
        return 1;
    }

    signal(SIGINT, HandleSignal);
    signal(SIGTERM, HandleSignal);

    if (opt.control && !playStarted)
        SendTransportOrWarn(dev, kAVCTapePlayOpcode, kTapePlayForward, "PLAY");

    if (dev->StartAVCDeviceStream(stream) != kIOReturnSuccess)
    {
        Info("error: no se pudo iniciar la recepción isócrona.");
        if (opt.control) SendTransportOrWarn(dev, kAVCTapeWindOpcode, kTapeWindStop, "STOP");
        dev->DestroyAVCDeviceStream(stream);
        dev->closeDevice();
        DestroyAVCDeviceController(controller);
        cleanupOut();
        return 1;
    }

    Info("Capturando… pulsa Ctrl-C para detener o espera a que termine la duración.");
    const double startMono = NowMono();
    const bool showProgress = isatty(fileno(stderr));
    bool announcedStreams = false;
    bool announcedVideo   = false;
    const char *reason = "detenida";
    double lastStatus = 0.0;

    while (true)
    {
        usleep(50 * 1000);
        double elapsed = NowMono() - startMono;

        if (gStopRequested.load())
        {
            reason = st.writeError ? "error de escritura"
                   : (gDeviceGone.load() ? "dispositivo desconectado" : "interrumpida por el usuario");
            break;
        }
        if (gNoData.load())
        {
            reason = "sin datos (¿fin de cinta?)";
            break;
        }
        if (opt.durationSec > 0 && elapsed >= (double)opt.durationSec)
        {
            reason = "duración alcanzada";
            break;
        }

        if (st.isHdv && !announcedStreams) announcedStreams = AnnounceHdvStreams(st);
        if (st.isHdv && !announcedVideo)   announcedVideo   = AnnounceHdvVideo(st);

        if (showProgress && elapsed - lastStatus >= 0.25)
        {
            PrintLiveStatus(st, startMono);
            lastStatus = elapsed;
        }
    }
    if (showProgress) fputc('\n', stderr);
    const double captureSeconds = NowMono() - startMono;

    // Cierre ordenado
    dev->StopAVCDeviceStream(stream);
    if (opt.control) SendTransportOrWarn(dev, kAVCTapeWindOpcode, kTapeWindStop, "STOP");
    dev->DestroyAVCDeviceStream(stream);
    dev->closeDevice();
    DestroyAVCDeviceController(controller);

    fflush(st.out);
    fsync(fileno(st.out));
    fclose(st.out);
    st.out = nullptr;

    const unsigned long long bytes = st.bytesWritten.load();
    if (bytes == 0)
    {
        remove(partPath.c_str());
        Info("error: no se recibieron datos (%s). No se creó ningún archivo.", reason);
        return 1;
    }
    if (st.writeError)
    {
        Info("error: fallo de escritura durante la captura (%s). Se conserva '%s' con %llu bytes.",
             reason, partPath.c_str(), bytes);
        return 1;
    }

    if (rename(partPath.c_str(), opt.outPath.c_str()) != 0)
    {
        Info("error: no se pudo renombrar '%s' a '%s': %s",
             partPath.c_str(), opt.outPath.c_str(), strerror(errno));
        return 1;
    }

    // Resumen final
    tapecap::HdvStats hs;
    bool haveHs = st.getHdvStats(&hs);
    unsigned long long freeAfter = 0;
    std::string fsAfter;
    bool haveFree = FreeBytesAtPath(opt.outPath, &freeAfter, &fsAfter);

    printf("\n======================================================================\n");
    printf("RESUMEN DE LA CAPTURA\n");
    printf("======================================================================\n");
    printf("  Dispositivo: %s\n", deviceLabel.c_str());
    printf("  Formato: %s\n", useHdv ? "HDV — MPEG-2 TS bruto (.m2t)" : "DV/Digital8 — DIF bruto (.dv)");
    printf("  Archivo: %s\n", opt.outPath.c_str());
    printf("  Motivo de parada: %s\n", reason);
    printf("  Duración medida: %.3f s\n", captureSeconds);
    printf("  Bytes escritos: %llu (%s)\n", bytes, HumanSize(bytes).c_str());
    if (useHdv)
    {
        printf("  Paquetes TS recibidos: %llu\n", st.framesOrPackets.load());
        if (haveHs)
        {
            printf("  Cuadros codificados: %llu   GOPs: %llu\n", hs.pictures, hs.gops);
            printf("  Errores de continuidad (CC): %llu\n", hs.ccErrors);
            printf("  Flujos: video=%s audio=%s AUX-timecode=%s\n",
                   hs.haveVideo ? "sí" : "no", hs.haveAudio ? "sí" : "no", hs.haveAux ? "sí" : "no");
        }
    }
    else
    {
        printf("  Fotogramas DV recibidos: %llu\n", st.framesOrPackets.load());
        printf("  Fotogramas DV corruptos/descartados: %llu\n", st.dropped.load());
        printf("  Paquetes con modo DV distinto: %llu\n", st.wrongMode.load());
    }
    if (haveFree)
        printf("  Espacio libre después de capturar: %s\n", HumanSize(freeAfter).c_str());
    printf("\n");

    // Validación automática del archivo recién escrito (solo lectura).
    int vrc = CmdValidar(opt.outPath.c_str(), useHdv ? "hdv" : "dv");
    printf("\nCódigo de validación: %d (0=válido, 2=válido con advertencias, 1=inválido)\n", vrc);
    fflush(stdout);
    return 0;
}

// ---------------------------------------------------------------------------
// Ayuda
// ---------------------------------------------------------------------------
static void Usage(FILE *f)
{
    fprintf(f,
"TapePreserve · sonda %s — prueba mínima de captura DV/HDV por FireWire en macOS\n"
"\n"
"USO:\n"
"  sonda list\n"
"  sonda info     [--guid <hex>] [--json]\n"
"  sonda capturar [opciones] --salida <archivo>\n"
"  sonda validar  <archivo> [--formato auto|dv|hdv]\n"
"  sonda --help | --version\n"
"\n"
"OPCIONES DE 'capturar':\n"
"  --guid <hex>          Elegir dispositivo por GUID (por defecto: primera cámara DV/HDV)\n"
"  --formato <fmt>      auto | dv | hdv          (por defecto: auto)\n"
"  --segundos <N>       Detener después de N segundos (por defecto: 60)\n"
"  --salida <archivo>   Archivo de salida (obligatorio; también como último argumento)\n"
"  --eot-timeout <ms>   Parar tras este silencio; 0 lo desactiva (por defecto: 0)\n"
"  --no-control         No enviar PLAY/STOP por AV/C (controla la cámara a mano)\n"
"  -v, --verbose        Mostrar el registro interno de AVCVideoServices\n"
"\n"
"EJEMPLOS:\n"
"  ./build/sonda list\n"
"  ./build/sonda info\n"
"  ./build/sonda capturar --segundos 60 --formato auto --salida ~/PruebasCintas/prueba_dv.dv\n"
"  ./build/sonda capturar --segundos 60 --formato auto --salida ~/PruebasCintas/prueba_hdv.m2t\n"
"  ./build/sonda validar ~/PruebasCintas/prueba_dv.dv\n"
"\n"
"Al capturar se escribe primero un archivo .part y solo se renombra al cerrar bien.\n"
"El flujo se guarda exactamente como sale de la cámara: no se recodifica ni se demuxea.\n"
"\n"
"Códigos de salida de 'validar': 0 = válido, 2 = válido con advertencias, 1 = inválido.\n",
    kSondaVersion);
}

static const char *NextArg(int argc, char **argv, int &i, const char *name)
{
    if (i + 1 >= argc)
    {
        Info("error: la opción %s requiere un valor", name);
        exit(2);
    }
    return argv[++i];
}

int main(int argc, char **argv)
{
    if (argc < 2)
    {
        Usage(stderr);
        return 2;
    }

    std::string cmd = argv[1];

    if (cmd == "--help" || cmd == "-h" || cmd == "help" || cmd == "ayuda")
    {
        Usage(stdout);
        return 0;
    }
    if (cmd == "--version" || cmd == "-V")
    {
        printf("TapePreserve sonda %s\n", kSondaVersion);
        return 0;
    }

    if (cmd == "list" || cmd == "listar")
        return CmdList();

    if (cmd == "info" || cmd == "informacion")
    {
        UInt64 guid = 0;
        bool json = false;
        for (int i = 2; i < argc; i++)
        {
            std::string a = argv[i];
            if (a == "--guid")        guid = ParseGuid(NextArg(argc, argv, i, "--guid"));
            else if (a == "--json")   json = true;
            else if (a == "-v" || a == "--verbose") gVerboseLog = true;
            else { Info("error: opción desconocida para 'info': %s", a.c_str()); return 2; }
        }
        return CmdInfo(guid, json);
    }

    if (cmd == "capturar" || cmd == "capture")
    {
        CaptureOptions opt;
        for (int i = 2; i < argc; i++)
        {
            std::string a = argv[i];
            if (a == "--guid")             opt.guid = ParseGuid(NextArg(argc, argv, i, "--guid"));
            else if (a == "--formato" || a == "--format")
            {
                opt.format = NextArg(argc, argv, i, "--formato");
            }
            else if (a == "--segundos" || a == "--duration")
            {
                opt.durationSec = atoi(NextArg(argc, argv, i, "--segundos"));
            }
            else if (a == "--salida" || a == "--output")
            {
                opt.outPath = NextArg(argc, argv, i, "--salida");
            }
            else if (a == "--eot-timeout")
            {
                opt.eotTimeoutMs = atoi(NextArg(argc, argv, i, "--eot-timeout"));
                if (opt.eotTimeoutMs < 0) opt.eotTimeoutMs = 0;
            }
            else if (a == "--no-control")  opt.control = false;
            else if (a == "-v" || a == "--verbose") { opt.verbose = true; gVerboseLog = true; }
            else if (!a.empty() && a[0] == '-' && a != "-")
            {
                Info("error: opción desconocida para 'capturar': %s", a.c_str());
                return 2;
            }
            else
            {
                if (!opt.outPath.empty())
                {
                    Info("error: se indicaron varias rutas de salida");
                    return 2;
                }
                opt.outPath = a;
            }
        }
        if (opt.format != "auto" && opt.format != "dv" && opt.format != "hdv")
        {
            Info("error: --formato debe ser auto, dv o hdv");
            return 2;
        }
        if (opt.durationSec <= 0)
        {
            Info("error: --segundos debe ser mayor que 0");
            return 2;
        }
        if (opt.outPath.empty())
        {
            Info("error: falta --salida <archivo>");
            return 2;
        }
        return CmdCapturar(opt);
    }

    if (cmd == "validar" || cmd == "validate")
    {
        std::string path;
        std::string fmt = "auto";
        for (int i = 2; i < argc; i++)
        {
            std::string a = argv[i];
            if (a == "--formato" || a == "--format") fmt = NextArg(argc, argv, i, "--formato");
            else if (!a.empty() && a[0] == '-' && a != "-")
            {
                Info("error: opción desconocida para 'validar': %s", a.c_str());
                return 2;
            }
            else if (path.empty()) path = a;
            else { Info("error: 'validar' acepta un solo archivo"); return 2; }
        }
        if (path.empty()) { Info("error: falta el archivo a validar"); return 2; }
        if (fmt != "auto" && fmt != "dv" && fmt != "hdv")
        {
            Info("error: --formato debe ser auto, dv o hdv");
            return 2;
        }
        return CmdValidar(path.c_str(), fmt);
    }

    Info("error: comando desconocido '%s'", cmd.c_str());
    Usage(stderr);
    return 2;
}
