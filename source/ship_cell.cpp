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

/*
 * Recorte completo del frustum (Sutherland-Hodgman contra los 6 planos).
 *
 * Sin esto, cualquier vertice con w pequeno pero x/y grandes produce NDC de
 * centenas: el RSX rasteriza un triangulo gigante que barre la pantalla.
 * Al estar quieto son siempre los mismos (estables) y al moverte cambian de
 * vertice cada frame ("se reescanean"). Medido sobre el .cel real: hasta
 * maxNDC ~445 con la camara dentro del casco.
 *
 * Planos (f = distancia con signo, dentro si f >= 0):
 *   0 near    f =  w - NEAR
 *   1 far     f =  FAR - w
 *   2 left    f =  x + w
 *   3 right   f =  w - x
 *   4 bottom  f =  y + w
 *   5 top     f =  w - y
 *
 * Un triangulo (3 verts) recortado por 6 planos produce como maximo 3+6 = 9
 * vertices; se usa un buffer de 12 por margenes.
 */
#define SHIP_NEAR 1.0f
#define SHIP_FAR  15000.0f
#define SHIP_CLIP_MAXVERTS 12

static inline float clipPlaneVal(const float* p, int plane)
{
    float w = p[3];
    switch (plane) {
        case 0:  return w - SHIP_NEAR;
        case 1:  return SHIP_FAR - w;
        case 2:  return p[0] + w;
        case 3:  return w - p[0];
        case 4:  return p[1] + w;
        default: return w - p[1];
    }
}

static inline bool clipInsideAll(const float* p)
{
    for (int plane = 0; plane < 6; plane++)
        if (clipPlaneVal(p, plane) < 0.0f) return false;
    return true;
}

static uint32_t clipPolyPlane(const float* in, uint32_t n, float* out, int plane)
{
    uint32_t m = 0;
    for (uint32_t i = 0; i < n; i++) {
        const float* a = in + i*4;
        const float* b = in + ((i + 1) % n)*4;
        float fa = clipPlaneVal(a, plane);
        float fb = clipPlaneVal(b, plane);
        bool aIn = (fa >= 0.0f);
        bool bIn = (fb >= 0.0f);
        if (aIn) {
            out[m*4 + 0] = a[0]; out[m*4 + 1] = a[1];
            out[m*4 + 2] = a[2]; out[m*4 + 3] = a[3];
            m++;
        }
        if (aIn != bIn) {
            float t = fa / (fa - fb);
            out[m*4 + 0] = a[0] + (b[0] - a[0]) * t;
            out[m*4 + 1] = a[1] + (b[1] - a[1]) * t;
            out[m*4 + 2] = a[2] + (b[2] - a[2]) * t;
            out[m*4 + 3] = a[3] + (b[3] - a[3]) * t;
            m++;
        }
    }
    return m;
}

/* Devuelve el poligono recortado en out (maximo 9 verts) o 0 si desaparece */
static uint32_t clipTriFrustum(const float* tri, float* out)
{
    float bufA[3*4];
    float bufB[SHIP_CLIP_MAXVERTS*4];
    for (int i = 0; i < 3*4; i++) bufA[i] = tri[i];
    uint32_t n = 3;
    float* src = bufA;
    float* dst = bufB;
    for (int plane = 0; plane < 6; plane++) {
        n = clipPolyPlane(src, n, dst, plane);
        if (n < 3) return 0;
        float* tmp = src; src = dst; dst = tmp;
    }
    for (uint32_t i = 0; i < n*4; i++) out[i] = src[i];
    return n;
}

