#include "save.h"
#include "config.h"
#include "map.h"
#include "entity.h"
#include "portal.h"
#include "sound.h"
#include "ui.h"
#include <stdio.h>
#include <stdarg.h>
#include <stdlib.h>
#include <string.h>
#include <ctype.h>
#include <sys/stat.h>

#define MAX_UNLOCKED_MAPS 64

static SaveSlotInfo s_slots[SAVE_SLOT_COUNT];
static char s_unlockedMaps[MAX_UNLOCKED_MAPS][48];
static int s_unlockedCount = 0;
static uint32_t s_globalSeq = 0;

static uint32_t crc32_update(uint32_t crc, const uint8_t* data, size_t len) {
    crc = ~crc;
    for (size_t i = 0; i < len; i++) {
        crc ^= data[i];
        for (int b = 0; b < 8; b++) {
            crc = (crc >> 1) ^ (0xEDB88320u & (uint32_t)(-(int32_t)(crc & 1u)));
        }
    }
    return ~crc;
}

static void save_dir_path(char* out, size_t maxLen) {
    snprintf(out, maxLen, "%s/saves", P3_BASE_DIR);
}

static void slot_path(int slot, const char* suffix, char* out, size_t maxLen) {
    if (slot == SAVE_SLOT_CHECKPOINT) {
        snprintf(out, maxLen, "%s/saves/chamber_ckpt.p3s%s", P3_BASE_DIR, suffix ? suffix : "");
    } else {
        snprintf(out, maxLen, "%s/saves/slot_%d.p3s%s", P3_BASE_DIR, slot, suffix ? suffix : "");
    }
}

static void progress_path(const char* suffix, char* out, size_t maxLen) {
    snprintf(out, maxLen, "%s/saves/progress.p3p%s", P3_BASE_DIR, suffix ? suffix : "");
}

static void ensure_save_dir(void) {
    char dir[256];
    save_dir_path(dir, sizeof(dir));
    mkdir(dir, 0777);
}

static void trim_crlf(char* s) {
    size_t n = strlen(s);
    while (n > 0 && (s[n - 1] == '\r' || s[n - 1] == '\n' || s[n - 1] == ' ' || s[n - 1] == '\t')) {
        s[--n] = 0;
    }
}

static bool verify_file_crc(const char* path, char** outText, size_t* outLen) {
    FILE* f = fopen(path, "rb");
    if (!f) return false;
    fseek(f, 0, SEEK_END);
    long sz = ftell(f);
    if (sz <= 16 || sz > 512 * 1024) { fclose(f); return false; }
    fseek(f, 0, SEEK_SET);
    char* buf = (char*)malloc((size_t)sz + 1);
    if (!buf) { fclose(f); return false; }
    size_t got = fread(buf, 1, (size_t)sz, f);
    fclose(f);
    buf[got] = 0;

    // Locate [INTEGRITY] footer; everything before it is CRC-checked
    const char* footer = strstr(buf, "\n[INTEGRITY]");
    if (!footer) {
        // Accept legacy/unhashed files if magic header matches
        if (strncmp(buf, "P3SAVE_TEXT_V", 13) == 0) {
            if (outText) *outText = buf; else free(buf);
            if (outLen) *outLen = got;
            return true;
        }
        free(buf);
        return false;
    }
    const char* crcTag = strstr(footer, "crc32=");
    if (!crcTag) { free(buf); return false; }
    uint32_t expected = (uint32_t)strtoul(crcTag + 6, NULL, 16);
    uint32_t actual = crc32_update(0u, (const uint8_t*)buf, (size_t)(footer - buf));
    if (actual != expected) {
        free(buf);
        return false;
    }
    if (outText) *outText = buf; else free(buf);
    if (outLen) *outLen = (size_t)(footer - buf);
    return true;
}

static bool read_slot_header_file(const char* path, SaveSlotInfo* info) {
    char* text = NULL;
    size_t len = 0;
    if (!verify_file_crc(path, &text, &len)) return false;

    bool inHeader = false;
    char* p = text;
    while (*p) {
        char* nl = strchr(p, '\n');
        if (nl) *nl = 0;
        trim_crlf(p);
        if (p[0] == '[') {
            inHeader = (strcmp(p, "[HEADER]") == 0);
            if (!inHeader && info->mapName[0]) break;
        } else if (inHeader) {
            char* eq = strchr(p, '=');
            if (eq) {
                *eq = 0;
                const char* k = p;
                const char* v = eq + 1;
                if (strcmp(k, "format_version") == 0) info->formatVersion = atoi(v);
                else if (strcmp(k, "map") == 0) strncpy(info->mapName, v, sizeof(info->mapName) - 1);
                else if (strcmp(k, "chamber") == 0) strncpy(info->chamber, v, sizeof(info->chamber) - 1);
                else if (strcmp(k, "playtime") == 0) info->playTimeSec = strtof(v, NULL);
                else if (strcmp(k, "seq") == 0) info->saveSeq = (uint32_t)strtoul(v, NULL, 10);
            }
        }
        if (!nl) break;
        p = nl + 1;
    }
    free(text);
    info->valid = (info->mapName[0] != 0);
    return info->valid;
}

static void write_progress_file(void) {
    ensure_save_dir();
    char tmp[256], dst[256], bak[256];
    progress_path(".tmp", tmp, sizeof(tmp));
    progress_path("", dst, sizeof(dst));
    progress_path(".bak", bak, sizeof(bak));

    FILE* f = fopen(tmp, "wb");
    if (!f) return;
    fprintf(f, "P3PROG_TEXT_V1\n");
    fprintf(f, "format_version=%d\n", SAVE_FORMAT_VER);
    fprintf(f, "seq=%u\n", (unsigned)s_globalSeq);
    for (int i = 0; i < s_unlockedCount; i++) {
        fprintf(f, "unlock=%s\n", s_unlockedMaps[i]);
    }
    fflush(f);
    fclose(f);

    remove(bak);
    rename(dst, bak);
    rename(tmp, dst);
}

static void load_progress_file(void) {
    s_unlockedCount = 0;
    s_globalSeq = 0;
    // Always unlock Chamber 00 by default
    strncpy(s_unlockedMaps[s_unlockedCount++], "testchmb_a_00", 47);

    char dst[256], bak[256];
    progress_path("", dst, sizeof(dst));
    progress_path(".bak", bak, sizeof(bak));
    FILE* f = fopen(dst, "r");
    if (!f) f = fopen(bak, "r");
    if (!f) return;

    char line[128];
    while (fgets(line, sizeof(line), f)) {
        trim_crlf(line);
        if (strncmp(line, "seq=", 4) == 0) {
            uint32_t sq = (uint32_t)strtoul(line + 4, NULL, 10);
            if (sq > s_globalSeq) s_globalSeq = sq;
        } else if (strncmp(line, "unlock=", 7) == 0) {
            const char* m = line + 7;
            if (!m[0]) continue;
            bool exists = false;
            for (int i = 0; i < s_unlockedCount; i++) {
                if (strcmp(s_unlockedMaps[i], m) == 0) { exists = true; break; }
            }
            if (!exists && s_unlockedCount < MAX_UNLOCKED_MAPS) {
                strncpy(s_unlockedMaps[s_unlockedCount++], m, 47);
            }
        }
    }
    fclose(f);
}

void save_refresh_slots(void) {
    for (int i = 0; i < SAVE_SLOT_COUNT; i++) {
        memset(&s_slots[i], 0, sizeof(s_slots[i]));
        s_slots[i].slot = i;
        char dst[256], bak[256];
        slot_path(i, "", dst, sizeof(dst));
        slot_path(i, ".bak", bak, sizeof(bak));
        if (!read_slot_header_file(dst, &s_slots[i])) {
            memset(&s_slots[i], 0, sizeof(s_slots[i]));
            s_slots[i].slot = i;
            read_slot_header_file(bak, &s_slots[i]);
        }
        if (s_slots[i].valid && s_slots[i].saveSeq > s_globalSeq) {
            s_globalSeq = s_slots[i].saveSeq;
        }
    }
}

