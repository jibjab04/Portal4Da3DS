#include "map.h"
#include "config.h"
#include "portal.h"
#include "entity.h"
#include <3ds.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <math.h>

P3Map g_map;
static MapProgressCb s_progressCb = NULL;

void map_set_progress_cb(MapProgressCb cb) {
    s_progressCb = cb;
}

static void report_progress(float p, const char* stage) {
    if (s_progressCb) s_progressCb(p, stage);
}

typedef struct {
    char id[4];
    int32_t offset;
    int32_t length;
} SecEntry;

static const SecEntry* find_sec(const SecEntry* secs, int n, const char* id) {
    for (int i = 0; i < n; i++) {
        if (memcmp(secs[i].id, id, 4) == 0) return &secs[i];
    }
    return NULL;
}

void map_unload(void) {
    if (!g_map.loaded) return;
    free(g_map.mats);
    if (g_map.lmTex) {
        for (int i = 0; i < g_map.numLmPages; i++) C3D_TexDelete(&g_map.lmTex[i]);
        free(g_map.lmTex);
    }
    if (g_map.verts) linearFree(g_map.verts);
    free(g_map.chunks);
    free(g_map.planes);
    free(g_map.nodes);
    free(g_map.leaves);
    free(g_map.leafBrushes);
    free(g_map.brushes);
    free(g_map.brushSides);
    free(g_map.models);
    free(g_map.visData);
    free(g_map.entText);
    free(g_map.brushGen);
    free(g_map.chunkFlags);
    memset(&g_map, 0, sizeof(g_map));
}

