#include "entity.h"
#include "portal.h"
#include "sound.h"
#include "config.h"
#include "input.h"
#include "ui.h"
#include "save.h"
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <ctype.h>
#include <math.h>

Entity g_ents[MAX_ENTITIES];
int g_entCount = 0;
int g_turretCount = 0;
EntOutput g_outPool[MAX_OUT_POOL];
int g_outPoolCount = 0;
StaticProp g_staticProps[MAX_STATIC_PROPS];
int g_staticPropCount = 0;
OverlayQuad g_overlayQuads[MAX_OVERLAY_QUADS];
int g_overlayQuadCount = 0;
Player g_player;
EnergyBall g_balls[MAX_ENERGYBALLS];
Rocket g_rockets[MAX_ROCKETS];
char g_pendingMapChange[64] = {0};
bool g_pendingAutosave = false;
float g_portalTimer = 0.0f;
bool g_portalTimerActive = false;
float g_playTimeSec = 0.0f;
bool g_inCredits = false;
float g_creditsTime = 0.0f;
bool g_neurotoxinActive = false;
float g_neurotoxinTimer = 0.0f;
float g_neurotoxinMaxTime = 360.0f;
EndingPhase g_endingPhase = END_NONE;
float g_endingTimer = 0.0f;
float g_endingFade = 0.0f;
Vec3 g_endingCamPos = { 0, 0, 0 };
float g_endingCamYaw = 0.0f;
float g_endingCamPitch = 0.0f;
float g_screenShake = 0.0f;
float g_wakeupTimer = 0.0f;
static float s_endExplodeTick = 0.0f;
static bool  s_endCandleOut = false;

typedef struct {
    char names[16][48];
} TemplatePool;

typedef struct {
    int entIdx;
    EntOutput out;
} DynOutput;

#define MAX_DYN_OUTPUTS 64
static DynOutput s_dynOuts[MAX_DYN_OUTPUTS];
static int s_dynOutCount = 0;

static TemplatePool s_tplPools[MAX_TEMPLATE_POOLS];
static int s_tplPoolCount = 0;

typedef struct {
    bool used;
    char target[48];
    char input[28];
    char param[32];
    float timer;
    int selfIdx;
    int activatorIdx;
} IoEvent;

static IoEvent s_ioQueue[MAX_IO_QUEUE];

static int stricmp_p3(const char* a, const char* b) {
    while (*a && *b) {
        int d = tolower((unsigned char)*a) - tolower((unsigned char)*b);
        if (d) return d;
        a++; b++;
    }
    return tolower((unsigned char)*a) - tolower((unsigned char)*b);
}

static bool wildcard_match(const char* pat, const char* str) {
    if (!pat[0] || !str[0]) return false;
    size_t plen = strlen(pat);
    if (pat[plen - 1] == '*') {
        for (size_t i = 0; i < plen - 1; i++) {
            if (tolower((unsigned char)pat[i]) != tolower((unsigned char)str[i])) return false;
        }
        return true;
    }
    return stricmp_p3(pat, str) == 0;
}

static Vec3 parse_vec3(const char* s) {
    Vec3 v = v3(0, 0, 0);
    if (s) sscanf(s, "%f %f %f", &v.x, &v.y, &v.z);
    return v;
}

uint32_t entity_compute_save_key(const char* cls, const char* name, Vec3 baseOrigin) {
    uint32_t h = 2166136261u;
    const char* s = cls ? cls : "";
    while (*s) { h ^= (uint8_t)tolower((unsigned char)*s++); h *= 16777619u; }
    h ^= (uint8_t)'|'; h *= 16777619u;
    s = name ? name : "";
    while (*s) { h ^= (uint8_t)tolower((unsigned char)*s++); h *= 16777619u; }
    int32_t qx = (int32_t)floorf(baseOrigin.x * 2.0f + 0.5f);
    int32_t qy = (int32_t)floorf(baseOrigin.y * 2.0f + 0.5f);
    int32_t qz = (int32_t)floorf(baseOrigin.z * 2.0f + 0.5f);
    int32_t coords[3] = { qx, qy, qz };
    const uint8_t* p = (const uint8_t*)coords;
    for (int i = 0; i < 12; i++) { h ^= p[i]; h *= 16777619u; }
    return h ? h : 1u;
}

void player_show_msg(const char* msg, float duration) {
    if (!msg) return;
    strncpy(g_player.hudMessage, msg, sizeof(g_player.hudMessage) - 1);
    g_player.hudMessage[sizeof(g_player.hudMessage) - 1] = 0;
    g_player.hudMsgTimer = duration;
}

Vec3 player_eye_pos(void) {
    float eyeOff = g_player.crouched ? 12.0f : 28.0f;
    return v3(g_player.pos.x, g_player.pos.y, g_player.pos.z + eyeOff);
}

// Compact index tables rebuilt on map load / template spawn / reparenting
// Eliminates O(N^2) scans over 500 entities and 900+ static props on Ch 19 & Escape 00-02!
static int16_t s_solidEntIdx[MAX_ENTITIES];
static int     s_solidEntCount = 0;
static int16_t s_solidStaticIdx[MAX_STATIC_PROPS];
static int     s_solidStaticCount = 0;
static int16_t s_parentedIdx[MAX_ENTITIES];
static int     s_parentedCount = 0;
static int16_t s_physEntIdx[MAX_ENTITIES];
static int     s_physEntCount = 0;
static int16_t s_noportalIdx[MAX_ENTITIES];
static int     s_noportalCount = 0;
static int16_t s_fizzlerIdx[64];
static int     s_fizzlerCount = 0;
static int16_t s_hurtIdx[64];
static int     s_hurtCount = 0;
static int16_t s_catcherIdx[32];
static int     s_catcherCount = 0;
static float   s_safeGroundTimer = 0.0f;
#define MAX_SAFE_TRAIL 16
typedef struct { Vec3 pos; float yaw; } SafeTrailEntry;
static SafeTrailEntry s_safeTrail[MAX_SAFE_TRAIL];
static int s_safeTrailHead = 0;
static int s_safeTrailCount = 0;
static int s_activeVoiceEnt = -1;
static int s_camDestroyCount = 0;
static int s_coreVoIdx[3] = { 0, 0, 0 };
static bool    is_safe_checkpoint_pos(Vec3 pos);
static void    record_safe_trail(Vec3 pos, float yaw);

static SoundId pick_turret_vo(SoundId base, int count) {
    static uint32_t s_rng = 0x51A27B39u;
    s_rng = s_rng * 1664525u + 1013904223u;
    return (SoundId)((int)base + (int)((s_rng >> 16) % (uint32_t)count));
}

static uint8_t classify_prop_lod(const char* modelStr, bool isGameplayTurret) {
    if (!modelStr || !modelStr[0]) return 0;
    if (strstr(modelStr, "wall_pipes") || strstr(modelStr, "pipe02") ||
        strstr(modelStr, "handrail04") || strstr(modelStr, "lab_chair") ||
        strstr(modelStr, "pc_case") || strstr(modelStr, "keyboard") ||
        strstr(modelStr, "monitor") || strstr(modelStr, "food_can") ||
        strstr(modelStr, "coffee_mug") || strstr(modelStr, "water_bottle") ||
        strstr(modelStr, "clipboard") || strstr(modelStr, "fan01_small") ||
        strstr(modelStr, "fuse_set") || strstr(modelStr, "cagelight") ||
        strstr(modelStr, "tram_lever") || strstr(modelStr, "chair") ||
        strstr(modelStr, "trash") || strstr(modelStr, "mug")) {
        return 1; // Heavy decorative clutter
    }
    if (!isGameplayTurret && strstr(modelStr, "turret_01")) {
        return 1; // Decorative conveyor/background turrets in Ch 19 (6,139 tris each!)
    }
    if (strstr(modelStr, "clear_tube") || strstr(modelStr, "vacum_pipe") ||
        strstr(modelStr, "vacuum_pipe") || strstr(modelStr, "interior_fence")) {
        return 2; // Translucent tubes & fences
    }
    return 0;
}

static void rebuild_fast_indices(void) {
    s_solidEntCount = 0;
    s_parentedCount = 0;
    s_physEntCount = 0;
    s_noportalCount = 0;
    s_fizzlerCount = 0;
    s_hurtCount = 0;
    s_catcherCount = 0;
    g_turretCount = 0;
    for (int i = 0; i < g_entCount; i++) g_ents[i].hasElevChild = false;
    for (int i = 0; i < g_entCount; i++) {
        const Entity* e = &g_ents[i];
        if (!e->used || e->isTemplate) continue;
        if ((e->brushModel > 0 && e->kind != ENT_FUNC_ROTATING &&
             e->kind != ENT_TRIGGER_ONCE && e->kind != ENT_TRIGGER_MULTIPLE &&
             e->kind != ENT_TRIGGER_CLEANSER && e->kind != ENT_TRIGGER_HURT &&
             e->kind != ENT_TRIGGER_PUSH && e->kind != ENT_TRIGGER_LOOK &&
             e->kind != ENT_TRIGGER_GRAVITY &&
             e->kind != ENT_TRIGGER_CHANGELEVEL && e->kind != ENT_FUNC_NOPORTAL &&
             e->kind != ENT_PORTAL_DETECTOR && e->kind != ENT_LOGIC_AUTOSAVE) ||
            e->isElevatorBody || e->isElevatorDoor || e->hasPropCollider) {
            s_solidEntIdx[s_solidEntCount++] = (int16_t)i;
        }
        if (e->parentIdx >= 0 && e->parentIdx < g_entCount) {
            s_parentedIdx[s_parentedCount++] = (int16_t)i;
            if (e->isElevatorBody) g_ents[e->parentIdx].hasElevChild = true;
        }
        if (e->kind == ENT_PROP_PHYSICS || e->kind == ENT_TURRET) {
            s_physEntIdx[s_physEntCount++] = (int16_t)i;
        }
        if (e->kind == ENT_TURRET || e->kind == ENT_ROCKET_TURRET) g_turretCount++;
        if (e->kind == ENT_FUNC_NOPORTAL && s_noportalCount < MAX_ENTITIES) {
            s_noportalIdx[s_noportalCount++] = (int16_t)i;
        }
        if (e->kind == ENT_TRIGGER_CLEANSER && s_fizzlerCount < 64) {
            s_fizzlerIdx[s_fizzlerCount++] = (int16_t)i;
        }
        if (e->kind == ENT_TRIGGER_HURT && s_hurtCount < 64) {
            s_hurtIdx[s_hurtCount++] = (int16_t)i;
        }
        if ((e->kind == ENT_ENERGY_CATCHER || e->isBallCatcher) && s_catcherCount < 32) {
            s_catcherIdx[s_catcherCount++] = (int16_t)i;
        }
    }
    s_solidStaticCount = 0;
    for (int s = 0; s < g_staticPropCount; s++) {
        if (g_staticProps[s].hasCol) {
            s_solidStaticIdx[s_solidStaticCount++] = (int16_t)s;
        }
    }
}

void entity_wake_near(Vec3 pos, float radius) {
    float r2 = radius * radius;
    for (int pi = 0; pi < s_physEntCount; pi++) {
        Entity* p = &g_ents[s_physEntIdx[pi]];
        if (!p->used || p->isTemplate || !p->sleeping) continue;
        Vec3 d = v3_sub(p->origin, pos);
        if (v3_len2(d) <= r2) {
            p->sleeping = false;
            p->sleepTimer = 0.0f;
            p->onGround = false;
        }
    }
}

void entity_clear_io_queue(void) {
    memset(s_ioQueue, 0, sizeof(s_ioQueue));
}

int entity_io_max(void) {
    return MAX_IO_QUEUE;
}

bool entity_io_get(int idx, char* target, size_t tSz, char* input, size_t iSz, char* param, size_t pSz,
                   float* timer, uint32_t* selfKey, uint32_t* actKey) {
    if (idx < 0 || idx >= MAX_IO_QUEUE || !s_ioQueue[idx].used) return false;
    const IoEvent* ev = &s_ioQueue[idx];
    if (target && tSz > 0) { strncpy(target, ev->target, tSz - 1); target[tSz - 1] = 0; }
    if (input  && iSz > 0) { strncpy(input,  ev->input,  iSz - 1); input[iSz - 1]  = 0; }
    if (param  && pSz > 0) { strncpy(param,  ev->param,  pSz - 1); param[pSz - 1]  = 0; }
    if (timer)   *timer   = ev->timer;
    if (selfKey) *selfKey = (ev->selfIdx >= 0 && ev->selfIdx < g_entCount && g_ents[ev->selfIdx].used) ? g_ents[ev->selfIdx].saveKey : 0;
    if (actKey)  *actKey  = (ev->activatorIdx >= 0 && ev->activatorIdx < g_entCount && g_ents[ev->activatorIdx].used) ? g_ents[ev->activatorIdx].saveKey : 0;
    return true;
}

int entity_dynout_count(void) {
    return s_dynOutCount;
}

bool entity_dynout_get(int idx, uint32_t* entKey, EntOutput* outCopy) {
    if (idx < 0 || idx >= s_dynOutCount) return false;
    int ei = s_dynOuts[idx].entIdx;
    if (ei < 0 || ei >= g_entCount || !g_ents[ei].used) return false;
    if (entKey) *entKey = g_ents[ei].saveKey;
    if (outCopy) *outCopy = s_dynOuts[idx].out;
    return true;
}

void entity_dynout_clear(void) {
    s_dynOutCount = 0;
}

void entity_dynout_add(int entIdx, const EntOutput* outCopy) {
    if (!outCopy || entIdx < 0 || entIdx >= g_entCount || s_dynOutCount >= MAX_DYN_OUTPUTS) return;
    s_dynOuts[s_dynOutCount].entIdx = entIdx;
    s_dynOuts[s_dynOutCount].out = *outCopy;
    s_dynOutCount++;
}

void entity_rebuild_indices(void) {
    rebuild_fast_indices();
}

void entity_clear(void) {
    memset(g_ents, 0, sizeof(g_ents));
    g_entCount = 0;
    g_outPoolCount = 0;
    s_solidEntCount = 0;
    s_solidStaticCount = 0;
    s_parentedCount = 0;
    s_physEntCount = 0;
    memset(g_staticProps, 0, sizeof(g_staticProps));
    g_staticPropCount = 0;
    memset(g_overlayQuads, 0, sizeof(g_overlayQuads));
    g_overlayQuadCount = 0;
    memset(s_tplPools, 0, sizeof(s_tplPools));
    s_tplPoolCount = 0;
    s_dynOutCount = 0;
    memset(s_ioQueue, 0, sizeof(s_ioQueue));
    memset(g_balls, 0, sizeof(g_balls));
    memset(g_rockets, 0, sizeof(g_rockets));
    g_pendingMapChange[0] = 0;
    g_pendingAutosave = false;
    g_portalTimer = 0.0f;
    g_portalTimerActive = false;
    g_inCredits = false;
    g_creditsTime = 0.0f;
    g_neurotoxinActive = false;
    g_neurotoxinTimer = 0.0f;
    g_neurotoxinMaxTime = 360.0f;
    g_endingPhase = END_NONE;
    g_endingTimer = 0.0f;
    g_endingFade = 0.0f;
    g_screenShake = 0.0f;
    g_wakeupTimer = 0.0f;
    s_endExplodeTick = 0.0f;
    s_endCandleOut = false;
    sound_set_elevator_moving(false, 0.0f);
    sound_stop_voice();
    memset(&g_player, 0, sizeof(g_player));
    g_player.heldEnt = -1;
    g_player.spawnPos = v3(0, 0, 64);
    g_player.pos = g_player.spawnPos;
    g_player.checkpointPos = g_player.spawnPos;
    g_player.checkpointYaw = 0.0f;
    g_player.hasCheckpoint = true;
    g_player.health = 100.0f;
    g_player.hurtTimer = 10.0f;
    g_player.hurtFlash = 0.0f;
    g_player.forcedCrouch = false;
    g_player.inChutePush = false;
    g_player.gravityScale = 1.0f;
    s_safeGroundTimer = 0.0f;
    s_safeTrailHead = 0;
    s_safeTrailCount = 0;
    s_activeVoiceEnt = -1;
}

static void parse_output_buf(EntOutput* arr, int* count, int maxCount, const char* eventName, const char* val) {
    if (*count >= maxCount) return;
    EntOutput* o = &arr[*count];
    memset(o, 0, sizeof(*o));
    strncpy(o->event, eventName, sizeof(o->event) - 1);

    char sep = strchr(val, '\x1b') ? '\x1b' : ',';
    const char* p = val;
    char fields[5][48];
    memset(fields, 0, sizeof(fields));
    for (int f = 0; f < 5 && *p; f++) {
        int i = 0;
        while (*p && *p != sep && i < 47) fields[f][i++] = *p++;
        fields[f][i] = 0;
        if (*p == sep) p++;
    }
    strncpy(o->target, fields[0], sizeof(o->target) - 1);
    strncpy(o->input, fields[1], sizeof(o->input) - 1);
    strncpy(o->param, fields[2], sizeof(o->param) - 1);
    o->delay = strtof(fields[3], NULL);
    o->once = (atoi(fields[4]) == 1);
    if (o->target[0] && o->input[0]) (*count)++;
}

void entity_queue_input_ex(const char* targetName, const char* inputName, const char* param, float delay, int selfIdx, int activatorIdx) {
    if (!targetName || !targetName[0] || !inputName || !inputName[0]) return;
    // Trim overly long opening silence before GLaDOS welcomes Chell in Chamber 00
    if (g_playTimeSec < 5.0f && strncmp(g_map.name, "testchmb_a_00", 13) == 0 &&
        delay > 1.5f && strstr(targetName, "scene") != NULL) {
        delay *= 0.35f;
    }
    for (int i = 0; i < MAX_IO_QUEUE; i++) {
        if (!s_ioQueue[i].used) {
            s_ioQueue[i].used = true;
            strncpy(s_ioQueue[i].target, targetName, sizeof(s_ioQueue[i].target) - 1);
            s_ioQueue[i].target[sizeof(s_ioQueue[i].target) - 1] = 0;
            strncpy(s_ioQueue[i].input, inputName, sizeof(s_ioQueue[i].input) - 1);
            s_ioQueue[i].input[sizeof(s_ioQueue[i].input) - 1] = 0;
            strncpy(s_ioQueue[i].param, param ? param : "", sizeof(s_ioQueue[i].param) - 1);
            s_ioQueue[i].param[sizeof(s_ioQueue[i].param) - 1] = 0;
            s_ioQueue[i].timer = delay > 0.0f ? delay : 0.0f;
            s_ioQueue[i].selfIdx = selfIdx;
            s_ioQueue[i].activatorIdx = activatorIdx;
            return;
        }
    }
}

void entity_queue_input(const char* targetName, const char* inputName, const char* param, float delay) {
    entity_queue_input_ex(targetName, inputName, param, delay, -1, -1);
}

void entity_fire_output_ex(Entity* src, const char* eventName, const char* dynParam, int activatorIdx) {
    if (!src) return;
    int selfIdx = (int)(src - g_ents);
    if (selfIdx < 0 || selfIdx >= g_entCount) selfIdx = -1;
    if (src->numOutputs > 0) {
        int endOut = src->firstOutput + src->numOutputs;
        if (endOut > g_outPoolCount) endOut = g_outPoolCount;
        for (int i = src->firstOutput; i < endOut; i++) {
            EntOutput* o = &g_outPool[i];
            if (o->once && o->fired) continue;
            if (stricmp_p3(o->event, eventName) == 0) {
                o->fired = true;
                const char* p = (o->param[0]) ? o->param : (dynParam ? dynParam : "");
                entity_queue_input_ex(o->target, o->input, p, o->delay, selfIdx, activatorIdx);
            }
        }
    }
    // Also fire any runtime AddOutput hooks attached to this entity (e.g. Ch 12 oscillating lift!)
    if (selfIdx >= 0 && s_dynOutCount > 0) {
        for (int i = 0; i < s_dynOutCount; i++) {
            if (s_dynOuts[i].entIdx != selfIdx) continue;
            EntOutput* o = &s_dynOuts[i].out;
            if (o->once && o->fired) continue;
            if (stricmp_p3(o->event, eventName) == 0) {
                o->fired = true;
                const char* p = (o->param[0]) ? o->param : (dynParam ? dynParam : "");
                entity_queue_input_ex(o->target, o->input, p, o->delay, selfIdx, activatorIdx);
            }
        }
    }
}

void entity_fire_output(Entity* src, const char* eventName) {
    entity_fire_output_ex(src, eventName, NULL, -1);
}

static void spawn_energy_ball(int launcherEnt, Vec3 origin, Vec3 dir, float speed, float life) {
    Vec3 nd = v3_norm(dir);
    for (int i = 0; i < MAX_ENERGYBALLS; i++) {
        if (!g_balls[i].active) {
            // Probe forward so recessed launchers (Ch 08, Ch 15, Ch 19) always spawn in clear air outside housing!
            Vec3 spawnP = v3_add(origin, v3_mul(nd, 24.0f));
            for (float dist = 24.0f; dist <= 48.0f; dist += 8.0f) {
                Vec3 cand = v3_add(origin, v3_mul(nd, dist));
                TraceResult chk = map_trace_box(cand, v3_add(cand, v3_mul(nd, 4.0f)), v3(6, 6, 6), MASK_SOLID, false);
                if (!chk.startSolid) { spawnP = cand; break; }
            }
            // Check if the launcher's Hammer angles point straight back into its own wall cavity
            // (e.g. Ch 15 energy_ball_launcher_a_rm8 has angles="0 0 0" facing the wall at x=504,
            // relying on Source bouncing instantly off its 1u muzzle brush into -X!).
            TraceResult fwdTr = map_trace_box(spawnP, v3_add(spawnP, v3_mul(nd, 120.0f)), v3(6, 6, 6), MASK_SOLID, false);
            float fwdOpen = fwdTr.startSolid ? 0.0f : (fwdTr.fraction * 120.0f);
            if (fwdOpen < 32.0f) {
                Vec3 rev = v3_neg(nd);
                Vec3 backP = v3_add(origin, v3_mul(rev, 24.0f));
                for (float dist = 24.0f; dist <= 48.0f; dist += 8.0f) {
                    Vec3 cand = v3_add(origin, v3_mul(rev, dist));
                    TraceResult chk = map_trace_box(cand, v3_add(cand, v3_mul(rev, 4.0f)), v3(6, 6, 6), MASK_SOLID, false);
                    if (!chk.startSolid) { backP = cand; break; }
                }
                TraceResult backTr = map_trace_box(backP, v3_add(backP, v3_mul(rev, 120.0f)), v3(6, 6, 6), MASK_SOLID, false);
                float backOpen = backTr.startSolid ? 0.0f : (backTr.fraction * 120.0f);
                if (backOpen > fwdOpen + 32.0f) {
                    nd = rev;
                    spawnP = backP;
                }
            }
            g_balls[i].active = true;
            g_balls[i].isInfinite = (life <= -0.5f);
            g_balls[i].launcherEnt = launcherEnt;
            g_balls[i].pos = spawnP;
            g_balls[i].vel = v3_mul(nd, speed > 40.0f ? speed : 220.0f);
            g_balls[i].life = (life <= -0.5f) ? 99999.0f : (life > 1.0f ? life : 12.0f);
            g_balls[i].propBounceCooldown = 0.0f;
            g_balls[i].bounces = 0;
            sound_play_3d(SND_ENERGY_BOUNCE, 0.7f, spawnP, 780.0f);
            return;
        }
    }
}

// Transform a Source relative offset by Source Euler angles (pitch, yaw, roll)
static Vec3 rotate_vec_by_angles(Vec3 angles, Vec3 rel) {
    Vec3 fwd, right, up;
    angles_to_basis(angles.x, angles.y, angles.z, &fwd, &right, &up);
    Vec3 left = v3_neg(right);
    return v3_add(v3_mul(fwd, rel.x), v3_add(v3_mul(left, rel.y), v3_mul(up, rel.z)));
}

// Clone ALL template entities (Template01..Template16) referenced by a point_template,
// preserving exact relative offsets & applying env_entity_maker rotation (fixes Chamber 06 pellet receiver!)
static Entity* find_path_track_by_name(const char* name);

static void spawn_from_template(Entity* tpl, bool useMaker, Vec3 makerOrigin, Vec3 makerAngles, float postSpeed, Vec3 postDir) {
    if (!tpl || tpl->templatePoolIdx < 0 || tpl->templatePoolIdx >= s_tplPoolCount) return;
    const TemplatePool* pool = &s_tplPools[tpl->templatePoolIdx];

    int spawned[16];
    int nSpawned = 0;
    bool singleCube = false;
    int nonEmpty = 0;
    for (int t = 0; t < 16; t++) if (pool->names[t][0]) nonEmpty++;
    if (nonEmpty == 1) singleCube = true;

    for (int t = 0; t < 16; t++) {
        if (!pool->names[t][0]) continue;
        for (int k = 0; k < g_entCount; k++) {
            Entity* src = &g_ents[k];
            if (!src->used || !src->isTemplate) continue;
            if (!wildcard_match(pool->names[t], src->targetname)) continue;

            int dstIdx = -1;
            if (singleCube && src->isCube && !src->isGladosCore && src->targetname[0]) {
            // Prevent a cube dropper from ever stacking duplicate live cubes right at the spawn mouth!
            Vec3 spawnPos = useMaker ? makerOrigin : src->origin;
            for (int k = 0; k < g_entCount; k++) {
                Entity* ex = &g_ents[k];
                if (!ex->used || ex->isTemplate || !ex->isCube || ex->isGladosCore) continue;
                if (ex->isClone && stricmp_p3(ex->targetname, src->targetname) == 0 &&
                    v3_dist(ex->origin, spawnPos) < 48.0f) {
                    return;
                }
            }
        }
        for (int s = 0; s < g_entCount; s++) {
                if (!g_ents[s].used) { dstIdx = s; break; }
            }
            if (dstIdx < 0) {
                if (g_entCount >= MAX_ENTITIES) break;
                dstIdx = g_entCount++;
            }
            Entity* c = &g_ents[dstIdx];
            *c = *src;
            c->used = true;
            c->isTemplate = false;
            c->isClone = true;
            c->enabled = (src->enabled);
            c->visible = (c->model != NULL || (c->brushModel > 0 && c->kind != ENT_TRIGGER_MULTIPLE && c->kind != ENT_TRIGGER_ONCE)) && c->enabled;
            c->solid = src->solid;
            c->held = false;
            c->onGround = false;
            c->sleeping = false;
            c->sleepTimer = 0.0f;
            c->cluster = -1;
            if (c->kind == ENT_PROP_PHYSICS && postSpeed > 0.5f && v3_len2(postDir) > 1e-4f) {
                c->vel = v3_mul(v3_norm(postDir), postSpeed);
            } else {
                c->vel = c->kind == ENT_PROP_PHYSICS ? v3(0, 0, -20.0f) : v3(0, 0, 0);
            }

            if (useMaker) {
                if (singleCube && c->kind == ENT_PROP_PHYSICS) {
                    // Single-entity cube spawner (like entity_box_maker_rm1a): spawn cleanly at maker origin
                    c->origin = makerOrigin;
                    c->baseOrigin = makerOrigin;
                } else {
                    // Multi-entity prefab (like Chamber 06 pellet catcher!): preserve relative offset & apply maker angles!
                    Vec3 rel = v3_sub(src->origin, tpl->origin);
                    Vec3 rotRel = rotate_vec_by_angles(makerAngles, rel);
                    c->origin = v3_add(makerOrigin, rotRel);
                    c->baseOrigin = c->origin;
                    c->angles = v3_add(src->angles, makerAngles);
                    c->baseAngles = c->angles;
                    // Rotate brush-trigger halfExtents by full 3D makerAngles (fixes yaw 90/270 in Ch 08/11/15, pitch +-90 in Ch 06/13/14/19, and 45-deg Ch 17!)
                    if (c->brushModel > 0 &&
                        (fabsf(makerAngles.x) > 0.5f || fabsf(makerAngles.y) > 0.5f || fabsf(makerAngles.z) > 0.5f)) {
                        Vec3 mfwd, mright, mup;
                        angles_to_basis(makerAngles.x, makerAngles.y, makerAngles.z, &mfwd, &mright, &mup);
                        Vec3 mleft = v3_neg(mright);
                        Vec3 he = src->halfExt;
                        c->halfExt = v3(
                            fabsf(mfwd.x) * he.x + fabsf(mleft.x) * he.y + fabsf(mup.x) * he.z,
                            fabsf(mfwd.y) * he.x + fabsf(mleft.y) * he.y + fabsf(mup.y) * he.z,
                            fabsf(mfwd.z) * he.x + fabsf(mleft.z) * he.y + fabsf(mup.z) * he.z
                        );
                    }
                }
            }
            if (src->numOutputs > 0 && g_outPoolCount + src->numOutputs <= MAX_OUT_POOL) {
                c->firstOutput = g_outPoolCount;
                c->numOutputs = src->numOutputs;
                for (int oi = 0; oi < src->numOutputs; oi++) {
                    g_outPool[g_outPoolCount] = g_outPool[src->firstOutput + oi];
                    g_outPool[g_outPoolCount].fired = false;
                    g_outPoolCount++;
                }
            } else {
                c->firstOutput = 0;
                c->numOutputs = 0;
            }
            c->saveKey = entity_compute_save_key(c->classname, c->targetname, c->baseOrigin);
            if (nSpawned < 16) spawned[nSpawned++] = dstIdx;
            entity_fire_output(c, "OnSpawn");
            break;
        }
    }

    // Re-link parentname among newly spawned sibling clones
    for (int i = 0; i < nSpawned; i++) {
        Entity* c = &g_ents[spawned[i]];
        if (!c->parentName[0]) continue;
        for (int j = 0; j < nSpawned; j++) {
            if (i != j && stricmp_p3(g_ents[spawned[j]].targetname, c->parentName) == 0) {
                c->parentIdx = spawned[j];
                c->baseOrigin = c->origin;
                c->baseAngles = c->angles;
                c->parentBaseOrigin = g_ents[spawned[j]].origin;
                c->parentBaseAngles = g_ents[spawned[j]].angles;
                break;
            }
        }
    }

    // Auto-snap & start newly spawned func_tracktrains targeting a world path_track
    // (fixes Ch 15 & Ch 19 rotating light-rail lifts spawned on a 15s logic_timer, plus BTS/Escape 01 vacuum-tube trains!)
    for (int i = 0; i < nSpawned; i++) {
        Entity* trn = &g_ents[spawned[i]];
        if (trn->kind != ENT_FUNC_TRACKTRAIN || !trn->target[0]) continue;
        if (trn->speed <= 0.5f) continue;
        Entity* firstPt = find_path_track_by_name(trn->target);
        if (!firstPt) continue;
        bool ptInSameTpl = false;
        for (int j = 0; j < nSpawned; j++) {
            if (&g_ents[spawned[j]] == firstPt) { ptInSameTpl = true; break; }
        }
        if (ptInSameTpl) continue;

        Vec3 delta = v3_sub(firstPt->origin, trn->origin);
        trn->origin = firstPt->origin;
        trn->baseOrigin = firstPt->origin;
        trn->targetProg = 1.0f;
        if (firstPt->target[0]) {
            strncpy(trn->target, firstPt->target, sizeof(trn->target) - 1);
            trn->target[sizeof(trn->target) - 1] = 0;
        }
        for (int j = 0; j < nSpawned; j++) {
            if (j == i) continue;
            Entity* ch = &g_ents[spawned[j]];
            int cur = ch->parentIdx;
            bool isDesc = false;
            for (int depth = 0; depth < 4 && cur >= 0 && cur < g_entCount; depth++) {
                if (cur == spawned[i]) { isDesc = true; break; }
                cur = g_ents[cur].parentIdx;
            }
            if (isDesc) {
                ch->origin = v3_add(ch->origin, delta);
                ch->baseOrigin = v3_add(ch->baseOrigin, delta);
                ch->parentBaseOrigin = v3_add(ch->parentBaseOrigin, delta);
            }
        }
    }

    entity_fire_output(tpl, "OnEntitySpawned");
    rebuild_fast_indices();
}

static Entity* find_path_track_by_name(const char* name) {
    if (!name || !name[0]) return NULL;
    for (int k = 0; k < g_entCount; k++) {
        if (g_ents[k].used && !g_ents[k].isTemplate && g_ents[k].kind == ENT_PATH_TRACK && stricmp_p3(g_ents[k].targetname, name) == 0) {
            return &g_ents[k];
        }
    }
    return NULL;
}

static Entity* find_prev_path_track(const char* curName) {
    if (!curName || !curName[0]) return NULL;
    for (int k = 0; k < g_entCount; k++) {
        if (g_ents[k].used && !g_ents[k].isTemplate && g_ents[k].kind == ENT_PATH_TRACK && stricmp_p3(g_ents[k].target, curName) == 0) {
            return &g_ents[k];
        }
    }
    return NULL;
}

static void math_counter_changed(Entity* e, bool fireOutputs) {
    if (!fireOutputs) return;
    if (e->counterMax > e->counterMin && e->counterVal >= e->counterMax) {
        e->counterVal = e->counterMax;
        entity_fire_output(e, "OnHitMax");
    }
    if (e->counterMax > e->counterMin && e->counterVal <= e->counterMin) {
        e->counterVal = e->counterMin;
        entity_fire_output(e, "OnHitMin");
    }
    char numBuf[16];
    snprintf(numBuf, sizeof(numBuf), "%d", e->counterVal);
    entity_fire_output_ex(e, "OutValue", numBuf, (int)(e - g_ents));
}

