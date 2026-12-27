#pragma once
#include <stdint.h>
#include <stddef.h>

/* Malla del barco en coordenadas del mundo (MWC1), lista para reproyectar
 * cada frame segun la camara. Todo en float nativo del PPU (Big-Endian). */
struct ShipMesh {
    float*   worldPos = NULL;  /* 3 floats por vertice unico */
    uint32_t* colors  = NULL;  /* 1 u32 por vertice unico: bytes R,G,B,A en BE */
    uint32_t* triIdx  = NULL;  /* 3 indices u32 por triangulo */
    uint32_t numVerts = 0;
    uint32_t numTris  = 0;
};

struct ShipCamera {
    float pos[3];
    float yaw;    /* radianes, plano XY (Z = arriba) */
    float pitch;  /* radianes, + = mirar arriba */
    float fov;    /* grados verticales */
};

/* Carga imperial_prison_ship.cel (MWC1/MWZ1) y construye la malla de mundo */
bool shipCellLoad(const char* path, ShipMesh& out);
void shipCellFree(ShipMesh& m);

/* Construye matriz MVP (filas, 4x4, column-vector: clip = MVP * (x,y,z,1)) */
void shipCellBuildMvp(const ShipCamera& cam, float mvp[16]);

/* Proyecta vertices unicos y expande triangulos a lista no indexada de
 * clip-space (4 float por vertice) con culling de near/frustum.
 * outClip debe tener capacidad para numTris*3*4 floats. */
bool shipCellProject(const ShipMesh& mesh, const float mvp[16],
                     float* outClip, uint32_t& outVerts, uint32_t& culledTris);