void save_init(void) {
    ensure_save_dir();
    load_progress_file();
    save_refresh_slots();
}

const SaveSlotInfo* save_get_slot(int slot) {
    if (slot < 0 || slot >= SAVE_SLOT_COUNT) return NULL;
    return &s_slots[slot];
}

int save_find_latest_slot(void) {
    int best = -1;
    uint32_t bestSeq = 0;
    for (int i = 0; i < SAVE_SLOT_COUNT; i++) {
        if (s_slots[i].valid && (best < 0 || s_slots[i].saveSeq >= bestSeq)) {
            best = i;
            bestSeq = s_slots[i].saveSeq;
        }
    }
    return best;
}

bool save_is_map_unlocked(const char* mapName) {
    if (!mapName || !mapName[0]) return false;
    if (strcmp(mapName, "testchmb_a_00") == 0) return true;
    for (int i = 0; i < s_unlockedCount; i++) {
        if (strcmp(s_unlockedMaps[i], mapName) == 0) return true;
    }
    return false;
}

void save_unlock_map(const char* mapName) {
    if (!mapName || !mapName[0]) return;
    if (save_is_map_unlocked(mapName)) return;
    if (s_unlockedCount < MAX_UNLOCKED_MAPS) {
        strncpy(s_unlockedMaps[s_unlockedCount++], mapName, 47);
        write_progress_file();
    }
}

// Helper to append formatted text into a dynamically growing buffer (for atomic CRC32 computation)
typedef struct {
    char* data;
    size_t len;
    size_t cap;
} StrBuf;

static void sb_append(StrBuf* sb, const char* s) {
    size_t n = strlen(s);
    if (sb->len + n + 1 > sb->cap) {
        size_t nc = sb->cap ? sb->cap * 2 : 16384;
        while (nc < sb->len + n + 1) nc *= 2;
        char* nd = (char*)realloc(sb->data, nc);
        if (!nd) return;
        sb->data = nd;
        sb->cap = nc;
    }
    memcpy(sb->data + sb->len, s, n);
    sb->len += n;
    sb->data[sb->len] = 0;
}

static void sb_appendf(StrBuf* sb, const char* fmt, ...) {
    char tmp[512];
    va_list ap;
    va_start(ap, fmt);
    vsnprintf(tmp, sizeof(tmp), fmt, ap);
    va_end(ap);
    sb_append(sb, tmp);
}