static void execute_input(Entity* e, const char* input, const char* param, int activatorIdx) {
    if (!e || !e->used) return;
    if (stricmp_p3(input, "Kill") == 0 || stricmp_p3(input, "KillHierarchy") == 0) {
        int myIdx = (int)(e - g_ents);
        // Never silently despawn a cube or turret right out of the player's hands!
        if (e->held && (e->isCube || e->kind == ENT_TURRET)) return;
        if (e->kind == ENT_VGUI_SCREEN) g_neurotoxinActive = false;
        // Keep GLaDOS visible during her dismantling/destruction sequence so we see her break apart & explode!
        if (e->isGladosBody && g_endingPhase == END_GLADOS_DESTROY) return;
        if (e->isGladosCore) {
            sound_stop_core_voice();
            sound_play(SND_ENERGY_DISSOLVE, 0.85f);
        }
        e->used = false;
        e->visible = false;
        e->solid = false;
        portal_on_entity_disabled(myIdx);
        if (g_player.heldEnt == myIdx) g_player.heldEnt = -1;
        if (stricmp_p3(input, "KillHierarchy") == 0) {
            for (int pass = 0; pass < 2; pass++) {
                for (int k = 0; k < g_entCount; k++) {
                    if (g_ents[k].used && g_ents[k].parentIdx >= 0 && g_ents[k].parentIdx < g_entCount &&
                        !g_ents[g_ents[k].parentIdx].used) {
                        g_ents[k].used = false;
                        g_ents[k].visible = false;
                        g_ents[k].solid = false;
                        if (g_player.heldEnt == k) g_player.heldEnt = -1;
                    }
                }
            }
        }
        rebuild_fast_indices();
        return;
    }
    if (stricmp_p3(input, "Break") == 0) {
        e->visible = false;
        e->solid = false;
        e->enabled = false;
        portal_on_entity_disabled((int)(e - g_ents));
        sound_play(SND_ENERGY_DISSOLVE, 0.7f);
        entity_fire_output(e, "OnBreak");
        return;
    }
    if (stricmp_p3(input, "Enable") == 0 || stricmp_p3(input, "Activate") == 0) {
        if (strstr(e->targetname, "stop_player_from_transitioning") != NULL ||
            strstr(e->targetname, "block_crazy_player_escaping_trap") != NULL ||
            strstr(e->targetname, "brush_block_crazy_player_with_box") != NULL ||
            stricmp_p3(e->targetname, "player_clip_glados") == 0) return;
        if (strstr(e->targetname, "trigger_push_player_yp") != NULL && g_endingPhase != END_NONE) return;
        e->enabled = true;
        if (e->kind == ENT_VGUI_SCREEN) {
            g_neurotoxinActive = true;
            if (g_neurotoxinTimer <= 1.0f) { g_neurotoxinTimer = 360.0f; g_neurotoxinMaxTime = 360.0f; }
        }
        if (e->kind == ENT_FUNC_BRUSH || e->kind == ENT_PROP_DYNAMIC || e->kind == ENT_PROP_PHYSICS) {
            e->visible = true;
            if (e->kind != ENT_PROP_PHYSICS || strcmp(e->classname, "prop_ragdoll") != 0) e->solid = true;
        }
        if (e->kind == ENT_LOGIC_TIMER) e->timer = 0.0f;
        if (e->kind == ENT_ROCKET_TURRET) { e->visible = (e->model != NULL); e->timer = 1.0f; }
        if (stricmp_p3(e->targetname, "timer_clock_seconds") == 0) {
            g_portalTimer = 60.0f;
            g_portalTimerActive = true;
        }
        return;
    }
    if (stricmp_p3(input, "Disable") == 0 || stricmp_p3(input, "Deactivate") == 0) {
        e->enabled = false;
        e->touching = false;
        if (e->isElevatorBody) return; // prop_portal_stats_display Disable only turns off LCD stats, NEVER removes cab floor/walls!
        if (e->kind == ENT_FUNC_BRUSH || e->kind == ENT_PROP_DYNAMIC) {
            e->visible = false;
            e->solid = false;
            portal_on_entity_disabled((int)(e - g_ents));
        }
        return;
    }
    if (stricmp_p3(input, "ConvertTarget") == 0 && e->target[0]) {
        // phys_convert (Escape 00 & Escape 01 broken ladder rungs): knock target prop off wall cleanly!
        for (int k = 0; k < g_entCount; k++) {
            Entity* t = &g_ents[k];
            if (t->used && !t->isTemplate && wildcard_match(e->target, t->targetname)) {
                t->hasPropCollider = false;
                t->solid = false;
                t->visible = false;
                t->enabled = false;
            }
        }
        return;
    }
    if (stricmp_p3(input, "Unlock") == 0) { e->locked = false; return; }
    if (stricmp_p3(input, "Lock") == 0) { e->locked = true; return; }
    if (stricmp_p3(input, "EnableMotion") == 0 || stricmp_p3(input, "Wake") == 0) {
        bool wasDisabled = e->motionDisabled;
        bool hadCol = e->hasPropCollider;
        e->enabled = true;
        e->visible = true;
        e->motionDisabled = false;
        e->hasPropCollider = false;
        e->isGrate = false;
        e->sleeping = false;
        e->sleepTimer = 0.0f;
        e->onGround = false;
        if (hadCol) rebuild_fast_indices();
        if (strstr(e->targetname, "lid_chunk")) {
            e->vel = v3((e->origin.x - 1632.0f) * 3.0f, (e->origin.y - 512.0f) * 3.0f, -140.0f);
        }
        if (stricmp_p3(input, "EnableMotion") == 0 && wasDisabled) {
            if (e->isGladosCore && e->coreType >= 0 && e->coreType <= 2 && !sound_core_voice_active()) {
                static const char* s_corePrefix[3] = { "core_curious_", "core_anger_", "core_cake_" };
                char vname[32];
                int n = (s_coreVoIdx[e->coreType]++ % 5) + 1;
                snprintf(vname, sizeof(vname), "%s%d", s_corePrefix[e->coreType], n);
                sound_play_core_voice(vname);
                e->timer = (e->coreType == 1) ? 2.0f : 3.2f;
            }
            entity_fire_output(e, "OnMotionEnabled");
        }
        return;
    }
    if (stricmp_p3(input, "AddOutput") == 0 && param && param[0]) {
        // Parse Source AddOutput format: "<EventName> <target>:<input>:<param>:<delay>:<refire>"
        const char* sp = strchr(param, ' ');
        if (sp && s_dynOutCount < MAX_DYN_OUTPUTS) {
            char evName[28] = {0};
            size_t evLen = (size_t)(sp - param);
            if (evLen >= sizeof(evName)) evLen = sizeof(evName) - 1;
            memcpy(evName, param, evLen);
            evName[evLen] = 0;
            while (*sp == ' ') sp++;
            char fields[5][48];
            memset(fields, 0, sizeof(fields));
            int fi = 0, ci = 0;
            for (const char* p = sp; *p && fi < 5; p++) {
                if (*p == ':' || *p == ',' || *p == '\x1b') { fi++; ci = 0; }
                else if (ci < 47) fields[fi][ci++] = *p;
            }
            if (evName[0] && fields[0][0] && fields[1][0]) {
                DynOutput* d = &s_dynOuts[s_dynOutCount++];
                memset(d, 0, sizeof(*d));
                d->entIdx = (int)(e - g_ents);
                strncpy(d->out.event, evName, sizeof(d->out.event) - 1);
                strncpy(d->out.target, fields[0], sizeof(d->out.target) - 1);
                strncpy(d->out.input, fields[1], sizeof(d->out.input) - 1);
                strncpy(d->out.param, fields[2], sizeof(d->out.param) - 1);
                d->out.delay = strtof(fields[3], NULL);
                d->out.once = (atoi(fields[4]) == 1);
            }
        }
        return;
    }
    if (stricmp_p3(input, "DisableMotion") == 0) {
        e->motionDisabled = true;
        e->sleeping = true;
        e->vel = v3(0, 0, 0);
        return;
    }
    if (stricmp_p3(input, "ClearParent") == 0) {
        while (e->angles.y < 0.0f) e->angles.y += 360.0f;
        while (e->angles.y >= 360.0f) e->angles.y -= 360.0f;
        e->baseOrigin = e->origin;
        e->baseAngles = e->angles;
        e->parentIdx = -1;
        e->parentName[0] = 0;
        rebuild_fast_indices();
        return;
    }
    if (stricmp_p3(input, "SetParent") == 0 && param && param[0]) {
        strncpy(e->parentName, param, sizeof(e->parentName) - 1);
        e->parentIdx = -1;
        for (int j = 0; j < g_entCount; j++) {
            if (g_ents[j].used && !g_ents[j].isTemplate && stricmp_p3(g_ents[j].targetname, param) == 0) {
                e->parentIdx = j;
                e->baseOrigin = e->origin;
                e->baseAngles = e->angles;
                e->parentBaseOrigin = g_ents[j].origin;
                e->parentBaseAngles = g_ents[j].angles;
                break;
            }
        }
        rebuild_fast_indices();
        return;
    }
    if ((stricmp_p3(input, "FirePortal1") == 0 || stricmp_p3(input, "FirePortal2") == 0) && e->kind == ENT_WEAPON_PORTALGUN) {
        // Rotating pedestal Portal Gun (Ch 02 & Ch 11!): fire Blue (0) or Orange (1) portal along current yaw!
        int pid = (stricmp_p3(input, "FirePortal2") == 0) ? 1 : 0;
        Vec3 aim;
        angles_to_basis(0.0f, e->angles.y, 0.0f, &aim, NULL, NULL);
        // Aim from barrel height (z+8 puts Ch 02 gun at z=-65, dead-center of the 32x32 north wall window [-80..-48]!)
        Vec3 start = v3_add(e->origin, v3(0, 0, 8.0f));
        if (!portal_fire(pid, start, aim, e->angles.y)) {
            // Try gentle elevation nudges in case pedestal sits slightly low/high relative to the target wall
            if (!portal_fire(pid, v3_add(start, v3(0, 0, 20.0f)), aim, e->angles.y)) {
                portal_fire(pid, v3_add(start, v3(0, 0, -16.0f)), aim, e->angles.y);
            }
        }
        return;
    }
    if (stricmp_p3(input, "ToggleAlternatePath") == 0 && e->kind == ENT_PATH_TRACK) {
        e->useAltPath = !e->useAltPath;
        return;
    }
    if (stricmp_p3(input, "EnableAlternatePath") == 0 && e->kind == ENT_PATH_TRACK) {
        e->useAltPath = true;
        return;
    }
    if (stricmp_p3(input, "DisableAlternatePath") == 0 && e->kind == ENT_PATH_TRACK) {
        e->useAltPath = false;
        return;
    }
    if (stricmp_p3(input, "EnablePath") == 0 && e->kind == ENT_PATH_TRACK) {
        e->pathDisabled = false;
        return;
    }
    if (stricmp_p3(input, "DisablePath") == 0 && e->kind == ENT_PATH_TRACK) {
        e->pathDisabled = true;
        return;
    }
    if (stricmp_p3(input, "RollPortalOutroCredits") == 0) {
        if (g_endingPhase == END_NONE) ui_start_credits();
        return;
    }
    if (stricmp_p3(input, "SetTextureIndex") == 0 && e->kind == ENT_TEXTURE_TOGGLE) {
        int idx = atoi(param);
        e->counterVal = idx;
        if (e->target[0]) {
            for (int k = 0; k < g_entCount; k++) {
                if (g_ents[k].used && !g_ents[k].isTemplate && wildcard_match(e->target, g_ents[k].targetname)) {
                    g_ents[k].skin = idx;
                }
            }
        }
        return;
    }
    if (stricmp_p3(input, "IncrementTextureIndex") == 0 && e->kind == ENT_TEXTURE_TOGGLE) {
        e->counterVal++;
        if (e->target[0]) {
            for (int k = 0; k < g_entCount; k++) {
                if (g_ents[k].used && !g_ents[k].isTemplate && wildcard_match(e->target, g_ents[k].targetname)) {
                    g_ents[k].skin = e->counterVal;
                }
            }
        }
        return;
    }
    if (stricmp_p3(input, "Toggle") == 0) {
        if (e->kind == ENT_FUNC_DOOR || e->kind == ENT_FUNC_MOVELINEAR) {
            e->targetProg = (e->targetProg > 0.5f) ? 0.0f : 1.0f;
            entity_fire_output(e, e->targetProg > 0.5f ? "OnOpen" : "OnClose");
        } else if (e->kind == ENT_LOGIC_BRANCH) {
            e->counterVal = e->counterVal ? 0 : 1;
        } else if (e->kind == ENT_FUNC_ROTATING) {
            e->enabled = !e->enabled;
        } else {
            e->enabled = !e->enabled;
            e->visible = e->enabled;
            e->solid = e->enabled;
        }
        return;
    }
    if (stricmp_p3(input, "ToggleTest") == 0 && e->kind == ENT_LOGIC_BRANCH) {
        e->counterVal = e->counterVal ? 0 : 1;
        entity_fire_output(e, e->counterVal ? "OnTrue" : "OnFalse");
        return;
    }
    if (stricmp_p3(input, "Test") == 0 && e->kind == ENT_LOGIC_BRANCH) {
        entity_fire_output(e, e->counterVal ? "OnTrue" : "OnFalse");
        return;
    }
    if (stricmp_p3(input, "SetValueTest") == 0 && e->kind == ENT_LOGIC_BRANCH) {
        e->counterVal = atoi(param) != 0 ? 1 : 0;
        entity_fire_output(e, e->counterVal ? "OnTrue" : "OnFalse");
        return;
    }
    if (stricmp_p3(input, "SetSpeed") == 0 && param && param[0]) {
        float sp = strtof(param, NULL);
        if (sp > 0.5f) e->speed = sp;
        return;
    }
    if (stricmp_p3(input, "Open") == 0 || stricmp_p3(input, "StartForward") == 0 || stricmp_p3(input, "Resume") == 0 ||
        (stricmp_p3(input, "Start") == 0 && e->kind == ENT_FUNC_ROTATING)) {
        if (e->locked) return;
        if (e->kind == ENT_FUNC_ROTATING) {
            e->enabled = true;
            return;
        }
        if (e->kind == ENT_FUNC_DOOR || e->kind == ENT_FUNC_MOVELINEAR) {
            bool wasClosed = (e->targetProg < 0.5f);
            if (wasClosed) entity_fire_output(e, "OnOpen");
            e->targetProg = 1.0f;
            if (wasClosed && !strstr(e->targetname, "piston") && !strstr(e->targetname, "crusher") &&
                v3_dist(g_player.pos, v3_add(e->origin, e->bboxCenter)) < 280.0f) {
                sound_play(SND_BUTTON, 0.45f);
            }
        } else if (e->kind == ENT_FUNC_TRACKTRAIN) {
            bool wasStopped = (fabsf(e->targetProg) < 0.5f);
            e->targetProg = 1.0f;
            Entity* cur = find_path_track_by_name(e->target);
            if (cur && v3_dist(e->origin, cur->origin) < 24.0f && cur->target[0]) {
                strncpy(e->target, cur->target, sizeof(e->target) - 1);
                e->target[sizeof(e->target) - 1] = 0;
            }
            if (wasStopped) entity_fire_output_ex(e, "OnStart", NULL, (int)(e - g_ents));
        }
        return;
    }
    if (stricmp_p3(input, "Stop") == 0) {
        if (e->kind == ENT_FUNC_TRACKTRAIN) e->targetProg = 0.0f;
        else if (e->kind == ENT_FUNC_ROTATING) e->enabled = false;
        return;
    }
    if (stricmp_p3(input, "DisableCollision") == 0) {
        e->solid = false;
        if (e->isElevatorDoor) { e->visible = false; e->locked = false; }
        return;
    }
    if (stricmp_p3(input, "EnableCollision") == 0) {
        e->solid = true;
        if (e->isElevatorDoor) { e->visible = true; e->locked = true; }
        return;
    }
    if (stricmp_p3(input, "Close") == 0 || stricmp_p3(input, "StartBackward") == 0) {
        if (e->kind == ENT_FUNC_DOOR || e->kind == ENT_FUNC_MOVELINEAR) {
            if (e->targetProg > 0.5f) entity_fire_output(e, "OnClose");
            e->targetProg = 0.0f;
        } else if (e->kind == ENT_FUNC_TRACKTRAIN) {
            if (stricmp_p3(input, "StartBackward") == 0) {
                bool wasStopped = (fabsf(e->targetProg) < 0.5f);
                e->targetProg = -1.0f;
                Entity* cur = find_path_track_by_name(e->target);
                if (cur && v3_dist(e->origin, cur->origin) < 24.0f) {
                    Entity* prev = find_prev_path_track(cur->targetname);
                    if (prev) {
                        strncpy(e->target, prev->targetname, sizeof(e->target) - 1);
                        e->target[sizeof(e->target) - 1] = 0;
                    }
                }
                if (wasStopped) entity_fire_output_ex(e, "OnStart", NULL, (int)(e - g_ents));
            } else {
                e->targetProg = 0.0f;
            }
        }
        return;
    }
    if (stricmp_p3(input, "Press") == 0 && e->kind == ENT_FUNC_BUTTON) {
        sound_play(SND_BUTTON, 0.75f);
        entity_fire_output(e, "OnPressed");
        entity_fire_output(e, "OnIn");
        return;
    }
    if (stricmp_p3(input, "SetPosition") == 0) {
        e->targetProg = clampf(strtof(param, NULL), 0.0f, 1.0f);
        return;
    }
    if (stricmp_p3(input, "CancelPending") == 0) {
        int myIdx = (int)(e - g_ents);
        for (int q = 0; q < MAX_IO_QUEUE; q++) {
            if (s_ioQueue[q].used && s_ioQueue[q].selfIdx == myIdx) s_ioQueue[q].used = false;
        }
        return;
    }
    if (stricmp_p3(input, "BeginSequence") == 0) {
        // scripted_sequence (e.g. Escape 02 ss_ride -> ending_relay -> Still Alive credits!)
        entity_fire_output(e, "OnBeginSequence");
        entity_fire_output(e, "OnScriptEvent01");
        return;
    }
    if (stricmp_p3(input, "Trigger") == 0) {
        // Keep Chamber 00 Room 1 portal strictly locked to GLaDOS's spoken countdown!
        if (stricmp_p3(e->targetname, "relay_portal_cancel_room1") == 0 && sound_voice_active() && g_portalTimerActive) {
            // Defer until GLaDOS finishes counting down
            return;
        }
        if (e->enabled) {
            if (stricmp_p3(e->targetname, "relay_end_game_logic") == 0 && g_endingPhase == END_NONE) {
                g_neurotoxinActive = false;
                g_endingPhase = END_GLADOS_DESTROY;
                g_endingTimer = 0.0f;
                g_endingFade = 0.0f;
                g_screenShake = 1.0f;
                s_endExplodeTick = 0.0f;
                s_endCandleOut = false;
                // Stop normal GLaDOS combat voicelines immediately during her destruction!
                sound_stop_voice();
                s_activeVoiceEnt = -1;
                for (int ci = 0; ci < g_entCount; ci++) {
                    if (g_ents[ci].used && g_ents[ci].kind == ENT_CHOREO_SCENE) g_ents[ci].scenePlaying = false;
                }
                sound_play(SND_ENERGY_DISSOLVE, 1.0f);
            }
            entity_fire_output_ex(e, "OnTrigger", NULL, activatorIdx);
            entity_fire_output_ex(e, "OnTrigger1", NULL, activatorIdx);
            entity_fire_output_ex(e, "OnTrigger2", NULL, activatorIdx);
            entity_fire_output_ex(e, "OnTrigger3", NULL, activatorIdx);
            entity_fire_output_ex(e, "OnTrigger4", NULL, activatorIdx);
            entity_fire_output_ex(e, "OnTrigger5", NULL, activatorIdx);
        }
        return;
    }
    if (stricmp_p3(input, "Command") == 0 && e->kind == ENT_CLIENTCOMMAND && param && param[0]) {
        if (strstr(param, "+duck"))      g_player.forcedCrouch = true;
        else if (strstr(param, "-duck")) g_player.forcedCrouch = false;
        else if (strstr(param, "+jump") && g_player.onGround) {
            g_player.vel.z = 265.0f;
            g_player.onGround = false;
        } else if (strstr(param, "startneurotoxins")) {
            const char* p = strstr(param, "startneurotoxins") + 16;
            float sec = (float)atof(p);
            if (sec > 1.0f && sec < 10000.0f) {
                g_neurotoxinActive = true;
                g_neurotoxinTimer = sec;
                g_neurotoxinMaxTime = sec;
            } else {
                g_neurotoxinActive = false;
            }
        }
        return;
    }
    if (stricmp_p3(input, "ForceSpawn") == 0) {
        if (e->kind == ENT_POINT_TEMPLATE) {
            spawn_from_template(e, false, e->origin, v3(0, 0, 0), 0.0f, v3(0, 0, 0));
        } else if (e->kind == ENT_ENTITY_MAKER && e->target[0]) {
            for (int k = 0; k < g_entCount; k++) {
                if (g_ents[k].used && g_ents[k].kind == ENT_POINT_TEMPLATE &&
                    stricmp_p3(g_ents[k].targetname, e->target) == 0) {
                    spawn_from_template(&g_ents[k], true, e->origin, e->angles, e->speed, e->moveDir);
                    entity_fire_output(e, "OnEntitySpawned");
                    break;
                }
            }
        }
        return;
    }
    if (e->kind == ENT_LOGIC_CASE) {
        if (stricmp_p3(input, "InValue") == 0 && param && param[0]) {
            bool matched = false;
            for (int c = 0; c < 8; c++) {
                if (e->caseVals[c][0] && stricmp_p3(e->caseVals[c], param) == 0) {
                    char ev[16];
                    snprintf(ev, sizeof(ev), "OnCase%02d", c + 1);
                    entity_fire_output(e, ev);
                    matched = true;
                    break;
                }
            }
            if (!matched) entity_fire_output(e, "OnDefault");
        } else if (stricmp_p3(input, "PickRandom") == 0 || stricmp_p3(input, "PickRandomShuffle") == 0) {
            int activeCases[8], nActive = 0;
            for (int c = 0; c < 8; c++) {
                char ev[16];
                snprintf(ev, sizeof(ev), "OnCase%02d", c + 1);
                for (int oi = 0; oi < e->numOutputs; oi++) {
                    if (stricmp_p3(g_outPool[e->firstOutput + oi].event, ev) == 0) {
                        activeCases[nActive++] = c;
                        break;
                    }
                }
            }
            if (nActive > 0) {
                int pick = activeCases[e->counterVal % nActive];
                e->counterVal = (e->counterVal + 1) % nActive;
                char ev[16];
                snprintf(ev, sizeof(ev), "OnCase%02d", (pick + 1) & 15);
                entity_fire_output(e, ev);
            }
        }
        return;
    }
    if (e->kind == ENT_LOGIC_COMPARE) {
        if (stricmp_p3(input, "SetValue") == 0) { e->counterVal = atoi(param); return; }
        if (stricmp_p3(input, "SetCompareValue") == 0) { e->counterMax = atoi(param); return; }
        if (stricmp_p3(input, "SetValueCompare") == 0 || stricmp_p3(input, "Compare") == 0) {
            if (stricmp_p3(input, "SetValueCompare") == 0) e->counterVal = atoi(param);
            if (e->counterVal == e->counterMax) entity_fire_output(e, "OnEqualTo");
            else {
                entity_fire_output(e, "OnNotEqualTo");
                entity_fire_output(e, e->counterVal < e->counterMax ? "OnLessThan" : "OnGreaterThan");
            }
        }
        return;
    }
    if (e->kind == ENT_MATH_COUNTER) {
        if (stricmp_p3(input, "Add") == 0) {
            e->counterVal += atoi(param);
            math_counter_changed(e, true);
            return;
        }
        if (stricmp_p3(input, "Subtract") == 0) {
            e->counterVal -= atoi(param);
            math_counter_changed(e, true);
            return;
        }
        if (stricmp_p3(input, "SetValue") == 0) {
            e->counterVal = atoi(param);
            math_counter_changed(e, true);
            return;
        }
        if (stricmp_p3(input, "SetValueNoFire") == 0) {
            e->counterVal = atoi(param);
            return;
        }
        if (stricmp_p3(input, "GetValue") == 0) {
            char numBuf[16];
            snprintf(numBuf, sizeof(numBuf), "%d", e->counterVal);
            entity_fire_output_ex(e, "OnGetValue", numBuf, (int)(e - g_ents));
            return;
        }
    }
    if (stricmp_p3(input, "SetValue") == 0 && e->kind == ENT_LOGIC_BRANCH) {
        e->counterVal = atoi(param) != 0 ? 1 : 0;
        return;
    }
    if (stricmp_p3(input, "SetActivatedState") == 0 && e->kind == ENT_PROP_PORTAL) {
        if (stricmp_p3(e->targetname, "portal_blue_start") == 0 || stricmp_p3(e->targetname, "portal_red_start") == 0) return;
        bool act = atoi(param) != 0;
        if (act) {
            portal_place_direct(e->portalId, e->origin, e->angles.x, e->angles.y, e->angles.z);
            sound_play(SND_PORTAL_OPEN, 0.85f);
            if (stricmp_p3(e->targetname, "portal_red_0") == 0 || stricmp_p3(e->targetname, "portal_blue_0") == 0) {
                g_portalTimer = 0.0f;
                g_portalTimerActive = false;
            }
        } else {
            if (g_portals[e->portalId].active && v3_dist(g_portals[e->portalId].surfacePos, e->origin) < 48.0f) {
                g_portals[e->portalId].active = false;
            }
        }
        return;
    }
    if (stricmp_p3(input, "Fizzle") == 0 && e->kind == ENT_PROP_PORTAL) {
        // Only fizzle if THIS specific prop_portal is the one currently active!
        if (g_portals[e->portalId].active && v3_dist(g_portals[e->portalId].surfacePos, e->origin) < 48.0f) {
            g_portals[e->portalId].active = false;
            sound_play(SND_PORTAL_FIZZLE, 0.7f);
        }
        return;
    }
    if (stricmp_p3(input, "SetAnimation") == 0) {
        if (e->isBedCover && param) {
            bool opening = (strstr(param, "open") != NULL || strstr(param, "Open") != NULL);
            if (opening) { e->visible = false; e->solid = false; e->hasPropCollider = false; }
        }
        if (e->isElevatorDoor && param) {
            bool opening = (strstr(param, "open") != NULL || strstr(param, "Open") != NULL);
            bool closing = (strstr(param, "close") != NULL || strstr(param, "Close") != NULL);
            if (opening) {
                e->visible = false;
                e->solid = false;
                e->locked = false;
                sound_play(SND_BUTTON, 0.65f);
            } else if (closing) {
                e->visible = true;
                e->solid = true;
                e->locked = true;
                sound_play(SND_BUTTON, 0.55f);
            }
        }
        if (e->isIncineratorDoor && param) {
            bool opening = (strstr(param, "open") != NULL || strstr(param, "Open") != NULL);
            bool closing = (strstr(param, "close") != NULL || strstr(param, "Close") != NULL);
            bool keepHousing = (strcmp(e->targetname, "model_incinerator_door") == 0);
            if (opening) {
                e->progress = 1.0f;
                if (!keepHousing) e->visible = false;
                e->solid = false;
                sound_play(SND_BUTTON, 0.7f);
            } else if (closing) {
                e->progress = 0.0f;
                e->visible = true;
                if (!keepHousing) e->solid = true;
                sound_play(SND_BUTTON, 0.6f);
            }
        }
        if (e->isDropperCover && param) {
            bool opening = (strstr(param, "open") != NULL || strstr(param, "Open") != NULL);
            bool closing = (strstr(param, "close") != NULL || strstr(param, "Close") != NULL);
            if (opening) {
                e->visible = false;
                e->solid = false;
                for (int k = 0; k < g_entCount; k++) {
                    Entity* c = &g_ents[k];
                    if (!c->used || c->isTemplate || !c->isCube || c->held) continue;
                    float dx = c->origin.x - e->origin.x;
                    float dy = c->origin.y - e->origin.y;
                    if (dx * dx + dy * dy < 160.0f * 160.0f && c->origin.z >= e->origin.z - 40.0f) {
                        // Wake cube in place inside the chute so it falls naturally through trigger_drop_new_box
                        // (which closes the iris cover and queues the replacement cube on OnEndTouch!)
                        if (c->origin.z > e->origin.z + 96.0f) {
                            c->origin = v3(e->origin.x, e->origin.y, e->origin.z + 32.0f);
                        }
                        c->vel = v3(0, 0, -90.0f);
                        c->onGround = false;
                        c->sleeping = false;
                        c->sleepTimer = 0.0f;
                        c->cluster = -1;
                        sound_play(SND_DROP, 0.75f);
                        break;
                    }
                }
            } else if (closing) {
                e->visible = true;
                e->solid = true;
            }
        }
        return;
    }
    if (stricmp_p3(input, "LaunchBall") == 0 && e->kind == ENT_ENERGY_LAUNCHER) {
        Vec3 fwd;
        angles_to_basis(e->angles.x, e->angles.y, e->angles.z, &fwd, NULL, NULL);
        spawn_energy_ball((int)(e - g_ents), e->origin, fwd, e->speed, e->ballLife);
        entity_fire_output(e, "OnPostSpawnBall");
        return;
    }
    if (stricmp_p3(input, "Skin") == 0) {
        e->skin = atoi(param);
        return;
    }
    if (stricmp_p3(input, "Start") == 0 && e->kind == ENT_CHOREO_SCENE) {
        // Don't play normal GLaDOS combat/nag voice lines while she is being destroyed!
        if (g_endingPhase != END_NONE) return;
        int myIdx = (int)(e - g_ents);
        // Prevent double/echoing playback if this exact scene is already active (e.g. Ch 19 cube tube trigger!)
        if (e->scenePlaying && s_activeVoiceEnt == myIdx && sound_voice_active()) return;
        e->scenePlaying = true;
        e->timer = 0.0f;
        e->sceneHasAudio = e->sceneBase[0] ? sound_play_voice(e->sceneBase) : false;
        if (e->sceneHasAudio) {
            if (s_activeVoiceEnt >= 0 && s_activeVoiceEnt != myIdx && s_activeVoiceEnt < g_entCount) {
                g_ents[s_activeVoiceEnt].sceneHasAudio = false;
            }
            s_activeVoiceEnt = myIdx;
        }
        if (stricmp_p3(e->sceneBase, "ai_00_a_entry") == 0 && e->sceneHasAudio) {
            g_portalTimerActive = true;
            g_portalTimer = sound_voice_remaining_sec();
        }
        entity_fire_output(e, "OnStart");
        return;
    }
    if (stricmp_p3(input, "Cancel") == 0 && e->kind == ENT_CHOREO_SCENE) {
        int myIdx = (int)(e - g_ents);
        if (e->scenePlaying) {
            e->scenePlaying = false;
            if (s_activeVoiceEnt == myIdx) {
                sound_stop_voice();
                s_activeVoiceEnt = -1;
            }
            entity_fire_output(e, "OnCanceled");
        }
        return;
    }
    if ((stricmp_p3(input, "StopSound") == 0 || stricmp_p3(input, "FadeOut") == 0) && e->kind == ENT_AMBIENT_GENERIC) {
        if (strstr(e->targetname, "music") || strstr(e->sceneBase, "song")) {
            sound_stop_music();
        }
        return;
    }
    if (stricmp_p3(input, "PlaySound") == 0 && e->kind == ENT_AMBIENT_GENERIC) {
        if (strstr(e->sceneBase, "toilet_flush") || strstr(e->targetname, "toilet_flush")) {
            sound_play(SND_TOILET_FLUSH, 0.95f);
            player_show_msg("*FLUSH*", 2.0f);
        } else if (strstr(e->sceneBase, "toilet_thank") || strstr(e->targetname, "toilet_thank")) {
            sound_play(SND_BUTTON, 0.75f);
            player_show_msg("APERTURE SANITATION: THANK YOU", 3.0f);
        } else if (strstr(e->sceneBase, "chime") || strstr(e->targetname, "chime")) {
            sound_play_3d(SND_ELEV_CHIME, 0.85f, e->origin, 900.0f);
        } else if (strstr(e->sceneBase, "button_down") || strstr(e->sceneBase, "button_up")) {
            sound_play_3d(SND_BUTTON, 0.65f, e->origin, 750.0f);
        } else if (strstr(e->sceneBase, "Portal.song8") || strstr(e->sceneBase, "song8")) {
            sound_play_music("portal_stop_what_you_are_doing");
        } else if (strstr(e->sceneBase, "Portal.song9") || strstr(e->sceneBase, "song9")) {
            sound_play_music("portal_you_cant_escape_you_know");
        } else if (strstr(e->sceneBase, "Portal.song10") || strstr(e->sceneBase, "Portal.song11") ||
                   strstr(e->sceneBase, "song10") || strstr(e->sceneBase, "song11")) {
            sound_play_music("portal_youre_not_a_good_person");
        } else if (strstr(e->sceneBase, "Portal.song12") || strstr(e->sceneBase, "song12")) {
            sound_play_music("portal_4000_degrees_kelvin");
        }
        return;
    }
    if ((stricmp_p3(input, "Save") == 0 || stricmp_p3(input, "SaveDangerous") == 0) &&
        e->kind == ENT_LOGIC_AUTOSAVE) {
        g_pendingAutosave = true;
        if (is_safe_checkpoint_pos(g_player.pos)) {
            g_player.checkpointPos = g_player.pos;
            g_player.checkpointYaw = g_player.yaw;
            g_player.hasCheckpoint = true;
        }
        return;
    }
    if (stricmp_p3(input, "FireUser1") == 0) entity_fire_output(e, "OnUser1");
    if (stricmp_p3(input, "FireUser2") == 0) entity_fire_output(e, "OnUser2");
    if (stricmp_p3(input, "ChangeLevel") == 0) {
        const char* mapName = (param && param[0]) ? param : e->nextMap;
        if (mapName && mapName[0]) strncpy(g_pendingMapChange, mapName, sizeof(g_pendingMapChange) - 1);
    }
}

static bool read_token(const char** p, char* out, size_t maxLen) {
    const char* s = *p;
    while (*s && (*s == ' ' || *s == '\t' || *s == '\r' || *s == '\n')) s++;
    if (!*s) { *p = s; return false; }
    if (*s == '{' || *s == '}') {
        out[0] = *s++; out[1] = 0; *p = s; return true;
    }
    size_t i = 0;
    if (*s == '"') {
        s++;
        while (*s && *s != '"') {
            if (i + 1 < maxLen) out[i++] = *s;
            s++;
        }
        if (*s == '"') s++;
    } else {
        while (*s && *s != ' ' && *s != '\t' && *s != '\r' && *s != '\n' && *s != '{' && *s != '}') {
            if (i + 1 < maxLen) out[i++] = *s;
            s++;
        }
    }
    out[i] = 0;
    *p = s;
    return true;
}

static void compute_model_world_bounds(const P3Model* pm, Vec3 origin, Vec3 angles, Vec3* outMin, Vec3* outMax) {
    Vec3 lc = v3_mul(v3_add(pm->mn, pm->mx), 0.5f);
    Vec3 lh = v3_mul(v3_sub(pm->mx, pm->mn), 0.5f);
    if (fabsf(angles.x) > 0.25f || fabsf(angles.y) > 0.25f || fabsf(angles.z) > 0.25f) {
        Vec3 fwd, right, up;
        angles_to_basis(angles.x, angles.y, angles.z, &fwd, &right, &up);
        Vec3 left = v3_neg(right);
        Vec3 wc = v3_add(origin, v3_add(v3_mul(fwd, lc.x), v3_add(v3_mul(left, lc.y), v3_mul(up, lc.z))));
        Vec3 wh = v3(
            fabsf(fwd.x) * lh.x + fabsf(left.x) * lh.y + fabsf(up.x) * lh.z,
            fabsf(fwd.y) * lh.x + fabsf(left.y) * lh.y + fabsf(up.y) * lh.z,
            fabsf(fwd.z) * lh.x + fabsf(left.z) * lh.y + fabsf(up.z) * lh.z
        );
        *outMin = v3_sub(wc, wh);
        *outMax = v3_add(wc, wh);
    } else {
        *outMin = v3_add(origin, pm->mn);
        *outMax = v3_add(origin, pm->mx);
    }
}

static void update_phys_prop_bounds(Entity* e) {
    if (!e || !e->model || e->isCube || e->kind == ENT_TURRET) return;
    Vec3 wMin, wMax;
    compute_model_world_bounds(e->model, v3(0, 0, 0), e->angles, &wMin, &wMax);
    e->halfExt = v3_mul(v3_sub(wMax, wMin), 0.5f);
    e->bboxCenter = v3_mul(v3_add(wMin, wMax), 0.5f);
    if (e->halfExt.x < 3.0f) e->halfExt.x = 3.0f;
    if (e->halfExt.y < 3.0f) e->halfExt.y = 3.0f;
    if (e->halfExt.z < 3.0f) e->halfExt.z = 3.0f;
}

