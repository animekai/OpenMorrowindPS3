//
// ps3_log.cpp — Telemetría AGRESIVA completa para OpenMorrowind PS3.
// "Tus ojos" en el PS3: cada vertex, batch, textura, comando RSX, stick, frame,
// memoria. Nada se oculta. fflush tras cada línea para sobrevivir a cuelgues.
//

#include "ps3_log.h"
#include "ps3_memory.h"

#include <cstdio>
#include <stdio.h>
#include <cstdarg>
#include <ctime>
#include <cstring>
#include <malloc.h>
#include <unistd.h>
#include <fcntl.h>
#include <sys/stat.h>
#include <sysutil/sysutil.h>
#include <sys/systime.h>

// ============================================================================
// Variables globales
// ============================================================================
static FILE *g_logFile = NULL;
static int g_diagFd = -1;
int g_logEnabled = 1;
char g_currentStage[64] = STAGE_BOOT;
static uint64_t g_bootTimeUs = 0;
static int g_frameCount = 0;
uint32_t g_frameCounter = 0;

// Nombre del PKG (inyectado desde el Makefile)
#ifndef OPENMORROWIND_PKG_NAME
#define OPENMORROWIND_PKG_NAME "desconocido"
#endif

#ifndef FECHA_PKG_STRING
#define FECHA_PKG_STRING "desconocida"
#endif

// ============================================================================
// Timestamp HH:MM:SS.mmm
// ============================================================================
static void ps3LogTimestamp(char *buf, size_t bufSize)
{
    time_t now = time(NULL);
    struct tm *t = localtime(&now);
    if (t) {
        sprintf(buf, "%02d:%02d:%02d", t->tm_hour, t->tm_min, t->tm_sec);
    } else {
        sprintf(buf, "00:00:00");
    }
}

// ============================================================================
// Tiempo transcurrido desde el boot (ms)
// ============================================================================
static uint64_t ps3LogElapsedMs(void)
{
    uint64_t now = sysGetSystemTime();
    return (now - g_bootTimeUs) / 1000ULL;
}

// ============================================================================
// Escribir al archivo de log con flush (sobrevive a cuelgues)
// ============================================================================
static void ps3LogWriteFile(const char *line)
{
    if (!g_logFile) return;
    fprintf(g_logFile, "%s", line);
    fprintf(g_logFile, "\n");
    fflush(g_logFile);
}

// ============================================================================
// Diagnóstico de emergencia (raw, sin stdio buffering)
// ============================================================================
static void ps3DiagWriteRaw(const char *msg)
{
    if (g_diagFd >= 0) {
        size_t len = strlen(msg);
        write(g_diagFd, msg, len);
    }
}

// ============================================================================
// ps3LogInit
// ============================================================================
void ps3LogInit(void)
{
    g_bootTimeUs = sysGetSystemTime();
    g_frameCount = 0;
    g_frameCounter = 0;

    g_logFile = fopen("/dev_hdd0/openmorrowindps3.log", "w");
    if (g_logFile) {
        fprintf(g_logFile, "=== OpenMorrowind PS3 Log (TELEMETRIA AGRESIVA) ===\n");
        fprintf(g_logFile, "PKG: %s\n", OPENMORROWIND_PKG_NAME);
        fprintf(g_logFile, "Build: %s\n", FECHA_PKG_STRING);
        fprintf(g_logFile, "Target: PS3 Cell PPU (Big-Endian), RSX/libtiny3D\n");
        fprintf(g_logFile, "Motor base: MWPSP (fork de MW3DS), Morrowind engine\n");
        fprintf(g_logFile, "LOG_CURRENT_LEVEL: DEBUG (telemetria completa)\n");
        fprintf(g_logFile, "===================================================\n");
        fflush(g_logFile);
    }

    g_diagFd = open("/dev_hdd0/openmorrowindps3_diag.log",
                    O_WRONLY | O_CREAT | O_APPEND, 0644);
    if (g_diagFd >= 0) {
        char diagMsg[256];
        sprintf(diagMsg,
                 "=== DIAG EMERGENCIA INICIADO: %s ===\n",
                 OPENMORROWIND_PKG_NAME);
        write(g_diagFd, diagMsg, strlen(diagMsg));
    }

    ps3SetStage(STAGE_BOOT);

    ps3LogInfo("=== OpenMorrowind PS3 arranque ===");
    ps3LogInfo("PKG: %s", OPENMORROWIND_PKG_NAME);
    ps3LogInfo("Build fecha-hora: %s", FECHA_PKG_STRING);
    ps3LogInfo("Target: PS3 Cell PPU (Big-Endian), RSX/libtiny3D");
    ps3LogInfo("Motor base: MWPSP (fork de MW3DS), Morrowind engine");
    ps3LogInfo("Telemetria: AGRESIVA (DEBUG) — cada vertex, batch, textura, comando RSX");

    ps3MemoryReport();

    ps3DiagMsg("BOOT: log inicializado (telemetria agresiva)\n");
}

