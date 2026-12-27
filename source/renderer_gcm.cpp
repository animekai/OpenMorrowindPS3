#include "renderer_gcm.h"
#include "ps3_log.h"

#include <string.h>
#include <unistd.h>
#include <malloc.h>
#include <fcntl.h>
#include <ppu_intrinsics.h>

#include <rsx/rsx.h>
#include <rsx/gcm_sys.h>
#include <rsx/commands.h>
#include <sysutil/video.h>

#include "mwc1_vp_ucode.h"
#include "mwc1_fp_ucode.h"

/*
 * Base RSX minima (GPU only, sin CPU fill)
 * - Fix 0427->044x: el reset manual de put/get ROMPIO el RSX (get=0x2000000).
 *   Se adopta el patron PROBADO en hardware por TCOAAL PS3
 *   (tcoaal/engine/src/platform/ps3/gfx_ps3.cpp):
 *   * CMD_SIZE=0x800000 (8MB), HOST_SIZE=32MB, setup_commands() recalcula
 *     g_ctx->end = begin + (CMD_SIZE - (begin&0xFFFFF) - 64)/4  (NO el CB por
 *     defecto de 32KB que forzaba wraps del callback cada ~600 frames).
 *   * make_room() al inicio de cada frame: si queda poco espacio, mete
 *     rsxSetJumpCommand(g_ctx, g_cmd_begin) + __sync() + ctrl->put=g_cmd_begin +
 *     current=begin, y espera a que get salga del rango pendiente.
 *   * Flip: flip_done() (poll gcmGetFlipStatus, no bloqueante 0.1s) +
 *     rsxSetWriteBackendLabel + gcmResetFlipStatus + gcmSetFlip + rsxFlushBuffer.
 * - Shaders cargados 1 sola vez en init. Viewport/scissor por frame (centrado).
 * - Telemetria: comandos en init, get/put/used cada 60 frames, eventos WRAP.
 */

static gcmContextData* g_ctx = NULL;
static u32 g_w = 1280, g_h = 720;

static u32 g_colorBuffer[2] = {0,0};
static u32 g_colorPitch[2]  = {0,0};
static u32 g_colorOffset[2] = {0,0};
static u32 g_depthBuffer = 0;
static u32 g_depthPitch = 0;
static u32 g_depthOffset = 0;

static void* g_hostAddr = NULL;
static u8 g_curBuf = 0;
static bool g_ready = false;

static rsxVertexProgram* g_vp = (rsxVertexProgram*)mwc1_vp_ucode;
static rsxFragmentProgram* g_fp = (rsxFragmentProgram*)mwc1_fp_ucode;
static void* g_vp_ucode = NULL;
static void* g_fp_ucode = NULL;
static u32 g_fp_offset = 0;
static u32 g_pos_offset = 0;
static u32 g_col_offset = 0;
static float* g_posBuf = NULL;
static u32* g_colBuf = NULL;
static u32 g_frame = 0;

/* Malla del barco (pre-proyectada a NDC, 1 lista de triangulos) en RSX memory.
 * Posiciones doble-buffer para no pisar nunca el buffer que el RSX lee. */
static void* g_meshPos[2] = { NULL, NULL };
static void* g_meshCol = NULL;
static u32 g_meshPosOffset[2] = { 0, 0 };
static u32 g_meshColOffset = 0;
static u32 g_meshVerts = 0;
static u32 g_meshCap = 0;
static u32 g_meshBuf = 0;
static u32 g_meshUpdates = 0;

/* --- Gestion del command buffer (patron TCOAAL PS3, probado en esta consola) --- */
#define CMD_SIZE     0x800000u   /* 8 MB de comandos */
#define CMD_RESERVE  0x200000u   /* 2 MB de margen antes del wrap */
#define HOST_SIZE    (32u*1024u*1024u)
#define GCM_LABEL_INDEX 200
static u32 g_cmdBegin = 0;
static u32 g_cmdBytes = 0;
static u32 g_wrapCount = 0;
static u8 g_firstFlip = 1;
static u32 s_labelVal = 1;

static void rawDiag(const char *msg)
{
    int fd = open("/dev_hdd0/openmorrowindps3_diag.log", O_WRONLY | O_CREAT | O_APPEND, 0644);
    if (fd >= 0) { write(fd, msg, strlen(msg)); close(fd); }
}