bool map_load(const char* mapName, const char* chamberLabel) {
    map_unload();
    tex_clear_map_cache();

    char path[256];
    snprintf(path, sizeof(path), "%s/maps/%s.p3m", P3_BASE_DIR, mapName);
    FILE* f = fopen(path, "rb");
    if (!f) return false;

    char magic[4];
    int32_t ver = 0, numSecs = 0;
    if (fread(magic, 1, 4, f) != 4 || memcmp(magic, "P3M1", 4) != 0) { fclose(f); return false; }
    fread(&ver, 4, 1, f);
    fread(&numSecs, 4, 1, f);
    if (numSecs <= 0 || numSecs > 32) { fclose(f); return false; }

    SecEntry secs[32];
    fread(secs, sizeof(SecEntry), (size_t)numSecs, f);

    strncpy(g_map.name, mapName, sizeof(g_map.name) - 1);
    strncpy(g_map.chamberLabel, chamberLabel ? chamberLabel : "00", sizeof(g_map.chamberLabel) - 1);
    report_progress(0.10f, "READING MAP HEADER...");

    const SecEntry* s;
    // Allocate VERT FIRST (single largest contiguous linearAlloc block: 3-5 MB!) before LMAP and
    // hundreds of small MATS textures so the linear heap NEVER fragments on Old 3DS!
    report_progress(0.14f, "LOADING GEOMETRY...");
    if ((s = find_sec(secs, numSecs, "VERT"))) {
        fseek(f, s->offset, SEEK_SET);
        fread(&g_map.numVerts, 4, 1, f);
        if (g_map.numVerts > 0) {
            size_t sz = (size_t)g_map.numVerts * sizeof(P3WorldVert);
            g_map.verts = (P3WorldVert*)linearAlloc(sz);
            if (!g_map.verts) { fclose(f); map_unload(); return false; }
            fread(g_map.verts, sizeof(P3WorldVert), (size_t)g_map.numVerts, f);
            GSPGPU_FlushDataCache(g_map.verts, sz);
        }
    }

    report_progress(0.28f, "LOADING LIGHTMAPS...");
    // LMAP (512 KB contiguous blocks allocated before small world textures)
    if ((s = find_sec(secs, numSecs, "LMAP"))) {
        fseek(f, s->offset, SEEK_SET);
        fread(&g_map.numLmPages, 4, 1, f);
        fread(&g_map.lmPageSize, 4, 1, f);
        if (g_map.numLmPages > 0 && g_map.lmPageSize > 0) {
            g_map.lmTex = (C3D_Tex*)calloc((size_t)g_map.numLmPages, sizeof(C3D_Tex));
            size_t pageBytes = (size_t)g_map.lmPageSize * (size_t)g_map.lmPageSize * 2;
            for (int i = 0; i < g_map.numLmPages; i++) {
                if (C3D_TexInit(&g_map.lmTex[i], (u16)g_map.lmPageSize, (u16)g_map.lmPageSize, GPU_RGB565)) {
                    fread(g_map.lmTex[i].data, 1, pageBytes, f);
                    C3D_TexFlush(&g_map.lmTex[i]);
                    C3D_TexSetFilter(&g_map.lmTex[i], GPU_LINEAR, GPU_LINEAR);
                    C3D_TexSetWrap(&g_map.lmTex[i], GPU_CLAMP_TO_EDGE, GPU_CLAMP_TO_EDGE);
                } else {
                    g_map.lmTex[i].data = NULL;
                    fseek(f, (long)pageBytes, SEEK_CUR);
                }
            }
        }
    }

    report_progress(0.40f, "LOADING TEXTURES...");
    // MATS
    if ((s = find_sec(secs, numSecs, "MATS"))) {
        fseek(f, s->offset, SEEK_SET);
        fread(&g_map.numMats, 4, 1, f);
        g_map.mats = (P3MapMat*)calloc((size_t)(g_map.numMats > 0 ? g_map.numMats : 1), sizeof(P3MapMat));
        int step = (g_map.numMats > 12) ? (g_map.numMats / 10) : 1;
        for (int i = 0; i < g_map.numMats; i++) {
            fread(&g_map.mats[i].flags, 4, 1, f);
            fread(&g_map.mats[i].r, 1, 1, f);
            fread(&g_map.mats[i].g, 1, 1, f);
            fread(&g_map.mats[i].b, 1, 1, f);
            fread(&g_map.mats[i].pad, 1, 1, f);
            fread(g_map.mats[i].texName, 1, 64, f);
            g_map.mats[i].texName[63] = 0;
            if (!(g_map.mats[i].flags & (MAT_NODRAW | MAT_SKY))) {
                g_map.mats[i].tex = tex_load(g_map.mats[i].texName);
                // Load optional Frame 1 (_f1) texture for toggleable orange dots & checkmarks!
                if (strstr(g_map.mats[i].texName, "indicator_lights") ||
                    strstr(g_map.mats[i].texName, "signage_doorstate")) {
                    char altName[72];
                    snprintf(altName, sizeof(altName), "%s_f1", g_map.mats[i].texName);
                    g_map.mats[i].texFrame1 = tex_load(altName);
                }
            }
            if (s_progressCb && (i % step == 0 || i == g_map.numMats - 1)) {
                float frac = (g_map.numMats > 0) ? ((float)(i + 1) / (float)g_map.numMats) : 1.0f;
                report_progress(0.40f + frac * 0.34f, "LOADING TEXTURES...");
            }
        }
    }

    // CHNK
    if ((s = find_sec(secs, numSecs, "CHNK"))) {
        fseek(f, s->offset, SEEK_SET);
        fread(&g_map.numChunks, 4, 1, f);
        g_map.chunks = (P3Chunk*)malloc((size_t)(g_map.numChunks > 0 ? g_map.numChunks : 1) * sizeof(P3Chunk));
        if (g_map.numChunks > 0) fread(g_map.chunks, sizeof(P3Chunk), (size_t)g_map.numChunks, f);
    }

    report_progress(0.76f, "LOADING COLLISION...");
    // PLAN
    if ((s = find_sec(secs, numSecs, "PLAN"))) {
        fseek(f, s->offset, SEEK_SET);
        fread(&g_map.numPlanes, 4, 1, f);
        g_map.planes = (P3Plane*)malloc((size_t)(g_map.numPlanes > 0 ? g_map.numPlanes : 1) * sizeof(P3Plane));
        if (g_map.numPlanes > 0) fread(g_map.planes, sizeof(P3Plane), (size_t)g_map.numPlanes, f);
    }

    // NODE
    if ((s = find_sec(secs, numSecs, "NODE"))) {
        fseek(f, s->offset, SEEK_SET);
        fread(&g_map.numNodes, 4, 1, f);
        g_map.nodes = (P3Node*)malloc((size_t)(g_map.numNodes > 0 ? g_map.numNodes : 1) * sizeof(P3Node));
        if (g_map.numNodes > 0) fread(g_map.nodes, sizeof(P3Node), (size_t)g_map.numNodes, f);
    }

    // LEAF
    if ((s = find_sec(secs, numSecs, "LEAF"))) {
        fseek(f, s->offset, SEEK_SET);
        fread(&g_map.numLeaves, 4, 1, f);
        g_map.leaves = (P3Leaf*)malloc((size_t)(g_map.numLeaves > 0 ? g_map.numLeaves : 1) * sizeof(P3Leaf));
        if (g_map.numLeaves > 0) fread(g_map.leaves, sizeof(P3Leaf), (size_t)g_map.numLeaves, f);
    }

    // LBRS
    if ((s = find_sec(secs, numSecs, "LBRS"))) {
        fseek(f, s->offset, SEEK_SET);
        fread(&g_map.numLeafBrushes, 4, 1, f);
        g_map.leafBrushes = (uint32_t*)malloc((size_t)(g_map.numLeafBrushes > 0 ? g_map.numLeafBrushes : 1) * sizeof(uint32_t));
        if (g_map.numLeafBrushes > 0) fread(g_map.leafBrushes, sizeof(uint32_t), (size_t)g_map.numLeafBrushes, f);
    }

    // BRSH
    if ((s = find_sec(secs, numSecs, "BRSH"))) {
        fseek(f, s->offset, SEEK_SET);
        fread(&g_map.numBrushes, 4, 1, f);
        g_map.brushes = (P3Brush*)malloc((size_t)(g_map.numBrushes > 0 ? g_map.numBrushes : 1) * sizeof(P3Brush));
        if (g_map.numBrushes > 0) fread(g_map.brushes, sizeof(P3Brush), (size_t)g_map.numBrushes, f);
        g_map.brushGen = (uint32_t*)calloc((size_t)(g_map.numBrushes > 0 ? g_map.numBrushes : 1), sizeof(uint32_t));
    }

    // BSID
    if ((s = find_sec(secs, numSecs, "BSID"))) {
        fseek(f, s->offset, SEEK_SET);
        fread(&g_map.numBrushSides, 4, 1, f);
        g_map.brushSides = (P3BrushSide*)malloc((size_t)(g_map.numBrushSides > 0 ? g_map.numBrushSides : 1) * sizeof(P3BrushSide));
        if (g_map.numBrushSides > 0) fread(g_map.brushSides, sizeof(P3BrushSide), (size_t)g_map.numBrushSides, f);
    }

    // MODL
    if ((s = find_sec(secs, numSecs, "MODL"))) {
        fseek(f, s->offset, SEEK_SET);
        fread(&g_map.numModels, 4, 1, f);
        g_map.models = (P3SubModel*)malloc((size_t)(g_map.numModels > 0 ? g_map.numModels : 1) * sizeof(P3SubModel));
        if (g_map.numModels > 0) fread(g_map.models, sizeof(P3SubModel), (size_t)g_map.numModels, f);
    }

    // VIS
    if ((s = find_sec(secs, numSecs, "VIS "))) {
        fseek(f, s->offset, SEEK_SET);
        fread(&g_map.visClusters, 4, 1, f);
        fread(&g_map.visRowBytes, 4, 1, f);
        int visTotal = g_map.visClusters * g_map.visRowBytes;
        if (visTotal > 0) {
            g_map.visData = (uint8_t*)malloc((size_t)visTotal);
            fread(g_map.visData, 1, (size_t)visTotal, f);
        }
    }

    report_progress(0.84f, "READING ENTITIES...");
    // ENTS
    if ((s = find_sec(secs, numSecs, "ENTS"))) {
        fseek(f, s->offset, SEEK_SET);
        g_map.entLen = s->length;
        g_map.entText = (char*)malloc((size_t)s->length + 1);
        fread(g_map.entText, 1, (size_t)s->length, f);
        g_map.entText[s->length] = 0;
    }

    fclose(f);

    if (g_map.numModels > 0) {
        g_map.worldMin = g_map.models[0].mn;
        g_map.worldMax = g_map.models[0].mx;
    } else {
        g_map.worldMin = v3(-1024, -1024, -512);
        g_map.worldMax = v3(1024, 1024, 512);
    }

    // Deduplicate overlapping BSP-leaf poison/goo planes and flag hidden submerged pit chunks underneath them!
    g_map.numGooPlanes = 0;
    if (g_map.numChunks > 0) {
        g_map.chunkFlags = (uint8_t*)calloc((size_t)g_map.numChunks, 1);
        int maxW = (g_map.numModels > 0) ? g_map.models[0].numChunks : g_map.numChunks;
        int firstW = (g_map.numModels > 0) ? g_map.models[0].firstChunk : 0;
        for (int i = 0; i < maxW; i++) {
            int ci = firstW + i;
            P3Chunk* ch = &g_map.chunks[ci];
            if (ch->model != 0) break;
            if (ch->mat >= g_map.numMats) continue;
            if (strstr(g_map.mats[ch->mat].texName, "hazard_liquid") == NULL) continue;
            if (ch->mx.z - ch->mn.z > 4.0f) continue;

            // Check if this is a duplicate BSP-leaf copy of an identical poison surface
            bool dup = false;
            for (int g = 0; g < g_map.numGooPlanes; g++) {
                const P3GooPlane* gp = &g_map.gooPlanes[g];
                if (fabsf(ch->mn.x - gp->mnX) < 2.0f && fabsf(ch->mx.x - gp->mxX) < 2.0f &&
                    fabsf(ch->mn.y - gp->mnY) < 2.0f && fabsf(ch->mx.y - gp->mxY) < 2.0f &&
                    fabsf(ch->mx.z - gp->z) < 2.0f) {
                    dup = true;
                    break;
                }
            }
            if (dup) {
                g_map.chunkFlags[ci] |= CHUNK_FLAG_GOO_DUP;
            } else {
                g_map.chunkFlags[ci] |= CHUNK_FLAG_GOO;
                ch->cluster = -1; // Always PVS-visible (still frustum-culled) so deduplicating leaves never hides it!
                if (g_map.numGooPlanes < MAX_GOO_PLANES) {
                    g_map.gooPlanes[g_map.numGooPlanes++] = (P3GooPlane){
                        ch->mn.x, ch->mn.y, ch->mx.x, ch->mx.y, ch->mx.z
                    };
                }
            }
        }
        // Flag world chunks completely submerged beneath an opaque poison surface (within 192 units below)
        if (g_map.numGooPlanes > 0) {
            for (int i = 0; i < maxW; i++) {
                int ci = firstW + i;
                const P3Chunk* ch = &g_map.chunks[ci];
                if (ch->model != 0) break;
                if (g_map.chunkFlags[ci] & (CHUNK_FLAG_GOO | CHUNK_FLAG_GOO_DUP)) continue;
                for (int g = 0; g < g_map.numGooPlanes; g++) {
                    const P3GooPlane* gp = &g_map.gooPlanes[g];
                    if (ch->mx.z <= gp->z + 1.5f && ch->mn.z >= gp->z - 192.0f &&
                        ch->mn.x >= gp->mnX - 4.0f && ch->mx.x <= gp->mxX + 4.0f &&
                        ch->mn.y >= gp->mnY - 4.0f && ch->mx.y <= gp->mxY + 4.0f) {
                        g_map.chunkFlags[ci] |= CHUNK_FLAG_SUBMERGED;
                        break;
                    }
                }
            }
        }
    }

    g_map.loaded = true;
    return true;
}