// ============================================================================
// ps3LogClose
// ============================================================================
void ps3LogClose(void)
{
    ps3LogInfo("=== OpenMorrowind PS3 salida limpia ===");
    ps3DiagMsg("SHUTDOWN: salida limpia\n");

    if (g_logFile) {
        fclose(g_logFile);
        g_logFile = NULL;
    }
    if (g_diagFd >= 0) {
        close(g_diagFd);
        g_diagFd = -1;
    }
}

// ============================================================================
// ps3LogLevel (el núcleo: escribe a archivo + diag raw)
// ============================================================================
void ps3LogLevel(int level, const char *fmt, ...)
{
    if (!g_logEnabled) return;

    const char *levelStr;
    switch (level) {
        case LOG_LEVEL_DEBUG:  levelStr = "DEBUG"; break;
        case LOG_LEVEL_INFO:   levelStr = "INFO "; break;
        case LOG_LEVEL_WARN:   levelStr = "WARN "; break;
        case LOG_LEVEL_ERROR:  levelStr = "ERROR"; break;
        case LOG_LEVEL_FATAL:  levelStr = "FATAL"; break;
        default:               levelStr = "???? "; break;
    }

    char timestamp[16];
    ps3LogTimestamp(timestamp, sizeof(timestamp));

    uint64_t elapsedMs = ps3LogElapsedMs();

    // Archivo principal (con flush)
    if (g_logFile) {
        fprintf(g_logFile, "[%s] [%s] [%llums] [%s] ",
                timestamp, levelStr, (unsigned long long)elapsedMs, g_currentStage);

        va_list ap;
        va_start(ap, fmt);
        vfprintf(g_logFile, fmt, ap);
        va_end(ap);

        fprintf(g_logFile, "\n");
        fflush(g_logFile);
    }

    // Diagnóstico de emergencia (raw)
    if (g_diagFd >= 0) {
        char diagBuf[768];
        int n = sprintf(diagBuf,
                         "[%s][%s][%llums][%s] ",
                         timestamp, levelStr,
                         (unsigned long long)elapsedMs, g_currentStage);
        if (n < 0 || n >= (int)sizeof(diagBuf)) n = (int)sizeof(diagBuf) - 1;
        va_list ap;
        va_start(ap, fmt);
        n += vsprintf(diagBuf + n, fmt, ap);
        va_end(ap);
        if (n < (int)sizeof(diagBuf)) {
            diagBuf[n++] = '\n';
            diagBuf[n] = '\0';
        } else {
            diagBuf[sizeof(diagBuf) - 2] = '\n';
            diagBuf[sizeof(diagBuf) - 1] = '\0';
        }
        write(g_diagFd, diagBuf, strlen(diagBuf));
    }
}

// ============================================================================
// ps3SetStage / ps3GetStage
// ============================================================================
void ps3SetStage(const char *stage)
{
    if (stage) {
        strncpy(g_currentStage, stage, sizeof(g_currentStage) - 1);
        g_currentStage[sizeof(g_currentStage) - 1] = '\0';
    }
}

const char *ps3GetStage(void)
{
    return g_currentStage;
}