static void waitRSXIdle(void)
{
    if (!g_ctx) return;
    rawDiag("RSX: waitRSXIdle begin\n");
    rsxSetWriteBackendLabel(g_ctx, GCM_LABEL_INDEX, s_labelVal);
    rsxFlushBuffer(g_ctx);
    while (*(vu32*)gcmGetLabelAddress(GCM_LABEL_INDEX) != s_labelVal)
        usleep(30);
    s_labelVal++;

    rsxSetWriteBackendLabel(g_ctx, GCM_LABEL_INDEX, s_labelVal);
    rsxSetWaitLabel(g_ctx, GCM_LABEL_INDEX, s_labelVal);
    s_labelVal++;

    rsxSetWriteBackendLabel(g_ctx, GCM_LABEL_INDEX, s_labelVal);
    rsxFlushBuffer(g_ctx);
    while (*(vu32*)gcmGetLabelAddress(GCM_LABEL_INDEX) != s_labelVal)
        usleep(30);
    s_labelVal++;
    rawDiag("RSX: waitRSXIdle end\n");
}

/* setup_commands / make_room / flip_done: patron EXACTO de TCOAAL PS3
 * (gfx_ps3.cpp), probado en esta consola en sesiones largas. */
static void setupCommands(void)
{
    u32 off = 0;
    rsxAddressToOffset(g_ctx->begin, &off);
    g_cmdBegin = off;
    g_cmdBytes = CMD_SIZE - (g_cmdBegin & 0xFFFFFu) - 64u;
    g_ctx->end = g_ctx->begin + g_cmdBytes / 4;
    char b[160];
    sprintf(b, "RSX: CB setup begin=%u bytes=%u end=%u\n",
            (unsigned)g_cmdBegin, (unsigned)g_cmdBytes, (unsigned)(g_cmdBegin + g_cmdBytes));
    ps3LogInfo("CB setup begin=%u bytes=%u end=%u",
               (unsigned)g_cmdBegin, (unsigned)g_cmdBytes, (unsigned)(g_cmdBegin + g_cmdBytes));
    rawDiag(b);
}

static void makeRoom(void)
{
    gcmControlRegister volatile* ctrl = gcmGetControlRegister();
    u32 used = (u32)((g_ctx->current - g_ctx->begin) * 4);
    if (used + CMD_RESERVE > g_cmdBytes) {
        char b[160];
        sprintf(b, "RSX: CB WRAP frame=%u used=%u get=%u put=%u\n",
                (unsigned)g_frame, (unsigned)used, (unsigned)ctrl->get, (unsigned)ctrl->put);
        rawDiag(b);
        rsxSetJumpCommand(g_ctx, g_cmdBegin);
        __sync();
        ctrl->put = g_cmdBegin;
        g_ctx->current = g_ctx->begin;
        used = 0;
        g_wrapCount++;
    }
    for (;;) {
        u32 get = ctrl->get;
        if (get <= g_cmdBegin + used || get >= g_cmdBegin + used + CMD_RESERVE) break;
        usleep(50);
    }
}

static bool flipDone(void)
{
    if (g_firstFlip) return true;
    u32 timeout = 0;
    while (gcmGetFlipStatus() != 0 && timeout < 500) {
        usleep(200);
        timeout++;
    }
    return gcmGetFlipStatus() == 0;
}

/* Telemetria del command buffer: used + registros put/get */
static void logCbFill(void)
{
    if (!g_ctx) return;
    u32 used = (u32)((g_ctx->current - g_ctx->begin) * 4);
    gcmControlRegister volatile* ctrl = gcmGetControlRegister();
    char b[160];
    sprintf(b, "RSX: CB used=%u get=%u put=%u wraps=%u frame=%u\n",
            (unsigned)used, (unsigned)ctrl->get, (unsigned)ctrl->put,
            (unsigned)g_wrapCount, (unsigned)g_frame);
    rawDiag(b);
}

