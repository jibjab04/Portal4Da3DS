#pragma once
#include "math3d.h"
#include "tex.h"
#include <stdint.h>
#include <stdbool.h>

typedef struct {
    float x, y, z;
    float u, v;
    int8_t nx, ny, nz;
    uint8_t pad;
} P3ModelVert;

typedef struct {
    uint32_t flags;
    uint8_t r, g, b, pad;
    char texName[64];
    P3Tex* tex;
} P3ModelMat;

typedef struct {
    uint16_t matRef;
    uint16_t pad;
    int32_t firstVert;
    int32_t vertCount;
} P3ModelMesh;

typedef struct {
    char name[128];
    int32_t numMats, numSkinFam, numSkinRef, numMeshes, numVerts;
    Vec3 mn, mx;
    P3ModelMat* mats;
    uint16_t* skins;
    P3ModelMesh* meshes;
    P3ModelVert* verts; // allocated via linearAlloc
    bool loaded;
    bool pinned;
    bool hasTranslucent;
} P3Model;

void model_init(void);
void model_clear_map_cache(void);
void model_shutdown(void);
P3Model* model_load(const char* mdlPath);
