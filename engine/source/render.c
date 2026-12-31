#include "render.h"
#include "config.h"
#include "map.h"
#include "model.h"
#include "portal.h"
#include "entity.h"
#include "tex.h"
#include "ui.h"
#include "world_shbin.h"
#include "model_shbin.h"
#include "ui_shbin.h"
#include <stdio.h>
#include <stdlib.h>
#include <3ds.h>
#include <math.h>
#include <string.h>

int g_statDrawCalls = 0;
int g_statTris = 0;

static DVLB_s *s_worldDvlb, *s_modelDvlb, *s_uiDvlb;
static shaderProgram_s s_worldProg, s_modelProg, s_uiProg;

static int u_wProj, u_wMV, u_wTint;
static int u_mProj, u_mMV, u_mTint, u_mLightDir, u_mAmbient;
static int u_uProj;

static C3D_AttrInfo s_worldAttr, s_modelAttr, s_uiAttr;

// Procedural linear vertex buffers for portals & energy balls & fullscreen depth clear
typedef struct { float x, y, z, u, v, lu, lv; } PortalVert;
#define PORTAL_SEGS 24
static PortalVert* s_portalDiskVerts = NULL; // fan of triangles for elliptical stencil mask
static PortalVert* s_portalRimVerts = NULL;  // quad for glowing ring texture
static P3WorldVert* s_ballVerts = NULL;      // octahedron for energy balls
static P3WorldVert* s_fizzVerts = NULL;      // unit double-sided stained-glass fizzler plane
static P3WorldVert* s_ovVerts[2] = { NULL, NULL }; // double-buffered dynamic orange indicator overlay quads
static int s_ovBufIdx = 0;
#define MAX_TURRET_LASERS 32
static P3WorldVert* s_laserVerts[2] = { NULL, NULL }; // double-buffered glowing red turret sight lasers
static int s_laserBufIdx = 0;
static int s_laserVertCount = 0;
#define MAX_GAS_VERTS 256
static P3WorldVert* s_gasBgVerts[2] = { NULL, NULL };
static P3WorldVert* s_gasTxtVerts[2] = { NULL, NULL };
static int s_gasBgCount = 0;
static int s_gasTxtCount = 0;
static float* s_fsClearVerts = NULL;         // 6 vertices (xy uv rgba) for stencil depth clear

static P3Model* s_viewModel = NULL;
static P3Model* s_chellModel = NULL;
static bool     s_triedChell = false;

#define TURRET_NUM_POSES 5
static P3Model*     s_turretModel = NULL;
static P3ModelVert* s_turretPoseVerts[TURRET_NUM_POSES] = { NULL, NULL, NULL, NULL, NULL };
static bool         s_turretPosesLoaded = false;
static Vec3         s_frameEye = { 0.0f, 0.0f, 0.0f };

// Original Valve Chell skeletal animation poses decoded from models/player/chell_animations.mdl (chell_poses.p3a)
typedef struct {
    uint8_t b0, b1, w0, w1;
    float x, y, z;
} ChellSkinVert;

static int            s_chellNumPoses = 0;
static int            s_chellNumBones = 0;
static int            s_chellNumVerts = 0;
static float*         s_chellBoneMats = NULL; // [numPoses * (numBones + 1) * 12] (last matrix per pose = weapon_bone!)
static ChellSkinVert* s_chellSkinVerts = NULL;
static int            s_chellCurPose = -1;

static void load_chell_poses(void) {
    if (s_chellBoneMats || !s_chellModel || !s_chellModel->loaded) return;
    char path[256];
    snprintf(path, sizeof(path), "%s/models/models/player/chell_poses.p3a", P3_BASE_DIR);
    FILE* f = fopen(path, "rb");
    if (!f) return;
    char magic[4];
    int nPoses = 0, nBones = 0, nVerts = 0;
    if (fread(magic, 1, 4, f) != 4 || memcmp(magic, "P3A1", 4) != 0 ||
        fread(&nPoses, 4, 1, f) != 1 || fread(&nBones, 4, 1, f) != 1 || fread(&nVerts, 4, 1, f) != 1 ||
        nPoses <= 0 || nPoses > 32 || nBones <= 0 || nBones > 128 || nVerts != s_chellModel->numVerts) {
        fclose(f);
        return;
    }
    size_t matFloats = (size_t)nPoses * (size_t)(nBones + 1) * 12;
    s_chellBoneMats = (float*)malloc(matFloats * sizeof(float));
    s_chellSkinVerts = (ChellSkinVert*)malloc((size_t)nVerts * sizeof(ChellSkinVert));
    if (!s_chellBoneMats || !s_chellSkinVerts) {
        free(s_chellBoneMats); s_chellBoneMats = NULL;
        free(s_chellSkinVerts); s_chellSkinVerts = NULL;
        fclose(f);
        return;
    }
    if (fread(s_chellBoneMats, sizeof(float), matFloats, f) != matFloats ||
        fread(s_chellSkinVerts, sizeof(ChellSkinVert), (size_t)nVerts, f) != (size_t)nVerts) {
        free(s_chellBoneMats); s_chellBoneMats = NULL;
        free(s_chellSkinVerts); s_chellSkinVerts = NULL;
        fclose(f);
        return;
    }
    fclose(f);
    s_chellNumPoses = nPoses;
    s_chellNumBones = nBones;
    s_chellNumVerts = nVerts;
    s_chellCurPose = -1;
}

static void apply_chell_pose(int poseIdx) {
    if (!s_chellModel || !s_chellModel->loaded || !s_chellBoneMats || !s_chellSkinVerts) return;
    if (poseIdx < 0 || poseIdx >= s_chellNumPoses || poseIdx == s_chellCurPose) return;
    s_chellCurPose = poseIdx;
    const float* mats = s_chellBoneMats + (size_t)poseIdx * (size_t)(s_chellNumBones + 1) * 12;
    P3ModelVert* dst = s_chellModel->verts;
    const ChellSkinVert* src = s_chellSkinVerts;
    int nv = s_chellNumVerts;
    int nb = s_chellNumBones;
    for (int i = 0; i < nv; i++) {
        int b0 = src[i].b0; if (b0 >= nb) b0 = 0;
        const float* m0 = mats + b0 * 12;
        float x = src[i].x, y = src[i].y, z = src[i].z;
        dst[i].x = m0[0] * x + m0[1] * y + m0[2] * z + m0[3];
        dst[i].y = m0[4] * x + m0[5] * y + m0[6] * z + m0[7];
        dst[i].z = m0[8] * x + m0[9] * y + m0[10] * z + m0[11];
    }
    GSPGPU_FlushDataCache(dst, (size_t)nv * sizeof(P3ModelVert));
}

static void load_turret_poses(void) {
    if (s_turretPosesLoaded || !s_turretModel || !s_turretModel->loaded) return;
    char path[256];
    snprintf(path, sizeof(path), "%s/models/models/props/turret_01_poses.p3a", P3_BASE_DIR);
    FILE* f = fopen(path, "rb");
    if (!f) return;
    char magic[4];
    int nPoses = 0, nBones = 0, nVerts = 0;
    if (fread(magic, 1, 4, f) != 4 || memcmp(magic, "P3A1", 4) != 0 ||
        fread(&nPoses, 4, 1, f) != 1 || fread(&nBones, 4, 1, f) != 1 || fread(&nVerts, 4, 1, f) != 1 ||
        nPoses <= 0 || nPoses > TURRET_NUM_POSES || nBones <= 0 || nBones > 64 || nVerts != s_turretModel->numVerts) {
        fclose(f);
        return;
    }
    size_t matFloats = (size_t)nPoses * (size_t)nBones * 12;
    float* boneMats = (float*)malloc(matFloats * sizeof(float));
    ChellSkinVert* skinVerts = (ChellSkinVert*)malloc((size_t)nVerts * sizeof(ChellSkinVert));
    if (!boneMats || !skinVerts) {
        free(boneMats); free(skinVerts);
        fclose(f);
        return;
    }
    if (fread(boneMats, sizeof(float), matFloats, f) != matFloats ||
        fread(skinVerts, sizeof(ChellSkinVert), (size_t)nVerts, f) != (size_t)nVerts) {
        free(boneMats); free(skinVerts);
        fclose(f);
        return;
    }
    fclose(f);

    bool ok = true;
    for (int p = 0; p < TURRET_NUM_POSES; p++) {
        int srcPose = (p < nPoses) ? p : (nPoses - 1);
        P3ModelVert* dst = (P3ModelVert*)linearAlloc((size_t)nVerts * sizeof(P3ModelVert));
        if (!dst) { ok = false; break; }
        memcpy(dst, s_turretModel->verts, (size_t)nVerts * sizeof(P3ModelVert));
        const float* mats = boneMats + (size_t)srcPose * (size_t)nBones * 12;
        for (int i = 0; i < nVerts; i++) {
            int b0 = skinVerts[i].b0; if (b0 >= nBones) b0 = 0;
            int b1 = skinVerts[i].b1; if (b1 >= nBones) b1 = b0;
            float w0 = (float)skinVerts[i].w0 * (1.0f / 255.0f);
            float w1 = (float)skinVerts[i].w1 * (1.0f / 255.0f);
            float x = skinVerts[i].x, y = skinVerts[i].y, z = skinVerts[i].z;
            const float* m0 = mats + b0 * 12;
            float px = (m0[0] * x + m0[1] * y + m0[2] * z + m0[3]) * w0;
            float py = (m0[4] * x + m0[5] * y + m0[6] * z + m0[7]) * w0;
            float pz = (m0[8] * x + m0[9] * y + m0[10] * z + m0[11]) * w0;
            if (w1 > 0.004f) {
                const float* m1 = mats + b1 * 12;
                px += (m1[0] * x + m1[1] * y + m1[2] * z + m1[3]) * w1;
                py += (m1[4] * x + m1[5] * y + m1[6] * z + m1[7]) * w1;
                pz += (m1[8] * x + m1[9] * y + m1[10] * z + m1[11]) * w1;
            }
            dst[i].x = px;
            dst[i].y = py;
            dst[i].z = pz;
        }
        GSPGPU_FlushDataCache(dst, (size_t)nVerts * sizeof(P3ModelVert));
        s_turretPoseVerts[p] = dst;
    }
    free(boneMats);
    free(skinVerts);
    if (ok) {
        s_turretPosesLoaded = true;
    } else {
        for (int p = 0; p < TURRET_NUM_POSES; p++) {
            if (s_turretPoseVerts[p]) { linearFree(s_turretPoseVerts[p]); s_turretPoseVerts[p] = NULL; }
        }
    }
}

static void build_procedural_geo(void) {
    // 1. Portal oval disk (unit ellipse in local X/Y, z=0; scaled by halfW/halfH in model matrix)
    s_portalDiskVerts = (PortalVert*)linearAlloc(PORTAL_SEGS * 3 * sizeof(PortalVert));
    for (int i = 0; i < PORTAL_SEGS; i++) {
        float a0 = (float)i * (2.0f * P3_PI / PORTAL_SEGS);
        float a1 = (float)(i + 1) * (2.0f * P3_PI / PORTAL_SEGS);
        float c0 = cosf(a0), s0 = sinf(a0);
        float c1 = cosf(a1), s1 = sinf(a1);
        PortalVert* v = &s_portalDiskVerts[i * 3];
        // Local portal plane: +X = right, +Y = up, +Z = normal -> CCW looking from +Z
        v[0] = (PortalVert){ 0, 0, 0, 0.5f, 0.5f, 0.5f, 0.5f };
        v[1] = (PortalVert){ c0, s0, 0, 0.5f + 0.5f * c0, 0.5f + 0.5f * s0, 0.5f, 0.5f };
        v[2] = (PortalVert){ c1, s1, 0, 0.5f + 0.5f * c1, 0.5f + 0.5f * s1, 0.5f, 0.5f };
    }
    GSPGPU_FlushDataCache(s_portalDiskVerts, PORTAL_SEGS * 3 * sizeof(PortalVert));

    // 2. Portal rim quad (-1.15..+1.15)
    s_portalRimVerts = (PortalVert*)linearAlloc(6 * sizeof(PortalVert));
    float s = 1.15f;
    s_portalRimVerts[0] = (PortalVert){ -s, -s, 0.4f, 0, 0, 0.5f, 0.5f };
    s_portalRimVerts[1] = (PortalVert){  s, -s, 0.4f, 1, 0, 0.5f, 0.5f };
    s_portalRimVerts[2] = (PortalVert){  s,  s, 0.4f, 1, 1, 0.5f, 0.5f };
    s_portalRimVerts[3] = (PortalVert){ -s, -s, 0.4f, 0, 0, 0.5f, 0.5f };
    s_portalRimVerts[4] = (PortalVert){  s,  s, 0.4f, 1, 1, 0.5f, 0.5f };
    s_portalRimVerts[5] = (PortalVert){ -s,  s, 0.4f, 0, 1, 0.5f, 0.5f };
    GSPGPU_FlushDataCache(s_portalRimVerts, 6 * sizeof(PortalVert));

    // 3. Energy ball octahedron (8 tris = 24 verts)
    s_ballVerts = (P3WorldVert*)linearAlloc(24 * sizeof(P3WorldVert));
    const Vec3 pts[6] = {
        {1,0,0}, {-1,0,0}, {0,1,0}, {0,-1,0}, {0,0,1}, {0,0,-1}
    };
    const int idx[24] = {
        4,0,2, 4,2,1, 4,1,3, 4,3,0,
        5,2,0, 5,1,2, 5,3,1, 5,0,3
    };
    for (int i = 0; i < 24; i++) {
        Vec3 p = pts[idx[i]];
        s_ballVerts[i] = (P3WorldVert){ p.x * 10.0f, p.y * 10.0f, p.z * 10.0f, 0.5f, 0.5f, 0.5f, 0.5f };
    }
    GSPGPU_FlushDataCache(s_ballVerts, 24 * sizeof(P3WorldVert));

    // 4. Unit stained-glass fizzler barrier box (thin quad on XY/XZ/YZ; scaled by entity halfExt)
    // 6 faces * 2 tris = 36 verts on [-1..1]^3
    s_fizzVerts = (P3WorldVert*)linearAlloc(36 * sizeof(P3WorldVert));
    const float fv[36][5] = {
        // +X
        { 1,-1,-1, 0,0}, { 1, 1,-1, 2,0}, { 1, 1, 1, 2,3},
        { 1,-1,-1, 0,0}, { 1, 1, 1, 2,3}, { 1,-1, 1, 0,3},
        // -X
        {-1, 1,-1, 0,0}, {-1,-1,-1, 2,0}, {-1,-1, 1, 2,3},
        {-1, 1,-1, 0,0}, {-1,-1, 1, 2,3}, {-1, 1, 1, 0,3},
        // +Y
        { 1, 1,-1, 0,0}, {-1, 1,-1, 2,0}, {-1, 1, 1, 2,3},
        { 1, 1,-1, 0,0}, {-1, 1, 1, 2,3}, { 1, 1, 1, 0,3},
        // -Y
        {-1,-1,-1, 0,0}, { 1,-1,-1, 2,0}, { 1,-1, 1, 2,3},
        {-1,-1,-1, 0,0}, { 1,-1, 1, 2,3}, {-1,-1, 1, 0,3},
        // +Z
        {-1,-1, 1, 0,0}, { 1,-1, 1, 2,0}, { 1, 1, 1, 2,2},
        {-1,-1, 1, 0,0}, { 1, 1, 1, 2,2}, {-1, 1, 1, 0,2},
        // -Z
        {-1, 1,-1, 0,0}, { 1, 1,-1, 2,0}, { 1,-1,-1, 2,2},
        {-1, 1,-1, 0,0}, { 1,-1,-1, 2,2}, {-1,-1,-1, 0,2},
    };
    for (int i = 0; i < 36; i++) {
        s_fizzVerts[i] = (P3WorldVert){ fv[i][0], fv[i][1], fv[i][2], fv[i][3], fv[i][4], 0.5f, 0.5f };
    }
    GSPGPU_FlushDataCache(s_fizzVerts, 36 * sizeof(P3WorldVert));

    // 5. Full-screen clip-space quad for clearing depth to 0.0 inside stencil==1
    s_fsClearVerts = (float*)linearAlloc(6 * 8 * sizeof(float));
    const float quad[6][8] = {
        {-1,-1, 0,0, 0,0,0,0}, { 1,-1, 1,0, 0,0,0,0}, { 1, 1, 1,1, 0,0,0,0},
        {-1,-1, 0,0, 0,0,0,0}, { 1, 1, 1,1, 0,0,0,0}, {-1, 1, 0,1, 0,0,0,0},
    };
    memcpy(s_fsClearVerts, quad, sizeof(quad));
    GSPGPU_FlushDataCache(s_fsClearVerts, sizeof(quad));

    // 6. Double-buffered dynamic overlay quads for blue->orange dotted indicator lines
    s_ovVerts[0] = (P3WorldVert*)linearAlloc(MAX_OVERLAY_QUADS * 6 * sizeof(P3WorldVert));
    s_ovVerts[1] = (P3WorldVert*)linearAlloc(MAX_OVERLAY_QUADS * 6 * sizeof(P3WorldVert));

    // 7. Double-buffered dynamic red laser beams for active Aperture Floor Turrets
    s_laserVerts[0] = (P3WorldVert*)linearAlloc(MAX_TURRET_LASERS * 6 * sizeof(P3WorldVert));
    s_laserVerts[1] = (P3WorldVert*)linearAlloc(MAX_TURRET_LASERS * 6 * sizeof(P3WorldVert));

    // 8. Double-buffered 3D neurotoxin countdown screen quads (background + MM:SS bitmap font digits)
    s_gasBgVerts[0]  = (P3WorldVert*)linearAlloc(32 * sizeof(P3WorldVert));
    s_gasBgVerts[1]  = (P3WorldVert*)linearAlloc(32 * sizeof(P3WorldVert));
    s_gasTxtVerts[0] = (P3WorldVert*)linearAlloc(MAX_GAS_VERTS * sizeof(P3WorldVert));
    s_gasTxtVerts[1] = (P3WorldVert*)linearAlloc(MAX_GAS_VERTS * sizeof(P3WorldVert));
}