int map_point_leaf(Vec3 p) {
    if (!g_map.loaded || g_map.numNodes <= 0) return 0;
    int idx = g_map.numModels > 0 ? g_map.models[0].headNode : 0;
    while (idx >= 0) {
        if (idx >= g_map.numNodes) return 0;
        const P3Node* n = &g_map.nodes[idx];
        const P3Plane* pl = &g_map.planes[n->plane];
        float d = pl->nx * p.x + pl->ny * p.y + pl->nz * p.z - pl->d;
        idx = (d >= 0.0f) ? n->child0 : n->child1;
    }
    int leaf = -1 - idx;
    if (leaf < 0 || leaf >= g_map.numLeaves) return 0;
    return leaf;
}

int map_point_cluster(Vec3 p) {
    if (!g_map.loaded || g_map.numLeaves <= 0) return -1;
    return g_map.leaves[map_point_leaf(p)].cluster;
}

bool map_cluster_visible(int fromCluster, int toCluster) {
    if (fromCluster < 0 || toCluster < 0) return true;
    if (!g_map.visData || fromCluster >= g_map.visClusters || toCluster >= g_map.visClusters) return true;
    const uint8_t* row = g_map.visData + fromCluster * g_map.visRowBytes;
    return (row[toCluster >> 3] & (1u << (toCluster & 7))) != 0;
}