void entity_spawn_from_map(void) {
    sound_stop_core_voice();
    entity_clear();
    portal_reset();
    if (!g_map.entText) return;

    // Ch 00/01 (testchmb_a_00) and Ch 02/03 (testchmb_a_01) start WITHOUT a Portal Gun (picked up in Ch 02!).
    // Ch 04..11 (testchmb_a_02..a_07) start with Blue-only (Orange upgrade picked up in Ch 11!).
    bool isEarly = (strncmp(g_map.name, "testchmb_a_00", 13) == 0 ||
                    strncmp(g_map.name, "testchmb_a_01", 13) == 0);
    bool isBlueOnly = (strncmp(g_map.name, "testchmb_a_02", 13) == 0 ||
                       strncmp(g_map.name, "testchmb_a_03", 13) == 0 ||
                       strncmp(g_map.name, "testchmb_a_04", 13) == 0 ||
                       strncmp(g_map.name, "testchmb_a_05", 13) == 0 ||
                       strncmp(g_map.name, "testchmb_a_06", 13) == 0 ||
                       strncmp(g_map.name, "testchmb_a_07", 13) == 0);
    g_player.hasPortalGun = !isEarly || g_cfg.auto_dual_portal;
    g_player.canBlue = g_player.hasPortalGun;
    g_player.canOrange = (!isEarly && !isBlueOnly) || g_cfg.auto_dual_portal;

    const char* p = g_map.entText;
    char tok[128], val[256];
    bool foundSpawn = false;

    while (read_token(&p, tok, sizeof(tok))) {
        if (strcmp(tok, "{") != 0) continue;

        char cls[48] = {0}, name[48] = {0}, modelStr[128] = {0}, nextMap[48] = {0};
        char target[48] = {0}, altTarget[48] = {0}, parentName[48] = {0}, sceneFile[128] = {0}, soundMsg[64] = {0};
        char filterName[48] = {0}, ovMat[96] = {0};
        Vec3 origin = v3(0, 0, 0), angles = v3(0, 0, 0), movedir = v3(0, 0, 0), postSpawnDir = v3(0, 0, 0);
        Vec3 bOrigin = v3(0,0,0), bU = v3(1,0,0), bV = v3(0,1,0), bN = v3(0,0,1);
        Vec3 uvPts[4] = {0};
        float startU = 0, endU = 1, startV = 0, endV = 1;
        float speed = 100.0f, startspeed = 0.0f, minSpeed = 0.0f, maxSpeed = 0.0f, postSpawnSpeed = 0.0f;
        float lip = 0.0f, movedist = 0.0f, rotDist = 90.0f, wait = 0.0f, refire = 0.0f, ballRespawn = 2.0f, ballLife = 12.0f;
        float gravScale = 1.0f;
        bool hasRotDist = false;
        int ballCount = 1;
        int skin = 0, solidVal = 6, solidity = 0, spawnflags = 0, spawnpos = 0, startDisabled = 0, portalTwo = 0, activated = 0, rendermode = 0;
        int cMax = 1, cMin = 0, cInit = 0, compareVal = 0, dmgType = 0, coreType = -1;
        bool hasPortal1 = true, hasPortal2 = true;
        char tplNames[16][48];
        memset(tplNames, 0, sizeof(tplNames));
        bool hasTplNames = false;

        static Entity tmp;
        memset(&tmp, 0, sizeof(tmp));
        static EntOutput tmpOuts[128];
        int tmpNumOuts = 0;

        while (read_token(&p, tok, sizeof(tok))) {
            if (strcmp(tok, "}") == 0) break;
            if (!read_token(&p, val, sizeof(val))) break;

            if (strcmp(tok, "classname") == 0) strncpy(cls, val, sizeof(cls) - 1);
            else if (strcmp(tok, "targetname") == 0) strncpy(name, val, sizeof(name) - 1);
            else if (strcmp(tok, "model") == 0) strncpy(modelStr, val, sizeof(modelStr) - 1);
            else if (strcmp(tok, "origin") == 0) origin = parse_vec3(val);
            else if (strcmp(tok, "angles") == 0) angles = parse_vec3(val);
            else if (strcmp(tok, "movedir") == 0 || strcmp(tok, "pushdir") == 0) movedir = parse_vec3(val);
            else if (stricmp_p3(tok, "PostSpawnDirection") == 0) postSpawnDir = parse_vec3(val);
            else if (stricmp_p3(tok, "PostSpawnSpeed") == 0) postSpawnSpeed = strtof(val, NULL);
            else if (strcmp(tok, "speed") == 0) speed = strtof(val, NULL);
            else if (strcmp(tok, "startspeed") == 0) startspeed = strtof(val, NULL);
            else if (stricmp_p3(tok, "minspeed") == 0) minSpeed = strtof(val, NULL);
            else if (stricmp_p3(tok, "maxspeed") == 0) maxSpeed = strtof(val, NULL);
            else if (stricmp_p3(tok, "ballrespawntime") == 0) ballRespawn = strtof(val, NULL);
            else if (stricmp_p3(tok, "BallLifetime") == 0) ballLife = strtof(val, NULL);
            else if (stricmp_p3(tok, "ballcount") == 0) ballCount = atoi(val);
            else if (strcmp(tok, "lip") == 0) lip = strtof(val, NULL);
            else if (strcmp(tok, "movedistance") == 0) movedist = strtof(val, NULL);
            else if (strcmp(tok, "distance") == 0) { rotDist = strtof(val, NULL); hasRotDist = true; }
            else if (strcmp(tok, "altpath") == 0) strncpy(altTarget, val, sizeof(altTarget) - 1);
            else if (strcmp(tok, "wait") == 0) wait = strtof(val, NULL);
            else if (strcmp(tok, "RefireTime") == 0) refire = strtof(val, NULL);
            else if (strcmp(tok, "skin") == 0) skin = atoi(val);
            else if (strcmp(tok, "solid") == 0) solidVal = atoi(val);
            else if (stricmp_p3(tok, "Solidity") == 0) solidity = atoi(val);
            else if (strcmp(tok, "spawnflags") == 0) spawnflags = atoi(val);
            else if (strcmp(tok, "spawnpos") == 0) spawnpos = atoi(val);
            else if (strcmp(tok, "gravity") == 0) gravScale = strtof(val, NULL);
            else if (strcmp(tok, "StartDisabled") == 0) startDisabled = atoi(val);
            else if (strcmp(tok, "PortalTwo") == 0) portalTwo = atoi(val);
            else if (strcmp(tok, "Activated") == 0) activated = atoi(val);
            else if (strcmp(tok, "map") == 0) strncpy(nextMap, val, sizeof(nextMap) - 1);
            else if (strcmp(tok, "target") == 0 || stricmp_p3(tok, "EntityTemplate") == 0) strncpy(target, val, sizeof(target) - 1);
            else if (strcmp(tok, "parentname") == 0) strncpy(parentName, val, sizeof(parentName) - 1);
            else if (stricmp_p3(tok, "filtername") == 0) strncpy(filterName, val, sizeof(filterName) - 1);
            else if (stricmp_p3(tok, "SceneFile") == 0) strncpy(sceneFile, val, sizeof(sceneFile) - 1);
            else if (strcmp(tok, "message") == 0) strncpy(soundMsg, val, sizeof(soundMsg) - 1);
            else if (strcmp(tok, "material") == 0) strncpy(ovMat, val, sizeof(ovMat) - 1);
            else if (strcmp(tok, "BasisOrigin") == 0) bOrigin = parse_vec3(val);
            else if (strcmp(tok, "BasisU") == 0) bU = parse_vec3(val);
            else if (strcmp(tok, "BasisV") == 0) bV = parse_vec3(val);
            else if (strcmp(tok, "BasisNormal") == 0) bN = parse_vec3(val);
            else if (strcmp(tok, "uv0") == 0) uvPts[0] = parse_vec3(val);
            else if (strcmp(tok, "uv1") == 0) uvPts[1] = parse_vec3(val);
            else if (strcmp(tok, "uv2") == 0) uvPts[2] = parse_vec3(val);
            else if (strcmp(tok, "uv3") == 0) uvPts[3] = parse_vec3(val);
            else if (strcmp(tok, "StartU") == 0) startU = strtof(val, NULL);
            else if (strcmp(tok, "EndU") == 0) endU = strtof(val, NULL);
            else if (strcmp(tok, "StartV") == 0) startV = strtof(val, NULL);
            else if (strcmp(tok, "EndV") == 0) endV = strtof(val, NULL);
            else if (strcmp(tok, "rendermode") == 0) rendermode = atoi(val);
            else if (strcmp(tok, "max") == 0) cMax = atoi(val);
            else if (strcmp(tok, "min") == 0) cMin = atoi(val);
            else if (strcmp(tok, "startvalue") == 0 || stricmp_p3(tok, "InitialValue") == 0) cInit = atoi(val);
            else if (stricmp_p3(tok, "CompareValue") == 0) compareVal = atoi(val);
            else if (strcmp(tok, "CanFirePortal1") == 0) hasPortal1 = atoi(val) != 0;
            else if (strcmp(tok, "CanFirePortal2") == 0) hasPortal2 = atoi(val) != 0;
            else if (stricmp_p3(tok, "damagetype") == 0) dmgType = atoi(val);
            else if (stricmp_p3(tok, "CoreType") == 0) coreType = atoi(val);
            else if (strncmp(tok, "Template", 8) == 0 && isdigit((unsigned char)tok[8])) {
                int ti = atoi(tok + 8) - 1;
                if (ti >= 0 && ti < 16) {
                    strncpy(tplNames[ti], val, 47);
                    hasTplNames = true;
                }
            } else if (strncmp(tok, "Case0", 5) == 0 && tok[5] >= '1' && tok[5] <= '8') {
                strncpy(tmp.caseVals[tok[5] - '1'], val, 15);
            } else if (strncmp(tok, "On", 2) == 0 || strcmp(tok, "OutValue") == 0) {
                parse_output_buf(tmpOuts, &tmpNumOuts, 128, tok, val);
            }
        }

        if (strcmp(cls, "info_player_start") == 0) {
            if (!foundSpawn) {
                foundSpawn = true;
                g_player.spawnPos = v3(origin.x, origin.y, origin.z + 38.0f);
                g_player.pos = g_player.spawnPos;
                g_player.spawnYaw = angles.y;
                g_player.yaw = angles.y;
                g_player.pitch = 0.0f;
                g_player.checkpointPos = g_player.spawnPos;
                g_player.checkpointYaw = g_player.spawnYaw;
                g_player.hasCheckpoint = true;
            }
            continue;
        }
        if (strcmp(cls, "worldspawn") == 0) continue;
        if (strstr(modelStr, "blackin") != NULL || stricmp_p3(name, "blackout") == 0) continue;
        // Skip StartDisabled cutscene-only GLaDOS destruction gibs in escape_02 (saves >9 MB of linear RAM on Old 3DS!)
        if (strstr(modelStr, "gladdysdestruction") != NULL) continue;

        // Fast lightweight path for prop_static: NEVER consumes a dynamic Entity slot (fixes Ch 19, Escape 00 & Escape 02!)
        if (strcmp(cls, "prop_static") == 0) {
            if (modelStr[0] && g_staticPropCount < MAX_STATIC_PROPS) {
                P3Model* pm = model_load(modelStr);
                if (pm) {
                    StaticProp* sp = &g_staticProps[g_staticPropCount++];
                    memset(sp, 0, sizeof(*sp));
                    sp->model = pm;
                    sp->origin = origin;
                    sp->angles = angles;
                    sp->skin = skin;
                    sp->lodClass = classify_prop_lod(modelStr, false);
                    map_leaf_ambient(origin, sp->amb);
                    Vec3 fwd, right, up;
                    angles_to_basis(angles.x, angles.y, angles.z, &fwd, &right, &up);
                    Vec3 left = v3_neg(right);
                    Vec3 wMin = v3(1e9f, 1e9f, 1e9f), wMax = v3(-1e9f, -1e9f, -1e9f);
                    for (int cx = 0; cx < 2; cx++)
                        for (int cy = 0; cy < 2; cy++)
                            for (int cz = 0; cz < 2; cz++) {
                                float lx = cx ? pm->mx.x : pm->mn.x;
                                float ly = cy ? pm->mx.y : pm->mn.y;
                                float lz = cz ? pm->mx.z : pm->mn.z;
                                Vec3 wp = v3_add(origin, v3_add(v3_mul(fwd, lx), v3_add(v3_mul(left, ly), v3_mul(up, lz))));
                                wMin = v3_min(wMin, wp);
                                wMax = v3_max(wMax, wp);
                            }
                    sp->mn = v3_sub(wMin, v3(8, 8, 8));
                    sp->mx = v3_add(wMax, v3(8, 8, 8));
                    Vec3 spSz = v3_sub(wMax, wMin);
                    if (spSz.x > 120.0f || spSz.y > 120.0f || spSz.z > 120.0f ||
                        strstr(modelStr, "piston") != NULL || strstr(modelStr, "crusher") != NULL) {
                        // Large multi-room BTS structures (glados_generator, shelves, stairs, pistons, long pipes)
                        // span multiple BSP clusters — never single-cluster PVS cull them!
                        sp->cluster = -1;
                    } else {
                        Vec3 spCenter = v3_mul(v3_add(wMin, wMax), 0.5f);
                        sp->cluster = map_point_cluster(spCenter);
                        if (sp->cluster < 0) sp->cluster = map_point_cluster(v3_add(origin, v3(0, 0, 16.0f)));
                    }
                    for (int g = 0; g < g_map.numGooPlanes; g++) {
                        const P3GooPlane* gp = &g_map.gooPlanes[g];
                        if (wMax.z <= gp->z + 2.0f && wMin.z >= gp->z - 192.0f &&
                            wMin.x >= gp->mnX - 8.0f && wMax.x <= gp->mxX + 8.0f &&
                            wMin.y >= gp->mnY - 8.0f && wMax.y <= gp->mxY + 8.0f) {
                            sp->submerged = true;
                            sp->submergedZ = gp->z;
                            break;
                        }
                    }
                    if (solidVal != 0) {
                        bool isFence = (strstr(modelStr, "interior_fence") != NULL);
                        bool isHandrail = (strstr(modelStr, "handrail04") != NULL &&
                                           strstr(modelStr, "singlerise") == NULL &&
                                           strstr(modelStr, "SingleRise") == NULL &&
                                           strstr(modelStr, "broken") == NULL);
                        bool isHandrailCorner = (isHandrail && strstr(modelStr, "corner") != NULL);
                        bool isWalkPipe = (strstr(modelStr, "pipeset") != NULL ||
                                           strstr(modelStr, "concrete_pipe") != NULL ||
                                           strstr(modelStr, "pipe02_straight") != NULL ||
                                           strstr(modelStr, "wall_pipes_horiz") != NULL);
                        bool isClearTube = (strstr(modelStr, "clear_tube_straight") != NULL ||
                                            strstr(modelStr, "clear_tube_90deg") != NULL ||
                                            strstr(modelStr, "clear_tube_tjoint") != NULL);
                        bool excluded = (strstr(modelStr, "door") != NULL || strstr(modelStr, "frame") != NULL ||
                                         strstr(modelStr, "dropper") != NULL || strstr(modelStr, "sign") != NULL ||
                                         strstr(modelStr, "clock") != NULL || strstr(modelStr, "camera") != NULL ||
                                         strstr(modelStr, "light") != NULL || strstr(modelStr, "lamp") != NULL ||
                                         (!isClearTube && strstr(modelStr, "tube") != NULL) || strstr(modelStr, "cable") != NULL ||
                                         strstr(modelStr, "elevator") != NULL || strstr(modelStr, "fizzler") != NULL ||
                                         strstr(modelStr, "cleanser") != NULL || strstr(modelStr, "catcher") != NULL ||
                                         strstr(modelStr, "launcher") != NULL || strstr(modelStr, "light_rail") != NULL ||
                                         strstr(modelStr, "stair") != NULL || strstr(modelStr, "lift") != NULL ||
                                         strstr(modelStr, "platform") != NULL || strstr(modelStr, "bend") != NULL ||
                                         (!isHandrail && strstr(modelStr, "corner") != NULL) || strstr(modelStr, "scurve") != NULL ||
                                         strstr(modelStr, "wave") != NULL || (!isClearTube && strstr(modelStr, "tjoint") != NULL) ||
                                         strstr(modelStr, "glados") != NULL || strstr(modelStr, "shelves") != NULL ||
                                         strstr(modelStr, "shelf") != NULL || strstr(modelStr, "scaffold") != NULL ||
                                         strstr(modelStr, "truss") != NULL || strstr(modelStr, "arch") != NULL ||
                                         strstr(modelStr, "window") != NULL || strstr(modelStr, "glass") != NULL ||
                                         strstr(modelStr, "poster") != NULL || strstr(modelStr, "fan") != NULL ||
                                         strstr(modelStr, "piston") != NULL ||
                                         (!isWalkPipe && strstr(modelStr, "pipe") != NULL) ||
                                         (!isHandrail && strstr(modelStr, "rail") != NULL));
                        if (!excluded) {
                            Vec3 sz = v3_sub(wMax, wMin);
                            float minH = fminf(sz.x, sz.y);
                            float maxH = fmaxf(sz.x, sz.y);
                            bool sizeOk = false;
                            if (isFence) {
                                sizeOk = (maxH >= 16.0f && maxH <= 320.0f && minH <= 24.0f && sz.z >= 16.0f && sz.z <= 240.0f);
                            } else if (isHandrail) {
                                // Reject pitched/rolled decorative handrails (e.g. Ch 19 tilted handrail04_long ang=0 90 -45)
                                // so their axis-aligned box never becomes a giant invisible vertical wall!
                                if (fabsf(angles.x) <= 5.0f && fabsf(angles.z) <= 5.0f) {
                                    if (isHandrailCorner) {
                                        sizeOk = (sz.x >= 16.0f && sz.x <= 44.0f && sz.y >= 16.0f && sz.y <= 44.0f && sz.z >= 16.0f && sz.z <= 52.0f);
                                    } else {
                                        sizeOk = (maxH >= 16.0f && maxH <= 320.0f && minH <= 16.0f && sz.z >= 16.0f && sz.z <= 52.0f);
                                    }
                                }
                            } else if (isWalkPipe) {
                                sizeOk = (minH >= 4.0f && minH <= 96.0f && maxH <= 560.0f && sz.z >= 4.0f && sz.z <= 128.0f);
                            } else {
                                sizeOk = (minH >= 8.0f && minH <= 160.0f && maxH <= 320.0f && sz.z >= 6.0f && sz.z <= 220.0f);
                            }
                            if (sizeOk) {
                                if ((isFence || isHandrail) && sz.x < 4.0f) { wMin.x -= 1.5f; wMax.x += 1.5f; }
                                if ((isFence || isHandrail) && sz.y < 4.0f) { wMin.y -= 1.5f; wMax.y += 1.5f; }
                                sp->hasCol = true;
                                sp->isGrate = (isFence || isHandrail);
                                sp->colMin = wMin;
                                sp->colMax = wMax;
                            }
                        }
                    }
                }
            }
            continue;
        }

        EntKind kind = ENT_UNKNOWN;
        if (strcmp(cls, "prop_dynamic") == 0 || strcmp(cls, "prop_dynamic_override") == 0 ||
            strcmp(cls, "prop_portal_stats_display") == 0) {
            kind = ENT_PROP_DYNAMIC;
            if (strcmp(cls, "prop_portal_stats_display") == 0 && !modelStr[0]) {
                strncpy(modelStr, "models/props/round_elevator_body.mdl", sizeof(modelStr) - 1);
            }
        }
        else if (strcmp(cls, "prop_physics") == 0 || strcmp(cls, "prop_physics_override") == 0 ||
                 strcmp(cls, "prop_weighted_cube") == 0 || strcmp(cls, "func_physbox") == 0 ||
                 strcmp(cls, "prop_glados_core") == 0 || strcmp(cls, "prop_ragdoll") == 0) kind = ENT_PROP_PHYSICS;
        else if (strcmp(cls, "func_door") == 0 || strcmp(cls, "func_door_rotating") == 0 ||
                 strcmp(cls, "prop_door_rotating") == 0) kind = ENT_FUNC_DOOR;
        else if (strcmp(cls, "func_movelinear") == 0) kind = ENT_FUNC_MOVELINEAR;
        else if (strcmp(cls, "func_rotating") == 0) kind = ENT_FUNC_ROTATING;
        else if (strcmp(cls, "func_brush") == 0 || strcmp(cls, "func_wall_toggle") == 0 ||
                 strcmp(cls, "func_wall") == 0 || strcmp(cls, "func_breakable_surf") == 0) kind = ENT_FUNC_BRUSH;
        else if (strcmp(cls, "func_tracktrain") == 0) kind = ENT_FUNC_TRACKTRAIN;
        else if (strcmp(cls, "func_button") == 0 || strcmp(cls, "func_rot_button") == 0) kind = ENT_FUNC_BUTTON;
        else if (strcmp(cls, "trigger_once") == 0) kind = ENT_TRIGGER_ONCE;
        else if (strcmp(cls, "trigger_multiple") == 0) kind = ENT_TRIGGER_MULTIPLE;
        else if (strcmp(cls, "trigger_portal_cleanser") == 0) kind = ENT_TRIGGER_CLEANSER;
        else if (strcmp(cls, "trigger_changelevel") == 0) kind = ENT_TRIGGER_CHANGELEVEL;
        else if (strcmp(cls, "trigger_hurt") == 0) kind = ENT_TRIGGER_HURT;
        else if (strcmp(cls, "trigger_push") == 0) kind = ENT_TRIGGER_PUSH;
        else if (strcmp(cls, "trigger_look") == 0) kind = ENT_TRIGGER_LOOK;
        else if (strcmp(cls, "trigger_gravity") == 0) kind = ENT_TRIGGER_GRAVITY;
        else if (strcmp(cls, "func_noportal_volume") == 0) kind = ENT_FUNC_NOPORTAL;
        else if (strcmp(cls, "func_portal_detector") == 0) kind = ENT_PORTAL_DETECTOR;
        else if (strcmp(cls, "prop_portal") == 0) kind = ENT_PROP_PORTAL;
        else if (strcmp(cls, "weapon_portalgun") == 0) kind = ENT_WEAPON_PORTALGUN;
        else if (strcmp(cls, "logic_relay") == 0 || strcmp(cls, "scripted_sequence") == 0) kind = ENT_LOGIC_RELAY;
        else if (strcmp(cls, "logic_auto") == 0) kind = ENT_LOGIC_AUTO;
        else if (strcmp(cls, "logic_timer") == 0) kind = ENT_LOGIC_TIMER;
        else if (strcmp(cls, "math_counter") == 0) kind = ENT_MATH_COUNTER;
        else if (strcmp(cls, "logic_branch") == 0) kind = ENT_LOGIC_BRANCH;
        else if (strcmp(cls, "logic_case") == 0) kind = ENT_LOGIC_CASE;
        else if (strcmp(cls, "logic_compare") == 0) kind = ENT_LOGIC_COMPARE;
        else if (strcmp(cls, "logic_autosave") == 0 || strcmp(cls, "trigger_autosave") == 0) kind = ENT_LOGIC_AUTOSAVE;
        else if (strcmp(cls, "point_template") == 0) kind = ENT_POINT_TEMPLATE;
        else if (strcmp(cls, "env_entity_maker") == 0) kind = ENT_ENTITY_MAKER;
        else if (strcmp(cls, "path_track") == 0 || strcmp(cls, "path_corner") == 0) kind = ENT_PATH_TRACK;
        else if (strcmp(cls, "point_energy_ball_launcher") == 0) kind = ENT_ENERGY_LAUNCHER;
        else if (strcmp(cls, "trigger_portal_catcher") == 0 || strcmp(cls, "prop_energy_ball") == 0) kind = ENT_ENERGY_CATCHER;
        else if (strcmp(cls, "npc_portal_turret_floor") == 0) kind = ENT_TURRET;
        else if (strcmp(cls, "npc_rocket_turret") == 0) kind = ENT_ROCKET_TURRET;
        else if (strcmp(cls, "npc_security_camera") == 0) kind = ENT_SECURITY_CAMERA;
        else if (strcmp(cls, "env_portal_credits") == 0) kind = ENT_PORTAL_CREDITS;
        else if (strcmp(cls, "logic_choreographed_scene") == 0) kind = ENT_CHOREO_SCENE;
        else if (strcmp(cls, "env_texturetoggle") == 0) kind = ENT_TEXTURE_TOGGLE;
        else if (strcmp(cls, "point_clientcommand") == 0) kind = ENT_CLIENTCOMMAND;
        else if (strcmp(cls, "vgui_neurotoxin_countdown") == 0) kind = ENT_VGUI_SCREEN;
        else if (strcmp(cls, "info_target") == 0) kind = ENT_INFO_TARGET;
        else if (strcmp(cls, "phys_convert") == 0) kind = ENT_LOGIC_RELAY;
        else if (strcmp(cls, "info_overlay_accessor") == 0 && name[0] && ovMat[0]) {
            if (strstr(ovMat, "indicator_lights") || strstr(ovMat, "signage_doorstate")) {
                kind = ENT_OVERLAY_ACCESSOR;
            } else continue;
        } else if (strcmp(cls, "ambient_generic") == 0) {
            if (strstr(soundMsg, "toilet") || strstr(name, "toilet") ||
                strstr(soundMsg, "button_") || strstr(name, "chime")) {
                kind = ENT_AMBIENT_GENERIC;
            } else continue;
        }
        else continue;

        if (g_entCount >= MAX_ENTITIES) continue;
        Entity* e = &g_ents[g_entCount++];
        *e = tmp;
        e->used = true;
        e->kind = kind;
        e->enabled = (startDisabled == 0);
        e->templatePoolIdx = -1;
        e->overlayIdx = -1;
        e->lastTouchEnt = -1;
        if (tmpNumOuts > 0 && g_outPoolCount + tmpNumOuts <= MAX_OUT_POOL) {
            e->firstOutput = g_outPoolCount;
            e->numOutputs = tmpNumOuts;
            memcpy(&g_outPool[g_outPoolCount], tmpOuts, (size_t)tmpNumOuts * sizeof(EntOutput));
            g_outPoolCount += tmpNumOuts;
        } else {
            e->firstOutput = 0;
            e->numOutputs = 0;
        }
        strncpy(e->classname, cls, sizeof(e->classname) - 1);
        strncpy(e->targetname, name, sizeof(e->targetname) - 1);
        strncpy(e->nextMap, nextMap, sizeof(e->nextMap) - 1);
        strncpy(e->target, target, sizeof(e->target) - 1);
        strncpy(e->altTarget, altTarget, sizeof(e->altTarget) - 1);
        strncpy(e->parentName, parentName, sizeof(e->parentName) - 1);
        if (kind == ENT_POINT_TEMPLATE && hasTplNames && s_tplPoolCount < MAX_TEMPLATE_POOLS) {
            e->templatePoolIdx = s_tplPoolCount++;
            memcpy(s_tplPools[e->templatePoolIdx].names, tplNames, sizeof(tplNames));
        }
        if (kind == ENT_OVERLAY_ACCESSOR && g_overlayQuadCount < MAX_OVERLAY_QUADS) {
            int oi = g_overlayQuadCount++;
            OverlayQuad* oq = &g_overlayQuads[oi];
            oq->used = true;
            oq->entIdx = (int)(e - g_ents);
            for (int k = 0; k < 4; k++) {
                oq->p[k] = v3_add(bOrigin, v3_add(v3_mul(bU, uvPts[k].x), v3_add(v3_mul(bV, uvPts[k].y), v3_mul(bN, 0.9f))));
            }
            // Source overlay UV ordering matches Bsp.cs: us={u0,u0,u1,u1}, vs={v0,v1,v1,v0}
            oq->u[0] = startU; oq->v[0] = 1.0f - startV;
            oq->u[1] = startU; oq->v[1] = 1.0f - endV;
            oq->u[2] = endU;   oq->v[2] = 1.0f - endV;
            oq->u[3] = endU;   oq->v[3] = 1.0f - startV;
            char altName[112];
            snprintf(altName, sizeof(altName), "%s_f1", ovMat);
            for (char* q = altName; *q; q++) {
                if (*q == '\\') *q = '/';
                *q = (char)tolower((unsigned char)*q);
            }
            oq->altTex = tex_load(altName);
            e->overlayIdx = oi;
        }
        if (kind == ENT_AMBIENT_GENERIC && soundMsg[0]) {
            strncpy(e->sceneBase, soundMsg, sizeof(e->sceneBase) - 1);
        } else if (sceneFile[0]) {
            const char* slash = strrchr(sceneFile, '/');
            const char* bslash = strrchr(sceneFile, '\\');
            const char* base = sceneFile;
            if (slash && slash + 1 > base) base = slash + 1;
            if (bslash && bslash + 1 > base) base = bslash + 1;
            int bi = 0;
            while (base[bi] && base[bi] != '.' && bi < 47) {
                e->sceneBase[bi] = (char)tolower((unsigned char)base[bi]);
                bi++;
            }
            e->sceneBase[bi] = 0;
        }
        e->parentIdx = -1;
        e->origin = origin;
        e->baseOrigin = origin;
        e->angles = angles;
        e->baseAngles = angles;
        e->skin = skin;
        e->spawnflags = spawnflags;
        e->isRotating = (strcmp(cls, "func_door_rotating") == 0 || strcmp(cls, "prop_door_rotating") == 0);
        e->rotDist = hasRotDist ? rotDist : (e->isRotating ? 90.0f : 0.0f);
        e->isBreakable = (strcmp(cls, "func_breakable_surf") == 0);
        e->isGladosBody = (stricmp_p3(name, "glados_body") == 0);
        e->isRocketTube = (strncmp(name, "tube_model_", 11) == 0);
        e->isGladosCore = (strcmp(cls, "prop_glados_core") == 0);
        e->coreType = (int8_t)coreType;
        e->isFireHurt = (kind == ENT_TRIGGER_HURT && (dmgType & 8) != 0);
        if (e->isGladosCore) {
            e->isCube = true;
            // Official Valve glados_ball_reference.mdl skin families:
            // skin 0 = Morality (purple), 1 = Curiosity (yellow/orange), 2 = Anger (red), 3 = Cake/Intelligence (blue)
            if (coreType == 3)      e->skin = 0;
            else if (coreType == 0) e->skin = 1;
            else if (coreType == 1) e->skin = 2;
            else if (coreType == 2) e->skin = 3;
        }
        if (kind == ENT_ENERGY_LAUNCHER) {
            e->speed = maxSpeed > 10.0f ? maxSpeed : (minSpeed > 10.0f ? minSpeed : 220.0f);
            e->waitTime = ballRespawn > 0.2f ? ballRespawn : 2.0f;
            e->ballLife = (ballLife <= -0.5f) ? -1.0f : (ballLife > 1.0f ? ballLife : 12.0f);
            e->ballCount = ballCount > 0 ? ballCount : 1;
            e->timer = 0.5f; // fire quickly on room entry!
            if (spawnflags & 4096) e->enabled = false; // SF_COMBINE_BALL_LAUNCHER_START_DISABLED
        } else if (kind == ENT_ROCKET_TURRET) {
            e->timer = 2.0f;
            e->visible = true;
            e->solid = true;
            if (spawnflags & 1) e->enabled = false;
        } else if (kind == ENT_TRIGGER_GRAVITY) {
            e->speed = gravScale;
            e->visible = false;
            e->solid = false;
        } else if (kind == ENT_FUNC_ROTATING) {
            e->speed = fabsf(maxSpeed) > 0.5f ? maxSpeed : (fabsf(speed) > 0.5f ? speed : 100.0f);
            e->enabled = ((spawnflags & 1) != 0); // SF_BRUSH_ROTATE_START_ON
        } else if (kind == ENT_PATH_TRACK) {
            e->pathDisabled = ((spawnflags & 1) != 0);
        } else if (kind == ENT_ENTITY_MAKER) {
            e->speed = postSpawnSpeed;
            angles_to_basis(postSpawnDir.x, postSpawnDir.y, postSpawnDir.z, &e->moveDir, NULL, NULL);
        } else {
            e->speed = speed > 1.0f ? speed : (startspeed > 1.0f ? startspeed : 90.0f);
            e->waitTime = (kind == ENT_LOGIC_TIMER && refire > 0.1f) ? refire : wait;
        }
        if ((kind == ENT_TRIGGER_ONCE || kind == ENT_TRIGGER_MULTIPLE) && filterName[0] &&
            strstr(filterName, "missile") != NULL) {
            e->isMissileTrigger = true;
        } else if ((kind == ENT_TRIGGER_ONCE || kind == ENT_TRIGGER_MULTIPLE) && filterName[0] &&
            (strstr(filterName, "brain_ball") != NULL || strstr(filterName, "box") != NULL || strstr(filterName, "cube") != NULL)) {
            e->isBoxTrigger = true;
        } else if (kind == ENT_TRIGGER_MULTIPLE &&
            (strstr(filterName, "ball") != NULL || strstr(name, "ball_trap") != NULL)) {
            e->isBallCatcher = true;
        }
        e->portalId = portalTwo ? 1 : 0;
        e->counterVal = cInit;
        e->counterMax = (kind == ENT_LOGIC_COMPARE) ? compareVal : cMax;
        e->counterMin = cMin;
        e->canFirePortal1 = hasPortal1;
        e->canFirePortal2 = hasPortal2;
        e->motionDisabled = (kind == ENT_PROP_PHYSICS &&
                             ((spawnflags & 8) != 0 ||
                              (strcmp(cls, "func_physbox") == 0 && (spawnflags & 32768) != 0) ||
                              (strcmp(cls, "prop_ragdoll") == 0)));
        if (strcmp(cls, "prop_ragdoll") == 0 && (spawnflags & 16384)) {
            e->enabled = false;
        }
        e->saveKey = entity_compute_save_key(cls, name, origin);

        if (modelStr[0] == '*') {
            e->brushModel = atoi(modelStr + 1);
            if (e->brushModel > 0 && e->brushModel < g_map.numModels) {
                const P3SubModel* sm = &g_map.models[e->brushModel];
                Vec3 sz = v3_sub(sm->mx, sm->mn);
                e->halfExt = v3_mul(sz, 0.5f);
                e->bboxCenter = v3_mul(v3_add(sm->mn, sm->mx), 0.5f);
                Vec3 dir;
                angles_to_basis(movedir.x, movedir.y, movedir.z, &dir, NULL, NULL);
                e->moveDir = dir;
                if (movedist > 1.0f) e->moveDist = movedist;
                else e->moveDist = fabsf(dir.x) * sz.x + fabsf(dir.y) * sz.y + fabsf(dir.z) * sz.z - lip;
                if (e->moveDist < 0.5f) e->moveDist = 64.0f;
            }
            e->visible = (kind == ENT_FUNC_DOOR || kind == ENT_FUNC_MOVELINEAR || kind == ENT_FUNC_BRUSH ||
                          kind == ENT_FUNC_TRACKTRAIN || kind == ENT_FUNC_BUTTON || kind == ENT_TRIGGER_CLEANSER ||
                          kind == ENT_PROP_PHYSICS) && e->enabled && (rendermode != 10);
            e->solid = (kind == ENT_FUNC_DOOR || kind == ENT_FUNC_MOVELINEAR || kind == ENT_FUNC_BRUSH ||
                        kind == ENT_FUNC_TRACKTRAIN || kind == ENT_FUNC_BUTTON || kind == ENT_PROP_PHYSICS) &&
                       e->enabled && (solidVal != 0);
            if (kind == ENT_FUNC_DOOR && ((spawnflags & 8) || strstr(name, "flippy_turret_door") != NULL)) e->solid = false; // SF_DOOR_PASSABLE & coplanar flippy_turret_door backing (child func_brush holds the portalable panel!)
            if (kind == ENT_FUNC_TRACKTRAIN && ((spawnflags & 8) || strstr(name, "box_tube") || strstr(name, "box_tracktrain"))) e->solid = false;
            if (kind == ENT_FUNC_BRUSH && solidity == 1) e->solid = false;
            if (strstr(name, "stop_player_from_transitioning") != NULL ||
                strstr(name, "block_crazy_player_escaping_trap") != NULL ||
                strstr(name, "brush_block_crazy_player_with_box") != NULL ||
                stricmp_p3(name, "player_clip_glados") == 0) {
                e->enabled = false;
                e->solid = false;
                e->visible = false;
            }
            if (kind == ENT_FUNC_NOPORTAL && (spawnflags & 1)) e->enabled = false; // SF_START_INACTIVE (Ch 18 wedge!)
            if (kind == ENT_FUNC_DOOR && ((spawnflags & 1) || spawnpos == 1)) {
                e->progress = 1.0f;
                e->targetProg = 1.0f;
                e->origin = v3_add(e->baseOrigin, v3_mul(e->moveDir, e->moveDist));
            }
        } else if (modelStr[0] != 0) {
            e->model = model_load(modelStr);
            if (strstr(modelStr, "vert_door_upper") != NULL || strstr(modelStr, "vert_door_lower") != NULL) {
                // vert_door_upper/lower.p3d have their height baked along local +X (thickness along Z);
                // pitch +90 deg stands them upright and flush inside vert_door_frame.mdl in escape_01 & escape_02!
                e->angles.x += 90.0f;
                e->baseAngles.x += 90.0f;
            }
            e->lodClass = (kind == ENT_PROP_PHYSICS || kind == ENT_FUNC_DOOR || parentName[0] != 0 ||
                           strstr(modelStr, "piston") != NULL || strstr(modelStr, "crusher") != NULL)
                          ? 0 : classify_prop_lod(modelStr, kind == ENT_TURRET);
            e->cluster = -1;
            e->visible = (e->model != NULL) && e->enabled && (rendermode != 10);
            e->solid = (solidVal != 0) && (kind == ENT_PROP_PHYSICS || kind == ENT_TURRET || kind == ENT_PROP_STATIC) &&
                       (strcmp(cls, "prop_ragdoll") != 0);
            if (e->model) {
                if (kind == ENT_PROP_PHYSICS) {
                    update_phys_prop_bounds(e);
                } else {
                    e->halfExt = v3_mul(v3_sub(e->model->mx, e->model->mn), 0.5f);
                    e->bboxCenter = v3_mul(v3_add(e->model->mn, e->model->mx), 0.5f);
                    if (e->halfExt.x < 6) e->halfExt.x = 10;
                    if (e->halfExt.y < 6) e->halfExt.y = 10;
                    if (e->halfExt.z < 6) e->halfExt.z = 10;
                }
                // Only cache static single-cluster PVS for small stationary unparented prop_dynamic models!
                // Moving/parented/physics/large props (pistons, doors, cubes, elevators, GLaDOS) stay cluster=-1!
                if (kind == ENT_PROP_DYNAMIC && !parentName[0] &&
                    strstr(modelStr, "piston") == NULL && strstr(modelStr, "crusher") == NULL &&
                    e->halfExt.x <= 64.0f && e->halfExt.y <= 64.0f && e->halfExt.z <= 64.0f) {
                    e->cluster = (int16_t)map_point_cluster(v3_add(origin, e->bboxCenter));
                }
            } else {
                e->halfExt = v3(14, 14, 14);
                e->bboxCenter = v3(0, 0, 0);
            }
            if (kind == ENT_PROP_PHYSICS && e->model && strstr(modelStr, "handrail") != NULL) {
                bool isSloped = (strstr(modelStr, "singlerise") != NULL || strstr(modelStr, "SingleRise") != NULL);
                bool isTilted = (fabsf(angles.x) > 5.0f || fabsf(angles.z) > 5.0f);
                if (isSloped || isTilted) {
                    e->solid = false;
                } else if (e->motionDisabled) {
                    Vec3 wMin, wMax;
                    compute_model_world_bounds(e->model, origin, angles, &wMin, &wMax);
                    Vec3 sz = v3_sub(wMax, wMin);
                    if (sz.x < 4.0f) { wMin.x -= 1.5f; wMax.x += 1.5f; }
                    if (sz.y < 4.0f) { wMin.y -= 1.5f; wMax.y += 1.5f; }
                    e->hasPropCollider = true;
                    e->isGrate = true;
                    e->colMin = wMin;
                    e->colMax = wMax;
                    e->solid = true;
                }
            }
            if (strstr(modelStr, "metal_box") || strstr(modelStr, "cube") || strcmp(cls, "prop_glados_core") == 0) {
                e->isCube = true;
                e->halfExt = v3(18, 18, 18);
                e->bboxCenter = v3(0, 0, 0);
            } else if (kind == ENT_PROP_PHYSICS && !e->isGladosCore) {
                // Match Source SF_PHYSPROP_START_ASLEEP: decorative BTS/office props rest until bumped/grabbed
                e->sleeping = true;
            }
            if (kind == ENT_PROP_DYNAMIC && strstr(modelStr, "broken") == NULL &&
                (strstr(modelStr, "box_dropper_cover") || strstr(name, "box_dropper_model_cover"))) {
                e->isDropperCover = true;
                // Closed iris petals hold the queued cube inside the dropper chute until SetAnimation,open!
                e->hasPropCollider = true;
                e->colMin = v3_add(origin, v3(-40.0f, -40.0f, -4.0f));
                e->colMax = v3_add(origin, v3( 40.0f,  40.0f,  6.0f));
                e->solid = true;
            }
            if (strstr(modelStr, "bed_cover") || stricmp_p3(name, "bed_cover") == 0) {
                e->isBedCover = true;
            }
            if (strstr(modelStr, "round_elevator_body")) {
                e->isElevatorBody = true;
                e->solid = true;
            }
            if (strstr(modelStr, "round_elevator_doors")) {
                e->isElevatorDoor = true;
                e->solid = true;
            }
            if (strstr(modelStr, "aperturedoor") || strstr(name, "incinerator_door")) {
                e->isIncineratorDoor = true;
                if (solidVal != 0 && e->model) {
                    Vec3 fwd, right, up;
                    angles_to_basis(angles.x, angles.y, angles.z, &fwd, &right, &up);
                    Vec3 left = v3_neg(right);
                    Vec3 wMin = v3(1e9f, 1e9f, 1e9f), wMax = v3(-1e9f, -1e9f, -1e9f);
                    for (int cx = 0; cx < 2; cx++)
                        for (int cy = 0; cy < 2; cy++)
                            for (int cz = 0; cz < 2; cz++) {
                                float lx = cx ? e->model->mx.x : e->model->mn.x;
                                float ly = cy ? e->model->mx.y : e->model->mn.y;
                                float lz = cz ? e->model->mx.z : e->model->mn.z;
                                Vec3 wp = v3_add(origin, v3_add(v3_mul(fwd, lx), v3_add(v3_mul(left, ly), v3_mul(up, lz))));
                                wMin = v3_min(wMin, wp);
                                wMax = v3_max(wMax, wp);
                            }
                    e->hasPropCollider = true;
                    e->colMin = wMin;
                    e->colMax = wMax;
                    e->solid = true;
                }
            }
            if (kind == ENT_FUNC_DOOR && e->model) {
                // prop_door_rotating (office/BTS swinging doors in Ch 18, Ch 19, Escape 01/02)
                e->locked = ((spawnflags & 2048) != 0);
                Vec3 fwd, right, up;
                angles_to_basis(angles.x, angles.y, angles.z, &fwd, &right, &up);
                Vec3 left = v3_neg(right);
                Vec3 wMin = v3(1e9f, 1e9f, 1e9f), wMax = v3(-1e9f, -1e9f, -1e9f);
                for (int cx = 0; cx < 2; cx++)
                    for (int cy = 0; cy < 2; cy++)
                        for (int cz = 0; cz < 2; cz++) {
                            float lx = cx ? e->model->mx.x : e->model->mn.x;
                            float ly = cy ? e->model->mx.y : e->model->mn.y;
                            float lz = cz ? e->model->mx.z : e->model->mn.z;
                            Vec3 wp = v3_add(origin, v3_add(v3_mul(fwd, lx), v3_add(v3_mul(left, ly), v3_mul(up, lz))));
                            wMin = v3_min(wMin, wp);
                            wMax = v3_max(wMax, wp);
                        }
                // Pad ultra-thin 2-unit door leaf so player trace never tunnels through closed door
                if (wMax.x - wMin.x < 8.0f) { wMin.x -= 3.0f; wMax.x += 3.0f; }
                if (wMax.y - wMin.y < 8.0f) { wMin.y -= 3.0f; wMax.y += 3.0f; }
                e->hasPropCollider = true;
                e->colMin = wMin;
                e->colMax = wMax;
                if ((spawnflags & 1) || spawnpos == 1 || spawnpos == 2 || spawnpos == 3) {
                    float openFrac = (spawnpos == 3) ? 0.45f : 1.0f;
                    e->progress = openFrac;
                    e->targetProg = openFrac;
                    float ang = e->rotDist * openFrac * ((spawnflags & 2) ? -1.0f : 1.0f);
                    e->angles.y = e->baseAngles.y + ang;
                    e->solid = false;
                } else {
                    e->solid = true;
                }
            }
            if (strstr(modelStr, "radio_reference") || stricmp_p3(name, "radio") == 0) {
                e->isRadio = true;
            }
            if (strstr(modelStr, "toilet_body") || stricmp_p3(name, "toilet_body") == 0) {
                e->isToilet = true;
            }
            if (e->model && solidVal != 0 && (kind == ENT_PROP_STATIC || kind == ENT_PROP_DYNAMIC) &&
                !parentName[0] && !e->isElevatorBody && !e->isDropperCover &&
                !strstr(modelStr, "door") && !strstr(modelStr, "frame") && !strstr(modelStr, "dropper") &&
                !strstr(modelStr, "sign") && !strstr(modelStr, "clock") && !strstr(modelStr, "camera") &&
                !strstr(modelStr, "light") && !strstr(modelStr, "lamp") && !strstr(modelStr, "tube") &&
                !strstr(modelStr, "pipe") && !strstr(modelStr, "cable") && !strstr(modelStr, "elevator") &&
                !strstr(modelStr, "fizzler") && !strstr(modelStr, "cleanser") && !strstr(modelStr, "catcher") &&
                !strstr(modelStr, "launcher") && !strstr(modelStr, "rail") && !strstr(modelStr, "stair") &&
                !strstr(modelStr, "lift") && !strstr(modelStr, "platform") && !strstr(modelStr, "piston") &&
                !strstr(modelStr, "fan") && !strstr(modelStr, "glados") && !strstr(modelStr, "ladder")) {
                Vec3 fwd, right, up;
                angles_to_basis(angles.x, angles.y, angles.z, &fwd, &right, &up);
                Vec3 left = v3_neg(right);
                Vec3 wMin = v3(1e9f, 1e9f, 1e9f), wMax = v3(-1e9f, -1e9f, -1e9f);
                for (int cx = 0; cx < 2; cx++)
                    for (int cy = 0; cy < 2; cy++)
                        for (int cz = 0; cz < 2; cz++) {
                            float lx = cx ? e->model->mx.x : e->model->mn.x;
                            float ly = cy ? e->model->mx.y : e->model->mn.y;
                            float lz = cz ? e->model->mx.z : e->model->mn.z;
                            Vec3 wp = v3_add(origin, v3_add(v3_mul(fwd, lx), v3_add(v3_mul(left, ly), v3_mul(up, lz))));
                            wMin = v3_min(wMin, wp);
                            wMax = v3_max(wMax, wp);
                        }
                Vec3 sz = v3_sub(wMax, wMin);
                if (sz.x > 10.0f && sz.y > 10.0f && sz.z > 6.0f && sz.x < 180.0f && sz.y < 180.0f && sz.z < 120.0f) {
                    e->hasPropCollider = true;
                    e->colMin = wMin;
                    e->colMax = wMax;
                    e->solid = true;
                }
            }
        } else {
            e->halfExt = v3(20, 20, 20);
            if (kind == ENT_WEAPON_PORTALGUN) {
                e->model = model_load("models/weapons/w_portalgun.mdl");
                if (!e->model) e->model = model_load("models/weapons/v_portalgun.mdl");
                e->enabled = true;
                e->visible = true;
                e->cluster = -1; // Never PVS-culled while sitting on the pedestal!
            } else if (kind == ENT_TURRET) {
                e->model = model_load("models/props/turret_01.mdl");
                if (!e->model) e->model = model_load("models/props_bts/bts_turret.mdl");
                e->lodClass = 0;
                e->cluster = (int16_t)map_point_cluster(v3_add(origin, v3(0.0f, 0.0f, 24.0f)));
                e->visible = (e->model != NULL) && e->enabled;
                e->solid = true;
                e->sleeping = true;
                e->timer = 0.35f;
                e->turretScanTimer = (float)((g_entCount - 1) & 7) * 0.015f;
                e->turretLaserTimer = (float)((g_entCount - 1) & 7) * 0.03f;
                // Graveyard / pre-knocked turrets (escape_01 spawnflags 64 or tilted angles) start already disabled
                if (fabsf(angles.x) > 25.0f || fabsf(angles.z) > 25.0f || (spawnflags & 64) != 0) {
                    e->tipped = true;
                    e->halfExt = v3(16.0f, 16.0f, 14.0f);
                    e->bboxCenter = v3(0.0f, 0.0f, 14.0f);
                } else {
                    e->halfExt = v3(14.0f, 14.0f, 32.0f);
                    e->bboxCenter = v3(0.0f, 0.0f, 34.0f);
                }
            } else if (kind == ENT_ROCKET_TURRET) {
                e->model = model_load("models/props_bts/rocket_sentry.mdl");
                if (!e->model) e->model = model_load("models/props_bts/bts_turret.mdl");
                if (!e->model) e->model = model_load("models/props/turret_01.mdl");
                e->visible = (e->model != NULL);
                e->halfExt = v3(20, 20, 32);
                e->bboxCenter = v3(0, 0, 32);
            } else if (kind == ENT_SECURITY_CAMERA) {
                e->model = model_load("models/props/security_camera.mdl");
                if (!e->model) e->model = model_load("models/props/security_camera_prop_reference.mdl");
                e->enabled = true;
                e->visible = (e->model != NULL);
                e->cluster = -1;
                e->halfExt = v3(12, 12, 12);
                e->bboxCenter = v3(0, 0, 0);
            } else if (e->isGladosCore) {
                e->model = model_load("models/props_bts/glados_ball_reference.mdl");
                e->visible = true;
                e->halfExt = v3(14, 14, 14);
            }
        }

        if (kind == ENT_PROP_PORTAL && activated) {
            portal_place_direct(e->portalId, e->origin, e->angles.x, e->angles.y, e->angles.z);
        }
    }

    // Hide entities referenced by point_template (all 16 slots!).
    // Fix Chamber 13 (testchmb_a_08): when a single-slot template shares a targetname with a second
    // world cube far away (e.g. "box" at (-470,218,281) vs template "box" at (-83,-290,193)), only hide
    // the closest entity to the point_template so the starting platform cube stays visible & playable!
    for (int i = 0; i < g_entCount; i++) {
        if (!g_ents[i].used || g_ents[i].kind != ENT_POINT_TEMPLATE || g_ents[i].templatePoolIdx < 0) continue;
        const TemplatePool* pool = &s_tplPools[g_ents[i].templatePoolIdx];
        int nonEmpty = 0;
        for (int t = 0; t < 16; t++) if (pool->names[t][0]) nonEmpty++;
        for (int t = 0; t < 16; t++) {
            if (!pool->names[t][0]) continue;
            if (nonEmpty == 1) {
                int matchCnt = 0, closestIdx = -1;
                float bestD = 1e9f;
                for (int j = 0; j < g_entCount; j++) {
                    if (j != i && g_ents[j].used && wildcard_match(pool->names[t], g_ents[j].targetname)) {
                        matchCnt++;
                        float d = v3_dist(g_ents[j].origin, g_ents[i].origin);
                        if (d < bestD) { bestD = d; closestIdx = j; }
                    }
                }
                if (matchCnt > 1 && closestIdx >= 0) {
                    g_ents[closestIdx].isTemplate = true;
                    g_ents[closestIdx].visible = false;
                    continue;
                }
            }
            for (int j = 0; j < g_entCount; j++) {
                if (j != i && g_ents[j].used && wildcard_match(pool->names[t], g_ents[j].targetname)) {
                    g_ents[j].isTemplate = true;
                    g_ents[j].visible = false;
                }
            }
        }
    }

    // Resolve parentname links (snapshot parent's Hammer-authored baseOrigin/baseAngles so SF_DOOR_START_OPEN
    // doors like Chamber 00's door_left_a00/door_right_a00 immediately open their visual door halves cleanly!)
    for (int i = 0; i < g_entCount; i++) {
        if (!g_ents[i].used || !g_ents[i].parentName[0]) continue;
        for (int j = 0; j < g_entCount; j++) {
            if (j != i && g_ents[j].used && stricmp_p3(g_ents[j].targetname, g_ents[i].parentName) == 0) {
                g_ents[i].parentIdx = j;
                g_ents[i].parentBaseOrigin = g_ents[j].baseOrigin;
                g_ents[i].parentBaseAngles = g_ents[j].baseAngles;
                break;
            }
        }
    }
    // Source CFuncTrackTrain::Spawn() places elevators at their initial stop target (p4 for entrance
    // elevators in Ch 02..19, and p0 for Ch 09's descending exit elevator a05_a06_elevator_body!).
    for (int i = 0; i < g_entCount; i++) {
        Entity* trn = &g_ents[i];
        if (!trn->used || trn->kind != ENT_FUNC_TRACKTRAIN || !trn->target[0]) continue;
        if (!strstr(trn->targetname, "elevator") && stricmp_p3(trn->targetname, "body") != 0) continue;
        bool isP4 = (strstr(trn->target, "p4") != NULL || strstr(trn->target, "P4") != NULL);
        bool isP0 = (strstr(trn->target, "p0") != NULL || strstr(trn->target, "P0") != NULL);
        if (!isP4 && !isP0) continue;
        Entity* pt = find_path_track_by_name(trn->target);
        if (pt && pt->origin.z > trn->origin.z + 100.0f) {
            trn->origin = pt->origin;
            trn->targetProg = 0.0f;
            if (isP0) {
                // Seal Chamber 09's exit shaft doorway (a05-a06_block_crazy_player) while the cab is above
                // so the player can NEVER fall down the shaft hole before the elevator arrives at p1!
                for (int b = 0; b < g_entCount; b++) {
                    if (g_ents[b].used && stricmp_p3(g_ents[b].targetname, "a05-a06_block_crazy_player") == 0) {
                        g_ents[b].enabled = true;
                        g_ents[b].solid = true;
                    }
                }
            } else {
                float dx = trn->origin.x - g_player.spawnPos.x;
                float dy = trn->origin.y - g_player.spawnPos.y;
                bool playerInside = (dx * dx + dy * dy < 96.0f * 96.0f && fabsf((trn->origin.z - 39.0f) - g_player.spawnPos.z) < 96.0f);
                if (playerInside) {
                    for (int c = 0; c < g_entCount; c++) {
                        if (g_ents[c].used && g_ents[c].parentIdx == i && g_ents[c].isElevatorDoor) {
                            g_ents[c].visible = false;
                            g_ents[c].solid = false;
                        }
                    }
                }
            }
        }
    }

    // Source CFuncTrackTrain::Spawn() also teleports off-map parked tracktrains (e.g. Ch 19's rail_cart_lab2,
    // authored 3,502u underground away from rail_track_lab2_1!) straight to their initial path_track!
    for (int i = 0; i < g_entCount; i++) {
        Entity* trn = &g_ents[i];
        if (!trn->used || trn->isTemplate || trn->kind != ENT_FUNC_TRACKTRAIN || !trn->target[0]) continue;
        if (strstr(trn->targetname, "elevator") || stricmp_p3(trn->targetname, "body") == 0) continue;
        Entity* pt = find_path_track_by_name(trn->target);
        if (pt && v3_dist(trn->origin, pt->origin) > 512.0f) {
            trn->origin = pt->origin;
            trn->targetProg = 0.0f;
            if (pt->target[0]) {
                strncpy(trn->target, pt->target, sizeof(trn->target) - 1);
                trn->target[sizeof(trn->target) - 1] = 0;
            }
        }
    }

    // Build compact collider, parent, and physics lists before floor check & frame 0!
    rebuild_fast_indices();

    // Sync initial child transforms (e.g. doors starting open with spawnflags & 1 & snapped entrance elevators!) before frame 0!
    entity_sync_parents();

    // Place player squarely inside the entrance elevator cab if info_player_start was authored just outside its doorway
    for (int i = 0; i < g_entCount; i++) {
        Entity* trn = &g_ents[i];
        if (!trn->used || trn->kind != ENT_FUNC_TRACKTRAIN || !trn->target[0]) continue;
        if (!strstr(trn->targetname, "elevator") && stricmp_p3(trn->targetname, "body") != 0) continue;
        if (!strstr(trn->target, "p4") && !strstr(trn->target, "P4")) continue;
        Entity* body = NULL;
        for (int c = 0; c < g_entCount; c++) {
            if (g_ents[c].used && g_ents[c].parentIdx == i && g_ents[c].isElevatorBody) { body = &g_ents[c]; break; }
        }
        if (!body) continue;
        float dx = g_player.spawnPos.x - body->origin.x;
        float dy = g_player.spawnPos.y - body->origin.y;
        float dxy = sqrtf(dx * dx + dy * dy);
        if (dxy >= 48.0f && dxy <= 360.0f && fabsf((body->origin.z + 36.0f) - g_player.spawnPos.z) < 96.0f) {
            float faceYaw = atan2f(dy, dx) * (180.0f / P3_PI);
            g_player.spawnPos = v3(body->origin.x, body->origin.y, body->origin.z + 36.0f);
            g_player.pos = g_player.checkpointPos = g_player.spawnPos;
            g_player.spawnYaw = g_player.yaw = g_player.checkpointYaw = faceYaw;
            for (int c = 0; c < g_entCount; c++) {
                if (g_ents[c].used && g_ents[c].parentIdx == i && g_ents[c].isElevatorDoor) {
                    g_ents[c].visible = false;
                    g_ents[c].solid = false;
                }
            }
            break;
        }
    }

    // Universal entrance-elevator snap: if player spawns in mid-air at the top of an entrance elevator shaft
    // (like Chamber 10 testchmb_a_06!), snap the entrance elevator cab up to the top stop with doors open!
    {
        TraceResult floorChk = map_trace_box(g_player.spawnPos, v3_sub(g_player.spawnPos, v3(0, 0, 80.0f)),
                                             v3(15.0f, 15.0f, 34.0f), MASK_PLAYERSOLID, false);
        if (floorChk.fraction >= 1.0f) {
            for (int i = 0; i < g_entCount; i++) {
                Entity* trn = &g_ents[i];
                if (!trn->used || trn->kind != ENT_FUNC_TRACKTRAIN) continue;
                float dx = trn->origin.x - g_player.spawnPos.x;
                float dy = trn->origin.y - g_player.spawnPos.y;
                if (dx * dx + dy * dy < 96.0f * 96.0f && trn->origin.z < g_player.spawnPos.z - 64.0f) {
                    Vec3 bestPos = v3(trn->origin.x, trn->origin.y, g_player.spawnPos.z + 39.0f);
                    float bestDiff = 1e9f;
                    for (int k = 0; k < g_entCount; k++) {
                        const Entity* pt = &g_ents[k];
                        if (!pt->used || pt->kind != ENT_PATH_TRACK) continue;
                        float px = pt->origin.x - trn->origin.x;
                        float py = pt->origin.y - trn->origin.y;
                        if (px * px + py * py < 64.0f * 64.0f && pt->origin.z > trn->origin.z + 100.0f) {
                            float dz = fabsf((pt->origin.z - 39.0f) - g_player.spawnPos.z);
                            if (dz < bestDiff) { bestDiff = dz; bestPos = pt->origin; }
                        }
                    }
                    Vec3 delta = v3_sub(bestPos, trn->origin);
                    trn->origin = bestPos;
                    trn->targetProg = 0.0f;
                    for (int c = 0; c < g_entCount; c++) {
                        if (g_ents[c].used && g_ents[c].parentIdx == i) {
                            g_ents[c].origin = v3_add(g_ents[c].origin, delta);
                            if (g_ents[c].isElevatorDoor) {
                                g_ents[c].visible = false;
                                g_ents[c].solid = false;
                            }
                        }
                    }
                    break;
                }
            }
        }
    }

    // Trigger Chell's relaxation-vault wake-up camera animation on New Game (Chamber 00)
    if (strncmp(g_map.name, "testchmb_a_00", 13) == 0) {
        g_wakeupTimer = 2.4f;
    }

    // Fire logic_auto OnMapSpawn / OnNewGame / OnMapTransition
    for (int i = 0; i < g_entCount; i++) {
        if (g_ents[i].used && g_ents[i].kind == ENT_LOGIC_AUTO) {
            entity_fire_output(&g_ents[i], "OnMapSpawn");
            entity_fire_output(&g_ents[i], "OnNewGame");
            entity_fire_output(&g_ents[i], "OnMapTransition");
        }
    }
}