void render_init(void) {
    s_worldDvlb = DVLB_ParseFile((u32*)world_shbin, world_shbin_size);
    shaderProgramInit(&s_worldProg);
    shaderProgramSetVsh(&s_worldProg, &s_worldDvlb->DVLE[0]);
    u_wProj = shaderInstanceGetUniformLocation(s_worldProg.vertexShader, "projection");
    u_wMV   = shaderInstanceGetUniformLocation(s_worldProg.vertexShader, "modelView");
    u_wTint = shaderInstanceGetUniformLocation(s_worldProg.vertexShader, "tint");

    s_modelDvlb = DVLB_ParseFile((u32*)model_shbin, model_shbin_size);
    shaderProgramInit(&s_modelProg);
    shaderProgramSetVsh(&s_modelProg, &s_modelDvlb->DVLE[0]);
    u_mProj     = shaderInstanceGetUniformLocation(s_modelProg.vertexShader, "projection");
    u_mMV       = shaderInstanceGetUniformLocation(s_modelProg.vertexShader, "modelView");
    u_mTint     = shaderInstanceGetUniformLocation(s_modelProg.vertexShader, "tint");
    u_mLightDir = shaderInstanceGetUniformLocation(s_modelProg.vertexShader, "lightDir");
    u_mAmbient  = shaderInstanceGetUniformLocation(s_modelProg.vertexShader, "ambient");

    s_uiDvlb = DVLB_ParseFile((u32*)ui_shbin, ui_shbin_size);
    shaderProgramInit(&s_uiProg);
    shaderProgramSetVsh(&s_uiProg, &s_uiDvlb->DVLE[0]);
    u_uProj = shaderInstanceGetUniformLocation(s_uiProg.vertexShader, "projection");

    AttrInfo_Init(&s_worldAttr);
    AttrInfo_AddLoader(&s_worldAttr, 0, GPU_FLOAT, 3);
    AttrInfo_AddLoader(&s_worldAttr, 1, GPU_FLOAT, 2);
    AttrInfo_AddLoader(&s_worldAttr, 2, GPU_FLOAT, 2);

    AttrInfo_Init(&s_modelAttr);
    AttrInfo_AddLoader(&s_modelAttr, 0, GPU_FLOAT, 3);
    AttrInfo_AddLoader(&s_modelAttr, 1, GPU_FLOAT, 2);
    AttrInfo_AddLoader(&s_modelAttr, 2, GPU_BYTE,  4);

    AttrInfo_Init(&s_uiAttr);
    AttrInfo_AddLoader(&s_uiAttr, 0, GPU_FLOAT, 2);
    AttrInfo_AddLoader(&s_uiAttr, 1, GPU_FLOAT, 2);
    AttrInfo_AddLoader(&s_uiAttr, 2, GPU_FLOAT, 4);

    build_procedural_geo();

    // Preload & pin the Portal Gun viewmodel and Chell's player model ONCE at boot before any map loads
    // so their linear RAM stays permanently packed at the start of the heap (zero fragmentation!).
    s_viewModel = model_load("models/weapons/w_portalgun.mdl");
    if (!s_viewModel) s_viewModel = model_load("models/weapons/v_portalgun.mdl");
    if (s_viewModel) {
        s_viewModel->pinned = true;
        for (int i = 0; i < s_viewModel->numMats; i++) {
            if (s_viewModel->mats[i].tex) s_viewModel->mats[i].tex->pinned = true;
        }
    }
    s_chellModel = model_load("models/player/chell.mdl");
    if (s_chellModel) {
        s_triedChell = true;
        s_chellModel->pinned = true;
        for (int i = 0; i < s_chellModel->numMats; i++) {
            if (s_chellModel->mats[i].tex) s_chellModel->mats[i].tex->pinned = true;
        }
        load_chell_poses();
    }
    s_turretModel = model_load("models/props/turret_01.mdl");
    if (s_turretModel) {
        s_turretModel->pinned = true;
        for (int i = 0; i < s_turretModel->numMats; i++) {
            if (s_turretModel->mats[i].tex) s_turretModel->mats[i].tex->pinned = true;
        }
        load_turret_poses();
    }
}

void render_shutdown(void) {
    if (s_portalDiskVerts) linearFree(s_portalDiskVerts);
    if (s_portalRimVerts)  linearFree(s_portalRimVerts);
    if (s_ballVerts)       linearFree(s_ballVerts);
    if (s_fizzVerts)       linearFree(s_fizzVerts);
    if (s_ovVerts[0])      linearFree(s_ovVerts[0]);
    if (s_ovVerts[1])      linearFree(s_ovVerts[1]);
    if (s_laserVerts[0])   linearFree(s_laserVerts[0]);
    if (s_laserVerts[1])   linearFree(s_laserVerts[1]);
    if (s_fsClearVerts)    linearFree(s_fsClearVerts);
    if (s_chellBoneMats)  { free(s_chellBoneMats); s_chellBoneMats = NULL; }
    if (s_chellSkinVerts) { free(s_chellSkinVerts); s_chellSkinVerts = NULL; }
    for (int p = 0; p < TURRET_NUM_POSES; p++) {
        if (s_turretPoseVerts[p]) { linearFree(s_turretPoseVerts[p]); s_turretPoseVerts[p] = NULL; }
    }
    s_turretPosesLoaded = false;
    shaderProgramFree(&s_worldProg); DVLB_Free(s_worldDvlb);
    shaderProgramFree(&s_modelProg); DVLB_Free(s_modelDvlb);
    shaderProgramFree(&s_uiProg);    DVLB_Free(s_uiDvlb);
}

static void setup_tev_world(bool lightmapped) {
    C3D_TexEnv* e0 = C3D_GetTexEnv(0);
    C3D_TexEnvInit(e0);
    if (lightmapped) {
        C3D_TexEnvSrc(e0, C3D_RGB, GPU_TEXTURE0, GPU_TEXTURE1, 0);
        C3D_TexEnvFunc(e0, C3D_RGB, GPU_MODULATE);
        C3D_TexEnvScale(e0, C3D_RGB, GPU_TEVSCALE_2); // 2x Source overbright lightmap
        C3D_TexEnvSrc(e0, C3D_Alpha, GPU_TEXTURE0, 0, 0);
        C3D_TexEnvFunc(e0, C3D_Alpha, GPU_REPLACE);
    } else {
        C3D_TexEnvSrc(e0, C3D_Both, GPU_TEXTURE0, GPU_PRIMARY_COLOR, 0);
        C3D_TexEnvFunc(e0, C3D_Both, GPU_MODULATE);
    }

    C3D_TexEnv* e1 = C3D_GetTexEnv(1);
    C3D_TexEnvInit(e1);
    if (lightmapped) {
        C3D_TexEnvSrc(e1, C3D_Both, GPU_PREVIOUS, GPU_PRIMARY_COLOR, 0);
        C3D_TexEnvFunc(e1, C3D_Both, GPU_MODULATE);
    }
}

static void setup_tev_simple(void) {
    C3D_TexEnv* e0 = C3D_GetTexEnv(0);
    C3D_TexEnvInit(e0);
    C3D_TexEnvSrc(e0, C3D_Both, GPU_TEXTURE0, GPU_PRIMARY_COLOR, 0);
    C3D_TexEnvFunc(e0, C3D_Both, GPU_MODULATE);
    C3D_TexEnv* e1 = C3D_GetTexEnv(1);
    C3D_TexEnvInit(e1);
}

static void portal_basis_mtx(const Portal* p, float scaleW, float scaleH, C3D_Mtx* out) {
    Mtx_Zeros(out);
    out->r[0].x = p->right.x * scaleW; out->r[0].y = p->up.x * scaleH; out->r[0].z = p->normal.x; out->r[0].w = p->center.x;
    out->r[1].x = p->right.y * scaleW; out->r[1].y = p->up.y * scaleH; out->r[1].z = p->normal.y; out->r[1].w = p->center.y;
    out->r[2].x = p->right.z * scaleW; out->r[2].y = p->up.z * scaleH; out->r[2].z = p->normal.z; out->r[2].w = p->center.z;
    out->r[3].w = 1.0f;
}

static void draw_studio_model(const P3Model* m, int skin, const C3D_Mtx* proj, const C3D_Mtx* mv, float amb[3], Vec3 tint, bool setupShader, int meshLimit, const P3ModelVert* vertsOverride) {
    if (!m || !m->loaded || (!m->verts && !vertsOverride)) return;

    if (setupShader) {
        C3D_BindProgram(&s_modelProg);
        C3D_SetAttrInfo(&s_modelAttr);
        setup_tev_simple();
        C3D_FVUnifMtx4x4(GPU_VERTEX_SHADER, u_mProj, proj);
        C3D_FVUnifSet(GPU_VERTEX_SHADER, u_mLightDir, 0.35f, 0.45f, 0.82f, 0.55f);
    }
    C3D_FVUnifMtx4x4(GPU_VERTEX_SHADER, u_mMV, mv);
    C3D_FVUnifSet(GPU_VERTEX_SHADER, u_mTint, tint.x, tint.y, tint.z, 1.0f);
    C3D_FVUnifSet(GPU_VERTEX_SHADER, u_mAmbient, amb[0], amb[1], amb[2], 1.0f);

    C3D_BufInfo buf;
    BufInfo_Init(&buf);
    BufInfo_Add(&buf, (void*)(vertsOverride ? vertsOverride : m->verts), sizeof(P3ModelVert), 3, 0x210);
    C3D_SetBufInfo(&buf);

    int fam = (skin >= 0 && skin < m->numSkinFam) ? skin : 0;
    bool anyTrans = false;
    bool unlitOn = false;
    bool alphaTestOn = false;
    C3D_Tex* lastTex = NULL;

    // Pass 0: Opaque meshes (fast path — skips Pass 1 completely for opaque props!)
    int nMeshes = (meshLimit > 0 && meshLimit < m->numMeshes) ? meshLimit : m->numMeshes;
    for (int i = 0; i < nMeshes; i++) {
        const P3ModelMesh* mesh = &m->meshes[i];
        int matIdx = mesh->matRef;
        if (m->skins && matIdx < m->numSkinRef) {
            matIdx = m->skins[fam * m->numSkinRef + matIdx];
        }
        uint32_t fl = (matIdx >= 0 && matIdx < m->numMats) ? m->mats[matIdx].flags : 0;
        if (m->hasTranslucent && (fl & (MAT_TRANSLUCENT | MAT_ADDITIVE))) { anyTrans = true; continue; }

        C3D_Tex* t = tex_white();
        if (matIdx >= 0 && matIdx < m->numMats && m->mats[matIdx].tex) {
            t = &m->mats[matIdx].tex->tex;
        }
        bool wantUnlit = (fl & MAT_UNLIT) != 0;
        if (wantUnlit != unlitOn) {
            unlitOn = wantUnlit;
            if (unlitOn) C3D_FVUnifSet(GPU_VERTEX_SHADER, u_mAmbient, 1.0f, 1.0f, 1.0f, 1.0f);
            else         C3D_FVUnifSet(GPU_VERTEX_SHADER, u_mAmbient, amb[0], amb[1], amb[2], 1.0f);
        }
        bool wantAT = (fl & MAT_ALPHATEST) != 0;
        if (wantAT != alphaTestOn) {
            alphaTestOn = wantAT;
            C3D_AlphaTest(alphaTestOn, GPU_GREATER, 100);
        }
        if (t != lastTex) { lastTex = t; C3D_TexBind(0, t); }
        C3D_DrawArrays(GPU_TRIANGLES, mesh->firstVert, mesh->vertCount);
        g_statDrawCalls++;
        g_statTris += mesh->vertCount / 3;
    }

    // Pass 1: Translucent/decal overlays ONLY if this model actually has them (e.g. Aperture white chamber signs!)
    if (anyTrans) {
        C3D_DepthTest(true, GPU_GEQUAL, GPU_WRITE_COLOR);
        for (int i = 0; i < m->numMeshes; i++) {
            const P3ModelMesh* mesh = &m->meshes[i];
            int matIdx = mesh->matRef;
            if (m->skins && matIdx < m->numSkinRef) {
                matIdx = m->skins[fam * m->numSkinRef + matIdx];
            }
            uint32_t fl = (matIdx >= 0 && matIdx < m->numMats) ? m->mats[matIdx].flags : 0;
            if (!(fl & (MAT_TRANSLUCENT | MAT_ADDITIVE))) continue;

            C3D_Tex* t = tex_white();
            if (matIdx >= 0 && matIdx < m->numMats && m->mats[matIdx].tex) {
                t = &m->mats[matIdx].tex->tex;
            }
            bool wantUnlit = (fl & MAT_UNLIT) != 0;
            if (wantUnlit != unlitOn) {
                unlitOn = wantUnlit;
                if (unlitOn) C3D_FVUnifSet(GPU_VERTEX_SHADER, u_mAmbient, 1.0f, 1.0f, 1.0f, 1.0f);
                else         C3D_FVUnifSet(GPU_VERTEX_SHADER, u_mAmbient, amb[0], amb[1], amb[2], 1.0f);
            }
            if (fl & MAT_ADDITIVE)
                C3D_AlphaBlend(GPU_BLEND_ADD, GPU_BLEND_ADD, GPU_SRC_ALPHA, GPU_ONE, GPU_SRC_ALPHA, GPU_ONE);
            else
                C3D_AlphaBlend(GPU_BLEND_ADD, GPU_BLEND_ADD, GPU_SRC_ALPHA, GPU_ONE_MINUS_SRC_ALPHA, GPU_SRC_ALPHA, GPU_ONE_MINUS_SRC_ALPHA);
            bool wantAT = (fl & MAT_ALPHATEST) != 0;
            if (wantAT != alphaTestOn) {
                alphaTestOn = wantAT;
                C3D_AlphaTest(alphaTestOn, GPU_GREATER, 100);
            }
            if (t != lastTex) { lastTex = t; C3D_TexBind(0, t); }
            C3D_DrawArrays(GPU_TRIANGLES, mesh->firstVert, mesh->vertCount);
            g_statDrawCalls++;
            g_statTris += mesh->vertCount / 3;
        }
        C3D_AlphaBlend(GPU_BLEND_ADD, GPU_BLEND_ADD, GPU_ONE, GPU_ZERO, GPU_ONE, GPU_ZERO);
        C3D_DepthTest(true, GPU_GEQUAL, GPU_WRITE_ALL);
    }
    if (alphaTestOn) C3D_AlphaTest(false, GPU_GREATER, 0);
}

static bool aabb_behind_plane(Vec3 mn, Vec3 mx, Vec3 pCenter, Vec3 pNormal) {
    // Reject if the furthest corner in normal direction is behind the clip plane
    Vec3 farPt = v3(pNormal.x >= 0 ? mx.x : mn.x, pNormal.y >= 0 ? mx.y : mn.y, pNormal.z >= 0 ? mx.z : mn.z);
    return v3_dot(v3_sub(farPt, pCenter), pNormal) < -4.0f;
}

// Shared per-frame visibility + precomputed ModelView cache:
// Built ONCE per frame in render_begin_frame() and replayed for BOTH Left & Right eyes in 3D mode!
// Eliminates ~85% of Right-eye CPU work (zero culling, zero BSP walks, zero trig, zero 4x4 matrix multiplies)!
#define MAX_VIS_CHUNKS  1536
#define MAX_VIS_BRUSH   256
#define MAX_VIS_DYN     256
#define MAX_VIS_STATIC  256
#define MAX_VIS_FIZZ    24

typedef struct { int entIdx; C3D_Mtx mv; } VisBrush;
typedef struct { int entIdx; C3D_Mtx mv; float amb[3]; } VisDyn;
typedef struct { int propIdx; C3D_Mtx mv; } VisStatic;
typedef struct { C3D_Mtx mv; } VisFizz;

typedef struct {
    int numChunks;  uint16_t chunks[MAX_VIS_CHUNKS];
    int numBrush;   VisBrush brush[MAX_VIS_BRUSH];
    int numDyn;     VisDyn dyn[MAX_VIS_DYN];
    int numStatic;  VisStatic statics[MAX_VIS_STATIC];
    int numFizz;    VisFizz fizz[MAX_VIS_FIZZ];
} VisScene;

