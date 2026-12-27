//
// mwc1_cell_ps3.cpp — Cargador de celdas MWC1 (.cel) para PS3.
// Los archivos MWC1 son little-endian (PC); PS3 es big-endian, por lo que
// cada campo entero/flotante se lee con byte-swap.
//
// Formato soportado: versión 5 (vértices packed: s16 pos[4] + s16 uv[2] + uint8_t rgba[4]).
// La compresión de plano/delta (formato >=7) no se aplica en esta primera versión.
//
#include "mwc1_cell_ps3.hpp"

#include <cstring>
#include <cstdio>
#include <cmath>
#include <fstream>
#include <zlib.h>

// ---------------------------------------------------------------------------
// Lectura little-endian con byte-swap para PS3 (big-endian)
// ---------------------------------------------------------------------------

static uint16_t readU16LE(const uint8_t* p)
{
    uint16_t v;
    memcpy(&v, p, 2);
    return __builtin_bswap16(v);
}

static int16_t readS16LE(const uint8_t* p)
{
    return (int16_t)readU16LE(p);
}

static uint32_t readU32LE(const uint8_t* p)
{
    uint32_t v;
    memcpy(&v, p, 4);
    return __builtin_bswap32(v);
}

static int32_t readS32LE(const uint8_t* p)
{
    return (int32_t)readU32LE(p);
}

static float readF32LE(const uint8_t* p)
{
    uint32_t v = readU32LE(p);
    float f;
    memcpy(&f, &v, 4);
    return f;
}

static bool isFinite(float v)
{
    return std::isfinite(v);
}

// ---------------------------------------------------------------------------
// Descompresión de plano/delta (formato MWC1 >= 7, components/misc/planes.hpp)
// ---------------------------------------------------------------------------

// Planes de `count` registros de `size` bytes -> registros
static void unplane(uint8_t* data, uint32_t count, uint32_t size)
{
    std::vector<uint8_t> tmp(data, data + count * size);
    for (uint32_t b = 0; b < size; b++)
    {
        const uint8_t* src = &tmp[b * count];
        for (uint32_t i = 0; i < count; i++)
            data[i * size + b] = src[i];
    }
}

// Running sums of the 16-bit field at `offset` in each record (wrapping).
// PS3 es big-endian: lee/escribe cada s16 como little-endian explícito.
static void undelta16_be(uint8_t* data, uint32_t count, uint32_t size, uint32_t offset)
{
    int16_t prev = 0;
    for (uint32_t i = 0; i < count; i++)
    {
        // Leer 2 bytes como little-endian
        int16_t v = (int16_t)((data[i * size + offset + 1] << 8) | data[i * size + offset]);
        v = (int16_t)(v + prev);
        // Escribir de vuelta como little-endian
        data[i * size + offset] = (uint8_t)(v & 0xFF);
        data[i * size + offset + 1] = (uint8_t)((v >> 8) & 0xFF);
        prev = v;
    }
}

// Array de `count` enteros de `width` bytes, delta coded then split into planes
static void unpackInts(uint8_t* data, uint32_t count, uint32_t width)
{
    unplane(data, count, width);
    if (width == 2)
        undelta16_be(data, count, 2, 0);
    else
        undelta16_be(data, count, 4, 0);
}

// ---------------------------------------------------------------------------
// Carga desde memoria
// ---------------------------------------------------------------------------