static bool aabb_overlap(Vec3 aPos, Vec3 aExt, Vec3 bPos, Vec3 bExt) {
    return fabsf(aPos.x - bPos.x) <= (aExt.x + bExt.x) &&
           fabsf(aPos.y - bPos.y) <= (aExt.y + bExt.y) &&
           fabsf(aPos.z - bPos.z) <= (aExt.z + bExt.z);
}

static Vec3 brush_center(const Entity* e) {
    if (e->brushModel > 0 && e->brushModel < g_map.numModels) {
        const P3SubModel* sm = &g_map.models[e->brushModel];
        Vec3 localC = v3_mul(v3_add(sm->mn, sm->mx), 0.5f);
        if (fabsf(e->angles.x) > 0.1f || fabsf(e->angles.y) > 0.1f || fabsf(e->angles.z) > 0.1f) {
            localC = rotate_vec_by_angles(e->angles, localC);
        }
        return v3_add(e->origin, localC);
    }
    return e->origin;
}

static void trace_aabb_slab(Vec3 mn, Vec3 mx, Vec3 start, Vec3 end, Vec3 halfExt, int entIdx, TraceResult* tr) {
    Vec3 emin = v3_sub(mn, halfExt);
    Vec3 emax = v3_add(mx, halfExt);
    float tEnter = -1.0f, tLeave = 1.0f;
    bool startOut = false, getOut = false;
    Vec3 hitNorm = v3(0, 0, 1);

    const float sc[3] = { start.x, start.y, start.z };
    const float ec[3] = { end.x, end.y, end.z };
    const float mnc[3] = { emin.x, emin.y, emin.z };
    const float mxc[3] = { emax.x, emax.y, emax.z };

    for (int axis = 0; axis < 3; axis++) {
        for (int sgn = -1; sgn <= 1; sgn += 2) {
            float d1 = (sgn > 0) ? (sc[axis] - mxc[axis]) : (mnc[axis] - sc[axis]);
            float d2 = (sgn > 0) ? (ec[axis] - mxc[axis]) : (mnc[axis] - ec[axis]);
            if (d1 > 0.0f) startOut = true;
            if (d2 > 0.0f) getOut = true;
            if (d1 > 0.0f && d2 >= d1) return;
            if (d1 <= 0.0f && d2 <= 0.0f) continue;
            if (d1 > d2) {
                float f = (d1 - 0.03125f) / (d1 - d2);
                if (f > tEnter) {
                    tEnter = f;
                    hitNorm = v3(axis == 0 ? (float)sgn : 0.0f,
                                 axis == 1 ? (float)sgn : 0.0f,
                                 axis == 2 ? (float)sgn : 0.0f);
                }
            } else {
                float f = (d1 + 0.03125f) / (d1 - d2);
                if (f < tLeave) tLeave = f;
            }
        }
    }
    if (!startOut) {
        tr->startSolid = true;
        if (!getOut) tr->allSolid = true;
        return;
    }
    if (tEnter < tLeave && tEnter > -1.0f && tEnter < tr->fraction) {
        if (tEnter < 0.0f) tEnter = 0.0f;
        tr->fraction = tEnter;
        tr->normal = hitNorm;
        tr->hitEnt = entIdx;
        tr->hitMat = -1;
    }
}

bool entity_get_radio_pos(Vec3* outPos) {
    for (int i = 0; i < g_entCount; i++) {
        if (g_ents[i].used && g_ents[i].isRadio) {
            if (outPos) *outPos = g_ents[i].origin;
            return true;
        }
    }
    return false;
}

void entity_trace_brushes(Vec3 start, Vec3 end, Vec3 halfExt, uint32_t mask, bool checkPortalCarve, TraceResult* tr) {
    Vec3 tMin = v3_sub(v3_min(start, end), halfExt);
    Vec3 tMax = v3_add(v3_max(start, end), halfExt);

    for (int si = 0; si < s_solidEntCount; si++) {
        int i = s_solidEntIdx[si];
        const Entity* e = &g_ents[i];
        if (!e->used || e->isTemplate || !e->solid) continue;
        if (e->brushModel > 0 && (e->kind != ENT_PROP_PHYSICS || e->motionDisabled) && !e->held) {
            bool carveEnt = checkPortalCarve && (e->kind == ENT_FUNC_BRUSH);
            if (fabsf(e->angles.x) > 0.5f || fabsf(e->angles.y) > 0.5f || fabsf(e->angles.z) > 0.5f) {
                // Rotated brush entity (e.g. Ch 12/18/E1/E2 tilted panels): exact world-space SAT clipping
                // eliminates the phantom triangular "invisible floor" beak in front of 45/60-deg panels!
                Vec3 fwd, right, up;
                angles_to_basis(e->angles.x, e->angles.y, e->angles.z, &fwd, &right, &up);
                Vec3 left = v3_neg(right);
                TraceResult sub;
                memset(&sub, 0, sizeof(sub));
                sub.fraction = tr->fraction;
                sub.endpos = end;
                sub.hitMat = -1;
                sub.hitBrush = -1;
                sub.hitEnt = -1;
                map_trace_submodel_rotated(e->brushModel, e->origin, fwd, left, up, start, end, halfExt, mask, i, &sub);
                if (sub.startSolid || sub.fraction < tr->fraction) {
                    Vec3 wNorm = (v3_len2(sub.normal) > 1e-6f) ? v3_norm(sub.normal) : v3(0, 0, 0);
                    bool carved = false;
                    if (carveEnt && portal_both_active()) {
                        Vec3 wPos = sub.startSolid
                            ? start
                            : v3_add(start, v3_mul(v3_sub(end, start), sub.fraction));
                        carved = portal_rotated_ent_is_carved(i, wPos, halfExt, wNorm);
                    }
                    if (!carved) {
                        if (sub.startSolid) tr->startSolid = true;
                        if (sub.allSolid)   tr->allSolid = true;
                        if (sub.fraction < tr->fraction) {
                            tr->fraction = sub.fraction;
                            tr->normal = wNorm;
                            tr->hitMat = sub.hitMat;
                            tr->hitBrush = sub.hitBrush;
                            tr->hitEnt = sub.hitEnt;
                        }
                    }
                }
            } else {
                map_trace_submodel(e->brushModel, e->origin, start, end, halfExt, mask, i, carveEnt, tr);
            }
        } else if (e->isElevatorBody) {
            if (tMax.x < e->origin.x - 102.0f || tMin.x > e->origin.x + 102.0f ||
                tMax.y < e->origin.y - 102.0f || tMin.y > e->origin.y + 102.0f ||
                tMax.z < e->origin.z -  20.0f || tMin.z > e->origin.z + 154.0f) continue;
            // Solid floor slab + ceiling slab matching round_elevator_body.mdl (inner radius ~58u)
            Vec3 fMin = v3_add(e->origin, v3(-84.0f, -84.0f, -16.0f));
            Vec3 fMax = v3_add(e->origin, v3( 84.0f,  84.0f,  -2.0f));
            trace_aabb_slab(fMin, fMax, start, end, halfExt, i, tr);
            Vec3 cMin = v3_add(e->origin, v3(-84.0f, -84.0f, 134.0f));
            Vec3 cMax = v3_add(e->origin, v3( 84.0f,  84.0f, 150.0f));
            trace_aabb_slab(cMin, cMax, start, end, halfExt, i, tr);
            // Tight solid curved cab walls around the 3 closed sides (only doorway side open!)
            float rad = (e->angles.y + 135.0f) * P3_DEG2RAD;
            float dx = cosf(rad), dy = sinf(rad);
            int openSide = (fabsf(dx) >= fabsf(dy)) ? (dx >= 0 ? 0 : 1) : (dy >= 0 ? 2 : 3);
            if (openSide != 0) trace_aabb_slab(v3_add(e->origin, v3( 56, -78, 0)), v3_add(e->origin, v3( 78,  78, 138)), start, end, halfExt, i, tr);
            if (openSide != 1) trace_aabb_slab(v3_add(e->origin, v3(-78, -78, 0)), v3_add(e->origin, v3(-56,  78, 138)), start, end, halfExt, i, tr);
            if (openSide != 2) trace_aabb_slab(v3_add(e->origin, v3(-78,  56, 0)), v3_add(e->origin, v3( 78,  78, 138)), start, end, halfExt, i, tr);
            if (openSide != 3) trace_aabb_slab(v3_add(e->origin, v3(-78, -78, 0)), v3_add(e->origin, v3( 78, -56, 138)), start, end, halfExt, i, tr);
        } else if (e->isElevatorDoor && e->visible) {
            if (tMax.x < e->origin.x - 96.0f || tMin.x > e->origin.x + 96.0f ||
                tMax.y < e->origin.y - 96.0f || tMin.y > e->origin.y + 96.0f ||
                tMax.z < e->origin.z -  8.0f || tMin.z > e->origin.z + 120.0f) continue;
            float rad = (e->angles.y + 135.0f) * P3_DEG2RAD;
            float dx = cosf(rad), dy = sinf(rad);
            int openSide = (fabsf(dx) >= fabsf(dy)) ? (dx >= 0 ? 0 : 1) : (dy >= 0 ? 2 : 3);
            if (openSide == 0) trace_aabb_slab(v3_add(e->origin, v3( 52, -60, 0)), v3_add(e->origin, v3( 74,  60, 112)), start, end, halfExt, i, tr);
            if (openSide == 1) trace_aabb_slab(v3_add(e->origin, v3(-74, -60, 0)), v3_add(e->origin, v3(-52,  60, 112)), start, end, halfExt, i, tr);
            if (openSide == 2) trace_aabb_slab(v3_add(e->origin, v3(-60,  52, 0)), v3_add(e->origin, v3( 60,  74, 112)), start, end, halfExt, i, tr);
            if (openSide == 3) trace_aabb_slab(v3_add(e->origin, v3(-60, -74, 0)), v3_add(e->origin, v3( 60, -52, 112)), start, end, halfExt, i, tr);
        } else if (e->hasPropCollider) {
            if (e->isGrate && (mask & CONTENTS_GRATE) == 0) continue; // portals & turret lasers pass through physics handrails!
            if (tMax.x < e->colMin.x || tMin.x > e->colMax.x ||
                tMax.y < e->colMin.y || tMin.y > e->colMax.y ||
                tMax.z < e->colMin.z || tMin.z > e->colMax.z) continue;
            trace_aabb_slab(e->colMin, e->colMax, start, end, halfExt, i, tr);
        }
    }
    // Lightweight static prop colliders via compact list + instant AABB reject (skips 90%+ of Escape 02's 904 props!)
    for (int ci = 0; ci < s_solidStaticCount; ci++) {
        const StaticProp* sp = &g_staticProps[s_solidStaticIdx[ci]];
        if (sp->isGrate && (mask & CONTENTS_GRATE) == 0) continue; // portals & turret lasers pass through chainlink fences & handrails!
        if (tMax.x < sp->colMin.x || tMin.x > sp->colMax.x ||
            tMax.y < sp->colMin.y || tMin.y > sp->colMax.y ||
            tMax.z < sp->colMin.z || tMin.z > sp->colMax.z) continue;
        trace_aabb_slab(sp->colMin, sp->colMax, start, end, halfExt, -2, tr);
    }

    // Escape 02 GLaDOS Chamber static-prop stairs & bunker deck (glados_stairs.mdl & glados_bunker.mdl have no BSP brushes!)
    if (strncmp(g_map.name, "escape_02", 9) == 0 && (mask & MASK_SOLID) != 0 &&
        tMax.x >= 9100.0f && tMin.x <= 9680.0f && tMax.y >= 1000.0f && tMin.y <= 2000.0f &&
        tMax.z >= 376.0f && tMin.z <= 660.0f) {
        // 1. glados_stairs.mdl (pos 9392,1168,468 yaw 270): spiral stairs & circular deck matching hull
        static const float s_gladosStairs[][6] = {
            // Spiral steps (clockwise from (9216,1216) up to (9344,1376), z=384..512)
            { 9188, 1196, 380,  9268, 1246, 400 },
            { 9180, 1234, 380,  9260, 1272, 416 },
            { 9180, 1260, 380,  9260, 1296, 432 },
            { 9192, 1282, 380,  9272, 1318, 448 },
            { 9210, 1300, 380,  9288, 1338, 464 },
            { 9234, 1316, 380,  9312, 1356, 480 },
            { 9260, 1330, 380,  9340, 1378, 496 },
            { 9292, 1344, 380,  9372, 1400, 512 },
            // Full airtight circular catwalk deck around GLaDOS (z=486..512, prevents cores & Chell slipping through!)
            { 9320, 1300, 486,  9520, 1408, 512 },
            { 9436, 1244, 486,  9582, 1380, 512 },
            { 9452, 1084, 486,  9584, 1300, 512 },
            { 9436, 1004, 486,  9576, 1156, 512 },
            { 9236, 1004, 486,  9512, 1124, 512 },
            { 9184, 1052, 486,  9316, 1216, 512 },
            // 2. glados_bunker.mdl (pos 9265,1777,359 yaw 270 -> exact geometry from glados_bunker.p3d!):
            //    East staircase (Y=1918..1982 ONLY, rising from floor z=384 up to upper walkway z=508)
            { 9632, 1918, 380,  9660, 1982, 396 },
            { 9608, 1918, 380,  9636, 1982, 412 },
            { 9584, 1918, 380,  9612, 1982, 428 },
            { 9560, 1918, 380,  9588, 1982, 444 },
            { 9536, 1918, 380,  9564, 1982, 460 },
            { 9512, 1918, 380,  9540, 1982, 476 },
            { 9488, 1918, 380,  9516, 1982, 492 },
            { 9464, 1918, 380,  9492, 1982, 508 },
            // Upper back walkway + waist-high front railing + connecting bridge into circular button bunker
            { 9144, 1906, 486,  9472, 1982, 510 },
            { 9244, 1902, 508,  9472, 1914, 560 },
            { 9144, 1800, 486,  9252, 1912, 510 },
            // Circular button bunker floor & curved outer glass walls (no phantom deck/walls in empty SE air!)
            { 9146, 1656, 486,  9356, 1784, 510 },
            { 9176, 1624, 486,  9328, 1810, 510 },
            { 9176, 1614, 508,  9328, 1632, 648 }, // South front bunker glass wall
            { 9136, 1656, 508,  9154, 1796, 648 }, // West bunker glass wall
            { 9344, 1656, 508,  9362, 1776, 648 }, // East bunker glass wall
        };
        const int nSlabs = (int)(sizeof(s_gladosStairs) / sizeof(s_gladosStairs[0]));
        for (int si2 = 0; si2 < nSlabs; si2++) {
            Vec3 bmn = v3(s_gladosStairs[si2][0], s_gladosStairs[si2][1], s_gladosStairs[si2][2]);
            Vec3 bmx = v3(s_gladosStairs[si2][3], s_gladosStairs[si2][4], s_gladosStairs[si2][5]);
            if (tMax.x < bmn.x || tMin.x > bmx.x || tMax.y < bmn.y || tMin.y > bmx.y || tMax.z < bmn.z || tMin.z > bmx.z) continue;
            trace_aabb_slab(bmn, bmx, start, end, halfExt, -2, tr);
        }
    }
    // Escape 02 GLaDOS upper circular balcony, SE wing (Core #1 at z=1081), & thin flat glass catwalk to last core (8967,914,738)
    if (strncmp(g_map.name, "escape_02", 9) == 0 && (mask & MASK_SOLID) != 0 &&
        tMax.x >= 8680.0f && tMin.x <= 9840.0f && tMax.y >= 700.0f && tMin.y <= 1460.0f &&
        tMax.z >= 700.0f && tMin.z <= 1072.0f) {
        static const float s_gladosBalcony[][6] = {
            { 9184, 1312, 1042,  9504, 1440, 1060 }, // North ring
            { 9120, 1056, 1042,  9248, 1376, 1060 }, // West ring
            { 9184,  960, 1042,  9504, 1088, 1060 }, // South ring
            { 9440, 1056, 1042,  9600, 1376, 1060 }, // East ring
            { 9408,  928, 1042,  9632, 1088, 1060 }, // Ring-to-SE bridge
            { 9480,  704, 1042,  9848,  988, 1064 }, // SE upper wing (Core #1 landing pad!)
            // Thin flat 22u-wide blue glass catwalk from GLaDOS's SW side out to the last core (8967, 914, 738)
            { 9218,  903,  716,  9240, 1100,  724 }, // Connects south from GLaDOS toward core line
            { 8960,  903,  716,  9240,  925,  724 }, // Thin flat glass walkway straight to last core
        };
        const int nBal = (int)(sizeof(s_gladosBalcony) / sizeof(s_gladosBalcony[0]));
        for (int bi2 = 0; bi2 < nBal; bi2++) {
            Vec3 bmn = v3(s_gladosBalcony[bi2][0], s_gladosBalcony[bi2][1], s_gladosBalcony[bi2][2]);
            Vec3 bmx = v3(s_gladosBalcony[bi2][3], s_gladosBalcony[bi2][4], s_gladosBalcony[bi2][5]);
            if (tMax.x < bmn.x || tMin.x > bmx.x || tMax.y < bmn.y || tMin.y > bmx.y || tMax.z < bmn.z || tMin.z > bmx.z) continue;
            trace_aabb_slab(bmn, bmx, start, end, halfExt, -2, tr);
        }
    }
}

