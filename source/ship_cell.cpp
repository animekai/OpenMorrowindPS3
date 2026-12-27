#include "ship_cell.hpp"
#include "mwc1_cell_ps3.hpp"
#include "ps3_log.h"

#include <math.h>
#include <malloc.h>
#include <stdio.h>
#include <string.h>
#include <unistd.h>
#include <fcntl.h>
#include <sys/systime.h>

/* Limite de triangulos por frame (0 = sin limite). Ajustable si los FPS
 * fluctuan al acercarse a la nave: reduce carga de PPU y ancho de banda RSX. */
#define SHIP_MAX_TRIS_PER_FRAME 0u

static void rawShip(const char* msg)
{
    int fd = open("/dev_hdd0/openmorrowindps3_diag.log", O_WRONLY | O_CREAT | O_APPEND, 0644);
    if (fd >= 0) { write(fd, msg, strlen(msg)); close(fd); }
}

static void norm3(float v[3])
{
    float l = sqrtf(v[0]*v[0] + v[1]*v[1] + v[2]*v[2]);
    if (l > 1e-8f) { v[0] /= l; v[1] /= l; v[2] /= l; }
}

static void cross3(const float a[3], const float b[3], float r[3])
{
    r[0] = a[1]*b[2] - a[2]*b[1];
    r[1] = a[2]*b[0] - a[0]*b[2];
    r[2] = a[0]*b[1] - a[1]*b[0];
}

static float dot3(const float a[3], const float b[3])
{
    return a[0]*b[0] + a[1]*b[1] + a[2]*b[2];
}

struct Mat4 { float m[4][4]; };

static Mat4 perspective(float fovYdeg, float aspect, float zn, float zf)
{
    Mat4 r; memset(&r, 0, sizeof(r));
    float fy = 1.0f / tanf(fovYdeg * 0.01745329252f * 0.5f);
    float fx = fy / aspect;
    r.m[0][0] = fx;
    r.m[1][1] = fy;
    r.m[2][2] = (zf + zn) / (zn - zf);
    r.m[2][3] = (2.0f * zf * zn) / (zn - zf);
    r.m[3][2] = -1.0f;
    return r;
}

static Mat4 lookAt(const float eye[3], const float target[3], const float upIn[3])
{
    float f[3] = { target[0]-eye[0], target[1]-eye[1], target[2]-eye[2] };
    norm3(f);
    float up[3] = { upIn[0], upIn[1], upIn[2] };
    float s[3]; cross3(f, up, s); norm3(s);
    float u[3]; cross3(s, f, u);

    Mat4 r; memset(&r, 0, sizeof(r));
    r.m[0][0] = s[0]; r.m[0][1] = s[1]; r.m[0][2] = s[2]; r.m[0][3] = -dot3(s, eye);
    r.m[1][0] = u[0]; r.m[1][1] = u[1]; r.m[1][2] = u[2]; r.m[1][3] = -dot3(u, eye);
    r.m[2][0] =-f[0]; r.m[2][1] =-f[1]; r.m[2][2] =-f[2]; r.m[2][3] =  dot3(f, eye);
    r.m[3][3] = 1.0f;
    return r;
}

static Mat4 mul4(const Mat4& a, const Mat4& b)
{
    Mat4 r;
    for (int i = 0; i < 4; i++)
        for (int j = 0; j < 4; j++) {
            float s = 0.0f;
            for (int k = 0; k < 4; k++) s += a.m[i][k] * b.m[k][j];
            r.m[i][j] = s;
        }
    return r;
}