// ============================================================================
// ps3DiagInit / ps3DiagWrite / ps3DiagMsg
// ============================================================================
void ps3DiagInit(void) {}
void ps3DiagWrite(const char *buf, int len)
{
    if (g_diagFd >= 0 && buf && len > 0) {
        write(g_diagFd, buf, (size_t)len);
    }
}
void ps3DiagMsg(const char *msg)
{
    if (g_diagFd >= 0 && msg) {
        write(g_diagFd, msg, strlen(msg));
    }
}

// ============================================================================
// Telemetría de assets
// ============================================================================
void ps3LogAssetLoad(const char *type, const char *path, int result)
{
    if (result >= 0) {
        ps3LogInfo("ASSET_LOAD OK: %s '%s'", type, path);
    } else {
        ps3LogError("ASSET_LOAD FAIL: %s '%s' (err=%d)", type, path, result);
    }
}

void ps3LogAssetLoadOK(const char *type, const char *path)
{
    ps3LogInfo("ASSET_LOAD OK: %s '%s'", type, path);
}

void ps3LogAssetLoadFail(const char *type, const char *path, int err)
{
    ps3LogError("ASSET_LOAD FAIL: %s '%s' (err=%d)", type, path, err);
}

// ============================================================================
// Telemetría de TEXTURAS
// ============================================================================
void ps3LogTextureBind(uint32_t unit, uint32_t texId, uint32_t offset,
                       uint32_t width, uint32_t height, uint32_t stride, uint32_t fmt)
{
    ps3LogDebug("TEXTURE_BIND: unit=%u texId=%u offset=%u w=%u h=%u stride=%u fmt=%u",
                unit, texId, offset, width, height, stride, fmt);
}

void ps3LogTextureLoad(const char *path, uint32_t texId, uint32_t width,
                       uint32_t height, uint32_t fmt, int ok)
{
    if (ok)
        ps3LogInfo("TEXTURE_LOAD OK: id=%u path='%s' %ux%u fmt=%u",
                   texId, path, width, height, fmt);
    else
        ps3LogError("TEXTURE_LOAD FAIL: id=%u path='%s'", texId, path);
}

void ps3LogTextureSkip(const char *reason)
{
    ps3LogWarn("TEXTURE_SKIP: %s", reason);
}

// ============================================================================
// Telemetría de VERTICES (cada vertex — "tus ojos" en la geometría)
// ============================================================================
void ps3LogVertex(uint32_t batchIdx, uint32_t vertexIdx,
                  float x, float y, float z,
                  float u, float v,
                  uint32_t color)
{
    ps3LogDebug("VERTEX: batch=%u vtx=%u pos=(%.3f,%.3f,%.3f) uv=(%.3f,%.3f) color=0x%08X",
                batchIdx, vertexIdx, x, y, z, u, v, color);
}

void ps3LogVertexBuffer(const uint8_t *vertices, int vertexCount, int vertexStride,
                        uint32_t batchIdx)
{
    ps3LogDebug("VERTEX_BUFFER: batch=%u verts=%u stride=%d bytesTotal=%u",
                batchIdx, (uint32_t)vertexCount, vertexStride,
                (uint32_t)(vertexCount * vertexStride));
    // Log de los primeros 8 y últimos 4 vertices para no llenar el log
    int showHead = vertexCount < 8 ? vertexCount : 8;
    int showTail = vertexCount < 4 ? 0 : 4;
    for (int i = 0; i < showHead; i++) {
        const uint8_t *v = vertices + (size_t)i * vertexStride;
        float x,y,z,u,vv;
        uint32_t c;
        memcpy(&x,v+0,4); memcpy(&y,v+4,4); memcpy(&z,v+8,4);
        memcpy(&u,v+12,4); memcpy(&vv,v+16,4);
        c = (uint32_t)v[23] | ((uint32_t)v[22]<<8) | ((uint32_t)v[21]<<16) | ((uint32_t)v[20]<<24);
        ps3LogDebug("  V[%d] pos=(%.3f,%.3f,%.3f) uv=(%.3f,%.3f) color=0x%08X",
                    i, x, y, z, u, vv, c);
    }
    if (showTail > 0) {
        int start = vertexCount - showTail;
        for (int i = 0; i < showTail; i++) {
            const uint8_t *v = vertices + (size_t)(start + i) * vertexStride;
            float x,y,z,u,vv;
            uint32_t c;
            memcpy(&x,v+0,4); memcpy(&y,v+4,4); memcpy(&z,v+8,4);
            memcpy(&u,v+12,4); memcpy(&vv,v+16,4);
            c = (uint32_t)v[23] | ((uint32_t)v[22]<<8) | ((uint32_t)v[21]<<16) | ((uint32_t)v[20]<<24);
            ps3LogDebug("  V[%d] pos=(%.3f,%.3f,%.3f) uv=(%.3f,%.3f) color=0x%08X",
                        start + i, x, y, z, u, vv, c);
        }
    }
}