static VisScene s_mainVis;
static VisScene s_portalVis[2];
static bool     s_portalVisActive[2] = { false, false };
static C3D_Mtx  s_mainView;
static C3D_Mtx  s_portalView[2];
static float    s_portalNear[2] = { 4.0f, 4.0f };
static float    s_playerAmb[3] = { 0.6f, 0.6f, 0.6f };
static bool     s_frameStereo = false;

// Pre-built active orange indicator overlay quads (flushed ONCE per frame, replayed for both eyes!)
static int      s_ovUsedCount = 0;
static int      s_ovStart[MAX_OVERLAY_QUADS];
static C3D_Tex* s_ovTex[MAX_OVERLAY_QUADS];

static void build_vis_scene(VisScene* vis, const C3D_Mtx* view, const Frustum* fr, int camCluster,
                            Vec3 camPos, bool hasClipPlane, Vec3 clipCenter, Vec3 clipNormal,
                            bool drawTranslucent, bool isPortalPass, bool stereoOn, int skipBrushEnt) {
    vis->numChunks = 0;
    vis->numBrush = 0;
    vis->numDyn = 0;
    vis->numStatic = 0;
    vis->numFizz = 0;
    if (!g_map.loaded || !g_map.verts) return;

    // 1. World chunks (model 0): 3-bucket order ->
    //    (a) deduplicated opaque poison/goo occluders FIRST (hardware early-Z rejects submerged pit walls),
    //    (b) opaque world chunks (preserving material batching),
    //    (c) translucent/glass/decal chunks LAST (zero mid-pass blend/depth state thrashing!)
    int maxChunks = g_map.numModels > 0 ? g_map.models[0].numChunks : g_map.numChunks;
    int firstChunk = g_map.numModels > 0 ? g_map.models[0].firstChunk : 0;
    static uint16_t gooBuf[64];
    static uint16_t opqBuf[MAX_VIS_CHUNKS];
    static uint16_t trnBuf[320];
    int nGoo = 0, nOpq = 0, nTrn = 0;
    for (int i = 0; i < maxChunks; i++) {
        int ci = firstChunk + i;
        const P3Chunk* ch = &g_map.chunks[ci];
        if (ch->model != 0) break;
        uint8_t cfl = g_map.chunkFlags ? g_map.chunkFlags[ci] : 0;
        if (cfl & CHUNK_FLAG_GOO_DUP) continue;
        if ((cfl & CHUNK_FLAG_SUBMERGED) && camPos.z > ch->mx.z + 2.0f) continue;
        if (ch->cluster >= 0 && !map_cluster_visible(camCluster, ch->cluster)) continue;
        if (hasClipPlane && aabb_behind_plane(ch->mn, ch->mx, clipCenter, clipNormal)) continue;
        if (!frustum_test_aabb(fr, ch->mn, ch->mx)) continue;
        uint32_t fl = (ch->mat < g_map.numMats) ? g_map.mats[ch->mat].flags : 0;
        bool isTrans = (fl & (MAT_TRANSLUCENT | MAT_ADDITIVE | MAT_GLASS | MAT_FIZZLER | MAT_WATER)) != 0;
        if (isTrans) {
            if (drawTranslucent && nTrn < 320) trnBuf[nTrn++] = (uint16_t)ci;
        } else if (cfl & CHUNK_FLAG_GOO) {
            if (nGoo < 64) gooBuf[nGoo++] = (uint16_t)ci;
        } else {
            if (nOpq < MAX_VIS_CHUNKS) opqBuf[nOpq++] = (uint16_t)ci;
        }
    }
    for (int i = 0; i < nGoo && vis->numChunks < MAX_VIS_CHUNKS; i++) vis->chunks[vis->numChunks++] = gooBuf[i];
    for (int i = 0; i < nOpq && vis->numChunks < MAX_VIS_CHUNKS; i++) vis->chunks[vis->numChunks++] = opqBuf[i];
    for (int i = 0; i < nTrn && vis->numChunks < MAX_VIS_CHUNKS; i++) vis->chunks[vis->numChunks++] = trnBuf[i];

    // 2. Dynamic brush entities & fizzlers & dynamic studio models in ONE entity pass!
    float portalDynDist = stereoOn ? 320.0f : 420.0f;
    for (int eIdx = 0; eIdx < g_entCount; eIdx++) {
        const Entity* e = &g_ents[eIdx];
        if (!e->used) continue;

        if (drawTranslucent && e->enabled && e->kind == ENT_TRIGGER_CLEANSER) {
            if (vis->numFizz < MAX_VIS_FIZZ) {
                Vec3 c = e->origin, he = e->halfExt;
                if (e->brushModel > 0 && e->brushModel < g_map.numModels) {
                    const P3SubModel* sm = &g_map.models[e->brushModel];
                    c = v3_add(e->origin, v3_mul(v3_add(sm->mn, sm->mx), 0.5f));
                    he = v3_mul(v3_sub(sm->mx, sm->mn), 0.5f);
                }
                if (he.x < 1.0f) he.x = 1.5f;
                if (he.y < 1.0f) he.y = 1.5f;
                if (he.z < 1.0f) he.z = 1.5f;
                if (he.x < he.y && he.x < he.z && he.x > 3.0f) he.x = 2.0f;
                else if (he.y < he.x && he.y < he.z && he.y > 3.0f) he.y = 2.0f;
                Vec3 mn = v3_sub(c, he), mx = v3_add(c, he);
                if ((!hasClipPlane || !aabb_behind_plane(mn, mx, clipCenter, clipNormal)) && frustum_test_aabb(fr, mn, mx)) {
                    C3D_Mtx m;
                    Mtx_Zeros(&m);
                    m.r[0].x = he.x; m.r[0].w = c.x;
                    m.r[1].y = he.y; m.r[1].w = c.y;
                    m.r[2].z = he.z; m.r[2].w = c.z;
                    m.r[3].w = 1.0f;
                    Mtx_Multiply(&vis->fizz[vis->numFizz++].mv, view, &m);
                }
            }
            continue;
        }

        if (!e->visible) continue;
        if (e->brushModel > 0 && e->brushModel < g_map.numModels) {
            if (isPortalPass && eIdx == skipBrushEnt) continue;
            const P3SubModel* sm = &g_map.models[e->brushModel];
            if (sm->numChunks > 0 && vis->numBrush < MAX_VIS_BRUSH) {
                Vec3 mn, mx;
                if (fabsf(e->angles.x) > 0.25f || fabsf(e->angles.y) > 0.25f || fabsf(e->angles.z) > 0.25f) {
                    // Compute exact rotated world AABB so rotated wedges & doors (Ch 12/18/E1/E2) never frustum-clip!
                    Vec3 fwd, right, up;
                    angles_to_basis(e->angles.x, e->angles.y, e->angles.z, &fwd, &right, &up);
                    Vec3 left = v3_neg(right);
                    mn = v3(1e9f, 1e9f, 1e9f); mx = v3(-1e9f, -1e9f, -1e9f);
                    for (int cx = 0; cx < 2; cx++)
                        for (int cy = 0; cy < 2; cy++)
                            for (int cz = 0; cz < 2; cz++) {
                                float lx = cx ? sm->mx.x : sm->mn.x;
                                float ly = cy ? sm->mx.y : sm->mn.y;
                                float lz = cz ? sm->mx.z : sm->mn.z;
                                Vec3 wp = v3_add(e->origin, v3_add(v3_mul(fwd, lx), v3_add(v3_mul(left, ly), v3_mul(up, lz))));
                                mn = v3_min(mn, wp);
                                mx = v3_max(mx, wp);
                            }
                } else {
                    mn = v3_add(sm->mn, e->origin);
                    mx = v3_add(sm->mx, e->origin);
                }
                bool behindClip = false;
                if (hasClipPlane) {
                    Vec3 farPt = v3(clipNormal.x >= 0 ? mx.x : mn.x, clipNormal.y >= 0 ? mx.y : mn.y, clipNormal.z >= 0 ? mx.z : mn.z);
                    behindClip = (v3_dot(v3_sub(farPt, clipCenter), clipNormal) < 2.0f);
                }
                if (!behindClip && frustum_test_aabb(fr, mn, mx)) {
                    C3D_Mtx modelMtx;
                    mtx_model_from_source(&modelMtx, e->origin, e->angles.x, e->angles.y, e->angles.z, 1.0f);
                    VisBrush* vb = &vis->brush[vis->numBrush++];
                    vb->entIdx = eIdx;
                    Mtx_Multiply(&vb->mv, view, &modelMtx);
                }
            }
        } else if (e->model && (vis->numDyn < MAX_VIS_DYN || e->held)) {
            Vec3 lc = v3_mul(v3_add(e->model->mn, e->model->mx), 0.5f);
            Vec3 lh = v3_mul(v3_sub(e->model->mx, e->model->mn), 0.5f);
            Vec3 mn, mx;
            if (fabsf(e->angles.x) > 0.25f || fabsf(e->angles.y) > 0.25f || fabsf(e->angles.z) > 0.25f) {
                Vec3 fwd, right, up;
                angles_to_basis(e->angles.x, e->angles.y, e->angles.z, &fwd, &right, &up);
                Vec3 left = v3_neg(right);
                Vec3 wc = v3_add(e->origin, v3_add(v3_mul(fwd, lc.x), v3_add(v3_mul(left, lc.y), v3_mul(up, lc.z))));
                Vec3 wh = v3(
                    fabsf(fwd.x) * lh.x + fabsf(left.x) * lh.y + fabsf(up.x) * lh.z + 16.0f,
                    fabsf(fwd.y) * lh.x + fabsf(left.y) * lh.y + fabsf(up.y) * lh.z + 16.0f,
                    fabsf(fwd.z) * lh.x + fabsf(left.z) * lh.y + fabsf(up.z) * lh.z + 16.0f
                );
                mn = v3_sub(wc, wh);
                mx = v3_add(wc, wh);
            } else {
                mn = v3_sub(v3_add(e->origin, e->model->mn), v3(16.0f, 16.0f, 16.0f));
                mx = v3_add(v3_add(e->origin, e->model->mx), v3(16.0f, 16.0f, 16.0f));
            }
            if (!e->held) {
                if (e->cluster >= 0 && !map_cluster_visible(camCluster, e->cluster)) continue;
                float cx = clampf(camPos.x, mn.x, mx.x);
                float cy = clampf(camPos.y, mn.y, mx.y);
                float cz = clampf(camPos.z, mn.z, mx.z);
                float dx = camPos.x - cx, dy = camPos.y - cy, dz = camPos.z - cz;
                float d2 = dx * dx + dy * dy + dz * dz;
                Vec3 wsz = v3_sub(mx, mn);
                bool largeProp = (wsz.x > 160.0f || wsz.y > 160.0f || wsz.z > 160.0f);
                bool critical = (largeProp || e->parentIdx >= 0 ||
                                 e->kind == ENT_PROP_PHYSICS || e->kind == ENT_FUNC_DOOR ||
                                 e->isCube || e->isElevatorBody || e->isElevatorDoor ||
                                 e->isGladosBody || e->isGladosCore ||
                                 e->kind == ENT_TURRET || e->kind == ENT_ROCKET_TURRET ||
                                 e->kind == ENT_FUNC_BUTTON || e->kind == ENT_WEAPON_PORTALGUN);
                if (isPortalPass) {
                    float pMax = critical ? (portalDynDist * 2.2f) : (e->lodClass == 1 ? 260.0f : portalDynDist);
                    if (d2 > pMax * pMax) continue;
                } else if (e->kind == ENT_TURRET) {
                    float tMax = stereoOn ? 900.0f : 1200.0f;
                    if (d2 > tMax * tMax) continue;
                } else if (!critical) {
                    float dMax = (e->lodClass == 1) ? (stereoOn ? 340.0f : 520.0f)
                               : (e->lodClass == 2) ? (stereoOn ? 480.0f : 720.0f)
                                                    : (stereoOn ? 900.0f : 1400.0f);
                    if (d2 > dMax * dMax) continue;
                }
                if (hasClipPlane && aabb_behind_plane(mn, mx, clipCenter, clipNormal)) continue;
                if (!frustum_test_aabb(fr, mn, mx)) continue;
            } else if (hasClipPlane) {
                if (aabb_behind_plane(mn, mx, clipCenter, clipNormal)) continue;
            }

            int dstSlot = (vis->numDyn < MAX_VIS_DYN) ? vis->numDyn++ : (MAX_VIS_DYN - 1);
            C3D_Mtx modelMtx;
            // w_portalgun.mdl's barrel is 90 deg offset and shifted slightly forward from Hammer origin;
            // pedestal_center_reference.mdl receives +90 deg from Mdl.cs (!isStaticProp), so -90 aligns its cradle.
            float yawVis = e->angles.y;
            if (e->kind == ENT_WEAPON_PORTALGUN) yawVis = e->angles.y + 90.0f;
            else if (e->model && strstr(e->model->name, "pedestal_center")) yawVis = e->angles.y - 90.0f;
            Vec3 posVis = e->origin;
            if (e->kind == ENT_WEAPON_PORTALGUN) {
                Vec3 pFwd;
                angles_to_basis(0.0f, e->angles.y, 0.0f, &pFwd, NULL, NULL);
                posVis = v3_sub(e->origin, v3_mul(pFwd, 7.0f));
            }
            mtx_model_from_source(&modelMtx, posVis, e->angles.x, yawVis, e->angles.z, 1.0f);
            VisDyn* vd = &vis->dyn[dstSlot];
            vd->entIdx = eIdx;
            Mtx_Multiply(&vd->mv, view, &modelMtx);
            map_leaf_ambient(v3_mul(v3_add(mn, mx), 0.5f), vd->amb);
        }
    }

    // In see-through portal passes, render Chell using Valve's original chell_animations.mdl skeletal poses!
    if (isPortalPass && !g_inTitleScreen && vis->numDyn < MAX_VIS_DYN) {
        if (!s_triedChell) {
            s_triedChell = true;
            s_chellModel = model_load("models/player/chell.mdl");
            if (s_chellModel) {
                s_chellModel->pinned = true;
                for (int mi = 0; mi < s_chellModel->numMats; mi++) {
                    if (s_chellModel->mats[mi].tex) s_chellModel->mats[mi].tex->pinned = true;
                }
                load_chell_poses();
            }
        }
        if (s_chellModel && s_chellModel->loaded) {
            // Frustum, clip-plane, and distance cull Chell FIRST so she costs 0 CPU & 0 GPU triangles when not in view!
            Vec3 feet = v3(g_player.pos.x, g_player.pos.y, g_player.pos.z - (g_player.crouched ? 18.0f : 34.0f));
            Vec3 cMin = v3(feet.x - 24.0f, feet.y - 24.0f, feet.z - 2.0f);
            Vec3 cMax = v3(feet.x + 24.0f, feet.y + 24.0f, feet.z + (g_player.crouched ? 60.0f : 76.0f));
            Vec3 cMid = v3(feet.x, feet.y, feet.z + 36.0f);
            bool chellVis = (v3_len2(v3_sub(camPos, cMid)) <= 650.0f * 650.0f) &&
                            (!hasClipPlane || !aabb_behind_plane(cMin, cMax, clipCenter, clipNormal)) &&
                            frustum_test_aabb(fr, cMin, cMax);
            if (chellVis) {
                // Select the exact original Valve animation frame from chell_poses.p3a:
                // 0: a_idle, 1: a_idle_PORTALGUN, 2: a_CROUCHidle_PORTALGUN, 3: a_CrouchIdle,
                // 4: @portalgun_standing_jump, 5: @standing_jump, 6: a_stand_fire_PORTALGUN,
                // 7..10: a_runN_PORTALGUN (4-frame cycle), 11..14: a_runN (4-frame cycle)
                bool hasGun = g_player.hasPortalGun;
                float horizSpd = sqrtf(g_player.vel.x * g_player.vel.x + g_player.vel.y * g_player.vel.y);
                int poseIdx = hasGun ? 1 : 0;
                if (!g_player.onGround) {
                    poseIdx = hasGun ? 4 : 5;
                } else if (g_player.crouched) {
                    poseIdx = hasGun ? 2 : 3;
                } else if (hasGun && g_player.gunRecoil > 0.15f) {
                    poseIdx = 6;
                } else if (horizSpd > 22.0f) {
                    int runPhase = ((int)(g_player.gunBob * 0.50f)) & 3;
                    poseIdx = (hasGun ? 7 : 11) + runPhase;
                }
                apply_chell_pose(poseIdx);

                // Valve chell_animations.mdl poses are Z-up facing +Y; yaw - 90 aligns local +Y with g_player.yaw!
                C3D_Mtx cm;
                if (s_chellBoneMats) {
                    mtx_model_from_source(&cm, feet, 0.0f, g_player.yaw - 90.0f, 0.0f, 1.0f);
                } else {
                    mtx_model_from_source(&cm, feet, 90.0f, g_player.yaw, 0.0f, 1.0f);
                }
                VisDyn* vd = &vis->dyn[vis->numDyn++];
                vd->entIdx = -2; // sentinel for Chell player model
                Mtx_Multiply(&vd->mv, view, &cm);
                vd->amb[0] = s_playerAmb[0]; vd->amb[1] = s_playerAmb[1]; vd->amb[2] = s_playerAmb[2];

                // Attach w_portalgun.mdl directly to Valve's real weapon_bone matrix from chell_animations.mdl!
                if (hasGun && s_viewModel && s_viewModel->loaded && s_chellBoneMats && s_chellCurPose >= 0 && vis->numDyn < MAX_VIS_DYN) {
                    const float* wm = s_chellBoneMats + ((size_t)s_chellCurPose * (size_t)(s_chellNumBones + 1) + (size_t)s_chellNumBones) * 12;
                    C3D_Mtx wbMtx, worldGun;
                    Mtx_Zeros(&wbMtx);
                    wbMtx.r[0].x = wm[0]; wbMtx.r[0].y = wm[1]; wbMtx.r[0].z = wm[2];  wbMtx.r[0].w = wm[3];
                    wbMtx.r[1].x = wm[4]; wbMtx.r[1].y = wm[5]; wbMtx.r[1].z = wm[6];  wbMtx.r[1].w = wm[7];
                    wbMtx.r[2].x = wm[8]; wbMtx.r[2].y = wm[9]; wbMtx.r[2].z = wm[10]; wbMtx.r[2].w = wm[11];
                    wbMtx.r[3].w = 1.0f;
                    Mtx_Multiply(&worldGun, &cm, &wbMtx);
                    VisDyn* gvd = &vis->dyn[vis->numDyn++];
                    gvd->entIdx = -3; // sentinel for Chell's third-person Portal Gun
                    Mtx_Multiply(&gvd->mv, view, &worldGun);
                    gvd->amb[0] = s_playerAmb[0]; gvd->amb[1] = s_playerAmb[1]; gvd->amb[2] = s_playerAmb[2];
                }
            }
        }
    }

    // 3. Static Props (submerged-goo culling + heavy decorative prop LOD + 2-bucket near-first GPU triangle budget!)
    // Prevents Escape 02's 416 wall_pipes + 298 handrails & Ch 19/Escape 00's 57 clear_tubes from burying PICA200!
    bool isHeavyBts = (strncmp(g_map.name, "testchmb_a_15", 13) == 0 || strncmp(g_map.name, "escape_", 7) == 0);
    float maxSpDist2   = isPortalPass ? (stereoOn ? 300.0f * 300.0f : 420.0f * 420.0f)
                                      : (stereoOn ? 1050.0f * 1050.0f : 1650.0f * 1650.0f);
    float decorDist2   = isPortalPass ? (240.0f * 240.0f)
                       : isHeavyBts   ? (stereoOn ? 240.0f * 240.0f : 340.0f * 340.0f)
                                      : (stereoOn ? 340.0f * 340.0f : 520.0f * 520.0f);
    float tubeDist2    = isPortalPass ? (320.0f * 320.0f)
                       : isHeavyBts   ? (stereoOn ? 360.0f * 360.0f : 520.0f * 520.0f)
                                      : (stereoOn ? 480.0f * 480.0f : 720.0f * 720.0f);
    float tinySpDist2  = stereoOn ? (440.0f * 440.0f) : (780.0f * 780.0f);
    float thinPipeDist2 = isHeavyBts ? (stereoOn ? 280.0f * 280.0f : 400.0f * 400.0f)
                                     : (stereoOn ? 380.0f * 380.0f : 560.0f * 560.0f);
    float nearDist2    = 380.0f * 380.0f;
    int triBudget      = isPortalPass ? 9000
                       : isHeavyBts   ? (stereoOn ? 18000 : 28000)
                                      : (stereoOn ? 22000 : 40000);
    int usedTris       = 0;

    static uint16_t s_farIdx[MAX_STATIC_PROPS];
    int farCount = 0;

    for (int sIdx = 0; sIdx < g_staticPropCount; sIdx++) {
        const StaticProp* sp = &g_staticProps[sIdx];
        if (!sp->model) continue;
        if (sp->submerged && camPos.z > sp->submergedZ + 2.0f) continue;
        if (sp->cluster >= 0 && !map_cluster_visible(camCluster, sp->cluster)) continue;
        // Measure distance to closest point on the prop's world AABB (so huge BTS props like
        // glados_generator or gladosroom_shelves are NEVER culled while standing inside them!)
        float cx = clampf(camPos.x, sp->mn.x, sp->mx.x);
        float cy = clampf(camPos.y, sp->mn.y, sp->mx.y);
        float cz = clampf(camPos.z, sp->mn.z, sp->mx.z);
        float dx = camPos.x - cx, dy = camPos.y - cy, dz = camPos.z - cz;
        float d2 = dx * dx + dy * dy + dz * dz;
        Vec3 sz = v3_sub(sp->mx, sp->mn);
        bool archProp = (sz.x > 260.0f || sz.y > 260.0f || sz.z > 260.0f);
        if (sp->lodClass == 1) {
            if (d2 > decorDist2) continue;
        } else if (sp->lodClass == 2) {
            if (d2 > tubeDist2) continue;
        } else if (!archProp) {
            if (d2 > maxSpDist2) continue;
            if (d2 > thinPipeDist2) {
                int thinAxes = (sz.x < 34.0f) + (sz.y < 34.0f) + (sz.z < 34.0f);
                if (thinAxes >= 2) continue;
                if (d2 > tinySpDist2 && sz.x < 48.0f && sz.y < 48.0f && sz.z < 48.0f) continue;
            }
        }
        if (hasClipPlane && aabb_behind_plane(sp->mn, sp->mx, clipCenter, clipNormal)) continue;
        if (!frustum_test_aabb(fr, sp->mn, sp->mx)) continue;

        if (d2 <= nearDist2 || archProp) {
            if (vis->numStatic < MAX_VIS_STATIC) {
                int pt = sp->model->numVerts / 3;
                if (archProp || usedTris + pt <= triBudget + 12000 || sp->lodClass == 0) {
                    C3D_Mtx modelMtx;
                    mtx_model_from_source(&modelMtx, sp->origin, sp->angles.x, sp->angles.y, sp->angles.z, 1.0f);
                    VisStatic* vs = &vis->statics[vis->numStatic++];
                    vs->propIdx = sIdx;
                    Mtx_Multiply(&vs->mv, view, &modelMtx);
                    usedTris += pt;
                }
            }
        } else if (farCount < MAX_STATIC_PROPS) {
            s_farIdx[farCount++] = (uint16_t)sIdx;
        }
    }
    for (int fi = 0; fi < farCount && vis->numStatic < MAX_VIS_STATIC; fi++) {
        const StaticProp* sp = &g_staticProps[s_farIdx[fi]];
        int pt = sp->model->numVerts / 3;
        if (usedTris + pt > triBudget && sp->lodClass != 0) continue;
        if (usedTris + pt > triBudget + 16000) continue;
        C3D_Mtx modelMtx;
        mtx_model_from_source(&modelMtx, sp->origin, sp->angles.x, sp->angles.y, sp->angles.z, 1.0f);
        VisStatic* vs = &vis->statics[vis->numStatic++];
        vs->propIdx = s_farIdx[fi];
        Mtx_Multiply(&vs->mv, view, &modelMtx);
        usedTris += pt;
    }
}