bool shipCellLoad(const char* path, ShipMesh& out)
{
    out.worldPos = NULL; out.colors = NULL; out.triIdx = NULL;
    out.numVerts = 0; out.numTris = 0;

    uint64_t t0 = sysGetSystemTime();
    ps3LogInfo("SHIP: cargando %s", path);
    rawShip("SHIP: load begin\n");

    McCell cell;
    if (!mwc1LoadFromFile(path, cell)) {
        ps3LogError("SHIP: mwc1LoadFromFile FAIL (%s)", path);
        rawShip("SHIP: load FAIL\n");
        return false;
    }
    uint32_t loadMs = (uint32_t)((sysGetSystemTime() - t0) / 1000ULL);

    uint32_t totalVerts = 0, totalIndices = 0;
    for (const auto& b : cell.batches)
        if (b.indices.size() >= 3 && !b.vertices.empty()) {
            totalVerts += (uint32_t)b.vertices.size();
            totalIndices += (uint32_t)b.indices.size();
        }
    ps3LogInfo("SHIP: MWC1 v%u batches=%u verts=%u indices=%u tris=%u textures=%u load=%ums",
               cell.version, (unsigned)cell.batches.size(), totalVerts, totalIndices,
               totalIndices / 3, (unsigned)cell.textureNames.size(), loadMs);
    rawShip("SHIP: parse OK\n");
    if (totalVerts == 0 || totalIndices < 3) { mwc1FreeCell(cell); return false; }

    float* pos = (float*)memalign(64, (size_t)totalVerts * 3 * sizeof(float));
    uint32_t* col = (uint32_t*)memalign(64, (size_t)totalVerts * sizeof(uint32_t));
    uint32_t* idx = (uint32_t*)memalign(64, (size_t)totalIndices * sizeof(uint32_t));
    if (!pos || !col || !idx) {
        ps3LogError("SHIP: world mesh alloc FAIL");
        free(pos); free(col); free(idx);
        mwc1FreeCell(cell);
        return false;
    }

    uint32_t vOff = 0, iOff = 0;
    float bmin[3] = { 1e9f, 1e9f, 1e9f }, bmax[3] = { -1e9f, -1e9f, -1e9f };
    for (const auto& b : cell.batches) {
        const size_t nv = b.vertices.size(), ni = b.indices.size();
        if (ni < 3 || nv == 0) continue;
        for (size_t i = 0; i < nv; i++) {
            const McVertex& v = b.vertices[i];
            pos[(vOff + i)*3 + 0] = v.x;
            pos[(vOff + i)*3 + 1] = v.y;
            pos[(vOff + i)*3 + 2] = v.z;
            col[vOff + i] = ((uint32_t)v.r << 24) | ((uint32_t)v.g << 16) |
                            ((uint32_t)v.b << 8) | 0xFFu;
            if (v.x < bmin[0]) bmin[0] = v.x;
            if (v.x > bmax[0]) bmax[0] = v.x;
            if (v.y < bmin[1]) bmin[1] = v.y;
            if (v.y > bmax[1]) bmax[1] = v.y;
            if (v.z < bmin[2]) bmin[2] = v.z;
            if (v.z > bmax[2]) bmax[2] = v.z;
        }
        for (size_t i = 0; i < ni; i++) {
            uint16_t vi = b.indices[i];
            idx[iOff + i] = vOff + vi;
        }
        vOff += (uint32_t)nv;
        iOff += (uint32_t)ni;
    }
    mwc1FreeCell(cell);

    ps3LogInfo("SHIP: bounds min=(%.1f,%.1f,%.1f) max=(%.1f,%.1f,%.1f)",
               bmin[0], bmin[1], bmin[2], bmax[0], bmax[1], bmax[2]);
    uint32_t ms = (uint32_t)((sysGetSystemTime() - t0) / 1000ULL);
    ps3LogInfo("SHIP: world mesh listo verts=%u tris=%u total=%ums",
               vOff, iOff / 3, ms);
    {
        char b[160];
        sprintf(b, "SHIP: LOAD OK verts=%u tris=%u ms=%u\n",
                (unsigned)vOff, (unsigned)(iOff/3), ms);
        rawShip(b);
    }

    out.worldPos = pos;
    out.colors = col;
    out.triIdx = idx;
    out.numVerts = vOff;
    out.numTris = iOff / 3;
    return true;
}

void shipCellFree(ShipMesh& m)
{
    free(m.worldPos); free(m.colors); free(m.triIdx);
    m.worldPos = NULL; m.colors = NULL; m.triIdx = NULL;
    m.numVerts = 0; m.numTris = 0;
}

