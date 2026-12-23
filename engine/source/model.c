#include "model.h"
#include "config.h"
#include <3ds.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <ctype.h>

#define MAX_MODELS 256

static P3Model g_models[MAX_MODELS];
static int g_modelCount = 0;

static void norm_model_name(const char* in, char* out, size_t outSz) {
    size_t j = 0;
    for (size_t i = 0; in[i] && j + 1 < outSz; i++) {
        char c = in[i];
        if (c == '\\') c = '/';
        out[j++] = (char)tolower((unsigned char)c);
    }
    out[j] = 0;
    if (j > 4 && strcmp(out + j - 4, ".mdl") == 0) out[j - 4] = 0;
}

void model_init(void) {
    memset(g_models, 0, sizeof(g_models));
    g_modelCount = 0;
}

static void free_model(P3Model* m) {
    if (!m->loaded) return;
    free(m->mats);
    free(m->skins);
    free(m->meshes);
    if (m->verts) linearFree(m->verts);
    memset(m, 0, sizeof(*m));
}

void model_clear_map_cache(void) {
    // Keep pinned models (like w_portalgun.mdl) at their EXACT slot index so cached P3Model* pointers never shift!
    for (int i = 0; i < MAX_MODELS; i++) {
        if (g_models[i].loaded && !g_models[i].pinned) {
            free_model(&g_models[i]);
        }
    }
    int high = 0;
    for (int i = 0; i < MAX_MODELS; i++) {
        if (g_models[i].loaded) high = i + 1;
    }
    g_modelCount = high;
}

void model_shutdown(void) {
    for (int i = 0; i < MAX_MODELS; i++) free_model(&g_models[i]);
    g_modelCount = 0;
}