bool entity_brush_portalable(int entIdx) {
    if (entIdx < 0 || entIdx >= g_entCount) return true;
    const Entity* e = &g_ents[entIdx];
    // Reject invisible func_brush clip blockers (like block_crazy_player inside elevators!) and elevator cabs!
    if (e->kind != ENT_FUNC_BRUSH || !e->visible) return false;
    if (e->brushModel <= 0 || e->brushModel >= g_map.numModels) return false;
    if (g_map.models[e->brushModel].numChunks <= 0) return false;
    return true;
}

bool entity_in_noportal_volume(Vec3 p) {
    for (int ni = 0; ni < s_noportalCount; ni++) {
        const Entity* e = &g_ents[s_noportalIdx[ni]];
        if (!e->used || !e->enabled) continue;
        if (aabb_overlap(p, v3(4, 4, 4), brush_center(e), e->halfExt)) return true;
    }
    return false;
}

bool entity_ray_hits_fizzler(Vec3 a, Vec3 b) {
    for (int fi = 0; fi < s_fizzlerCount; fi++) {
        const Entity* e = &g_ents[s_fizzlerIdx[fi]];
        if (!e->used || !e->enabled) continue;
        Vec3 c = brush_center(e);
        Vec3 mn = v3_sub(c, e->halfExt), mx = v3_add(c, e->halfExt);
        float tmin = 0.0f, tmax = 1.0f;
        Vec3 d = v3_sub(b, a);
        const float ac[3] = {a.x, a.y, a.z}, dc[3] = {d.x, d.y, d.z};
        const float mnc[3] = {mn.x, mn.y, mn.z}, mxc[3] = {mx.x, mx.y, mx.z};
        bool hit = true;
        for (int k = 0; k < 3; k++) {
            if (fabsf(dc[k]) < 1e-6f) {
                if (ac[k] < mnc[k] || ac[k] > mxc[k]) { hit = false; break; }
            } else {
                float t1 = (mnc[k] - ac[k]) / dc[k], t2 = (mxc[k] - ac[k]) / dc[k];
                if (t1 > t2) { float tmp = t1; t1 = t2; t2 = tmp; }
                if (t1 > tmin) tmin = t1;
                if (t2 < tmax) tmax = t2;
                if (tmin > tmax) { hit = false; break; }
            }
        }
        if (hit) return true;
    }
    return false;
}

static void step_box_physics(Vec3* pos, Vec3* vel, Vec3 halfExt, float dt, uint32_t mask, bool* onGround, bool allowStep) {
    Vec3 remain = v3_mul(*vel, dt);
    *onGround = false;

    for (int iter = 0; iter < 3; iter++) {
        if (v3_len2(remain) < 1e-6f) break;
        Vec3 end = v3_add(*pos, remain);
        TraceResult tr = map_trace_box(*pos, end, halfExt, mask, true);

        if (tr.fraction > 0.0f) *pos = tr.endpos;
        if (tr.fraction >= 1.0f) break;

        if (tr.normal.z > 0.7f) *onGround = true;

        if (allowStep && fabsf(tr.normal.z) < 0.2f && (remain.x != 0 || remain.y != 0)) {
            Vec3 upStart = v3_add(*pos, v3(0, 0, 18.0f));
            TraceResult trUp = map_trace_box(*pos, upStart, halfExt, mask, true);
            Vec3 fwdEnd = v3_add(trUp.endpos, v3(remain.x, remain.y, 0));
            TraceResult trFwd = map_trace_box(trUp.endpos, fwdEnd, halfExt, mask, true);
            if (trFwd.fraction > tr.fraction + 0.05f) {
                Vec3 downEnd = v3_sub(trFwd.endpos, v3(0, 0, 20.0f));
                TraceResult trDown = map_trace_box(trFwd.endpos, downEnd, halfExt, mask, true);
                if (trDown.normal.z > 0.7f) {
                    *pos = trDown.endpos;
                    *onGround = true;
                    break;
                }
            }
        }

        float into = v3_dot(*vel, tr.normal);
        if (into < 0.0f) *vel = v3_sub(*vel, v3_mul(tr.normal, into));

        remain = v3_mul(remain, 1.0f - tr.fraction);
        float rInto = v3_dot(remain, tr.normal);
        if (rInto < 0.0f) remain = v3_sub(remain, v3_mul(tr.normal, rInto));
    }

    if (!(*onGround) && vel->z <= 10.0f) {
        TraceResult gr = map_trace_box(*pos, v3_sub(*pos, v3(0, 0, 2.5f)), halfExt, mask, true);
        if (gr.fraction < 1.0f && gr.normal.z > 0.7f) {
            *onGround = true;
            if (vel->z < 0.0f) vel->z = 0.0f;
            *pos = gr.endpos;
        }
    }
}

// Find best grabbable/usable entity along a ray segment (called both directly AND through active linked portals!)
static void find_usable_along_ray(Vec3 eye, Vec3 fwd, float maxDist, int* bestEnt, float* bestDist) {
    for (int i = 0; i < g_entCount; i++) {
        Entity* e = &g_ents[i];
        if (!e->used || e->isTemplate || !e->enabled) continue;
        bool usableDoor = (e->kind == ENT_FUNC_DOOR && (e->spawnflags & (256 | 8192)) != 0);
        bool usable = ((e->kind == ENT_PROP_PHYSICS && e->brushModel == 0) || e->kind == ENT_TURRET ||
                       e->kind == ENT_FUNC_BUTTON || usableDoor || e->isToilet);
        if (!usable) continue;
        Vec3 c = (e->brushModel > 0) ? brush_center(e) : v3_add(e->origin, e->bboxCenter);
        Vec3 to = v3_sub(c, eye);
        float d = v3_len(to);
        if (d < *bestDist && d < maxDist && d > 1.0f && v3_dot(to, fwd) / d > 0.68f) {
            *bestDist = d;
            *bestEnt = i;
        }
    }
}

static void record_safe_trail(Vec3 pos, float yaw) {
    if (s_safeTrailCount > 0) {
        int prevIdx = (s_safeTrailHead + MAX_SAFE_TRAIL - 1) % MAX_SAFE_TRAIL;
        if (v3_dist(s_safeTrail[prevIdx].pos, pos) < 32.0f) {
            s_safeTrail[prevIdx].pos = pos;
            s_safeTrail[prevIdx].yaw = yaw;
            return;
        }
    }
    s_safeTrail[s_safeTrailHead].pos = pos;
    s_safeTrail[s_safeTrailHead].yaw = yaw;
    s_safeTrailHead = (s_safeTrailHead + 1) % MAX_SAFE_TRAIL;
    if (s_safeTrailCount < MAX_SAFE_TRAIL) s_safeTrailCount++;
}

static bool is_exposed_to_live_turret(Vec3 pos) {
    if (g_turretCount <= 0) return false;
    Vec3 headPos = v3(pos.x, pos.y, pos.z + 24.0f);
    for (int pi = 0; pi < s_physEntCount; pi++) {
        const Entity* te = &g_ents[s_physEntIdx[pi]];
        if (!te->used || te->isTemplate || !te->enabled || te->kind != ENT_TURRET || te->tipped || te->held) continue;
        Vec3 tEye = v3_add(te->origin, v3(0.0f, 0.0f, 41.0f));
        Vec3 toPos = v3_sub(pos, tEye);
        float dist2 = v3_len2(toPos);
        if (dist2 < 980.0f * 980.0f) {
            if (dist2 <= 64.0f) return true;
            float dist = sqrtf(dist2);
            Vec3 dir = v3_mul(toPos, 1.0f / dist);
            Vec3 baseFwd;
            angles_to_basis(0.0f, te->baseAngles.y, 0.0f, &baseFwd, NULL, NULL);
            // Slightly wider than turret's 0.45 vision cone so respawn is always safely behind cover
            if (v3_dot(baseFwd, dir) > 0.35f) {
                TraceResult los = map_trace_ray(tEye, pos, MASK_SHOT_PORTAL);
                if (los.fraction > 0.90f) return true;
                TraceResult losH = map_trace_ray(tEye, headPos, MASK_SHOT_PORTAL);
                if (losH.fraction > 0.90f) return true;
            }
        }
    }
    return false;
}

static bool is_safe_checkpoint_pos(Vec3 pos) {
    Vec3 standExt = v3(15.0f, 15.0f, 34.0f);
    TraceResult floorTr = map_trace_box(pos, v3_sub(pos, v3(0, 0, 10.0f)), standExt, MASK_PLAYERSOLID, false);
    if (floorTr.startSolid || floorTr.fraction >= 1.0f || floorTr.normal.z < 0.85f) return false;
    // Only checkpoint on static world floor or unparented static func_brush — never on moving lifts/elevators/cubes!
    if (floorTr.hitEnt >= 0) {
        if (floorTr.hitEnt >= g_entCount) return false;
        const Entity* fe = &g_ents[floorTr.hitEnt];
        if (!fe->used || fe->kind != ENT_FUNC_BRUSH || fe->parentIdx >= 0 || !fe->solid || !fe->visible) return false;
    }
    // Verify all 4 footprint corners have solid ground underneath (never checkpoint teetering off a cliff/pit edge!)
    const float cOff[4][2] = { { 12.0f, 12.0f }, { -12.0f, 12.0f }, { 12.0f, -12.0f }, { -12.0f, -12.0f } };
    float feetZ = pos.z - 32.0f;
    for (int k = 0; k < 4; k++) {
        Vec3 cs = v3(pos.x + cOff[k][0], pos.y + cOff[k][1], feetZ + 8.0f);
        Vec3 ce = v3(cs.x, cs.y, feetZ - 16.0f);
        TraceResult ctr = map_trace_ray(cs, ce, MASK_PLAYERSOLID);
        if (ctr.fraction >= 1.0f || ctr.startSolid) return false;
    }
    // Keep clear of toxic goo / trigger_hurt volumes (padded by 28u)
    Vec3 hurtPad = v3(43.0f, 43.0f, 62.0f);
    for (int hi = 0; hi < s_hurtCount; hi++) {
        const Entity* e = &g_ents[s_hurtIdx[hi]];
        if (!e->used || !e->enabled) continue;
        if (aabb_overlap(pos, hurtPad, brush_center(e), e->halfExt)) return false;
    }
    // Never record a checkpoint right in front of an incoming High Energy Pellet or Rocket
    for (int i = 0; i < MAX_ENERGYBALLS; i++) {
        if (g_balls[i].active && v3_dist(pos, g_balls[i].pos) < 160.0f) return false;
    }
    for (int i = 0; i < MAX_ROCKETS; i++) {
        if (g_rockets[i].active && v3_dist(pos, g_rockets[i].pos) < 160.0f) return false;
    }
    // Never record a checkpoint inside a live floor turret's line of fire!
    if (is_exposed_to_live_turret(pos)) return false;
    return true;
}

static void player_finish_respawn(void) {
    Vec3 standExt = v3(15.0f, 15.0f, 34.0f);
    Vec3 deathPos = g_player.pos;
    Vec3 dest = g_player.spawnPos;
    float destYaw = g_player.spawnYaw;
    bool foundSafe = false;

    // 1. Prefer the most recent safe breadcrumb in our trail that is NOT in any turret's view
    for (int step = 0; step < s_safeTrailCount; step++) {
        int idx = (s_safeTrailHead + MAX_SAFE_TRAIL - 1 - step) % MAX_SAFE_TRAIL;
        Vec3 cand = s_safeTrail[idx].pos;
        TraceResult chk = map_trace_box(cand, cand, standExt, MASK_PLAYERSOLID, false);
        if (chk.startSolid) {
            Vec3 nudged = v3(cand.x, cand.y, cand.z + 4.0f);
            if (!map_trace_box(nudged, nudged, standExt, MASK_PLAYERSOLID, false).startSolid) cand = nudged;
            else continue;
        }
        if (is_exposed_to_live_turret(cand)) continue;
        dest = cand;
        destYaw = s_safeTrail[idx].yaw;
        foundSafe = true;
        break;
    }

    // 2. Next try the stored checkpoint (e.g. right after loading a save)
    if (!foundSafe && g_player.hasCheckpoint) {
        Vec3 cand = g_player.checkpointPos;
        TraceResult chk = map_trace_box(cand, cand, standExt, MASK_PLAYERSOLID, false);
        if (chk.startSolid) {
            Vec3 nudged = v3(cand.x, cand.y, cand.z + 4.0f);
            if (!map_trace_box(nudged, nudged, standExt, MASK_PLAYERSOLID, false).startSolid) {
                cand = nudged;
                chk.startSolid = false;
            }
        }
        if (!chk.startSolid && !is_exposed_to_live_turret(cand)) {
            dest = cand;
            destYaw = g_player.checkpointYaw;
            foundSafe = true;
        }
    }

    // 3. Local nearby cover search around deathPos (rings 96..288u in 8 directions) so we stay nearby in the same room!
    if (!foundSafe) {
        static const float kDirs[8][2] = {
            { 1.0f, 0.0f }, { -1.0f, 0.0f }, { 0.0f, 1.0f }, { 0.0f, -1.0f },
            { 0.707f, 0.707f }, { -0.707f, 0.707f }, { 0.707f, -0.707f }, { -0.707f, -0.707f }
        };
        static const float kRadii[4] = { 96.0f, 160.0f, 224.0f, 288.0f };
        int deathCluster = map_point_cluster(deathPos);
        for (int ri = 0; ri < 4 && !foundSafe; ri++) {
            float rad = kRadii[ri];
            for (int di = 0; di < 8; di++) {
                Vec3 probeTop = v3(deathPos.x + kDirs[di][0] * rad, deathPos.y + kDirs[di][1] * rad, deathPos.z + 42.0f);
                Vec3 probeBot = v3(probeTop.x, probeTop.y, deathPos.z - 96.0f);
                TraceResult fl = map_trace_box(probeTop, probeBot, standExt, MASK_PLAYERSOLID, false);
                if (fl.startSolid || fl.fraction >= 1.0f || fl.normal.z < 0.85f) continue;
                Vec3 cand = v3(fl.endpos.x, fl.endpos.y, fl.endpos.z + 2.0f);
                if (!map_cluster_visible(deathCluster, map_point_cluster(cand))) continue;
                if (!is_safe_checkpoint_pos(cand)) continue;
                dest = cand;
                destYaw = g_player.yaw;
                foundSafe = true;
                break;
            }
        }
    }

    // 4. Last-resort fallback to spawnPos (only if literally nothing nearby is safe)
    if (!foundSafe) {
        TraceResult chk = map_trace_box(dest, dest, standExt, MASK_PLAYERSOLID, false);
        if (chk.startSolid) dest.z += 4.0f;
    }

    // Reset all turrets' alert state so they never insta-fire on frame 1 after respawn
    if (g_turretCount > 0) {
        for (int pi = 0; pi < s_physEntCount; pi++) {
            Entity* te = &g_ents[s_physEntIdx[pi]];
            if (te->used && !te->isTemplate && te->kind == ENT_TURRET) {
                te->turretAlerted = false;
                te->turretSeesPl = false;
                te->turretScanTimer = 0.25f;
            }
        }
    }

    g_player.pos = dest;
    g_player.vel = v3(0, 0, 0);
    g_player.yaw = destYaw;
    g_player.pitch = 0.0f;
    g_player.crouched = false;
    g_player.forcedCrouch = false;
    g_player.inChutePush = false;
    g_player.gravityScale = 1.0f;
    g_player.onGround = false;
    g_player.poisonTimer = 0.0f;
    g_player.poisonHurtTick = 0.0f;
    g_player.inPoison = false;
    g_player.inFire = false;
    g_player.fireTimer = 0.0f;
    g_player.health = 100.0f;
    g_player.hurtTimer = 10.0f;
    g_player.hurtFlash = 0.0f;
    g_player.dead = false;
    g_player.deathTimer = 0.0f;
    s_safeGroundTimer = 0.0f;
    portal_fizzle_all();
}

static void player_respawn_at_checkpoint(const char* msg, bool playDissolve) {
    if (g_player.dead) return;
    if (g_player.heldEnt >= 0 && g_player.heldEnt < g_entCount) {
        g_ents[g_player.heldEnt].held = false;
        g_player.heldEnt = -1;
    }
    if (playDissolve) sound_play(SND_ENERGY_DISSOLVE, 0.95f);
    sound_play(SND_FALL_PAIN, 0.90f);
    g_player.dead = true;
    g_player.deathTimer = 0.75f;
    g_player.vel = v3(0, 0, 0);
    g_player.hurtFlash = 1.0f;
    snprintf(g_player.deathMsg, sizeof(g_player.deathMsg), "%s", (msg && msg[0]) ? msg : "");
}

static void tip_turret(Entity* e, Vec3 pushVel) {
    if (!e || e->kind != ENT_TURRET || e->tipped) return;
    e->tipped = true;
    e->turretAlerted = false;
    e->turretSeesPl = false;
    e->hasLaser = false;
    e->turretState = 6; // TIPPED_PANIC: thrashing wildly & shooting erratically before shutdown!
    e->turretPose = 2;
    e->turretStateTimer = 1.65f;
    e->timer = 0.08f;
    e->sleeping = false;
    e->sleepTimer = 0.0f;
    e->onGround = false;
    e->vel = v3_add(e->vel, pushVel);
    e->angles.z = 84.0f;
    e->halfExt = v3(16.0f, 16.0f, 14.0f);
    e->bboxCenter = v3(0.0f, 0.0f, 14.0f);
    sound_play_3d(pick_turret_vo(SND_TURRET_VO_TIPPED1, 2), 0.90f, e->origin, 900.0f);
    entity_fire_output(e, "OnTipped");
}

static bool ray_hits_aabb_t(Vec3 orig, Vec3 dir, float maxDist, Vec3 mn, Vec3 mx, float* outT) {
    float tmin = 0.0f, tmax = maxDist;
    const float o[3] = { orig.x, orig.y, orig.z };
    const float d[3] = { dir.x, dir.y, dir.z };
    const float bmn[3] = { mn.x, mn.y, mn.z };
    const float bmx[3] = { mx.x, mx.y, mx.z };
    for (int k = 0; k < 3; k++) {
        if (fabsf(d[k]) < 1e-6f) {
            if (o[k] < bmn[k] || o[k] > bmx[k]) return false;
        } else {
            float t1 = (bmn[k] - o[k]) / d[k];
            float t2 = (bmx[k] - o[k]) / d[k];
            if (t1 > t2) { float tmp = t1; t1 = t2; t2 = tmp; }
            if (t1 > tmin) tmin = t1;
            if (t2 < tmax) tmax = t2;
            if (tmin > tmax) return false;
        }
    }
    if (tmax >= 0.0f && tmin <= maxDist) {
        if (outT) *outT = tmin > 0.0f ? tmin : 0.0f;
        return true;
    }
    return false;
}

// Returns closest hit distance < maxDist against any visible cube or turret (held or placed), else maxDist.
// Turrets are slim & open-legged so they only give partial narrow-core cover compared to solid cubes!
static float ray_hit_phys_prop_ex(Vec3 orig, Vec3 dir, float maxDist, int ignoreEntIdx, int* outHitEnt) {
    float bestT = maxDist;
    int hitIdx = -1;
    for (int pi = 0; pi < s_physEntCount; pi++) {
        int idx = s_physEntIdx[pi];
        if (idx == ignoreEntIdx) continue;
        const Entity* pe = &g_ents[idx];
        if (!pe->used || pe->isTemplate || !pe->visible) continue;
        Vec3 sc, sPad;
        if (pe->kind == ENT_TURRET) {
            sc = pe->tipped ? v3_add(pe->origin, pe->bboxCenter) : v3_add(pe->origin, v3(0.0f, 0.0f, 34.0f));
            sPad = pe->held ? v3(11.0f, 11.0f, 20.0f) : v3(11.0f, 11.0f, 24.0f);
        } else {
            sc = v3_add(pe->origin, pe->bboxCenter);
            float p = pe->held ? 4.0f : 2.0f;
            sPad = v3_add(pe->halfExt, v3(p, p, p));
        }
        float hitT = bestT;
        if (ray_hits_aabb_t(orig, dir, bestT, v3_sub(sc, sPad), v3_add(sc, sPad), &hitT)) {
            if (hitT < bestT) { bestT = hitT; hitIdx = idx; }
        }
    }
    if (outHitEnt) *outHitEnt = hitIdx;
    return bestT;
}

static float ray_hit_phys_prop_dist(Vec3 orig, Vec3 dir, float maxDist, int ignoreEntIdx) {
    return ray_hit_phys_prop_ex(orig, dir, maxDist, ignoreEntIdx, NULL);
}

void player_update(float dt, float moveFwd, float moveRight, bool jumpPressed, bool crouchHeld, bool usePressed, bool throwPressed) {
    g_playTimeSec += dt;
    if (g_player.hudMsgTimer > 0.0f) g_player.hudMsgTimer -= dt;
    if (g_player.gunRecoil > 0.0f) g_player.gunRecoil = fmaxf(0.0f, g_player.gunRecoil - dt * 5.0f);
    if (g_player.teleportCooldown > 0.0f) g_player.teleportCooldown -= dt;
    if (g_player.hurtFlash > 0.0f) g_player.hurtFlash = fmaxf(0.0f, g_player.hurtFlash - dt * 3.2f);
    if (g_wakeupTimer > 0.0f) {
        g_wakeupTimer -= dt;
        if (g_wakeupTimer < 0.0f) g_wakeupTimer = 0.0f;
        return; // Chell waking up on the relaxation vault bed
    }
    if (g_player.dead) {
        if (g_player.deathTimer > 0.0f) {
            g_player.deathTimer -= dt;
            if (g_player.deathTimer < 0.0f) g_player.deathTimer = 0.0f;
            return;
        }
        // Wait on the ground until the player presses an action input (Jump, Use, or Fire Portal)
        bool actionInput = jumpPressed || usePressed || g_input.fireBlue || g_input.fireOrange ||
                           g_input.btnJumpPressed || g_input.btnUsePressed;
        if (actionInput) {
            if (g_cfg.death_mode == 1) {
                int latest = save_find_latest_slot();
                if (latest >= 0) {
                    g_player.dead = false;
                    g_requestLoadSlot = latest;
                    return;
                }
            }
            player_finish_respawn();
        }
        return;
    }
    g_player.hurtTimer += dt;
    if (g_player.hurtTimer >= 2.0f && g_player.health < 100.0f) {
        g_player.health = fminf(100.0f, g_player.health + dt * 24.0f);
    }

    bool wantCrouch = crouchHeld || g_player.forcedCrouch;
    if (!wantCrouch && g_player.crouched) {
        // Standing adds +32u above crouched head (pos.z+18 -> pos.z+16+34=pos.z+50), so verify full 34u clearance!
        TraceResult upTr = map_trace_box(g_player.pos, v3_add(g_player.pos, v3(0, 0, 34.0f)), v3(15, 15, 18), MASK_PLAYERSOLID, true);
        if (upTr.startSolid || upTr.fraction < 0.96f) wantCrouch = true;
        else g_player.pos.z += 16.0f;
    } else if (wantCrouch && !g_player.crouched) {
        g_player.pos.z -= 16.0f;
    }
    g_player.crouched = wantCrouch;

    Vec3 halfExt = v3(15.0f, 15.0f, g_player.crouched ? 18.0f : 34.0f);

    float sy = sinf(g_player.yaw * P3_DEG2RAD), cy = cosf(g_player.yaw * P3_DEG2RAD);
    Vec3 fwdXY = v3(cy, sy, 0);
    Vec3 rightXY = v3(sy, -cy, 0);
    Vec3 wishDir = v3_add(v3_mul(fwdXY, moveFwd), v3_mul(rightXY, moveRight));
    float wishLen = v3_len(wishDir);
    if (wishLen > 1.0f) { wishDir = v3_mul(wishDir, 1.0f / wishLen); wishLen = 1.0f; }

    float maxSpeed = g_player.crouched ? 95.0f : 190.0f;
    float wishSpeed = wishLen * maxSpeed;

    if (g_player.onGround) {
        if (!g_player.inChutePush) {
            float spd = sqrtf(g_player.vel.x * g_player.vel.x + g_player.vel.y * g_player.vel.y);
            if (spd > 0.1f) {
                float drop = fmaxf(spd, 100.0f) * 5.5f * dt;
                float ns = fmaxf(0.0f, spd - drop) / spd;
                g_player.vel.x *= ns;
                g_player.vel.y *= ns;
            }
        }
        float cur = g_player.vel.x * wishDir.x + g_player.vel.y * wishDir.y;
        float add = wishSpeed - cur;
        if (add > 0.0f) {
            float acc = fminf(add, 10.0f * maxSpeed * dt);
            g_player.vel.x += wishDir.x * acc;
            g_player.vel.y += wishDir.y * acc;
        }
        if (jumpPressed) {
            g_player.vel.z = 218.0f; // authentic Portal 1 jump height (~39.6u)
            g_player.onGround = false;
        }
    } else {
        float airCap = fminf(wishSpeed, 45.0f);
        float cur = g_player.vel.x * wishDir.x + g_player.vel.y * wishDir.y;
        float add = airCap - cur;
        if (add > 0.0f) {
            float acc = fminf(add, 12.0f * maxSpeed * dt);
            g_player.vel.x += wishDir.x * acc;
            g_player.vel.y += wishDir.y * acc;
        }
        g_player.vel.z -= 600.0f * g_player.gravityScale * dt;
    }

    Vec3 prevPos = g_player.pos;
    bool wasOnGround = g_player.onGround;
    float preFallZ = g_player.vel.z;

    step_box_physics(&g_player.pos, &g_player.vel, halfExt, dt, MASK_PLAYERSOLID, &g_player.onGround, true);

    // Solid Player <-> Cube collision & body-pushing (never blocks player inside a portal opening!)
    bool playerNearPortal = portal_point_near_any(g_player.pos, 46.0f);
    for (int pi = 0; pi < s_physEntCount; pi++) {
        Entity* c = &g_ents[s_physEntIdx[pi]];
        if (!c->used || c->isTemplate || !c->visible || !c->solid || c->hasPropCollider || c->held) continue;
        Vec3 cc = v3_add(c->origin, c->bboxCenter);
        Vec3 ce = c->halfExt;
        if (!aabb_overlap(g_player.pos, halfExt, cc, ce)) continue;

        // If player is walking through a portal, push the cube cleanly out of the way rather than blocking the player!
        float ox = (halfExt.x + ce.x) - fabsf(g_player.pos.x - cc.x);
        float oy = (halfExt.y + ce.y) - fabsf(g_player.pos.y - cc.y);
        float oz = (halfExt.z + ce.z) - fabsf(g_player.pos.z - cc.z);
        float plPush = c->motionDisabled ? 1.0f : 0.55f;
        if (oz <= ox && oz <= oy && g_player.pos.z > cc.z && g_player.vel.z <= 25.0f) {
            // Stand solidly on top of cube!
            g_player.pos.z = cc.z + ce.z + halfExt.z;
            if (g_player.vel.z < 0.0f) g_player.vel.z = 0.0f;
            g_player.onGround = true;
        } else if (ox < oy) {
            float sgn = (g_player.pos.x >= cc.x) ? 1.0f : -1.0f;
            if (!playerNearPortal && !portal_point_near_any(cc, 44.0f)) {
                g_player.pos.x += sgn * ox * plPush;
            }
            if (!c->motionDisabled) {
                c->origin.x -= sgn * ox * 0.65f;
                c->vel.x = -sgn * fmaxf(95.0f, fabsf(g_player.vel.x) * 1.05f);
                c->sleeping = false;
                c->sleepTimer = 0.0f;
                // Walking gently into a turret slides it instead of killing it (authentic Portal 1!)
            }
        } else {
            float sgn = (g_player.pos.y >= cc.y) ? 1.0f : -1.0f;
            if (!playerNearPortal && !portal_point_near_any(cc, 44.0f)) {
                g_player.pos.y += sgn * oy * plPush;
            }
            if (!c->motionDisabled) {
                c->origin.y -= sgn * oy * 0.65f;
                c->vel.y = -sgn * fmaxf(95.0f, fabsf(g_player.vel.y) * 1.05f);
                c->sleeping = false;
                c->sleepTimer = 0.0f;
            }
        }
    }

    if (!wasOnGround && g_player.onGround && preFallZ < -320.0f) {
        sound_play(SND_STEP1, 0.7f);
    }

    // Void-fall safety net: never let the player fall infinitely below the map!
    if (g_map.loaded && g_player.pos.z < g_map.worldMin.z - 256.0f) {
        player_respawn_at_checkpoint("TEST SUBJECT RELOCATED", false);
    }

    float horizSpd = sqrtf(g_player.vel.x * g_player.vel.x + g_player.vel.y * g_player.vel.y);
    if (g_player.onGround && horizSpd > 40.0f) {
        g_player.gunBob += dt * horizSpd * 0.055f;
        g_player.stepTimer -= dt * (horizSpd / 180.0f);
        if (g_player.stepTimer <= 0.0f) {
            g_player.stepTimer = 0.38f;
            static int sIdx = 0;
            sound_play((SoundId)(SND_STEP1 + (sIdx++ & 3)), 0.35f);
        }
    }

    if (g_player.teleportCooldown <= 0.0f) {
        if (portal_check_teleport(prevPos, &g_player.pos, &g_player.vel, &g_player.pitch, &g_player.yaw, true)) {
            g_player.teleportCooldown = 0.12f;
            g_player.onGround = false;
            // Carry held cube/turret/core seamlessly through the portal with the player!
            if (g_player.heldEnt >= 0 && g_player.heldEnt < g_entCount && g_ents[g_player.heldEnt].used) {
                Entity* he = &g_ents[g_player.heldEnt];
                Vec3 fwd;
                angles_to_basis(g_player.pitch, g_player.yaw, 0.0f, &fwd, NULL, NULL);
                he->origin = v3_sub(v3_add(player_eye_pos(), v3_mul(fwd, 52.0f)), he->bboxCenter);
                he->vel = g_player.vel;
                if (he->isGladosCore) {
                    he->angles.x = 0.0f;
                    he->angles.z = 0.0f;
                    he->angles.y = g_player.yaw + 90.0f;
                }
            }
        }
    }

    // Use / Grab / Drop / Throw physics cube (including THROUGH PORTALS!), press button, or FLUSH TOILET!
    // Separating throwPressed from usePressed guarantees throwing can NEVER re-grab in the same or next frame!
    if ((g_player.heldEnt >= 0 && (usePressed || throwPressed)) || (g_player.heldEnt < 0 && usePressed)) {
        if (g_player.heldEnt >= 0) {
            Entity* he = &g_ents[g_player.heldEnt];
            bool doThrow = throwPressed;
            Vec3 eye = player_eye_pos();
            Vec3 fwd;
            angles_to_basis(g_player.pitch, g_player.yaw, 0.0f, &fwd, NULL, NULL);
            // Detect whether the held prop is currently on the FAR side of an active linked portal!
            Vec3 cNow = v3_add(he->origin, he->bboxCenter);
            int pIdx = -1;
            Vec3 exEye, exDir;
            float remP = 0.0f;
            bool acrossPortal = (portal_ray_enter(eye, fwd, 78.0f, &pIdx, &exEye, &exDir, &remP) &&
                                 v3_dist(eye, cNow) > 78.0f);
            if (acrossPortal) {
                // Trace from exit portal (exEye), NEVER from eye through the solid wall!
                TraceResult relTr = map_trace_box(exEye, cNow, v3(11, 11, 11), MASK_SOLID, true);
                if (relTr.startSolid || relTr.fraction < 0.96f) {
                    cNow = relTr.endpos;
                }
                const Portal* pb = &g_portals[1 - pIdx];
                float dn = v3_dot(v3_sub(cNow, pb->surfacePos), pb->normal);
                if (dn < 16.0f) cNow = v3_add(cNow, v3_mul(pb->normal, 16.0f - dn));
                if (he->kind == ENT_TURRET) {
                    TraceResult trF = map_trace_box(cNow, v3(cNow.x, cNow.y, cNow.z - 28.0f), v3(11, 11, 4), MASK_SOLID, true);
                    he->origin = v3(trF.endpos.x, trF.endpos.y, trF.endpos.z - 4.0f);
                } else {
                    he->origin = v3_sub(cNow, he->bboxCenter);
                }
            } else {
                // Safely trace held prop clear of walls/floors BEFORE releasing so it never spawns inside geometry
                // or drops into the void/disappears!
                TraceResult relTr = map_trace_box(eye, cNow, v3(12, 12, 12), MASK_SOLID, true);
                if (relTr.startSolid || relTr.fraction < 0.96f) {
                    cNow = relTr.endpos;
                    if (he->kind == ENT_TURRET) {
                        TraceResult trF = map_trace_box(cNow, v3(cNow.x, cNow.y, cNow.z - 28.0f), v3(11, 11, 4), MASK_SOLID, true);
                        he->origin = v3(trF.endpos.x, trF.endpos.y, trF.endpos.z - 4.0f);
                    } else {
                        he->origin = v3_sub(cNow, he->bboxCenter);
                    }
                }
            }
            he->held = false;
            he->sleeping = false;
            he->sleepTimer = 0.0f;
            he->onGround = false;
            if (doThrow) {
                Vec3 throwDir = acrossPortal ? exDir : fwd;
                Vec3 throwBaseVel = acrossPortal ? portal_transform_dir(pIdx, g_player.vel) : g_player.vel;
                he->vel = v3_add(throwBaseVel, v3_add(v3_mul(throwDir, 320.0f), v3(0.0f, 0.0f, 45.0f)));
                sound_play(SND_PICKUP, 0.65f);
            } else if (acrossPortal) {
                const Portal* pb = &g_portals[1 - pIdx];
                he->vel = v3_mul(pb->normal, 15.0f); // Drop cleanly on exit side without snapping back into portal
                sound_play(SND_DROP, 0.75f);
            } else {
                he->vel = g_player.vel;
                sound_play(SND_DROP, 0.75f);
            }
            entity_fire_output(he, "OnPhysGunDrop");
            he->cluster = (int16_t)map_point_cluster(v3_add(he->origin, he->bboxCenter));
            if (he->kind == ENT_TURRET) {
                if (doThrow && !he->tipped) {
                    tip_turret(he, v3(0, 0, 20.0f));
                } else if (!he->tipped) {
                    // Setting a turret down gently keeps it upright & alive (Portal 1 authentic!)
                    he->angles.x = 0.0f;
                    he->angles.z = 0.0f;
                    he->baseAngles.y = he->angles.y;
                    he->turretState = 0; // IDLE -> re-acquires naturally
                    he->turretPose = 0;
                    he->turretStateTimer = 0.35f;
                } else {
                    he->angles.z = 84.0f;
                }
            } else if (he->kind == ENT_PROP_PHYSICS && !he->isCube && he->model) {
                update_phys_prop_bounds(he);
            }
            g_player.heldEnt = -1;
        } else {
            Vec3 eye = player_eye_pos();
            Vec3 fwd;
            angles_to_basis(g_player.pitch, g_player.yaw, 0.0f, &fwd, NULL, NULL);
            int bestEnt = -1;
            float bestDist = 125.0f;
            bool grabbedThroughPortal = false;
            find_usable_along_ray(eye, fwd, 125.0f, &bestEnt, &bestDist);
            // Also reach straight THROUGH an active linked portal to grab cubes/turrets/cores on the other side!
            int pIdx = -1;
            Vec3 exEye, exDir;
            float remDist = 0.0f;
            if (portal_ray_enter(eye, fwd, 140.0f, &pIdx, &exEye, &exDir, &remDist) && remDist > 4.0f) {
                int prevBest = bestEnt;
                float prevDist = bestDist;
                find_usable_along_ray(exEye, exDir, remDist + 40.0f, &bestEnt, &bestDist);
                if (bestEnt >= 0 && (bestEnt != prevBest || bestDist < prevDist)) grabbedThroughPortal = true;
            }
            if (bestEnt >= 0) {
                Entity* e = &g_ents[bestEnt];
                if (e->kind == ENT_FUNC_BUTTON) {
                    sound_play(SND_BUTTON, 0.85f);
                    entity_fire_output(e, "OnPressed");
                    entity_fire_output(e, "OnIn");
                } else if (e->kind == ENT_FUNC_DOOR && (e->spawnflags & (256 | 8192)) != 0) {
                    if (e->locked) {
                        sound_play(SND_PORTAL_FIZZLE, 0.45f);
                        player_show_msg("DOOR IS LOCKED", 1.5f);
                    } else if (e->model != NULL) {
                        // prop_door_rotating: toggle open / closed on Use
                        bool opening = (e->targetProg < 0.5f);
                        e->targetProg = opening ? 1.0f : 0.0f;
                        sound_play(SND_BUTTON, 0.65f);
                        entity_fire_output(e, opening ? "OnOpen" : "OnClose");
                    } else {
                        e->targetProg = 1.0f;
                        e->timer = e->waitTime > 0.1f ? e->waitTime : 1.0f;
                        sound_play(SND_BUTTON, 0.65f);
                        entity_fire_output(e, "OnOpen");
                    }
                } else if (e->isToilet) {
                    entity_queue_input("relay_toiletflush", "Trigger", "", 0.0f);
                } else {
                    bool wasMotionDisabled = e->motionDisabled;
                    e->held = true;
                    e->motionDisabled = false;
                    e->cluster = -1; // Never PVS-culled while carried (including across portals!)
                    g_player.heldEnt = bestEnt;
                    if (grabbedThroughPortal && pIdx >= 0) {
                        float entDist = v3_dist(eye, g_portals[pIdx].surfacePos);
                        if (entDist > 56.0f) {
                            Vec3 pullCtr = v3_add(eye, v3_mul(fwd, 54.0f));
                            e->origin = v3_sub(pullCtr, e->bboxCenter);
                        } else {
                            float exHold = clampf(56.0f - entDist, 18.0f, 52.0f);
                            Vec3 exCtr = v3_add(exEye, v3_mul(exDir, exHold));
                            e->origin = v3_sub(exCtr, e->bboxCenter);
                        }
                    }
                    sound_play(SND_PICKUP, 0.8f);
                    if (wasMotionDisabled) entity_fire_output(e, "OnMotionEnabled");
                    entity_fire_output(e, "OnPlayerPickup");
                    entity_fire_output(e, "OnPhysGunPickup");
                    if (e->kind == ENT_TURRET) {
                        e->turretAlerted = false;
                        e->turretSeesPl = false;
                        e->angles.x = 0.0f;
                        e->angles.z = 0.0f;
                        if (!e->tipped) {
                            e->turretState = 5; // PICKED_UP
                            e->turretPose = 4;  // @carry_pose
                            e->turretStateTimer = 0.25f;
                            sound_play_3d(pick_turret_vo(SND_TURRET_VO_PICKUP1, 3), 0.90f, e->origin, 1150.0f);
                        }
                    } else if (e->isGladosCore) {
                        e->angles.x = 0.0f;
                        e->angles.z = 0.0f;
                        e->angles.y = g_player.yaw + 90.0f; // Verified: local +Y is eye lens
                        if (e->coreType >= 0 && e->coreType <= 2) {
                            // Play authentic Valve personality core dialogue on dedicated channel (concurrent with GLaDOS!)
                            static const char* s_corePrefix[3] = { "core_curious_", "core_anger_", "core_cake_" };
                            char vname[32];
                            int n = (s_coreVoIdx[e->coreType]++ % 5) + 1;
                            snprintf(vname, sizeof(vname), "%s%d", s_corePrefix[e->coreType], n);
                            sound_play_core_voice(vname);
                            e->timer = (e->coreType == 1) ? 2.0f : 3.2f;
                        } else if (e->coreType == 3) {
                            sound_play(SND_TURRET_PING, 0.55f); // Subtle tactile chime for silent Morality core
                        }
                    }
                }
            }
        }
    }
}