bool mwc1LoadFromMemory(const uint8_t* data, size_t size, McCell& out)
{
    size_t off = 0;
    auto need = [&](size_t n) {
        return off + n <= size;
    };

    // ---- CellHeader (44 bytes) ----
    if (!need(44)) return false;
    const uint8_t* h = data + off;
    off += 44;

    if (memcmp(h, "MWC1", 4) != 0) return false;
    uint32_t version = readU32LE(h + 4);
    uint32_t flags = readU32LE(h + 8);
    float spawn[3] = { readF32LE(h + 12), readF32LE(h + 16), readF32LE(h + 20) };
    float yaw = readF32LE(h + 24);
    float pitch = readF32LE(h + 28);
    memcpy(out.ambient, h + 32, 4);
    memcpy(out.fog, h + 36, 4);
    float fogDensity = readF32LE(h + 40);

    if (version < 1 || version > 11) return false;
    if (!isFinite(spawn[0]) || !isFinite(spawn[1]) || !isFinite(spawn[2])
        || !isFinite(yaw) || !isFinite(pitch) || !isFinite(fogDensity))
        return false;

    out.version = version;
    out.flags = flags;
    memcpy(out.spawn, spawn, sizeof(spawn));
    out.yaw = yaw;
    out.pitch = pitch;
    out.fogDensity = fogDensity;

    // ---- CellHeaderV4 (28 bytes: fogStart/fogEnd/waterZ + bounds[4]) ----
    if (version >= 4)
    {
        if (!need(28)) return false;
        const uint8_t* h4 = data + off;
        off += 28;
        float fogStart = readF32LE(h4 + 0);
        float fogEnd = readF32LE(h4 + 4);
        float waterZ = readF32LE(h4 + 8);
        float b0 = readF32LE(h4 + 12);
        float b1 = readF32LE(h4 + 16);
        float b2 = readF32LE(h4 + 20);
        float b3 = readF32LE(h4 + 24);
        if (!isFinite(fogStart) || !isFinite(fogEnd) || !isFinite(waterZ)
            || !isFinite(b0) || !isFinite(b1) || !isFinite(b2) || !isFinite(b3)
            || b0 > b2 || b1 > b3)
            return false;
        out.fogStart = fogStart;
        out.fogEnd = fogEnd;
        out.waterZ = waterZ;
        out.bounds[0] = b0; out.bounds[1] = b1;
        out.bounds[2] = b2; out.bounds[3] = b3;
    }

    // ---- Nombres de textura ----
    if (!need(4)) return false;
    uint32_t numTextures = readU32LE(data + off);
    off += 4;
    if (numTextures > (size - off) / 64) return false;
    out.textureNames.resize(numTextures);
    for (uint32_t i = 0; i < numTextures; i++)
    {
        char name[65] = {0};
        memcpy(name, data + off, 64);
        off += 64;
        out.textureNames[i] = name;
    }

    // ---- Batches ----
    if (!need(4)) return false;
    uint32_t numBatches = readU32LE(data + off);
    off += 4;

    for (uint32_t bi = 0; bi < numBatches; bi++)
    {
        // BatchHeader (16 bytes)
        if (!need(16)) return false;
        const uint8_t* bh = data + off;
        off += 16;
        int32_t tex = readS32LE(bh + 0);
        uint8_t bflags = bh[4];
        uint8_t alphaRef = bh[5];
        uint16_t pad = readU16LE(bh + 6);
        uint32_t numVerts = readU32LE(bh + 8);
        uint32_t numIndices = readU32LE(bh + 12);

        if (numIndices < 3 || numIndices % 3 != 0) continue; // batch sin triángulos completos
        if (numVerts == 0) continue;

        // v4+: bmin[3] + bmax[3] (24 bytes) - los usamos para culling opcional
        float bmin[3] = {-1e9f, -1e9f, -1e9f}, bmax[3] = {1e9f, 1e9f, 1e9f};
        // v5+: posOffset[3] + posScale[3] + uvScale[2] (32 bytes)
        float posOffset[3] = {0, 0, 0}, posScale[3] = {1, 1, 1}, uvScale[2] = {1, 1};
        if (version >= 4)
        {
            if (!need(24)) return false;
            const uint8_t* b = data + off;
            off += 24;
            bmin[0] = readF32LE(b + 0); bmin[1] = readF32LE(b + 4); bmin[2] = readF32LE(b + 8);
            bmax[0] = readF32LE(b + 12); bmax[1] = readF32LE(b + 16); bmax[2] = readF32LE(b + 20);
        }
        if (version >= 5)
        {
            if (!need(32)) return false;
            const uint8_t* v5 = data + off;
            off += 32;
            posOffset[0] = readF32LE(v5 + 0); posOffset[1] = readF32LE(v5 + 4); posOffset[2] = readF32LE(v5 + 8);
            posScale[0] = readF32LE(v5 + 12); posScale[1] = readF32LE(v5 + 16); posScale[2] = readF32LE(v5 + 20);
            uvScale[0] = readF32LE(v5 + 24); uvScale[1] = readF32LE(v5 + 28);
        }

        // v7+: flipFrames/cols/rows/fps (4 bytes) — saltar si versión >= 8
        if (version >= 8)
        {
            if (!need(4)) return false;
            off += 4;
        }
        // v9+: scrollU/scrollV (4 bytes) — saltar
        if (version >= 9)
        {
            if (!need(4)) return false;
            off += 4;
        }
        // v10+: lamp[4] (4 bytes) — saltar
        if (version >= 10)
        {
            if (!need(4)) return false;
            off += 4;
        }

        // ---- Vértices: numVerts * 16 bytes (copiar a buffer mutable para descomprimir) ----
        size_t vbytes = (size_t)numVerts * 16;
        if (!need(vbytes)) return false;
        std::vector<uint8_t> vraw(data + off, data + off + vbytes);
        off += vbytes;

        // ---- Índices: numIndices * 2 bytes (copiar a buffer mutable para descomprimir) ----
        size_t ibytes = (size_t)numIndices * 2;
        if (!need(ibytes)) return false;
        std::vector<uint8_t> iraw(data + off, data + off + ibytes);
        off += ibytes;

        // Padding a 4 bytes si numIndices es impar
        if (numIndices & 1)
        {
            if (!need(2)) return false;
            off += 2;
        }

        // Descompresión plano/delta (formato MWC1 >= 7)
        if (version >= 7)
        {
            // Vértices: unplane + undelta16 en pos.x (offset 0), pos.y (offset 2), pos.z (offset 4)
            unplane(vraw.data(), numVerts, 16);
            undelta16_be(vraw.data(), numVerts, 16, 0);
            undelta16_be(vraw.data(), numVerts, 16, 2);
            undelta16_be(vraw.data(), numVerts, 16, 4);
            // Índices: unplane + undelta16
            unpackInts(iraw.data(), numIndices, 2);
        }

        McBatch batch;
        batch.texIndex = tex;
        batch.flags = bflags;
        batch.vertices.reserve(numVerts);
        batch.indices.reserve(numIndices);

        for (uint32_t vi = 0; vi < numVerts; vi++)
        {
            const uint8_t* v = vraw.data() + vi * 16;
            int16_t px = readS16LE(v + 0);
            int16_t py = readS16LE(v + 2);
            int16_t pz = readS16LE(v + 4);
            // v[6] = w (brillo lámpara), ignorado por ahora
            int16_t tu = readS16LE(v + 8);
            int16_t tv = readS16LE(v + 10);
            uint8_t r = v[12], g = v[13], b = v[14], a = v[15];

            McVertex mv;
            mv.x = posOffset[0] + (float)px * posScale[0];
            mv.y = posOffset[1] + (float)py * posScale[1];
            mv.z = posOffset[2] + (float)pz * posScale[2];
            mv.u = (float)tu * uvScale[0];
            mv.v = (float)tv * uvScale[1];
            mv.r = r; mv.g = g; mv.b = b; mv.a = a;
            batch.vertices.push_back(mv);
        }

        for (uint32_t ii = 0; ii < numIndices; ii++)
        {
            batch.indices.push_back(readU16LE(iraw.data() + ii * 2));
        }

        out.batches.push_back(std::move(batch));
    }

    return true;
}

