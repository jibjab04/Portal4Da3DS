#pragma once
#include "math3d.h"
#include "tex.h"
#include <citro3d.h>
#include <stdint.h>
#include <stdbool.h>

// Material flags matching Materials.cs
#define MAT_NOPORTAL    (1u << 0)
#define MAT_TRANSLUCENT (1u << 1)
#define MAT_ALPHATEST   (1u << 2)
#define MAT_ADDITIVE    (1u << 3)
#define MAT_NODRAW      (1u << 4)
#define MAT_WATER       (1u << 5)
#define MAT_FIZZLER     (1u << 6)
#define MAT_SKY         (1u << 7)
#define MAT_UNLIT       (1u << 8)
#define MAT_GLASS       (1u << 9)
#define MAT_NOCULL      (1u << 10)

// Source BSP contents flags
#define CONTENTS_SOLID      0x00000001
#define CONTENTS_WINDOW     0x00000002
#define CONTENTS_GRATE      0x00000008
#define CONTENTS_PLAYERCLIP 0x00010000
#define MASK_SHOT_PORTAL    (CONTENTS_SOLID | CONTENTS_WINDOW)
#define MASK_SOLID          (CONTENTS_SOLID | CONTENTS_WINDOW | CONTENTS_GRATE)
#define MASK_PLAYERSOLID    (MASK_SOLID | CONTENTS_PLAYERCLIP)

typedef struct {
    float x, y, z;
    float u, v;
    float lu, lv;
} P3WorldVert;

typedef struct {
    uint32_t flags;
    uint8_t r, g, b, pad;
    char texName[64];
    P3Tex* tex;
    P3Tex* texFrame1; // optional alternate frame (_f1) for toggleable orange indicators / checkmarks!
} P3MapMat;

typedef struct {
    uint16_t mat;
    uint16_t lmPage;
    int16_t cluster;
    uint16_t model;
    int32_t firstVert;
    int32_t vertCount;
    Vec3 mn, mx;
} P3Chunk;

typedef struct { float nx, ny, nz, d; } P3Plane;
typedef struct { int32_t plane, child0, child1; } P3Node;
typedef struct {
    int32_t contents;
    int16_t cluster;
    uint16_t pad;
    uint32_t firstLeafBrush;
    uint32_t numLeafBrushes;
    uint8_t ambient[18];
    uint16_t pad2;
} P3Leaf;

typedef struct { int32_t firstSide, numSides, contents; } P3Brush;
typedef struct { uint32_t plane; int16_t mat; uint8_t bevel, pad; } P3BrushSide;
typedef struct {
    Vec3 mn, mx, origin;
    int32_t headNode;
    int32_t firstChunk;
    int32_t numChunks;
} P3SubModel;

#define CHUNK_FLAG_GOO       (1u << 0)
#define CHUNK_FLAG_GOO_DUP   (1u << 1)
#define CHUNK_FLAG_SUBMERGED (1u << 2)
#define MAX_GOO_PLANES       48

typedef struct {
    float mnX, mnY, mxX, mxY, z;
} P3GooPlane;

typedef struct {
    char name[64];
    char chamberLabel[16];
    bool loaded;

    int32_t numMats;     P3MapMat* mats;
    int32_t numLmPages;  int32_t lmPageSize; C3D_Tex* lmTex;
    int32_t numVerts;    P3WorldVert* verts; // linearAlloc
    int32_t numChunks;   P3Chunk* chunks;
    int32_t numPlanes;   P3Plane* planes;
    int32_t numNodes;    P3Node* nodes;
    int32_t numLeaves;   P3Leaf* leaves;
    int32_t numLeafBrushes; uint32_t* leafBrushes;
    int32_t numBrushes;  P3Brush* brushes;
    int32_t numBrushSides; P3BrushSide* brushSides;
    int32_t numModels;   P3SubModel* models;
    int32_t visClusters; int32_t visRowBytes; uint8_t* visData;
    char* entText;       int32_t entLen;

    uint32_t* brushGen;
    uint32_t curGen;
    uint8_t* chunkFlags;
    P3GooPlane gooPlanes[MAX_GOO_PLANES];
    int numGooPlanes;
    Vec3 worldMin, worldMax;
} P3Map;

typedef struct {
    float fraction;
    Vec3 endpos;
    Vec3 normal;
    int hitMat;       // material index or -1
    int hitEnt;       // entity index or -1
    int hitBrush;
    bool startSolid;
    bool allSolid;
} TraceResult;

extern P3Map g_map;

typedef void (*MapProgressCb)(float progress, const char* stage);
void map_set_progress_cb(MapProgressCb cb);

bool map_load(const char* mapName, const char* chamberLabel);
void map_unload(void);

int map_point_leaf(Vec3 p);
int map_point_cluster(Vec3 p);
bool map_cluster_visible(int fromCluster, int toCluster);
void map_leaf_ambient(Vec3 p, float outRgb[3]);

// World + brush-entity collision sweep. Pass ignorePortals=false for player/cube movement through active portals.
TraceResult map_trace_box(Vec3 start, Vec3 end, Vec3 halfExt, uint32_t mask, bool checkPortalCarve);
TraceResult map_trace_ray(Vec3 start, Vec3 end, uint32_t mask);

// Helper used by entity system to trace against a specific submodel (e.g. func_door/func_brush)
void map_trace_submodel(int modelIdx, Vec3 offset, Vec3 start, Vec3 end, Vec3 halfExt, uint32_t mask, int entIdx, bool checkPortalCarve, TraceResult* tr);
void map_trace_submodel_rotated(int modelIdx, Vec3 origin, Vec3 fwd, Vec3 left, Vec3 up, Vec3 start, Vec3 end, Vec3 halfExt, uint32_t mask, int entIdx, TraceResult* tr);