static void setSurface(u32 index)
{
    gcmSurface sf;
    memset(&sf, 0, sizeof(sf));
    sf.colorFormat = GCM_SURFACE_X8R8G8B8;
    sf.colorTarget = GCM_SURFACE_TARGET_0;
    sf.colorLocation[0] = GCM_LOCATION_RSX;
    sf.colorOffset[0] = g_colorOffset[index];
    sf.colorPitch[0] = g_colorPitch[index];

    sf.colorLocation[1] = GCM_LOCATION_RSX;
    sf.colorLocation[2] = GCM_LOCATION_RSX;
    sf.colorLocation[3] = GCM_LOCATION_RSX;
    sf.colorOffset[1] = 0;
    sf.colorOffset[2] = 0;
    sf.colorOffset[3] = 0;
    sf.colorPitch[1] = 64;
    sf.colorPitch[2] = 64;
    sf.colorPitch[3] = 64;

    sf.depthFormat = GCM_SURFACE_ZETA_Z24S8;
    sf.depthLocation = GCM_LOCATION_RSX;
    sf.depthOffset = g_depthOffset;
    sf.depthPitch = g_depthPitch;

    sf.type = GCM_SURFACE_TYPE_LINEAR;
    sf.antiAlias = GCM_SURFACE_CENTER_1;
    sf.width = g_w;
    sf.height = g_h;
    sf.x = 0;
    sf.y = 0;

    rsxSetSurface(g_ctx, &sf);
}