// ---------------------------------------------------------------------------
// Carga desde archivo
// ---------------------------------------------------------------------------

bool mwc1LoadFromFile(const char* path, McCell& out)
{
    std::ifstream f(path, std::ios::binary);
    if (!f) return false;
    f.seekg(0, std::ios::end);
    size_t size = (size_t)f.tellg();
    f.seekg(0, std::ios::beg);
    std::vector<uint8_t> buf(size);
    if (!f.read((char*)buf.data(), size)) return false;

    // Detectar MWZ1 (comprimido con zlib): magic "MWZ1" + 4 bytes de relleno + zlib stream
    if (size >= 8 && memcmp(buf.data(), "MWZ1", 4) == 0)
    {
        // Estimar tamaño descomprimido (mwpsp-full usa ~3x el comprimido)
        uLongf destSize = (uLongf)size * 10;
        std::vector<uint8_t> decompressed(destSize);
        int ret = uncompress(decompressed.data(), &destSize, buf.data() + 8, size - 8);
        if (ret == Z_BUF_ERROR)
        {
            // El destino era muy pequeño, intentar con tamaño mayor
            destSize = (uLongf)size * 100;
            decompressed.resize(destSize);
            ret = uncompress(decompressed.data(), &destSize, buf.data() + 8, size - 8);
        }
        if (ret != Z_OK)
        {
            fprintf(stderr, "mwc1: error descomprimiendo MWZ1 en %s: %d\n", path, ret);
            return false;
        }
        decompressed.resize(destSize);
        return mwc1LoadFromMemory(decompressed.data(), destSize, out);
    }

    return mwc1LoadFromMemory(buf.data(), size, out);
}

void mwc1FreeCell(McCell& cell)
{
    cell.batches.clear();
    cell.textureNames.clear();
}