bool save_write_slot(int slot) {
    if (slot < 0 || slot > SAVE_SLOT_CHECKPOINT || !g_map.loaded) return false;
    ensure_save_dir();
    if (slot < SAVE_SLOT_COUNT) s_globalSeq++;

    // Ensure current map is unlocked persistently
    save_unlock_map(g_map.name);

    // Use live chamberLabel (preserves 2nd chamber label in 2-chamber maps like testchmb_a_00..07!)
    const char* chamberLbl = g_map.chamberLabel[0] ? g_map.chamberLabel : "00";

    StrBuf sb = {0};
    sb_appendf(&sb, "P3SAVE_TEXT_V1\n");
    sb_appendf(&sb, "[HEADER]\n");
    sb_appendf(&sb, "format_version=%d\n", SAVE_FORMAT_VER);
    sb_appendf(&sb, "engine_build=%d\n", SAVE_ENGINE_BUILD);
    sb_appendf(&sb, "has_io_sec=1\n");
    sb_appendf(&sb, "slot=%d\n", slot);
    sb_appendf(&sb, "seq=%u\n", (unsigned)s_globalSeq);
    sb_appendf(&sb, "map=%s\n", g_map.name);
    sb_appendf(&sb, "chamber=%s\n", chamberLbl);
    sb_appendf(&sb, "playtime=%.2f\n", g_playTimeSec);
    sb_appendf(&sb, "portal_timer=%.2f\n", g_portalTimer);
    sb_appendf(&sb, "portal_timer_active=%d\n", g_portalTimerActive ? 1 : 0);
    sb_appendf(&sb, "neurotoxin_active=%d\n", g_neurotoxinActive ? 1 : 0);
    sb_appendf(&sb, "neurotoxin_timer=%.2f\n", g_neurotoxinTimer);
    sb_appendf(&sb, "neurotoxin_max=%.2f\n", g_neurotoxinMaxTime);

    sb_appendf(&sb, "\n[PLAYER]\n");
    sb_appendf(&sb, "pos=%.3f %.3f %.3f\n", g_player.pos.x, g_player.pos.y, g_player.pos.z);
    sb_appendf(&sb, "vel=%.3f %.3f %.3f\n", g_player.vel.x, g_player.vel.y, g_player.vel.z);
    sb_appendf(&sb, "yaw=%.3f\n", g_player.yaw);
    sb_appendf(&sb, "pitch=%.3f\n", g_player.pitch);
    if (g_player.hasCheckpoint) {
        sb_appendf(&sb, "cp_pos=%.3f %.3f %.3f\n", g_player.checkpointPos.x, g_player.checkpointPos.y, g_player.checkpointPos.z);
        sb_appendf(&sb, "cp_yaw=%.3f\n", g_player.checkpointYaw);
    }
    sb_appendf(&sb, "crouched=%d\n", g_player.crouched ? 1 : 0);
    sb_appendf(&sb, "has_gun=%d\n", g_player.hasPortalGun ? 1 : 0);
    sb_appendf(&sb, "can_blue=%d\n", g_player.canBlue ? 1 : 0);
    sb_appendf(&sb, "can_orange=%d\n", g_player.canOrange ? 1 : 0);
    if (g_player.heldEnt >= 0 && g_player.heldEnt < g_entCount && g_ents[g_player.heldEnt].used) {
        sb_appendf(&sb, "held_key=%08X\n", (unsigned)g_ents[g_player.heldEnt].saveKey);
    }

    for (int p = 0; p < 2; p++) {
        const Portal* pt = &g_portals[p];
        sb_appendf(&sb, "\n[PORTAL%d]\n", p);
        sb_appendf(&sb, "active=%d\n", pt->active ? 1 : 0);
        if (pt->active) {
            sb_appendf(&sb, "center=%.3f %.3f %.3f\n", pt->center.x, pt->center.y, pt->center.z);
            sb_appendf(&sb, "surface=%.3f %.3f %.3f\n", pt->surfacePos.x, pt->surfacePos.y, pt->surfacePos.z);
            sb_appendf(&sb, "normal=%.4f %.4f %.4f\n", pt->normal.x, pt->normal.y, pt->normal.z);
            sb_appendf(&sb, "right=%.4f %.4f %.4f\n", pt->right.x, pt->right.y, pt->right.z);
            sb_appendf(&sb, "up=%.4f %.4f %.4f\n", pt->up.x, pt->up.y, pt->up.z);
        }
    }

    // Save dynamic entity states keyed by stable FNV-1a saveKey (NOT array index!)
    for (int i = 0; i < g_entCount; i++) {
        const Entity* e = &g_ents[i];
        if (!e->used || e->isTemplate) continue;
        // Skip purely static decorative props to keep saves compact and fast (KEEP ENT_PATH_TRACK for useAltPath/pathDisabled!)
        if (e->kind == ENT_PROP_STATIC || e->kind == ENT_LOGIC_AUTO || e->kind == ENT_AMBIENT_GENERIC) continue;

        uint32_t firedMask = 0;
        for (int o = 0; o < e->numOutputs && o < 32; o++) {
            if (g_outPool[e->firstOutput + o].fired) firedMask |= (1u << o);
        }

        sb_appendf(&sb, "\n[ENT]\n");
        sb_appendf(&sb, "key=%08X\n", (unsigned)e->saveKey);
        if (e->isClone) {
            sb_appendf(&sb, "clone=1\n");
            sb_appendf(&sb, "name=%s\n", e->targetname);
            sb_appendf(&sb, "base=%.2f %.2f %.2f\n", e->baseOrigin.x, e->baseOrigin.y, e->baseOrigin.z);
            sb_appendf(&sb, "he=%.2f %.2f %.2f\n", e->halfExt.x, e->halfExt.y, e->halfExt.z);
            sb_appendf(&sb, "bc=%.2f %.2f %.2f\n", e->bboxCenter.x, e->bboxCenter.y, e->bboxCenter.z);
        }
        sb_appendf(&sb, "en=%d\n", e->enabled ? 1 : 0);
        sb_appendf(&sb, "vis=%d\n", e->visible ? 1 : 0);
        sb_appendf(&sb, "sol=%d\n", e->solid ? 1 : 0);
        sb_appendf(&sb, "pos=%.2f %.2f %.2f\n", e->origin.x, e->origin.y, e->origin.z);
        sb_appendf(&sb, "ang=%.2f %.2f %.2f\n", e->angles.x, e->angles.y, e->angles.z);
        if (e->kind == ENT_FUNC_DOOR || e->kind == ENT_FUNC_MOVELINEAR || e->kind == ENT_FUNC_TRACKTRAIN) {
            sb_appendf(&sb, "prog=%.4f\n", e->progress);
            sb_appendf(&sb, "tprog=%.4f\n", e->targetProg);
            if (e->target[0]) sb_appendf(&sb, "tgt=%s\n", e->target);
        }
        if (e->kind == ENT_FUNC_TRACKTRAIN || e->kind == ENT_FUNC_ROTATING) {
            sb_appendf(&sb, "spd=%.2f\n", e->speed);
            if (e->isRotating) sb_appendf(&sb, "rot=1\n");
        }
        if (e->kind == ENT_PATH_TRACK) {
            if (e->useAltPath) sb_appendf(&sb, "alt=1\n");
            if (e->pathDisabled) sb_appendf(&sb, "pdis=1\n");
        }
        if (e->kind == ENT_MATH_COUNTER || e->kind == ENT_LOGIC_BRANCH || e->kind == ENT_LOGIC_COMPARE || e->kind == ENT_LOGIC_CASE) {
            sb_appendf(&sb, "val=%d\n", e->counterVal);
        }
        if (e->kind == ENT_LOGIC_TIMER || e->kind == ENT_ENERGY_LAUNCHER || e->kind == ENT_FUNC_BUTTON ||
            e->kind == ENT_ROCKET_TURRET || e->kind == ENT_CHOREO_SCENE) {
            sb_appendf(&sb, "tmr=%.3f\n", e->timer);
        }
        if (e->kind == ENT_PORTAL_DETECTOR && e->portalDetMask != 0) sb_appendf(&sb, "pmask=%u\n", (unsigned)e->portalDetMask);
        if (e->parentIdx >= 0 && e->parentIdx < g_entCount && g_ents[e->parentIdx].used) {
            sb_appendf(&sb, "par=%08X\n", (unsigned)g_ents[e->parentIdx].saveKey);
        } else if (e->parentName[0]) {
            sb_appendf(&sb, "par=0\n"); // explicitly detached via ClearParent!
        }
        if (e->motionDisabled) sb_appendf(&sb, "mot=1\n");
        if (e->tipped) sb_appendf(&sb, "tip=1\n");
        if (e->kind == ENT_TURRET) {
            sb_appendf(&sb, "tstate=%d\ntpose=%d\n", (int)e->turretState, (int)e->turretPose);
        }
        if (e->isGladosCore) sb_appendf(&sb, "ct=%d\n", (int)e->coreType);
        if (e->scenePlaying) sb_appendf(&sb, "scn=1\n");
        if (e->skin != 0) sb_appendf(&sb, "skin=%d\n", e->skin);
        if (e->locked) sb_appendf(&sb, "lock=1\n");
        if (e->touching) sb_appendf(&sb, "tch=1\n");
        if (firedMask != 0) sb_appendf(&sb, "fired=%08X\n", (unsigned)firedMask);
    }

    // Save dynamic AddOutput hooks (e.g. Ch 12 oscillating lift & runtime script hooks)
    int dCount = entity_dynout_count();
    for (int i = 0; i < dCount; i++) {
        uint32_t eKey = 0;
        EntOutput eo;
        if (!entity_dynout_get(i, &eKey, &eo)) continue;
        sb_appendf(&sb, "\n[DYNOUT]\n");
        sb_appendf(&sb, "ek=%08X\n", (unsigned)eKey);
        sb_appendf(&sb, "ev=%s\n", eo.event);
        sb_appendf(&sb, "tgt=%s\n", eo.target);
        sb_appendf(&sb, "inp=%s\n", eo.input);
        if (eo.param[0]) sb_appendf(&sb, "prm=%s\n", eo.param);
        sb_appendf(&sb, "dl=%.3f\n", eo.delay);
        if (eo.once) sb_appendf(&sb, "once=1\n");
        if (eo.fired) sb_appendf(&sb, "fired=1\n");
    }

    // Save pending I/O script events (fixes Chamber 8 orange portal/pellet gun & all delayed map scripts on reload!)
    int ioMax = entity_io_max();
    for (int i = 0; i < ioMax; i++) {
        char tgt[64], inp[48], prm[64];
        float tm = 0.0f;
        uint32_t sKey = 0, aKey = 0;
        if (!entity_io_get(i, tgt, sizeof(tgt), inp, sizeof(inp), prm, sizeof(prm), &tm, &sKey, &aKey)) continue;
        sb_appendf(&sb, "\n[IO]\n");
        sb_appendf(&sb, "tgt=%s\n", tgt);
        sb_appendf(&sb, "inp=%s\n", inp);
        if (prm[0]) sb_appendf(&sb, "prm=%s\n", prm);
        sb_appendf(&sb, "tm=%.3f\n", tm > 0.0f ? tm : 0.0f);
        if (sKey) sb_appendf(&sb, "sk=%08X\n", (unsigned)sKey);
        if (aKey) sb_appendf(&sb, "ak=%08X\n", (unsigned)aKey);
    }

    // Save active energy pellets & rockets in flight
    for (int i = 0; i < MAX_ENERGYBALLS; i++) {
        if (!g_balls[i].active) continue;
        uint32_t lKey = (g_balls[i].launcherEnt >= 0 && g_balls[i].launcherEnt < g_entCount && g_ents[g_balls[i].launcherEnt].used)
            ? g_ents[g_balls[i].launcherEnt].saveKey : 0;
        sb_appendf(&sb, "\n[BALL]\n");
        sb_appendf(&sb, "pos=%.2f %.2f %.2f\n", g_balls[i].pos.x, g_balls[i].pos.y, g_balls[i].pos.z);
        sb_appendf(&sb, "vel=%.2f %.2f %.2f\n", g_balls[i].vel.x, g_balls[i].vel.y, g_balls[i].vel.z);
        sb_appendf(&sb, "life=%.2f\n", g_balls[i].life);
        if (g_balls[i].isInfinite) sb_appendf(&sb, "inf=1\n");
        if (lKey) sb_appendf(&sb, "lk=%08X\n", (unsigned)lKey);
    }
    for (int i = 0; i < MAX_ROCKETS; i++) {
        if (!g_rockets[i].active) continue;
        uint32_t tKey = (g_rockets[i].turretEnt >= 0 && g_rockets[i].turretEnt < g_entCount && g_ents[g_rockets[i].turretEnt].used)
            ? g_ents[g_rockets[i].turretEnt].saveKey : 0;
        sb_appendf(&sb, "\n[ROCKET]\n");
        sb_appendf(&sb, "pos=%.2f %.2f %.2f\n", g_rockets[i].pos.x, g_rockets[i].pos.y, g_rockets[i].pos.z);
        sb_appendf(&sb, "vel=%.2f %.2f %.2f\n", g_rockets[i].vel.x, g_rockets[i].vel.y, g_rockets[i].vel.z);
        sb_appendf(&sb, "life=%.2f\n", g_rockets[i].life);
        if (tKey) sb_appendf(&sb, "tk=%08X\n", (unsigned)tKey);
    }

    if (!sb.data) return false;
    uint32_t crc = crc32_update(0u, (const uint8_t*)sb.data, sb.len);

    char tmp[256], dst[256], bak[256];
    slot_path(slot, ".tmp", tmp, sizeof(tmp));
    slot_path(slot, "", dst, sizeof(dst));
    slot_path(slot, ".bak", bak, sizeof(bak));

    FILE* f = fopen(tmp, "wb");
    if (!f) { free(sb.data); return false; }
    fwrite(sb.data, 1, sb.len, f);
    fprintf(f, "\n[INTEGRITY]\ncrc32=%08X\n", (unsigned)crc);
    fflush(f);
    fclose(f);
    free(sb.data);

    // Atomic swap with .bak safety net
    remove(bak);
    rename(dst, bak);
    if (rename(tmp, dst) != 0) {
        // Restore backup if rename somehow failed
        rename(bak, dst);
        return false;
    }

    if (slot < SAVE_SLOT_COUNT) {
        write_progress_file();
        save_refresh_slots();
    }
    return true;
}

