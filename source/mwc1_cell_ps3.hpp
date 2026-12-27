#pragma once

#include <cstdint>
#include <vector>
#include <string>

// Estructura de una celda MWC1 descomprimida, lista para renderizar en PS3.
// Los datos del archivo son little-endian (PC); PS3 es big-endian, por lo que
// el cargador aplica byte-swap al leer cada campo.
struct McVertex {
    float x, y, z;       // posición mundial (ya descomprimida: offset + s16 * scale)
    float u, v;          // coordenadas de textura (ya descomprimidas: s16 * uvScale)
    uint8_t r, g, b, a;  // color de vértice
};

struct McBatch {
    int32_t  texIndex;   // índice de textura, -1 = sin textura (colores de vértice)
    uint32_t flags;      // flags del batch
    std::vector<McVertex> vertices;
    std::vector<uint16_t> indices;
};

struct McCell {
    uint32_t version = 0;
    uint32_t flags = 0;
    float spawn[3] = {0, 0, 0};
    float yaw = 0, pitch = 0;
    uint8_t ambient[4] = {0, 0, 0, 0};
    uint8_t fog[4] = {0, 0, 0, 0};
    float fogDensity = 0;
    float fogStart = 0, fogEnd = 0, waterZ = 0;
    float bounds[4] = {0, 0, 0, 0};
    std::vector<McBatch> batches;
    std::vector<std::string> textureNames;
};

// Carga una celda MWC1 desde un buffer en memoria (little-endian).
// Devuelve true si tuvo éxito. El buffer no se modifica.
bool mwc1LoadFromMemory(const uint8_t* data, size_t size, McCell& out);

// Carga una celda MWC1 desde un archivo en la PS3.
bool mwc1LoadFromFile(const char* path, McCell& out);

// Libera recursos de la celda (vectores se limpian solos).
void mwc1FreeCell(McCell& cell);
