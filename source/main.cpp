#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <unistd.h>
#include <fcntl.h>
#include <math.h>
#include <malloc.h>
#include <sysmodule/sysmodule.h>
#include <sysutil/sysutil.h>
#include <sys/process.h>
#include <io/pad.h>
#include <sys/systime.h>

#include "ps3_log.h"
#include "ps3_memory.h"
#include "renderer_gcm.h"
#include "ship_cell.hpp"

#ifndef OPENMORROWIND_PKG_NAME
#define OPENMORROWIND_PKG_NAME "gcmrsx_min"
#endif

/* Controles continuos (patron snapshots 011-013, corregido)
 *
 * Velocidad calzada con los valores REALES de MWPSP (game_gmst.json):
 *   walkSpeedFor(speed)  = fminwalkspeed + 0.01*speed*(fmaxwalkspeed - fminwalkspeed)
 *                        = 100 + 0.01*50*100 = 150 u/s   (Personaje Speed=50)
 *   runSpeedFor(...)     = walk * (0.01*athletics*fathleticsrunbonus + fbaserunmultiplier)
 *                        = 150 * (0.01*50*1.0 + 1.75) = 337.5 u/s
 * El multiplicador 1.8 anterior era arbitrario; ahora es el 2.25 del juego. */
#define CAM_SPEED      150.0f  /* unidades/mundo por segundo (walk MWPSP) */
#define CAM_RUN_MULT   2.25f   /* fbaserunmultiplier(1.75) + athletics/100 */
#define CAM_SPEED_MIN  10.0f   /* L1: bajar velocidad de debug */
#define CAM_SPEED_MAX  1500.0f /* R1: subir velocidad de debug */
#define CAM_ROT_MAX    1.2f    /* radianes por segundo */
#define CAM_DEADZONE   20.0f   /* sobre rango 0..255 centrado en 128 */
#define CAM_MAX_DT     0.10f
#define FOV_DEFAULT    70.0f
#define FOV_MIN        55.0f
#define FOV_MAX        100.0f

static volatile bool g_quit = false;
static uint64_t g_bootUs = 0;

static uint64_t nowMs(void) { return (sysGetSystemTime() - g_bootUs) / 1000ULL; }

static void rawDiag(const char *msg)
{
    int fd = open("/dev_hdd0/openmorrowindps3_diag.log", O_WRONLY | O_CREAT | O_APPEND, 0644);
    if (fd >= 0) {
        size_t len = strlen(msg);
        write(fd, msg, len);
        close(fd);
    }
}

static void sysutilExitCallback(u64 status, u64 param, void *userdata)
{
    (void)param; (void)userdata;
    if (status == SYSUTIL_EXIT_GAME) {
        g_quit = true;
        rawDiag("EVT: SYSUTIL_EXIT_GAME\n");
        ps3LogInfo("SYSUTIL_EXIT_GAME recibido");
    }
}

static float normAxis(uint8_t v)
{
    float x = (float)v - 128.0f;
    if (fabsf(x) < CAM_DEADZONE) return 0.0f;
    float sign = (x > 0.0f) ? 1.0f : -1.0f;
    float mag = (fabsf(x) - CAM_DEADZONE) / (127.0f - CAM_DEADZONE);
    if (mag > 1.0f) mag = 1.0f;
    return sign * mag;
}