void shipCellBuildMvp(const ShipCamera& cam, float mvp[16])
{
    float f[3] = { cosf(cam.yaw) * cosf(cam.pitch),
                   sinf(cam.yaw) * cosf(cam.pitch),
                   sinf(cam.pitch) };
    float target[3] = { cam.pos[0] + f[0]*100.0f,
                        cam.pos[1] + f[1]*100.0f,
                        cam.pos[2] + f[2]*100.0f };
    float up[3] = { 0.0f, 0.0f, 1.0f };
    Mat4 view = lookAt(cam.pos, target, up);
    Mat4 proj = perspective(cam.fov, 1280.0f / 720.0f, 1.0f, 15000.0f);
    Mat4 m = mul4(proj, view);
    for (int i = 0; i < 4; i++)
        for (int j = 0; j < 4; j++)
            mvp[i*4 + j] = m.m[i][j];
}

bool shipCellProject(const ShipMesh& mesh, const float mvp[16],
                     float* outClip, uint32_t& outVerts, uint32_t& culledTris)
{
    outVerts = 0;
    culledTris = 0;
    if (!mesh.worldPos || !mesh.triIdx || !outClip) return false;

    /* Scratch reutilizado entre frames (sin malloc/free por frame) */
    static float* cp = NULL;
    static uint8_t* ok = NULL;
    static uint32_t scratchCap = 0;
    if (mesh.numVerts > scratchCap) {
        float* ncp = (float*)realloc(cp, (size_t)mesh.numVerts * 4 * sizeof(float));
        uint8_t* nok = (uint8_t*)realloc(ok, mesh.numVerts);
        if (!ncp || !nok) return false;
        cp = ncp; ok = nok; scratchCap = mesh.numVerts;
    }

    for (uint32_t i = 0; i < mesh.numVerts; i++) {
        float x = mesh.worldPos[i*3 + 0];
        float y = mesh.worldPos[i*3 + 1];
        float z = mesh.worldPos[i*3 + 2];
        /* mvp guardado por FILAS: clip[row] = sum(mvp[row*4+col] * v[col]) */
        float w = mvp[12]*x + mvp[13]*y + mvp[14]*z + mvp[15];
        ok[i] = (w > 1.0f) ? 1 : 0;
        if (!ok[i]) continue;
        cp[i*4 + 0] = (mvp[0]*x + mvp[1]*y + mvp[2]*z  + mvp[3]) / w;
        cp[i*4 + 1] = (mvp[4]*x + mvp[5]*y + mvp[6]*z  + mvp[7]) / w;
        cp[i*4 + 2] = (mvp[8]*x + mvp[9]*y + mvp[10]*z + mvp[11]) / w;
        cp[i*4 + 3] = 1.0f;
    }

    uint32_t maxTris = SHIP_MAX_TRIS_PER_FRAME ? SHIP_MAX_TRIS_PER_FRAME : mesh.numTris;
    for (uint32_t t = 0; t < mesh.numTris; t++) {
        uint32_t i0 = mesh.triIdx[t*3 + 0];
        uint32_t i1 = mesh.triIdx[t*3 + 1];
        uint32_t i2 = mesh.triIdx[t*3 + 2];
        if (!ok[i0] || !ok[i1] || !ok[i2]) { culledTris++; continue; }
        float x0 = cp[i0*4], x1 = cp[i1*4], x2 = cp[i2*4];
        float y0 = cp[i0*4+1], y1 = cp[i1*4+1], y2 = cp[i2*4+1];
        if ((x0 < -1 && x1 < -1 && x2 < -1) || (x0 > 1 && x1 > 1 && x2 > 1) ||
            (y0 < -1 && y1 < -1 && y2 < -1) || (y0 > 1 && y1 > 1 && y2 > 1)) {
            culledTris++; continue;
        }
        if ((outVerts / 3) >= maxTris) { culledTris++; continue; }
        memcpy(outClip + outVerts*4, cp + i0*4, 4 * sizeof(float));
        memcpy(outClip + (outVerts+1)*4, cp + i1*4, 4 * sizeof(float));
        memcpy(outClip + (outVerts+2)*4, cp + i2*4, 4 * sizeof(float));
        outVerts += 3;
    }
    return true;
}