static void draw_vis_scene(const C3D_Mtx* proj, const C3D_Mtx* view, const VisScene* vis, bool drawTranslucent) {
    if (!g_map.loaded || !g_map.verts) return;

    // 1. World geometry (pre-culled chunks)
    C3D_BindProgram(&s_worldProg);
    C3D_SetAttrInfo(&s_worldAttr);
    setup_tev_world(true);

    C3D_FVUnifMtx4x4(GPU_VERTEX_SHADER, u_wProj, proj);
    C3D_FVUnifMtx4x4(GPU_VERTEX_SHADER, u_wMV, view);

    C3D_BufInfo wbuf;
    BufInfo_Init(&wbuf);
    BufInfo_Add(&wbuf, g_map.verts, sizeof(P3WorldVert), 3, 0x210);
    C3D_SetBufInfo(&wbuf);

    int lastMat = -1, lastLm = -1;
    bool inTransPass = false;
    bool lastNoCull = false;
    bool lastAT = false;
    C3D_Tex* lastTex0 = NULL;

    C3D_TexBind(1, (g_map.lmTex && g_map.numLmPages > 0 && g_map.lmTex[0].data) ? &g_map.lmTex[0] : tex_white());
    C3D_AlphaBlend(GPU_BLEND_ADD, GPU_BLEND_ADD, GPU_ONE, GPU_ZERO, GPU_ONE, GPU_ZERO);
    C3D_DepthTest(true, GPU_GEQUAL, GPU_WRITE_ALL);
    C3D_CullFace(GPU_CULL_BACK_CCW);
    C3D_AlphaTest(false, GPU_GREATER, 0);

    for (int i = 0; i < vis->numChunks; i++) {
        const P3Chunk* ch = &g_map.chunks[vis->chunks[i]];
        const P3MapMat* mat = (ch->mat < g_map.numMats) ? &g_map.mats[ch->mat] : NULL;
        uint32_t fl = mat ? mat->flags : 0;
        bool isTrans = (fl & (MAT_TRANSLUCENT | MAT_ADDITIVE | MAT_GLASS | MAT_FIZZLER | MAT_WATER)) != 0;

        if (isTrans != inTransPass) {
            inTransPass = isTrans;
            if (isTrans) {
                C3D_DepthTest(true, GPU_GEQUAL, GPU_WRITE_COLOR);
                C3D_AlphaBlend(GPU_BLEND_ADD, GPU_BLEND_ADD, GPU_SRC_ALPHA, GPU_ONE_MINUS_SRC_ALPHA, GPU_SRC_ALPHA, GPU_ONE_MINUS_SRC_ALPHA);
            } else {
                C3D_DepthTest(true, GPU_GEQUAL, GPU_WRITE_ALL);
                C3D_AlphaBlend(GPU_BLEND_ADD, GPU_BLEND_ADD, GPU_ONE, GPU_ZERO, GPU_ONE, GPU_ZERO);
            }
        }

        if (ch->mat != lastMat) {
            lastMat = ch->mat;
            C3D_Tex* t0 = (mat && mat->tex) ? &mat->tex->tex : tex_white();
            if (t0 != lastTex0) { lastTex0 = t0; C3D_TexBind(0, t0); }
            if (fl & MAT_ADDITIVE) {
                C3D_AlphaBlend(GPU_BLEND_ADD, GPU_BLEND_ADD, GPU_SRC_ALPHA, GPU_ONE, GPU_SRC_ALPHA, GPU_ONE);
            } else if (isTrans) {
                C3D_AlphaBlend(GPU_BLEND_ADD, GPU_BLEND_ADD, GPU_SRC_ALPHA, GPU_ONE_MINUS_SRC_ALPHA, GPU_SRC_ALPHA, GPU_ONE_MINUS_SRC_ALPHA);
            }
            bool wantNC = (fl & MAT_NOCULL) != 0;
            if (wantNC != lastNoCull) { lastNoCull = wantNC; C3D_CullFace(wantNC ? GPU_CULL_NONE : GPU_CULL_BACK_CCW); }
            bool wantAT = (fl & MAT_ALPHATEST) != 0;
            if (wantAT != lastAT) { lastAT = wantAT; C3D_AlphaTest(wantAT, GPU_GREATER, 120); }
            float alpha = (fl & MAT_GLASS) ? 0.35f : ((fl & MAT_FIZZLER) ? 0.55f : 1.0f);
            float r = mat ? mat->r / 255.0f : 1.0f;
            float g = mat ? mat->g / 255.0f : 1.0f;
            float b = mat ? mat->b / 255.0f : 1.0f;
            C3D_FVUnifSet(GPU_VERTEX_SHADER, u_wTint, r, g, b, alpha);
        }
        if (fl & MAT_UNLIT) {
            if (lastLm != -2) { lastLm = -2; C3D_TexBind(1, tex_white()); }
        } else if (ch->lmPage != lastLm && g_map.lmTex && ch->lmPage < g_map.numLmPages) {
            lastLm = ch->lmPage;
            C3D_TexBind(1, g_map.lmTex[ch->lmPage].data ? &g_map.lmTex[ch->lmPage] : tex_white());
        }

        C3D_DrawArrays(GPU_TRIANGLES, ch->firstVert, ch->vertCount);
        g_statDrawCalls++;
        g_statTris += ch->vertCount / 3;
    }

    // 2. Pre-culled brush entities (with precomputed MV matrices!)
    if (lastAT) C3D_AlphaTest(false, GPU_GREATER, 0);
    for (int i = 0; i < vis->numBrush; i++) {
        const Entity* e = &g_ents[vis->brush[i].entIdx];
        const P3SubModel* sm = &g_map.models[e->brushModel];
        C3D_FVUnifMtx4x4(GPU_VERTEX_SHADER, u_wMV, &vis->brush[i].mv);

        for (int k = 0; k < sm->numChunks; k++) {
            const P3Chunk* ch = &g_map.chunks[sm->firstChunk + k];
            const P3MapMat* mat = (ch->mat < g_map.numMats) ? &g_map.mats[ch->mat] : NULL;
            uint32_t fl = mat ? mat->flags : 0;
            bool bTrans = e->isBreakable || ((fl & (MAT_TRANSLUCENT | MAT_ADDITIVE | MAT_GLASS | MAT_WATER)) != 0);
            if (bTrans && !drawTranslucent) continue;
            if (bTrans) {
                C3D_DepthTest(true, GPU_GEQUAL, GPU_WRITE_COLOR);
                C3D_AlphaBlend(GPU_BLEND_ADD, GPU_BLEND_ADD, GPU_SRC_ALPHA, GPU_ONE_MINUS_SRC_ALPHA, GPU_SRC_ALPHA, GPU_ONE_MINUS_SRC_ALPHA);
                if (e->isBreakable) {
                    // Make rocket-breakable glass clearly stand out as crisp bright light-blue glass!
                    C3D_CullFace(GPU_CULL_NONE);
                    C3D_FVUnifSet(GPU_VERTEX_SHADER, u_wTint, 0.35f, 0.78f, 1.0f, 0.62f);
                } else {
                    C3D_CullFace((fl & MAT_NOCULL) ? GPU_CULL_NONE : GPU_CULL_BACK_CCW);
                    float alpha = (fl & MAT_GLASS) ? 0.35f : 0.85f;
                    C3D_FVUnifSet(GPU_VERTEX_SHADER, u_wTint, mat ? mat->r / 255.0f : 1.0f, mat ? mat->g / 255.0f : 1.0f, mat ? mat->b / 255.0f : 1.0f, alpha);
                }
            } else {
                C3D_DepthTest(true, GPU_GEQUAL, GPU_WRITE_ALL);
                C3D_AlphaBlend(GPU_BLEND_ADD, GPU_BLEND_ADD, GPU_ONE, GPU_ZERO, GPU_ONE, GPU_ZERO);
                C3D_CullFace((fl & MAT_NOCULL) ? GPU_CULL_NONE : GPU_CULL_BACK_CCW);
                C3D_FVUnifSet(GPU_VERTEX_SHADER, u_wTint, mat ? mat->r / 255.0f : 1.0f, mat ? mat->g / 255.0f : 1.0f, mat ? mat->b / 255.0f : 1.0f, 1.0f);
            }
            C3D_Tex* bt = tex_white();
            if (mat) {
                if (e->skin > 0 && mat->texFrame1) bt = &mat->texFrame1->tex;
                else if (mat->tex) bt = &mat->tex->tex;
            }
            C3D_TexBind(0, bt);
            if ((fl & MAT_UNLIT) || e->isBreakable) C3D_TexBind(1, tex_white());
            else if (g_map.lmTex && ch->lmPage < g_map.numLmPages) C3D_TexBind(1, g_map.lmTex[ch->lmPage].data ? &g_map.lmTex[ch->lmPage] : tex_white());
            C3D_DrawArrays(GPU_TRIANGLES, ch->firstVert, ch->vertCount);
            g_statDrawCalls++;
            g_statTris += ch->vertCount / 3;
        }
    }

    // 3. Pre-culled Dynamic + Static Studio Models (ZERO per-eye matrix math or BSP walks!)
    if (vis->numDyn > 0 || vis->numStatic > 0) {
        C3D_DepthTest(true, GPU_GEQUAL, GPU_WRITE_ALL);
        C3D_AlphaBlend(GPU_BLEND_ADD, GPU_BLEND_ADD, GPU_ONE, GPU_ZERO, GPU_ONE, GPU_ZERO);
        C3D_CullFace(GPU_CULL_BACK_CCW);
        C3D_BindProgram(&s_modelProg);
        C3D_SetAttrInfo(&s_modelAttr);
        setup_tev_simple();
        C3D_FVUnifMtx4x4(GPU_VERTEX_SHADER, u_mProj, proj);
        C3D_FVUnifSet(GPU_VERTEX_SHADER, u_mLightDir, 0.35f, 0.45f, 0.82f, 0.55f);

        for (int i = 0; i < vis->numDyn; i++) {
            float amb[3] = { vis->dyn[i].amb[0], vis->dyn[i].amb[1], vis->dyn[i].amb[2] };
            if (vis->dyn[i].entIdx == -2) {
                if (s_chellModel && s_chellModel->loaded) {
                    C3D_CullFace(GPU_CULL_NONE);
                    draw_studio_model(s_chellModel, 0, proj, &vis->dyn[i].mv, amb, v3(1, 1, 1), false, 0, NULL);
                    C3D_CullFace(GPU_CULL_BACK_CCW);
                }
                continue;
            }
            if (vis->dyn[i].entIdx == -3) {
                if (s_viewModel && s_viewModel->loaded) {
                    draw_studio_model(s_viewModel, 0, proj, &vis->dyn[i].mv, amb, v3(1, 1, 1), false, 0, NULL);
                }
                continue;
            }
            const Entity* e = &g_ents[vis->dyn[i].entIdx];
            int meshLim = (e->isIncineratorDoor && e->progress > 0.5f && e->model && e->model->numMeshes >= 2) ? 1 : 0;
            const P3ModelVert* poseVerts = NULL;
            if (e->kind == ENT_TURRET && e->model == s_turretModel && s_turretPosesLoaded) {
                int tp = (e->turretPose < TURRET_NUM_POSES) ? (int)e->turretPose : 0;
                poseVerts = s_turretPoseVerts[tp];
            }
            Vec3 mTint = e->isRocketTube ? v3(0.50f, 0.86f, 1.0f) : v3(1, 1, 1);
            draw_studio_model(e->model, e->skin, proj, &vis->dyn[i].mv, amb, mTint, false, meshLim, poseVerts);
        }
        for (int i = 0; i < vis->numStatic; i++) {
            const StaticProp* sp = &g_staticProps[vis->statics[i].propIdx];
            float amb[3] = { sp->amb[0], sp->amb[1], sp->amb[2] };
            draw_studio_model(sp->model, sp->skin, proj, &vis->statics[i].mv, amb, v3(1, 1, 1), false, 0, NULL);
        }
    }

    // 4. High Energy Pellets, Portaling Rockets, Rocket Turret Launcher Pods & GLaDOS Fight / Ending 3D FX
    bool hasThirdPersonFlash = (!drawTranslucent && g_player.hasPortalGun && g_player.gunRecoil > 0.12f);
    bool drawCh19Fire = (drawTranslucent && strncmp(g_map.name, "testchmb_a_15", 13) == 0 &&
                         v3_len2(v3_sub(s_frameEye, v3(-1728.0f, 448.0f, -320.0f))) < 1400.0f * 1400.0f);
    bool drawGlaFire  = (drawTranslucent && strncmp(g_map.name, "escape_02", 9) == 0 &&
                         v3_len2(v3_sub(s_frameEye, v3(9856.0f, 1344.0f, 305.0f))) < 900.0f * 900.0f);
    bool anyProj = (g_neurotoxinActive || g_endingPhase != END_NONE || hasThirdPersonFlash || drawCh19Fire || drawGlaFire);
    if (!anyProj) for (int i = 0; i < MAX_ENERGYBALLS; i++) if (g_balls[i].active) { anyProj = true; break; }
    if (!anyProj) for (int i = 0; i < MAX_ROCKETS; i++) if (g_rockets[i].active) { anyProj = true; break; }
    if (!anyProj && g_turretCount > 0) {
        for (int i = 0; i < g_entCount; i++) {
            const Entity* e = &g_ents[i];
            if (!e->used || e->isTemplate || !e->visible) continue;
            if (e->kind == ENT_ROCKET_TURRET ||
                (e->kind == ENT_TURRET && (e->turretState == 2 || e->turretState == 6) && e->turretPose == 3)) {
                anyProj = true; break;
            }
        }
    }
    if (anyProj) {
        C3D_BindProgram(&s_worldProg);
        C3D_SetAttrInfo(&s_worldAttr);
        setup_tev_world(false);
        C3D_BufInfo bbuf;
        BufInfo_Init(&bbuf);
        BufInfo_Add(&bbuf, s_ballVerts, sizeof(P3WorldVert), 3, 0x210);
        C3D_SetBufInfo(&bbuf);
        C3D_FVUnifMtx4x4(GPU_VERTEX_SHADER, u_wProj, proj);
        C3D_TexBind(0, tex_white());

        if (hasThirdPersonFlash) {
            Vec3 aimFwd, aimRight;
            angles_to_basis(g_player.pitch, g_player.yaw, 0.0f, &aimFwd, &aimRight, NULL);
            float feetOff = g_player.crouched ? 18.0f : (!g_player.onGround ? 28.0f : 34.0f);
            float gunZ = g_player.crouched ? 27.0f : (!g_player.onGround ? 42.0f : 46.0f);
            Vec3 tip = v3(g_player.pos.x, g_player.pos.y, g_player.pos.z - feetOff + gunZ);
            tip = v3_add(tip, v3_mul(aimFwd, 27.0f));
            tip = v3_add(tip, v3_mul(aimRight, 5.0f));
            bool isOrange = (g_lastFiredPortal == 1);
            float fls = clampf(g_player.gunRecoil, 0.2f, 1.0f);
            C3D_FVUnifSet(GPU_VERTEX_SHADER, u_wTint, isOrange ? 1.0f : 0.18f, isOrange ? 0.56f : 0.78f, isOrange ? 0.10f : 1.0f, 1.0f);
            C3D_Mtx m, mv;
            Mtx_Identity(&m);
            Mtx_Translate(&m, tip.x, tip.y, tip.z, true);
            Mtx_Scale(&m, 0.55f * fls, 0.55f * fls, 0.55f * fls);
            Mtx_Multiply(&mv, view, &m);
            C3D_FVUnifMtx4x4(GPU_VERTEX_SHADER, u_wMV, &mv);
            C3D_DrawArrays(GPU_TRIANGLES, 0, 24);
        }
        for (int i = 0; i < MAX_ENERGYBALLS; i++) {
            if (!g_balls[i].active) continue;
            if (g_balls[i].isInfinite) C3D_FVUnifSet(GPU_VERTEX_SHADER, u_wTint, 0.18f, 1.0f, 0.35f, 1.0f);
            else                       C3D_FVUnifSet(GPU_VERTEX_SHADER, u_wTint, 1.0f, 0.85f, 0.25f, 1.0f);
            C3D_Mtx m, mv;
            Mtx_Identity(&m);
            Mtx_Translate(&m, g_balls[i].pos.x, g_balls[i].pos.y, g_balls[i].pos.z, true);
            Mtx_Multiply(&mv, view, &m);
            C3D_FVUnifMtx4x4(GPU_VERTEX_SHADER, u_wMV, &mv);
            C3D_DrawArrays(GPU_TRIANGLES, 0, 24);
        }
        C3D_FVUnifSet(GPU_VERTEX_SHADER, u_wTint, 1.0f, 0.28f, 0.08f, 1.0f);
        for (int i = 0; i < MAX_ROCKETS; i++) {
            if (!g_rockets[i].active) continue;
            C3D_Mtx m, mv;
            Mtx_Identity(&m);
            Mtx_Translate(&m, g_rockets[i].pos.x, g_rockets[i].pos.y, g_rockets[i].pos.z, true);
            Mtx_Scale(&m, 1.35f, 1.35f, 1.35f);
            Mtx_Multiply(&mv, view, &m);
            C3D_FVUnifMtx4x4(GPU_VERTEX_SHADER, u_wMV, &mv);
            C3D_DrawArrays(GPU_TRIANGLES, 0, 24);
        }
        // Distinct armored rocket launcher pod + glowing red eye on every Rocket Turret!
        if (g_turretCount > 0) for (int i = 0; i < g_entCount; i++) {
            const Entity* e = &g_ents[i];
            if (!e->used || e->isTemplate || !e->visible) continue;
            if (e->kind == ENT_ROCKET_TURRET) {
                Vec3 fwdR;
                angles_to_basis(0.0f, e->angles.y, 0.0f, &fwdR, NULL, NULL);
                Vec3 head = v3_add(e->origin, v3(0.0f, 0.0f, 34.0f));
                C3D_Mtx m, mv;
                // Armored dark-steel launcher housing
                C3D_FVUnifSet(GPU_VERTEX_SHADER, u_wTint, 0.20f, 0.22f, 0.26f, 1.0f);
                Mtx_Identity(&m);
                Mtx_Translate(&m, head.x, head.y, head.z, true);
                Mtx_Scale(&m, 1.85f, 1.85f, 1.45f);
                Mtx_Multiply(&mv, view, &m);
                C3D_FVUnifMtx4x4(GPU_VERTEX_SHADER, u_wMV, &mv);
                C3D_DrawArrays(GPU_TRIANGLES, 0, 24);
                // Glowing red-orange rocket launcher barrel / eye facing the player
                Vec3 barrel = v3_add(head, v3_mul(fwdR, 18.0f));
                float pulse = (e->enabled && e->timer < 0.7f) ? 1.0f : (e->enabled ? 0.85f : 0.35f);
                C3D_FVUnifSet(GPU_VERTEX_SHADER, u_wTint, pulse, 0.16f * pulse, 0.06f * pulse, 1.0f);
                Mtx_Identity(&m);
                Mtx_Translate(&m, barrel.x, barrel.y, barrel.z, true);
                Mtx_Scale(&m, 0.95f, 0.95f, 0.95f);
                Mtx_Multiply(&mv, view, &m);
                C3D_FVUnifMtx4x4(GPU_VERTEX_SHADER, u_wMV, &mv);
                C3D_DrawArrays(GPU_TRIANGLES, 0, 24);
            } else if (e->kind == ENT_TURRET && (e->turretState == 2 || e->turretState == 6) && e->turretPose == 3) {
                Vec3 tFwd, tRight;
                angles_to_basis(0.0f, e->angles.y, 0.0f, &tFwd, &tRight, NULL);
                Vec3 base = v3_add(v3_add(e->origin, v3(0.0f, 0.0f, 34.0f)), v3_mul(tFwd, 14.0f));
                C3D_FVUnifSet(GPU_VERTEX_SHADER, u_wTint, 1.0f, 0.82f, 0.24f, 1.0f);
                for (int side = -1; side <= 1; side += 2) {
                    Vec3 tip = v3_add(base, v3_mul(tRight, (float)side * 11.0f));
                    C3D_Mtx m, mv;
                    Mtx_Identity(&m);
                    Mtx_Translate(&m, tip.x, tip.y, tip.z, true);
                    Mtx_Scale(&m, 0.42f, 0.42f, 0.42f);
                    Mtx_Multiply(&mv, view, &m);
                    C3D_FVUnifMtx4x4(GPU_VERTEX_SHADER, u_wMV, &mv);
                    C3D_DrawArrays(GPU_TRIANGLES, 0, 24);
                }
            }
        }

        // Visible 3D Incinerator Flames (Chamber 19 fire pit & GLaDOS incinerator pit)
        if (drawCh19Fire || drawGlaFire) {
                C3D_DepthTest(true, GPU_GEQUAL, GPU_WRITE_COLOR);
                C3D_AlphaBlend(GPU_BLEND_ADD, GPU_BLEND_ADD, GPU_SRC_ALPHA, GPU_ONE, GPU_SRC_ALPHA, GPU_ONE);
                C3D_CullFace(GPU_CULL_NONE);
                float t = g_playTimeSec;
                int count = drawCh19Fire ? 14 : 6;
                Vec3 pit = drawCh19Fire ? v3(-1728.0f, 448.0f, -320.0f) : v3(9856.0f, 1344.0f, 305.0f);
                float spread = drawCh19Fire ? 120.0f : 44.0f;
                for (int k = 0; k < count; k++) {
                    float ph = fmodf(t * (1.7f + (float)(k % 4) * 0.4f) + (float)k * 0.41f, 1.0f);
                    float fx = pit.x + sinf((float)k * 2.399f + t * 0.9f) * spread * (0.35f + 0.65f * (float)((k % 3) + 1) / 3.0f);
                    float fy = pit.y + cosf((float)k * 2.399f + t * 0.7f) * spread * (0.35f + 0.65f * (float)(((k + 1) % 3) + 1) / 3.0f);
                    float fz = pit.z - 5.0f + ph * 75.0f;
                    float sc = (drawCh19Fire ? 2.4f : 1.5f) * (1.0f - ph * 0.55f) * (0.85f + 0.25f * sinf(t * 14.0f + (float)k));
                    bool inner = ((k & 1) == 0);
                    C3D_FVUnifSet(GPU_VERTEX_SHADER, u_wTint, 1.0f, inner ? 0.78f : 0.34f, inner ? 0.16f : 0.04f, 0.85f * (1.0f - ph * 0.65f));
                    C3D_Mtx m, mv;
                    Mtx_Identity(&m);
                    Mtx_Translate(&m, fx, fy, fz, true);
                    Mtx_Scale(&m, sc, sc, sc * 1.65f);
                    Mtx_Multiply(&mv, view, &m);
                    C3D_FVUnifMtx4x4(GPU_VERTEX_SHADER, u_wMV, &mv);
                    C3D_DrawArrays(GPU_TRIANGLES, 0, 24);
                }
                C3D_AlphaBlend(GPU_BLEND_ADD, GPU_BLEND_ADD, GPU_ONE, GPU_ZERO, GPU_ONE, GPU_ZERO);
                C3D_DepthTest(true, GPU_GEQUAL, GPU_WRITE_ALL);
                C3D_CullFace(GPU_CULL_BACK_CCW);
        }

        // Translucent 3D Neurotoxin Gas clouds billowing through GLaDOS's chamber!
        if (drawTranslucent && g_neurotoxinActive && g_endingPhase == END_NONE) {
            float prog = clampf(1.0f - (g_neurotoxinTimer / (g_neurotoxinMaxTime > 1.0f ? g_neurotoxinMaxTime : 360.0f)), 0.0f, 1.0f);
            float alpha = 0.22f + prog * 0.28f;
            C3D_DepthTest(true, GPU_GEQUAL, GPU_WRITE_COLOR);
            C3D_AlphaBlend(GPU_BLEND_ADD, GPU_BLEND_ADD, GPU_SRC_ALPHA, GPU_ONE_MINUS_SRC_ALPHA, GPU_SRC_ALPHA, GPU_ONE_MINUS_SRC_ALPHA);
            C3D_CullFace(GPU_CULL_NONE);
            C3D_FVUnifSet(GPU_VERTEX_SHADER, u_wTint, 0.32f, 0.88f, 0.16f, alpha);
            for (int g = 0; g < 12; g++) {
                float ang = (float)g * (6.2831853f / 12.0f) + g_playTimeSec * 0.22f;
                float rad = 180.0f + (float)(g % 3) * 165.0f;
                float gx = 9360.0f + cosf(ang) * rad;
                float gy = 1216.0f + sinf(ang) * rad;
                float gz = 460.0f + fmodf((float)g * 53.0f + g_playTimeSec * 28.0f, 320.0f);
                float sc = 5.5f + prog * 4.5f + sinf(g_playTimeSec * 1.4f + (float)g) * 1.2f;
                C3D_Mtx m, mv;
                Mtx_Identity(&m);
                Mtx_Translate(&m, gx, gy, gz, true);
                Mtx_Scale(&m, sc, sc, sc * 0.65f);
                Mtx_Multiply(&mv, view, &m);
                C3D_FVUnifMtx4x4(GPU_VERTEX_SHADER, u_wMV, &mv);
                C3D_DrawArrays(GPU_TRIANGLES, 0, 24);
            }
            C3D_AlphaBlend(GPU_BLEND_ADD, GPU_BLEND_ADD, GPU_ONE, GPU_ZERO, GPU_ONE, GPU_ZERO);
            C3D_DepthTest(true, GPU_GEQUAL, GPU_WRITE_ALL);
            C3D_CullFace(GPU_CULL_BACK_CCW);
        }

        // GLaDOS Destruction Explosions & Ceiling Portal Vortex
        if (g_endingPhase == END_GLADOS_DESTROY) {
            float t = g_endingTimer;
            C3D_DepthTest(true, GPU_GEQUAL, GPU_WRITE_COLOR);
            C3D_AlphaBlend(GPU_BLEND_ADD, GPU_BLEND_ADD, GPU_SRC_ALPHA, GPU_ONE, GPU_SRC_ALPHA, GPU_ONE);
            C3D_CullFace(GPU_CULL_NONE);
            // Rapid fireballs & electrical sparks bursting across GLaDOS's dismantling chassis
            for (int k = 0; k < 10; k++) {
                float phase = fmodf(t * (1.8f + (float)(k % 4) * 0.55f) + (float)k * 0.67f, 1.0f);
                float burst = 1.0f - phase;
                float ang = (float)k * 2.13f + t * 1.7f;
                float rad = 35.0f + phase * 145.0f;
                float ex = 9360.0f + cosf(ang) * rad;
                float ey = 1216.0f + sinf(ang) * rad;
                float ez = 620.0f + (float)(k % 5) * 58.0f + ((t > 6.5f) ? (t - 6.5f) * 45.0f : 0.0f);
                float sc = (2.2f + phase * 5.8f) * (0.6f + 0.4f * burst);
                bool hot = ((k & 1) == 0);
                C3D_FVUnifSet(GPU_VERTEX_SHADER, u_wTint, 1.0f, hot ? (0.72f * burst + 0.22f) : 0.90f, hot ? 0.12f : 0.98f, burst * 0.95f);
                C3D_Mtx m, mv;
                Mtx_Identity(&m);
                Mtx_Translate(&m, ex, ey, ez, true);
                Mtx_Scale(&m, sc, sc, sc);
                Mtx_Multiply(&mv, view, &m);
                C3D_FVUnifMtx4x4(GPU_VERTEX_SHADER, u_wMV, &mv);
                C3D_DrawArrays(GPU_TRIANGLES, 0, 24);
            }
            // Swirling cyan-white ceiling portal vortex pulling GLaDOS upward
            if (t > 5.0f) {
                float vGrow = clampf((t - 5.0f) / 4.5f, 0.0f, 1.0f);
                C3D_FVUnifSet(GPU_VERTEX_SHADER, u_wTint, 0.55f + 0.45f * vGrow, 0.88f, 1.0f, 0.85f * vGrow);
                C3D_Mtx m, mv;
                Mtx_Identity(&m);
                Mtx_Translate(&m, 9360.0f, 1216.0f, 995.0f, true);
                Mtx_Scale(&m, 14.0f * vGrow, 14.0f * vGrow, 3.0f * vGrow);
                Mtx_Multiply(&mv, view, &m);
                C3D_FVUnifMtx4x4(GPU_VERTEX_SHADER, u_wMV, &mv);
                C3D_DrawArrays(GPU_TRIANGLES, 0, 24);
            }
            C3D_AlphaBlend(GPU_BLEND_ADD, GPU_BLEND_ADD, GPU_ONE, GPU_ZERO, GPU_ONE, GPU_ZERO);
            C3D_DepthTest(true, GPU_GEQUAL, GPU_WRITE_ALL);
            C3D_CullFace(GPU_CULL_BACK_CCW);
        }

        // Parking Lot falling burning GLaDOS debris
        if (g_endingPhase == END_PARKING_LOT) {
            float t = g_endingTimer;
            for (int k = 0; k < 6; k++) {
                float ft = fmodf(t * 0.42f + (float)k * 0.37f, 1.8f);
                float dx = 120.0f - (float)k * 55.0f + sinf((float)k * 3.1f) * 90.0f;
                float dy = -260.0f - (float)(k % 3) * 140.0f;
                float dz = 460.0f - ft * 240.0f;
                if (dz < 16.0f) dz = 16.0f;
                C3D_FVUnifSet(GPU_VERTEX_SHADER, u_wTint, 1.0f, 0.48f, 0.12f, 1.0f);
                C3D_Mtx m, mv;
                Mtx_Identity(&m);
                Mtx_Translate(&m, dx, dy, dz, true);
                Mtx_Scale(&m, 1.6f, 1.2f, 1.6f);
                Mtx_Multiply(&mv, view, &m);
                C3D_FVUnifMtx4x4(GPU_VERTEX_SHADER, u_wMV, &mv);
                C3D_DrawArrays(GPU_TRIANGLES, 0, 24);
            }
        }

        // Cake Room flickering candle flame, awakening shelf personality cores, & descending claw!
        if (g_endingPhase == END_CAKE_ROOM && g_endingTimer < 19.5f) {
            float t = g_endingTimer;
            // Sequentially light up personality core eyes along the dark shelves around the cake vault (escape_02.bsp coords)
            if (t >= 10.5f) {
                static const float s_shelfCores[][6] = {
                    { -1067, -3478, -7151, 1.0f, 0.82f, 0.15f },
                    {  -981, -3477, -7151, 0.25f, 0.85f, 1.0f },
                    {  -938, -3477, -7151, 1.0f, 0.45f, 0.12f },
                    {  -892, -3477, -7151, 1.0f, 0.20f, 0.15f },
                    {  -772, -3477, -7151, 0.95f, 0.88f, 0.20f },
                    {  -669, -3477, -7151, 0.20f, 0.80f, 1.0f },
                    {  -617, -3477, -7151, 1.0f, 0.50f, 0.10f },
                    {  -467, -3477, -7151, 1.0f, 0.22f, 0.18f },
                    {  -981, -3477, -7247, 0.28f, 0.82f, 1.0f },
                    {  -860, -3477, -7247, 1.0f, 0.78f, 0.18f },
                    {  -740, -3477, -7247, 1.0f, 0.18f, 0.18f },
                    {  -653, -3477, -7247, 0.25f, 0.88f, 1.0f },
                    {  -540, -3477, -7247, 1.0f, 0.55f, 0.15f },
                    {  -922, -3477, -7293, 1.0f, 0.82f, 0.15f },
                    {  -802, -3477, -7293, 0.30f, 0.85f, 1.0f },
                    {  -669, -3477, -7293, 1.0f, 0.25f, 0.15f },
                    {  -619, -3477, -7389, 1.0f, 0.75f, 0.15f },
                    {  -540, -3477, -7389, 0.22f, 0.82f, 1.0f },
                };
                int nEyes = (int)(sizeof(s_shelfCores) / sizeof(s_shelfCores[0]));
                C3D_DepthTest(true, GPU_GEQUAL, GPU_WRITE_COLOR);
                C3D_AlphaBlend(GPU_BLEND_ADD, GPU_BLEND_ADD, GPU_SRC_ALPHA, GPU_ONE, GPU_SRC_ALPHA, GPU_ONE);
                for (int ci = 0; ci < nEyes; ci++) {
                    float appearAt = 10.5f + (float)ci * 0.32f;
                    if (t < appearAt) continue;
                    float pulse = 0.78f + 0.22f * sinf(t * 5.0f + (float)ci * 1.7f);
                    C3D_FVUnifSet(GPU_VERTEX_SHADER, u_wTint, s_shelfCores[ci][3], s_shelfCores[ci][4], s_shelfCores[ci][5], 0.92f * pulse);
                    C3D_Mtx m, mv;
                    Mtx_Identity(&m);
                    Mtx_Translate(&m, s_shelfCores[ci][0], s_shelfCores[ci][1] + 8.0f, s_shelfCores[ci][2], true);
                    Mtx_Scale(&m, 0.55f, 0.55f, 0.55f);
                    Mtx_Multiply(&mv, view, &m);
                    C3D_FVUnifMtx4x4(GPU_VERTEX_SHADER, u_wMV, &mv);
                    C3D_DrawArrays(GPU_TRIANGLES, 0, 24);
                }
                C3D_AlphaBlend(GPU_BLEND_ADD, GPU_BLEND_ADD, GPU_ONE, GPU_ZERO, GPU_ONE, GPU_ZERO);
                C3D_DepthTest(true, GPU_GEQUAL, GPU_WRITE_ALL);
            }
            // Mechanical claw pincher swooping down to extinguish the candle
            if (t >= 17.0f) {
                float u = clampf((t - 17.0f) / 2.3f, 0.0f, 1.0f);
                float cz = -7320.0f - u * 56.0f;
                C3D_FVUnifSet(GPU_VERTEX_SHADER, u_wTint, 0.14f, 0.15f, 0.17f, 1.0f);
                C3D_Mtx m, mv;
                Mtx_Identity(&m);
                Mtx_Translate(&m, -768.0f, -2949.0f, cz, true);
                Mtx_Scale(&m, 0.65f, 0.65f, 1.25f);
                Mtx_Multiply(&mv, view, &m);
                C3D_FVUnifMtx4x4(GPU_VERTEX_SHADER, u_wMV, &mv);
                C3D_DrawArrays(GPU_TRIANGLES, 0, 24);
            }
            // Candle flame on top of cake.mdl (-768, -2949, -7394)
            float flk = 0.85f + 0.20f * sinf(t * 24.0f);
            C3D_DepthTest(true, GPU_GEQUAL, GPU_WRITE_COLOR);
            C3D_AlphaBlend(GPU_BLEND_ADD, GPU_BLEND_ADD, GPU_SRC_ALPHA, GPU_ONE, GPU_SRC_ALPHA, GPU_ONE);
            C3D_FVUnifSet(GPU_VERTEX_SHADER, u_wTint, 1.0f, 0.78f, 0.22f, 0.95f);
            C3D_Mtx m, mv;
            Mtx_Identity(&m);
            Mtx_Translate(&m, -768.0f, -2949.0f, -7381.0f, true);
            Mtx_Scale(&m, 0.22f * flk, 0.22f * flk, 0.48f * flk);
            Mtx_Multiply(&mv, view, &m);
            C3D_FVUnifMtx4x4(GPU_VERTEX_SHADER, u_wMV, &mv);
            C3D_DrawArrays(GPU_TRIANGLES, 0, 24);
            C3D_AlphaBlend(GPU_BLEND_ADD, GPU_BLEND_ADD, GPU_ONE, GPU_ZERO, GPU_ONE, GPU_ZERO);
            C3D_DepthTest(true, GPU_GEQUAL, GPU_WRITE_ALL);
        }
    }

    // 4b. Escape 02: Thin flat translucent blue glass walkway (reusing Valve's glados_stairs_glass texture!) to last core
    if (drawTranslucent && strncmp(g_map.name, "escape_02", 9) == 0 && g_endingPhase < END_PARKING_LOT &&
        v3_len2(v3_sub(s_frameEye, v3(9100.0f, 960.0f, 720.0f))) < 1800.0f * 1800.0f) {
        static P3Tex* s_gladosGlassTex = NULL;
        static bool s_triedGladosGlass = false;
        if (!s_triedGladosGlass) {
            s_triedGladosGlass = true;
            s_gladosGlassTex = tex_load("models/props/glados_stairs_glass");
            if (s_gladosGlassTex) s_gladosGlassTex->pinned = true;
        }
        static const float s_coreWalk[][6] = {
            { 9218,  903,  716,  9240, 1100,  724 },
            { 8960,  903,  716,  9240,  925,  724 },
        };
        C3D_BindProgram(&s_worldProg);
        C3D_SetAttrInfo(&s_worldAttr);
        setup_tev_world(false);
        C3D_BufInfo gbuf;
        BufInfo_Init(&gbuf);
        BufInfo_Add(&gbuf, s_fizzVerts, sizeof(P3WorldVert), 3, 0x210);
        C3D_SetBufInfo(&gbuf);
        C3D_TexBind(0, (s_gladosGlassTex && s_gladosGlassTex->loaded) ? &s_gladosGlassTex->tex : tex_white());
        C3D_DepthTest(true, GPU_GEQUAL, GPU_WRITE_COLOR);
        C3D_AlphaBlend(GPU_BLEND_ADD, GPU_BLEND_ADD, GPU_SRC_ALPHA, GPU_ONE_MINUS_SRC_ALPHA, GPU_SRC_ALPHA, GPU_ONE_MINUS_SRC_ALPHA);
        C3D_CullFace(GPU_CULL_NONE);
        C3D_FVUnifMtx4x4(GPU_VERTEX_SHADER, u_wProj, proj);
        C3D_FVUnifSet(GPU_VERTEX_SHADER, u_wTint, 0.55f, 0.85f, 1.0f, 0.55f);
        for (int bi = 0; bi < 2; bi++) {
            float cx = 0.5f * (s_coreWalk[bi][0] + s_coreWalk[bi][3]);
            float cy = 0.5f * (s_coreWalk[bi][1] + s_coreWalk[bi][4]);
            float cz = 0.5f * (s_coreWalk[bi][2] + s_coreWalk[bi][5]);
            float hx = 0.5f * (s_coreWalk[bi][3] - s_coreWalk[bi][0]);
            float hy = 0.5f * (s_coreWalk[bi][4] - s_coreWalk[bi][1]);
            float hz = 0.5f * (s_coreWalk[bi][5] - s_coreWalk[bi][2]);
            C3D_Mtx m, mv;
            Mtx_Identity(&m);
            Mtx_Translate(&m, cx, cy, cz, true);
            Mtx_Scale(&m, hx, hy, hz);
            Mtx_Multiply(&mv, view, &m);
            C3D_FVUnifMtx4x4(GPU_VERTEX_SHADER, u_wMV, &mv);
            C3D_DrawArrays(GPU_TRIANGLES, 0, 36);
            g_statDrawCalls++;
            g_statTris += 12;
        }
        C3D_AlphaBlend(GPU_BLEND_ADD, GPU_BLEND_ADD, GPU_ONE, GPU_ZERO, GPU_ONE, GPU_ZERO);
        C3D_DepthTest(true, GPU_GEQUAL, GPU_WRITE_ALL);
        C3D_CullFace(GPU_CULL_BACK_CCW);
    }

    // 5. Pre-culled Stained-Glass Emancipation Grills
    if (drawTranslucent && vis->numFizz > 0) {
        C3D_BindProgram(&s_worldProg);
        C3D_SetAttrInfo(&s_worldAttr);
        setup_tev_world(false);
        C3D_BufInfo fbuf;
        BufInfo_Init(&fbuf);
        BufInfo_Add(&fbuf, s_fizzVerts, sizeof(P3WorldVert), 3, 0x210);
        C3D_SetBufInfo(&fbuf);
        C3D_TexBind(0, tex_fizzler());
        C3D_DepthTest(true, GPU_GEQUAL, GPU_WRITE_COLOR);
        C3D_AlphaBlend(GPU_BLEND_ADD, GPU_BLEND_ADD, GPU_SRC_ALPHA, GPU_ONE_MINUS_SRC_ALPHA, GPU_SRC_ALPHA, GPU_ONE_MINUS_SRC_ALPHA);
        C3D_CullFace(GPU_CULL_NONE);
        C3D_FVUnifMtx4x4(GPU_VERTEX_SHADER, u_wProj, proj);
        C3D_FVUnifSet(GPU_VERTEX_SHADER, u_wTint, 0.65f, 0.90f, 1.0f, 0.78f);

        for (int i = 0; i < vis->numFizz; i++) {
            C3D_FVUnifMtx4x4(GPU_VERTEX_SHADER, u_wMV, &vis->fizz[i].mv);
            C3D_DrawArrays(GPU_TRIANGLES, 0, 36);
            g_statDrawCalls++;
            g_statTris += 12;
        }
        C3D_AlphaBlend(GPU_BLEND_ADD, GPU_BLEND_ADD, GPU_ONE, GPU_ZERO, GPU_ONE, GPU_ZERO);
        C3D_DepthTest(true, GPU_GEQUAL, GPU_WRITE_ALL);
        C3D_CullFace(GPU_CULL_BACK_CCW);
    }

    // 6. Active Orange Dotted Indicator Overlays (pre-flushed ONCE per frame in render_begin_frame!)
    if (drawTranslucent && s_ovUsedCount > 0 && s_ovVerts[0]) {
        C3D_BindProgram(&s_worldProg);
        C3D_SetAttrInfo(&s_worldAttr);
        setup_tev_world(false);
        C3D_FVUnifMtx4x4(GPU_VERTEX_SHADER, u_wProj, proj);
        C3D_FVUnifMtx4x4(GPU_VERTEX_SHADER, u_wMV, view);
        C3D_FVUnifSet(GPU_VERTEX_SHADER, u_wTint, 1.0f, 1.0f, 1.0f, 1.0f);
        C3D_DepthTest(true, GPU_GEQUAL, GPU_WRITE_COLOR);
        C3D_AlphaBlend(GPU_BLEND_ADD, GPU_BLEND_ADD, GPU_SRC_ALPHA, GPU_ONE_MINUS_SRC_ALPHA, GPU_SRC_ALPHA, GPU_ONE_MINUS_SRC_ALPHA);
        C3D_CullFace(GPU_CULL_NONE);

        C3D_BufInfo obuf;
        BufInfo_Init(&obuf);
        BufInfo_Add(&obuf, s_ovVerts[s_ovBufIdx], sizeof(P3WorldVert), 3, 0x210);
        C3D_SetBufInfo(&obuf);
        C3D_Tex* lastOv = NULL;
        for (int q = 0; q < s_ovUsedCount; q++) {
            if (s_ovTex[q] != lastOv) { lastOv = s_ovTex[q]; C3D_TexBind(0, lastOv); }
            C3D_DrawArrays(GPU_TRIANGLES, s_ovStart[q], 6);
            g_statDrawCalls++;
            g_statTris += 2;
        }
        C3D_AlphaBlend(GPU_BLEND_ADD, GPU_BLEND_ADD, GPU_ONE, GPU_ZERO, GPU_ONE, GPU_ZERO);
        C3D_DepthTest(true, GPU_GEQUAL, GPU_WRITE_ALL);
        C3D_CullFace(GPU_CULL_BACK_CCW);
    }

    // 6b. Overhead 3D Neurotoxin Countdown Screens (display_gas_timer in GLaDOS boss fight!)
    if (drawTranslucent && g_neurotoxinActive && s_gasBgCount > 0 && s_gasBgVerts[0] && s_gasTxtVerts[0]) {
        C3D_BindProgram(&s_worldProg);
        C3D_SetAttrInfo(&s_worldAttr);
        setup_tev_world(false);
        C3D_FVUnifMtx4x4(GPU_VERTEX_SHADER, u_wProj, proj);
        C3D_FVUnifMtx4x4(GPU_VERTEX_SHADER, u_wMV, view);
        C3D_DepthTest(true, GPU_GEQUAL, GPU_WRITE_COLOR);
        C3D_AlphaBlend(GPU_BLEND_ADD, GPU_BLEND_ADD, GPU_SRC_ALPHA, GPU_ONE_MINUS_SRC_ALPHA, GPU_SRC_ALPHA, GPU_ONE_MINUS_SRC_ALPHA);
        C3D_CullFace(GPU_CULL_NONE);

        C3D_BufInfo gbuf;
        BufInfo_Init(&gbuf);
        BufInfo_Add(&gbuf, s_gasBgVerts[s_ovBufIdx], sizeof(P3WorldVert), 3, 0x210);
        C3D_SetBufInfo(&gbuf);
        C3D_TexBind(0, tex_white());
        C3D_FVUnifSet(GPU_VERTEX_SHADER, u_wTint, 0.06f, 0.08f, 0.05f, 0.92f);
        C3D_DrawArrays(GPU_TRIANGLES, 0, s_gasBgCount);

        if (s_gasTxtCount > 0) {
            BufInfo_Init(&gbuf);
            BufInfo_Add(&gbuf, s_gasTxtVerts[s_ovBufIdx], sizeof(P3WorldVert), 3, 0x210);
            C3D_SetBufInfo(&gbuf);
            C3D_TexBind(0, tex_font());
            C3D_FVUnifSet(GPU_VERTEX_SHADER, u_wTint, 1.0f, 0.42f, 0.08f, 1.0f);
            C3D_DrawArrays(GPU_TRIANGLES, 0, s_gasTxtCount);
        }
        C3D_AlphaBlend(GPU_BLEND_ADD, GPU_BLEND_ADD, GPU_ONE, GPU_ZERO, GPU_ONE, GPU_ZERO);
        C3D_DepthTest(true, GPU_GEQUAL, GPU_WRITE_ALL);
        C3D_CullFace(GPU_CULL_BACK_CCW);
    }

    // 7. Glowing Red Sentry Turret Laser Sights (pre-flushed ONCE per frame!)
    if (drawTranslucent && s_laserVertCount > 0 && s_laserVerts[0]) {
        C3D_BindProgram(&s_worldProg);
        C3D_SetAttrInfo(&s_worldAttr);
        setup_tev_world(false);
        C3D_FVUnifMtx4x4(GPU_VERTEX_SHADER, u_wProj, proj);
        C3D_FVUnifMtx4x4(GPU_VERTEX_SHADER, u_wMV, view);
        C3D_FVUnifSet(GPU_VERTEX_SHADER, u_wTint, 1.0f, 0.08f, 0.06f, 0.82f);
        C3D_DepthTest(true, GPU_GEQUAL, GPU_WRITE_COLOR);
        C3D_AlphaBlend(GPU_BLEND_ADD, GPU_BLEND_ADD, GPU_SRC_ALPHA, GPU_ONE, GPU_SRC_ALPHA, GPU_ONE);
        C3D_CullFace(GPU_CULL_NONE);

        C3D_BufInfo lbuf;
        BufInfo_Init(&lbuf);
        BufInfo_Add(&lbuf, s_laserVerts[s_laserBufIdx], sizeof(P3WorldVert), 3, 0x210);
        C3D_SetBufInfo(&lbuf);
        C3D_TexBind(0, tex_white());
        C3D_DrawArrays(GPU_TRIANGLES, 0, s_laserVertCount);
        g_statDrawCalls++;
        g_statTris += s_laserVertCount / 3;

        C3D_AlphaBlend(GPU_BLEND_ADD, GPU_BLEND_ADD, GPU_ONE, GPU_ZERO, GPU_ONE, GPU_ZERO);
        C3D_DepthTest(true, GPU_GEQUAL, GPU_WRITE_ALL);
        C3D_CullFace(GPU_CULL_BACK_CCW);
    }
}