bool rendererGcmInit(int width, int height)
{
    g_w = (u32)width;
    g_h = (u32)height;

    ps3LogInfo("RSX init %ux%u (013-pattern + waitRSXIdle + telemetry)", g_w, g_h);
    rawDiag("RSX: init begin\n");

    /* Patron TCOAAL PS3: CMD_SIZE=8MB, HOST_SIZE=32MB */
    g_hostAddr = memalign(1024*1024, HOST_SIZE);
    if (!g_hostAddr) { ps3LogError("host memalign fail"); rawDiag("RSX: memalign fail\n"); return false; }
    memset(g_hostAddr, 0, HOST_SIZE);
    ps3LogInfo("host buffer OK %p size=%u", g_hostAddr, HOST_SIZE);
    rawDiag("RSX: host buffer ok\n");

    rawDiag("RSX: rsxInit call (CB=0x800000 HOST=32MB)\n");
    s32 rc = rsxInit(&g_ctx, CMD_SIZE, HOST_SIZE, g_hostAddr);
    ps3LogInfo("rsxInit rc=%d ctx=%p (CB=0x800000 HOST=32MB)", (int)rc, g_ctx);
    if (rc != 0 || !g_ctx) { rawDiag("RSX: rsxInit FAIL\n"); return false; }
    rawDiag("RSX: rsxInit OK\n");

    setupCommands();

    /* video config */
    videoConfiguration vconfig;
    memset(&vconfig, 0, sizeof(vconfig));
    vconfig.resolution = VIDEO_RESOLUTION_720;
    vconfig.format = VIDEO_BUFFER_FORMAT_XRGB;
    vconfig.aspect = VIDEO_ASPECT_16_9;
    vconfig.pitch = g_w * 4;
    s32 vrc = videoConfigure(0, &vconfig, NULL, 0);
    ps3LogInfo("videoConfigure rc=%d", (int)vrc);
    rawDiag("RSX: videoConfigure done\n");

    videoState vstate;
    memset(&vstate, 0, sizeof(vstate));
    videoGetState(0, 0, &vstate);
    ps3LogInfo("videoGetState ok display=%u", (unsigned)vstate.displayMode.resolution);

    gcmSetFlipMode(GCM_FLIP_VSYNC);
    ps3LogInfo("gcmSetFlipMode VSYNC ok");
    rawDiag("RSX: flip mode ok\n");

    /* display buffers */
    g_colorPitch[0] = g_w * 4;
    g_colorPitch[1] = g_w * 4;
    g_colorBuffer[0] = (u32)rsxMemalign(64, g_h * g_colorPitch[0]);
    g_colorBuffer[1] = (u32)rsxMemalign(64, g_h * g_colorPitch[1]);
    ps3LogInfo("colorBuf[0]=%p [1]=%p", (void*)g_colorBuffer[0], (void*)g_colorBuffer[1]);
    if (!g_colorBuffer[0] || !g_colorBuffer[1]) { ps3LogError("color buf alloc fail"); rawDiag("RSX: color buf fail\n"); return false; }

    rsxAddressToOffset((void*)g_colorBuffer[0], &g_colorOffset[0]);
    rsxAddressToOffset((void*)g_colorBuffer[1], &g_colorOffset[1]);
    gcmSetDisplayBuffer(0, g_colorOffset[0], g_colorPitch[0], g_w, g_h);
    gcmSetDisplayBuffer(1, g_colorOffset[1], g_colorPitch[1], g_w, g_h);
    ps3LogInfo("display buffers set off0=%u off1=%u", g_colorOffset[0], g_colorOffset[1]);
    rawDiag("RSX: display buffers ok\n");

    /* depth: Z24S8 (4 bytes/pixel) para evitar z-fighting en geometria
     * casi coplanaria; clear = 0xFFFFFF00 (depth=0xFFFFFF, stencil=0) */
    g_depthPitch = g_w * 4;
    g_depthBuffer = (u32)rsxMemalign(64, g_h * g_depthPitch);
    ps3LogInfo("depthBuf=%p", (void*)g_depthBuffer);
    if (!g_depthBuffer) { ps3LogError("depth buf alloc fail"); rawDiag("RSX: depth buf fail\n"); return false; }
    rsxAddressToOffset((void*)g_depthBuffer, &g_depthOffset);
    ps3LogInfo("depth offset=%u", g_depthOffset);

    /* shaders */
    u32 vpSize=0, fpSize=0;
    rsxVertexProgramGetUCode(g_vp, &g_vp_ucode, &vpSize);
    rsxFragmentProgramGetUCode(g_fp, &g_fp_ucode, &fpSize);
    ps3LogInfo("vpSize=%u fpSize=%u", vpSize, fpSize);

    void *fpBuf = rsxMemalign(256, fpSize);
    if (!fpBuf) { ps3LogError("fpBuf fail"); rawDiag("RSX: fpBuf fail\n"); return false; }
    memcpy(fpBuf, g_fp_ucode, fpSize);
    rsxAddressToOffset(fpBuf, &g_fp_offset);
    ps3LogInfo("fp_offset=%u", g_fp_offset);
    rawDiag("RSX: shaders ok\n");

    /* vertex buffers */
    g_posBuf = (float*)rsxMemalign(128, 3 * 4 * sizeof(float));
    g_colBuf = (u32*)rsxMemalign(128, 3 * sizeof(u32));
    if (!g_posBuf || !g_colBuf) { ps3LogError("vtx buf fail"); rawDiag("RSX: vtx buf fail\n"); return false; }
    rsxAddressToOffset(g_posBuf, &g_pos_offset);
    rsxAddressToOffset(g_colBuf, &g_col_offset);
    ps3LogInfo("pos_offset=%u col_offset=%u", g_pos_offset, g_col_offset);

    gcmResetFlipStatus();
    g_curBuf = 0;

    /* wait for RSX idle before touching state (rsxtest pattern) */
    waitRSXIdle();

    /* static state */
    rawDiag("RSX: setup state\n");
    setSurface(g_curBuf);
    rsxSetColorMask(g_ctx, GCM_COLOR_MASK_B|GCM_COLOR_MASK_G|GCM_COLOR_MASK_R|GCM_COLOR_MASK_A);
    rsxSetDepthTestEnable(g_ctx, GCM_TRUE);
    rsxSetDepthFunc(g_ctx, GCM_LEQUAL);
    rsxSetDepthWriteEnable(g_ctx, 1);
    rsxSetShadeModel(g_ctx, GCM_SHADE_MODEL_SMOOTH);
    rsxSetBlendEnable(g_ctx, GCM_FALSE);
    rsxSetCullFaceEnable(g_ctx, GCM_FALSE);

    /* 013-proven viewport: clip-space (-1..1) -> screen pixels, Y inverted for screen coords */
    f32 scale[4]  = {(f32)g_w * 0.5f, (f32)g_h * -0.5f, 1.0f, 0.0f};
    f32 offset[4] = {(f32)g_w * 0.5f, (f32)g_h *  0.5f, 0.5f, 0.0f};
    rsxSetViewport(g_ctx, 0, 0, g_w, g_h, 0.0f, 1.0f, scale, offset);
    rsxSetScissor(g_ctx, 0, 0, g_w, g_h);
    rsxSetViewportClip(g_ctx, 0, g_w, g_h);

    /* load shaders once */
    rsxLoadVertexProgram(g_ctx, g_vp, g_vp_ucode);
    rsxLoadFragmentProgramLocation(g_ctx, g_fp, g_fp_offset, GCM_LOCATION_RSX);
    ps3LogInfo("shaders loaded");
    rawDiag("RSX: shaders loaded\n");

    /* sync once after setup */
    rsxFinish(g_ctx, 0);
    ps3LogInfo("rsxFinish after setup OK");
    rawDiag("RSX: rsxFinish after setup OK\n");

    g_ready = true;
    g_frame = 0;
    ps3LogInfo("RSX init OK (ready)");
    rawDiag("RSX: init OK\n");
    return true;
}