// ============================================================================
// Telemetría de ÍNDICES / TRIÁNGULOS
// ============================================================================
void ps3LogIndex(uint32_t batchIdx, uint32_t triIdx,
                 uint16_t i0, uint16_t i1, uint16_t i2)
{
    ps3LogDebug("INDEX: batch=%u tri=%u idx=(%u,%u,%u)",
                batchIdx, triIdx, (uint32_t)i0, (uint32_t)i1, (uint32_t)i2);
}

// ============================================================================
// Telemetría de BATCH / DRAW
// ============================================================================
void ps3LogBatchStart(uint32_t batchIdx, uint32_t texIdx, uint32_t texId,
                      uint32_t numVertices, uint32_t numIndices,
                      uint32_t flags)
{
    ps3LogInfo("BATCH_START: batch=%u texIdx=%u texId=%u verts=%u indices=%u flags=0x%X tris=%u",
               batchIdx, texIdx, texId, numVertices, numIndices, flags, numIndices/3);
}

void ps3LogBatchEnd(uint32_t batchIdx, uint32_t trisDrawn, uint32_t vertsDrawn)
{
    ps3LogInfo("BATCH_END: batch=%u trisDrawn=%u vertsDrawn=%u", batchIdx, trisDrawn, vertsDrawn);
}

void ps3LogBatchSkip(uint32_t batchIdx, const char *reason)
{
    ps3LogWarn("BATCH_SKIP: batch=%u reason=%s", batchIdx, reason);
}

void ps3LogDrawMesh(uint32_t batchIdx, uint32_t vertexCount, int vertexStride,
                    uint32_t indexCount, uint32_t textureId, uint32_t flags)
{
    ps3LogInfo("DRAW_MESH: batch=%u verts=%u stride=%d indices=%u texId=%u flags=0x%X",
               batchIdx, vertexCount, vertexStride, indexCount, textureId, flags);
}

void ps3LogDrawCommand(const char *cmd, uint32_t arg1, uint32_t arg2, uint32_t arg3)
{
    ps3LogDebug("GPU_CMD: %s arg1=%u arg2=%u arg3=%u", cmd, arg1, arg2, arg3);
}

// ============================================================================
// Telemetría de CÁMARA / CONTROL (cada frame)
// ============================================================================
void ps3LogCamera(float ex, float ey, float ez,
                  float cx, float cy, float cz,
                  float yaw, float pitch, float fov)
{
    ps3LogDebug("CAMERA: eye=(%.2f,%.2f,%.2f) center=(%.2f,%.2f,%.2f) yaw=%.2f pitch=%.2f fov=%.2f",
                ex, ey, ez, cx, cy, cz, yaw, pitch, fov);
}

void ps3LogBounds(float minX, float minY, float minZ,
                  float maxX, float maxY, float maxZ)
{
    ps3LogInfo("BOUNDS: min=(%.2f,%.2f,%.2f) max=(%.2f,%.2f,%.2f) "
               "size=(%.2f,%.2f,%.2f)",
               minX, minY, minZ, maxX, maxY, maxZ,
               maxX-minX, maxY-minY, maxZ-minZ);
}

void ps3LogInputFrame(uint32_t frame, uint16_t buttons,
                      int16_t lx, int16_t ly, int16_t rx, int16_t ry)
{
    ps3LogDebug("INPUT_FRAME: frame=%u buttons=0x%04X L=(%d,%d) R=(%d,%d)",
                frame, (uint32_t)buttons, lx, ly, rx, ry);
}