int main(int argc, const char *argv[])
{
    (void)argc; (void)argv;
    g_bootUs = sysGetSystemTime();
    rawDiag("MAIN: entry\n");

    ps3LogInit();
    ps3LogInfo("=== GCM RSX META 5: camara + movimiento continuo + FPS ===");
    ps3LogInfo("PKG: %s", OPENMORROWIND_PKG_NAME);
    rawDiag("MAIN: ps3LogInit OK\n");

    sysUtilRegisterCallback(SYSUTIL_EVENT_SLOT0, sysutilExitCallback, NULL);
    rawDiag("MAIN: sysUtilRegisterCallback OK\n");

    sysModuleLoad(SYSMODULE_GCM_SYS);
    ps3LogInfo("SYSMODULE_GCM_SYS cargado");
    rawDiag("MAIN: SYSMODULE_GCM_SYS OK\n");

    ioPadInit(7);
    ps3LogInfo("ioPadInit OK");
    rawDiag("MAIN: ioPadInit OK\n");

    ps3LogInfo("ANTES rendererGcmInit");
    rawDiag("MAIN: antes rendererGcmInit\n");
    if (!rendererGcmInit(1280, 720)) {
        ps3LogError("rendererGcmInit FAIL");
        rawDiag("MAIN: rendererGcmInit FAIL\n");
        ps3LogClose();
        sysProcessExit(1);
        return 1;
    }
    ps3LogInfo("DESPUES rendererGcmInit OK");
    rawDiag("MAIN: rendererGcmInit OK\n");

    /* Meta 4/5: cargar imperial_prison_ship.cel en coordenadas del mundo */
    static const char* shipPaths[] = {
        "/dev_hdd0/game/MORR0004_/USRDIR/ship.cel",
        "/dev_hdd0/game/MORR0004_/ship.cel",
        "ship.cel"
    };
    ShipMesh ship;
    bool shipOk = false;
    for (unsigned i = 0; i < sizeof(shipPaths)/sizeof(shipPaths[0]); i++) {
        if (shipCellLoad(shipPaths[i], ship)) { shipOk = true; break; }
    }

    /* Vista 3/4 cercana del barco completa (validada sobre los bounds del .cel) */
    static const float CAM_HOME[3] = { 646.0f, -904.0f, 357.0f };
    static const float CAM_HOME_YAW = 2.114f;
    static const float CAM_HOME_PITCH = -0.128f;
    ShipCamera cam = { { CAM_HOME[0], CAM_HOME[1], CAM_HOME[2] }, CAM_HOME_YAW, CAM_HOME_PITCH, FOV_DEFAULT };
    float* frameClip = NULL;
    u32 meshCap = 0;

    if (shipOk) {
        cam.pos[0] = CAM_HOME[0]; cam.pos[1] = CAM_HOME[1]; cam.pos[2] = CAM_HOME[2];
        cam.yaw = CAM_HOME_YAW;
        cam.pitch = CAM_HOME_PITCH;
        cam.fov = FOV_DEFAULT;

        meshCap = ship.numTris * 3;
        frameClip = (float*)memalign(64, (size_t)meshCap * 4 * sizeof(float));
        u32* staticCol = (u32*)memalign(64, (size_t)meshCap * sizeof(u32));
        if (frameClip) memset(frameClip, 0, (size_t)meshCap * 4 * sizeof(float));
        if (!frameClip || !staticCol) {
            ps3LogError("SHIP: staging alloc FAIL");
            free(frameClip); free(staticCol);
            shipCellFree(ship);
            shipOk = false;
        } else {
            for (u32 i = 0; i < meshCap; i++)
                staticCol[i] = ship.colors[ship.triIdx[i]];

            float mvp[16];
            u32 outVerts = 0, culled = 0;
            shipCellBuildMvp(cam, mvp);
            shipCellProject(ship, mvp, frameClip, outVerts, culled);

            if (!rendererGcmSetMesh(frameClip, staticCol, meshCap)) {
                ps3LogError("SHIP: rendererGcmSetMesh FAIL");
                rawDiag("MAIN: SHIP upload FAIL\n");
                free(frameClip); frameClip = NULL;
                shipOk = false;
            } else {
                ps3LogInfo("SHIP: camara inicial pos=(%.1f,%.1f,%.1f) yaw=%.3f pitch=%.3f fov=%.1f firstVerts=%u culled=%u",
                           cam.pos[0], cam.pos[1], cam.pos[2], cam.yaw, cam.pitch, cam.fov,
                           (unsigned)outVerts, (unsigned)culled);
                rawDiag("MAIN: SHIP OK (RSX dinamico)\n");
            }
            free(staticCol);
            /* ship se mantiene vivo: se reproyecta cada frame con la camara */
        }
    }
    if (!shipOk) {
        ps3LogWarn("SHIP: no cargado; fallback triangulo rojo");
        rawDiag("MAIN: SHIP fallback triangulo\n");
    }

    /* Velocidad de caminata ajustable en vivo (fase debug, se quita en gameplay) */
    float walkSpeed = CAM_SPEED;

    ps3LogInfo("CONTROLES: joy izq=mover, joy der=camara, L3=correr(x2.25), L2/R2=altura, L1/R1=velocidad +-25%%(debug), D-Pad arriba/abajo=FOV(debug), SELECT+L1=reset camara, START+SELECT=salir");
    ps3LogInfo("VELOCIDAD: base=%.1f u/s (MWPSP walkSpeedFor: fminwalkspeed=100 + speed=50), correr=%.1f u/s",
               walkSpeed, walkSpeed * CAM_RUN_MULT);
    ps3LogInfo("Entrando loop principal.");

    /* Estado de entrada retenido (fix 011/013: ioPadGetData falla intermitentemente) */
    bool g_padEver = false;
    float inFwd = 0.0f, inStrafe = 0.0f, inYaw = 0.0f, inPitch = 0.0f;
    bool inL2 = false, inR2 = false, inL3 = false;
    bool prevUp = false, prevDown = false, prevSelL1 = false;
    bool prevL1 = false, prevR1 = false;
    uint16_t prevPadMask = 0xFFFF;
    uint32_t padInvalidWarn = 0;
    uint32_t padAnalogInvalid = 0;

    /* Estadisticas de FPS en ventana de 500ms */
    uint32_t fpsFrames = 0;
    float fpsDtSum = 0.0f, fpsDtMax = 0.0f, lastDt = 0.0f;
    uint64_t lastStats = 0;
    uint64_t lastHeartbeat = 0;
    uint64_t frameLast = sysGetSystemTime();
    u32 frame = 0;

    while (!g_quit) {
        sysUtilCheckCallback();

        uint64_t tNow = sysGetSystemTime();
        float dt = (float)(tNow - frameLast) / 1000000.0f;
        frameLast = tNow;
        if (dt < 0.0f) dt = 0.0f;
        if (dt > CAM_MAX_DT) dt = CAM_MAX_DT;
        lastDt = dt;
        fpsFrames++;
        fpsDtSum += dt;
        if (dt > fpsDtMax) fpsDtMax = dt;

        padInfo padinfo;
        padData paddata;
        memset(&padinfo, 0, sizeof(padinfo));
        memset(&paddata, 0, sizeof(paddata));
        ioPadGetInfo(&padinfo);
        s32 dataRc = ioPadGetData(0, &paddata);
        bool padConnected = (padinfo.status[0] != 0);
        bool padValid = (dataRc == 0) && padConnected;

        /* Salida de emergencia siempre que el pad responda */
        if (dataRc == 0 && paddata.BTN_START && paddata.BTN_SELECT) {
            ps3LogInfo("START+SELECT detectado -> salir");
            rawDiag("MAIN: START+SELECT\n");
            g_quit = true;
            break;
        }

        /* Solo hay muestra valida de botones/analogicos si len>0: cuando
         * len==0 el pad rellena ANA_*=0 y normAxis(0) seria "stick al maximo". */
        bool padSampleValid = padValid && (paddata.len > 0);

        if (padSampleValid) {
            g_padEver = true;
            uint16_t mask = (uint16_t)((paddata.button[2] << 8) | paddata.button[3]);
            if (mask != prevPadMask) {
                ps3LogInfo("[PAD] mask=0x%04x len=%d LH=%u LV=%u RH=%u RV=%u conn=%u",
                           mask, (int)paddata.len,
                           (unsigned)paddata.ANA_L_H, (unsigned)paddata.ANA_L_V,
                           (unsigned)paddata.ANA_R_H, (unsigned)paddata.ANA_R_V,
                           padConnected ? 1u : 0u);
                prevPadMask = mask;
            }

            float lx = normAxis(paddata.ANA_L_H);
            float ly = normAxis(paddata.ANA_L_V);
            float rx = normAxis(paddata.ANA_R_H);
            float ry = normAxis(paddata.ANA_R_V);
            inFwd    = -ly;  /* stick izq arriba = adelante */
            inStrafe =  lx;
            inYaw    = -rx;  /* stick der derecha = girar derecha */
            inPitch  = -ry;  /* stick der arriba = mirar arriba */
            inL2 = paddata.BTN_L2 != 0;
            inR2 = paddata.BTN_R2 != 0;
            inL3 = paddata.BTN_L3 != 0;

            /* D-Pad arriba/abajo: FOV debug (solo en flanco) */
            bool up = paddata.BTN_UP != 0;
            bool down = paddata.BTN_DOWN != 0;
            if (up && !prevUp) {
                cam.fov += 2.0f;
                if (cam.fov > FOV_MAX) cam.fov = FOV_MAX;
                ps3LogInfo("[DEBUG] FOV=%.1f", cam.fov);
            }
            if (down && !prevDown) {
                cam.fov -= 2.0f;
                if (cam.fov < FOV_MIN) cam.fov = FOV_MIN;
                ps3LogInfo("[DEBUG] FOV=%.1f", cam.fov);
            }
            prevUp = up; prevDown = down;

            /* DEBUG: L1/R1 suben y bajan la velocidad de caminata en vivo.
             * Solo flanco (al presionar), pasos de 25 u/s, clamp 10..1500.
             * Esto es herramienta de medicion; en gameplay se elimina. */
            bool l1 = paddata.BTN_L1 != 0;
            bool r1 = paddata.BTN_R1 != 0;
            if (l1 && !prevL1) {
                walkSpeed -= 25.0f;
                if (walkSpeed < CAM_SPEED_MIN) walkSpeed = CAM_SPEED_MIN;
                ps3LogInfo("[DEBUG] velocidad caminata=%.1f u/s (L1)", walkSpeed);
            }
            if (r1 && !prevR1) {
                walkSpeed += 25.0f;
                if (walkSpeed > CAM_SPEED_MAX) walkSpeed = CAM_SPEED_MAX;
                ps3LogInfo("[DEBUG] velocidad caminata=%.1f u/s (R1)", walkSpeed);
            }
            prevL1 = l1; prevR1 = r1;

            /* SELECT + L1: volver camara a la vista inicial */
            bool selL1 = (paddata.BTN_SELECT != 0) && l1;
            if (selL1 && !prevSelL1) {
                cam.pos[0] = CAM_HOME[0]; cam.pos[1] = CAM_HOME[1]; cam.pos[2] = CAM_HOME[2];
                cam.yaw = CAM_HOME_YAW; cam.pitch = CAM_HOME_PITCH; cam.fov = FOV_DEFAULT;
                walkSpeed = CAM_SPEED;
                ps3LogInfo("[DEBUG] camara reset a vista inicial, velocidad=%.1f", walkSpeed);
            }
            prevSelL1 = selL1;
        } else {
            /* Mantener ultimo estado valido para no cortar el movimiento */
            if (!g_padEver) {
                inFwd = inStrafe = inYaw = inPitch = 0.0f;
                inL2 = inR2 = inL3 = false;
            } else {
                padAnalogInvalid++;
                if (padInvalidWarn < 5) {
                    ps3LogInfo("[PAD] muestra len=%d ignorada (manteniendo ultimo estado)",
                               (int)paddata.len);
                    padInvalidWarn++;
                }
            }
        }

        /* Integracion continua de camara/player, independiente de lecturas del pad */
        {
            float speed = inL3 ? (walkSpeed * CAM_RUN_MULT) : walkSpeed;
            float fwdX = cosf(cam.yaw), fwdY = sinf(cam.yaw);
            float rightX = sinf(cam.yaw), rightY = -cosf(cam.yaw);
            cam.pos[0] += (fwdX * inFwd + rightX * inStrafe) * speed * dt;
            cam.pos[1] += (fwdY * inFwd + rightY * inStrafe) * speed * dt;

            cam.yaw   += inYaw   * CAM_ROT_MAX * dt;
            cam.pitch += inPitch * CAM_ROT_MAX * dt;
            if (cam.pitch > 1.4f) cam.pitch = 1.4f;
            if (cam.pitch < -1.4f) cam.pitch = -1.4f;

            if (inL2) cam.pos[2] -= speed * 0.5f * dt;
            if (inR2) cam.pos[2] += speed * 0.5f * dt;
        }

        /* Reproyectar barco con la camara actual y subir al buffer RSX alterno */
        if (shipOk && frameClip) {
            float mvp[16];
            u32 outVerts = 0, culled = 0;
            shipCellBuildMvp(cam, mvp);
            shipCellProject(ship, mvp, frameClip, outVerts, culled);
            rendererGcmUpdateMesh(frameClip, outVerts);
            if ((frame % 60) == 0) {
                char b[160];
                sprintf(b, "SHIP: frame=%u tris=%u culled=%u\n",
                        (unsigned)frame, (unsigned)(outVerts/3), (unsigned)culled);
                rawDiag(b);
            }
        }

        if ((frame % 60) == 0) {
            char b[128];
            sprintf(b, "MAIN: frame=%u begin\n", (unsigned)frame);
            rawDiag(b);
        }

        rendererGcmBeginFrame();
        rendererGcmEndFrame();
        frame++;

        uint64_t ms = nowMs();
        if (ms - lastStats >= 500 && fpsFrames > 0) {
            float avgDt = fpsDtSum / (float)fpsFrames;
            float avgFps = (avgDt > 0.0f) ? (1.0f / avgDt) : 0.0f;
            float minFps = (fpsDtMax > 0.0f) ? (1.0f / fpsDtMax) : 0.0f;
            ps3LogInfo("FPS avg=%.1f min=%.1f dt=%.2fms avgDt=%.2fms frames=%u pad=%u",
                       avgFps, minFps, lastDt*1000.0f, avgDt*1000.0f,
                       (unsigned)fpsFrames, padValid ? 1u : 0u);
            fpsFrames = 0; fpsDtSum = 0.0f; fpsDtMax = 0.0f;
            lastStats = ms;
        }
        if (ms - lastHeartbeat >= 500 || (frame % 60) == 0) {
            ps3LogInfo("HEARTBEAT frame=%u t=%llums cam=(%.1f,%.1f,%.1f) yaw=%.3f pitch=%.3f fov=%.1f spd=%.1f in=(%.2f,%.2f,%.2f,%.2f) padBad=%u",
                       frame, (unsigned long long)ms,
                       cam.pos[0], cam.pos[1], cam.pos[2], cam.yaw, cam.pitch, cam.fov,
                       walkSpeed, inFwd, inStrafe, inYaw, inPitch, (unsigned)padAnalogInvalid);
            ps3MemoryReport();
            lastHeartbeat = ms;
        }
    }

    ps3LogInfo("SHUTDOWN limpio frame=%u", frame);
    rawDiag("MAIN: shutdown\n");
    free(frameClip);
    if (shipOk) shipCellFree(ship);
    rendererGcmShutdown();
    ioPadEnd();
    ps3LogClose();
    sysProcessExit(0);
    return 0;
}
