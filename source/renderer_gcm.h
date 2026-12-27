#pragma once
#include <stdint.h>
#ifdef __cplusplus
extern "C" {
#endif
bool rendererGcmInit(int width, int height);
bool rendererGcmSetMesh(const float* clipPos, const uint32_t* colors, uint32_t maxVerts);
bool rendererGcmUpdateMesh(const float* clipPos, uint32_t numVerts);
void rendererGcmShutdown(void);
void rendererGcmBeginFrame(void);
void rendererGcmEndFrame(void);
#ifdef __cplusplus
}
#endif