bool save_write_chamber_checkpoint(void) {
    return save_write_slot(SAVE_SLOT_CHECKPOINT);
}

bool save_load_chamber_checkpoint(void) {
    if (!g_map.loaded) return false;
    // Verify checkpoint belongs to the currently loaded map before loading!
    SaveSlotInfo ckpt;
    memset(&ckpt, 0, sizeof(ckpt));
    char dst[256], bak[256];
    slot_path(SAVE_SLOT_CHECKPOINT, "", dst, sizeof(dst));
    slot_path(SAVE_SLOT_CHECKPOINT, ".bak", bak, sizeof(bak));
    if (!read_slot_header_file(dst, &ckpt) && !read_slot_header_file(bak, &ckpt)) return false;
    if (strcmp(ckpt.mapName, g_map.name) != 0) return false;
    return save_load_slot(SAVE_SLOT_CHECKPOINT);
}

typedef struct {
    bool active;
    uint32_t key;
    bool isClone;
    char name[48];
    Vec3 baseOrigin;
    bool hasEn, en;
    bool hasVis, vis;
    bool hasSol, sol;
    bool hasPos; Vec3 pos;
    bool hasAng; Vec3 ang;
    bool hasProg; float prog;
    bool hasTProg; float tprog;
    char tgt[48];
    bool hasVal; int val;
    bool hasSkin; int skin;
    bool hasLock; bool lock;
    bool hasTch; bool tch;
    bool hasFired; uint32_t fired;
    bool hasSpd; float spd;
    bool hasRot; bool rot;
    bool hasAlt; bool alt;
    bool hasPdis; bool pdis;
    bool hasTmr; float tmr;
    bool hasPmask; uint8_t pmask;
    bool hasPar; uint32_t parKey;
    bool hasMot; bool mot;
    bool hasTip; bool tip;
    bool hasScn; bool scn;
    bool hasHe; Vec3 he;
    bool hasBc; Vec3 bc;
    bool hasTState; int tstate;
    bool hasTPose; int tpose;
    bool hasCt; int ct;
} SavedEntRec;

static bool s_seenEnt[MAX_ENTITIES];
static bool s_hasSavedPar[MAX_ENTITIES];
static uint32_t s_savedParKey[MAX_ENTITIES];

static void apply_ent_record(const SavedEntRec* r) {
    if (!r->active || r->key == 0) return;

    // 1. Find existing entity by stable FNV-1a saveKey
    Entity* e = NULL;
    for (int i = 0; i < g_entCount; i++) {
        if (g_ents[i].used && !g_ents[i].isTemplate && g_ents[i].saveKey == r->key) {
            e = &g_ents[i];
            break;
        }
    }
    // 2. If it's a dynamic template clone (e.g. spawned cube) not yet spawned, clone from matching template!
    if (!e && r->isClone && r->name[0]) {
        for (int i = 0; i < g_entCount; i++) {
            if (g_ents[i].used && g_ents[i].isTemplate && strcmp(g_ents[i].targetname, r->name) == 0) {
                if (g_entCount < MAX_ENTITIES) {
                    e = &g_ents[g_entCount++];
                    *e = g_ents[i];
                    e->used = true;
                    e->isTemplate = false;
                    e->isClone = true;
                    e->baseOrigin = r->baseOrigin;
                    e->saveKey = r->key;
                    if (g_ents[i].numOutputs > 0 && g_outPoolCount + g_ents[i].numOutputs <= MAX_OUT_POOL) {
                        e->firstOutput = g_outPoolCount;
                        e->numOutputs = g_ents[i].numOutputs;
                        memcpy(&g_outPool[g_outPoolCount], &g_outPool[g_ents[i].firstOutput], (size_t)e->numOutputs * sizeof(EntOutput));
                        g_outPoolCount += e->numOutputs;
                    } else {
                        e->firstOutput = 0;
                        e->numOutputs = 0;
                    }
                }
                break;
            }
        }
    }
    if (!e) return; // Unknown/removed entity from another version — safely ignored!
    int eIdx = (int)(e - g_ents);
    if (eIdx >= 0 && eIdx < MAX_ENTITIES) s_seenEnt[eIdx] = true;

    if (r->hasEn) e->enabled = r->en;
    if (r->hasVis) e->visible = r->vis;
    if (r->hasSol) e->solid = r->sol;
    if (strstr(e->targetname, "stop_player_from_transitioning") != NULL ||
        strstr(e->targetname, "block_crazy_player_escaping_trap") != NULL ||
        strstr(e->targetname, "brush_block_crazy_player_with_box") != NULL) {
        e->enabled = false;
        e->solid = false;
        e->visible = false;
    }
    if (e->kind == ENT_FUNC_TRACKTRAIN && (strstr(e->targetname, "box_tube") || strstr(e->targetname, "box_tracktrain"))) {
        e->solid = false;
    }
    if (e->kind == ENT_FUNC_DOOR && strstr(e->targetname, "flippy_turret_door") != NULL) {
        e->solid = false;
    }
    if (r->hasPos) e->origin = r->pos;
    if (r->hasAng) e->angles = r->ang;
    if (r->hasHe && !e->tipped) e->halfExt = r->he;
    if (r->hasBc && !e->tipped) e->bboxCenter = r->bc;
    if (r->hasProg) e->progress = r->prog;
    if (r->hasTProg) e->targetProg = r->tprog;
    if (e->kind == ENT_FUNC_DOOR && strstr(e->targetname, "move_flippy_turret_door") != NULL) {
        e->origin = v3_add(e->baseOrigin, v3_mul(e->moveDir, e->moveDist * e->progress));
    }
    if (e->kind == ENT_FUNC_DOOR && strcmp(e->targetname, "training_door") == 0 && e->progress < 0.5f && g_player.pos.x < 8170.0f) {
        e->progress = 1.0f;
        e->targetProg = 1.0f;
        e->origin = v3_add(e->baseOrigin, v3_mul(e->moveDir, e->moveDist));
    }
    if (e->kind == ENT_TURRET && (fabsf(e->angles.x) > 25.0f || fabsf(e->angles.z) > 25.0f)) {
        e->tipped = true;
        e->turretSeesPl = false;
        e->turretAlerted = false;
        e->hasLaser = false;
        e->halfExt = v3(16.0f, 16.0f, 14.0f);
        e->bboxCenter = v3(0.0f, 0.0f, 14.0f);
    }
    if (r->tgt[0]) strncpy(e->target, r->tgt, sizeof(e->target) - 1);
    if (r->hasVal) e->counterVal = r->val;
    if (r->hasSkin) e->skin = r->skin;
    if (r->hasLock) e->locked = r->lock;
    if (r->hasTch) e->touching = r->tch;
    if (r->hasSpd) e->speed = r->spd;
    if (r->hasRot) e->isRotating = r->rot;
    if (r->hasAlt) e->useAltPath = r->alt;
    if (r->hasPdis) e->pathDisabled = r->pdis;
    if (r->hasTmr) e->timer = r->tmr;
    if (r->hasPmask) e->portalDetMask = r->pmask;
    if (r->hasMot) e->motionDisabled = r->mot;
    if (r->hasTip && r->tip) {
        e->tipped = true;
        e->turretSeesPl = false;
        e->turretAlerted = false;
        e->hasLaser = false;
        e->halfExt = v3(16.0f, 16.0f, 14.0f);
        e->bboxCenter = v3(0.0f, 0.0f, 14.0f);
    }
    if (e->kind == ENT_TURRET) {
        if (e->tipped) {
            e->turretState = 7;
            e->turretPose = 0;
            e->skin = 1;
        } else {
            if (r->hasTState) e->turretState = (uint8_t)r->tstate;
            if (r->hasTPose) e->turretPose = (uint8_t)r->tpose;
        }
    }
    if (r->hasCt && e->isGladosCore) e->coreType = (int8_t)r->ct;
    if (r->hasScn && r->scn && e->kind == ENT_CHOREO_SCENE) {
        e->scenePlaying = true;
        e->sceneHasAudio = false; // will finish naturally and fire OnCompletion so mid-scene saves never stall!
    }
    if (r->hasPar && eIdx >= 0 && eIdx < MAX_ENTITIES) {
        s_hasSavedPar[eIdx] = true;
        s_savedParKey[eIdx] = r->parKey;
    }
    if (r->hasFired) {
        for (int o = 0; o < e->numOutputs && o < 32; o++) {
            g_outPool[e->firstOutput + o].fired = ((r->fired & (1u << o)) != 0);
        }
    }
    e->vel = v3(0, 0, 0);
    e->sleeping = false;
    e->sleepTimer = 0.0f;
    if (e->model) e->cluster = (int16_t)map_point_cluster(v3_add(e->origin, v3(0, 0, 16.0f)));
}