bool rendererGcmSetMesh(const float* clipPos, const u32* colors, u32 maxVerts)
{
    if (!g_ready || !g_ctx || !clipPos || !colors || maxVerts == 0) return false;
    size_t posBytes = (size_t)maxVerts * 4 * sizeof(float);
    size_t colBytes = (size_t)maxVerts * sizeof(u32);
    for (int i = 0; i < 2; i++) {
        g_meshPos[i] = rsxMemalign(64, posBytes);
        if (g_meshPos[i]) memset(g_meshPos[i], 0, posBytes);
    }
    g_meshCol = rsxMemalign(64, colBytes);
    if (!g_meshPos[0] || !g_meshPos[1] || !g_meshCol) {
        ps3LogError("RSX: mesh rsxMemalign FAIL (%u verts)", (unsigned)maxVerts);
        rawDiag("RSX: mesh alloc FAIL\n");
        return false;
    }
    memcpy(g_meshPos[0], clipPos, posBytes);
    memcpy(g_meshPos[1], clipPos, posBytes);
    memcpy(g_meshCol, colors, colBytes);
    for (int i = 0; i < 2; i++)
        if (rsxAddressToOffset(g_meshPos[i], &g_meshPosOffset[i]) != 0) {
            ps3LogError("RSX: mesh pos AddressToOffset FAIL");
            return false;
        }
    if (rsxAddressToOffset(g_meshCol, &g_meshColOffset) != 0) {
        ps3LogError("RSX: mesh col AddressToOffset FAIL");
        return false;
    }
    g_meshCap = maxVerts;
    g_meshBuf = 0;
    g_meshVerts = maxVerts;
    g_meshUpdates = 0;
    ps3LogInfo("RSX: mesh upload OK cap=%u posOff=%u/%u colOff=%u",
               (unsigned)maxVerts, (unsigned)g_meshPosOffset[0],
               (unsigned)g_meshPosOffset[1], (unsigned)g_meshColOffset);
    rawDiag("RSX: mesh upload OK\n");
    return true;
}

bool rendererGcmUpdateMesh(const float* clipPos, u32 numVerts)
{
    if (!g_ready || !g_meshPos[0] || !clipPos || numVerts > g_meshCap) return false;
    g_meshBuf ^= 1;
    memcpy(g_meshPos[g_meshBuf], clipPos, (size_t)numVerts * 4 * sizeof(float));
    g_meshVerts = numVerts;
    g_meshUpdates++;
    return true;
}

void rendererGcmShutdown(void)
{
    ps3LogInfo("RSX shutdown frame=%u", g_frame);
    rawDiag("RSX: shutdown\n");
    g_ready = false;
    g_ctx = NULL;
}