void map_leaf_ambient(Vec3 p, float outRgb[3]) {
    if (!g_map.loaded || g_map.numLeaves <= 0) {
        outRgb[0] = outRgb[1] = outRgb[2] = 0.45f;
        return;
    }
    const P3Leaf* lf = &g_map.leaves[map_point_leaf(p)];
    // Average the 6 ambient cube sides (stored as 0..255 with 0.5 overbright scale)
    float r = 0, g = 0, b = 0;
    for (int s = 0; s < 6; s++) {
        r += lf->ambient[s * 3 + 0];
        g += lf->ambient[s * 3 + 1];
        b += lf->ambient[s * 3 + 2];
    }
    outRgb[0] = clampf((r / (6.0f * 255.0f)) * 2.0f + 0.34f, 0.34f, 0.98f);
    outRgb[1] = clampf((g / (6.0f * 255.0f)) * 2.0f + 0.34f, 0.34f, 0.98f);
    outRgb[2] = clampf((b / (6.0f * 255.0f)) * 2.0f + 0.34f, 0.34f, 0.98f);
}

// ---------- BSP Brush Trace ----------
typedef struct {
    Vec3 start, end;
    Vec3 halfExt;
    uint32_t mask;
    bool checkPortalCarve;
    int entIdx;
    Vec3 entOffset;
    bool hasRot;
    Vec3 rotOrigin, rotFwd, rotLeft, rotUp;
    Vec3 worldStart, worldEnd, worldHalfExt;
    Vec3 rotWMin, rotWMax;
    TraceResult* tr;
} TraceCtx;