static bool s_playerCarriedThisStep = false;
static uint32_t s_carryStepGen = 0;
static uint32_t s_cubeCarryGen[MAX_ENTITIES];

static bool carry_riders_on_moving_brush(Entity* e, Vec3 oldOrigin, Vec3 newOrigin, Vec3 pExt) {
    Vec3 delta = v3_sub(newOrigin, oldOrigin);
    if (v3_len2(delta) < 1e-7f) return false;
    bool blockedByCeiling = false;
    if (!e->solid || e->brushModel <= 0 || e->brushModel >= g_map.numModels) {
        // Proximity carry is ONLY for non-solid elevator func_tracktrains (NEVER tube box trains, core trains, or non-solid buttons!)
        bool isElev = (e->kind == ENT_FUNC_TRACKTRAIN) &&
                      (e->hasElevChild ||
                       strstr(e->targetname, "elevator") != NULL ||
                       stricmp_p3(e->targetname, "body") == 0);
        if (isElev && !s_playerCarriedThisStep && v3_dist(g_player.pos, newOrigin) < 120.0f) {
            g_player.pos = v3_add(g_player.pos, delta);
            s_playerCarriedThisStep = true;
        }
        return false;
    }
    const P3SubModel* sm = &g_map.models[e->brushModel];
    Vec3 oldMn = v3_add(sm->mn, oldOrigin), oldMx = v3_add(sm->mx, oldOrigin);
    Vec3 newMn = v3_add(sm->mn, newOrigin), newMx = v3_add(sm->mx, newOrigin);

    // 1. Carry / lift player standing on top of this moving platform AT MOST ONCE per step (never 2x/3x on parented lifts!)
    if (!s_playerCarriedThisStep) {
        bool xyOver = (g_player.pos.x + pExt.x + 2.0f >= oldMn.x && g_player.pos.x - pExt.x - 2.0f <= oldMx.x &&
                       g_player.pos.y + pExt.y + 2.0f >= oldMn.y && g_player.pos.y - pExt.y - 2.0f <= oldMx.y);
        float feetZ = g_player.pos.z - pExt.z;
        bool ridingTop = (xyOver && feetZ >= oldMx.z - 20.0f && feetZ <= oldMx.z + 20.0f);
        bool scoopedUp = (!ridingTop && delta.z > 0.0f &&
                          g_player.pos.x + pExt.x >= newMn.x && g_player.pos.x - pExt.x <= newMx.x &&
                          g_player.pos.y + pExt.y >= newMn.y && g_player.pos.y - pExt.y <= newMx.y &&
                          feetZ < newMx.z && (g_player.pos.z + pExt.z) > newMn.z && feetZ >= oldMx.z - 32.0f);
        bool descendPop = (!ridingTop && !scoopedUp && delta.z < 0.0f && xyOver &&
                           (e->kind == ENT_FUNC_DOOR || e->kind == ENT_FUNC_TRACKTRAIN) &&
                           feetZ < newMx.z + 14.0f && feetZ >= newMn.z - 12.0f);
        if (descendPop) {
            g_player.pos.z = newMx.z + pExt.z + 0.5f;
            if (g_player.vel.z < 0.0f) g_player.vel.z = 0.0f;
            g_player.onGround = true;
            s_playerCarriedThisStep = true;
        } else if (ridingTop || scoopedUp) {
            Vec3 desired = ridingTop ? v3_add(g_player.pos, delta) : g_player.pos;
            if (delta.z > 0.0f && (desired.z - pExt.z) < newMx.z + 0.5f) {
                desired.z = newMx.z + pExt.z + 0.5f;
            }
            // ALWAYS trace against world + other solid entities so horizontal pistons/lifts NEVER shove the player through walls or ceilings!
            bool savedSolid = e->solid;
            e->solid = false;
            TraceResult mvTr = map_trace_box(g_player.pos, desired, pExt, MASK_PLAYERSOLID, true);
            e->solid = savedSolid;
            if (mvTr.fraction < 0.99f) {
                g_player.pos = mvTr.endpos;
                if (delta.z > 0.0f && mvTr.normal.z < -0.5f) {
                    blockedByCeiling = true;
                }
            } else {
                g_player.pos = desired;
            }
            if (delta.z > 0.0f && g_player.vel.z < 0.0f) g_player.vel.z = 0.0f;
            g_player.onGround = true;
            s_playerCarriedThisStep = true;
        } else if (fabsf(delta.x) > 0.001f || fabsf(delta.y) > 0.001f) {
            // Side-push by a horizontal moving brush (e.g. Escape 00 pistons): push player cleanly out of the
            // advancing face, traced against walls so they are NEVER shoved through a wall!
            bool hitsNew = (g_player.pos.x + pExt.x > newMn.x && g_player.pos.x - pExt.x < newMx.x &&
                            g_player.pos.y + pExt.y > newMn.y && g_player.pos.y - pExt.y < newMx.y &&
                            g_player.pos.z + pExt.z > newMn.z && g_player.pos.z - pExt.z < newMx.z);
            if (hitsNew) {
                Vec3 desired = g_player.pos;
                if (fabsf(delta.x) >= fabsf(delta.y)) {
                    desired.x = (delta.x > 0.0f) ? (newMx.x + pExt.x + 0.5f) : (newMn.x - pExt.x - 0.5f);
                } else {
                    desired.y = (delta.y > 0.0f) ? (newMx.y + pExt.y + 0.5f) : (newMn.y - pExt.y - 0.5f);
                }
                bool savedSolid = e->solid;
                e->solid = false;
                TraceResult pushTr = map_trace_box(g_player.pos, desired, pExt, MASK_PLAYERSOLID, true);
                e->solid = savedSolid;
                g_player.pos = pushTr.endpos;
                if (pushTr.fraction < 0.95f) {
                    // Player is pinned against a wall by the advancing piston — hold the piston back so it never clips them through the wall!
                    blockedByCeiling = true;
                }
                s_playerCarriedThisStep = true;
            }
        }
    }

    // 2. Carry ALL unheld physics props & turrets resting on this moving platform AT MOST ONCE per step
    for (int pi = 0; pi < s_physEntCount; pi++) {
        int c = s_physEntIdx[pi];
        if (s_cubeCarryGen[c] == s_carryStepGen) continue;
        Entity* cb = &g_ents[c];
        if (!cb->used || cb->isTemplate || cb->held || cb->motionDisabled) continue;
        if (cb->kind != ENT_PROP_PHYSICS && cb->kind != ENT_TURRET) continue;
        Vec3 cc = v3_add(cb->origin, cb->bboxCenter);
        float chx = cb->halfExt.x > 4.0f ? cb->halfExt.x : 16.0f;
        float chy = cb->halfExt.y > 4.0f ? cb->halfExt.y : 16.0f;
        float chz = cb->halfExt.z > 4.0f ? cb->halfExt.z : 16.0f;
        bool cXY = (cc.x + chx >= oldMn.x && cc.x - chx <= oldMx.x &&
                    cc.y + chy >= oldMn.y && cc.y - chy <= oldMx.y);
        float cFeet = cc.z - chz;
        if (cXY && cFeet >= oldMx.z - 16.0f && cFeet <= oldMx.z + 18.0f) {
            cb->origin = v3_add(cb->origin, delta);
            cb->sleeping = false;
            cb->sleepTimer = 0.0f;
            if (delta.z > 0.0f && (cb->origin.z + cb->bboxCenter.z - chz) < newMx.z + 0.5f) {
                cb->origin.z = newMx.z + chz - cb->bboxCenter.z + 0.5f;
            }
            s_cubeCarryGen[c] = s_carryStepGen;
        }
    }
    return blockedByCeiling;
}

static float door_rot_angle(const Entity* e) {
    float sign = (e->spawnflags & 2) ? -1.0f : 1.0f;
    // Valve Source func_door_rotating rotates clockwise (-yaw) around Z-axis by default when reverse (bit 2) is unset
    if (e->brushModel > 0 && !(e->spawnflags & (64 | 128))) sign = -sign;
    return e->rotDist * e->progress * sign;
}

static Vec3 compose_source_angles(Vec3 dAng, Vec3 localAng) {
    Vec3 pf, pr, pu, cf, cr, cu;
    angles_to_basis(dAng.x, dAng.y, dAng.z, &pf, &pr, &pu);
    Vec3 pl = v3_neg(pr);
    angles_to_basis(localAng.x, localAng.y, localAng.z, &cf, &cr, &cu);
    Vec3 cl = v3_neg(cr);
    Vec3 wf = v3_add(v3_mul(pf, cf.x), v3_add(v3_mul(pl, cf.y), v3_mul(pu, cf.z)));
    Vec3 wl = v3_add(v3_mul(pf, cl.x), v3_add(v3_mul(pl, cl.y), v3_mul(pu, cl.z)));
    Vec3 wu = v3_add(v3_mul(pf, cu.x), v3_add(v3_mul(pl, cu.y), v3_mul(pu, cu.z)));
    float horiz = sqrtf(wf.x * wf.x + wf.y * wf.y);
    if (horiz > 1e-4f) {
        return v3(atan2f(-wf.z, horiz) * P3_RAD2DEG,
                  atan2f(wf.y, wf.x) * P3_RAD2DEG,
                  atan2f(wl.z, wu.z) * P3_RAD2DEG);
    }
    return v3((wf.z < 0.0f) ? 90.0f : -90.0f,
              atan2f(-wl.x, wl.y) * P3_RAD2DEG,
              0.0f);
}

static Vec3 s_parOldOrig[MAX_ENTITIES];
static Vec3 s_parOldAng[MAX_ENTITIES];

static void sync_parented_children(bool carryRiders, Vec3 pExt) {
    // Snapshot pre-step transforms so multi-pass hierarchy convergence never triggers
    // bogus intermediate deltas or partial rider carrying (fixes Ch 15 nested pillar lifts!).
    for (int pi = 0; pi < s_parentedCount; pi++) {
        int i = s_parentedIdx[pi];
        s_parOldOrig[pi] = g_ents[i].origin;
        s_parOldAng[pi]  = g_ents[i].angles;
    }

    // 4 passes for deep multi-level hierarchies (e.g. Ch 15's 4-level lift_pillar -> lift_brush_a10_*)
    for (int pass = 0; pass < 4; pass++) {
        for (int pi = 0; pi < s_parentedCount; pi++) {
            int i = s_parentedIdx[pi];
            Entity* e = &g_ents[i];
            if (!e->used || e->isTemplate || e->parentIdx < 0 || e->parentIdx >= g_entCount) continue;
            const Entity* par = &g_ents[e->parentIdx];
            if (!par->used) continue;

            Vec3 localOrig = e->baseOrigin;
            Vec3 localAng  = e->baseAngles;
            if (e->kind == ENT_FUNC_DOOR || e->kind == ENT_FUNC_MOVELINEAR) {
                if (e->isRotating) {
                    float ang = door_rot_angle(e);
                    if (e->spawnflags & 64)       localAng.z += ang;
                    else if (e->spawnflags & 128) localAng.x += ang;
                    else                          localAng.y += ang;
                } else {
                    localOrig = v3_add(e->baseOrigin, v3_mul(e->moveDir, e->moveDist * e->progress));
                }
            }

            Vec3 dAng = v3_sub(par->angles, e->parentBaseAngles);
            Vec3 rel = v3_sub(localOrig, e->parentBaseOrigin);
            if (fabsf(dAng.x) > 0.01f || fabsf(dAng.y) > 0.01f || fabsf(dAng.z) > 0.01f) {
                Vec3 fwd, right, up;
                angles_to_basis(dAng.x, dAng.y, dAng.z, &fwd, &right, &up);
                Vec3 left = v3_neg(right);
                Vec3 rRel = v3_add(v3_mul(fwd, rel.x), v3_add(v3_mul(left, rel.y), v3_mul(up, rel.z)));
                e->origin = v3_add(par->origin, rRel);
                e->angles = compose_source_angles(dAng, localAng);
            } else {
                e->origin = v3_add(par->origin, rel);
                e->angles = localAng;
            }
        }
    }

    if (carryRiders) {
        for (int pi = 0; pi < s_parentedCount; pi++) {
            int i = s_parentedIdx[pi];
            Entity* e = &g_ents[i];
            if (!e->used || e->isTemplate || e->parentIdx < 0 || e->parentIdx >= g_entCount) continue;
            Vec3 oldOrigin = s_parOldOrig[pi];
            Vec3 delta = v3_sub(e->origin, oldOrigin);
            bool rotated = (v3_len2(v3_sub(e->angles, s_parOldAng[pi])) > 1e-4f);
            if (v3_len2(delta) > 1e-6f || rotated) {
                portal_on_entity_moved(i, delta, rotated);
                if (e->solid && e->brushModel > 0 && v3_len2(delta) > 1e-6f) {
                    carry_riders_on_moving_brush(e, oldOrigin, e->origin, pExt);
                }
            }
        }
    }
}

void entity_sync_parents(void) {
    rebuild_fast_indices();
    sync_parented_children(false, v3(15.0f, 15.0f, 34.0f));
}