void rendererGcmBeginFrame(void)
{
    if (!g_ready || !g_ctx) return;

    makeRoom();

    if ((g_frame % 60) == 0) {
        char b[96];
        sprintf(b, "RSX: beginFrame %u buf=%u\n", (unsigned)g_frame, (unsigned)g_curBuf);
        rawDiag(b);
        logCbFill();
    }

    setSurface(g_curBuf);

    /* Set viewport/scissor every frame (some setups lose state after surface flip) */
    f32 scale[4]  = {(f32)g_w * 0.5f, (f32)g_h * -0.5f, 0.5f, 0.0f};
    f32 offset[4] = {(f32)g_w * 0.5f, (f32)g_h *  0.5f, 0.5f, 0.0f};
    rsxSetViewport(g_ctx, 0, 0, g_w, g_h, 0.0f, 1.0f, scale, offset);
    rsxSetScissor(g_ctx, 0, 0, g_w, g_h);

    rsxSetClearColor(g_ctx, 0xFF87CEEB); /* celeste */
    rsxSetClearDepthStencil(g_ctx, 0xFFFFFF00);
    rsxClearSurface(g_ctx, GCM_CLEAR_R | GCM_CLEAR_G | GCM_CLEAR_B | GCM_CLEAR_A | GCM_CLEAR_Z);
}

void rendererGcmEndFrame(void)
{
    if (!g_ready || !g_ctx) return;

    if (g_meshVerts > 0) {
        /* Barco: 1 solo draw de toda la lista de triangulos (RSX/GPU) */
        rsxBindVertexArrayAttrib(g_ctx, GCM_VERTEX_ATTRIB_POS,    0, g_meshPosOffset[g_meshBuf], 4*sizeof(float), 4, GCM_VERTEX_DATA_TYPE_F32, GCM_LOCATION_RSX);
        rsxBindVertexArrayAttrib(g_ctx, GCM_VERTEX_ATTRIB_COLOR0, 0, g_meshColOffset, sizeof(u32),     4, GCM_VERTEX_DATA_TYPE_U8,  GCM_LOCATION_RSX);
        rsxDrawVertexArray(g_ctx, GCM_TYPE_TRIANGLES, 0, g_meshVerts);
    } else {
        /* Centered upright red triangle in clip-space (013-proven coords) */
        g_posBuf[0] =  0.0f;  g_posBuf[1] =  0.5f;  g_posBuf[2] = 0.0f; g_posBuf[3] = 1.0f;  /* top */
        g_posBuf[4] = -0.5f;  g_posBuf[5] = -0.5f;  g_posBuf[6] = 0.0f; g_posBuf[7] = 1.0f;  /* bottom-left */
        g_posBuf[8] =  0.5f;  g_posBuf[9] = -0.5f;  g_posBuf[10]= 0.0f; g_posBuf[11]= 1.0f; /* bottom-right */

        /* Red opaque (bytes R,G,B,A in BE memory) */
        g_colBuf[0] = 0xFF0000FFu;
        g_colBuf[1] = 0xFF0000FFu;
        g_colBuf[2] = 0xFF0000FFu;

        /* Shaders se cargan 1 sola vez en init (patron rsxtest): no recargar por frame */
        rsxBindVertexArrayAttrib(g_ctx, GCM_VERTEX_ATTRIB_POS,    0, g_pos_offset, 4*sizeof(float), 4, GCM_VERTEX_DATA_TYPE_F32, GCM_LOCATION_RSX);
        rsxBindVertexArrayAttrib(g_ctx, GCM_VERTEX_ATTRIB_COLOR0, 0, g_col_offset, sizeof(u32),     4, GCM_VERTEX_DATA_TYPE_U8,  GCM_LOCATION_RSX);
        rsxDrawVertexArray(g_ctx, GCM_TYPE_TRIANGLES, 0, 3);
    }

    /* Flip = patron TCOAAL PS3: flip_done() + label + gcmSetFlip + flush (sin
       gcmSetWaitFlip ni rsxFinish por frame). */
    if (!flipDone()) {
        char b[96];
        sprintf(b, "RSX: flip skip frame=%u\n", (unsigned)g_frame);
        rawDiag(b);
    } else {
        rsxSetWriteBackendLabel(g_ctx, GCM_LABEL_INDEX, s_labelVal);
        gcmResetFlipStatus();
        gcmSetFlip(g_ctx, g_curBuf);
        rsxFlushBuffer(g_ctx);
        s_labelVal++;
        g_firstFlip = 0;

        if ((g_frame % 60) == 0) {
            char b[96];
            sprintf(b, "RSX: endFrame %u flipped buf=%u\n", (unsigned)g_frame, (unsigned)g_curBuf);
            rawDiag(b);
        }
    }

    g_curBuf ^= 1;
    g_frame++;
}