static void clip_to_brush(const TraceCtx* ctx, int brushIdx) {
    if (brushIdx < 0 || brushIdx >= g_map.numBrushes) return;
    const P3Brush* br = &g_map.brushes[brushIdx];
    if ((br->contents & ctx->mask) == 0) return;

    bool isRay = ctx->hasRot
        ? (ctx->worldHalfExt.x <= 0.0f && ctx->worldHalfExt.y <= 0.0f && ctx->worldHalfExt.z <= 0.0f)
        : (ctx->halfExt.x <= 0.0f && ctx->halfExt.y <= 0.0f && ctx->halfExt.z <= 0.0f);

    float enterFrac = -1.0f;
    float leaveFrac = 1.0f;
    bool getout = false, startout = false;
    Vec3 hitNorm = v3(0, 0, 1);
    int hitMat = -1;
    // Track shallowest penetration plane in case start is slightly inside a floor/wall brush
    float maxStartDist = -1e9f;
    Vec3 bestPenNorm = v3(0, 0, 1);
    int bestPenMat = -1;

    // Local coordinates relative to brush entity offset
    Vec3 s = v3_sub(ctx->start, ctx->entOffset);
    Vec3 e = v3_sub(ctx->end, ctx->entOffset);

    for (int i = 0; i < br->numSides; i++) {
        int si = br->firstSide + i;
        if (si < 0 || si >= g_map.numBrushSides) continue;
        const P3BrushSide* side = &g_map.brushSides[si];
        if (isRay && side->bevel != 0) continue; // Ignore bevel planes on rays (fixes tilted world brushes!)
        const P3Plane* pl = &g_map.planes[side->plane];

        Vec3 outNorm;
        float extDist;
        if (ctx->hasRot) {
            outNorm = v3_add(v3_mul(ctx->rotFwd, pl->nx),
                      v3_add(v3_mul(ctx->rotLeft, pl->ny),
                             v3_mul(ctx->rotUp, pl->nz)));
            extDist = fabsf(outNorm.x) * ctx->worldHalfExt.x +
                      fabsf(outNorm.y) * ctx->worldHalfExt.y +
                      fabsf(outNorm.z) * ctx->worldHalfExt.z;
        } else {
            outNorm = v3(pl->nx, pl->ny, pl->nz);
            extDist = fabsf(pl->nx) * ctx->halfExt.x +
                      fabsf(pl->ny) * ctx->halfExt.y +
                      fabsf(pl->nz) * ctx->halfExt.z;
        }
        float dist = pl->d + extDist;

        float d1 = pl->nx * s.x + pl->ny * s.y + pl->nz * s.z - dist;
        float d2 = pl->nx * e.x + pl->ny * e.y + pl->nz * e.z - dist;

        if (d1 <= 0.0f && d1 > maxStartDist) {
            maxStartDist = d1;
            bestPenNorm = outNorm;
            bestPenMat = side->mat;
        }

        if (d2 > 0.0f) getout = true;
        if (d1 > 0.0f) startout = true;

        if (d1 > 0.0f && d2 >= d1) return; // completely outside this plane
        if (d1 <= 0.0f && d2 <= 0.0f) continue;

        if (d1 > d2) {
            float f = (d1 - 0.03125f) / (d1 - d2);
            if (f > enterFrac) {
                enterFrac = f;
                hitNorm = outNorm;
                hitMat = side->mat;
            }
        } else {
            float f = (d1 + 0.03125f) / (d1 - d2);
            if (f < leaveFrac) leaveFrac = f;
        }
    }

    // Exact SAT world-axis clipping for rotated brush submodels against box sweeps:
    // eliminates the phantom triangular "invisible floor" beak extending in front of tilted 45/60-deg panels!
    if (ctx->hasRot && !isRay) {
        const float ws[3] = { ctx->worldStart.x, ctx->worldStart.y, ctx->worldStart.z };
        const float we[3] = { ctx->worldEnd.x,   ctx->worldEnd.y,   ctx->worldEnd.z };
        const float wh[3] = { ctx->worldHalfExt.x, ctx->worldHalfExt.y, ctx->worldHalfExt.z };
        const float wmn[3] = { ctx->rotWMin.x, ctx->rotWMin.y, ctx->rotWMin.z };
        const float wmx[3] = { ctx->rotWMax.x, ctx->rotWMax.y, ctx->rotWMax.z };
        for (int ax = 0; ax < 3; ax++) {
            for (int sg = -1; sg <= 1; sg += 2) {
                float d1 = (sg > 0) ? (ws[ax] - (wmx[ax] + wh[ax])) : ((wmn[ax] - wh[ax]) - ws[ax]);
                float d2 = (sg > 0) ? (we[ax] - (wmx[ax] + wh[ax])) : ((wmn[ax] - wh[ax]) - we[ax]);
                Vec3 axN = v3(ax == 0 ? (float)sg : 0.0f, ax == 1 ? (float)sg : 0.0f, ax == 2 ? (float)sg : 0.0f);
                if (d1 <= 0.0f && d1 > maxStartDist) {
                    maxStartDist = d1;
                    bestPenNorm = axN;
                    bestPenMat = -1;
                }
                if (d2 > 0.0f) getout = true;
                if (d1 > 0.0f) startout = true;
                if (d1 > 0.0f && d2 >= d1) return;
                if (d1 <= 0.0f && d2 <= 0.0f) continue;
                if (d1 > d2) {
                    float f = (d1 - 0.03125f) / (d1 - d2);
                    if (f > enterFrac) {
                        enterFrac = f;
                        hitNorm = axN;
                        hitMat = -1;
                    }
                } else {
                    float f = (d1 + 0.03125f) / (d1 - d2);
                    if (f < leaveFrac) leaveFrac = f;
                }
            }
        }
    }

    if (!startout) {
        // ONLY skip if THIS specific brush is actually behind an active linked portal (world or func_brush)!
        if (ctx->checkPortalCarve && portal_brush_is_carved(brushIdx, ctx->start, ctx->halfExt, ctx->entOffset)) return;
        ctx->tr->startSolid = true;
        if (!getout) ctx->tr->allSolid = true;
        // Block movement deeper into the brush so player can NEVER fall through a floor on grazing overlap!
        Vec3 move = v3_sub(ctx->end, ctx->start);
        if (v3_dot(move, bestPenNorm) < 0.0f && 0.0f < ctx->tr->fraction) {
            ctx->tr->fraction = 0.0f;
            ctx->tr->normal = bestPenNorm;
            ctx->tr->hitMat = bestPenMat;
            ctx->tr->hitBrush = brushIdx;
            ctx->tr->hitEnt = ctx->entIdx;
        }
        return;
    }

    if (enterFrac < leaveFrac && enterFrac > -1.0f && enterFrac < ctx->tr->fraction) {
        if (enterFrac < 0.0f) enterFrac = 0.0f;
        Vec3 hitP = v3_add(ctx->start, v3_mul(v3_sub(ctx->end, ctx->start), enterFrac));
        // If this brush hit is inside a linked portal's hole, carve right through!
        if (ctx->checkPortalCarve && portal_should_carve_hit(hitP, hitNorm, ctx->halfExt)) {
            return;
        }
        ctx->tr->fraction = enterFrac;
        ctx->tr->normal = hitNorm;
        ctx->tr->hitMat = hitMat;
        ctx->tr->hitBrush = brushIdx;
        ctx->tr->hitEnt = ctx->entIdx;
    }
}