static void draw_portal_quads(const Portal* p, const C3D_Mtx* proj, const C3D_Mtx* view, bool isDisk, float r, float g, float b, float a) {
    float sc = p->openAnim;
    C3D_Mtx pm, mv;
    portal_basis_mtx(p, PORTAL_HALF_W * sc, PORTAL_HALF_H * sc, &pm);
    Mtx_Multiply(&mv, view, &pm);

    C3D_BindProgram(&s_worldProg);
    C3D_SetAttrInfo(&s_worldAttr);
    setup_tev_world(false);
    C3D_FVUnifMtx4x4(GPU_VERTEX_SHADER, u_wProj, proj);
    C3D_FVUnifMtx4x4(GPU_VERTEX_SHADER, u_wMV, &mv);
    C3D_FVUnifSet(GPU_VERTEX_SHADER, u_wTint, r, g, b, a);

    C3D_BufInfo buf;
    BufInfo_Init(&buf);
    if (isDisk) {
        BufInfo_Add(&buf, s_portalDiskVerts, sizeof(PortalVert), 3, 0x210);
        C3D_SetBufInfo(&buf);
        C3D_TexBind(0, tex_white());
        C3D_DrawArrays(GPU_TRIANGLES, 0, PORTAL_SEGS * 3);
    } else {
        BufInfo_Add(&buf, s_portalRimVerts, sizeof(PortalVert), 3, 0x210);
        C3D_SetBufInfo(&buf);
        C3D_TexBind(0, tex_portal_ring());
        C3D_DrawArrays(GPU_TRIANGLES, 0, 6);
    }
}