bool shipCellProject(const ShipMesh& mesh, const float mvp[16],
                     float* outClip, uint32_t& outVerts, uint32_t& culledTris)
{
    outVerts = 0;
    culledTris = 0;
    if (!mesh.worldPos || !mesh.triIdx || !outClip) return false;

    /* Scratch reutilizado entre frames (sin malloc/free por frame) */
    static float* cp = NULL;
    static uint32_t scratchCap = 0;
    if (mesh.numVerts > scratchCap) {
        float* ncp = (float*)realloc(cp, (size_t)mesh.numVerts * 4 * sizeof(float));
        if (!ncp) return false;
        cp = ncp; scratchCap = mesh.numVerts;
    }

    /* Clip-space SIN dividir (se guarda w); la division se hace ya recortado */
    for (uint32_t i = 0; i < mesh.numVerts; i++) {
        float x = mesh.worldPos[i*3 + 0];
        float y = mesh.worldPos[i*3 + 1];
        float z = mesh.worldPos[i*3 + 2];
        /* mvp guardado por FILAS: clip[row] = sum(mvp[row*4+col] * v[col]) */
        cp[i*4 + 0] = mvp[0]*x + mvp[1]*y + mvp[2]*z  + mvp[3];
        cp[i*4 + 1] = mvp[4]*x + mvp[5]*y + mvp[6]*z  + mvp[7];
        cp[i*4 + 2] = mvp[8]*x + mvp[9]*y + mvp[10]*z + mvp[11];
        cp[i*4 + 3] = mvp[12]*x + mvp[13]*y + mvp[14]*z + mvp[15];
    }

    float tri[3*4];                 /* triangulo de entrada en clip-space */
    float poly[SHIP_CLIP_MAXVERTS*4]; /* poligono recortado */
    float ndc[SHIP_CLIP_MAXVERTS*4];  /* poligono ya dividido por w */

    uint32_t maxTris = SHIP_MAX_TRIS_PER_FRAME ? SHIP_MAX_TRIS_PER_FRAME : mesh.numTris;
    for (uint32_t t = 0; t < mesh.numTris; t++) {
        uint32_t i0 = mesh.triIdx[t*3 + 0];
        uint32_t i1 = mesh.triIdx[t*3 + 1];
        uint32_t i2 = mesh.triIdx[t*3 + 2];

        tri[0*4+0] = cp[i0*4+0]; tri[0*4+1] = cp[i0*4+1];
        tri[0*4+2] = cp[i0*4+2]; tri[0*4+3] = cp[i0*4+3];
        tri[1*4+0] = cp[i1*4+0]; tri[1*4+1] = cp[i1*4+1];
        tri[1*4+2] = cp[i1*4+2]; tri[1*4+3] = cp[i1*4+3];
        tri[2*4+0] = cp[i2*4+0]; tri[2*4+1] = cp[i2*4+1];
        tri[2*4+2] = cp[i2*4+2]; tri[2*4+3] = cp[i2*4+3];

        uint32_t pn;
        if (clipInsideAll(tri + 0*4) && clipInsideAll(tri + 1*4) && clipInsideAll(tri + 2*4)) {
            /* Camino rapido: triangulo enteramente dentro del frustum */
            pn = 3;
            for (int k = 0; k < 3; k++) {
                float w = tri[k*4 + 3];
                ndc[k*4 + 0] = tri[k*4 + 0] / w;
                ndc[k*4 + 1] = tri[k*4 + 1] / w;
                ndc[k*4 + 2] = tri[k*4 + 2] / w;
                ndc[k*4 + 3] = 1.0f;
            }
        } else {
            pn = clipTriFrustum(tri, poly);
            if (pn < 3) { culledTris++; continue; }
            /* Division perspectiva ya segura: todos los w >= SHIP_NEAR */
            for (uint32_t k = 0; k < pn; k++) {
                float w = poly[k*4 + 3];
                ndc[k*4 + 0] = poly[k*4 + 0] / w;
                ndc[k*4 + 1] = poly[k*4 + 1] / w;
                ndc[k*4 + 2] = poly[k*4 + 2] / w;
                ndc[k*4 + 3] = 1.0f;
            }
        }

        /* Fan triangulation del poligono convexo recortado */
        for (uint32_t k = 2; k < pn; k++) {
            const float* a = ndc + 0;
            const float* b = ndc + (k-1)*4;
            const float* c = ndc + k*4;
            if ((outVerts / 3) >= maxTris) { culledTris++; continue; }
            memcpy(outClip + outVerts*4,       a, 4 * sizeof(float));
            memcpy(outClip + (outVerts+1)*4,   b, 4 * sizeof(float));
            memcpy(outClip + (outVerts+2)*4,   c, 4 * sizeof(float));
            outVerts += 3;
        }
    }
    return true;
}