P3Model* model_load(const char* mdlPath) {
    if (!mdlPath || !mdlPath[0]) return NULL;
    char key[128];
    norm_model_name(mdlPath, key, sizeof(key));

    int freeSlot = -1;
    for (int i = 0; i < MAX_MODELS; i++) {
        if (g_models[i].loaded) {
            if (strcmp(g_models[i].name, key) == 0) return &g_models[i];
        } else if (freeSlot < 0) {
            freeSlot = i;
        }
    }
    if (freeSlot < 0) return NULL;

    char path[256];
    snprintf(path, sizeof(path), "%s/models/%s.p3d", P3_BASE_DIR, key);
    FILE* f = fopen(path, "rb");
    if (!f) return NULL;

    char magic[4];
    if (fread(magic, 1, 4, f) != 4 || memcmp(magic, "P3D1", 4) != 0) { fclose(f); return NULL; }

    P3Model* m = &g_models[freeSlot];
    memset(m, 0, sizeof(*m));
    strncpy(m->name, key, sizeof(m->name) - 1);

    fread(&m->numMats, 4, 1, f);
    fread(&m->numSkinFam, 4, 1, f);
    fread(&m->numSkinRef, 4, 1, f);
    fread(&m->numMeshes, 4, 1, f);
    fread(&m->numVerts, 4, 1, f);
    fread(&m->mn, sizeof(Vec3), 1, f);
    fread(&m->mx, sizeof(Vec3), 1, f);

    if (m->numMats < 0 || m->numMats > 256 || m->numVerts <= 0 || m->numVerts > 150000) {
        fclose(f);
        return NULL;
    }

    // Allocate linear vertex buffer FIRST before loading material textures so big models never fail to
    // fragmentation and never waste texture slots if linear RAM is tight!
    m->verts = (P3ModelVert*)linearAlloc((size_t)m->numVerts * sizeof(P3ModelVert));
    if (!m->verts) {
        fclose(f);
        return NULL;
    }

    m->mats = (P3ModelMat*)calloc((size_t)(m->numMats > 0 ? m->numMats : 1), sizeof(P3ModelMat));
    m->hasTranslucent = false;
    for (int i = 0; i < m->numMats; i++) {
        fread(&m->mats[i].flags, 4, 1, f);
        fread(&m->mats[i].r, 1, 1, f);
        fread(&m->mats[i].g, 1, 1, f);
        fread(&m->mats[i].b, 1, 1, f);
        fread(&m->mats[i].pad, 1, 1, f);
        fread(m->mats[i].texName, 1, 64, f);
        m->mats[i].texName[63] = 0;
        m->mats[i].tex = tex_load(m->mats[i].texName);
        if (m->mats[i].flags & (2u | 8u)) m->hasTranslucent = true; // MAT_TRANSLUCENT | MAT_ADDITIVE
    }

    int skinTotal = m->numSkinFam * m->numSkinRef;
    if (skinTotal > 0) {
        m->skins = (uint16_t*)malloc((size_t)skinTotal * sizeof(uint16_t));
        fread(m->skins, sizeof(uint16_t), (size_t)skinTotal, f);
    }

    m->meshes = (P3ModelMesh*)malloc((size_t)m->numMeshes * sizeof(P3ModelMesh));
    fread(m->meshes, sizeof(P3ModelMesh), (size_t)m->numMeshes, f);

    fread(m->verts, sizeof(P3ModelVert), (size_t)m->numVerts, f);
    fclose(f);

    // Split GLaDOS incinerator door (glados_aperturedoor.mdl) into 2 meshes:
    // mesh 0 = outer cylindrical housing/shaft (always visible), mesh 1 = inner iris petals (hidden when open!).
    if (strstr(m->name, "glados_aperturedoor") != NULL && m->numMeshes == 1 && (m->numVerts % 3) == 0) {
        int ntri = m->numVerts / 3;
        P3ModelVert* tmp = (P3ModelVert*)malloc((size_t)m->numVerts * sizeof(P3ModelVert));
        if (tmp) {
            int outN = 0, irisN = 0;
            for (int t = 0; t < ntri; t++) {
                const P3ModelVert* v = &m->verts[t * 3];
                float cx = (v[0].x + v[1].x + v[2].x) * (1.0f / 3.0f);
                float cy = (v[0].y + v[1].y + v[2].y) * (1.0f / 3.0f);
                float cz = (v[0].z + v[1].z + v[2].z) * (1.0f / 3.0f);
                if (cx * cx + cy * cy < 54.0f * 54.0f && cz > -15.0f) irisN++;
                else outN++;
            }
            if (outN > 0 && irisN > 0) {
                int oi = 0, ii = outN * 3;
                for (int t = 0; t < ntri; t++) {
                    const P3ModelVert* v = &m->verts[t * 3];
                    float cx = (v[0].x + v[1].x + v[2].x) * (1.0f / 3.0f);
                    float cy = (v[0].y + v[1].y + v[2].y) * (1.0f / 3.0f);
                    float cz = (v[0].z + v[1].z + v[2].z) * (1.0f / 3.0f);
                    if (cx * cx + cy * cy < 54.0f * 54.0f && cz > -15.0f) {
                        memcpy(&tmp[ii], v, 3 * sizeof(P3ModelVert));
                        ii += 3;
                    } else {
                        memcpy(&tmp[oi], v, 3 * sizeof(P3ModelVert));
                        oi += 3;
                    }
                }
                memcpy(m->verts, tmp, (size_t)m->numVerts * sizeof(P3ModelVert));
                int matRef = m->meshes[0].matRef;
                P3ModelMesh* nm = (P3ModelMesh*)malloc(2 * sizeof(P3ModelMesh));
                if (nm) {
                    nm[0].matRef = matRef; nm[0].firstVert = 0;         nm[0].vertCount = outN * 3;
                    nm[1].matRef = matRef; nm[1].firstVert = outN * 3;  nm[1].vertCount = irisN * 3;
                    free(m->meshes);
                    m->meshes = nm;
                    m->numMeshes = 2;
                }
            }
            free(tmp);
        }
    }

    GSPGPU_FlushDataCache(m->verts, (size_t)m->numVerts * sizeof(P3ModelVert));

    m->loaded = true;
    if (freeSlot + 1 > g_modelCount) g_modelCount = freeSlot + 1;
    return m;
}