static void draw_portal_rims(const C3D_Mtx* proj, const C3D_Mtx* view, bool fillClosed, int skipIdx) {
    for (int i = 0; i < 2; i++) {
        if (i == skipIdx) continue;
        const Portal* p = &g_portals[i];
        if (!p->active) continue;
        float r = (i == 0) ? 0.12f : 1.0f;
        float g = (i == 0) ? 0.58f : 0.48f;
        float b = (i == 0) ? 1.00f : 0.08f;

        C3D_CullFace(GPU_CULL_BACK_CCW);
        if (fillClosed) {
            C3D_DepthTest(true, GPU_GEQUAL, GPU_WRITE_ALL);
            C3D_AlphaBlend(GPU_BLEND_ADD, GPU_BLEND_ADD, GPU_ONE, GPU_ZERO, GPU_ONE, GPU_ZERO);
            draw_portal_quads(p, proj, view, true, r * 0.45f, g * 0.45f, b * 0.45f, 1.0f);
        }

        C3D_DepthTest(true, GPU_GEQUAL, GPU_WRITE_COLOR);
        C3D_AlphaBlend(GPU_BLEND_ADD, GPU_BLEND_ADD, GPU_SRC_ALPHA, GPU_ONE_MINUS_SRC_ALPHA, GPU_SRC_ALPHA, GPU_ONE_MINUS_SRC_ALPHA);
        draw_portal_quads(p, proj, view, false, r, g, b, 1.0f);
    }
    C3D_AlphaBlend(GPU_BLEND_ADD, GPU_BLEND_ADD, GPU_ONE, GPU_ZERO, GPU_ONE, GPU_ZERO);
    C3D_DepthTest(true, GPU_GEQUAL, GPU_WRITE_ALL);
}

