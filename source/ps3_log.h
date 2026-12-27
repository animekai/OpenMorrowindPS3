#pragma once
//
// ps3_log.h — Telemetría AGRESIVA completa para OpenMorrowind PS3.
// "Tus ojos" en el PS3: cada vertex, cada batch, cada textura, cada comando RSX,
// cada stick, cada frame, cada cambio de memoria. Nada se oculta.
// Patrones: OpenLara-PS3v1 + OpenTESArena-PS3 + OpenMW referencias.
//
// Niveles: DEBUG=0 (todo), INFO=1, WARN=2, ERROR=3, FATAL=4
// LOG_CURRENT_LEVEL = LOG_LEVEL_DEBUG  -> ver todo literalmente.
//

#ifndef PS3_LOG_H
#define PS3_LOG_H

#include <cstdint>
#include <cstdio>
#include <cstdarg>
#include <ctime>
#include <cstring>
#include <string>

#ifdef __cplusplus
extern "C" {
#endif

// ============================================================================
// Niveles de log (DEBUG = todo visible)
// ============================================================================
#define LOG_LEVEL_DEBUG 0
#define LOG_LEVEL_INFO  1
#define LOG_LEVEL_WARN  2
#define LOG_LEVEL_ERROR 3
#define LOG_LEVEL_FATAL 4

// Cambiar a LOG_LEVEL_DEBUG para telemetría máxima ("tus ojos")
#define LOG_CURRENT_LEVEL LOG_LEVEL_DEBUG

// ============================================================================
// Stages (etapas) — saber exactamente dónde está el juego
// ============================================================================
#define STAGE_BOOT            "BOOT"
#define STAGE_SYS_INIT        "SYS_INIT"
#define STAGE_AUDIO_INIT      "AUDIO_INIT"
#define STAGE_INPUT_INIT      "INPUT_INIT"
#define STAGE_RENDER_INIT     "RENDER_INIT"
#define STAGE_PATHS_INIT      "PATHS_INIT"
#define STAGE_MANIFEST_LOAD   "MANIFEST_LOAD"
#define STAGE_CELLS_LOAD      "CELLS_LOAD"
#define STAGE_TEXTURES_LOAD   "TEXTURES_LOAD"
#define STAGE_AUDIO_LOAD      "AUDIO_LOAD"
#define STAGE_GAMEPLAY_INIT   "GAMEPLAY_INIT"
#define STAGE_MAIN_LOOP       "MAIN_LOOP"
#define STAGE_SHUTDOWN        "SHUTDOWN"

// ============================================================================
// Log general con nivel
// ============================================================================
void ps3LogInit(void);
void ps3LogClose(void);
void ps3LogLevel(int level, const char *fmt, ...);

#define ps3LogDebug(fmt, ...)  do { if (LOG_CURRENT_LEVEL <= LOG_LEVEL_DEBUG) ps3LogLevel(LOG_LEVEL_DEBUG, fmt, ##__VA_ARGS__); } while(0)
#define ps3LogInfo(fmt, ...)   do { if (LOG_CURRENT_LEVEL <= LOG_LEVEL_INFO)  ps3LogLevel(LOG_LEVEL_INFO,  fmt, ##__VA_ARGS__); } while(0)
#define ps3LogWarn(fmt, ...)   do { if (LOG_CURRENT_LEVEL <= LOG_LEVEL_WARN)  ps3LogLevel(LOG_LEVEL_WARN,  fmt, ##__VA_ARGS__); } while(0)
#define ps3LogError(fmt, ...)  do { if (LOG_CURRENT_LEVEL <= LOG_LEVEL_ERROR) ps3LogLevel(LOG_LEVEL_ERROR, fmt, ##__VA_ARGS__); } while(0)
#define ps3LogFatal(fmt, ...)  do { if (LOG_CURRENT_LEVEL <= LOG_LEVEL_FATAL) ps3LogLevel(LOG_LEVEL_FATAL, fmt, ##__VA_ARGS__); } while(0)

// ============================================================================
// Stage tracking
// ============================================================================
void ps3SetStage(const char *stage);
const char *ps3GetStage(void);

// ============================================================================
// Diagnóstico de emergencia (raw write, sin stdio ni mutex)
// Sobrevive a cuelgues totales
// ============================================================================
void ps3DiagInit(void);
void ps3DiagWrite(const char *buf, int len);
void ps3DiagMsg(const char *msg);

// ============================================================================
// Telemetría de assets (texturas, mapas, audio)
// ============================================================================
void ps3LogAssetLoad(const char *type, const char *path, int result);
void ps3LogAssetLoadOK(const char *type, const char *path);
void ps3LogAssetLoadFail(const char *type, const char *path, int err);

// ============================================================================
// Telemetría de TEXTURAS (PTX1 / RSX)
// ============================================================================
void ps3LogTextureBind(uint32_t unit, uint32_t texId, uint32_t offset,
                       uint32_t width, uint32_t height, uint32_t stride, uint32_t fmt);
void ps3LogTextureLoad(const char *path, uint32_t texId, uint32_t width,
                       uint32_t height, uint32_t fmt, int ok);
void ps3LogTextureSkip(const char *reason);

// ============================================================================
// Telemetría de VERTICES / GEOMETRIA (cada vertex dibujado)
// ============================================================================
void ps3LogVertex(uint32_t batchIdx, uint32_t vertexIdx,
                  float x, float y, float z,
                  float u, float v,
                  uint32_t color);
void ps3LogVertexBuffer(const uint8_t *vertices, int vertexCount, int vertexStride,
                        uint32_t batchIdx);
void ps3LogIndex(uint32_t batchIdx, uint32_t triIdx,
                 uint16_t i0, uint16_t i1, uint16_t i2);

// ============================================================================
// Telemetría de BATCH / DRAW (cada batch, cada triángulo)
// ============================================================================
void ps3LogBatchStart(uint32_t batchIdx, uint32_t texIdx, uint32_t texId,
                      uint32_t numVertices, uint32_t numIndices,
                      uint32_t flags);
void ps3LogBatchEnd(uint32_t batchIdx, uint32_t trisDrawn, uint32_t vertsDrawn);
void ps3LogBatchSkip(uint32_t batchIdx, const char *reason);
void ps3LogDrawMesh(uint32_t batchIdx, uint32_t vertexCount, int vertexStride,
                    uint32_t indexCount, uint32_t textureId, uint32_t flags);
void ps3LogDrawCommand(const char *cmd, uint32_t arg1, uint32_t arg2, uint32_t arg3);

// ============================================================================
// Telemetría de CÁMARA / CONTROL (cada frame)
// ============================================================================
void ps3LogCamera(float ex, float ey, float ez,
                  float cx, float cy, float cz,
                  float yaw, float pitch, float fov);
void ps3LogBounds(float minX, float minY, float minZ,
                  float maxX, float maxY, float maxZ);
void ps3LogInputFrame(uint32_t frame, uint16_t buttons,
                      int16_t lx, int16_t ly, int16_t rx, int16_t ry);

// ============================================================================
// Telemetría de MEMORIA / RSX / GPU
// ============================================================================
void ps3LogMemoryDetailed(uint64_t frame);
void ps3LogVram(uint32_t used, uint32_t total);
void ps3LogGpuState(const char *state, uint32_t value);
void ps3LogFrameStart(uint32_t frame);
void ps3LogFrameEnd(uint32_t frame, uint32_t trisTotal, uint32_t batchesTotal);

// ============================================================================
// Log de carga de assets
// ============================================================================
void ps3LogAssetLoadOK(const char *type, const char *path);
void ps3LogAssetLoadFail(const char *type, const char *path, int err);

// ============================================================================
// Telemetría de VIDEO / FRAMEBUFFER / RSX (lo que se ve en pantalla)
// ============================================================================
void ps3LogVideoFrame(uint32_t frame, uint32_t clearColor, uint32_t tris, uint32_t batches, uint64_t elapsedMs);
void ps3LogGpuBlend(bool enabled, uint32_t src, uint32_t dst);
void ps3LogGpuScissor(uint32_t x, uint32_t y, uint32_t w, uint32_t h);
void ps3LogGpuZBuffer(bool enabled, uint32_t func);
void ps3LogFileRead(const char *path, uint32_t bytes, int ok);

// ============================================================================
// Log de input / audio
// ============================================================================
void ps3LogInputButton(const char *button, int pressed);
void ps3LogAudioEvent(const char *event, int detail);

// ============================================================================
// Variables globales de estado (para depuración externa)
// ============================================================================
extern int g_logEnabled;
extern char g_currentStage[64];
extern uint32_t g_frameCounter;

// Tiempo transcurrido desde el boot (ms) — para telemetría de video
uint64_t ps3LogGetElapsedMs(void);

#ifdef __cplusplus
}
#endif

#endif // PS3_LOG_H