bool save_load_slot(int slot) {
    if (slot < 0 || slot > SAVE_SLOT_CHECKPOINT) return false;
    char dst[256], bak[256];
    slot_path(slot, "", dst, sizeof(dst));
    slot_path(slot, ".bak", bak, sizeof(bak));

    char* text = NULL;
    size_t len = 0;
    if (!verify_file_crc(dst, &text, &len)) {
        if (!verify_file_crc(bak, &text, &len)) return false;
    }

    // Pass 1: Read map name from [HEADER] so we can load the map cleanly first
    char mapName[48] = {0};
    char chamberLbl[16] = "00";
    float savedPlayTime = 0.0f;
    float savedPortalTimer = 0.0f;
    bool savedPortalTimerActive = false;
    bool savedNeuroActive = false;
    float savedNeuroTimer = 0.0f;
    float savedNeuroMax = 360.0f;
    bool headerHasIoSec = false;

    char* copy1 = (char*)malloc(len + 1);
    if (!copy1) { free(text); return false; }
    memcpy(copy1, text, len);
    copy1[len] = 0;

    enum { SEC_NONE, SEC_HEADER, SEC_PLAYER, SEC_P0, SEC_P1, SEC_ENT, SEC_IO, SEC_BALL, SEC_ROCKET, SEC_DYNOUT } sec = SEC_NONE;
    char* p = copy1;
    while (*p) {
        char* nl = strchr(p, '\n');
        if (nl) *nl = 0;
        trim_crlf(p);
        if (p[0] == '[') {
            if (strcmp(p, "[HEADER]") == 0) sec = SEC_HEADER;
            else break;
        } else if (sec == SEC_HEADER) {
            char* eq = strchr(p, '=');
            if (eq) {
                *eq = 0;
                if (strcmp(p, "map") == 0) strncpy(mapName, eq + 1, sizeof(mapName) - 1);
                else if (strcmp(p, "chamber") == 0) strncpy(chamberLbl, eq + 1, sizeof(chamberLbl) - 1);
                else if (strcmp(p, "playtime") == 0) savedPlayTime = strtof(eq + 1, NULL);
                else if (strcmp(p, "portal_timer") == 0) savedPortalTimer = strtof(eq + 1, NULL);
                else if (strcmp(p, "portal_timer_active") == 0) savedPortalTimerActive = atoi(eq + 1) != 0;
                else if (strcmp(p, "neurotoxin_active") == 0) savedNeuroActive = atoi(eq + 1) != 0;
                else if (strcmp(p, "neurotoxin_timer") == 0) savedNeuroTimer = strtof(eq + 1, NULL);
                else if (strcmp(p, "neurotoxin_max") == 0) savedNeuroMax = strtof(eq + 1, NULL);
                else if (strcmp(p, "has_io_sec") == 0) headerHasIoSec = atoi(eq + 1) != 0;
            }
        }
        if (!nl) break;
        p = nl + 1;
    }
    free(copy1);

    if (!mapName[0] || !map_load(mapName, chamberLbl)) {
        free(text);
        return false;
    }
    entity_spawn_from_map();
    // If this save includes the full [IO] queue snapshot, clear spawn's OnMapSpawn queue and restore exact saved [IO].
    // For legacy saves written at chamber start without [IO], keep OnMapSpawn so initial scripts still fire!
    if (headerHasIoSec || savedPlayTime >= 3.0f) {
        entity_clear_io_queue();
    }
    entity_dynout_clear();
    g_wakeupTimer = 0.0f;
    memset(s_seenEnt, 0, sizeof(s_seenEnt));
    memset(s_hasSavedPar, 0, sizeof(s_hasSavedPar));
    memset(s_savedParKey, 0, sizeof(s_savedParKey));
    bool anySavedEnt = false;

    // Sync current chamber index in UI & music
    for (int i = 0; i < g_mapCount; i++) {
        if (strcmp(g_mapList[i].name, mapName) == 0) { g_currentMapIdx = i; break; }
    }
    sound_play_music(sound_music_for_map(mapName));
    g_playTimeSec = savedPlayTime;
    g_portalTimer = savedPortalTimer;
    g_portalTimerActive = savedPortalTimerActive;
    g_neurotoxinActive = savedNeuroActive;
    g_neurotoxinTimer = savedNeuroTimer;
    g_neurotoxinMaxTime = (savedNeuroMax > 1.0f) ? savedNeuroMax : 360.0f;

    // Pass 2: Apply [PLAYER], [PORTAL0], [PORTAL1], [ENT], [IO], and [BALL] records safely!
    uint32_t heldKey = 0;
    bool loadedCp = false;
    SavedEntRec curEnt;
    memset(&curEnt, 0, sizeof(curEnt));
    typedef struct { char tgt[64], inp[48], prm[64]; float tm; uint32_t sk, ak; bool active; } SavedIoRec;
    typedef struct { Vec3 pos, vel; float life; uint32_t lk; bool inf; bool active; } SavedBallRec;
    typedef struct { uint32_t ek; EntOutput eo; bool active; } SavedDynOutRec;
    SavedIoRec curIo;
    memset(&curIo, 0, sizeof(curIo));
    SavedBallRec curBall;
    memset(&curBall, 0, sizeof(curBall));
    SavedBallRec curRocket;
    memset(&curRocket, 0, sizeof(curRocket));
    SavedDynOutRec curDyn;
    memset(&curDyn, 0, sizeof(curDyn));
    bool hasSavedIo = false;
    Portal tmpP[2];
    memset(tmpP, 0, sizeof(tmpP));

    sec = SEC_NONE;
    p = text;
    while (*p) {
        char* nl = strchr(p, '\n');
        if (nl) *nl = 0;
        trim_crlf(p);
        if (p[0] == '[') {
            if (sec == SEC_ENT) { apply_ent_record(&curEnt); anySavedEnt = true; memset(&curEnt, 0, sizeof(curEnt)); }
            else if (sec == SEC_IO && curIo.active && curIo.tgt[0] && curIo.inp[0]) {
                int sIdx = -1, aIdx = -1;
                if (curIo.sk) for (int i = 0; i < g_entCount; i++) if (g_ents[i].used && g_ents[i].saveKey == curIo.sk) { sIdx = i; break; }
                if (curIo.ak) for (int i = 0; i < g_entCount; i++) if (g_ents[i].used && g_ents[i].saveKey == curIo.ak) { aIdx = i; break; }
                entity_queue_input_ex(curIo.tgt, curIo.inp, curIo.prm, curIo.tm, sIdx, aIdx);
                hasSavedIo = true;
                memset(&curIo, 0, sizeof(curIo));
            } else if (sec == SEC_BALL && curBall.active) {
                for (int b = 0; b < MAX_ENERGYBALLS; b++) {
                    if (!g_balls[b].active) {
                        int lIdx = -1;
                        if (curBall.lk) for (int i = 0; i < g_entCount; i++) if (g_ents[i].used && g_ents[i].saveKey == curBall.lk) { lIdx = i; break; }
                        g_balls[b].active = true;
                        g_balls[b].pos = curBall.pos;
                        g_balls[b].vel = curBall.vel;
                        g_balls[b].life = curBall.life > 0.5f ? curBall.life : 8.0f;
                        g_balls[b].isInfinite = curBall.inf;
                        g_balls[b].propBounceCooldown = 0.0f;
                        g_balls[b].launcherEnt = lIdx;
                        break;
                    }
                }
                memset(&curBall, 0, sizeof(curBall));
            } else if (sec == SEC_ROCKET && curRocket.active) {
                for (int r = 0; r < MAX_ROCKETS; r++) {
                    if (!g_rockets[r].active) {
                        int tIdx = -1;
                        if (curRocket.lk) for (int i = 0; i < g_entCount; i++) if (g_ents[i].used && g_ents[i].saveKey == curRocket.lk) { tIdx = i; break; }
                        g_rockets[r].active = true;
                        g_rockets[r].pos = curRocket.pos;
                        g_rockets[r].vel = curRocket.vel;
                        g_rockets[r].life = curRocket.life > 0.5f ? curRocket.life : 6.0f;
                        g_rockets[r].turretEnt = tIdx;
                        break;
                    }
                }
                memset(&curRocket, 0, sizeof(curRocket));
            } else if (sec == SEC_DYNOUT && curDyn.active && curDyn.ek && curDyn.eo.event[0]) {
                for (int i = 0; i < g_entCount; i++) {
                    if (g_ents[i].used && g_ents[i].saveKey == curDyn.ek) {
                        entity_dynout_add(i, &curDyn.eo);
                        break;
                    }
                }
                memset(&curDyn, 0, sizeof(curDyn));
            }
            if (strcmp(p, "[HEADER]") == 0) sec = SEC_HEADER;
            else if (strcmp(p, "[PLAYER]") == 0) sec = SEC_PLAYER;
            else if (strcmp(p, "[PORTAL0]") == 0) sec = SEC_P0;
            else if (strcmp(p, "[PORTAL1]") == 0) sec = SEC_P1;
            else if (strcmp(p, "[ENT]") == 0) { sec = SEC_ENT; curEnt.active = true; }
            else if (strcmp(p, "[IO]") == 0) { sec = SEC_IO; curIo.active = true; }
            else if (strcmp(p, "[BALL]") == 0) { sec = SEC_BALL; curBall.active = true; }
            else if (strcmp(p, "[ROCKET]") == 0) { sec = SEC_ROCKET; curRocket.active = true; }
            else if (strcmp(p, "[DYNOUT]") == 0) { sec = SEC_DYNOUT; curDyn.active = true; }
            else sec = SEC_NONE; // Unknown future section — safely ignored!
        } else {
            char* eq = strchr(p, '=');
            if (eq) {
                *eq = 0;
                const char* k = p;
                const char* v = eq + 1;
                if (sec == SEC_PLAYER) {
                    if (strcmp(k, "pos") == 0) sscanf(v, "%f %f %f", &g_player.pos.x, &g_player.pos.y, &g_player.pos.z);
                    else if (strcmp(k, "vel") == 0) sscanf(v, "%f %f %f", &g_player.vel.x, &g_player.vel.y, &g_player.vel.z);
                    else if (strcmp(k, "yaw") == 0) g_player.yaw = strtof(v, NULL);
                    else if (strcmp(k, "pitch") == 0) g_player.pitch = strtof(v, NULL);
                    else if (strcmp(k, "cp_pos") == 0) { sscanf(v, "%f %f %f", &g_player.checkpointPos.x, &g_player.checkpointPos.y, &g_player.checkpointPos.z); loadedCp = true; }
                    else if (strcmp(k, "cp_yaw") == 0) g_player.checkpointYaw = strtof(v, NULL);
                    else if (strcmp(k, "crouched") == 0) g_player.crouched = atoi(v) != 0;
                    else if (strcmp(k, "has_gun") == 0) g_player.hasPortalGun = atoi(v) != 0;
                    else if (strcmp(k, "can_blue") == 0) g_player.canBlue = atoi(v) != 0;
                    else if (strcmp(k, "can_orange") == 0) g_player.canOrange = atoi(v) != 0;
                    else if (strcmp(k, "held_key") == 0) heldKey = (uint32_t)strtoul(v, NULL, 16);
                } else if (sec == SEC_P0 || sec == SEC_P1) {
                    Portal* pt = &tmpP[sec == SEC_P0 ? 0 : 1];
                    if (strcmp(k, "active") == 0) pt->active = atoi(v) != 0;
                    else if (strcmp(k, "center") == 0) sscanf(v, "%f %f %f", &pt->center.x, &pt->center.y, &pt->center.z);
                    else if (strcmp(k, "surface") == 0) sscanf(v, "%f %f %f", &pt->surfacePos.x, &pt->surfacePos.y, &pt->surfacePos.z);
                    else if (strcmp(k, "normal") == 0) sscanf(v, "%f %f %f", &pt->normal.x, &pt->normal.y, &pt->normal.z);
                    else if (strcmp(k, "right") == 0) sscanf(v, "%f %f %f", &pt->right.x, &pt->right.y, &pt->right.z);
                    else if (strcmp(k, "up") == 0) sscanf(v, "%f %f %f", &pt->up.x, &pt->up.y, &pt->up.z);
                } else if (sec == SEC_ENT) {
                    if (strcmp(k, "key") == 0) curEnt.key = (uint32_t)strtoul(v, NULL, 16);
                    else if (strcmp(k, "clone") == 0) curEnt.isClone = atoi(v) != 0;
                    else if (strcmp(k, "name") == 0) strncpy(curEnt.name, v, sizeof(curEnt.name) - 1);
                    else if (strcmp(k, "base") == 0) sscanf(v, "%f %f %f", &curEnt.baseOrigin.x, &curEnt.baseOrigin.y, &curEnt.baseOrigin.z);
                    else if (strcmp(k, "en") == 0) { curEnt.hasEn = true; curEnt.en = atoi(v) != 0; }
                    else if (strcmp(k, "vis") == 0) { curEnt.hasVis = true; curEnt.vis = atoi(v) != 0; }
                    else if (strcmp(k, "sol") == 0) { curEnt.hasSol = true; curEnt.sol = atoi(v) != 0; }
                    else if (strcmp(k, "pos") == 0) { curEnt.hasPos = true; sscanf(v, "%f %f %f", &curEnt.pos.x, &curEnt.pos.y, &curEnt.pos.z); }
                    else if (strcmp(k, "ang") == 0) { curEnt.hasAng = true; sscanf(v, "%f %f %f", &curEnt.ang.x, &curEnt.ang.y, &curEnt.ang.z); }
                    else if (strcmp(k, "prog") == 0) { curEnt.hasProg = true; curEnt.prog = strtof(v, NULL); }
                    else if (strcmp(k, "tprog") == 0) { curEnt.hasTProg = true; curEnt.tprog = strtof(v, NULL); }
                    else if (strcmp(k, "tgt") == 0) strncpy(curEnt.tgt, v, sizeof(curEnt.tgt) - 1);
                    else if (strcmp(k, "val") == 0) { curEnt.hasVal = true; curEnt.val = atoi(v); }
                    else if (strcmp(k, "skin") == 0) { curEnt.hasSkin = true; curEnt.skin = atoi(v); }
                    else if (strcmp(k, "lock") == 0) { curEnt.hasLock = true; curEnt.lock = atoi(v) != 0; }
                    else if (strcmp(k, "tch") == 0) { curEnt.hasTch = true; curEnt.tch = atoi(v) != 0; }
                    else if (strcmp(k, "fired") == 0) { curEnt.hasFired = true; curEnt.fired = (uint32_t)strtoul(v, NULL, 16); }
                    else if (strcmp(k, "spd") == 0) { curEnt.hasSpd = true; curEnt.spd = strtof(v, NULL); }
                    else if (strcmp(k, "rot") == 0) { curEnt.hasRot = true; curEnt.rot = atoi(v) != 0; }
                    else if (strcmp(k, "alt") == 0) { curEnt.hasAlt = true; curEnt.alt = atoi(v) != 0; }
                    else if (strcmp(k, "pdis") == 0) { curEnt.hasPdis = true; curEnt.pdis = atoi(v) != 0; }
                    else if (strcmp(k, "tmr") == 0) { curEnt.hasTmr = true; curEnt.tmr = strtof(v, NULL); }
                    else if (strcmp(k, "pmask") == 0) { curEnt.hasPmask = true; curEnt.pmask = (uint8_t)atoi(v); }
                    else if (strcmp(k, "par") == 0) { curEnt.hasPar = true; curEnt.parKey = (uint32_t)strtoul(v, NULL, 16); }
                    else if (strcmp(k, "mot") == 0) { curEnt.hasMot = true; curEnt.mot = atoi(v) != 0; }
                    else if (strcmp(k, "tip") == 0) { curEnt.hasTip = true; curEnt.tip = atoi(v) != 0; }
                    else if (strcmp(k, "tstate") == 0) { curEnt.hasTState = true; curEnt.tstate = atoi(v); }
                    else if (strcmp(k, "tpose") == 0) { curEnt.hasTPose = true; curEnt.tpose = atoi(v); }
                    else if (strcmp(k, "ct") == 0) { curEnt.hasCt = true; curEnt.ct = atoi(v); }
                    else if (strcmp(k, "he") == 0) { curEnt.hasHe = true; sscanf(v, "%f %f %f", &curEnt.he.x, &curEnt.he.y, &curEnt.he.z); }
                    else if (strcmp(k, "bc") == 0) { curEnt.hasBc = true; sscanf(v, "%f %f %f", &curEnt.bc.x, &curEnt.bc.y, &curEnt.bc.z); }
                    else if (strcmp(k, "scn") == 0) { curEnt.hasScn = true; curEnt.scn = atoi(v) != 0; }
                } else if (sec == SEC_IO) {
                    if (strcmp(k, "tgt") == 0) strncpy(curIo.tgt, v, sizeof(curIo.tgt) - 1);
                    else if (strcmp(k, "inp") == 0) strncpy(curIo.inp, v, sizeof(curIo.inp) - 1);
                    else if (strcmp(k, "prm") == 0) strncpy(curIo.prm, v, sizeof(curIo.prm) - 1);
                    else if (strcmp(k, "tm") == 0) curIo.tm = strtof(v, NULL);
                    else if (strcmp(k, "sk") == 0) curIo.sk = (uint32_t)strtoul(v, NULL, 16);
                    else if (strcmp(k, "ak") == 0) curIo.ak = (uint32_t)strtoul(v, NULL, 16);
                } else if (sec == SEC_BALL) {
                    if (strcmp(k, "pos") == 0) sscanf(v, "%f %f %f", &curBall.pos.x, &curBall.pos.y, &curBall.pos.z);
                    else if (strcmp(k, "vel") == 0) sscanf(v, "%f %f %f", &curBall.vel.x, &curBall.vel.y, &curBall.vel.z);
                    else if (strcmp(k, "life") == 0) curBall.life = strtof(v, NULL);
                    else if (strcmp(k, "inf") == 0) curBall.inf = atoi(v) != 0;
                    else if (strcmp(k, "lk") == 0) curBall.lk = (uint32_t)strtoul(v, NULL, 16);
                } else if (sec == SEC_ROCKET) {
                    if (strcmp(k, "pos") == 0) sscanf(v, "%f %f %f", &curRocket.pos.x, &curRocket.pos.y, &curRocket.pos.z);
                    else if (strcmp(k, "vel") == 0) sscanf(v, "%f %f %f", &curRocket.vel.x, &curRocket.vel.y, &curRocket.vel.z);
                    else if (strcmp(k, "life") == 0) curRocket.life = strtof(v, NULL);
                    else if (strcmp(k, "tk") == 0) curRocket.lk = (uint32_t)strtoul(v, NULL, 16);
                } else if (sec == SEC_DYNOUT) {
                    if (strcmp(k, "ek") == 0) curDyn.ek = (uint32_t)strtoul(v, NULL, 16);
                    else if (strcmp(k, "ev") == 0) strncpy(curDyn.eo.event, v, sizeof(curDyn.eo.event) - 1);
                    else if (strcmp(k, "tgt") == 0) strncpy(curDyn.eo.target, v, sizeof(curDyn.eo.target) - 1);
                    else if (strcmp(k, "inp") == 0) strncpy(curDyn.eo.input, v, sizeof(curDyn.eo.input) - 1);
                    else if (strcmp(k, "prm") == 0) strncpy(curDyn.eo.param, v, sizeof(curDyn.eo.param) - 1);
                    else if (strcmp(k, "dl") == 0) curDyn.eo.delay = strtof(v, NULL);
                    else if (strcmp(k, "once") == 0) curDyn.eo.once = atoi(v) != 0;
                    else if (strcmp(k, "fired") == 0) curDyn.eo.fired = atoi(v) != 0;
                }
            }
        }
        if (!nl) break;
        p = nl + 1;
    }
    if (sec == SEC_ENT) { apply_ent_record(&curEnt); anySavedEnt = true; }
    else if (sec == SEC_IO && curIo.active && curIo.tgt[0] && curIo.inp[0]) {
        int sIdx = -1, aIdx = -1;
        if (curIo.sk) for (int i = 0; i < g_entCount; i++) if (g_ents[i].used && g_ents[i].saveKey == curIo.sk) { sIdx = i; break; }
        if (curIo.ak) for (int i = 0; i < g_entCount; i++) if (g_ents[i].used && g_ents[i].saveKey == curIo.ak) { aIdx = i; break; }
        entity_queue_input_ex(curIo.tgt, curIo.inp, curIo.prm, curIo.tm, sIdx, aIdx);
        hasSavedIo = true;
    } else if (sec == SEC_BALL && curBall.active) {
        for (int b = 0; b < MAX_ENERGYBALLS; b++) {
            if (!g_balls[b].active) {
                int lIdx = -1;
                if (curBall.lk) for (int i = 0; i < g_entCount; i++) if (g_ents[i].used && g_ents[i].saveKey == curBall.lk) { lIdx = i; break; }
                g_balls[b].active = true;
                g_balls[b].pos = curBall.pos;
                g_balls[b].vel = curBall.vel;
                g_balls[b].life = curBall.life > 0.5f ? curBall.life : 8.0f;
                g_balls[b].isInfinite = curBall.inf;
                g_balls[b].propBounceCooldown = 0.0f;
                g_balls[b].launcherEnt = lIdx;
                break;
            }
        }
    } else if (sec == SEC_ROCKET && curRocket.active) {
        for (int r = 0; r < MAX_ROCKETS; r++) {
            if (!g_rockets[r].active) {
                int tIdx = -1;
                if (curRocket.lk) for (int i = 0; i < g_entCount; i++) if (g_ents[i].used && g_ents[i].saveKey == curRocket.lk) { tIdx = i; break; }
                g_rockets[r].active = true;
                g_rockets[r].pos = curRocket.pos;
                g_rockets[r].vel = curRocket.vel;
                g_rockets[r].life = curRocket.life > 0.5f ? curRocket.life : 6.0f;
                g_rockets[r].turretEnt = tIdx;
                break;
            }
        }
    } else if (sec == SEC_DYNOUT && curDyn.active && curDyn.ek && curDyn.eo.event[0]) {
        for (int i = 0; i < g_entCount; i++) {
            if (g_ents[i].used && g_ents[i].saveKey == curDyn.ek) {
                entity_dynout_add(i, &curDyn.eo);
                break;
            }
        }
    }
    (void)hasSavedIo;
    free(text);
    // Resolve dynamic SetParent / ClearParent links before syncing parent transforms!
    for (int i = 0; i < g_entCount; i++) {
        if (!s_hasSavedPar[i] || !g_ents[i].used) continue;
        if (s_savedParKey[i] == 0) {
            g_ents[i].parentIdx = -1;
        } else {
            int pIdx = -1;
            for (int j = 0; j < g_entCount; j++) {
                if (g_ents[j].used && g_ents[j].saveKey == s_savedParKey[i]) { pIdx = j; break; }
            }
            if (pIdx >= 0 && pIdx != i) g_ents[i].parentIdx = pIdx;
        }
    }
    // Ensure enabled pellet launchers always have a clean respawn timer after loading a save
    for (int i = 0; i < g_entCount; i++) {
        if (g_ents[i].used && g_ents[i].kind == ENT_ENERGY_LAUNCHER && g_ents[i].enabled) {
            if (g_ents[i].timer <= 0.0f || g_ents[i].timer > 3.0f) g_ents[i].timer = 0.6f;
        }
    }
    // Remove any dynamic entity that was Killed/dissolved before the save was written!
    if (anySavedEnt) {
        for (int i = 0; i < g_entCount; i++) {
            Entity* e = &g_ents[i];
            if (!e->used || e->isTemplate || s_seenEnt[i]) continue;
            if (e->kind == ENT_PROP_STATIC || e->kind == ENT_PATH_TRACK ||
                e->kind == ENT_LOGIC_AUTO || e->kind == ENT_AMBIENT_GENERIC) continue;
            e->used = false;
            e->visible = false;
            e->solid = false;
            e->enabled = false;
        }
    }
    entity_sync_parents();
    entity_rebuild_indices();

    // Recovery for saves made mid-GLaDOS boss fight in escape_02:
    // If autosave/manual save happened mid-dialogue (e.g. during scene_found_me or scene_destroyed_first_core),
    // make sure GLaDOS, the rocket turret, and neurotoxin timer resume cleanly instead of stalling!
    if (strncmp(mapName, "escape_02", 9) == 0 &&
        g_player.pos.x > 8550.0f && g_player.pos.y > 420.0f && g_player.pos.y < 2050.0f) {
        int burnCount = 0;
        bool rocketEnabled = false;
        for (int i = 0; i < g_entCount; i++) {
            if (!g_ents[i].used) continue;
            if (strcmp(g_ents[i].targetname, "brain_core_burn_count") == 0) burnCount = g_ents[i].counterVal;
            if (strcmp(g_ents[i].targetname, "rocket_1") == 0) rocketEnabled = g_ents[i].enabled;
        }
        if (burnCount >= 1 && burnCount < 4) {
            if (!rocketEnabled) {
                entity_queue_input("turret_deliver_door_south", "Open", "", 0.1f);
                entity_queue_input("turret_deliver_door_north", "Open", "", 0.1f);
                entity_queue_input("rocket_1", "Enable", "", 0.25f);
            }
            if (!g_neurotoxinActive) {
                g_neurotoxinActive = true;
                if (g_neurotoxinTimer <= 1.0f) g_neurotoxinTimer = 300.0f;
                g_neurotoxinMaxTime = 360.0f;
            }
        } else if (burnCount == 0) {
            // Ensure first-core drop sequence kicks off if saved right after entering GLaDOS's room
            bool anyCoreVisible = false;
            for (int i = 0; i < g_entCount; i++) {
                if (g_ents[i].used && g_ents[i].isGladosCore && !g_ents[i].isTemplate && g_ents[i].visible) {
                    anyCoreVisible = true; break;
                }
            }
            if (!anyCoreVisible) {
                entity_queue_input("scene_found_me", "Start", "", 0.3f);
            }
        }
    }

    // Restore portals cleanly
    portal_reset();
    for (int i = 0; i < 2; i++) {
        if (tmpP[i].active) {
            g_portals[i] = tmpP[i];
            g_portals[i].openAnim = 1.0f;
            g_portals[i].cluster = map_point_cluster(v3_add(tmpP[i].center, v3_mul(tmpP[i].normal, 12.0f)));
            TraceResult atr = map_trace_ray(v3_add(tmpP[i].surfacePos, v3_mul(tmpP[i].normal, 6.0f)),
                                            v3_sub(tmpP[i].surfacePos, v3_mul(tmpP[i].normal, 8.0f)), MASK_SOLID);
            g_portals[i].attachedEnt = (atr.fraction < 1.0f) ? atr.hitEnt : -1;
        }
    }

    // Restore held object if any
    g_player.heldEnt = -1;
    if (heldKey != 0) {
        for (int i = 0; i < g_entCount; i++) {
            if (g_ents[i].used && g_ents[i].saveKey == heldKey) {
                g_ents[i].held = true;
                g_player.heldEnt = i;
                break;
            }
        }
    }

    if (!loadedCp) {
        g_player.checkpointPos = g_player.pos;
        g_player.checkpointYaw = g_player.yaw;
    }
    g_player.hasCheckpoint = true;

    save_unlock_map(mapName);
    if (slot == SAVE_SLOT_CHECKPOINT) {
        player_show_msg("CHAMBER RESET", 2.0f);
    } else {
        player_show_msg(slot == SAVE_SLOT_AUTOSAVE ? "AUTOSAVE LOADED" : "GAME LOADED", 2.0f);
    }
    return true;
}