// ============================================================================
// Telemetría de VIDEO / FRAMEBUFFER / RSX (lo que se ve en pantalla)
// ============================================================================
void ps3LogVideoFrame(uint32_t frame, uint32_t clearColor, uint32_t tris, uint32_t batches, uint64_t elapsedMs)
{
    ps3LogInfo("VIDEO_FRAME: frame=%u clearColor=0x%08X tris=%u batches=%u elapsedMs=%llu",
               frame, clearColor, tris, batches, (unsigned long long)elapsedMs);
}

void ps3LogGpuBlend(bool enabled, uint32_t src, uint32_t dst)
{
    ps3LogDebug("GPU_BLEND: enabled=%u src=%u dst=%u", enabled ? 1u : 0u, src, dst);
}

void ps3LogGpuScissor(uint32_t x, uint32_t y, uint32_t w, uint32_t h)
{
    ps3LogDebug("GPU_SCISSOR: x=%u y=%u w=%u h=%u", x, y, w, h);
}

void ps3LogGpuZBuffer(bool enabled, uint32_t func)
{
    ps3LogDebug("GPU_ZBUFFER: enabled=%u func=%u", enabled ? 1u : 0u, func);
}

void ps3LogFileRead(const char *path, uint32_t bytes, int ok)
{
    if (ok >= 0)
        ps3LogInfo("FILE_READ OK: '%s' %u bytes", path, bytes);
    else
        ps3LogError("FILE_READ FAIL: '%s'", path);
}

// ============================================================================
// Telemetría de MEMORIA / VRAM / GPU
// ============================================================================
void ps3LogMemoryDetailed(uint64_t frame)
{
    struct mallinfo mi = mallinfo();
    ps3LogInfo("MEM_DETAIL: frame=%llu arena=%luKiB usado=%luKiB libre=%luKiB "
               "blks=%lu ordblks=%lu",
               (unsigned long long)frame,
               (unsigned long)(mi.arena / 1024),
               (unsigned long)(mi.uordblks / 1024),
               (unsigned long)(mi.fordblks / 1024),
               (unsigned long)mi.smblks, (unsigned long)mi.ordblks);
}

void ps3LogVram(uint32_t used, uint32_t total)
{
    ps3LogInfo("VRAM: used=%uKiB total=%uKiB libre=%uKiB (%.1f%%)",
               used, total, total > used ? total - used : 0,
               total > 0 ? (100.0f * (float)(total - used) / (float)total) : 0.0f);
}

void ps3LogGpuState(const char *state, uint32_t value)
{
    ps3LogDebug("GPU_STATE: %s=%u", state, value);
}

void ps3LogFrameStart(uint32_t frame)
{
    g_frameCounter = frame;
    ps3LogDebug("FRAME_START: frame=%u", frame);
}

void ps3LogFrameEnd(uint32_t frame, uint32_t trisTotal, uint32_t batchesTotal)
{
    ps3LogInfo("FRAME_END: frame=%u trisTotal=%u batchesTotal=%u",
               frame, trisTotal, batchesTotal);
}

uint64_t ps3LogGetElapsedMs(void)
{
    return ps3LogElapsedMs();
}

// ============================================================================
// Log de input / audio (definiciones faltantes)
// ============================================================================
void ps3LogInputButton(const char *button, int pressed)
{
    if (pressed) {
        ps3LogDebug("INPUT: %s PRESSED", button);
    } else {
        ps3LogDebug("INPUT: %s RELEASED", button);
    }
}

void ps3LogAudioEvent(const char *event, int detail)
{
    ps3LogInfo("AUDIO: %s (detail=%d)", event, detail);
}

// ============================================================================
// ps3MemoryReport (para heartbeat)
// ============================================================================
void ps3MemoryReport(void)
{
    if (!g_logFile) return;
    struct mallinfo mi = mallinfo();
    ps3LogInfo("MEM: arena=%lu KiB usado=%lu KiB libre=%lu KiB",
               (unsigned long)(mi.arena / 1024),
               (unsigned long)(mi.uordblks / 1024),
               (unsigned long)(mi.fordblks / 1024));
}