static void draw_portal_viewmodel(float fovY, float iod, float timeSec) {
    if (!g_player.hasPortalGun || g_player.dead || g_wakeupTimer > 0.0f) return;
    if (!s_viewModel || !s_viewModel->loaded || !strstr(s_viewModel->name, "portalgun")) {
        s_viewModel = model_load("models/weapons/w_portalgun.mdl");
        if (!s_viewModel) s_viewModel = model_load("models/weapons/v_portalgun.mdl");
        if (s_viewModel) {
            s_viewModel->pinned = true;
            for (int i = 0; i < s_viewModel->numMats; i++) {
                if (s_viewModel->mats[i].tex) s_viewModel->mats[i].tex->pinned = true;
            }
        }
    }
    if (!s_viewModel) return;

    float bobX = sinf(g_player.gunBob) * 0.30f;
    float bobY = fabsf(cosf(g_player.gunBob)) * 0.25f;
    float recoil = g_player.gunRecoil * 2.2f;
    (void)timeSec;

    // Dedicated viewmodel stereo projection with convergence plane RIGHT AT the gun (~13.5 units)
    // and subtle comfortable IOD so the Portal Gun stays 100% fused (never splits into double vision!) in 3D mode!
    C3D_Mtx vmProj;
    Mtx_PerspStereoTilt(&vmProj, fovY, C3D_AspectRatioTop, 2.0f, 120.0f, iod * 0.12f, 13.5f, false);

    Vec3 mc = v3_mul(v3_add(s_viewModel->mn, s_viewModel->mx), 0.5f);
    float s = 0.54f;
    C3D_Mtx mv;
    Mtx_Zeros(&mv);
    if (strstr(s_viewModel->name, "w_portalgun")) {
        mv.r[0].x =  s;  mv.r[0].w =  4.6f + bobX - mc.x * s;
        mv.r[1].y =  s;  mv.r[1].w = -4.4f - bobY + recoil * 0.22f - mc.y * s;
        mv.r[2].z =  s;  mv.r[2].w = -9.2f + recoil - mc.z * s;
    } else {
        mv.r[0].y = -s;  mv.r[0].w =  4.4f + bobX + mc.y * s;
        mv.r[1].z =  s;  mv.r[1].w = -4.4f - bobY + recoil * 0.18f - mc.z * s;
        mv.r[2].x = -s;  mv.r[2].w = -8.8f + recoil + mc.x * s;
    }
    mv.r[3].w = 1.0f;

    C3D_DepthTest(true, GPU_GEQUAL, GPU_WRITE_ALL);
    C3D_CullFace(GPU_CULL_BACK_CCW);
    draw_studio_model(s_viewModel, 0, &vmProj, &mv, s_playerAmb, v3(1, 1, 1), true, 0, NULL);
}

// Tighten virtual portal frustum planes to the exact angular aperture of exit portal B!
// Culls 70-85% of chunks & props outside the portal oval on CPU before PICA200 ever sees them!
static bool tighten_portal_frustum(Frustum* vFr, Vec3 vEye, Vec3 vFwd, Vec3 vRight, Vec3 vUp,
                                   const Portal* b, float fovY, float aspect) {
    float tanY = tanf(fovY * 0.5f);
    float tanX = tanY * aspect * 1.15f;
    float minX = 1e9f, maxX = -1e9f, minY = 1e9f, maxY = -1e9f;
    for (int cx = -1; cx <= 1; cx += 2) {
        for (int cy = -1; cy <= 1; cy += 2) {
            Vec3 c = v3_add(b->center, v3_add(v3_mul(b->right, cx * PORTAL_HALF_W * 1.12f),
                                              v3_mul(b->up,    cy * PORTAL_HALF_H * 1.12f)));
            Vec3 rel = v3_sub(c, vEye);
            float dz = v3_dot(rel, vFwd);
            if (dz <= 4.0f) return true; // Camera is right up against the portal — keep full frustum
            float tx = v3_dot(rel, vRight) / dz;
            float ty = v3_dot(rel, vUp)    / dz;
            if (tx < minX) minX = tx;
            if (tx > maxX) maxX = tx;
            if (ty < minY) minY = ty;
            if (ty > maxY) maxY = ty;
        }
    }
    minX -= 0.06f; maxX += 0.06f;
    minY -= 0.06f; maxY += 0.06f;
    if (maxX < -tanX || minX > tanX || maxY < -tanY || minY > tanY) return false; // Completely off-screen!
    if (minX < -tanX) minX = -tanX;
    if (maxX >  tanX) maxX =  tanX;
    if (minY < -tanY) minY = -tanY;
    if (maxY >  tanY) maxY =  tanY;

    Vec3 nl = v3_norm(v3_sub(vRight, v3_mul(vFwd, minX)));
    vFr->p[2].a = nl.x; vFr->p[2].b = nl.y; vFr->p[2].c = nl.z; vFr->p[2].d = -v3_dot(nl, vEye);
    Vec3 nr = v3_norm(v3_sub(v3_mul(vFwd, maxX), vRight));
    vFr->p[3].a = nr.x; vFr->p[3].b = nr.y; vFr->p[3].c = nr.z; vFr->p[3].d = -v3_dot(nr, vEye);
    Vec3 nb = v3_norm(v3_sub(vUp, v3_mul(vFwd, minY)));
    vFr->p[4].a = nb.x; vFr->p[4].b = nb.y; vFr->p[4].c = nb.z; vFr->p[4].d = -v3_dot(nb, vEye);
    Vec3 nt = v3_norm(v3_sub(v3_mul(vFwd, maxY), vUp));
    vFr->p[5].a = nt.x; vFr->p[5].b = nt.y; vFr->p[5].c = nt.z; vFr->p[5].d = -v3_dot(nt, vEye);
    return true;
}