void entity_update(float dt) {
    s_playerCarriedThisStep = false;
    g_player.inChutePush = false;
    g_player.gravityScale = 1.0f;
    s_carryStepGen++;
    if (s_carryStepGen == 0) {
        memset(s_cubeCarryGen, 0, sizeof(s_cubeCarryGen));
        s_carryStepGen = 1;
    }
    // Update chamber number dynamically inside 2-chamber maps (Ch 00->01, 02->03, 04->05, 06->07, 11->12)!
    {
        const char* wantLabel = NULL;
        if      (strncmp(g_map.name, "testchmb_a_00", 13) == 0) wantLabel = (g_player.pos.z > 480.0f) ? "01" : "00";
        else if (strncmp(g_map.name, "testchmb_a_01", 13) == 0) wantLabel = (g_player.pos.z > 420.0f) ? "03" : "02";
        else if (strncmp(g_map.name, "testchmb_a_02", 13) == 0) wantLabel = (g_player.pos.z > 420.0f) ? "05" : "04";
        else if (strncmp(g_map.name, "testchmb_a_03", 13) == 0) wantLabel = (g_player.pos.z > 700.0f) ? "07" : "06";
        else if (strncmp(g_map.name, "testchmb_a_07", 13) == 0) wantLabel = (g_player.pos.z > 720.0f) ? "12" : "11";
        if (wantLabel && strcmp(g_map.chamberLabel, wantLabel) != 0) {
            bool movedUp = atoi(wantLabel) > atoi(g_map.chamberLabel);
            strncpy(g_map.chamberLabel, wantLabel, sizeof(g_map.chamberLabel) - 1);
            g_map.chamberLabel[sizeof(g_map.chamberLabel) - 1] = 0;
            if (movedUp) {
                char msg[48];
                snprintf(msg, sizeof(msg), "TEST CHAMBER %s", wantLabel);
                player_show_msg(msg, 3.0f);
                g_pendingAutosave = true;
            }
        }
    }

    // Keep Chamber 00 countdown clock & portal opening 100% sample-locked to GLaDOS's voice!
    if (g_portalTimerActive) {
        if (strncmp(g_map.name, "testchmb_a_00", 13) == 0 && sound_voice_active()) {
            g_portalTimer = sound_voice_remaining_sec();
        } else {
            g_portalTimer -= dt;
        }
        if (g_portalTimer <= 0.0f) {
            g_portalTimer = 0.0f;
            g_portalTimerActive = false;
            if (strncmp(g_map.name, "testchmb_a_00", 13) == 0 && !portal_both_active()) {
                entity_queue_input("portal_blue_0", "SetActivatedState", "1", 0.0f);
                entity_queue_input("portal_red_0", "SetActivatedState", "1", 0.05f);
            }
        }
    }

    // Deterministic I/O event queue:
    // 1. Decrement timers once, then drain ready events (plus up to 3 same-tick zero-delay relay hops so
    //    unparent/SetParent chains like Ch 02 & Ch 11 rotating portal guns execute atomically with zero jitter!)
    // 2. Sort ready entries by ascending timer so delay=0.00 ALWAYS runs strictly before delay=0.01 (fixes Chamber 00 Pt 2!)
    for (int i = 0; i < MAX_IO_QUEUE; i++) {
        if (s_ioQueue[i].used) s_ioQueue[i].timer -= dt;
    }
    for (int ioPass = 0; ioPass < 4; ioPass++) {
        int readyIdx[MAX_IO_QUEUE];
        float readyTime[MAX_IO_QUEUE];
        int nReady = 0;
        for (int i = 0; i < MAX_IO_QUEUE; i++) {
            if (!s_ioQueue[i].used) continue;
            if (s_ioQueue[i].timer <= 0.0f) {
                readyIdx[nReady] = i;
                readyTime[nReady] = s_ioQueue[i].timer;
                nReady++;
            }
        }
        if (nReady == 0) break;
        for (int a = 1; a < nReady; a++) {
            int ki = readyIdx[a]; float kt = readyTime[a];
            int b = a - 1;
            while (b >= 0 && readyTime[b] > kt) {
                readyIdx[b + 1] = readyIdx[b];
                readyTime[b + 1] = readyTime[b];
                b--;
            }
            readyIdx[b + 1] = ki;
            readyTime[b + 1] = kt;
        }
        for (int r = 0; r < nReady; r++) {
            int i = readyIdx[r];
            if (!s_ioQueue[i].used) continue;
            IoEvent ev = s_ioQueue[i];
            s_ioQueue[i].used = false;
            if (stricmp_p3(ev.target, "!self") == 0) {
                if (ev.selfIdx >= 0 && ev.selfIdx < g_entCount && g_ents[ev.selfIdx].used) {
                    execute_input(&g_ents[ev.selfIdx], ev.input, ev.param, ev.activatorIdx);
                }
            } else if (stricmp_p3(ev.target, "!activator") == 0) {
                if (ev.activatorIdx >= 0 && ev.activatorIdx < g_entCount && g_ents[ev.activatorIdx].used) {
                    execute_input(&g_ents[ev.activatorIdx], ev.input, ev.param, ev.activatorIdx);
                }
            } else {
                for (int j = 0; j < g_entCount; j++) {
                    if (g_ents[j].used && !g_ents[j].isTemplate && wildcard_match(ev.target, g_ents[j].targetname)) {
                        execute_input(&g_ents[j], ev.input, ev.param, ev.activatorIdx);
                    }
                }
            }
        }
    }

    Vec3 pExt = v3(15.0f, 15.0f, g_player.crouched ? 18.0f : 34.0f);
    bool anyElevMoving = false;
    float bestElevDist = 1e9f;
    bool touchingPoison = false;
    bool touchingFire = false;

    for (int i = 0; i < g_entCount; i++) {
        Entity* e = &g_ents[i];
        if (!e->used || e->isTemplate) continue;

        if (e->kind == ENT_FUNC_DOOR || e->kind == ENT_FUNC_MOVELINEAR) {
            float diff = e->targetProg - e->progress;
            if (fabsf(diff) > 1e-6f) {
                Vec3 oldOrigin = e->origin;
                float oldProgress = e->progress;
                float distRef = e->isRotating ? fabsf(e->rotDist) : e->moveDist;
                float step = (distRef < 0.5f) ? 2.0f : ((e->speed / fmaxf(1.0f, distRef)) * dt);
                bool reachedEnd = (fabsf(diff) <= step + 0.0002f);
                if (reachedEnd) e->progress = e->targetProg;
                else            e->progress += (diff > 0 ? step : -step);
                bool blockedByRider = false;
                if (e->parentIdx < 0) {
                    if (e->isRotating) {
                        float ang = door_rot_angle(e);
                        e->angles = e->baseAngles;
                        if (e->spawnflags & 64)       e->angles.z += ang;
                        else if (e->spawnflags & 128) e->angles.x += ang;
                        else                          e->angles.y += ang;
                        if (e->model && e->hasPropCollider) e->solid = (e->progress < 0.25f);
                    } else {
                        e->origin = v3_add(e->baseOrigin, v3_mul(e->moveDir, e->moveDist * e->progress));
                        if (carry_riders_on_moving_brush(e, oldOrigin, e->origin, pExt)) {
                            // Rider hit a ceiling (e.g. Ch 19 door_push_up_pipe): hold door below player until player exits shaft!
                            e->origin = oldOrigin;
                            e->progress = oldProgress;
                            blockedByRider = true;
                            if (e->moveDir.z > 0.5f && e->progress > 0.7f && e->waitTime > 0.0f) {
                                if (e->timer <= 0.0f) e->timer = e->waitTime;
                                e->timer -= dt;
                                if (e->timer <= 0.0f) {
                                    e->targetProg = 0.0f;
                                    entity_fire_output(e, "OnClose");
                                }
                            }
                        }
                    }
                } else if (e->isRotating && e->model && e->hasPropCollider) {
                    e->solid = (e->progress < 0.25f);
                }
                if (reachedEnd && !blockedByRider) {
                    entity_fire_output(e, e->progress > 0.5f ? "OnFullyOpen" : "OnFullyClosed");
                    if (e->progress > 0.5f && e->waitTime > 0.0f) e->timer = e->waitTime;
                }
                // Chamber 11: once door_launcher_room opens, disable trigger_unstuck_rm6 so the ending never plays "trapped"!
                if (e->progress > 0.35f && stricmp_p3(e->targetname, "door_launcher_room") == 0) {
                    for (int ti = 0; ti < g_entCount; ti++) {
                        if (g_ents[ti].used && stricmp_p3(g_ents[ti].targetname, "trigger_unstuck_rm6") == 0) {
                            g_ents[ti].enabled = false;
                        }
                    }
                }
            } else if (e->progress > 0.5f && e->timer > 0.0f) {
                e->timer -= dt;
                if (e->timer <= 0.0f) {
                    e->targetProg = 0.0f;
                    entity_fire_output(e, "OnClose");
                }
            }
            // Unlocked prop_door_rotating (Ch 18/19/Escape): also swing open smoothly if player walks right up against it
            if (e->model && e->isRotating && !e->locked && e->targetProg < 0.5f) {
                Vec3 dc = v3_mul(v3_add(e->colMin, e->colMax), 0.5f);
                float dx = g_player.pos.x - dc.x, dy = g_player.pos.y - dc.y;
                if (dx * dx + dy * dy < 54.0f * 54.0f && fabsf(g_player.pos.z - dc.z) < 64.0f) {
                    e->targetProg = 1.0f;
                    sound_play(SND_BUTTON, 0.55f);
                    entity_fire_output(e, "OnOpen");
                }
            }
        } else if (e->isElevatorDoor && e->visible && e->solid && !e->locked) {
            // Auto-open stationary, unsealed chamber elevator doors when approached (fixes Ch 09 exit & direct-spawn entrances!)
            bool parentStopped = (e->parentIdx < 0 || e->parentIdx >= g_entCount ||
                                  fabsf(g_ents[e->parentIdx].targetProg) < 0.5f);
            if (parentStopped) {
                float dx = g_player.pos.x - e->origin.x;
                float dy = g_player.pos.y - e->origin.y;
                float dz = g_player.pos.z - (e->origin.z + 36.0f);
                if (dx * dx + dy * dy < 145.0f * 145.0f && fabsf(dz) < 72.0f) {
                    e->visible = false;
                    e->solid = false;
                    sound_play(SND_BUTTON, 0.65f);
                }
            }
        } else if (e->kind == ENT_FUNC_ROTATING && e->enabled) {
            float sign = (e->spawnflags & 2) ? -1.0f : 1.0f;
            float dAng = e->speed * dt * sign;
            if (e->spawnflags & 4)      e->angles.z = fmodf(e->angles.z + dAng, 360.0f); // X axis
            else if (e->spawnflags & 8) e->angles.x = fmodf(e->angles.x + dAng, 360.0f); // Y axis
            else                        e->angles.y = fmodf(e->angles.y + dAng, 360.0f); // Z axis
        } else if (e->kind == ENT_FUNC_TRACKTRAIN && fabsf(e->targetProg) > 0.5f && e->target[0]) {
            Entity* dest = find_path_track_by_name(e->target);
            if (dest && !dest->pathDisabled) {
                Vec3 oldOrigin = e->origin;
                Vec3 to = v3_sub(dest->origin, e->origin);
                float dist = v3_len(to);
                float spd = e->speed > 10.0f ? e->speed : (strstr(e->targetname, "train_brain_core") ? 280.0f : 90.0f);
                if (dist <= spd * dt + 1.0f) {
                    e->origin = dest->origin;
                    carry_riders_on_moving_brush(e, oldOrigin, e->origin, pExt);
                    bool goingBack = (e->targetProg < -0.5f);
                    if (stricmp_p3(dest->targetname, "a05_a06_track_elevator_p1") == 0) {
                        // Chamber 09 exit elevator has landed solidly at doorway level — unblock entry!
                        entity_queue_input("a05-a06_block_crazy_player", "Disable", "", 0.0f);
                    }
                    entity_fire_output_ex(dest, "OnPass", NULL, i);
                    if (goingBack) {
                        Entity* prev = find_prev_path_track(dest->targetname);
                        if (prev && e->targetProg < -0.5f) {
                            strncpy(e->target, prev->targetname, sizeof(e->target) - 1);
                            e->target[sizeof(e->target) - 1] = 0;
                        } else if (e->targetProg < -0.5f) {
                            e->targetProg = 0.0f;
                        }
                    } else {
                        const char* nextTgt = (dest->useAltPath && dest->altTarget[0]) ? dest->altTarget : dest->target;
                        if (nextTgt[0] && e->targetProg > 0.5f) {
                            strncpy(e->target, nextTgt, sizeof(e->target) - 1);
                            e->target[sizeof(e->target) - 1] = 0;
                        } else if (e->targetProg > 0.5f) {
                            e->targetProg = 0.0f;
                        }
                    }
                } else {
                    Vec3 move = v3_mul(to, (spd * dt) / dist);
                    e->origin = v3_add(e->origin, move);
                    carry_riders_on_moving_brush(e, oldOrigin, e->origin, pExt);
                }
                if (v3_dist(e->origin, oldOrigin) > 0.01f) {
                    // Check if this moving tracktrain is an elevator (O(1) precomputed flag!)
                    bool isElev = (e->hasElevChild ||
                                   strstr(e->targetname, "elevator") != NULL ||
                                   stricmp_p3(e->targetname, "body") == 0);
                    if (isElev) {
                        anyElevMoving = true;
                        float dPl = v3_dist(g_player.pos, e->origin);
                        if (dPl < bestElevDist) bestElevDist = dPl;
                    }
                }
            }
        } else if (e->isGladosBody && e->enabled) {
            if (g_endingPhase == END_GLADOS_DESTROY) {
                // Violently shake, tilt, dismantle, and pull GLaDOS up into the ceiling portal vortex!
                float t = g_endingTimer;
                float amp = (t < 7.0f) ? (4.0f + t * 2.8f) : (24.0f + (t - 7.0f) * 4.0f);
                float lift = (t > 6.5f) ? ((t - 6.5f) * (t - 6.5f) * 14.0f) : 0.0f;
                e->origin.x = e->baseOrigin.x + sinf(t * 29.0f) * amp;
                e->origin.y = e->baseOrigin.y + cosf(t * 23.0f) * amp;
                e->origin.z = e->baseOrigin.z + lift + sinf(t * 37.0f) * (amp * 0.5f);
                e->angles.x = sinf(t * 17.0f) * (12.0f + t * 3.5f);
                e->angles.y = e->baseAngles.y + t * (28.0f + t * 8.0f) + sinf(t * 31.0f) * 18.0f;
                e->angles.z = cosf(t * 19.0f) * (10.0f + t * 3.0f);
            } else {
                // GLaDOS smoothly turns her head/body to watch the player around the chamber!
                float dx = g_player.pos.x - e->origin.x;
                float dy = g_player.pos.y - e->origin.y;
                if (dx * dx + dy * dy > 16.0f) {
                    float wantYaw = atan2f(dy, dx) * P3_RAD2DEG - 90.0f;
                    float dyaw = wantYaw - e->angles.y;
                    while (dyaw > 180.0f) dyaw -= 360.0f;
                    while (dyaw < -180.0f) dyaw += 360.0f;
                    e->angles.y += dyaw * clampf(dt * 3.0f, 0.0f, 1.0f);
                    e->angles.x = sinf(g_playTimeSec * 1.15f) * 3.0f;
                }
            }
        } else if (g_endingPhase == END_GLADOS_DESTROY && e->visible &&
                   strncmp(e->targetname, "Destructo_glados", 16) == 0) {
            // Dismantle debris pieces fly apart and get sucked up into the ceiling vortex!
            float t = g_endingTimer;
            float seed = (float)(i * 1.73f);
            float spread = (t > 2.0f) ? ((t - 2.0f) * 38.0f) : 0.0f;
            float lift = (t > 4.5f) ? ((t - 4.5f) * (t - 4.5f) * 18.0f) : 0.0f;
            e->origin.x = e->baseOrigin.x + cosf(seed + t * 1.4f) * spread;
            e->origin.y = e->baseOrigin.y + sinf(seed + t * 1.4f) * spread;
            e->origin.z = e->baseOrigin.z + lift + sinf(t * 21.0f + seed) * 12.0f;
            e->angles.x += dt * (45.0f + (i & 3) * 28.0f);
            e->angles.y += dt * (65.0f + (i & 7) * 22.0f);
            e->angles.z += dt * (35.0f + (i & 3) * 19.0f);
        } else if (e->kind == ENT_ROCKET_TURRET) {
            e->hasLaser = false;
            if (!e->enabled) continue;
            // Rocket Turret (Escape 01 glass tube & Escape 02 GLaDOS Boss Fight!): aims at player with visible laser & fires portaling rockets!
            Vec3 turretEye = v3_add(e->origin, v3(0, 0, 28.0f));
            Vec3 aimPt = v3_sub(player_eye_pos(), v3(0, 0, 18.0f));
            Vec3 toPl = v3_sub(aimPt, turretEye);
            float dist = v3_len(toPl);
            if (dist > 32.0f && dist < 1600.0f) {
                float pAng, yAng;
                basis_to_angles(v3_mul(toPl, 1.0f / dist), &pAng, &yAng);
                e->angles.y = yAng;
                // Check line of sight (passes through grates AND breakable glass windows in Escape 01!)
                TraceResult los = map_trace_ray(turretEye, aimPt, MASK_SHOT_PORTAL);
                bool canSeeThroughGlass = (los.hitEnt >= 0 && los.hitEnt < g_entCount && g_ents[los.hitEnt].isBreakable);
                if (los.fraction > 0.85f || canSeeThroughGlass) {
                    e->hasLaser = true;
                    e->laserEnd = aimPt;
                    float prevTimer = e->timer;
                    e->timer -= dt;
                    if (prevTimer > 0.55f && e->timer <= 0.55f) {
                        sound_play(SND_TURRET_PING, 0.85f);
                    }
                    if (e->timer <= 0.0f) {
                        e->timer = 3.2f;
                        for (int r = 0; r < MAX_ROCKETS; r++) {
                            if (!g_rockets[r].active) {
                                g_rockets[r].active = true;
                                g_rockets[r].turretEnt = i;
                                g_rockets[r].pos = v3_add(turretEye, v3_mul(toPl, 28.0f / dist));
                                g_rockets[r].vel = v3_mul(toPl, 380.0f / dist);
                                g_rockets[r].life = 8.0f;
                                sound_play(SND_PORTAL_ORANGE, 0.85f);
                                break;
                            }
                        }
                    }
                } else {
                    if (e->timer < 0.8f) e->timer = 0.8f;
                }
            }
        } else if (e->kind == ENT_ENERGY_LAUNCHER && e->enabled) {
            // Auto-fire High Energy Pellets whenever active ball count < ballCount (fixes Chamber 06 & all pellet rooms!)
            int activeFromMe = 0;
            for (int b = 0; b < MAX_ENERGYBALLS; b++) {
                if (g_balls[b].active && g_balls[b].launcherEnt == i) activeFromMe++;
            }
            if (activeFromMe < e->ballCount) {
                e->timer -= dt;
                if (e->timer <= 0.0f) {
                    e->timer = e->waitTime > 0.2f ? e->waitTime : 2.0f;
                    Vec3 fwd;
                    angles_to_basis(e->angles.x, e->angles.y, e->angles.z, &fwd, NULL, NULL);
                    spawn_energy_ball(i, e->origin, fwd, e->speed, e->ballLife);
                    entity_fire_output(e, "OnPostSpawnBall");
                }
            }
        } else if (e->kind == ENT_CHOREO_SCENE && e->scenePlaying) {
            e->timer += dt;
            bool ownsAudio = (e->sceneHasAudio && s_activeVoiceEnt == i);
            bool done = ownsAudio ? (e->timer > 0.35f && !sound_voice_active()) : (e->timer >= 1.5f);
            if (done) {
                e->scenePlaying = false;
                if (s_activeVoiceEnt == i) s_activeVoiceEnt = -1;
                if (stricmp_p3(e->sceneBase, "ai_00_a_entry") == 0) {
                    // Open Chamber 00 starter portal right on GLaDOS's final count!
                    g_portalTimer = 0.0f;
                    g_portalTimerActive = false;
                    entity_queue_input("portal_blue_0", "SetActivatedState", "1", 0.0f);
                    entity_queue_input("portal_red_0", "SetActivatedState", "1", 0.05f);
                }
                entity_fire_output(e, "OnCompletion");
            }
        } else if (e->kind == ENT_LOGIC_TIMER && e->enabled && e->waitTime > 0.1f) {
            e->timer += dt;
            if (e->timer >= e->waitTime) {
                e->timer = 0.0f;
                entity_fire_output(e, "OnTimer");
            }
        } else if (e->kind == ENT_PORTAL_DETECTOR && e->enabled) {
            Vec3 c = brush_center(e);
            Vec3 ext = v3_add(e->halfExt, v3(20, 20, 20));
            uint8_t mask = 0;
            for (int p = 0; p < 2; p++) {
                if (g_portals[p].active && aabb_overlap(g_portals[p].center, v3(16, 16, 16), c, ext)) {
                    mask |= (uint8_t)(1u << p);
                }
            }
            if (mask && portal_both_active()) mask |= 4u; // Bit 2 tracks linked state so placing the 2nd portal later also fires!
            if (mask != e->portalDetMask) {
                uint8_t added = mask & ~e->portalDetMask;
                if (added & 1u) entity_fire_output(e, "OnStartTouchPortal1");
                if (added & 2u) entity_fire_output(e, "OnStartTouchPortal2");
                if (added & 3u) entity_fire_output(e, "OnStartTouchPortal");
                if (added & 4u) entity_fire_output(e, "OnStartTouchLinkedPortal");
                if (((mask & 3u) == 3u) && ((e->portalDetMask & 3u) != 3u)) {
                    entity_fire_output(e, "OnStartTouchBothLinkedPortals");
                }
                if ((e->portalDetMask & 3u) && !(mask & 3u)) entity_fire_output(e, "OnEndTouchPortal");
                e->portalDetMask = mask;
            }
        } else if (e->kind == ENT_TRIGGER_PUSH && e->enabled) {
            Vec3 c = brush_center(e);
            bool affectPlayer = (e->spawnflags == 0) || ((e->spawnflags & 1) != 0);
            bool affectPhys   = (e->spawnflags == 0) || ((e->spawnflags & 8) != 0);
            bool isChute = (e->speed >= 200.0f && fabsf(e->moveDir.z) <= 0.5f);
            bool hitPush = false;
            if (affectPlayer) {
                if (isChute) {
                    // Test player XY center against exact chute bounds (no XY padding!) so perpendicular
                    // T-junction chutes (e.g. Ch 19 *101 +X meeting *184 +Y at x=1600) never overlap or fight!
                    hitPush = (fabsf(g_player.pos.x - c.x) <= e->halfExt.x &&
                               fabsf(g_player.pos.y - c.y) <= e->halfExt.y &&
                               fabsf(g_player.pos.z - c.z) <= (e->halfExt.z + pExt.z + 6.0f));
                } else {
                    hitPush = aabb_overlap(g_player.pos, pExt, c, e->halfExt);
                }
            }
            if (hitPush) {
                float curAlong = v3_dot(g_player.vel, e->moveDir);
                if (e->moveDir.z > 0.5f) {
                    // Upward lift/float (e.g. Escape 02 ending)
                    float maxUp = fmaxf(e->speed * 1.5f, 220.0f);
                    if (curAlong < maxUp) {
                        float add = fminf(maxUp - curAlong, e->speed * dt * 3.0f);
                        g_player.vel = v3_add(g_player.vel, v3_mul(e->moveDir, add));
                    }
                    if (e->speed > 15.0f) g_player.onGround = false;
                } else {
                    // Horizontal suction / fan draft: overcome ground friction cleanly up to authored e->speed!
                    if (isChute) g_player.inChutePush = true;
                    float accel = (e->speed >= 150.0f) ? fmaxf(e->speed * 10.0f, 1800.0f) : (e->speed * 4.5f);
                    if (curAlong < e->speed) {
                        float add = fminf(e->speed - curAlong, accel * dt);
                        g_player.vel = v3_add(g_player.vel, v3_mul(e->moveDir, add));
                    }
                    if (isChute) {
                        // High-speed vacuum chute: smoothly center player onto tube axis so corners/drop-holes never snag!
                        Vec3 alongV = v3_mul(e->moveDir, v3_dot(g_player.vel, e->moveDir));
                        Vec3 perpV  = v3_sub(g_player.vel, alongV);
                        if (e->halfExt.x <= 48.0f && fabsf(e->moveDir.x) < 0.25f) {
                            perpV.x = clampf((c.x - g_player.pos.x) * 6.0f, -180.0f, 180.0f);
                        } else {
                            perpV.x *= fmaxf(0.0f, 1.0f - 8.0f * dt);
                        }
                        if (e->halfExt.y <= 48.0f && fabsf(e->moveDir.y) < 0.25f) {
                            perpV.y = clampf((c.y - g_player.pos.y) * 6.0f, -180.0f, 180.0f);
                        } else {
                            perpV.y *= fmaxf(0.0f, 1.0f - 8.0f * dt);
                        }
                        g_player.vel = v3_add(alongV, perpV);
                    }
                }
            }
            if (affectPhys) {
                Vec3 push = v3_mul(e->moveDir, e->speed * dt * 2.5f);
                for (int pi = 0; pi < s_physEntCount; pi++) {
                    Entity* p = &g_ents[s_physEntIdx[pi]];
                    if (p->used && !p->isTemplate && p->kind == ENT_PROP_PHYSICS && !p->held && !p->motionDisabled) {
                        if (aabb_overlap(v3_add(p->origin, p->bboxCenter), p->halfExt, c, e->halfExt)) {
                            float curP = v3_dot(p->vel, e->moveDir);
                            if (curP < e->speed) p->vel = v3_add(p->vel, push);
                            p->onGround = false;
                            p->sleeping = false;
                            p->sleepTimer = 0.0f;
                        }
                    }
                }
            }
        } else if (e->kind == ENT_TRIGGER_LOOK && e->enabled) {
            if (aabb_overlap(g_player.pos, pExt, brush_center(e), e->halfExt)) {
                bool looking = true;
                if (e->target[0]) {
                    looking = false;
                    Vec3 eye = player_eye_pos();
                    Vec3 fwd;
                    angles_to_basis(g_player.pitch, g_player.yaw, 0.0f, &fwd, NULL, NULL);
                    for (int tk = 0; tk < g_entCount; tk++) {
                        if (g_ents[tk].used && !g_ents[tk].isTemplate &&
                            stricmp_p3(g_ents[tk].targetname, e->target) == 0) {
                            Vec3 toT = v3_sub(g_ents[tk].origin, eye);
                            float dT = v3_len(toT);
                            if (dT > 1.0f && v3_dot(fwd, toT) / dT > 0.78f) {
                                looking = true;
                            }
                            break;
                        }
                    }
                }
                if (looking) {
                    e->timer += dt;
                    if (e->timer >= 0.5f) {
                        e->enabled = false;
                        e->timer = 0.0f;
                        entity_fire_output(e, "OnTrigger");
                    }
                } else {
                    e->timer = 0.0f;
                }
            } else {
                e->timer = 0.0f;
            }
        } else if (e->kind == ENT_SECURITY_CAMERA && e->enabled && e->visible) {
            // Smoothly track Chell with yaw & pitch
            Vec3 toPl = v3_sub(player_eye_pos(), e->origin);
            float dist = v3_len(toPl);
            if (dist > 16.0f && dist < 1200.0f) {
                float wantY = atan2f(toPl.y, toPl.x) * P3_RAD2DEG;
                float wantP = -atan2f(toPl.z, sqrtf(toPl.x * toPl.x + toPl.y * toPl.y)) * P3_RAD2DEG;
                float dy = wantY - e->angles.y;
                while (dy > 180.0f) dy -= 360.0f;
                while (dy < -180.0f) dy += 360.0f;
                e->angles.y += dy * clampf(dt * 4.0f, 0.0f, 1.0f);
                e->angles.x += (clampf(wantP, -45.0f, 55.0f) - e->angles.x) * clampf(dt * 4.0f, 0.0f, 1.0f);
            }
            // Detach camera into a falling physics prop ONLY if BOTH portals are active under/behind it!
            if (portal_both_active()) {
                for (int p = 0; p < 2; p++) {
                    if (g_portals[p].active && v3_dist(g_portals[p].center, e->origin) < 46.0f) {
                        e->kind = ENT_PROP_PHYSICS;
                        e->solid = true;
                        e->sleeping = false;
                        e->onGround = false;
                        e->vel = v3_mul(g_portals[p].normal, 95.0f);
                        // Immediately fit physics halfExt/bboxCenter to camera mesh so its head never sinks through floor!
                        update_phys_prop_bounds(e);
                        sound_play_3d(SND_ENERGY_BOUNCE, 0.8f, e->origin, 750.0f);
                        // Play one of Valve's 5 real GLaDOS "camera destroyed" voice lines!
                        if (!sound_voice_active()) {
                            char camVo[32];
                            snprintf(camVo, sizeof(camVo), "cam_destroyed_%d", (s_camDestroyCount++ % 5) + 1);
                            sound_play_voice(camVo);
                        }
                        entity_fire_output(e, "OnDestruct");
                        entity_fire_output(e, "OnDetached");
                        rebuild_fast_indices();
                        break;
                    }
                }
            }
        } else if (e->kind == ENT_WEAPON_PORTALGUN && e->visible) {
            // Keep weapon_portalgun aligned with its pedestal/Hammer angles (never spin independently, which broke Ch 02 & Ch 11 ratchet aiming!)
            if (v3_dist(g_player.pos, e->origin) < 58.0f) {
                e->visible = false;
                e->used = false;
                g_player.hasPortalGun = true;
                if (e->canFirePortal1) g_player.canBlue = true;
                if (e->canFirePortal2) g_player.canOrange = true;
                sound_play(SND_PORTAL_OPEN, 0.9f);
                player_show_msg(g_player.canOrange ? "DUAL PORTAL DEVICE ACQUIRED" : "PORTAL DEVICE ACQUIRED (L = BLUE)", 4.0f);
                entity_fire_output(e, "OnPlayerPickup");
            }
        } else if (e->kind == ENT_PROP_PHYSICS || e->kind == ENT_TURRET) {
            if (e->held) {
                Vec3 eye = player_eye_pos();
                Vec3 fwd;
                angles_to_basis(g_player.pitch, g_player.yaw, 0.0f, &fwd, NULL, NULL);
                Vec3 holdDir = fwd;
                Vec3 targetCenter;
                Vec3 targetPos;
                // Allow holding a cube/turret/core cleanly THROUGH an active linked portal without wall interference!
                int pIdx = -1;
                Vec3 exEye, exDir;
                float rem = 0.0f;
                if (portal_ray_enter(eye, fwd, 68.0f, &pIdx, &exEye, &exDir, &rem) && rem > 2.0f) {
                    holdDir = exDir;
                    float exDist = clampf(rem, 18.0f, 56.0f);
                    Vec3 exWant = v3_add(exEye, v3_mul(exDir, exDist));
                    TraceResult tr = map_trace_box(exEye, exWant, v3(11, 11, 11), MASK_SOLID, true);
                    targetCenter = tr.endpos;
                    if (e->kind == ENT_TURRET) {
                        TraceResult trF = map_trace_box(targetCenter, v3(targetCenter.x, targetCenter.y, targetCenter.z - 26.0f), v3(11, 11, 4), MASK_SOLID, true);
                        targetPos = v3(trF.endpos.x, trF.endpos.y, trF.endpos.z - 4.0f);
                    } else {
                        targetPos = v3_sub(targetCenter, e->bboxCenter);
                    }
                    // Snap cleanly across portal boundary instead of lerping through solid wall
                    if (v3_dist(e->origin, targetPos) > 84.0f) e->origin = targetPos;
                } else {
                    Vec3 want = v3_add(eye, v3_mul(fwd, 58.0f));
                    TraceResult tr = map_trace_box(eye, want, v3(12, 12, 12), MASK_SOLID, true);
                    if (tr.startSolid || v3_dist(eye, tr.endpos) < 26.0f) {
                        // Pressing against a wall: keep held prop cleanly visible in front of near clip plane
                        TraceResult rtr = map_trace_ray(eye, want, MASK_SOLID);
                        float d = fmaxf(26.0f, rtr.fraction * 58.0f - 10.0f);
                        targetCenter = v3_add(eye, v3_mul(fwd, d));
                    } else {
                        targetCenter = tr.endpos;
                    }
                    if (e->kind == ENT_TURRET) {
                        TraceResult trF = map_trace_box(targetCenter, v3(targetCenter.x, targetCenter.y, targetCenter.z - 26.0f), v3(11, 11, 4), MASK_SOLID, true);
                        targetPos = v3(trF.endpos.x, trF.endpos.y, trF.endpos.z - 4.0f);
                    } else {
                        targetPos = v3_sub(targetCenter, e->bboxCenter);
                    }
                    // If returning from across a portal, snap straight back instead of flying across the map through triggers!
                    if (v3_dist(e->origin, targetPos) > 100.0f) e->origin = targetPos;
                }
                if (e->kind == ENT_TURRET) {
                    e->angles.x = 0.0f;
                    e->angles.z = 0.0f;
                }
                // Periodic Personality Core chatter while carried (dedicated channel so GLaDOS never mutes them!)
                if (e->isGladosCore && e->coreType >= 0 && e->coreType <= 2) {
                    e->timer -= dt;
                    if (e->timer <= 0.0f && !sound_core_voice_active()) {
                        static const char* s_corePrefix[3] = { "core_curious_", "core_anger_", "core_cake_" };
                        char vname[32];
                        int n = (s_coreVoIdx[e->coreType]++ % 5) + 1;
                        snprintf(vname, sizeof(vname), "%s%d", s_corePrefix[e->coreType], n);
                        sound_play_core_voice(vname);
                        e->timer = (e->coreType == 1) ? 1.8f : 3.0f;
                    }
                }
                Vec3 prevHeldOrig = e->origin;
                e->origin = v3_add(e->origin, v3_mul(v3_sub(targetPos, e->origin), clampf(dt * 18.0f, 0.0f, 1.0f)));
                // Held prop <-> free prop collision: push other cubes/cameras/turrets smoothly out of the way,
                // and block moving straight through stationary/pinned props!
                Vec3 hCtr = v3_add(e->origin, e->bboxCenter);
                Vec3 hVel = v3_mul(v3_sub(e->origin, prevHeldOrig), dt > 1e-4f ? (1.0f / dt) : 0.0f);
                float hSpd = v3_len(hVel);
                for (int pi = 0; pi < s_physEntCount; pi++) {
                    int k = s_physEntIdx[pi];
                    if (k == i) continue;
                    Entity* o = &g_ents[k];
                    if (!o->used || o->isTemplate || !o->visible || !o->solid || o->held) continue;
                    Vec3 oc = v3_add(o->origin, o->bboxCenter);
                    float ox = (e->halfExt.x + o->halfExt.x) - fabsf(hCtr.x - oc.x);
                    if (ox <= 0.0f) continue;
                    float oy = (e->halfExt.y + o->halfExt.y) - fabsf(hCtr.y - oc.y);
                    if (oy <= 0.0f) continue;
                    float oz = (e->halfExt.z + o->halfExt.z) - fabsf(hCtr.z - oc.z);
                    if (oz <= 0.0f) continue;
                    o->sleeping = false;
                    o->sleepTimer = 0.0f;
                    if (o->motionDisabled) {
                        // Cannot shove a frozen prop: push the held prop back outside it!
                        if (ox <= oy && ox <= oz) e->origin.x += (hCtr.x >= oc.x ? ox : -ox);
                        else if (oy <= oz)        e->origin.y += (hCtr.y >= oc.y ? oy : -oy);
                        else                      e->origin.z += (hCtr.z >= oc.z ? oz : -oz);
                    } else {
                        if (ox <= oy && ox <= oz) {
                            float sgn = (oc.x >= hCtr.x) ? 1.0f : -1.0f;
                            o->origin.x += sgn * ox * 0.85f;
                            o->vel.x += sgn * fminf(140.0f, hSpd * 0.6f + 25.0f);
                            e->origin.x -= sgn * ox * 0.15f;
                        } else if (oy <= oz) {
                            float sgn = (oc.y >= hCtr.y) ? 1.0f : -1.0f;
                            o->origin.y += sgn * oy * 0.85f;
                            o->vel.y += sgn * fminf(140.0f, hSpd * 0.6f + 25.0f);
                            e->origin.y -= sgn * oy * 0.15f;
                        } else {
                            float sgn = (oc.z >= hCtr.z) ? 1.0f : -1.0f;
                            o->origin.z += sgn * oz;
                            if (sgn > 0.0f && o->vel.z < 0.0f) o->vel.z = 0.0f;
                        }
                        if (o->kind == ENT_TURRET && !o->tipped && hSpd > 145.0f) {
                            tip_turret(o, v3(hVel.x * 0.45f, hVel.y * 0.45f, 55.0f));
                        }
                    }
                    hCtr = v3_add(e->origin, e->bboxCenter);
                }
                e->vel = v3(0, 0, 0);
                e->sleeping = false;
                e->sleepTimer = 0.0f;
                float holdYaw = atan2f(holdDir.y, holdDir.x) * P3_RAD2DEG;
                if (e->isGladosCore) {
                    // glados_ball_reference.p3d local +Y is the glowing eye lens -> holdYaw + 90 deg faces player!
                    e->angles.x = 0.0f;
                    e->angles.z = 0.0f;
                    e->angles.y = holdYaw + 90.0f;
                } else {
                    e->angles.y = holdYaw;
                }
            } else if (!e->motionDisabled && !e->sleeping) {
                Vec3 prev = v3_add(e->origin, e->bboxCenter);
                Vec3 center = prev;
                e->vel.z -= 600.0f * dt;
                if (e->onGround) {
                    e->vel.x *= fmaxf(0.0f, 1.0f - 8.0f * dt);
                    e->vel.y *= fmaxf(0.0f, 1.0f - 8.0f * dt);
                }
                step_box_physics(&center, &e->vel, e->halfExt, dt, MASK_SOLID, &e->onGround, false);
                bool portaled = portal_check_teleport(prev, &center, &e->vel, NULL, NULL, false);
                e->origin = v3_sub(center, e->bboxCenter);
                if (e->kind == ENT_TURRET && !e->tipped) {
                    e->cluster = (int16_t)map_point_cluster(v3_add(e->origin, v3(0.0f, 0.0f, 24.0f)));
                    // Dropping a turret through a portal or off a ledge disables & tips it over!
                    if (portaled || (!e->onGround && e->vel.z < -115.0f)) {
                        tip_turret(e, v3(0, 0, 0));
                    }
                }
                // Falling/thrown physics cubes & turrets knock over upright sentry turrets on FAST impact!
                if (v3_len2(e->vel) > 105.0f * 105.0f) {
                    for (int tj = 0; tj < s_physEntCount; tj++) {
                        int tk = s_physEntIdx[tj];
                        if (tk == i) continue;
                        Entity* te = &g_ents[tk];
                        if (!te->used || te->isTemplate || te->kind != ENT_TURRET || te->tipped || te->held) continue;
                        Vec3 tc = v3_add(te->origin, te->bboxCenter);
                        if (aabb_overlap(center, e->halfExt, tc, te->halfExt)) {
                            tip_turret(te, v3(e->vel.x * 0.5f, e->vel.y * 0.5f, 60.0f));
                        }
                    }
                }
                if (e->onGround && v3_len2(e->vel) < 6.0f && !portal_point_near_any(center, 72.0f)) {
                    e->sleepTimer += dt;
                    if (e->sleepTimer > 0.25f) {
                        e->vel = v3(0, 0, 0);
                        e->sleeping = true;
                    }
                } else {
                    e->sleepTimer = 0.0f;
                }
                // Fire OnOutOfWorld if a physics cube/prop falls out of the map into the void!
                if (e->origin.z < -2200.0f && !e->isGladosCore) {
                    bool hasOow = false;
                    for (int oi = 0; oi < e->numOutputs; oi++) {
                        if (stricmp_p3(g_outPool[e->firstOutput + oi].event, "OnOutOfWorld") == 0) {
                            hasOow = true;
                            break;
                        }
                    }
                    entity_fire_output_ex(e, "OnOutOfWorld", NULL, i);
                    if (hasOow) {
                        e->used = false;
                        e->visible = false;
                        e->solid = false;
                        e->enabled = false;
                        rebuild_fast_indices();
                    } else {
                        e->origin = e->baseOrigin;
                        e->vel = v3(0, 0, 0);
                        e->sleeping = false;
                        e->sleepTimer = 0.0f;
                        e->onGround = false;
                    }
                }
            }
            // Authentic Valve Portal 1 Sentry Turret State Machine:
            // 0=IDLE, 1=DEPLOYING, 2=FIRING, 3=SEARCHING, 4=RETRACTING, 5=PICKED_UP, 6=TIPPED_PANIC, 7=DEAD
            if (e->kind == ENT_TURRET) {
                static uint32_t s_turRng = 0x1A2B3C4Du;
                if (e->turretVoCooldown > 0.0f) e->turretVoCooldown -= dt;
                Vec3 tEye = v3_add(e->origin, v3(0.0f, 0.0f, 41.0f));

                if (!e->enabled) {
                    e->hasLaser = false;
                    e->turretAlerted = false;
                    e->turretSeesPl = false;
                    e->turretState = 7;
                    e->turretPose = 0;
                    e->skin = 1;
                } else if (e->tipped) {
                    if (e->turretState == 6) {
                        // TIPPED_PANIC: thrash wildly & shoot erratic bursts for 1.65s before shutting down!
                        e->turretStateTimer -= dt;
                        e->angles.y += sinf(e->turretStateTimer * 28.0f) * 260.0f * dt;
                        e->angles.z = 84.0f;
                        e->turretPose = 2;
                        e->timer -= dt;
                        Vec3 panicFwd;
                        angles_to_basis(0.0f, e->angles.y, 0.0f, &panicFwd, NULL, NULL);
                        Vec3 tMid = v3_add(e->origin, v3(0.0f, 0.0f, 14.0f));
                        TraceResult ltr = map_trace_ray(tMid, v3_add(tMid, v3_mul(panicFwd, 650.0f)), MASK_SHOT_PORTAL);
                        e->laserEnd = ltr.endpos;
                        e->hasLaser = true;
                        if (e->timer <= 0.0f) {
                            e->timer = 0.11f;
                            e->turretPose = 3;
                            sound_play_3d(pick_turret_vo(SND_TURRET_SHOOT1, 3), 0.85f, e->origin, 1450.0f);
                            // Erratic panic bullets can hit & knock over OTHER upright turrets!
                            for (int tj = 0; tj < s_physEntCount; tj++) {
                                int tk = s_physEntIdx[tj];
                                if (tk == i) continue;
                                Entity* ot = &g_ents[tk];
                                if (!ot->used || ot->isTemplate || ot->kind != ENT_TURRET || ot->tipped || ot->held) continue;
                                Vec3 oc = v3_add(ot->origin, ot->bboxCenter);
                                float hitT = 0.0f;
                                if (ray_hits_aabb_t(tMid, panicFwd, ltr.fraction * 650.0f,
                                                    v3_sub(oc, ot->halfExt), v3_add(oc, ot->halfExt), &hitT)) {
                                    tip_turret(ot, v3_mul(panicFwd, 110.0f));
                                    break;
                                }
                            }
                        }
                        if (e->turretStateTimer <= 0.0f) {
                            e->turretState = 7; // DEAD
                            e->hasLaser = false;
                            e->skin = 1; // turret_01_inactive!
                            e->turretPose = 0;
                            sound_play_3d(SND_TURRET_DIE, 0.90f, e->origin, 1200.0f);
                            sound_play_3d(pick_turret_vo(SND_TURRET_VO_DISABLED1, 3), 0.90f, e->origin, 1200.0f);
                        }
                    } else {
                        e->turretState = 7;
                        e->hasLaser = false;
                        e->skin = 1;
                        e->turretPose = 0;
                    }
                } else if (e->held) {
                    // PICKED_UP: open wings, scan laser straight ahead (throttled to ~16 Hz for smooth FPS)
                    e->turretState = 5;
                    e->turretPose = 4; // @carry_pose
                    e->turretLaserTimer -= dt;
                    if (!e->hasLaser || e->turretLaserTimer <= 0.0f) {
                        e->turretLaserTimer = 0.06f;
                        Vec3 tFwd;
                        angles_to_basis(g_player.pitch * 0.4f, e->angles.y, 0.0f, &tFwd, NULL, NULL);
                        TraceResult ltr = map_trace_ray(tEye, v3_add(tEye, v3_mul(tFwd, 600.0f)), MASK_SHOT_PORTAL);
                        e->laserEnd = ltr.endpos;
                        e->hasLaser = true;
                    }
                } else {
                    Vec3 toPl = v3_sub(g_player.pos, tEye);
                    float dist2 = v3_len2(toPl);
                    if (dist2 < 1200.0f * 1200.0f) {
                        e->turretScanTimer -= dt;
                        e->turretLaserTimer -= dt;
                        if (e->turretScanTimer <= 0.0f) {
                            e->turretScanTimer = (e->turretState == 2) ? 0.07f : 0.12f;
                            bool sees = false;
                            if (dist2 > 64.0f && dist2 < 950.0f * 950.0f) {
                                float dist = sqrtf(dist2);
                                Vec3 dirToPl = v3_mul(toPl, 1.0f / dist);
                                Vec3 baseFwd;
                                angles_to_basis(0.0f, e->baseAngles.y, 0.0f, &baseFwd, NULL, NULL);
                                if (v3_dot(baseFwd, dirToPl) > 0.42f && fabsf(dirToPl.z) < 0.40f) {
                                    TraceResult los = map_trace_ray(tEye, g_player.pos, MASK_SHOT_PORTAL);
                                    if (los.fraction > 0.92f) {
                                        int shieldEnt = -1;
                                        float shieldD = ray_hit_phys_prop_ex(tEye, dirToPl, dist, i, &shieldEnt);
                                        if (shieldD >= dist - 2.0f) {
                                            sees = true;
                                        } else if (shieldEnt >= 0 && g_ents[shieldEnt].kind == ENT_TURRET) {
                                            // Turrets are slim/open-legged: check lower-body & side shoulder!
                                            Vec3 tRight;
                                            angles_to_basis(0.0f, g_player.yaw, 0.0f, NULL, &tRight, NULL);
                                            Vec3 altPts[2] = {
                                                v3(g_player.pos.x, g_player.pos.y, g_player.pos.z - 18.0f),
                                                v3_add(g_player.pos, v3_mul(tRight, 12.0f))
                                            };
                                            for (int ap = 0; ap < 2; ap++) {
                                                Vec3 ad = v3_sub(altPts[ap], tEye);
                                                float alen = v3_len(ad);
                                                if (alen > 8.0f) {
                                                    Vec3 adn = v3_mul(ad, 1.0f / alen);
                                                    int s2 = -1;
                                                    if (ray_hit_phys_prop_ex(tEye, adn, alen, i, &s2) >= alen - 2.0f) {
                                                        sees = true;
                                                        break;
                                                    }
                                                }
                                            }
                                        }
                                    }
                                }
                            }
                            e->turretSeesPl = sees;
                        }

                        if (e->turretState == 0) { // IDLE
                            e->turretPose = 0;
                            e->turretAlerted = false;
                            if (e->turretSeesPl) {
                                e->turretState = 1; // DEPLOYING
                                e->turretStateTimer = 0.55f;
                                e->turretPose = 1;
                                sound_play_3d(SND_TURRET_DEPLOY, 0.85f, e->origin, 1200.0f);
                                sound_play_3d(SND_TURRET_PING, 0.85f, e->origin, 1200.0f);
                                if (e->turretVoCooldown <= 0.0f) {
                                    sound_play_3d(pick_turret_vo(SND_TURRET_VO_ACTIVE1, 3), 0.95f, e->origin, 1250.0f);
                                    e->turretVoCooldown = 3.5f;
                                }
                            }
                        } else if (e->turretState == 1) { // DEPLOYING
                            e->turretStateTimer -= dt;
                            e->turretPose = (e->turretStateTimer > 0.25f) ? 1 : 2;
                            if (e->turretStateTimer <= 0.0f) {
                                e->turretState = e->turretSeesPl ? 2 : 3;
                                e->turretStateTimer = 2.4f;
                                e->timer = 0.06f;
                            }
                        } else if (e->turretState == 2) { // FIRING
                            e->turretAlerted = true;
                            if (!e->turretSeesPl) {
                                e->turretState = 3; // SEARCHING
                                e->turretStateTimer = 2.6f;
                                e->turretAlerted = false;
                                if (e->turretVoCooldown <= 0.0f) {
                                    sound_play_3d(pick_turret_vo(SND_TURRET_VO_SEARCH1, 3), 0.88f, e->origin, 1200.0f);
                                    e->turretVoCooldown = 3.8f;
                                }
                            } else {
                                float dist = sqrtf(dist2);
                                float targetYaw = atan2f(toPl.y, toPl.x) * P3_RAD2DEG;
                                float dy = targetYaw - e->baseAngles.y;
                                while (dy > 180.0f) dy -= 360.0f;
                                while (dy < -180.0f) dy += 360.0f;
                                dy = clampf(dy, -52.0f, 52.0f);
                                float wantYaw = e->baseAngles.y + dy;
                                float dCur = wantYaw - e->angles.y;
                                while (dCur > 180.0f) dCur -= 360.0f;
                                while (dCur < -180.0f) dCur += 360.0f;
                                e->angles.y += dCur * clampf(dt * 8.5f, 0.0f, 1.0f);
                                e->laserEnd = g_player.pos;
                                e->hasLaser = true;
                                e->timer -= dt;
                                e->turretPose = (e->timer > 0.045f) ? 3 : 2; // recoil pulse on @fire!
                                if (e->timer <= 0.0f) {
                                    e->timer = 0.092f; // ~11 rounds/sec twin-barrel Portal 1 burst!
                                    sound_play_3d(pick_turret_vo(SND_TURRET_SHOOT1, 3), 0.95f, e->origin, 1650.0f);
                                    // Authentic 3D dispersed bullet ray (±5.0 deg cone) with genuine physical prop interception!
                                    s_turRng = s_turRng * 1664525u + 1013904223u;
                                    float spreadX = ((float)(int32_t)(s_turRng >> 16) / 32768.0f - 1.0f);
                                    s_turRng = s_turRng * 1664525u + 1013904223u;
                                    float spreadY = ((float)(int32_t)(s_turRng >> 16) / 32768.0f - 1.0f);
                                    Vec3 dirToPl = v3_mul(toPl, 1.0f / dist);
                                    Vec3 tRight, tUp;
                                    angles_to_basis(0.0f, e->angles.y, 0.0f, NULL, &tRight, &tUp);
                                    Vec3 bulletDir = v3_norm(v3_add(dirToPl,
                                                     v3_add(v3_mul(tRight, spreadX * 0.088f),
                                                            v3_mul(tUp,    spreadY * 0.088f))));
                                    int hitProp = -1;
                                    float hitD = ray_hit_phys_prop_ex(tEye, bulletDir, dist, i, &hitProp);
                                    if (hitProp >= 0 && hitD < dist - 2.0f) {
                                        // Bullet physically struck the shield cube/turret dead-on: blocked!
                                        Entity* sh = &g_ents[hitProp];
                                        if (sh->kind == ENT_TURRET) {
                                            sh->angles.y += spreadX * 10.0f;
                                            if ((s_turRng & 3u) == 0u) {
                                                sound_play_3d(SND_BUTTON, 0.32f, sh->origin, 700.0f);
                                            }
                                            if (!sh->held && !sh->tipped) {
                                                sh->counterVal++;
                                                if (sh->counterVal >= 4) {
                                                    tip_turret(sh, v3_mul(bulletDir, 95.0f));
                                                }
                                            }
                                        }
                                    } else {
                                        float hitChance = clampf(0.88f - (dist / 1200.0f) * 0.42f, 0.35f, 0.88f);
                                        s_turRng = s_turRng * 1664525u + 1013904223u;
                                        float roll01 = (float)(s_turRng >> 16) / 65536.0f;
                                        if (roll01 <= hitChance) {
                                            float baseDmg = (dist < 180.0f) ? 5.2f : ((dist < 560.0f) ? 3.2f : 1.7f);
                                            if (g_player.health < 30.0f) baseDmg *= 0.82f; // gentle Portal 1 mercy scaling near low HP
                                            g_player.health -= baseDmg + fabsf(spreadX) * 0.6f;
                                            g_player.hurtTimer = 0.0f;
                                            g_player.hurtFlash = 0.85f;
                                            if (g_player.health <= 0.0f) {
                                                e->turretSeesPl = false;
                                                e->turretAlerted = false;
                                                e->turretState = 3;
                                                player_respawn_at_checkpoint("", false);
                                            }
                                        }
                                    }
                                }
                            }
                        } else if (e->turretState == 3) { // SEARCHING
                            e->turretPose = 2;
                            e->turretStateTimer -= dt;
                            e->angles.y = e->baseAngles.y + sinf(e->turretStateTimer * 2.8f) * 34.0f;
                            if (e->turretSeesPl) {
                                e->turretState = 2;
                                e->timer = 0.08f;
                                sound_play_3d(SND_TURRET_PING, 0.82f, e->origin, 1200.0f);
                            } else if (e->turretStateTimer <= 0.0f) {
                                e->turretState = 4; // RETRACTING
                                e->turretStateTimer = 0.60f;
                                sound_play_3d(SND_TURRET_RETRACT, 0.80f, e->origin, 1200.0f);
                                if (e->turretVoCooldown <= 0.0f) {
                                    sound_play_3d(pick_turret_vo(SND_TURRET_VO_RETIRE1, 2), 0.88f, e->origin, 1200.0f);
                                    e->turretVoCooldown = 4.0f;
                                }
                            }
                        } else if (e->turretState == 4) { // RETRACTING
                            e->turretStateTimer -= dt;
                            e->turretPose = (e->turretStateTimer > 0.30f) ? 1 : 0;
                            float dBack = e->baseAngles.y - e->angles.y;
                            while (dBack > 180.0f) dBack -= 360.0f;
                            while (dBack < -180.0f) dBack += 360.0f;
                            e->angles.y += dBack * clampf(dt * 5.0f, 0.0f, 1.0f);
                            if (e->turretSeesPl) {
                                e->turretState = 1;
                                e->turretStateTimer = 0.45f;
                                sound_play_3d(SND_TURRET_DEPLOY, 0.82f, e->origin, 1200.0f);
                            } else if (e->turretStateTimer <= 0.0f) {
                                e->turretState = 0; // IDLE
                                e->turretPose = 0;
                            }
                        }

                        if (e->turretState != 2 && (!e->hasLaser || e->turretLaserTimer <= 0.0f)) {
                            e->turretLaserTimer = (e->turretState == 3) ? 0.08f : 0.22f;
                            Vec3 tFwd;
                            angles_to_basis(0.0f, e->angles.y, 0.0f, &tFwd, NULL, NULL);
                            TraceResult ltr = map_trace_ray(tEye, v3_add(tEye, v3_mul(tFwd, 950.0f)), MASK_SHOT_PORTAL);
                            float wallD = ltr.fraction * 950.0f;
                            float propD = ray_hit_phys_prop_dist(tEye, tFwd, wallD, i);
                            e->laserEnd = (propD < wallD) ? v3_add(tEye, v3_mul(tFwd, propD)) : ltr.endpos;
                            e->hasLaser = true;
                        }
                    } else {
                        e->hasLaser = false;
                        e->turretSeesPl = false;
                        e->turretAlerted = false;
                        e->turretState = 0;
                        e->turretPose = 0;
                    }
                }
            }
        } else if (e->kind == ENT_TRIGGER_ONCE || e->kind == ENT_TRIGGER_MULTIPLE) {
            if (!e->enabled || e->isBallCatcher || e->isMissileTrigger) continue;
            Vec3 c = brush_center(e);
            bool allowPlayer = !e->isBoxTrigger && ((e->spawnflags == 0) || ((e->spawnflags & 1) != 0));
            bool allowPhys   = e->isBoxTrigger || ((e->spawnflags & (8 | 64 | 1024)) != 0);
            int actIdx = -1;
            Vec3 trigExt = e->halfExt;
            if (stricmp_p3(e->targetname, "trigger_box_dropper_clear") == 0) trigExt.z += 18.0f;
            bool hit = allowPlayer && aabb_overlap(g_player.pos, pExt, c, trigExt);
            // Prevent crouch-height oscillation from ejecting player out of triggers that fire +duck (e.g. Ch 19 chute *185)
            if (!hit && allowPlayer && e->touching && g_player.crouched) {
                hit = aabb_overlap(v3(g_player.pos.x, g_player.pos.y, g_player.pos.z + 16.0f), v3(15.0f, 15.0f, 34.0f), c, trigExt);
            }
            if (!hit && allowPhys) {
                for (int pi = 0; pi < s_physEntCount; pi++) {
                    int k = s_physEntIdx[pi];
                    if (g_ents[k].used && !g_ents[k].isTemplate) {
                        if (e->isBoxTrigger && !g_ents[k].isCube) continue;
                        if (aabb_overlap(v3_add(g_ents[k].origin, g_ents[k].bboxCenter), g_ents[k].halfExt, c, e->halfExt)) {
                            hit = true;
                            actIdx = k;
                            break;
                        }
                    }
                }
            }
            if (hit && !e->touching) {
                e->touching = true;
                e->timer = 0.0f;
                e->lastTouchEnt = (int16_t)actIdx;
                entity_fire_output_ex(e, "OnStartTouch", NULL, actIdx);
                entity_fire_output_ex(e, "OnStartTouchAll", NULL, actIdx);
                entity_fire_output_ex(e, "OnTrigger", NULL, actIdx);
                if (e->kind == ENT_TRIGGER_ONCE) e->enabled = false;
            } else if (hit && e->touching && e->kind == ENT_TRIGGER_MULTIPLE && e->waitTime > 0.1f) {
                e->timer += dt;
                if (e->timer >= e->waitTime) {
                    e->timer = 0.0f;
                    entity_fire_output_ex(e, "OnTrigger", NULL, actIdx);
                    for (int oi = 0; oi < e->numOutputs; oi++) {
                        const EntOutput* eo = &g_outPool[e->firstOutput + oi];
                        if (stricmp_p3(eo->event, "OnStartTouch") == 0 &&
                            stricmp_p3(eo->target, "door_push_up_pipe") == 0) {
                            entity_fire_output_ex(e, "OnStartTouch", NULL, actIdx);
                            break;
                        }
                    }
                }
            } else if (!hit && e->touching) {
                e->touching = false;
                e->timer = 0.0f;
                entity_fire_output_ex(e, "OnEndTouch", NULL, (int)e->lastTouchEnt);
                entity_fire_output_ex(e, "OnEndTouchAll", NULL, (int)e->lastTouchEnt);
                e->lastTouchEnt = -1;
                // Disarm any stale one-shot !activator:kill AddOutput on escape_01 trigger_detect_box
                // so a missed errant-box kill never lingers and murders the next cube that enters!
                if (stricmp_p3(e->targetname, "trigger_detect_box") == 0) {
                    for (int di = 0; di < s_dynOutCount; di++) {
                        if (s_dynOuts[di].entIdx == i &&
                            stricmp_p3(s_dynOuts[di].out.input, "kill") == 0) {
                            s_dynOuts[di].out.fired = true;
                        }
                    }
                }
            }
        } else if (e->kind == ENT_TRIGGER_CLEANSER && e->enabled) {
            Vec3 c = brush_center(e);
            bool dissolvedAny = false;
            bool fizzHasDissolveOut = false;
            for (int oi = 0; oi < e->numOutputs; oi++) {
                if (stricmp_p3(g_outPool[e->firstOutput + oi].event, "OnDissolveBox") == 0) {
                    fizzHasDissolveOut = true;
                    break;
                }
            }
            if (aabb_overlap(g_player.pos, pExt, c, e->halfExt)) {
                portal_fizzle_all();
                if (g_player.heldEnt >= 0) {
                    Entity* he = &g_ents[g_player.heldEnt];
                    int hIdx = g_player.heldEnt;
                    he->held = false;
                    g_player.heldEnt = -1;
                    sound_play_3d((he->kind == ENT_TURRET) ? SND_TURRET_VO_FIZZLER : SND_ENERGY_DISSOLVE, 0.80f, he->origin, 850.0f);
                    entity_fire_output_ex(e, "OnDissolveBox", NULL, hIdx);
                    entity_fire_output_ex(he, "OnOutOfWorld", NULL, hIdx);
                    bool cubeHasRespawn = false;
                    for (int oi = 0; oi < he->numOutputs; oi++) {
                        if (stricmp_p3(g_outPool[he->firstOutput + oi].event, "OnOutOfWorld") == 0) {
                            cubeHasRespawn = true;
                            break;
                        }
                    }
                    if (!he->isGladosCore && (he->isClone || fizzHasDissolveOut || cubeHasRespawn)) {
                        he->used = false;
                        he->visible = false;
                        he->solid = false;
                        he->enabled = false;
                    } else {
                        he->origin = he->baseOrigin;
                        he->vel = v3(0, 0, 0);
                        he->sleeping = false;
                        he->sleepTimer = 0.0f;
                        he->onGround = false;
                    }
                    dissolvedAny = true;
                }
            }
            Vec3 fizzExt = v3(fmaxf(e->halfExt.x, 6.0f), fmaxf(e->halfExt.y, 6.0f), fmaxf(e->halfExt.z, 6.0f));
            for (int pi = 0; pi < s_physEntCount; pi++) {
                int k = s_physEntIdx[pi];
                Entity* p = &g_ents[k];
                if (!p->used || p->isTemplate || p->isGladosCore) continue;
                if (p->kind != ENT_PROP_PHYSICS && p->kind != ENT_TURRET) continue;
                Vec3 pCtr = v3_add(p->origin, p->bboxCenter);
                bool hitFizz = aabb_overlap(pCtr, p->halfExt, c, fizzExt);
                // If Chell is holding this prop and pokes it into/across the fizzler, dissolve it immediately!
                if (!hitFizz && p->held) {
                    Vec3 mid = v3_mul(v3_add(player_eye_pos(), pCtr), 0.5f);
                    if (aabb_overlap(mid, p->halfExt, c, fizzExt)) hitFizz = true;
                }
                if (hitFizz) {
                    if (p->held) {
                        p->held = false;
                        if (g_player.heldEnt == k) g_player.heldEnt = -1;
                    }
                    sound_play_3d((p->kind == ENT_TURRET) ? SND_TURRET_VO_FIZZLER : SND_ENERGY_DISSOLVE, 0.80f, p->origin, 850.0f);
                    entity_fire_output_ex(e, "OnDissolveBox", NULL, k);
                    entity_fire_output_ex(p, "OnOutOfWorld", NULL, k);
                    bool cubeHasRespawn = false;
                    for (int oi = 0; oi < p->numOutputs; oi++) {
                        if (stricmp_p3(g_outPool[p->firstOutput + oi].event, "OnOutOfWorld") == 0) {
                            cubeHasRespawn = true;
                            break;
                        }
                    }
                    if (!p->isGladosCore && (!p->isCube || p->isClone || p->kind == ENT_TURRET || fizzHasDissolveOut || cubeHasRespawn)) {
                        p->used = false;
                        p->visible = false;
                        p->solid = false;
                        p->enabled = false;
                    } else {
                        p->origin = p->baseOrigin;
                        p->vel = v3(0, 0, 0);
                        p->sleeping = false;
                        p->sleepTimer = 0.0f;
                        p->onGround = false;
                    }
                    dissolvedAny = true;
                }
            }
            if (dissolvedAny) rebuild_fast_indices();
        } else if (e->kind == ENT_TRIGGER_CHANGELEVEL && e->enabled && e->nextMap[0]) {
            if ((e->spawnflags & 2) == 0 && aabb_overlap(g_player.pos, pExt, brush_center(e), e->halfExt)) {
                // Only transition FORWARD in the campaign — ignore backtrack triggers near spawn
                // (e.g. escape_00 -> testchmb_a_15, escape_01 -> escape_00, escape_02 -> escape_01)!
                int targetIdx = -1;
                for (int mi = 0; mi < g_mapCount; mi++) {
                    if (stricmp_p3(g_mapList[mi].name, e->nextMap) == 0) { targetIdx = mi; break; }
                }
                if (targetIdx < 0 || targetIdx > g_currentMapIdx) {
                    strncpy(g_pendingMapChange, e->nextMap, sizeof(g_pendingMapChange) - 1);
                }
            }
        } else if (e->kind == ENT_LOGIC_AUTOSAVE && e->enabled && e->brushModel > 0) {
            if (aabb_overlap(g_player.pos, pExt, brush_center(e), e->halfExt)) {
                e->enabled = false;
                g_pendingAutosave = true;
                if (is_safe_checkpoint_pos(g_player.pos)) {
                    g_player.checkpointPos = g_player.pos;
                    g_player.checkpointYaw = g_player.yaw;
                    g_player.hasCheckpoint = true;
                }
            }
        } else if (e->kind == ENT_TRIGGER_GRAVITY && e->enabled) {
            bool hit = aabb_overlap(g_player.pos, pExt, brush_center(e), e->halfExt);
            if (hit) {
                g_player.gravityScale = (e->speed >= 0.0f) ? e->speed : 0.0f;
                if (!e->touching) {
                    e->touching = true;
                    entity_fire_output(e, "OnStartTouch");
                    entity_fire_output(e, "OnTrigger");
                }
            } else if (e->touching) {
                e->touching = false;
                entity_fire_output(e, "OnEndTouch");
            }
        } else if (e->kind == ENT_TRIGGER_HURT && e->enabled) {
            if (aabb_overlap(g_player.pos, pExt, brush_center(e), e->halfExt)) {
                if (e->isFireHurt) touchingFire = true;
                else touchingPoison = true;
            }
        }
    }

    // Chamber 19 vacuum chute alignment assists (prevents wall snagging inside vertical riser & circular dropper collar)
    if (strncmp(g_map.name, "testchmb_a_15", 13) == 0) {
        if (fabsf(g_player.pos.x - 1632.0f) < 56.0f && g_player.pos.y >= 1516.0f && g_player.pos.y <= 1612.0f &&
            g_player.pos.z >= 1050.0f && g_player.pos.z <= 1358.0f) {
            float blend = clampf(dt * 12.0f, 0.0f, 1.0f);
            g_player.vel.x += clampf((1632.0f - g_player.pos.x) * 14.0f - g_player.vel.x, -300.0f, 300.0f) * blend;
            if (g_player.pos.z < 1344.0f) {
                g_player.vel.y += clampf((1568.0f - g_player.pos.y) * 14.0f - g_player.vel.y, -300.0f, 300.0f) * blend;
            }
        }
        if (fabsf(g_player.pos.x - 1632.0f) < 56.0f && g_player.pos.y >= 440.0f && g_player.pos.y <= 556.0f &&
            g_player.pos.z >= 810.0f && g_player.pos.z <= 1412.0f) {
            g_player.vel.x = clampf((1632.0f - g_player.pos.x) * 9.0f, -240.0f, 240.0f);
            if (g_player.pos.y < 536.0f) {
                g_player.vel.y = clampf((512.0f - g_player.pos.y) * 9.0f, -240.0f, 240.0f);
            }
            if (g_player.pos.z > 920.0f && g_player.pos.z < 980.0f && g_player.onGround) {
                float dx = 1632.0f - g_player.pos.x, dy = 512.0f - g_player.pos.y;
                float d = sqrtf(dx * dx + dy * dy);
                if (d > 8.0f) {
                    float step = fminf(d, 160.0f * dt) / d;
                    g_player.pos.x += dx * step;
                    g_player.pos.y += dy * step;
                }
            }
        }
    }

    // Track safe static ground breadcrumbs in the current room so deaths respawn nearby behind cover (never resetting the chamber!)
    if (!touchingPoison && g_player.onGround && !g_player.crouched &&
        g_player.poisonTimer <= 0.0f && g_player.health >= 99.0f && g_player.hurtTimer > 1.2f &&
        fabsf(g_player.vel.z) < 40.0f) {
        s_safeGroundTimer += dt;
        if (s_safeGroundTimer >= 0.18f) {
            s_safeGroundTimer = 0.0f;
            if (is_safe_checkpoint_pos(g_player.pos)) {
                g_player.checkpointPos = g_player.pos;
                g_player.checkpointYaw = g_player.yaw;
                g_player.hasCheckpoint = true;
                record_safe_trail(g_player.pos, g_player.yaw);
            }
        }
    } else {
        s_safeGroundTimer = 0.0f;
    }

    // Toxic goo / poison 3-second survival timer & separate Incinerator Fire burn damage!
    if (touchingFire) {
        g_player.inFire = true;
        g_player.fireTimer += dt;
        g_player.hurtFlash = fmaxf(g_player.hurtFlash, 0.55f);
        g_player.poisonHurtTick -= dt;
        if (g_player.poisonHurtTick <= 0.0f) {
            sound_play(SND_FALL_PAIN, 0.72f);
            g_player.poisonHurtTick = 0.45f;
        }
        g_player.health -= dt * 62.0f;
        if (g_player.health <= 0.0f || g_player.fireTimer >= 1.8f) {
            player_respawn_at_checkpoint("", false);
        }
    } else {
        g_player.inFire = false;
        g_player.fireTimer = fmaxf(0.0f, g_player.fireTimer - dt * 2.0f);
    }
    if (touchingPoison) {
        g_player.inPoison = true;
        g_player.poisonTimer += dt;
        g_player.poisonHurtTick -= dt;
        if (g_player.poisonHurtTick <= 0.0f) {
            sound_play(SND_FALL_PAIN, 0.55f);
            g_player.poisonHurtTick = 0.85f;
        }
        if (g_player.poisonTimer >= 3.0f) {
            player_respawn_at_checkpoint("", false);
        }
    } else {
        g_player.inPoison = false;
        if (g_player.poisonTimer > 0.0f) {
            g_player.poisonTimer = fmaxf(0.0f, g_player.poisonTimer - dt * 1.5f);
            if (g_player.poisonTimer <= 0.0f) g_player.poisonHurtTick = 0.0f;
        }
    }

    // Drive continuous elevator motor sound while any elevator cab is moving!
    if (anyElevMoving && bestElevDist < 700.0f) {
        float t = clampf((bestElevDist - 90.0f) / 610.0f, 0.0f, 1.0f);
        float vol = 0.72f * (1.0f - t) * (1.0f - t);
        sound_set_elevator_moving(true, vol);
    } else {
        sound_set_elevator_moving(false, 0.0f);
    }

    // Update parented children (3 passes for multi-level hierarchies + full rotation + child func_door local motion!)
    sync_parented_children(true, pExt);

    // Update High Energy Pellets & Energy Ball Catchers (including ball_trap_* trigger_multiple!)
    for (int i = 0; i < MAX_ENERGYBALLS; i++) {
        EnergyBall* b = &g_balls[i];
        if (!b->active) continue;
        if (b->propBounceCooldown > 0.0f) b->propBounceCooldown -= dt;
        if (!b->isInfinite) {
            b->life -= dt;
            if (b->life <= 0.0f) {
                b->active = false;
                sound_play_3d(SND_ENERGY_DISSOLVE, 0.5f, b->pos, 750.0f);
                continue;
            }
        }
        Vec3 prev = b->pos;
        Vec3 prevVel = b->vel;
        float preSpd = v3_len(prevVel);
        Vec3 next = v3_add(b->pos, v3_mul(b->vel, dt));
        TraceResult tr = map_trace_box(b->pos, next, v3(8, 8, 8), MASK_SOLID, true);
        b->pos = tr.endpos;
        if (portal_check_teleport(prev, &b->pos, &b->vel, NULL, NULL, false)) {
            if (g_lastTeleportPortal >= 0 && g_lastTeleportPortal <= 1) {
                // Exact 3D portal velocity transform with zero floor-pop distortion:
                // Straight into a 45-deg portal -> exits an opposing 45-deg portal dead-straight!
                Vec3 exactVel = portal_transform_dir(g_lastTeleportPortal, prevVel);
                float s = v3_len(exactVel);
                if (s > 1.0f) {
                    if (fabsf(exactVel.x) < s * 0.03f) exactVel.x = 0.0f;
                    if (fabsf(exactVel.y) < s * 0.03f) exactVel.y = 0.0f;
                    if (fabsf(exactVel.z) < s * 0.03f) exactVel.z = 0.0f;
                    exactVel = v3_mul(v3_norm(exactVel), preSpd > 100.0f ? preSpd : s);
                }
                b->vel = exactVel;
            }
            b->life = 12.0f;
            continue;
        }
        if (tr.fraction < 1.0f) {
            if (tr.startSolid && b->bounces == 0) {
                // Ball spawned slightly grazing its launcher rim — clear smoothly forward instead of trapping inside!
                b->pos = next;
            } else {
                float d = v3_dot(b->vel, tr.normal);
                b->vel = v3_sub(b->vel, v3_mul(tr.normal, 2.0f * d));
                b->bounces++;
                sound_play_3d(SND_ENERGY_BOUNCE, 0.6f, b->pos, 780.0f);
            }
        }
        // High Energy Pellets collide with & bounce off cubes and turrets (held OR on floor),
        // knocking over upright turrets and pushing unheld cubes (Portal 1 authentic!)
        bool blockedByProp = false;
        Vec3 bSegMid = v3_mul(v3_add(prev, b->pos), 0.5f);
        Vec3 bSegExt = v3(
            10.0f + fabsf(b->pos.x - prev.x) * 0.5f,
            10.0f + fabsf(b->pos.y - prev.y) * 0.5f,
            10.0f + fabsf(b->pos.z - prev.z) * 0.5f
        );
        if (b->propBounceCooldown <= 0.0f) for (int tj = 0; tj < s_physEntCount; tj++) {
            Entity* pe = &g_ents[s_physEntIdx[tj]];
            if (!pe->used || pe->isTemplate || !pe->visible) continue;
            Vec3 pc = v3_add(pe->origin, pe->bboxCenter);
            Vec3 pBox = v3_add(pe->halfExt, pe->held ? v3(4.0f, 4.0f, 4.0f) : v3(2.0f, 2.0f, 2.0f));
            if (aabb_overlap(bSegMid, bSegExt, pc, pBox)) {
                Vec3 norm = v3(0, 0, 0);
                if (pe->held) {
                    // Always launch cleanly away from the player along look direction so walking into a pellet never traps/jitters it!
                    Vec3 fwdP;
                    angles_to_basis(0.0f, g_player.yaw, 0.0f, &fwdP, NULL, NULL);
                    norm = v3_norm(fwdP);
                    float outSpd = fmaxf(preSpd, 340.0f);
                    b->vel = v3_mul(norm, outSpd);
                    b->pos = v3_add(pc, v3_mul(norm, fmaxf(pBox.x, pBox.y) + 18.0f));
                    b->propBounceCooldown = 0.14f;
                    b->bounces++;
                    sound_play_3d(SND_ENERGY_BOUNCE, 0.65f, b->pos, 780.0f);
                    blockedByProp = true;
                    break;
                }
                Vec3 rel = v3_sub(prev, pc);
                float rx = fabsf(rel.x) / fmaxf(pBox.x, 4.0f);
                float ry = fabsf(rel.y) / fmaxf(pBox.y, 4.0f);
                float rz = fabsf(rel.z) / fmaxf(pBox.z, 4.0f);
                if (rx >= ry && rx >= rz)      norm.x = (rel.x >= 0.0f) ? 1.0f : -1.0f;
                else if (ry >= rx && ry >= rz) norm.y = (rel.y >= 0.0f) ? 1.0f : -1.0f;
                else                           norm.z = (rel.z >= 0.0f) ? 1.0f : -1.0f;

                if (pe->kind == ENT_TURRET && !pe->tipped && !pe->held) {
                    tip_turret(pe, v3(b->vel.x * 0.45f, b->vel.y * 0.45f, 110.0f));
                } else if (!pe->held && !pe->motionDisabled) {
                    pe->vel = v3_add(pe->vel, v3(b->vel.x * 0.35f, b->vel.y * 0.35f, 45.0f));
                    pe->sleeping = false;
                    pe->sleepTimer = 0.0f;
                    pe->onGround = false;
                }

                float dn = v3_dot(b->vel, norm);
                if (dn < 0.0f) {
                    b->vel = v3_sub(b->vel, v3_mul(norm, 2.0f * dn));
                } else {
                    float spd = preSpd > 100.0f ? preSpd : 300.0f;
                    b->vel = v3_mul(norm, spd);
                }
                if (norm.x != 0.0f)      b->pos.x = pc.x + norm.x * (pBox.x + 12.0f);
                else if (norm.y != 0.0f) b->pos.y = pc.y + norm.y * (pBox.y + 12.0f);
                else                     b->pos.z = pc.z + norm.z * (pBox.z + 12.0f);
                b->propBounceCooldown = 0.08f;
                b->bounces++;
                sound_play_3d(SND_ENERGY_BOUNCE, 0.65f, b->pos, 780.0f);
                blockedByProp = true;
                break;
            }
        }
        // High Energy Pellets instantly vaporize/kill the player on contact (unless blocked by a held cube/turret!)
        if (!blockedByProp && aabb_overlap(b->pos, v3(12, 12, 12), g_player.pos, pExt)) {
            b->active = false;
            player_respawn_at_checkpoint("VAPORIZED BY ENERGY PELLET", true);
            continue;
        }
        Vec3 segMid = v3_mul(v3_add(prev, b->pos), 0.5f);
        Vec3 segExt = v3(
            14.0f + fabsf(b->pos.x - prev.x) * 0.5f,
            14.0f + fabsf(b->pos.y - prev.y) * 0.5f,
            14.0f + fabsf(b->pos.z - prev.z) * 0.5f
        );
        for (int ci = 0; ci < s_catcherCount; ci++) {
            Entity* ce = &g_ents[s_catcherIdx[ci]];
            if (!ce->used || !ce->enabled) continue;
            Vec3 c = ce->brushModel > 0 ? brush_center(ce) : ce->origin;
            Vec3 ext;
            if (ce->isBallCatcher) {
                ext = v3(
                    fmaxf(ce->halfExt.x + 28.0f, 54.0f),
                    fmaxf(ce->halfExt.y + 28.0f, 54.0f),
                    fmaxf(ce->halfExt.z + 28.0f, 54.0f)
                );
            } else {
                ext = v3(56.0f, 56.0f, 56.0f);
            }
            if (aabb_overlap(segMid, segExt, c, ext)) {
                b->active = false;
                ce->enabled = false;
                sound_play(SND_BUTTON, 0.9f);
                entity_fire_output(ce, "OnStartTouch");
                entity_fire_output(ce, "OnTrigger");
                entity_fire_output(ce, "OnBallCaught");
                break;
            }
        }
    }

    // Update Portaling Rockets (Escape 01 glass tube & Escape 02 GLaDOS Boss Fight!)
    for (int i = 0; i < MAX_ROCKETS; i++) {
        Rocket* rk = &g_rockets[i];
        if (!rk->active) continue;
        rk->life -= dt;
        if (rk->life <= 0.0f) { rk->active = false; continue; }
        Vec3 prev = rk->pos;
        Vec3 next = v3_add(rk->pos, v3_mul(rk->vel, dt));
        TraceResult tr = map_trace_box(rk->pos, next, v3(6, 6, 6), MASK_SOLID, true);
        rk->pos = tr.endpos;
        if (portal_check_teleport(prev, &rk->pos, &rk->vel, NULL, NULL, false)) {
            rk->life = 8.0f;
            continue;
        }
        // Check hit on GLaDOS body, missile triggers (prioritized over tube_model_* without OnTakeDamage!), tubes, & breakables
        bool exploded = (tr.fraction < 1.0f);
        bool hitTrigger = false;
        for (int k = 0; k < g_entCount; k++) {
            Entity* target = &g_ents[k];
            if (!target->used || target->isTemplate || !target->enabled) continue;
            if (target->isMissileTrigger && target->brushModel > 0) {
                Vec3 mc = brush_center(target);
                Vec3 me = v3_add(target->halfExt, v3(28, 28, 28));
                if (aabb_overlap(rk->pos, v3(12, 12, 12), mc, me)) {
                    exploded = true;
                    hitTrigger = true;
                    target->enabled = false;
                    sound_play(SND_ENERGY_DISSOLVE, 0.95f);
                    entity_fire_output(target, "OnStartTouch");
                    entity_fire_output(target, "OnTrigger");
                    break;
                }
            }
        }
        if (!hitTrigger) {
            for (int k = 0; k < g_entCount; k++) {
                Entity* target = &g_ents[k];
                if (!target->used || target->isTemplate || !target->enabled) continue;
                Vec3 d = v3_sub(rk->pos, target->origin);
                if (target->isGladosBody && fabsf(d.x) < 120.0f && fabsf(d.y) < 155.0f && d.z > -220.0f && d.z < 210.0f) {
                    exploded = true;
                    sound_play(SND_ENERGY_DISSOLVE, 1.0f);
                    entity_fire_output(target, "OnTakeDamage");
                    player_show_msg("GLADOS CORE DISLODGED!", 3.0f);
                    break;
                }
                if (target->isRocketTube && target->visible && target->numOutputs > 0 &&
                    v3_dist(rk->pos, target->origin) < 72.0f) {
                    exploded = true;
                    sound_play(SND_ENERGY_DISSOLVE, 0.95f);
                    entity_fire_output(target, "OnTakeDamage");
                    break;
                }
                if (target->isBreakable && target->visible) {
                    Vec3 bc = target->brushModel > 0 ? brush_center(target) : target->origin;
                    Vec3 be = v3_add(target->halfExt, v3(28, 28, 28));
                    if (aabb_overlap(rk->pos, v3(10, 10, 10), bc, be)) {
                        exploded = true;
                        target->visible = false;
                        target->solid = false;
                        target->enabled = false;
                        sound_play(SND_ENERGY_DISSOLVE, 0.95f);
                        entity_fire_output(target, "OnBreak");
                        break;
                    }
                }
            }
        }
        if (!exploded && !g_player.dead && g_endingPhase == END_NONE) {
            float halfH = g_player.crouched ? 18.0f : 36.0f;
            Vec3 plCenter = v3(g_player.pos.x, g_player.pos.y, g_player.pos.z + halfH);
            if (aabb_overlap(rk->pos, v3(8, 8, 8), plCenter, v3(16, 16, halfH))) {
                exploded = true;
            }
        }
        if (exploded) {
            if (tr.hitEnt >= 0 && tr.hitEnt < g_entCount && g_ents[tr.hitEnt].isBreakable) {
                Entity* brk = &g_ents[tr.hitEnt];
                brk->visible = false;
                brk->solid = false;
                brk->enabled = false;
                entity_fire_output(brk, "OnBreak");
            }
            // Splash damage, knockback, & camera shake on Chell (Portal 1 rocket_turret_projectile behavior)
            if (!g_player.dead && g_endingPhase == END_NONE) {
                float halfH = g_player.crouched ? 18.0f : 36.0f;
                Vec3 plCenter = v3(g_player.pos.x, g_player.pos.y, g_player.pos.z + halfH);
                Vec3 closest = v3(
                    clampf(rk->pos.x, g_player.pos.x - 16.0f, g_player.pos.x + 16.0f),
                    clampf(rk->pos.y, g_player.pos.y - 16.0f, g_player.pos.y + 16.0f),
                    clampf(rk->pos.z, g_player.pos.z,         g_player.pos.z + halfH * 2.0f)
                );
                float blastDist = v3_dist(rk->pos, closest);
                if (blastDist < 420.0f) {
                    float shake = (1.0f - blastDist / 420.0f) * 0.40f;
                    if (g_screenShake < shake) g_screenShake = shake;
                }
                const float blastRadius = 120.0f;
                if (blastDist < blastRadius) {
                    bool blocked = false;
                    if (blastDist > 12.0f) {
                        TraceResult los = map_trace_box(rk->pos, plCenter, v3(1, 1, 1), MASK_SOLID, false);
                        if (los.fraction < 0.92f) blocked = true;
                    }
                    if (!blocked) {
                        float frac = 1.0f - (blastDist / blastRadius);
                        float dmg = 10.0f + 38.0f * frac; // 48 HP direct hit, linear falloff to 10 HP at edge
                        if (g_player.health < 30.0f) dmg *= 0.85f;
                        g_player.health -= dmg;
                        g_player.hurtTimer = 0.0f;
                        float flash = fminf(1.0f, 0.55f + 0.45f * frac);
                        if (g_player.hurtFlash < flash) g_player.hurtFlash = flash;
                        Vec3 away = v3_sub(plCenter, rk->pos);
                        float alen = v3_len(away);
                        if (alen > 0.01f) {
                            away = v3_mul(away, 1.0f / alen);
                            g_player.vel.x += away.x * (160.0f * frac);
                            g_player.vel.y += away.y * (160.0f * frac);
                            g_player.vel.z += (80.0f + fmaxf(0.0f, away.z) * 70.0f) * frac;
                            g_player.onGround = false;
                        }
                        if (g_player.health <= 0.0f) {
                            player_respawn_at_checkpoint("", false);
                        }
                    }
                }
            }
            sound_play(SND_ENERGY_DISSOLVE, 0.75f);
            rk->active = false;
        }
    }

    // Pairwise Prop-to-Prop Collision (allows stacking cubes on cubes & knocking turrets over with cubes!)
    for (int ia = 0; ia < s_physEntCount; ia++) {
        Entity* a = &g_ents[s_physEntIdx[ia]];
        if (!a->used || a->isTemplate || !a->visible || a->held || a->motionDisabled) continue;
        Vec3 ca = v3_add(a->origin, a->bboxCenter);
        bool aFar = (v3_len2(v3_sub(ca, g_player.pos)) > 900.0f * 900.0f);
        bool aSlow = (v3_len2(a->vel) < 20.0f * 20.0f);
        for (int ib = ia + 1; ib < s_physEntCount; ib++) {
            Entity* b = &g_ents[s_physEntIdx[ib]];
            if (!b->used || b->isTemplate || !b->visible || b->held || b->motionDisabled) continue;
            if (a->sleeping && b->sleeping) continue;
            Vec3 cb = v3_add(b->origin, b->bboxCenter);
            if (aFar && aSlow && v3_len2(v3_sub(cb, g_player.pos)) > 900.0f * 900.0f &&
                v3_len2(b->vel) < 20.0f * 20.0f) continue;
            float ox = (a->halfExt.x + b->halfExt.x) - fabsf(ca.x - cb.x);
            if (ox <= 0.0f) continue;
            float oy = (a->halfExt.y + b->halfExt.y) - fabsf(ca.y - cb.y);
            if (oy <= 0.0f) continue;
            float oz = (a->halfExt.z + b->halfExt.z) - fabsf(ca.z - cb.z);
            if (oz <= 0.0f) continue;

            // Wake both props on impact
            a->sleeping = false; a->sleepTimer = 0.0f;
            b->sleeping = false; b->sleepTimer = 0.0f;

            // Fast-moving cube/prop knocking over a standing turret!
            if (a->kind == ENT_TURRET && !a->tipped && v3_len(b->vel) > 105.0f) {
                tip_turret(a, v3(b->vel.x * 0.5f, b->vel.y * 0.5f, 80.0f));
            } else if (b->kind == ENT_TURRET && !b->tipped && v3_len(a->vel) > 105.0f) {
                tip_turret(b, v3(a->vel.x * 0.5f, a->vel.y * 0.5f, 80.0f));
            }

            // Separate along minimum penetration axis
            if (oz <= ox && oz <= oy) {
                if (ca.z >= cb.z) {
                    a->origin.z += oz;
                    if (a->vel.z < 0.0f) a->vel.z = 0.0f;
                    a->onGround = true;
                } else {
                    b->origin.z += oz;
                    if (b->vel.z < 0.0f) b->vel.z = 0.0f;
                    b->onGround = true;
                }
            } else if (ox <= oy) {
                float sx = (ca.x >= cb.x) ? 0.5f * ox : -0.5f * ox;
                a->origin.x += sx; b->origin.x -= sx;
                float vx = (a->vel.x + b->vel.x) * 0.5f;
                a->vel.x = vx; b->vel.x = vx;
            } else {
                float sy = (ca.y >= cb.y) ? 0.5f * oy : -0.5f * oy;
                a->origin.y += sy; b->origin.y -= sy;
                float vy = (a->vel.y + b->vel.y) * 0.5f;
                a->vel.y = vy; b->vel.y = vy;
            }
            ca = v3_add(a->origin, a->bboxCenter);
        }
    }

    // Neurotoxin 6:00 countdown in GLaDOS boss fight
    if (g_neurotoxinActive && g_endingPhase == END_NONE) {
        g_neurotoxinTimer -= dt;
        if (g_neurotoxinTimer <= 0.0f) {
            g_neurotoxinTimer = 0.0f;
            g_neurotoxinActive = false;
            player_respawn_at_checkpoint("NEUROTOXIN LETHAL LEVEL", true);
        }
    }

    // Authentic Portal Ending Sequence: GLaDOS Dismantling/Explosions -> Parking Lot Exterior -> Cake Room -> Still Alive Credits
    if (g_endingPhase != END_NONE) {
        g_endingTimer += dt;
        if (g_endingPhase == END_GLADOS_DESTROY) {
            float t = g_endingTimer;
            g_screenShake = clampf(0.45f + t * 0.10f, 0.0f, 1.6f);
            s_endExplodeTick -= dt;
            if (s_endExplodeTick <= 0.0f && t < 11.8f) {
                s_endExplodeTick = (t < 6.0f) ? 0.95f : 0.45f;
                sound_play((t > 6.5f) ? SND_ENERGY_DISSOLVE : SND_PORTAL_FIZZLE, 0.90f);
            }
            if (t >= 10.2f) {
                g_endingFade = clampf((t - 10.2f) / 3.0f, 0.0f, 1.0f); // Blinding white vortex flash
            } else {
                g_endingFade = 0.0f;
            }
            if (t >= 13.5f) {
                g_endingPhase = END_PARKING_LOT;
                g_endingTimer = 0.0f;
                g_screenShake = 0.0f;
                g_endingFade = 1.0f;
                portal_fizzle_all();
                sound_stop_core_voice();
                sound_play_voice("the_surface");
            }
        } else if (g_endingPhase == END_PARKING_LOT) {
            // Real 3D Aperture Parking Lot exterior (escape_view_controller in escape_02.p3m)
            // 0..11s: lying on pavement looking up at sky & falling debris; 11..17.5s: dragged backward by Party Escort Bot!
            float t = g_endingTimer;
            if (t < 11.0f) {
                g_endingCamPos = v3(192.0f + sinf(t * 0.5f) * 2.0f, sinf(t * 0.35f) * 1.5f, 133.0f);
                g_endingCamYaw = 255.0f + sinf(t * 0.35f) * 6.0f;
                g_endingCamPitch = -20.0f + sinf(t * 0.25f) * 3.0f;
            } else {
                float d = clampf((t - 11.0f) / 6.5f, 0.0f, 1.0f);
                float ds = d * d * (3.0f - 2.0f * d);
                float bump = sinf(t * 14.0f) * 1.6f * (1.0f - ds * 0.3f);
                g_endingCamPos = v3(192.0f + ds * 128.0f, -ds * 95.0f, 133.0f - ds * 9.0f + bump);
                g_endingCamYaw = 255.0f + sinf(t * 1.1f) * 5.0f;
                g_endingCamPitch = -20.0f - ds * 14.0f + sinf(t * 7.0f) * 1.2f;
            }
            if (t < 2.2f) {
                g_endingFade = 1.0f - (t / 2.2f);          // Fade in from white
            } else if (t > 16.2f) {
                g_endingFade = -clampf((t - 16.2f) / 2.0f, 0.0f, 1.0f); // Fade out to black
            } else {
                g_endingFade = 0.0f;
            }
            if (t >= 18.5f) {
                g_endingPhase = END_CAKE_ROOM;
                g_endingTimer = 0.0f;
                g_endingFade = -1.0f;
                s_endCandleOut = false;
                sound_play_voice("cake_ride");
            }
        } else if (g_endingPhase == END_CAKE_ROOM) {
            // 0..9s: Facility Descent Flythrough down dark Aperture shaft toward the cake vault
            // 9..19.5s: Slow dolly toward cake.mdl while surrounding shelf personality cores light up
            // 19.5..21.2s: Mechanical claw extinguishes candle -> instant blackout -> Still Alive credits!
            float t = g_endingTimer;
            if (t < 9.0f) {
                float u = clampf(t / 9.0f, 0.0f, 1.0f);
                float us = u * u * (3.0f - 2.0f * u);
                g_endingCamPos = v3(-768.0f + sinf(t * 0.45f) * 16.0f,
                                    -2640.0f - us * 150.0f,
                                    -6780.0f - us * 535.0f);
                g_endingCamYaw = -90.0f + sinf(t * 0.35f) * 8.0f;
                g_endingCamPitch = 55.0f - us * 39.0f;
            } else {
                float u = clampf((t - 9.0f) / 10.5f, 0.0f, 1.0f);
                g_endingCamPos = v3(-768.0f + sinf(t * 0.3f) * 6.0f,
                                    -2790.0f - u * 104.0f,
                                    -7315.0f - u * 51.0f);
                g_endingCamYaw = -90.0f - sinf(t * 0.3f) * 3.0f;
                g_endingCamPitch = 16.0f + u * 8.0f;
            }
            if (t < 2.2f) {
                g_endingFade = -(1.0f - t / 2.2f); // Fade in from black
            } else if (t < 19.5f) {
                g_endingFade = 0.0f;
            } else {
                if (!s_endCandleOut) {
                    s_endCandleOut = true;
                    sound_play(SND_PORTAL_FIZZLE, 0.85f);
                }
                g_endingFade = -1.0f; // Candle extinguished -> instant blackout!
            }
            if (t >= 21.2f) {
                sound_stop_voice();
                g_endingPhase = END_NONE;
                g_endingTimer = 0.0f;
                g_endingFade = 0.0f;
                ui_start_credits();
            }
        }
    } else {
        g_screenShake = 0.0f;
    }

    // escape_01 broken-tube cube watchdog: once any glass chute segment is blown open
    // (tracknode_boxtube_2..5 has useAltPath), guarantee there is ALWAYS either a live
    // physics "box" or a "box_tracktrain_1" delivering one — never permanently despawned!
    {
        static float s_e1BoxWatchTimer = 0.0f;
        bool tubeBroken = false;
        bool hasBoxOrTrain = false;
        for (int i = 0; i < g_entCount; i++) {
            const Entity* e = &g_ents[i];
            if (!e->used || e->isTemplate) continue;
            if (e->kind == ENT_PATH_TRACK && e->useAltPath &&
                strncmp(e->targetname, "tracknode_boxtube_", 18) == 0) {
                tubeBroken = true;
            } else if ((e->isCube && e->isClone && stricmp_p3(e->targetname, "box") == 0) ||
                       (e->kind == ENT_FUNC_TRACKTRAIN && stricmp_p3(e->targetname, "box_tracktrain_1") == 0)) {
                hasBoxOrTrain = true;
            }
        }
        if (tubeBroken && !hasBoxOrTrain) {
            s_e1BoxWatchTimer += dt;
            if (s_e1BoxWatchTimer >= 1.5f) {
                s_e1BoxWatchTimer = 0.0f;
                entity_queue_input("relay_make_tracktrain_box", "Trigger", "", 0.0f);
            }
        } else {
            s_e1BoxWatchTimer = 0.0f;
        }
    }
}