static void trace_node(const TraceCtx* ctx, int nodeIdx, float p1f, float p2f, Vec3 p1, Vec3 p2) {
    if (ctx->tr->fraction <= p1f) return;

    if (nodeIdx < 0) {
        int leafIdx = -1 - nodeIdx;
        if (leafIdx < 0 || leafIdx >= g_map.numLeaves) return;
        const P3Leaf* lf = &g_map.leaves[leafIdx];
        for (uint32_t i = 0; i < lf->numLeafBrushes; i++) {
            uint32_t lbIdx = lf->firstLeafBrush + i;
            if (lbIdx >= (uint32_t)g_map.numLeafBrushes) break;
            uint32_t b = g_map.leafBrushes[lbIdx];
            if (b < (uint32_t)g_map.numBrushes && g_map.brushGen[b] != g_map.curGen) {
                g_map.brushGen[b] = g_map.curGen;
                clip_to_brush(ctx, (int)b);
            }
        }
        return;
    }

    if (nodeIdx >= g_map.numNodes) return;
    const P3Node* node = &g_map.nodes[nodeIdx];
    const P3Plane* pl = &g_map.planes[node->plane];

    float t1 = pl->nx * p1.x + pl->ny * p1.y + pl->nz * p1.z - pl->d;
    float t2 = pl->nx * p2.x + pl->ny * p2.y + pl->nz * p2.z - pl->d;
    float offset = fabsf(pl->nx) * ctx->halfExt.x +
                   fabsf(pl->ny) * ctx->halfExt.y +
                   fabsf(pl->nz) * ctx->halfExt.z + 1.0f;

    if (t1 >= offset && t2 >= offset) {
        trace_node(ctx, node->child0, p1f, p2f, p1, p2);
        return;
    }
    if (t1 < -offset && t2 < -offset) {
        trace_node(ctx, node->child1, p1f, p2f, p1, p2);
        return;
    }

    int side;
    float frac1, frac2;
    if (t1 < t2) {
        float idist = 1.0f / (t1 - t2);
        side = 1;
        frac2 = (t1 + offset) * idist;
        frac1 = (t1 - offset) * idist;
    } else if (t1 > t2) {
        float idist = 1.0f / (t1 - t2);
        side = 0;
        frac2 = (t1 - offset) * idist;
        frac1 = (t1 + offset) * idist;
    } else {
        side = 0;
        frac1 = 1.0f;
        frac2 = 0.0f;
    }

    frac1 = clampf(frac1, 0.0f, 1.0f);
    float midf = p1f + (p2f - p1f) * frac1;
    Vec3 mid = v3_add(p1, v3_mul(v3_sub(p2, p1), frac1));
    trace_node(ctx, side ? node->child1 : node->child0, p1f, midf, p1, mid);

    frac2 = clampf(frac2, 0.0f, 1.0f);
    midf = p1f + (p2f - p1f) * frac2;
    mid = v3_add(p1, v3_mul(v3_sub(p2, p1), frac2));
    trace_node(ctx, side ? node->child0 : node->child1, midf, p2f, mid, p2);
}