void render_begin_frame(float timeSec, bool stereoOn, bool allowPortalViews) {
    s_frameStereo = stereoOn;
    s_portalVisActive[0] = false;
    s_portalVisActive[1] = false;
    s_ovUsedCount = 0;
    s_laserVertCount = 0;
    s_gasBgCount = 0;
    s_gasTxtCount = 0;
    if (g_inCredits) return;

    Vec3 eye = player_eye_pos();
    float camPitch = g_player.pitch;
    float camYaw = g_player.yaw;
    float camRoll = 0.0f;
    if (g_inTitleScreen) {
        eye = v3_add(g_player.spawnPos, v3(0.0f, 0.0f, 28.0f));
        camYaw = g_player.spawnYaw + sinf(timeSec * 0.28f) * 26.0f;
        camPitch = 4.0f + sinf(timeSec * 0.19f) * 5.0f;
    } else if (g_endingPhase >= END_PARKING_LOT) {
        eye = g_endingCamPos;
        camYaw = g_endingCamYaw;
        camPitch = g_endingCamPitch;
    } else if (g_wakeupTimer > 0.0f) {
        // Chell waking up on the relaxation vault bed (rises from lying down to standing)
        float u = clampf(g_wakeupTimer / 2.4f, 0.0f, 1.0f);
        float ease = u * u * (3.0f - 2.0f * u);
        eye.z -= ease * 22.0f;
        camPitch = -38.0f * ease;
    } else if (g_player.dead) {
        // Original HL2/Portal death: camera falls sideways (roll ~78 deg) onto the floor!
        float u = clampf(1.0f - g_player.deathTimer / 0.75f, 0.0f, 1.0f);
        eye.z -= u * 24.0f;
        camRoll = u * 78.0f;
    } else if (g_screenShake > 0.01f) {
        float sh = g_screenShake;
        eye.x += sinf(timeSec * 47.0f) * 3.8f * sh;
        eye.y += cosf(timeSec * 41.0f) * 3.8f * sh;
        eye.z += sinf(timeSec * 53.0f) * 2.5f * sh;
        camYaw += sinf(timeSec * 39.0f) * 1.8f * sh;
        camPitch += cosf(timeSec * 43.0f) * 1.4f * sh;
    }
    s_frameEye = eye;
    Vec3 fwd, right, up;
    angles_to_basis(camPitch, camYaw, camRoll, &fwd, &right, &up);

    float fovY = C3D_AngleFromDegrees(68.0f);
    float zNear = 4.0f, zFar = stereoOn ? 3200.0f : 4500.0f;
    mtx_view_from_basis(&s_mainView, eye, fwd, right, up);
    Frustum fr;
    frustum_from_basis(&fr, eye, fwd, right, up, fovY, C3D_AspectRatioTop, zNear, zFar);
    int camCluster = map_point_cluster(eye);
    map_leaf_ambient(g_player.pos, s_playerAmb);

    // Build shared main scene visibility + ModelView matrices ONCE for both Left & Right eyes!
    build_vis_scene(&s_mainVis, &s_mainView, &fr, camCluster, eye, false, v3(0,0,0), v3(0,0,1), true, false, stereoOn, -1);

    // Build 3D Neurotoxin Countdown screen geometry (MM:SS) ONCE per frame for both eyes
    if (g_neurotoxinActive && s_gasBgVerts[0] && s_gasTxtVerts[0]) {
        int rem = (int)ceilf(g_neurotoxinTimer);
        if (rem < 0) rem = 0;
        char tbuf[12];
        snprintf(tbuf, sizeof(tbuf), "%02d:%02d", rem / 60, rem % 60);
        P3WorldVert* bg = s_gasBgVerts[s_ovBufIdx ^ 1]; // will be flipped right below by s_ovBufIdx ^= 1
        P3WorldVert* tx = s_gasTxtVerts[s_ovBufIdx ^ 1];
        for (int i = 0; i < g_entCount && s_gasBgCount + 6 <= 32; i++) {
            const Entity* e = &g_ents[i];
            if (!e->used || e->kind != ENT_VGUI_SCREEN) continue;
            Vec3 nf, nr, nu;
            angles_to_basis(e->angles.x, e->angles.y, e->angles.z, &nf, &nr, &nu);
            // In Source vgui_neurotoxin_countdown, origin is the BOTTOM-LEFT corner of the 192x96 display!
            // Viewer's left-to-right across the screen is -nr, so shifting by (-nr)*96 + nu*48 centers it flush
            // inside the physical glados_screenborder_curve.mdl monitor AND un-mirrors the digits!
            Vec3 sr = v3_neg(nr);
            Vec3 ctr = v3_add(e->origin, v3_add(v3_mul(sr, 96.0f), v3_add(v3_mul(nu, 48.0f), v3_mul(nf, 5.0f))));
            float hw = 90.0f, hh = 44.0f;
            Vec3 p0 = v3_add(ctr, v3_add(v3_mul(sr, -hw), v3_mul(nu,  hh)));
            Vec3 p1 = v3_add(ctr, v3_add(v3_mul(sr, -hw), v3_mul(nu, -hh)));
            Vec3 p2 = v3_add(ctr, v3_add(v3_mul(sr,  hw), v3_mul(nu, -hh)));
            Vec3 p3 = v3_add(ctr, v3_add(v3_mul(sr,  hw), v3_mul(nu,  hh)));
            bg[s_gasBgCount++] = (P3WorldVert){ p0.x, p0.y, p0.z, 0, 1, 0.5f, 0.5f };
            bg[s_gasBgCount++] = (P3WorldVert){ p1.x, p1.y, p1.z, 0, 0, 0.5f, 0.5f };
            bg[s_gasBgCount++] = (P3WorldVert){ p2.x, p2.y, p2.z, 1, 0, 0.5f, 0.5f };
            bg[s_gasBgCount++] = (P3WorldVert){ p0.x, p0.y, p0.z, 0, 1, 0.5f, 0.5f };
            bg[s_gasBgCount++] = (P3WorldVert){ p2.x, p2.y, p2.z, 1, 0, 0.5f, 0.5f };
            bg[s_gasBgCount++] = (P3WorldVert){ p3.x, p3.y, p3.z, 1, 1, 0.5f, 0.5f };

            Vec3 tctr = v3_add(ctr, v3_mul(nf, 2.0f));
            float cw = 26.0f, ch = 40.0f, adv = 31.0f;
            float startX = -2.5f * adv + (adv - cw) * 0.5f;
            for (int c = 0; tbuf[c] && s_gasTxtCount + 6 <= MAX_GAS_VERTS; c++) {
                int idx = (unsigned char)tbuf[c] - 32;
                if (idx < 0 || idx >= 95) idx = 0;
                int gx = idx & 15, gy = idx >> 4;
                float u0 = (gx * 8.0f) / 128.0f, u1 = (gx * 8.0f + 5.0f) / 128.0f;
                float v0 = 1.0f - (gy * 8.0f) / 64.0f, v1 = 1.0f - (gy * 8.0f + 7.0f) / 64.0f;
                float x0 = startX + (float)c * adv, x1 = x0 + cw;
                Vec3 q0 = v3_add(tctr, v3_add(v3_mul(sr, x0), v3_mul(nu,  ch * 0.5f)));
                Vec3 q1 = v3_add(tctr, v3_add(v3_mul(sr, x0), v3_mul(nu, -ch * 0.5f)));
                Vec3 q2 = v3_add(tctr, v3_add(v3_mul(sr, x1), v3_mul(nu, -ch * 0.5f)));
                Vec3 q3 = v3_add(tctr, v3_add(v3_mul(sr, x1), v3_mul(nu,  ch * 0.5f)));
                tx[s_gasTxtCount++] = (P3WorldVert){ q0.x, q0.y, q0.z, u0, v0, 0.5f, 0.5f };
                tx[s_gasTxtCount++] = (P3WorldVert){ q1.x, q1.y, q1.z, u0, v1, 0.5f, 0.5f };
                tx[s_gasTxtCount++] = (P3WorldVert){ q2.x, q2.y, q2.z, u1, v1, 0.5f, 0.5f };
                tx[s_gasTxtCount++] = (P3WorldVert){ q0.x, q0.y, q0.z, u0, v0, 0.5f, 0.5f };
                tx[s_gasTxtCount++] = (P3WorldVert){ q2.x, q2.y, q2.z, u1, v1, 0.5f, 0.5f };
                tx[s_gasTxtCount++] = (P3WorldVert){ q3.x, q3.y, q3.z, u1, v0, 0.5f, 0.5f };
            }
        }
        if (s_gasBgCount > 0) GSPGPU_FlushDataCache(bg, (size_t)s_gasBgCount * sizeof(P3WorldVert));
        if (s_gasTxtCount > 0) GSPGPU_FlushDataCache(tx, (size_t)s_gasTxtCount * sizeof(P3WorldVert));
    }

    // Build & flush active orange indicator overlay quads ONCE per frame
    if (g_overlayQuadCount > 0 && s_ovVerts[0]) {
        s_ovBufIdx ^= 1;
        P3WorldVert* ovBuf = s_ovVerts[s_ovBufIdx];
        int vCount = 0;
        for (int i = 0; i < g_overlayQuadCount; i++) {
            const OverlayQuad* oq = &g_overlayQuads[i];
            if (!oq->used || !oq->altTex) continue;
            if (oq->entIdx < 0 || oq->entIdx >= g_entCount) continue;
            if (g_ents[oq->entIdx].skin <= 0) continue;
            if (vCount + 6 > MAX_OVERLAY_QUADS * 6) break;
            s_ovStart[s_ovUsedCount] = vCount;
            s_ovTex[s_ovUsedCount] = &oq->altTex->tex;
            s_ovUsedCount++;
            ovBuf[vCount++] = (P3WorldVert){ oq->p[0].x, oq->p[0].y, oq->p[0].z, oq->u[0], oq->v[0], 0.5f, 0.5f };
            ovBuf[vCount++] = (P3WorldVert){ oq->p[1].x, oq->p[1].y, oq->p[1].z, oq->u[1], oq->v[1], 0.5f, 0.5f };
            ovBuf[vCount++] = (P3WorldVert){ oq->p[2].x, oq->p[2].y, oq->p[2].z, oq->u[2], oq->v[2], 0.5f, 0.5f };
            ovBuf[vCount++] = (P3WorldVert){ oq->p[0].x, oq->p[0].y, oq->p[0].z, oq->u[0], oq->v[0], 0.5f, 0.5f };
            ovBuf[vCount++] = (P3WorldVert){ oq->p[2].x, oq->p[2].y, oq->p[2].z, oq->u[2], oq->v[2], 0.5f, 0.5f };
            ovBuf[vCount++] = (P3WorldVert){ oq->p[3].x, oq->p[3].y, oq->p[3].z, oq->u[3], oq->v[3], 0.5f, 0.5f };
        }
        if (vCount > 0) GSPGPU_FlushDataCache(ovBuf, (size_t)vCount * sizeof(P3WorldVert));
    }

    // Build & flush active Sentry Turret red laser sight ribbons ONCE per frame (O(1) skip on non-turret maps!)
    if (g_turretCount > 0 && s_laserVerts[0]) {
        s_laserBufIdx ^= 1;
        P3WorldVert* lBuf = s_laserVerts[s_laserBufIdx];
        int lv = 0;
        for (int i = 0; i < g_entCount; i++) {
            const Entity* e = &g_ents[i];
            if (!e->used || e->isTemplate || (e->kind != ENT_TURRET && e->kind != ENT_ROCKET_TURRET) || !e->hasLaser) continue;
            if (lv + 6 > MAX_TURRET_LASERS * 6) break;
            float eyeH = (e->kind == ENT_ROCKET_TURRET) ? 28.0f : 41.0f;
            Vec3 p0 = v3_add(e->origin, v3(0.0f, 0.0f, eyeH));
            Vec3 p1 = e->laserEnd;
            Vec3 seg = v3_sub(p1, p0);
            if (v3_len2(seg) < 16.0f) continue;
            Vec3 mid = v3_mul(v3_add(p0, p1), 0.5f);
            Vec3 toCam = v3_sub(eye, mid);
            Vec3 cr = v3_cross(seg, toCam);
            if (v3_len2(cr) < 1e-3f) cr = v3_cross(seg, v3(0.0f, 0.0f, 1.0f));
            if (v3_len2(cr) < 1e-3f) cr = v3_cross(seg, v3(1.0f, 0.0f, 0.0f));
            Vec3 side = v3_norm(cr);
            float hw = (e->kind == ENT_ROCKET_TURRET)
                ? ((e->timer < 0.6f) ? 2.6f : 1.75f)
                : (e->turretAlerted ? 1.85f : 1.05f);
            Vec3 off = v3_mul(side, hw);
            Vec3 a = v3_sub(p0, off), b = v3_add(p0, off);
            Vec3 c = v3_add(p1, off), d = v3_sub(p1, off);
            lBuf[lv++] = (P3WorldVert){ a.x, a.y, a.z, 0, 0, 0.5f, 0.5f };
            lBuf[lv++] = (P3WorldVert){ b.x, b.y, b.z, 1, 0, 0.5f, 0.5f };
            lBuf[lv++] = (P3WorldVert){ c.x, c.y, c.z, 1, 1, 0.5f, 0.5f };
            lBuf[lv++] = (P3WorldVert){ a.x, a.y, a.z, 0, 0, 0.5f, 0.5f };
            lBuf[lv++] = (P3WorldVert){ c.x, c.y, c.z, 1, 1, 0.5f, 0.5f };
            lBuf[lv++] = (P3WorldVert){ d.x, d.y, d.z, 0, 1, 0.5f, 0.5f };
        }
        s_laserVertCount = lv;
        if (lv > 0) GSPGPU_FlushDataCache(lBuf, (size_t)lv * sizeof(P3WorldVert));
    }

    // Pre-cull see-through portal views ONCE for both eyes!
    if (!g_inTitleScreen && allowPortalViews && g_cfg.portal_views && portal_both_active()) {
        float maxPortalDist2 = stereoOn ? (850.0f * 850.0f) : (1100.0f * 1100.0f);
        float vFar = stereoOn ? 1600.0f : 2200.0f;
        for (int i = 0; i < 2; i++) {
            const Portal* a = &g_portals[i];
            const Portal* b = &g_portals[1 - i];
            if (!a->active || !b->active) continue;
            Vec3 toCam = v3_sub(eye, a->center);
            if (v3_dot(toCam, a->normal) <= 0.5f) continue;
            if (v3_len2(toCam) > maxPortalDist2) continue;
            Vec3 pMin = v3_sub(a->center, v3(60, 60, 60)), pMax = v3_add(a->center, v3(60, 60, 60));
            if (!frustum_test_aabb(&fr, pMin, pMax)) continue;

            Vec3 vEye   = portal_transform_point(i, eye);
            Vec3 vFwd   = portal_transform_dir(i, fwd);
            Vec3 vRight = portal_transform_dir(i, right);
            Vec3 vUp    = portal_transform_dir(i, up);

            float minDist = 1e9f;
            for (int cx = -1; cx <= 1; cx += 2) {
                for (int cy = -1; cy <= 1; cy += 2) {
                    Vec3 corner = v3_add(b->center, v3_add(v3_mul(b->right, cx * PORTAL_HALF_W), v3_mul(b->up, cy * PORTAL_HALF_H)));
                    float d = v3_dot(v3_sub(corner, vEye), vFwd);
                    if (d < minDist) minDist = d;
                }
            }
            float vNear = clampf(minDist - 4.0f, 4.0f, 600.0f);
            Frustum vFr;
            frustum_from_basis(&vFr, vEye, vFwd, vRight, vUp, fovY, C3D_AspectRatioTop, vNear, vFar);
            if (!tighten_portal_frustum(&vFr, vEye, vFwd, vRight, vUp, b, fovY, C3D_AspectRatioTop)) continue;

            s_portalVisActive[i] = true;
            s_portalNear[i] = vNear;
            mtx_view_from_basis(&s_portalView[i], vEye, vFwd, vRight, vUp);
            build_vis_scene(&s_portalVis[i], &s_portalView[i], &vFr, b->cluster, vEye,
                            true, b->surfacePos, b->normal, false, true, stereoOn, b->attachedEnt);
        }
    }
}

void render_top_eye(C3D_RenderTarget* target, float iod, float timeSec, float fps, bool allowPortalViews) {
    C3D_FrameDrawOn(target);
    C3D_RenderTargetClear(target, C3D_CLEAR_ALL, g_inCredits ? 0x060401FF : 0x1A2028FF, 0);

    if (g_inCredits) {
        ui_draw_top_hud(fps);
        return;
    }

    float fovY = C3D_AngleFromDegrees(68.0f);
    float zNear = 4.0f, zFar = s_frameStereo ? 3200.0f : 4500.0f;
    C3D_Mtx proj;
    Mtx_PerspStereoTilt(&proj, fovY, C3D_AspectRatioTop, zNear, zFar, iod, 60.0f, false);

    // Pass 1: Replay pre-culled Main World Scene (ZERO per-eye culling or matrix multiplies!)
    C3D_StencilTest(false, GPU_ALWAYS, 0, 0xFF, 0xFF);
    draw_vis_scene(&proj, &s_mainView, &s_mainVis, true);

    // Pass 2: Replay pre-culled See-Through Stencil Portals!
    bool doPortalView = !g_inTitleScreen && allowPortalViews && g_cfg.portal_views && portal_both_active();
    if (doPortalView) {
        float vFar = s_frameStereo ? 1600.0f : 2200.0f;
        for (int i = 0; i < 2; i++) {
            if (!s_portalVisActive[i]) continue;
            const Portal* a = &g_portals[i];
            int refVal = i + 1;

            // Step A: Write refVal into stencil for visible pixels of portal A's oval
            C3D_AlphaTest(false, GPU_GREATER, 0);
            C3D_AlphaBlend(GPU_BLEND_ADD, GPU_BLEND_ADD, GPU_ONE, GPU_ZERO, GPU_ONE, GPU_ZERO);
            C3D_StencilTest(true, GPU_ALWAYS, refVal, 0xFF, 0xFF);
            C3D_StencilOp(GPU_STENCIL_KEEP, GPU_STENCIL_KEEP, GPU_STENCIL_REPLACE);
            C3D_DepthTest(true, GPU_GEQUAL, (GPU_WRITEMASK)0);
            C3D_CullFace(GPU_CULL_NONE);
            draw_portal_quads(a, &proj, &s_mainView, true, 0, 0, 0, 0);

            // Step B: Clear depth buffer to FAR (0.0) ONLY where stencil == refVal
            C3D_StencilTest(true, GPU_EQUAL, refVal, 0xFF, 0x00);
            C3D_StencilOp(GPU_STENCIL_KEEP, GPU_STENCIL_KEEP, GPU_STENCIL_KEEP);
            C3D_DepthTest(true, GPU_ALWAYS, GPU_WRITE_DEPTH);
            C3D_Mtx ident;
            Mtx_Identity(&ident);
            C3D_BindProgram(&s_uiProg);
            C3D_SetAttrInfo(&s_uiAttr);
            setup_tev_simple();
            C3D_FVUnifMtx4x4(GPU_VERTEX_SHADER, u_uProj, &ident);
            C3D_BufInfo cbuf;
            BufInfo_Init(&cbuf);
            BufInfo_Add(&cbuf, s_fsClearVerts, 8 * sizeof(float), 3, 0x210);
            C3D_SetBufInfo(&cbuf);
            C3D_TexBind(0, tex_white());
            C3D_DrawArrays(GPU_TRIANGLES, 0, 6);

            // Step C: Replay pre-culled destination room inside stencil == refVal!
            C3D_Mtx vProj;
            Mtx_PerspStereoTilt(&vProj, fovY, C3D_AspectRatioTop, s_portalNear[i], vFar, iod, 60.0f, false);
            draw_vis_scene(&vProj, &s_portalView[i], &s_portalVis[i], false);
            draw_portal_rims(&vProj, &s_portalView[i], true, 1 - i);

            // Step D: Restore depth of portal A oval inside stencil == refVal
            C3D_StencilTest(true, GPU_EQUAL, refVal, 0xFF, 0x00);
            C3D_DepthTest(true, GPU_ALWAYS, GPU_WRITE_DEPTH);
            C3D_CullFace(GPU_CULL_NONE);
            draw_portal_quads(a, &proj, &s_mainView, true, 0, 0, 0, 0);
        }
        C3D_StencilTest(false, GPU_ALWAYS, 0, 0xFF, 0xFF);
        for (int i = 0; i < 2; i++) {
            if (!g_portals[i].active) continue;
            draw_portal_rims(&proj, &s_mainView, !s_portalVisActive[i], 1 - i);
        }
    } else {
        draw_portal_rims(&proj, &s_mainView, true, -1);
    }

    // Pass 3 & 4: Title Splash Screen OR Portal Gun Viewmodel + Top-screen 2D HUD
    if (g_inTitleScreen) {
        ui_draw_top_title(timeSec);
    } else {
        if (g_endingPhase < END_PARKING_LOT) draw_portal_viewmodel(fovY, iod, timeSec);
        ui_draw_top_hud(fps);
    }
}

void render_begin_ui(float screenW, float screenH) {
    C3D_Mtx ortho;
    Mtx_OrthoTilt(&ortho, 0.0f, screenW, screenH, 0.0f, -1.0f, 1.0f, false);
    C3D_BindProgram(&s_uiProg);
    C3D_SetAttrInfo(&s_uiAttr);
    setup_tev_simple();
    C3D_FVUnifMtx4x4(GPU_VERTEX_SHADER, u_uProj, &ortho);
    C3D_StencilTest(false, GPU_ALWAYS, 0, 0xFF, 0xFF);
    C3D_DepthTest(false, GPU_ALWAYS, GPU_WRITE_COLOR);
    C3D_CullFace(GPU_CULL_NONE);
    C3D_AlphaTest(false, GPU_GREATER, 0);
    C3D_AlphaBlend(GPU_BLEND_ADD, GPU_BLEND_ADD, GPU_SRC_ALPHA, GPU_ONE_MINUS_SRC_ALPHA, GPU_SRC_ALPHA, GPU_ONE_MINUS_SRC_ALPHA);
}

void render_draw_ui_verts(const void* verts, int count, C3D_Tex* tex) {
    C3D_BufInfo buf;
    BufInfo_Init(&buf);
    BufInfo_Add(&buf, verts, 8 * sizeof(float), 3, 0x210);
    C3D_SetBufInfo(&buf);
    C3D_TexBind(0, tex);
    C3D_DrawArrays(GPU_TRIANGLES, 0, count);
}