void map_trace_submodel(int modelIdx, Vec3 offset, Vec3 start, Vec3 end, Vec3 halfExt, uint32_t mask, int entIdx, bool checkPortalCarve, TraceResult* tr) {
    if (!g_map.loaded || modelIdx <= 0 || modelIdx >= g_map.numModels) return;
    const P3SubModel* sm = &g_map.models[modelIdx];
    // Quick AABB reject
    Vec3 smin = v3_sub(v3_min(start, end), halfExt);
    Vec3 smax = v3_add(v3_max(start, end), halfExt);
    Vec3 bmin = v3_add(sm->mn, offset);
    Vec3 bmax = v3_add(sm->mx, offset);
    if (smax.x < bmin.x - 1 || smin.x > bmax.x + 1 ||
        smax.y < bmin.y - 1 || smin.y > bmax.y + 1 ||
        smax.z < bmin.z - 1 || smin.z > bmax.z + 1) return;

    g_map.curGen++;
    if (g_map.curGen == 0) {
        memset(g_map.brushGen, 0, (size_t)g_map.numBrushes * sizeof(uint32_t));
        g_map.curGen = 1;
    }
    TraceCtx ctx;
    memset(&ctx, 0, sizeof(ctx));
    ctx.start = start; ctx.end = end; ctx.halfExt = halfExt;
    ctx.mask = mask; ctx.checkPortalCarve = checkPortalCarve;
    ctx.entIdx = entIdx; ctx.entOffset = offset; ctx.tr = tr;
    Vec3 ls = v3_sub(start, offset);
    Vec3 le = v3_sub(end, offset);
    trace_node(&ctx, sm->headNode, 0.0f, 1.0f, ls, le);
}

void map_trace_submodel_rotated(int modelIdx, Vec3 origin, Vec3 fwd, Vec3 left, Vec3 up, Vec3 start, Vec3 end, Vec3 halfExt, uint32_t mask, int entIdx, TraceResult* tr) {
    if (!g_map.loaded || modelIdx <= 0 || modelIdx >= g_map.numModels) return;
    const P3SubModel* sm = &g_map.models[modelIdx];

    // Exact rotated world-space AABB for quick reject AND SAT world-axis clipping
    Vec3 wMin = v3(1e9f, 1e9f, 1e9f), wMax = v3(-1e9f, -1e9f, -1e9f);
    for (int cx = 0; cx < 2; cx++)
        for (int cy = 0; cy < 2; cy++)
            for (int cz = 0; cz < 2; cz++) {
                float lx = cx ? sm->mx.x : sm->mn.x;
                float ly = cy ? sm->mx.y : sm->mn.y;
                float lz = cz ? sm->mx.z : sm->mn.z;
                Vec3 wp = v3_add(origin, v3_add(v3_mul(fwd, lx), v3_add(v3_mul(left, ly), v3_mul(up, lz))));
                wMin = v3_min(wMin, wp);
                wMax = v3_max(wMax, wp);
            }
    Vec3 smin = v3_sub(v3_min(start, end), halfExt);
    Vec3 smax = v3_add(v3_max(start, end), halfExt);
    if (smax.x < wMin.x - 1 || smin.x > wMax.x + 1 ||
        smax.y < wMin.y - 1 || smin.y > wMax.y + 1 ||
        smax.z < wMin.z - 1 || smin.z > wMax.z + 1) return;

    Vec3 ds = v3_sub(start, origin), de = v3_sub(end, origin);
    Vec3 ls = v3(v3_dot(ds, fwd), v3_dot(ds, left), v3_dot(ds, up));
    Vec3 le = v3(v3_dot(de, fwd), v3_dot(de, left), v3_dot(de, up));
    Vec3 lExt = v3(0, 0, 0);
    if (halfExt.x > 0.0f || halfExt.y > 0.0f || halfExt.z > 0.0f) {
        lExt.x = fabsf(fwd.x)  * halfExt.x + fabsf(fwd.y)  * halfExt.y + fabsf(fwd.z)  * halfExt.z;
        lExt.y = fabsf(left.x) * halfExt.x + fabsf(left.y) * halfExt.y + fabsf(left.z) * halfExt.z;
        lExt.z = fabsf(up.x)   * halfExt.x + fabsf(up.y)   * halfExt.y + fabsf(up.z)   * halfExt.z;
    }

    g_map.curGen++;
    if (g_map.curGen == 0) {
        memset(g_map.brushGen, 0, (size_t)g_map.numBrushes * sizeof(uint32_t));
        g_map.curGen = 1;
    }
    TraceCtx ctx;
    memset(&ctx, 0, sizeof(ctx));
    ctx.start = v3_add(origin, ls);
    ctx.end   = v3_add(origin, le);
    ctx.halfExt = lExt;
    ctx.mask = mask;
    ctx.checkPortalCarve = false;
    ctx.entIdx = entIdx;
    ctx.entOffset = origin;
    ctx.hasRot = true;
    ctx.rotOrigin = origin;
    ctx.rotFwd = fwd;
    ctx.rotLeft = left;
    ctx.rotUp = up;
    ctx.worldStart = start;
    ctx.worldEnd = end;
    ctx.worldHalfExt = halfExt;
    ctx.rotWMin = wMin;
    ctx.rotWMax = wMax;
    ctx.tr = tr;
    trace_node(&ctx, sm->headNode, 0.0f, 1.0f, ls, le);
}

TraceResult map_trace_box(Vec3 start, Vec3 end, Vec3 halfExt, uint32_t mask, bool checkPortalCarve) {
    TraceResult tr;
    memset(&tr, 0, sizeof(tr));
    tr.fraction = 1.0f;
    tr.endpos = end;
    tr.hitMat = -1;
    tr.hitEnt = -1;
    tr.hitBrush = -1;

    if (!g_map.loaded || g_map.numModels <= 0) return tr;

    g_map.curGen++;
    if (g_map.curGen == 0) {
        memset(g_map.brushGen, 0, (size_t)g_map.numBrushes * sizeof(uint32_t));
        g_map.curGen = 1;
    }

    TraceCtx ctx;
    memset(&ctx, 0, sizeof(ctx));
    ctx.start = start; ctx.end = end; ctx.halfExt = halfExt;
    ctx.mask = mask; ctx.checkPortalCarve = checkPortalCarve;
    ctx.entIdx = -1; ctx.entOffset = v3(0, 0, 0); ctx.tr = &tr;
    trace_node(&ctx, g_map.models[0].headNode, 0.0f, 1.0f, start, end);

    // Also trace active brush entities (doors, platforms, elevators, toggleable walls)
    entity_trace_brushes(start, end, halfExt, mask, checkPortalCarve, &tr);

    tr.endpos = v3_add(start, v3_mul(v3_sub(end, start), tr.fraction));
    return tr;
}

TraceResult map_trace_ray(Vec3 start, Vec3 end, uint32_t mask) {
    return map_trace_box(start, end, v3(0, 0, 0), mask, false);
}
