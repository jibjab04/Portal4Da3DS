#include "ui.h"
#include "config.h"
#include "input.h"
#include "map.h"
#include "portal.h"
#include "entity.h"
#include "save.h"
#include "tex.h"
#include "sound.h"
#include "render.h"
#include <3ds.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <math.h>

MapEntry g_mapList[MAX_MAPS];
int g_mapCount = 0;
int g_currentMapIdx = 0;

bool g_inTitleScreen = true;
bool g_inPauseMenu = false;
bool g_requestQuit = false;
bool g_requestNewGame = false;
bool g_requestResetChamber = false;
bool g_requestSaveAndExit = false;
int  g_requestLoadMapIdx = -1;
int  g_requestSaveSlot = -1;
int  g_requestLoadSlot = -1;

// Minimap 128x128 RGB565 texture dynamically rasterized around player Z slice
#define MM_SIZE 128
static C3D_Tex s_mmTex;
static uint16_t s_mmBuf[MM_SIZE * MM_SIZE];
static float s_mmMinX = -512, s_mmMinY = -512, s_mmScale = 0.1f;
static float s_mmLastZ = -99999.0f;
static bool s_mmReady = false;

typedef enum {
    PAGE_MAIN = 0,          // Title Main OR Pause Main
    PAGE_OPTIONS,           // Clean Options (NO cheats, NO chamber select!)
    PAGE_SAVE_SLOTS,        // Save Game (3 manual slots + autosave info)
    PAGE_LOAD_SLOTS,        // Load Game (Autosave + 3 manual slots)
    PAGE_CHAMBERS_UNLOCKED, // Splash Screen Chamber Select (unlocked only)
    PAGE_CHEATS,            // Secret START+SELECT+R Dev Menu
    PAGE_CHAMBERS_MASTER,   // Master Chamber Select (all 18 maps from secret menu)
} MenuPage;

static MenuPage s_page = PAGE_MAIN;
static MenuPage s_returnPage = PAGE_MAIN;
static bool s_returnToGameplay = false;
static int s_cursor = 0;
static char s_statusFlash[64] = {0};
static float s_statusFlashTimer = 0.0f;

// Portal 2-style interactive control showcase during Chamber 00 starting room monologue
enum {
    INTRO_BIT_LOOK   = 1 << 0,
    INTRO_BIT_MOVE   = 1 << 1,
    INTRO_BIT_JUMP   = 1 << 2,
    INTRO_BIT_CROUCH = 1 << 3,
    INTRO_BIT_USE    = 1 << 4,
    INTRO_BIT_RESET  = 1 << 5
};
static uint8_t s_introDoneMask = 0;
static float   s_introLookAccum = 0.0f;
static float   s_introMoveAccum = 0.0f;
static float   s_introPulseTime = 0.0f;
static float   s_introAllDoneTimer = 0.0f;
static bool    s_introWasWaiting = false;
static float   s_introOpenBanner = 0.0f;

void ui_reset_intro_tutorial(void) {
    s_introDoneMask = 0;
    s_introLookAccum = 0.0f;
    s_introMoveAccum = 0.0f;
    s_introPulseTime = 0.0f;
    s_introAllDoneTimer = 0.0f;
    s_introWasWaiting = false;
    s_introOpenBanner = 0.0f;
}

static void update_intro_tutorial(float dt) {
    if (g_inTitleScreen || g_inPauseMenu || g_inCredits || !g_map.loaded) return;
    if (strncmp(g_map.name, "testchmb_a_00", 13) != 0) {
        s_introWasWaiting = false;
        s_introOpenBanner = 0.0f;
        return;
    }

    s_introPulseTime += dt;

    if (g_portalTimerActive) {
        s_introWasWaiting = true;
        s_introOpenBanner = 0.0f;
        uint8_t prev = s_introDoneMask;

        s_introLookAccum += fabsf(g_input.lookYaw) + fabsf(g_input.lookPitch);
        if (s_introLookAccum >= 22.0f) s_introDoneMask |= INTRO_BIT_LOOK;

        s_introMoveAccum += (fabsf(g_input.moveFwd) + fabsf(g_input.moveRight)) * dt;
        if (s_introMoveAccum >= 0.35f) s_introDoneMask |= INTRO_BIT_MOVE;

        if (g_input.jumpPressed || g_input.btnJumpPressed) s_introDoneMask |= INTRO_BIT_JUMP;
        if (g_input.crouchHeld || g_input.crouchToggle || g_player.crouched) s_introDoneMask |= INTRO_BIT_CROUCH;
        if (g_input.usePressed || g_input.btnUsePressed) s_introDoneMask |= INTRO_BIT_USE;
        if (g_input.recenterGyro || g_input.btnResetView) s_introDoneMask |= INTRO_BIT_RESET;

        if (s_introDoneMask != prev) {
            sound_play(SND_BUTTON, 0.35f);
        }

        uint8_t allMask = (g_cfg.control_scheme == CTRL_GYRO)
            ? (INTRO_BIT_LOOK | INTRO_BIT_MOVE | INTRO_BIT_JUMP | INTRO_BIT_CROUCH | INTRO_BIT_USE | INTRO_BIT_RESET)
            : (INTRO_BIT_LOOK | INTRO_BIT_MOVE | INTRO_BIT_JUMP | INTRO_BIT_CROUCH | INTRO_BIT_USE);
        if ((s_introDoneMask & allMask) == allMask) {
            s_introAllDoneTimer += dt;
        }
    } else {
        if (s_introWasWaiting) {
            s_introWasWaiting = false;
            s_introOpenBanner = 4.0f;
        }
        if (s_introOpenBanner > 0.0f) {
            s_introOpenBanner -= dt;
            if (g_player.pos.y < -520.0f) s_introOpenBanner = 0.0f;
        }
    }
}

// Double-buffered per-frame 2D vertex arena in linear RAM (never overwrites queued GPU draws!)
typedef struct {
    float x, y;
    float u, v;
    float r, g, b, a;
} UiVert;

#define MAX_UI_VERTS 24576
static UiVert* s_uiVerts[2] = { NULL, NULL };

// === Aperture Science End Credits ("Still Alive") Runtime State ===
// Loaded directly from user's Steam-extracted sdmc:/3ds/Portal3DS/credits.p3c
#define CRED_MAX_NAMES  256
#define CRED_MAX_LYRICS 200
#define CRED_MAX_ARTS   16
#define CRED_ART_LINES  20

typedef struct {
    float dur;
    uint8_t flags;   // bit0=NO_NEWLINE(*), bit1=CLEAR(&), bit2=NEWLINE(^), bit3=PAUSE_ONLY
    uint8_t artIdx;  // 0=unchanged, 1..15=ASCII art index
    char text[56];
} CreditLyric;

typedef struct {
    bool loaded;
    bool attempted;
    float songStart;
    float scrollTime;
    int numNames;
    char names[CRED_MAX_NAMES][48];
    int numLyrics;
    CreditLyric lyrics[CRED_MAX_LYRICS];
    int numArts;
    char arts[CRED_MAX_ARTS][CRED_ART_LINES][44];
} CreditsData;

static CreditsData s_cred;
static bool s_credSongStarted = false;
static bool s_credSongFound = false;
static float s_credSongDur = 176.5f;
static float s_credWallTime = 0.0f;

static void strip_eol(char* s) {
    int n = (int)strlen(s);
    while (n > 0 && (s[n - 1] == '\r' || s[n - 1] == '\n')) s[--n] = 0;
}

static void credits_load_file(void) {
    if (s_cred.attempted) return;
    s_cred.attempted = true;
    memset(&s_cred, 0, sizeof(s_cred));
    s_cred.attempted = true;
    s_cred.songStart = 6.85f;
    s_cred.scrollTime = 173.0f;

    char path[256];
    snprintf(path, sizeof(path), "%s/credits.p3c", P3_BASE_DIR);
    FILE* f = fopen(path, "r");
    if (!f) return;

    char line[160];
    if (!fgets(line, sizeof(line), f)) { fclose(f); return; }
    strip_eol(line);
    if (strcmp(line, "P3C1") != 0) { fclose(f); return; }

    while (fgets(line, sizeof(line), f)) {
        strip_eol(line);
        if (strncmp(line, "SONGSTART ", 10) == 0) {
            s_cred.songStart = strtof(line + 10, NULL);
        } else if (strncmp(line, "SCROLLTIME ", 11) == 0) {
            s_cred.scrollTime = strtof(line + 11, NULL);
        } else if (strncmp(line, "NAMES ", 6) == 0) {
            int cnt = atoi(line + 6);
            for (int i = 0; i < cnt; i++) {
                if (!fgets(line, sizeof(line), f)) break;
                strip_eol(line);
                if (s_cred.numNames < CRED_MAX_NAMES) {
                    strncpy(s_cred.names[s_cred.numNames], line, 47);
                    s_cred.names[s_cred.numNames][47] = 0;
                    s_cred.numNames++;
                }
            }
        } else if (strncmp(line, "LYRICS ", 7) == 0) {
            int cnt = atoi(line + 7);
            for (int i = 0; i < cnt; i++) {
                if (!fgets(line, sizeof(line), f)) break;
                strip_eol(line);
                if (s_cred.numLyrics >= CRED_MAX_LYRICS) continue;
                char* p1 = strchr(line, '|');
                char* p2 = p1 ? strchr(p1 + 1, '|') : NULL;
                char* p3 = p2 ? strchr(p2 + 1, '|') : NULL;
                if (!p1 || !p2 || !p3) continue;
                *p1 = *p2 = *p3 = 0;
                CreditLyric* cl = &s_cred.lyrics[s_cred.numLyrics++];
                cl->dur = strtof(line, NULL);
                if (cl->dur < 0.01f) cl->dur = 0.01f;
                cl->flags = (uint8_t)atoi(p1 + 1);
                cl->artIdx = (uint8_t)atoi(p2 + 1);
                strncpy(cl->text, p3 + 1, sizeof(cl->text) - 1);
                cl->text[sizeof(cl->text) - 1] = 0;
            }
        } else if (strncmp(line, "ARTS ", 5) == 0) {
            int cnt = atoi(line + 5);
            for (int a = 0; a < cnt; a++) {
                for (int r = 0; r < CRED_ART_LINES; r++) {
                    if (!fgets(line, sizeof(line), f)) break;
                    strip_eol(line);
                    if (a < CRED_MAX_ARTS) {
                        strncpy(s_cred.arts[a][r], line, 43);
                        s_cred.arts[a][r][43] = 0;
                    }
                }
                if (a < CRED_MAX_ARTS) s_cred.numArts = a + 1;
            }
        }
    }
    fclose(f);
    s_cred.loaded = (s_cred.numLyrics > 0);
}

void ui_start_credits(void) {
    credits_load_file();
    g_inCredits = true;
    g_inTitleScreen = false;
    g_inPauseMenu = false;
    g_creditsTime = 0.0f;
    s_credWallTime = 0.0f;
    s_credSongStarted = false;
    s_credSongFound = false;
    s_credSongDur = 176.5f;
    sound_set_paused(false);
    sound_set_elevator_moving(false, 0.0f);
    sound_stop_voice();
    sound_stop_music();
    if (!s_cred.loaded) {
        // Fallback mode if credits.p3c isn't on SD yet: play song immediately!
        s_credSongStarted = true;
        s_credSongFound = sound_play_music_oneshot("portal_still_alive");
        if (s_credSongFound) {
            sound_set_music_mix(0.88f, 0.88f);
            float d = sound_music_duration_sec();
            if (d > 10.0f) s_credSongDur = d;
        }
    }
}

void ui_stop_credits(void) {
    g_inCredits = false;
    s_credSongStarted = false;
    sound_stop_music();
}

bool ui_update_credits(float dt) {
    s_credWallTime += dt;
    float songStart = s_cred.loaded ? s_cred.songStart : 0.0f;

    if (!s_credSongStarted && g_creditsTime >= songStart) {
        s_credSongStarted = true;
        s_credSongFound = sound_play_music_oneshot("portal_still_alive");
        if (s_credSongFound) {
            sound_set_music_mix(0.88f, 0.88f);
            float d = sound_music_duration_sec();
            if (d > 10.0f) s_credSongDur = d;
        }
    }

    if (s_credSongStarted && s_credSongFound && sound_music_active()) {
        // Lock lyric/art clock tightly to real NDSP audio stream so singing & typing stay in exact sync
        float audioT = songStart + sound_music_elapsed_sec();
        if (audioT > g_creditsTime) g_creditsTime = audioT;
        else if (g_creditsTime < audioT + 0.12f) g_creditsTime += dt;
    } else {
        g_creditsTime += dt;
    }

    // Auto-finish smoothly a few seconds after Still Alive concludes
    float endTime = songStart + s_credSongDur + 5.5f;
    if (g_creditsTime >= endTime) return false;

    // Allow intentional exit after 1.5s grace period (B, START, or bottom-right EXIT button)
    if (s_credWallTime > 1.5f) {
        u32 kd = hidKeysDown();
        if (kd & (KEY_START | KEY_B)) {
            sound_play(SND_BUTTON, 0.5f);
            return false;
        }
        if (g_input.touchJustPressed &&
            g_input.touchX >= 216 && g_input.touchX <= 314 &&
            g_input.touchY >= 216 && g_input.touchY <= 238) {
            sound_play(SND_BUTTON, 0.5f);
            return false;
        }
    }
    return true;
}
static int s_uiBufIdx = 0;
static int s_uiVertCount = 0;
static int s_uiBatchStart = 0;
static C3D_Tex* s_uiCurTex = NULL;

void ui_begin_frame(void) {
    s_uiBufIdx ^= 1;
    s_uiVertCount = 0;
    s_uiBatchStart = 0;
    s_uiCurTex = NULL;
}

static void ui_flush(void) {
    int count = s_uiVertCount - s_uiBatchStart;
    if (count <= 0) return;
    UiVert* base = &s_uiVerts[s_uiBufIdx][s_uiBatchStart];
    GSPGPU_FlushDataCache(base, (size_t)count * sizeof(UiVert));
    render_draw_ui_verts(base, count, s_uiCurTex ? s_uiCurTex : tex_white());
    s_uiBatchStart = s_uiVertCount;
}

static void ui_set_tex(C3D_Tex* t) {
    if (s_uiCurTex != t) {
        ui_flush();
        s_uiCurTex = t;
    }
}

static void ui_quad(float x, float y, float w, float h, float u0, float v0, float u1, float v1, float r, float g, float b, float a) {
    if (s_uiVertCount + 6 > MAX_UI_VERTS) return;
    UiVert* v = &s_uiVerts[s_uiBufIdx][s_uiVertCount];
    v[0] = (UiVert){ x,     y,     u0, v0, r, g, b, a };
    v[1] = (UiVert){ x,     y + h, u0, v1, r, g, b, a };
    v[2] = (UiVert){ x + w, y + h, u1, v1, r, g, b, a };
    v[3] = (UiVert){ x,     y,     u0, v0, r, g, b, a };
    v[4] = (UiVert){ x + w, y + h, u1, v1, r, g, b, a };
    v[5] = (UiVert){ x + w, y,     u1, v0, r, g, b, a };
    s_uiVertCount += 6;
}

static void ui_rect(float x, float y, float w, float h, float r, float g, float b, float a) {
    ui_set_tex(tex_white());
    ui_quad(x, y, w, h, 0, 0, 1, 1, r, g, b, a);
}

static void ui_rot_rect(float cx, float cy, float w, float h, float angRad, float r, float g, float b, float a) {
    if (s_uiVertCount + 6 > MAX_UI_VERTS) return;
    ui_set_tex(tex_white());
    float hw = w * 0.5f, hh = h * 0.5f;
    float ca = cosf(angRad), sa = sinf(angRad);
    float dx[4] = { -hw, -hw,  hw,  hw };
    float dy[4] = { -hh,  hh,  hh, -hh };
    float px[4], py[4];
    for (int i = 0; i < 4; i++) {
        px[i] = cx + dx[i] * ca - dy[i] * sa;
        py[i] = cy + dx[i] * sa + dy[i] * ca;
    }
    UiVert* v = &s_uiVerts[s_uiBufIdx][s_uiVertCount];
    v[0] = (UiVert){ px[0], py[0], 0, 0, r, g, b, a };
    v[1] = (UiVert){ px[1], py[1], 0, 1, r, g, b, a };
    v[2] = (UiVert){ px[2], py[2], 1, 1, r, g, b, a };
    v[3] = (UiVert){ px[0], py[0], 0, 0, r, g, b, a };
    v[4] = (UiVert){ px[2], py[2], 1, 1, r, g, b, a };
    v[5] = (UiVert){ px[3], py[3], 1, 0, r, g, b, a };
    s_uiVertCount += 6;
}

static void ui_rect_outline(float x, float y, float w, float h, float t, float r, float g, float b, float a) {
    ui_rect(x, y, w, t, r, g, b, a);
    ui_rect(x, y + h - t, w, t, r, g, b, a);
    ui_rect(x, y, t, h, r, g, b, a);
    ui_rect(x + w - t, y, t, h, r, g, b, a);
}

static void ui_ring(float x, float y, float w, float h, float r, float g, float b, float a) {
    ui_set_tex(tex_portal_ring());
    ui_quad(x, y, w, h, 0, 1, 1, 0, r, g, b, a);
}

// Crisp integer-scaled 5x7 font rendering (6px advance, 7px tall per scale unit)
static void ui_text(float x, float y, float scale, float r, float g, float b, float a, const char* s) {
    if (!s || !s[0]) return;
    ui_set_tex(tex_font());
    int iscale = (int)(scale + 0.5f);
    if (iscale < 1) iscale = 1;
    float gw = 5.0f * (float)iscale;
    float gh = 7.0f * (float)iscale;
    float adv = 6.0f * (float)iscale;
    float cx = floorf(x);
    float cy = floorf(y);
    while (*s) {
        unsigned char c = (unsigned char)*s++;
        if (c == '\n') { cx = floorf(x); cy += gh + 3.0f * iscale; continue; }
        if (c == ' ') { cx += adv; continue; }
        if (c < 32 || c > 126) c = '?';
        int idx = c - 32;
        int gx = idx & 15;
        int gy = idx >> 4;
        float u0 = (gx * 8.0f) / 128.0f;
        float u1 = (gx * 8.0f + 5.0f) / 128.0f;
        float v0 = 1.0f - (gy * 8.0f) / 64.0f;
        float v1 = 1.0f - (gy * 8.0f + 7.0f) / 64.0f;
        ui_quad(cx, cy, gw, gh, u0, v0, u1, v1, r, g, b, a);
        cx += adv;
    }
}

// Monospace fixed-cell text renderer (used for 40x20 Portal credits ASCII art at exact 1:2 terminal aspect ratio)
static void ui_text_cell(float x, float y, float gw, float gh, float adv, float r, float g, float b, float a, const char* s) {
    if (!s || !s[0]) return;
    ui_set_tex(tex_font());
    float cx = x;
    while (*s) {
        unsigned char c = (unsigned char)*s++;
        if (c == ' ') { cx += adv; continue; }
        if (c < 32 || c > 126) c = '?';
        int idx = c - 32;
        int gx = idx & 15;
        int gy = idx >> 4;
        float u0 = (gx * 8.0f) / 128.0f;
        float u1 = (gx * 8.0f + 5.0f) / 128.0f;
        float v0 = 1.0f - (gy * 8.0f) / 64.0f;
        float v1 = 1.0f - (gy * 8.0f + 7.0f) / 64.0f;
        ui_quad(cx, y, gw, gh, u0, v0, u1, v1, r, g, b, a);
        cx += adv;
    }
}

static void ui_text_centered(float rx, float ry, float rw, float rh, float scale, float r, float g, float b, const char* s) {
    int iscale = (int)(scale + 0.5f);
    if (iscale < 1) iscale = 1;
    float tw = (float)strlen(s) * 6.0f * iscale - 1.0f * iscale;
    float th = 7.0f * iscale;
    ui_text(rx + (rw - tw) * 0.5f, ry + (rh - th) * 0.5f, (float)iscale, r, g, b, 1.0f, s);
}

static void set_status_flash(const char* msg) {
    strncpy(s_statusFlash, msg, sizeof(s_statusFlash) - 1);
    s_statusFlash[sizeof(s_statusFlash) - 1] = 0;
    s_statusFlashTimer = 2.2f;
}

void ui_init(void) {
    s_uiVerts[0] = (UiVert*)linearAlloc(MAX_UI_VERTS * sizeof(UiVert));
    s_uiVerts[1] = (UiVert*)linearAlloc(MAX_UI_VERTS * sizeof(UiVert));
    C3D_TexInit(&s_mmTex, MM_SIZE, MM_SIZE, GPU_RGB565);
    C3D_TexSetFilter(&s_mmTex, GPU_NEAREST, GPU_NEAREST);
    C3D_TexSetWrap(&s_mmTex, GPU_CLAMP_TO_EDGE, GPU_CLAMP_TO_EDGE);
    memset(s_mmBuf, 0, sizeof(s_mmBuf));
    tex_upload_rgb565_linear(&s_mmTex, s_mmBuf, MM_SIZE, MM_SIZE);
    s_mmReady = true;
}

void ui_shutdown(void) {
    for (int i = 0; i < 2; i++) {
        if (s_uiVerts[i]) { linearFree(s_uiVerts[i]); s_uiVerts[i] = NULL; }
    }
    if (s_mmReady) { C3D_TexDelete(&s_mmTex); s_mmReady = false; }
}

void ui_enter_title(void) {
    g_inTitleScreen = true;
    g_inPauseMenu = false;
    s_page = PAGE_MAIN;
    s_cursor = 0;
    save_refresh_slots();
}

void ui_load_maplist(void) {
    g_mapCount = 0;
    char path[256];
    snprintf(path, sizeof(path), "%s/maps/maplist.txt", P3_BASE_DIR);
    FILE* f = fopen(path, "r");
    if (!f) {
        strcpy(g_mapList[0].name, "testchmb_a_00");
        strcpy(g_mapList[0].chamber, "00");
        g_mapCount = 1;
        return;
    }
    char line[128];
    while (fgets(line, sizeof(line), f) && g_mapCount < MAX_MAPS) {
        char mn[48] = {0}, ch[12] = {0};
        if (sscanf(line, "%47s %11s", mn, ch) >= 1 && mn[0]) {
            strncpy(g_mapList[g_mapCount].name, mn, 47);
            strncpy(g_mapList[g_mapCount].chamber, ch[0] ? ch : "00", 11);
            g_mapCount++;
        }
    }
    fclose(f);
    if (g_mapCount == 0) {
        strcpy(g_mapList[0].name, "testchmb_a_00");
        strcpy(g_mapList[0].chamber, "00");
        g_mapCount = 1;
    }
}

static inline uint16_t rgb565(int r, int g, int b) {
    return (uint16_t)(((r >> 3) << 11) | ((g >> 2) << 5) | (b >> 3));
}

static void mm_draw_line(int x0, int y0, int x1, int y1, uint16_t col) {
    int dx = abs(x1 - x0), sx = x0 < x1 ? 1 : -1;
    int dy = -abs(y1 - y0), sy = y0 < y1 ? 1 : -1;
    int err = dx + dy;
    for (int step = 0; step < 256; step++) {
        if (x0 >= 0 && x0 < MM_SIZE && y0 >= 0 && y0 < MM_SIZE) s_mmBuf[y0 * MM_SIZE + x0] = col;
        if (x0 == x1 && y0 == y1) break;
        int e2 = 2 * err;
        if (e2 >= dy) { err += dy; x0 += sx; }
        if (e2 <= dx) { err += dx; y0 += sy; }
    }
}

void ui_rebuild_minimap(float sliceZ) {
    if (!s_mmReady || !g_map.loaded) return;
    s_mmLastZ = sliceZ;

    uint16_t bg = rgb565(18, 24, 30);
    uint16_t floorCol = rgb565(42, 56, 68);
    uint16_t wallCol = rgb565(195, 225, 240);
    uint16_t portalWallCol = rgb565(245, 250, 255);
    uint16_t gridCol = rgb565(26, 35, 44);

    for (int y = 0; y < MM_SIZE; y++)
        for (int x = 0; x < MM_SIZE; x++)
            s_mmBuf[y * MM_SIZE + x] = ((x & 15) == 0 || (y & 15) == 0) ? gridCol : bg;

    float minX = 1e9f, minY = 1e9f, maxX = -1e9f, maxY = -1e9f;
    for (int c = 0; c < g_map.numChunks; c++) {
        const P3Chunk* ch = &g_map.chunks[c];
        if (ch->model != 0) continue;
        if (ch->mx.z < sliceZ - 160.0f || ch->mn.z > sliceZ + 220.0f) continue;
        if (ch->mn.x < minX) minX = ch->mn.x;
        if (ch->mn.y < minY) minY = ch->mn.y;
        if (ch->mx.x > maxX) maxX = ch->mx.x;
        if (ch->mx.y > maxY) maxY = ch->mx.y;
    }
    if (minX >= maxX || minY >= maxY) {
        minX = g_map.worldMin.x; minY = g_map.worldMin.y;
        maxX = g_map.worldMax.x; maxY = g_map.worldMax.y;
    }

    float span = fmaxf(fmaxf(256.0f, maxX - minX), fmaxf(256.0f, maxY - minY)) * 1.08f;
    float cx = (minX + maxX) * 0.5f, cy = (minY + maxY) * 0.5f;
    s_mmMinX = cx - span * 0.5f;
    s_mmMinY = cy - span * 0.5f;
    s_mmScale = (float)(MM_SIZE - 8) / span;

    for (int c = 0; c < g_map.numChunks; c++) {
        const P3Chunk* ch = &g_map.chunks[c];
        if (ch->model != 0) continue;
        if (ch->mx.z < sliceZ - 96.0f || ch->mn.z > sliceZ + 128.0f) continue;
        uint32_t fl = (ch->mat < g_map.numMats) ? g_map.mats[ch->mat].flags : 0;
        if (fl & (MAT_NODRAW | MAT_SKY)) continue;
        bool portalable = !(fl & (MAT_NOPORTAL | MAT_GLASS | MAT_WATER | MAT_FIZZLER));

        for (int i = 0; i + 2 < ch->vertCount; i += 3) {
            const P3WorldVert* v0 = &g_map.verts[ch->firstVert + i];
            const P3WorldVert* v1 = &g_map.verts[ch->firstVert + i + 1];
            const P3WorldVert* v2 = &g_map.verts[ch->firstVert + i + 2];

            float ax = v1->x - v0->x, ay = v1->y - v0->y, az = v1->z - v0->z;
            float bx = v2->x - v0->x, by = v2->y - v0->y, bz = v2->z - v0->z;
            float nx = ay * bz - az * by, ny = az * bx - ax * bz, nz = ax * by - ay * bx;
            float nl = sqrtf(nx * nx + ny * ny + nz * nz);
            if (nl < 1e-3f) continue;
            nz /= nl;

            float zMin = fminf(v0->z, fminf(v1->z, v2->z));
            float zMax = fmaxf(v0->z, fmaxf(v1->z, v2->z));

            int x0 = 4 + (int)((v0->x - s_mmMinX) * s_mmScale);
            int y0 = MM_SIZE - 5 - (int)((v0->y - s_mmMinY) * s_mmScale);
            int x1 = 4 + (int)((v1->x - s_mmMinX) * s_mmScale);
            int y1 = MM_SIZE - 5 - (int)((v1->y - s_mmMinY) * s_mmScale);
            int x2 = 4 + (int)((v2->x - s_mmMinX) * s_mmScale);
            int y2 = MM_SIZE - 5 - (int)((v2->y - s_mmMinY) * s_mmScale);

            if (nz > 0.7f && zMin <= sliceZ + 16.0f && zMax >= sliceZ - 80.0f) {
                int lx = (x0 < x1 ? (x0 < x2 ? x0 : x2) : (x1 < x2 ? x1 : x2));
                int rx = (x0 > x1 ? (x0 > x2 ? x0 : x2) : (x1 > x2 ? x1 : x2));
                int ty = (y0 < y1 ? (y0 < y2 ? y0 : y2) : (y1 < y2 ? y1 : y2));
                int by2 = (y0 > y1 ? (y0 > y2 ? y0 : y2) : (y1 > y2 ? y1 : y2));
                if (lx < 0) lx = 0;
                if (rx >= MM_SIZE) rx = MM_SIZE - 1;
                if (ty < 0) ty = 0;
                if (by2 >= MM_SIZE) by2 = MM_SIZE - 1;
                for (int py = ty; py <= by2; py++) {
                    for (int px = lx; px <= rx; px++) {
                        int e0 = (x1 - x0) * (py - y0) - (y1 - y0) * (px - x0);
                        int e1 = (x2 - x1) * (py - y1) - (y2 - y1) * (px - x1);
                        int e2 = (x0 - x2) * (py - y2) - (y0 - y2) * (px - x2);
                        if ((e0 >= 0 && e1 >= 0 && e2 >= 0) || (e0 <= 0 && e1 <= 0 && e2 <= 0)) {
                            if (s_mmBuf[py * MM_SIZE + px] == bg || s_mmBuf[py * MM_SIZE + px] == gridCol)
                                s_mmBuf[py * MM_SIZE + px] = floorCol;
                        }
                    }
                }
            } else if (fabsf(nz) < 0.35f && zMin <= sliceZ + 64.0f && zMax >= sliceZ - 24.0f) {
                uint16_t wc = portalable ? portalWallCol : wallCol;
                mm_draw_line(x0, y0, x1, y1, wc);
                mm_draw_line(x1, y1, x2, y2, wc);
                mm_draw_line(x2, y2, x0, y0, wc);
            }
        }
    }
    tex_upload_rgb565_linear(&s_mmTex, s_mmBuf, MM_SIZE, MM_SIZE);
}

static bool hit_rect(int x, int y, float rx, float ry, float rw, float rh) {
    return x >= rx && x <= rx + rw && y >= ry && y <= ry + rh;
}

static bool is_touch_cam_scheme(void) {
    return g_cfg.control_scheme == CTRL_TOUCH_CAM || g_cfg.control_scheme == CTRL_LEFTY_TOUCH;
}

static void open_cheats_menu(void) {
    if (!g_inTitleScreen && !g_inPauseMenu) {
        g_inPauseMenu = true;
        s_returnToGameplay = true;
    } else {
        s_returnToGameplay = false;
    }
    s_returnPage = s_page;
    s_page = PAGE_CHEATS;
    s_cursor = 0;
    sound_play(SND_PORTAL_OPEN, 0.7f);
}

static void close_cheats_menu(void) {
    if (s_returnToGameplay) {
        g_inPauseMenu = false;
        s_page = PAGE_MAIN;
    } else {
        s_page = s_returnPage;
    }
    s_cursor = 0;
}

void ui_update(float dt, float fps) {
    (void)fps;
    if (s_statusFlashTimer > 0.0f) s_statusFlashTimer -= dt;
    if (!g_inTitleScreen && g_map.loaded && fabsf(g_player.pos.z - s_mmLastZ) > 72.0f) {
        ui_rebuild_minimap(g_player.pos.z);
    }

    u32 kDown = hidKeysDown();

    // Secret Developer / Cheats Menu: START + SELECT + R anywhere!
    if (g_input.cheatComboPressed) {
        if (s_page == PAGE_CHEATS || s_page == PAGE_CHAMBERS_MASTER) {
            close_cheats_menu();
        } else {
            open_cheats_menu();
        }
        return;
    }

    // START toggles pause during gameplay (or Continue on Title Screen!)
    if (g_input.pausePressed) {
        if (g_inTitleScreen) {
            if (s_page == PAGE_MAIN) {
                int latest = save_find_latest_slot();
                if (latest >= 0) g_requestLoadSlot = latest;
                else g_requestNewGame = true;
                sound_play(SND_BUTTON, 0.6f);
            } else {
                s_page = PAGE_MAIN;
                s_cursor = 0;
                sound_play(SND_BUTTON, 0.5f);
            }
            return;
        } else {
            g_inPauseMenu = !g_inPauseMenu;
            s_page = PAGE_MAIN;
            s_cursor = 0;
            if (!g_inPauseMenu) config_save();
            else save_refresh_slots();
            sound_play(SND_BUTTON, 0.5f);
            return;
        }
    }

    // === TITLE SCREEN & PAUSE MENU NAVIGATION ===
    if (g_inTitleScreen || g_inPauseMenu) {
        int tx = g_input.touchX, ty = g_input.touchY;
        bool tap = g_input.touchJustPressed;
        bool bBack = (kDown & KEY_B) != 0;

        // Top-left BACK button on all sub-pages
        if (s_page != PAGE_MAIN && (bBack || (tap && hit_rect(tx, ty, 6, 3, 66, 20)))) {
            if (s_page == PAGE_CHAMBERS_MASTER) {
                s_page = PAGE_CHEATS;
                s_cursor = 0;
            } else if (s_page == PAGE_CHEATS) {
                close_cheats_menu();
            } else {
                config_save();
                s_page = PAGE_MAIN;
                s_cursor = 0;
            }
            sound_play(SND_BUTTON, 0.5f);
            return;
        }

        if (s_page == PAGE_MAIN && g_inTitleScreen) {
            // Title Screen Main Menu: 7 clean buttons (includes CREDITS with Still Alive!)
            // 0: CONTINUE, 1: NEW GAME, 2: LOAD GAME, 3: CHAMBER SELECT, 4: OPTIONS, 5: CREDITS, 6: EXIT
            const int n = 7;
            if (kDown & KEY_DUP) s_cursor = (s_cursor + n - 1) % n;
            if (kDown & KEY_DDOWN) s_cursor = (s_cursor + 1) % n;
            bool act = (kDown & KEY_A) != 0;
            if (tap) {
                for (int i = 0; i < n; i++) {
                    if (hit_rect(tx, ty, 32, 32 + i * 29, 256, 24)) {
                        s_cursor = i;
                        act = true;
                        break;
                    }
                }
            }
            if (act) {
                sound_play(SND_BUTTON, 0.6f);
                switch (s_cursor) {
                    case 0: {
                        int latest = save_find_latest_slot();
                        if (latest >= 0) g_requestLoadSlot = latest;
                        else g_requestNewGame = true;
                        break;
                    }
                    case 1: g_requestNewGame = true; break;
                    case 2: save_refresh_slots(); s_page = PAGE_LOAD_SLOTS; s_cursor = 0; break;
                    case 3: s_page = PAGE_CHAMBERS_UNLOCKED; s_cursor = 0; break;
                    case 4: s_page = PAGE_OPTIONS; s_cursor = 0; break;
                    case 5: ui_start_credits(); break;
                    case 6: g_requestQuit = true; break;
                }
            }
            return;
        }

        if (s_page == PAGE_MAIN && g_inPauseMenu) {
            // Uncluttered Pause Menu: 6 clean spacious buttons!
            // 0: RESUME GAME, 1: RESET CHAMBER, 2: SAVE GAME, 3: LOAD GAME, 4: OPTIONS, 5: SAVE & EXIT
            if (bBack) {
                g_inPauseMenu = false;
                config_save();
                sound_play(SND_BUTTON, 0.5f);
                return;
            }
            const int n = 6;
            if (kDown & KEY_DUP) s_cursor = (s_cursor + n - 1) % n;
            if (kDown & KEY_DDOWN) s_cursor = (s_cursor + 1) % n;
            bool act = (kDown & KEY_A) != 0;
            if (tap) {
                for (int i = 0; i < n; i++) {
                    if (hit_rect(tx, ty, 36, 34 + i * 32, 248, 27)) {
                        s_cursor = i;
                        act = true;
                        break;
                    }
                }
            }
            if (act) {
                sound_play(SND_BUTTON, 0.6f);
                switch (s_cursor) {
                    case 0: g_inPauseMenu = false; config_save(); break;
                    case 1: g_requestResetChamber = true; break;
                    case 2: save_refresh_slots(); s_page = PAGE_SAVE_SLOTS; s_cursor = 1; break;
                    case 3: save_refresh_slots(); s_page = PAGE_LOAD_SLOTS; s_cursor = 0; break;
                    case 4: s_page = PAGE_OPTIONS; s_cursor = 0; break;
                    case 5: g_requestSaveAndExit = true; break;
                }
            }
            return;
        }

        if (s_page == PAGE_OPTIONS) {
            // Clean Options menu (12 items, including Subtitles & Death Respawn mode!)
            const int n = 12;
            if (kDown & KEY_DUP) s_cursor = (s_cursor + n - 1) % n;
            if (kDown & KEY_DDOWN) s_cursor = (s_cursor + 1) % n;
            int lr = (kDown & KEY_DRIGHT) ? 1 : ((kDown & KEY_DLEFT) ? -1 : 0);
            bool act = (kDown & KEY_A) != 0;
            if (tap && ty >= 28 && ty < 28 + n * 16) {
                s_cursor = (ty - 28) / 16;
                act = true;
            }
            if (act || lr != 0) {
                int dir = lr != 0 ? lr : 1;
                switch (s_cursor) {
                    case 0: g_cfg.control_scheme = (g_cfg.control_scheme + CTRL_SCHEME_COUNT + dir) % CTRL_SCHEME_COUNT; break;
                    case 1: g_cfg.sensitivity = clampf(g_cfg.sensitivity + dir * 0.2f, 0.4f, 2.6f); break;
                    case 2: g_cfg.invert_y = !g_cfg.invert_y; break;
                    case 3: g_cfg.gyro_invert_x = !g_cfg.gyro_invert_x; break;
                    case 4: g_cfg.gyro_invert_y = !g_cfg.gyro_invert_y; break;
                    case 5: g_cfg.portal_views = !g_cfg.portal_views; break;
                    case 6: g_cfg.stereo_depth = clampf(g_cfg.stereo_depth + dir * 0.25f, 0.25f, 2.0f); break;
                    case 7:
                        g_cfg.target_fps = (g_cfg.target_fps == 60) ? 30 : 60;
                        C3D_FrameRate((float)g_cfg.target_fps);
                        break;
                    case 8: g_cfg.show_minimap = !g_cfg.show_minimap; break;
                    case 9: g_cfg.show_fps = !g_cfg.show_fps; break;
                    case 10: g_cfg.subtitles = !g_cfg.subtitles; break;
                    case 11: g_cfg.death_mode = g_cfg.death_mode ? 0 : 1; break;
                }
                config_save();
                sound_play(SND_BUTTON, 0.5f);
            }
            return;
        }

        if (s_page == PAGE_SAVE_SLOTS) {
            // 3 Manual Save Slots (1, 2, 3) + Autosave status card at top
            if (s_cursor < 1 || s_cursor > 3) s_cursor = 1;
            if (kDown & KEY_DUP) s_cursor = (s_cursor == 1) ? 3 : s_cursor - 1;
            if (kDown & KEY_DDOWN) s_cursor = (s_cursor == 3) ? 1 : s_cursor + 1;
            bool act = (kDown & KEY_A) != 0;
            if (tap) {
                for (int s = 1; s <= 3; s++) {
                    if (hit_rect(tx, ty, 16, 78 + (s - 1) * 46, 288, 39)) {
                        s_cursor = s;
                        act = true;
                        break;
                    }
                }
            }
            if (act) {
                g_requestSaveSlot = s_cursor;
                char msg[48];
                snprintf(msg, sizeof(msg), "SAVED TO SLOT %d!", s_cursor);
                set_status_flash(msg);
                sound_play(SND_PORTAL_OPEN, 0.7f);
            }
            return;
        }

        if (s_page == PAGE_LOAD_SLOTS) {
            // 4 Slots: 0 = AUTOSAVE, 1..3 = MANUAL SLOTS
            if (kDown & KEY_DUP) s_cursor = (s_cursor + 3) % 4;
            if (kDown & KEY_DDOWN) s_cursor = (s_cursor + 1) % 4;
            bool act = (kDown & KEY_A) != 0;
            if (tap) {
                for (int s = 0; s < 4; s++) {
                    if (hit_rect(tx, ty, 16, 36 + s * 46, 288, 39)) {
                        s_cursor = s;
                        act = true;
                        break;
                    }
                }
            }
            if (act) {
                const SaveSlotInfo* si = save_get_slot(s_cursor);
                if (si && si->valid) {
                    g_requestLoadSlot = s_cursor;
                    sound_play(SND_PORTAL_OPEN, 0.75f);
                } else {
                    set_status_flash("SLOT IS EMPTY");
                    sound_play(SND_PORTAL_INVALID, 0.6f);
                }
            }
            return;
        }

        if (s_page == PAGE_CHAMBERS_UNLOCKED || s_page == PAGE_CHAMBERS_MASTER) {
            bool master = (s_page == PAGE_CHAMBERS_MASTER);
            if (kDown & KEY_DUP && s_cursor >= 3) s_cursor -= 3;
            if (kDown & KEY_DDOWN && s_cursor + 3 < g_mapCount) s_cursor += 3;
            if (kDown & KEY_DLEFT && s_cursor > 0) s_cursor--;
            if (kDown & KEY_DRIGHT && s_cursor + 1 < g_mapCount) s_cursor++;
            bool act = (kDown & KEY_A) != 0;
            if (tap) {
                for (int i = 0; i < g_mapCount && i < 18; i++) {
                    int col = i % 3, row = i / 3;
                    float bx = 8 + col * 103, by = 32 + row * 33;
                    if (hit_rect(tx, ty, bx, by, 97, 28)) {
                        s_cursor = i;
                        act = true;
                        break;
                    }
                }
            }
            if (act && s_cursor >= 0 && s_cursor < g_mapCount) {
                bool unlocked = master || save_is_map_unlocked(g_mapList[s_cursor].name);
                if (unlocked) {
                    g_requestLoadMapIdx = s_cursor;
                    g_inTitleScreen = false;
                    g_inPauseMenu = false;
                    s_page = PAGE_MAIN;
                    sound_play(SND_PORTAL_OPEN, 0.75f);
                } else {
                    set_status_flash("CHAMBER LOCKED - PLAY TO UNLOCK");
                    sound_play(SND_PORTAL_INVALID, 0.6f);
                }
            }
            return;
        }

        if (s_page == PAGE_CHEATS) {
            // Secret START+SELECT+R Menu:
            // 0: UNLOCK DUAL PORTAL GUN, 1: MASTER CHAMBER SELECT, 2: BACK
            const int n = 3;
            if (kDown & KEY_DUP) s_cursor = (s_cursor + n - 1) % n;
            if (kDown & KEY_DDOWN) s_cursor = (s_cursor + 1) % n;
            bool act = (kDown & KEY_A) != 0;
            if (tap) {
                for (int i = 0; i < n; i++) {
                    if (hit_rect(tx, ty, 24, 54 + i * 44, 272, 36)) {
                        s_cursor = i;
                        act = true;
                        break;
                    }
                }
            }
            if (act) {
                sound_play(SND_BUTTON, 0.6f);
                if (s_cursor == 0) {
                    g_cfg.auto_dual_portal = !g_cfg.auto_dual_portal;
                    if (g_cfg.auto_dual_portal) {
                        g_player.hasPortalGun = g_player.canBlue = g_player.canOrange = true;
                    }
                    config_save();
                    set_status_flash(g_cfg.auto_dual_portal ? "DUAL PORTAL GUN UNLOCKED!" : "DUAL PORTAL OVERRIDE OFF");
                } else if (s_cursor == 1) {
                    s_page = PAGE_CHAMBERS_MASTER;
                    s_cursor = g_currentMapIdx;
                } else {
                    close_cheats_menu();
                }
            }
            return;
        }
        return;
    }

    // === IN-GAME BOTTOM SCREEN TOUCH BUTTONS ===
    g_input.btnCrouchHeld = false;
    if (g_input.touchDown) {
        int tx = g_input.touchX, ty = g_input.touchY;

        if (!is_touch_cam_scheme()) {
            bool isGyro = (g_cfg.control_scheme == CTRL_GYRO);
            // Hold JUMP button on touchscreen to keep jumping continuously!
            if (isGyro ? hit_rect(tx, ty, 8, 146, 102, 42) : hit_rect(tx, ty, 8, 146, 102, 86)) {
                g_input.btnJumpPressed = true;
                g_input.jumpPressed = true;
            }
            if (g_input.touchJustPressed) {
                if (isGyro && hit_rect(tx, ty, 8, 192, 102, 40)) {
                    g_input.btnResetView = true;
                    sound_play(SND_BUTTON, 0.45f);
                }
                if (hit_rect(tx, ty, 116, 146, 94, 42)) {
                    g_input.crouchToggle = !g_input.crouchToggle;
                    sound_play(SND_BUTTON, 0.35f);
                } else if (g_player.heldEnt >= 0 && hit_rect(tx, ty, 116, 192, 45, 40)) {
                    g_input.btnUsePressed = true;
                } else if (g_player.heldEnt >= 0 && hit_rect(tx, ty, 165, 192, 45, 40)) {
                    g_input.btnThrowPressed = true;
                } else if (g_player.heldEnt < 0 && hit_rect(tx, ty, 116, 192, 94, 40)) {
                    g_input.btnUsePressed = true;
                } else if (hit_rect(tx, ty, 216, 146, 96, 42)) {
                    g_cfg.control_scheme = (g_cfg.control_scheme + 1) % CTRL_SCHEME_COUNT;
                    config_save();
                    player_show_msg(config_scheme_name(g_cfg.control_scheme), 2.5f);
                    sound_play(SND_BUTTON, 0.5f);
                } else if (hit_rect(tx, ty, 216, 192, 96, 40)) {
                    g_inPauseMenu = true;
                    s_page = PAGE_MAIN;
                    s_cursor = 0;
                    save_refresh_slots();
                    sound_play(SND_BUTTON, 0.5f);
                } else if (hit_rect(tx, ty, 174, 8, 138, 130)) {
                    g_cfg.show_minimap = !g_cfg.show_minimap;
                    config_save();
                    sound_play(SND_BUTTON, 0.4f);
                }
            }
        } else {
            // Hold JUMP button on touchscreen to keep jumping continuously!
            if (!g_input.touchStartedInLookPad && hit_rect(tx, ty, 6, 84, 72, 48)) {
                g_input.btnJumpPressed = true;
                g_input.jumpPressed = true;
            }
            if (g_input.touchJustPressed) {
                if (hit_rect(tx, ty, 84, 84, 230, 150)) {
                    g_input.touchStartedInLookPad = true;
                } else if (hit_rect(tx, ty, 6, 136, 72, 46)) {
                    g_input.crouchToggle = !g_input.crouchToggle;
                    sound_play(SND_BUTTON, 0.35f);
                } else if (g_player.heldEnt >= 0 && hit_rect(tx, ty, 6, 186, 72, 22)) {
                    g_input.btnUsePressed = true;
                } else if (g_player.heldEnt >= 0 && hit_rect(tx, ty, 6, 211, 72, 23)) {
                    g_input.btnThrowPressed = true;
                } else if (g_player.heldEnt < 0 && hit_rect(tx, ty, 6, 186, 72, 48)) {
                    g_input.btnUsePressed = true;
                } else if (hit_rect(tx, ty, 238, 6, 76, 32)) {
                    g_cfg.control_scheme = (g_cfg.control_scheme + 1) % CTRL_SCHEME_COUNT;
                    config_save();
                    player_show_msg(config_scheme_name(g_cfg.control_scheme), 2.5f);
                    sound_play(SND_BUTTON, 0.5f);
                } else if (hit_rect(tx, ty, 238, 42, 76, 32)) {
                    g_inPauseMenu = true;
                    s_page = PAGE_MAIN;
                    s_cursor = 0;
                    save_refresh_slots();
                    sound_play(SND_BUTTON, 0.5f);
                } else if (hit_rect(tx, ty, 158, 6, 70, 70)) {
                    g_cfg.show_minimap = !g_cfg.show_minimap;
                    config_save();
                    sound_play(SND_BUTTON, 0.4f);
                }
            }
        }
    }

    update_intro_tutorial(dt);
}

static void draw_minimap_widget(float x, float y, float size) {
    ui_rect(x - 2, y - 2, size + 4, size + 4, 0.25f, 0.65f, 0.85f, 1.0f);
    ui_set_tex(&s_mmTex);
    ui_quad(x, y, size, size, 0, 1, 1, 0, 1, 1, 1, 1);

    if (!g_map.loaded) return;
    float sc = size / (float)MM_SIZE;
    #define MM_X(wx) (x + (4.0f + ((wx) - s_mmMinX) * s_mmScale) * sc)
    #define MM_Y(wy) (y + ((float)(MM_SIZE - 5) - ((wy) - s_mmMinY) * s_mmScale) * sc)

    for (int i = 0; i < g_entCount; i++) {
        const Entity* e = &g_ents[i];
        if (!e->used || e->isTemplate || !e->enabled) continue;
        if (e->isCube) {
            float ex = MM_X(e->origin.x), ey = MM_Y(e->origin.y);
            if (ex >= x && ex <= x + size && ey >= y && ey <= y + size)
                ui_rect(ex - 2.5f, ey - 2.5f, 5, 5, 0.95f, 0.85f, 0.2f, 1.0f);
        } else if (e->kind == ENT_TRIGGER_CHANGELEVEL && e->brushModel > 0) {
            const P3SubModel* sm = &g_map.models[e->brushModel];
            Vec3 c = v3_add(e->origin, v3_mul(v3_add(sm->mn, sm->mx), 0.5f));
            float ex = MM_X(c.x), ey = MM_Y(c.y);
            if (ex >= x && ex <= x + size && ey >= y && ey <= y + size)
                ui_rect(ex - 3.0f, ey - 3.0f, 6, 6, 0.2f, 0.95f, 0.4f, 1.0f);
        }
    }
    for (int p = 0; p < 2; p++) {
        if (!g_portals[p].active) continue;
        float px = MM_X(g_portals[p].center.x), py = MM_Y(g_portals[p].center.y);
        if (px >= x && px <= x + size && py >= y && py <= y + size) {
            if (p == 0) ui_rect(px - 3, py - 3, 6, 6, 0.15f, 0.65f, 1.0f, 1.0f);
            else        ui_rect(px - 3, py - 3, 6, 6, 1.0f, 0.55f, 0.1f, 1.0f);
        }
    }
    float px = clampf(MM_X(g_player.pos.x), x + 3, x + size - 3);
    float py = clampf(MM_Y(g_player.pos.y), y + 3, y + size - 3);
    float sy = sinf(g_player.yaw * P3_DEG2RAD), cy = cosf(g_player.yaw * P3_DEG2RAD);
    ui_rect(px - 2.5f, py - 2.5f, 5, 5, 1.0f, 1.0f, 1.0f, 1.0f);
    ui_rect(px + cy * 5.0f - 1.5f, py - sy * 5.0f - 1.5f, 3, 3, 0.2f, 1.0f, 0.95f, 1.0f);
    #undef MM_X
    #undef MM_Y
}

static void draw_button(float x, float y, float w, float h, const char* label, bool active, float ar, float ag, float ab) {
    // Authentic Valve Portal 1 Source VGUI2 matte charcoal button with crisp 1px grey hairline & orange active accent
    float bgR = active ? (0.18f + ar * 0.24f) : 0.14f;
    float bgG = active ? (0.15f + ag * 0.22f) : 0.15f;
    float bgB = active ? (0.14f + ab * 0.18f) : 0.17f;
    ui_rect(x, y, w, h, bgR, bgG, bgB, 0.94f);
    ui_rect_outline(x, y, w, h, 1.0f, active ? ar : 0.42f, active ? ag : 0.45f, active ? ab : 0.49f, active ? 0.95f : 0.65f);
    if (active) {
        ui_rect(x + 1.0f, y + 1.0f, 3.0f, h - 2.0f, ar, ag, ab, 1.0f);
    }
    float sc = (w >= 96 && h >= 30 && strlen(label) <= 6) ? 2.0f : 1.0f;
    ui_text_centered(x, y, w, h, sc, active ? 0.98f : 0.90f, active ? 0.98f : 0.91f, active ? 0.98f : 0.93f, label);
}

static void format_slot_summary(int slot, char* out, size_t maxLen) {
    const SaveSlotInfo* si = save_get_slot(slot);
    const char* prefix = (slot == SAVE_SLOT_AUTOSAVE) ? "AUTOSAVE" : (slot == 1 ? "SLOT 1" : (slot == 2 ? "SLOT 2" : "SLOT 3"));
    if (si && si->valid) {
        int mins = (int)(si->playTimeSec / 60.0f);
        int secs = (int)si->playTimeSec % 60;
        snprintf(out, maxLen, "%-8s | CH %-3s | %02d:%02d", prefix, si->chamber, mins, secs);
    } else {
        snprintf(out, maxLen, "%-8s | EMPTY", prefix);
    }
}

static void draw_menu_screen(void) {
    ui_rect(0, 0, 320, 240, 0.10f, 0.11f, 0.13f, 1.0f);
    ui_rect(0, 0, 320, 26, 0.13f, 0.14f, 0.16f, 1.0f);
    ui_rect(0, 26, 320, 1, 0.96f, 0.50f, 0.08f, 0.90f);

    if (s_page == PAGE_MAIN && g_inTitleScreen) {
        ui_text_centered(0, 0, 320, 26, 1.0f, 0.92f, 0.93f, 0.95f, "PORTAL");

        int latest = save_find_latest_slot();
        char contLbl[40];
        if (latest >= 0) {
            const SaveSlotInfo* si = save_get_slot(latest);
            snprintf(contLbl, sizeof(contLbl), "CONTINUE  (CH %s)", si ? si->chamber : "00");
        } else {
            snprintf(contLbl, sizeof(contLbl), "CONTINUE  (NEW GAME)");
        }
        const char* items[7] = {
            contLbl,
            "NEW GAME",
            "LOAD GAME",
            "CHAMBER SELECT",
            "OPTIONS",
            "CREDITS  (STILL ALIVE)",
            "EXIT"
        };
        for (int i = 0; i < 7; i++) {
            bool sel = (s_cursor == i);
            float ar = (i == 6) ? 0.85f : 0.96f;
            float ag = (i == 6) ? 0.34f : 0.50f;
            float ab = (i == 6) ? 0.24f : 0.08f;
            draw_button(32, 32 + i * 29, 256, 24, items[i], sel, ar, ag, ab);
        }
    } else if (s_page == PAGE_MAIN && g_inPauseMenu) {
        char hdr[48];
        snprintf(hdr, sizeof(hdr), "PAUSED  -  CHAMBER %s", g_map.chamberLabel);
        ui_text_centered(0, 0, 320, 26, 1.0f, 0.92f, 0.93f, 0.95f, hdr);

        const char* items[6] = {
            "RESUME GAME",
            "RESET CHAMBER",
            "SAVE GAME",
            "LOAD GAME",
            "OPTIONS",
            "SAVE & EXIT"
        };
        for (int i = 0; i < 6; i++) {
            bool sel = (s_cursor == i);
            float ar = (i == 5) ? 0.85f : 0.96f;
            float ag = (i == 5) ? 0.34f : 0.50f;
            float ab = (i == 5) ? 0.24f : 0.08f;
            draw_button(36, 34 + i * 32, 248, 27, items[i], sel, ar, ag, ab);
        }
    } else if (s_page == PAGE_OPTIONS) {
        draw_button(6, 3, 66, 20, "< BACK", false, 0.96f, 0.50f, 0.08f);
        ui_text_centered(72, 0, 248, 26, 1.0f, 0.92f, 0.93f, 0.95f, "OPTIONS");

        char lines[12][64];
        snprintf(lines[0], 64, "Controls: %s", config_scheme_name(g_cfg.control_scheme));
        snprintf(lines[1], 64, "Look Sensitivity: %.1fx", g_cfg.sensitivity);
        snprintf(lines[2], 64, "Invert Y (ABXY/Touch/Stick): %s", g_cfg.invert_y ? "ON" : "OFF");
        snprintf(lines[3], 64, "Gyro Invert X (Gyro Only):   %s", g_cfg.gyro_invert_x ? "ON" : "OFF");
        snprintf(lines[4], 64, "Gyro Invert Y (Gyro Only):   %s", g_cfg.gyro_invert_y ? "ON" : "OFF");
        snprintf(lines[5], 64, "See-Through Portals: %s", g_cfg.portal_views ? "ON" : "OFF");
        snprintf(lines[6], 64, "3D Stereo Depth: %.2fx", g_cfg.stereo_depth);
        snprintf(lines[7], 64, "Target Frame Rate: %d FPS", g_cfg.target_fps == 60 ? 60 : 30);
        snprintf(lines[8], 64, "Bottom Screen Minimap: %s", g_cfg.show_minimap ? "ON" : "OFF");
        snprintf(lines[9], 64, "Show FPS Counter: %s", g_cfg.show_fps ? "ON" : "OFF");
        snprintf(lines[10], 64, "Dialogue Subtitles: %s", g_cfg.subtitles ? "ON" : "OFF");
        snprintf(lines[11], 64, "Death Respawn: %s", g_cfg.death_mode ? "LAST SAVE" : "SAFE SPOT");

        for (int i = 0; i < 12; i++) {
            float y = 28.0f + i * 16.0f;
            bool sel = (i == s_cursor);
            if (sel) ui_rect(4, y, 312, 15, 0.38f, 0.21f, 0.08f, 0.95f);
            ui_text(10, y + 4, 1.0f, sel ? 1.0f : 0.84f, sel ? 0.96f : 0.86f, sel ? 0.90f : 0.89f, 1.0f, lines[i]);
        }
        ui_rect(0, 222, 320, 18, 0.08f, 0.09f, 0.11f, 1.0f);
        ui_text(6, 227, 1.0f, 0.72f, 0.74f, 0.78f, 1.0f, config_scheme_desc(g_cfg.control_scheme));
    } else if (s_page == PAGE_SAVE_SLOTS) {
        draw_button(6, 3, 66, 20, "< BACK", false, 0.96f, 0.50f, 0.08f);
        ui_text_centered(72, 0, 248, 26, 1.0f, 0.92f, 0.93f, 0.95f, "SAVE GAME");

        // Show Autosave status (read-only info bar)
        char autoTxt[64];
        format_slot_summary(SAVE_SLOT_AUTOSAVE, autoTxt, sizeof(autoTxt));
        ui_rect(16, 36, 288, 30, 0.13f, 0.14f, 0.16f, 1.0f);
        ui_rect_outline(16, 36, 288, 30, 1.0f, 0.42f, 0.45f, 0.49f, 0.65f);
        ui_text(24, 47, 1.0f, 0.76f, 0.78f, 0.82f, 1.0f, autoTxt);

        for (int s = 1; s <= 3; s++) {
            char lbl[64];
            format_slot_summary(s, lbl, sizeof(lbl));
            draw_button(16, 78 + (s - 1) * 46, 288, 39, lbl, s_cursor == s, 0.96f, 0.50f, 0.08f);
        }
        ui_text_centered(0, 220, 320, 16, 1.0f, 0.65f, 0.67f, 0.70f, "TAP A SLOT TO SAVE PROGRESS");
    } else if (s_page == PAGE_LOAD_SLOTS) {
        draw_button(6, 3, 66, 20, "< BACK", false, 0.96f, 0.50f, 0.08f);
        ui_text_centered(72, 0, 248, 26, 1.0f, 0.92f, 0.93f, 0.95f, "LOAD GAME");

        for (int s = 0; s < 4; s++) {
            const SaveSlotInfo* si = save_get_slot(s);
            char lbl[64];
            format_slot_summary(s, lbl, sizeof(lbl));
            bool valid = (si && si->valid);
            float ar = valid ? 0.96f : 0.36f;
            float ag = valid ? 0.50f : 0.38f;
            float ab = valid ? 0.08f : 0.41f;
            draw_button(16, 36 + s * 46, 288, 39, lbl, s_cursor == s && valid, ar, ag, ab);
        }
    } else if (s_page == PAGE_CHAMBERS_UNLOCKED || s_page == PAGE_CHAMBERS_MASTER) {
        bool master = (s_page == PAGE_CHAMBERS_MASTER);
        draw_button(6, 3, 66, 20, "< BACK", false, 0.96f, 0.50f, 0.08f);
        ui_text_centered(72, 0, 248, 26, 1.0f, 0.92f, 0.93f, 0.95f,
                         master ? "MASTER CHAMBER SELECT" : "UNLOCKED CHAMBERS");
        for (int i = 0; i < g_mapCount && i < 18; i++) {
            int col = i % 3, row = i / 3;
            float bx = 8 + col * 103, by = 32 + row * 33;
            bool unlocked = master || save_is_map_unlocked(g_mapList[i].name);
            char lbl[24];
            if (unlocked) snprintf(lbl, sizeof(lbl), "CH %s", g_mapList[i].chamber);
            else          snprintf(lbl, sizeof(lbl), "LOCKED");
            float ar = unlocked ? 0.96f : 0.30f;
            float ag = unlocked ? 0.50f : 0.32f;
            float ab = unlocked ? 0.08f : 0.34f;
            draw_button(bx, by, 97, 28, lbl, (i == s_cursor && unlocked), ar, ag, ab);
        }
    } else if (s_page == PAGE_CHEATS) {
        draw_button(6, 3, 66, 20, "< BACK", false, 0.96f, 0.50f, 0.08f);
        ui_text_centered(72, 0, 248, 26, 1.0f, 0.96f, 0.54f, 0.14f, "APERTURE DEV / CHEATS");
        char gunLbl[48];
        snprintf(gunLbl, sizeof(gunLbl), "UNLOCK DUAL PORTAL GUN: %s", g_cfg.auto_dual_portal ? "ON" : "OFF");
        draw_button(24, 54,  272, 36, gunLbl, s_cursor == 0, 0.96f, 0.50f, 0.08f);
        draw_button(24, 98,  272, 36, "MASTER CHAMBER SELECT (ALL 18)", s_cursor == 1, 0.96f, 0.50f, 0.08f);
        draw_button(24, 142, 272, 36, "RETURN", s_cursor == 2, 0.55f, 0.58f, 0.62f);
        ui_text_centered(0, 208, 320, 16, 1.0f, 0.65f, 0.67f, 0.70f, "COMBO: START + SELECT + R");
    }

    if (s_statusFlashTimer > 0.0f && s_statusFlash[0]) {
        ui_rect(12, 218, 296, 18, 0.12f, 0.13f, 0.15f, 0.95f);
        ui_rect_outline(12, 218, 296, 18, 1.0f, 0.96f, 0.50f, 0.08f, 0.90f);
        ui_text_centered(12, 218, 296, 18, 1.0f, 0.94f, 0.95f, 0.96f, s_statusFlash);
    }
}

static void draw_aperture_info_panel(float x, float y, float w, float h) {
    ui_rect(x, y, w, h, 0.13f, 0.14f, 0.16f, 1.0f);
    ui_rect_outline(x, y, w, h, 1.0f, 0.42f, 0.45f, 0.49f, 0.70f);
    ui_rect(x + 1, y + 1, w - 2, 18, 0.17f, 0.18f, 0.20f, 1.0f);
    ui_text(x + 8, y + 6, 1.0f, 0.96f, 0.54f, 0.14f, 1.0f, "APERTURE TEST INFO");

    int cubes = 0, fizz = 0, turrets = 0;
    for (int i = 0; i < g_entCount; i++) {
        if (!g_ents[i].used || g_ents[i].isTemplate) continue;
        if (g_ents[i].isCube) cubes++;
        else if (g_ents[i].kind == ENT_TRIGGER_CLEANSER) fizz++;
        else if (g_ents[i].kind == ENT_TURRET) turrets++;
    }
    char l1[32], l2[32], l3[32];
    snprintf(l1, sizeof(l1), "CUBES:   %d", cubes);
    snprintf(l2, sizeof(l2), "FIZZLERS:%d", fizz);
    snprintf(l3, sizeof(l3), "TURRETS: %d", turrets);
    ui_text(x + 10, y + 28, 1.0f, 0.90f, 0.91f, 0.93f, 1.0f, l1);
    ui_text(x + 10, y + 42, 1.0f, 0.80f, 0.82f, 0.85f, 1.0f, l2);
    ui_text(x + 10, y + 56, 1.0f, 0.96f, 0.62f, 0.34f, 1.0f, l3);

    ui_text(x + 10, y + 76, 1.0f, 0.74f, 0.76f, 0.80f, 1.0f, config_scheme_name(g_cfg.control_scheme));
    ui_rect(x + 8, y + h - 26, w - 16, 18, 0.19f, 0.20f, 0.23f, 1.0f);
    ui_rect_outline(x + 8, y + h - 26, w - 16, 18, 1.0f, 0.42f, 0.45f, 0.49f, 0.65f);
    ui_text_centered(x + 8, y + h - 26, w - 16, 18, 1.0f, 0.88f, 0.90f, 0.92f, "TAP FOR MINIMAP");
}

// Compute current visible terminal page lines & active ASCII art index at time t
static void credits_eval_state(float t, char outLines[24][64], int* outLineCount, int* outArtIdx) {
    *outLineCount = 1;
    outLines[0][0] = 0;
    *outArtIdx = 0;
    if (!s_cred.loaded) return;

    float cur = 0.0f;
    int lineIdx = 0;
    for (int i = 0; i < s_cred.numLyrics; i++) {
        const CreditLyric* cl = &s_cred.lyrics[i];
        if (t < cur) break;

        if (cl->artIdx > 0 && cl->artIdx <= s_cred.numArts) {
            *outArtIdx = cl->artIdx;
        }

        float elapsed = t - cur;
        float frac = (cl->dur > 0.001f) ? (elapsed / cl->dur) : 1.0f;
        if (frac > 1.0f) frac = 1.0f;
        bool done = (elapsed >= cl->dur);

        if (cl->flags & 2) {
            // CLEAR_PAGE (&)
            lineIdx = 0;
            outLines[0][0] = 0;
        } else if (cl->flags & 4) {
            // NEWLINE_ONLY (^)
            if (done) {
                if (lineIdx < 23) {
                    lineIdx++;
                    outLines[lineIdx][0] = 0;
                } else {
                    memmove(outLines[0], outLines[1], 23 * 64);
                    outLines[23][0] = 0;
                }
            }
        } else if (!(cl->flags & 8)) {
            // Typed text segment
            int fullLen = (int)strlen(cl->text);
            int showLen = done ? fullLen : (int)(frac * (float)fullLen + 0.001f);
            if (showLen > fullLen) showLen = fullLen;
            int curLen = (int)strlen(outLines[lineIdx]);
            int copyLen = showLen;
            if (curLen + copyLen > 62) copyLen = 62 - curLen;
            if (copyLen > 0) {
                memcpy(outLines[lineIdx] + curLen, cl->text, (size_t)copyLen);
                outLines[lineIdx][curLen + copyLen] = 0;
            }
            if (done && !(cl->flags & 1)) {
                if (lineIdx < 23) {
                    lineIdx++;
                    outLines[lineIdx][0] = 0;
                } else {
                    memmove(outLines[0], outLines[1], 23 * 64);
                    outLines[23][0] = 0;
                }
            }
        }

        cur += cl->dur;
        if (!done) break;
    }
    *outLineCount = lineIdx + 1;
}

static void draw_credits_bottom(void) {
    // Deep amber CRT background
    ui_rect(0, 0, 320, 240, 0.03f, 0.02f, 0.005f, 1.0f);

    static char s_evalLines[24][64];
    int lineCount = 0, artIdx = 0;
    credits_eval_state(g_creditsTime, s_evalLines, &lineCount, &artIdx);

    // Top panel: Live 40x20 Portal ASCII Art rendered at exact 1:1 square aspect ratio
    // (4px col step x 8px row step = 160x160px, matching PC Portal's 1:2 monospace terminal cells!)
    ui_rect_outline(8, 3, 304, 165, 1.0f, 0.85f, 0.56f, 0.08f, 0.90f);
    if (s_cred.loaded && artIdx >= 1 && artIdx <= s_cred.numArts) {
        const char (*art)[44] = s_cred.arts[artIdx - 1];
        for (int r = 0; r < CRED_ART_LINES; r++) {
            if (art[r][0]) {
                ui_text_cell(80.0f, 6.0f + (float)r * 8.0f, 3.6f, 7.0f, 4.0f,
                             1.0f, 0.72f, 0.10f, 0.96f, art[r]);
            }
        }
    } else if (!s_cred.loaded) {
        ui_text_centered(12, 46, 296, 20, 2.0f, 1.0f, 0.72f, 0.10f, "STILL ALIVE");
        ui_text_centered(12, 82, 296, 14, 1.0f, 0.95f, 0.68f, 0.18f,
                         s_credSongFound ? "NOW PLAYING: PORTAL OUTRO THEME" : "AUDIO FILE NOT FOUND ON SD");
        ui_text_centered(12, 108, 296, 14, 1.0f, 0.72f, 0.50f, 0.14f, "COPY credits.p3c TO SD FOR");
        ui_text_centered(12, 122, 296, 14, 1.0f, 0.72f, 0.50f, 0.14f, "LIVE LYRICS & ASCII ART");
    } else {
        // Pre-logo standby indicator
        ui_text_centered(12, 76, 296, 16, 1.0f, 0.65f, 0.44f, 0.08f, "APERTURE SCIENCE TERMINAL v2.07");
    }

    // Middle panel: Smoothly scrolling Valve personnel credits (OutroCreditsNames)
    ui_rect_outline(8, 171, 304, 43, 1.0f, 0.85f, 0.56f, 0.08f, 0.85f);
    if (s_cred.loaded && s_cred.numNames > 0) {
        float tScroll = g_creditsTime - s_cred.songStart;
        float scrollFrac = (tScroll > 0.0f && s_cred.scrollTime > 1.0f) ? (tScroll / s_cred.scrollTime) : 0.0f;
        if (scrollFrac > 1.0f) scrollFrac = 1.0f;
        float fIdx = scrollFrac * (float)(s_cred.numNames > 4 ? s_cred.numNames - 4 : 0);
        int baseIdx = (int)fIdx;
        float sub = fIdx - (float)baseIdx;
        for (int row = 0; row < 5; row++) {
            int ni = baseIdx + row;
            if (ni < 0 || ni >= s_cred.numNames) continue;
            float ry = 173.0f + ((float)row - sub) * 9.0f;
            if (ry < 171.0f || ry > 206.0f) continue;
            float alpha = 1.0f;
            if (ry < 177.0f) alpha = clampf((ry - 171.0f) / 6.0f, 0.15f, 1.0f);
            else if (ry > 200.0f) alpha = clampf((207.0f - ry) / 7.0f, 0.15f, 1.0f);
            ui_text(16.0f, ry, 1.0f, 1.0f, 0.74f, 0.16f, alpha, s_cred.names[ni]);
        }
    } else {
        ui_text_centered(12, 184, 296, 16, 1.0f, 0.90f, 0.62f, 0.14f, "PORTAL  -  APERTURE LABORATORIES");
    }

    // Footer bar: song progress + timer + EXIT touch button
    float songStart = s_cred.loaded ? s_cred.songStart : 0.0f;
    float songPos = g_creditsTime - songStart;
    if (songPos < 0.0f) songPos = 0.0f;
    if (songPos > s_credSongDur) songPos = s_credSongDur;
    float pFrac = (s_credSongDur > 1.0f) ? clampf(songPos / s_credSongDur, 0.0f, 1.0f) : 0.0f;

    int curM = (int)songPos / 60, curS = (int)songPos % 60;
    int totM = (int)s_credSongDur / 60, totS = (int)s_credSongDur % 60;
    char tbuf[40];
    snprintf(tbuf, sizeof(tbuf), "STILL ALIVE %02d:%02d/%02d:%02d", curM, curS, totM, totS);
    ui_text(10.0f, 218.0f, 1.0f, 1.0f, 0.76f, 0.18f, 0.95f, tbuf);
    ui_rect(10.0f, 229.0f, 198.0f, 5.0f, 0.18f, 0.12f, 0.02f, 1.0f);
    ui_rect(10.0f, 229.0f, 198.0f * pFrac, 5.0f, 1.0f, 0.70f, 0.10f, 1.0f);

    ui_rect(218.0f, 217.0f, 94.0f, 18.0f, 0.22f, 0.14f, 0.02f, 1.0f);
    ui_rect_outline(218.0f, 217.0f, 94.0f, 18.0f, 1.0f, 1.0f, 0.70f, 0.12f, 0.95f);
    ui_text_centered(218.0f, 217.0f, 94.0f, 18.0f, 1.0f, 1.0f, 0.80f, 0.25f, "B/START EXIT");
}

void ui_draw_bottom(C3D_RenderTarget* target, float fps) {
    C3D_FrameDrawOn(target);
    C3D_RenderTargetClear(target, C3D_CLEAR_ALL, g_inCredits ? 0x060401FF : 0x141A21FF, 0);
    render_begin_ui(320.0f, 240.0f);
    s_uiCurTex = NULL;

    if (g_inCredits) {
        draw_credits_bottom();
        ui_flush();
        return;
    }

    if (g_inTitleScreen || g_inPauseMenu) {
        draw_menu_screen();
        ui_flush();
        return;
    }

    ui_rect(0, 0, 320, 240, 0.10f, 0.11f, 0.13f, 1.0f);

    if (!is_touch_cam_scheme()) {
        // === LEFT TOP: APERTURE CHAMBER BADGE ===
        ui_rect(8, 8, 154, 130, 0.90f, 0.91f, 0.92f, 1.0f);
        ui_rect(8, 8, 154, 20, 0.13f, 0.14f, 0.16f, 1.0f);
        ui_text(14, 14, 1.0f, 0.92f, 0.93f, 0.95f, 1.0f, "APERTURE CHAMBER");
        ui_text(22, 34, 5.0f, 0.10f, 0.11f, 0.13f, 1.0f, g_map.chamberLabel);

        bool lastBlue = (g_lastFiredPortal == 0 && g_portals[0].active);
        bool lastOrng = (g_lastFiredPortal == 1 && g_portals[1].active);
        ui_rect(14, 76, 68, 15, g_portals[0].active ? 0.12f : 0.72f, g_portals[0].active ? 0.58f : 0.76f, g_portals[0].active ? 1.0f : 0.80f, 1.0f);
        ui_rect(88, 76, 68, 15, g_portals[1].active ? 1.0f : 0.72f, g_portals[1].active ? 0.48f : 0.76f, g_portals[1].active ? 0.08f : 0.80f, 1.0f);
        if (lastBlue) ui_rect_outline(13, 75, 70, 17, 2.0f, 0.05f, 0.12f, 0.22f, 1.0f);
        if (lastOrng) ui_rect_outline(87, 75, 70, 17, 2.0f, 0.20f, 0.08f, 0.02f, 1.0f);
        ui_text_centered(14, 76, 68, 15, 1.0f, lastBlue ? 1.0f : 0.08f, lastBlue ? 1.0f : 0.08f, lastBlue ? 1.0f : 0.10f,
                         g_player.canBlue ? (lastBlue ? "*L:BLUE*" : "L:BLUE") : "LOCKED");
        ui_text_centered(88, 76, 68, 15, 1.0f, lastOrng ? 1.0f : 0.08f, lastOrng ? 1.0f : 0.08f, lastOrng ? 1.0f : 0.10f,
                         g_player.canOrange ? (lastOrng ? "*R:ORNG*" : "R:ORNG") : "LOCKED");

        // Dedicated Last-Fired Portal indicator strip + FPS / Hint bar
        ui_rect(12, 95, 146, 39, 0.14f, 0.18f, 0.23f, 1.0f);
        if (lastBlue) {
            ui_rect(14, 97, 142, 14, 0.08f, 0.46f, 0.88f, 1.0f);
            ui_rect_outline(14, 97, 142, 14, 1.0f, 0.75f, 0.94f, 1.0f, 1.0f);
            ui_text_centered(14, 97, 142, 14, 1.0f, 1.0f, 1.0f, 1.0f, "LAST FIRED: BLUE");
        } else if (lastOrng) {
            ui_rect(14, 97, 142, 14, 0.92f, 0.42f, 0.06f, 1.0f);
            ui_rect_outline(14, 97, 142, 14, 1.0f, 1.0f, 0.90f, 0.65f, 1.0f);
            ui_text_centered(14, 97, 142, 14, 1.0f, 1.0f, 1.0f, 1.0f, "LAST FIRED: ORANGE");
        } else {
            ui_rect(14, 97, 142, 14, 0.19f, 0.23f, 0.28f, 1.0f);
            ui_text_centered(14, 97, 142, 14, 1.0f, 0.62f, 0.70f, 0.78f, "LAST FIRED: NONE");
        }
        char info[48];
        snprintf(info, sizeof(info), "%.0f FPS | 3D:%s", fps, osGet3DSliderState() > 0.02f ? "ON" : "OFF");
        ui_text(18, 114, 1.0f, 0.78f, 0.92f, 1.0f, 1.0f, info);
        ui_text(18, 124, 1.0f, 0.72f, 0.84f, 0.94f, 1.0f,
                g_cfg.control_scheme == CTRL_GYRO ? "A:JMP B:CRC X:USE" : "START: PAUSE MENU");

        // === RIGHT TOP: APERTURE INFO PANEL (OR OPTIONAL MINIMAP) ===
        if (g_cfg.show_minimap) draw_minimap_widget(174, 8, 134);
        else                    draw_aperture_info_panel(174, 8, 138, 130);

        // === BOTTOM HALF: ACTION BUTTONS (Gyro mode includes dedicated RESET VIEW button!) ===
        if (g_cfg.control_scheme == CTRL_GYRO) {
            draw_button(8, 146, 102, 42, "JUMP", false, 0.96f, 0.50f, 0.08f);
            draw_button(8, 192, 102, 40, "RESET VIEW", false, 0.96f, 0.50f, 0.08f);
        } else {
            draw_button(8, 146, 102, 86, "JUMP", false, 0.96f, 0.50f, 0.08f);
        }
        draw_button(116, 146, 94, 42, g_player.crouched ? "CROUCH*" : "CROUCH", g_player.crouched, 0.96f, 0.50f, 0.08f);
        if (g_player.heldEnt >= 0) {
            draw_button(116, 192, 45, 40, "DROP", true, 0.96f, 0.50f, 0.08f);
            draw_button(165, 192, 45, 40, "THROW", true, 0.96f, 0.50f, 0.08f);
        } else {
            draw_button(116, 192, 94, 40, "USE/GRAB", false, 0.96f, 0.50f, 0.08f);
        }
        draw_button(216, 146, 96, 42, "CONTROLS", false, 0.96f, 0.50f, 0.08f);
        draw_button(216, 192, 96, 40, "MENU", false, 0.96f, 0.50f, 0.08f);
    } else {
        ui_rect(6, 6, 144, 70, 0.90f, 0.92f, 0.94f, 1.0f);
        ui_text(12, 10, 1.0f, 0.15f, 0.22f, 0.28f, 1.0f, "CHAMBER");
        ui_text(14, 24, 4.0f, 0.10f, 0.12f, 0.16f, 1.0f, g_map.chamberLabel);
        char sline[32];
        snprintf(sline, sizeof(sline), "%.0fFPS", fps);
        ui_text(102, 10, 1.0f, 0.15f, 0.45f, 0.75f, 1.0f, sline);
        bool lastBlue = (g_lastFiredPortal == 0 && g_portals[0].active);
        bool lastOrng = (g_lastFiredPortal == 1 && g_portals[1].active);
        ui_rect(96, 26, 48, 18, g_portals[0].active ? 0.12f : 0.65f, g_portals[0].active ? 0.58f : 0.68f, g_portals[0].active ? 1.0f : 0.72f, 1.0f);
        ui_rect(96, 48, 48, 18, g_portals[1].active ? 1.0f : 0.65f, g_portals[1].active ? 0.48f : 0.68f, g_portals[1].active ? 0.08f : 0.72f, 1.0f);
        if (lastBlue) ui_rect_outline(95, 25, 50, 20, 2.0f, 0.04f, 0.10f, 0.18f, 1.0f);
        if (lastOrng) ui_rect_outline(95, 47, 50, 20, 2.0f, 0.18f, 0.08f, 0.02f, 1.0f);
        ui_text_centered(96, 26, 48, 18, 1.0f, lastBlue ? 1.0f : 0.10f, lastBlue ? 1.0f : 0.12f, lastBlue ? 1.0f : 0.14f,
                         lastBlue ? ">BLUE" : "BLUE");
        ui_text_centered(96, 48, 48, 18, 1.0f, lastOrng ? 1.0f : 0.10f, lastOrng ? 1.0f : 0.12f, lastOrng ? 1.0f : 0.14f,
                         lastOrng ? ">ORNG" : "ORNG");

        if (g_cfg.show_minimap) draw_minimap_widget(158, 6, 70);
        else {
            ui_rect(158, 6, 70, 70, 0.12f, 0.15f, 0.19f, 1.0f);
            ui_rect_outline(158, 6, 70, 70, 2.0f, 0.25f, 0.60f, 0.80f, 1.0f);
            ui_text_centered(158, 6, 70, 70, 1.0f, 0.75f, 0.88f, 1.0f, "MAP OFF");
        }
        draw_button(238, 6,  76, 32, "CTRL", false, 0.96f, 0.50f, 0.08f);
        draw_button(238, 42, 76, 32, "MENU", false, 0.96f, 0.50f, 0.08f);

        draw_button(6, 84,  72, 48, "JUMP", false, 0.96f, 0.50f, 0.08f);
        draw_button(6, 136, 72, 46, "CROUCH", g_player.crouched, 0.96f, 0.50f, 0.08f);
        if (g_player.heldEnt >= 0) {
            draw_button(6, 186, 72, 22, "DROP", true, 0.96f, 0.50f, 0.08f);
            draw_button(6, 211, 72, 23, "THROW", true, 0.96f, 0.50f, 0.08f);
        } else {
            draw_button(6, 186, 72, 48, "USE", false, 0.96f, 0.50f, 0.08f);
        }

        ui_rect(84, 84, 230, 150, 0.13f, 0.14f, 0.16f, 1.0f);
        ui_rect_outline(84, 84, 230, 150, 1.0f, 0.42f, 0.45f, 0.49f, 0.70f);
        ui_rect(198, 114, 2, 90, 0.24f, 0.26f, 0.29f, 1.0f);
        ui_rect(134, 158, 130, 2, 0.24f, 0.26f, 0.29f, 1.0f);
        ui_text_centered(84, 92, 230, 18, 1.0f, 0.70f, 0.72f, 0.76f, "DRAG HERE TO LOOK");
    }

    ui_flush();
}

void ui_draw_top_title(float timeSec) {
    (void)timeSec;
    static P3Tex* s_logoTex = NULL;
    static P3Tex* s_bgTex = NULL;
    static bool s_triedTitleTex = false;
    if (!s_triedTitleTex) {
        s_triedTitleTex = true;
        s_logoTex = tex_load("portal_logo");
        if (s_logoTex) {
            s_logoTex->pinned = true;
            C3D_TexSetWrap(&s_logoTex->tex, GPU_CLAMP_TO_EDGE, GPU_CLAMP_TO_EDGE);
        }
        s_bgTex = tex_load("menu_bg1");
        if (s_bgTex) {
            s_bgTex->pinned = true;
            C3D_TexSetWrap(&s_bgTex->tex, GPU_CLAMP_TO_EDGE, GPU_CLAMP_TO_EDGE);
        }
    }

    render_begin_ui(400.0f, 240.0f);
    s_uiCurTex = NULL;

    // If no 3D background map is loaded, show Portal's real console background1_widescreen.vtf
    if (!g_map.loaded && s_bgTex && s_bgTex->loaded) {
        ui_set_tex(&s_bgTex->tex);
        ui_quad(0.0f, 0.0f, 400.0f, 240.0f, 0.0f, 1.0f, 1.0f, 0.0f, 1.0f, 1.0f, 1.0f, 1.0f);
    }

    // Authentic Portal PC main menu: clean Valve Portal logo over the live 3D chamber backdrop
    if (s_logoTex && s_logoTex->loaded) {
        ui_set_tex(&s_logoTex->tex);
        ui_quad(22.0f, 18.0f, 210.0f, 105.0f, 0.0f, 1.0f, 1.0f, 0.0f, 1.0f, 1.0f, 1.0f, 1.0f);
    }

    ui_flush();
}

void ui_draw_top_hud(float fps) {
    render_begin_ui(400.0f, 240.0f);
    s_uiCurTex = NULL;

    if (g_inCredits) {
        // Authentic Aperture Science Amber CRT Terminal (Top Screen: Live Synced Lyrics!)
        ui_rect(0, 0, 400, 240, 0.03f, 0.02f, 0.005f, 1.0f);
        ui_rect_outline(6, 6, 388, 228, 2.0f, 0.95f, 0.64f, 0.08f, 0.95f);
        ui_rect_outline(10, 10, 380, 220, 1.0f, 0.55f, 0.36f, 0.05f, 0.80f);

        if (s_cred.loaded) {
            static char s_topLines[24][64];
            int lineCount = 0, artIdx = 0;
            credits_eval_state(g_creditsTime, s_topLines, &lineCount, &artIdx);
            int maxVis = 22;
            int startLine = (lineCount > maxVis) ? (lineCount - maxVis) : 0;
            float baseX = 16.0f, baseY = 16.0f;
            for (int i = startLine; i < lineCount; i++) {
                float y = baseY + (float)(i - startLine) * 9.5f;
                if (s_topLines[i][0]) {
                    ui_text(baseX, y, 1.0f, 1.0f, 0.72f, 0.10f, 1.0f, s_topLines[i]);
                }
            }
            // Blinking CRT cursor at active typing position
            if (((int)(g_creditsTime * 3.3f) & 1) == 0 && lineCount > 0) {
                int last = lineCount - 1;
                float cx = baseX + (float)strlen(s_topLines[last]) * 6.0f;
                float cy = baseY + (float)(last - startLine) * 9.5f;
                if (cx < 382.0f && cy < 222.0f) {
                    ui_rect(cx, cy, 5.0f, 7.0f, 1.0f, 0.78f, 0.16f, 0.95f);
                }
            }
        } else {
            ui_text_centered(0, 26, 400, 24, 2.0f, 1.0f, 0.72f, 0.12f, "APERTURE SCIENCE");
            ui_text_centered(0, 62, 400, 16, 1.0f, 1.0f, 0.80f, 0.25f, "END CREDITS  -  STILL ALIVE");
            ui_text_centered(0, 108, 400, 16, 1.0f, 0.95f, 0.72f, 0.20f,
                             s_credSongFound ? "PLAYING FULL OUTRO TRACK FROM SD CARD" : "MISSING music/portal_still_alive.p3b");
            ui_text_centered(0, 188, 400, 16, 1.0f, 0.85f, 0.65f, 0.25f, "PRESS B OR START TO RETURN TO TITLE");
        }
        ui_flush();
        return;
    }

    // Clean PAUSED screen on top screen when pause menu is open!
    if (g_inPauseMenu) {
        ui_rect(0, 0, 400, 240, 0.05f, 0.06f, 0.07f, 0.65f);
        ui_rect(90, 74, 220, 92, 0.11f, 0.12f, 0.14f, 0.94f);
        ui_rect_outline(90, 74, 220, 92, 1.0f, 0.45f, 0.48f, 0.52f, 0.85f);
        ui_rect(91, 75, 218, 2, 0.96f, 0.50f, 0.08f, 0.95f);
        ui_text_centered(90, 90, 220, 32, 4.0f, 0.94f, 0.95f, 0.96f, "PAUSED");
        char chInfo[48];
        snprintf(chInfo, sizeof(chInfo), "TEST CHAMBER %s", g_map.chamberLabel);
        ui_text_centered(90, 134, 220, 16, 1.0f, 0.78f, 0.80f, 0.84f, chInfo);
        ui_flush();
        return;
    }

    // Chell wake-up fade (relaxation vault eyes opening)
    if (g_wakeupTimer > 0.0f) {
        float fade = clampf((g_wakeupTimer - 1.1f) / 1.3f, 0.0f, 1.0f);
        if (fade > 0.01f) ui_rect(0, 0, 400, 240, 0.0f, 0.0f, 0.0f, fade);
    }

    // Authentic HL2/Portal Death Screen overlay: crimson tint only (NO death text!), waits for player input
    if (g_player.dead) {
        float u = clampf(1.0f - g_player.deathTimer / 0.75f, 0.0f, 1.0f);
        ui_rect(0, 0, 400, 240, 0.50f * (1.0f - u * 0.45f), 0.02f, 0.02f, 0.28f + u * 0.42f);
        ui_flush();
        return;
    }

    // Ending cutscene overlay: hide crosshair/HUD during parking lot & cake room, render white/black fades!
    if (g_endingPhase != END_NONE) {
        if (g_endingFade > 0.005f) {
            ui_rect(0, 0, 400, 240, 1.0f, 1.0f, 1.0f, clampf(g_endingFade, 0.0f, 1.0f));
        } else if (g_endingFade < -0.005f) {
            ui_rect(0, 0, 400, 240, 0.0f, 0.0f, 0.0f, clampf(-g_endingFade, 0.0f, 1.0f));
        }
        ui_flush();
        return;
    }

    // Neurotoxin green gas atmospheric haze when GLaDOS floods the chamber
    if (g_neurotoxinActive) {
        float prog = clampf(1.0f - (g_neurotoxinTimer / (g_neurotoxinMaxTime > 1.0f ? g_neurotoxinMaxTime : 360.0f)), 0.0f, 1.0f);
        float a = 0.08f + prog * 0.26f;
        ui_rect(0, 0, 400, 240, 0.24f, 0.72f, 0.14f, a * 0.45f);
        ui_rect(0, 0, 400, 18, 0.22f, 0.78f, 0.12f, a);
        ui_rect(0, 222, 400, 18, 0.22f, 0.78f, 0.12f, a);
    }

    // Portal-style crosshair at center (200, 120) with clear Portalable vs Non-Portalable surface feedback!
    float cx = 200.0f, cy = 120.0f;
    if (g_player.hasPortalGun) {
        bool valid = g_aimPortalable;
        if (valid) {
            // PORTALABLE SURFACE: bright crisp white center reticle + 4 sharp targeting pips + vivid solid brackets
            ui_rect(cx - 1.5f, cy - 1.5f, 3.0f, 3.0f, 1.0f, 1.0f, 1.0f, 0.98f);
            ui_rect(cx - 0.5f, cy - 6.0f, 1.0f, 3.0f, 1.0f, 1.0f, 1.0f, 0.85f);
            ui_rect(cx - 0.5f, cy + 3.0f, 1.0f, 3.0f, 1.0f, 1.0f, 1.0f, 0.85f);
            ui_rect(cx - 6.0f, cy - 0.5f, 3.0f, 1.0f, 1.0f, 1.0f, 1.0f, 0.85f);
            ui_rect(cx + 3.0f, cy - 0.5f, 3.0f, 1.0f, 1.0f, 1.0f, 1.0f, 0.85f);

            float ba = g_player.canBlue ? (g_portals[0].active ? 1.0f : 0.88f) : 0.18f;
            ui_rect(cx - 12, cy - 8, 3, 16, 0.12f, 0.72f, 1.0f, ba);
            ui_rect(cx - 12, cy - 8, 7, 2,  0.12f, 0.72f, 1.0f, ba);
            ui_rect(cx - 12, cy + 6, 7, 2,  0.12f, 0.72f, 1.0f, ba);
            if (g_portals[0].active) ui_rect(cx - 9, cy - 5, 2, 10, 0.45f, 0.90f, 1.0f, 0.85f);

            float oa = g_player.canOrange ? (g_portals[1].active ? 1.0f : 0.88f) : 0.18f;
            ui_rect(cx + 9, cy - 8, 3, 16, 1.0f, 0.56f, 0.10f, oa);
            ui_rect(cx + 5, cy - 8, 7, 2,  1.0f, 0.56f, 0.10f, oa);
            ui_rect(cx + 5, cy + 6, 7, 2,  1.0f, 0.56f, 0.10f, oa);
            if (g_portals[1].active) ui_rect(cx + 7, cy - 5, 2, 10, 1.0f, 0.78f, 0.35f, 0.85f);
        } else {
            // NON-PORTALABLE SURFACE: muted dot + thin desaturated grey brackets (subtle active-portal pip only)
            ui_rect(cx - 1.0f, cy - 1.0f, 2.0f, 2.0f, 0.65f, 0.68f, 0.72f, 0.55f);

            float ba = g_player.canBlue ? 0.35f : 0.12f;
            ui_rect(cx - 12, cy - 7, 1.5f, 14, 0.55f, 0.60f, 0.66f, ba);
            ui_rect(cx - 12, cy - 7, 5,    1.5f, 0.55f, 0.60f, 0.66f, ba);
            ui_rect(cx - 12, cy + 5.5f, 5, 1.5f, 0.55f, 0.60f, 0.66f, ba);
            if (g_portals[0].active) ui_rect(cx - 10, cy - 2, 2, 4, 0.15f, 0.65f, 1.0f, 0.65f);

            float oa = g_player.canOrange ? 0.35f : 0.12f;
            ui_rect(cx + 10.5f, cy - 7, 1.5f, 14, 0.55f, 0.60f, 0.66f, oa);
            ui_rect(cx + 7,     cy - 7, 5,    1.5f, 0.55f, 0.60f, 0.66f, oa);
            ui_rect(cx + 7,     cy + 5.5f, 5, 1.5f, 0.55f, 0.60f, 0.66f, oa);
            if (g_portals[1].active) ui_rect(cx + 8, cy - 2, 2, 4, 1.0f, 0.52f, 0.10f, 0.65f);
        }
    } else {
        ui_rect(cx - 1.5f, cy - 1.5f, 3.0f, 3.0f, 1.0f, 1.0f, 1.0f, 0.9f);
    }

    if (g_cfg.show_fps) {
        char buf[32];
        snprintf(buf, sizeof(buf), "CH %s | %.0f FPS", g_map.chamberLabel, fps);
        ui_rect(6, 6, 98, 15, 0.0f, 0.0f, 0.0f, 0.55f);
        ui_text(10, 10, 1.0f, 0.88f, 0.96f, 1.0f, 0.98f, buf);
    }

    if (g_portalTimerActive) {
        int sec = (int)g_portalTimer;
        int tenths = (int)((g_portalTimer - (float)sec) * 10.0f);
        if (tenths < 0) tenths = 0;
        char tbuf[32];
        snprintf(tbuf, sizeof(tbuf), "PORTAL 00:%02d.%d", sec, tenths);
        ui_rect(286, 6, 108, 18, 0.06f, 0.08f, 0.11f, 0.78f);
        ui_rect_outline(286, 6, 108, 18, 1.0f, 1.0f, 0.55f, 0.12f, 0.9f);
        ui_text(294, 11, 1.0f, 1.0f, 0.72f, 0.22f, 1.0f, tbuf);
    }

    // Toxic goo / poison 3-second countdown vignette & warning bar
    if (g_player.poisonTimer > 0.02f) {
        float frac = clampf(g_player.poisonTimer / 3.0f, 0.0f, 1.0f);
        float a = 0.18f + 0.42f * frac;
        // Subtle toxic edge glow
        ui_rect(0, 0, 400, 10, 0.45f * frac + 0.20f, 0.65f * (1.0f - frac * 0.6f), 0.08f, a);
        ui_rect(0, 230, 400, 10, 0.45f * frac + 0.20f, 0.65f * (1.0f - frac * 0.6f), 0.08f, a);
        ui_rect(0, 10, 10, 220, 0.45f * frac + 0.20f, 0.65f * (1.0f - frac * 0.6f), 0.08f, a);
        ui_rect(390, 10, 10, 220, 0.45f * frac + 0.20f, 0.65f * (1.0f - frac * 0.6f), 0.08f, a);
        if (g_player.inPoison) {
            float rem = fmaxf(0.0f, 3.0f - g_player.poisonTimer);
            char pbuf[32];
            snprintf(pbuf, sizeof(pbuf), "TOXIC HAZARD  %.1fs", rem);
            ui_rect(126, 26, 148, 22, 0.14f, 0.05f, 0.04f, 0.84f);
            ui_rect_outline(126, 26, 148, 22, 1.0f, 1.0f, 0.35f, 0.15f, 0.95f);
            ui_text_centered(126, 28, 148, 12, 1.0f, 1.0f, 0.85f, 0.35f, pbuf);
            ui_rect(132, 42, 136.0f * (1.0f - frac), 3.0f, 1.0f, 0.42f * (1.0f - frac) + 0.18f, 0.12f, 0.95f);
        }
    }

    // Incinerator fire burn vignette & heat warning bar (separate from toxic goo!)
    if (g_player.fireTimer > 0.02f) {
        float frac = clampf(g_player.fireTimer / 1.8f, 0.0f, 1.0f);
        float flick = 0.85f + 0.15f * sinf(g_playTimeSec * 22.0f);
        float a = (0.20f + 0.46f * frac) * flick;
        ui_rect(0, 0, 400, 12, 1.0f, 0.36f, 0.06f, a);
        ui_rect(0, 228, 400, 12, 1.0f, 0.36f, 0.06f, a);
        ui_rect(0, 12, 12, 216, 1.0f, 0.36f, 0.06f, a);
        ui_rect(388, 12, 12, 216, 1.0f, 0.36f, 0.06f, a);
        if (g_player.inFire) {
            ui_rect(126, 26, 148, 22, 0.16f, 0.06f, 0.02f, 0.88f);
            ui_rect_outline(126, 26, 148, 22, 1.0f, 1.0f, 0.42f, 0.08f, 0.95f);
            ui_text_centered(126, 28, 148, 12, 1.0f, 1.0f, 0.78f, 0.28f, "INCINERATOR HEAT");
            ui_rect(132, 42, 136.0f * (1.0f - frac), 3.0f, 1.0f, 0.36f, 0.06f, 0.95f);
        }
    }

    // Turret bullet damage red vignette edges (Portal 1 authentic!)
    if (g_player.hurtFlash > 0.02f || g_player.health < 80.0f) {
        float lowH = clampf((80.0f - g_player.health) / 80.0f, 0.0f, 1.0f);
        float a = clampf(g_player.hurtFlash * 0.42f + lowH * 0.35f, 0.0f, 0.62f);
        float w = 8.0f + lowH * 8.0f;
        ui_rect(0, 0, 400, w, 0.95f, 0.08f, 0.06f, a);
        ui_rect(0, 240.0f - w, 400, w, 0.95f, 0.08f, 0.06f, a);
        ui_rect(0, w, w, 240.0f - 2.0f * w, 0.95f, 0.08f, 0.06f, a);
        ui_rect(400.0f - w, w, w, 240.0f - 2.0f * w, 0.95f, 0.08f, 0.06f, a);
    }

    bool showIntroCard = (g_map.loaded && strncmp(g_map.name, "testchmb_a_00", 13) == 0 &&
                          ((g_portalTimerActive && s_introAllDoneTimer < 3.0f) || s_introOpenBanner > 0.0f));

    if (showIntroCard) {
        if (g_portalTimerActive) {
            // Portal 2-style interactive Aperture control test card during Chamber 00 starting room monologue!
            const char* schemeTag = "[CLASSIC]";
            const char* lblLook   = "LOOK: ABXY/C-STICK";
            const char* lblMove   = "MOVE: CIRCLE PAD";
            const char* lblJump   = "JUMP: D-PAD UP/TCH";
            const char* lblCrouch = "CROUCH: D-DN/TOUCH";
            const char* lblUse    = "USE:  D-PAD L/R/TCH";
            const char* lblExtra  = "PORTALS: L/R (SOON)";
            const char* spotLook  = "LOOK AROUND: ABXY / C-STICK";
            const char* spotMove  = "MOVE AROUND: CIRCLE PAD";
            const char* spotJump  = "TEST JUMP: D-PAD UP / TOUCH";
            const char* spotCrouch= "TEST CROUCH: D-PAD DOWN / TOUCH";
            const char* spotUse   = "TEST USE: D-PAD L/R (FLUSH TOILET)";
            const char* spotReset = "RESET VIEW: Y / TOUCH RESET VIEW";
            bool isGyro = (g_cfg.control_scheme == CTRL_GYRO);

            switch (g_cfg.control_scheme) {
                case CTRL_TOUCH_CAM:
                    schemeTag  = "[TOUCH]";
                    lblLook    = "LOOK: TOUCH DRAG";
                    lblJump    = "JUMP: B / D-PAD UP";
                    lblCrouch  = "CROUCH: X / D-DOWN";
                    lblUse     = "USE:  A / D-PAD L/R";
                    spotLook   = "LOOK AROUND: DRAG BOTTOM TOUCH PAD";
                    spotJump   = "TEST JUMP: B / D-PAD UP / TOUCH";
                    spotCrouch = "TEST CROUCH: X / D-PAD DOWN";
                    spotUse    = "TEST USE: A / D-PAD L/R (TOILET)";
                    break;
                case CTRL_GYRO:
                    schemeTag  = "[GYRO]";
                    lblLook    = "LOOK: TILT 3DS GYRO";
                    lblJump    = "JUMP: A / D-PAD UP";
                    lblCrouch  = "CROUCH: B / D-DOWN";
                    lblUse     = "USE:  X / TOUCH";
                    lblExtra   = "RESET: Y / TOUCH";
                    spotLook   = "LOOK AROUND: TILT YOUR 3DS (GYRO)";
                    spotJump   = "TEST JUMP: A / D-PAD UP / TOUCH";
                    spotCrouch = "TEST CROUCH: B / D-PAD DOWN";
                    spotUse    = "TEST USE: X / TOUCH (FLUSH TOILET)";
                    break;
                case CTRL_CSTICK:
                    schemeTag  = "[C-STICK]";
                    lblLook    = "LOOK: C-STICK";
                    lblJump    = "JUMP: B / D-PAD UP";
                    lblCrouch  = "CROUCH: X / D-DOWN";
                    lblUse     = "USE:  A / D-PAD L/R";
                    spotLook   = "LOOK AROUND: NEW 3DS C-STICK";
                    spotJump   = "TEST JUMP: B / D-PAD UP / TOUCH";
                    spotCrouch = "TEST CROUCH: X / D-PAD DOWN";
                    spotUse    = "TEST USE: A / D-PAD L/R (TOILET)";
                    break;
                case CTRL_LEFTY_TOUCH:
                    schemeTag  = "[LEFTY]";
                    lblLook    = "LOOK: TOUCH DRAG";
                    lblMove    = "MOVE: ABXY BUTTONS";
                    lblJump    = "JUMP: D-PAD/PAD UP";
                    lblCrouch  = "CROUCH: D-DN/PAD DN";
                    lblUse     = "USE:  D-PAD L/R/TCH";
                    spotLook   = "LOOK AROUND: DRAG BOTTOM TOUCH PAD";
                    spotMove   = "MOVE AROUND: ABXY BUTTONS";
                    spotJump   = "TEST JUMP: D-PAD UP / C-PAD UP";
                    spotCrouch = "TEST CROUCH: D-PAD DN / C-PAD DN";
                    spotUse    = "TEST USE: D-PAD L/R (FLUSH TOILET)";
                    break;
                default:
                    break;
            }

            uint8_t allMask = isGyro
                ? (INTRO_BIT_LOOK | INTRO_BIT_MOVE | INTRO_BIT_JUMP | INTRO_BIT_CROUCH | INTRO_BIT_USE | INTRO_BIT_RESET)
                : (INTRO_BIT_LOOK | INTRO_BIT_MOVE | INTRO_BIT_JUMP | INTRO_BIT_CROUCH | INTRO_BIT_USE);
            bool allDone = ((s_introDoneMask & allMask) == allMask);

            int nextStep = -1;
            const char* spotlight = "ALL CONTROLS VERIFIED! READY FOR TESTING";
            if (!(s_introDoneMask & INTRO_BIT_LOOK))        { nextStep = 0; spotlight = spotLook; }
            else if (!(s_introDoneMask & INTRO_BIT_MOVE))   { nextStep = 1; spotlight = spotMove; }
            else if (!(s_introDoneMask & INTRO_BIT_JUMP))   { nextStep = 2; spotlight = spotJump; }
            else if (!(s_introDoneMask & INTRO_BIT_CROUCH)) { nextStep = 3; spotlight = spotCrouch; }
            else if (!(s_introDoneMask & INTRO_BIT_USE))    { nextStep = 4; spotlight = spotUse; }
            else if (isGyro && !(s_introDoneMask & INTRO_BIT_RESET)) { nextStep = 5; spotlight = spotReset; }

            // Frosted Aperture Science card at bottom of top screen
            float bx = 14.0f, by = 148.0f, bw = 372.0f, bh = 86.0f;
            ui_rect(bx, by, bw, bh, 0.04f, 0.07f, 0.11f, 0.80f);
            ui_rect_outline(bx, by, bw, bh, 1.0f, 0.22f, 0.65f, 0.90f, 0.85f);
            ui_rect(bx + 1, by + 1, (bw - 2) * 0.5f, 2.0f, 0.15f, 0.68f, 1.0f, 0.95f);
            ui_rect(bx + 1 + (bw - 2) * 0.5f, by + 1, (bw - 2) * 0.5f, 2.0f, 1.0f, 0.52f, 0.10f, 0.95f);

            // Spotlight active prompt bar
            float pulse = 0.72f + 0.28f * sinf(s_introPulseTime * 5.0f);
            if (allDone) {
                ui_rect(bx + 4, by + 6, bw - 8, 16, 0.08f, 0.28f, 0.18f, 0.88f);
                ui_text(bx + 10, by + 10, 1.0f, 0.35f, 1.0f, 0.58f, 1.0f, spotlight);
            } else {
                ui_rect(bx + 4, by + 6, bw - 8, 16, 0.08f, 0.20f, 0.32f, 0.88f);
                char spBuf[56];
                snprintf(spBuf, sizeof(spBuf), "> %s", spotlight);
                ui_text(bx + 10, by + 10, 1.0f, 0.45f + 0.55f * pulse, 0.90f, 1.0f, 1.0f, spBuf);
            }
            float tagW = (float)strlen(schemeTag) * 6.0f;
            ui_text(bx + bw - tagW - 8.0f, by + 10, 1.0f, 1.0f, 0.72f, 0.24f, 0.95f, schemeTag);

            // 2-column live control checklist (all 6 slots)
            const char* labels[6] = { lblLook, lblMove, lblJump, lblCrouch, lblUse, lblExtra };
            const uint8_t bits[6] = { INTRO_BIT_LOOK, INTRO_BIT_MOVE, INTRO_BIT_JUMP, INTRO_BIT_CROUCH, INTRO_BIT_USE, INTRO_BIT_RESET };
            for (int k = 0; k < 6; k++) {
                float ix = (k & 1) ? (bx + 190.0f) : (bx + 10.0f);
                float iy = by + 27.0f + (float)(k / 2) * 14.0f;
                bool infoOnly = (k == 5 && !isGyro);
                bool done = !infoOnly && ((s_introDoneMask & bits[k]) != 0);
                bool cur = (k == nextStep);
                char line[40];
                if (infoOnly) {
                    snprintf(line, sizeof(line), "  *  %s", labels[k]);
                    ui_text(ix, iy, 1.0f, 0.98f, 0.68f, 0.28f, 0.92f, line);
                } else if (done) {
                    snprintf(line, sizeof(line), "[OK] %s", labels[k]);
                    ui_text(ix, iy, 1.0f, 0.35f, 0.98f, 0.55f, 1.0f, line);
                } else if (cur) {
                    snprintf(line, sizeof(line), " >>  %s", labels[k]);
                    ui_text(ix, iy, 1.0f, 0.32f, 0.88f, 1.0f, 1.0f, line);
                } else {
                    snprintf(line, sizeof(line), "[  ] %s", labels[k]);
                    ui_text(ix, iy, 1.0f, 0.78f, 0.86f, 0.94f, 0.90f, line);
                }
            }

            // Footer hint
            ui_rect(bx + 6, by + 70, bw - 12, 1, 0.20f, 0.38f, 0.52f, 0.65f);
            ui_text_centered(bx, by + 73, bw, 10, 1.0f, 0.62f, 0.80f, 0.92f,
                             "TAP 'CONTROLS' ON BOTTOM SCREEN TO SWITCH SCHEME");
        } else if (s_introOpenBanner > 0.0f) {
            float a = clampf(s_introOpenBanner, 0.0f, 1.0f);
            ui_rect(42, 198, 316, 24, 0.05f, 0.14f, 0.22f, 0.86f * a);
            ui_rect_outline(42, 198, 316, 24, 1.0f, 0.18f, 0.74f, 1.0f, a);
            ui_text_centered(42, 198, 316, 24, 1.0f, 0.75f, 0.95f, 1.0f,
                             "PORTAL OPEN! WALK THROUGH TO BEGIN TESTING");
        }
    }

    if (g_player.hudMsgTimer > 0.0f && g_player.hudMessage[0]) {
        float a = clampf(g_player.hudMsgTimer, 0.0f, 1.0f);
        float w = (float)strlen(g_player.hudMessage) * 6.0f + 16.0f;
        float my = showIntroCard ? 28.0f : 206.0f;
        ui_rect((400.0f - w) * 0.5f, my, w, 19, 0.05f, 0.08f, 0.12f, 0.78f * a);
        ui_text_centered(0, my, 400.0f, 19, 1.0f, 0.95f, 0.98f, 1.0f, g_player.hudMessage);
    }

    // Source-style GLaDOS Dialogue Subtitles (drawn LAST so nothing can overdraw them!)
    if (g_cfg.subtitles && !g_inPauseMenu && !g_inCredits) {
        const char* sub = sound_current_subtitle();
        if (sub && sub[0]) {
            char linesSub[3][62];
            memset(linesSub, 0, sizeof(linesSub));
            int nLines = 0;
            const char* cur = sub;
            while (*cur && nLines < 3) {
                while (*cur == ' ') cur++;
                if (!*cur) break;
                int rem = (int)strlen(cur);
                if (rem <= 58 || nLines == 2) {
                    strncpy(linesSub[nLines], cur, 58);
                    linesSub[nLines][58] = 0;
                    nLines++;
                    break;
                }
                int brk = 58;
                while (brk > 20 && cur[brk] != ' ') brk--;
                if (brk <= 20) brk = 58;
                memcpy(linesSub[nLines], cur, (size_t)brk);
                linesSub[nLines][brk] = 0;
                nLines++;
                cur += brk;
            }
            if (nLines > 0) {
                float bh = 6.0f + (float)nLines * 11.0f;
                float by = showIntroCard ? (144.0f - bh) : (234.0f - bh);
                ui_rect(14.0f, by, 372.0f, bh, 0.03f, 0.04f, 0.06f, 0.84f);
                ui_rect_outline(14.0f, by, 372.0f, bh, 1.0f, 0.85f, 0.72f, 0.38f, 0.55f);
                for (int li = 0; li < nLines; li++) {
                    ui_text_centered(14.0f, by + 3.0f + (float)li * 11.0f, 372.0f, 10.0f, 1.0f, 1.0f, 0.94f, 0.72f, linesSub[li]);
                }
            }
        }
    }

    ui_flush();
}

static void draw_aperture_spinner(float cx, float cy, float radius, float spinAngle) {
    // 8-blade Aperture Science rotating wheel (alternating Portal Blue & Orange highlights!)
    const int blades = 8;
    for (int i = 0; i < blades; i++) {
        float a = spinAngle + (float)i * (6.2831853f / (float)blades);
        float bx = cx + cosf(a) * radius;
        float by = cy + sinf(a) * radius;
        float wave = 0.45f + 0.55f * (0.5f + 0.5f * cosf(a - spinAngle * 2.0f));
        bool orange = (i & 1) != 0;
        float r = orange ? (1.0f * wave) : (0.16f * wave);
        float g = orange ? (0.55f * wave) : (0.72f * wave);
        float b = orange ? (0.12f * wave) : (1.0f * wave);
        ui_rot_rect(bx, by, radius * 0.58f, radius * 0.22f, a + 0.55f, r, g, b, 1.0f);
    }
}

static void draw_loading_top(C3D_RenderTarget* target, const char* title, const char* stage, float progress, float spinAngle) {
    C3D_FrameDrawOn(target);
    C3D_RenderTargetClear(target, C3D_CLEAR_ALL, 0x0B0F14FF, 0);
    render_begin_ui(400.0f, 240.0f);
    s_uiCurTex = NULL;

    // Aperture backdrop & clean top/bottom accent bands
    ui_rect(0, 0, 400, 240, 0.05f, 0.07f, 0.10f, 1.0f);
    ui_rect(0, 0, 400, 20, 0.09f, 0.12f, 0.17f, 1.0f);
    ui_rect(0, 20, 200, 2, 0.15f, 0.68f, 1.0f, 1.0f);
    ui_rect(200, 20, 200, 2, 1.0f, 0.52f, 0.10f, 1.0f);
    ui_text(10, 6, 1.0f, 0.70f, 0.86f, 0.98f, 1.0f, "APERTURE SCIENCE LABORATORIES");
    ui_text(350, 6, 1.0f, 1.0f, 0.66f, 0.22f, 1.0f, "PORTAL");

    // Title
    ui_text_centered(0, 34, 400, 24, 2.0f, 0.96f, 0.98f, 1.0f, title ? title : "LOADING...");

    // Animated spinning Aperture shutter wheel
    draw_aperture_spinner(200.0f, 108.0f, 24.0f, spinAngle);

    // Progress bar (Blue-to-Orange Aperture gradient feel)
    float p = clampf(progress, 0.0f, 1.0f);
    float barX = 56.0f, barY = 162.0f, barW = 288.0f, barH = 18.0f;
    ui_rect(barX, barY, barW, barH, 0.10f, 0.13f, 0.18f, 1.0f);
    ui_rect_outline(barX, barY, barW, barH, 2.0f, 0.30f, 0.68f, 0.90f, 1.0f);
    float fillW = (barW - 6.0f) * p;
    if (fillW > 1.0f) {
        float halfW = (barW - 6.0f) * 0.5f;
        float blueW = fminf(fillW, halfW);
        ui_rect(barX + 3.0f, barY + 3.0f, blueW, barH - 6.0f, 0.15f, 0.68f, 1.0f, 1.0f);
        if (fillW > halfW) {
            ui_rect(barX + 3.0f + halfW, barY + 3.0f, fillW - halfW, barH - 6.0f, 1.0f, 0.54f, 0.12f, 1.0f);
        }
    }

    char pctBuf[64];
    int pct = (int)(p * 100.0f + 0.5f);
    snprintf(pctBuf, sizeof(pctBuf), "%s  (%d%%)", stage ? stage : "LOADING...", pct);
    ui_text_centered(0, 188, 400, 16, 1.0f, 0.78f, 0.90f, 0.98f, pctBuf);
    ui_text_centered(0, 214, 400, 14, 1.0f, 0.45f, 0.58f, 0.70f, "PLEASE WAIT - DO NOT POWER OFF");

    ui_flush();
}

void ui_draw_loading_screen(C3D_RenderTarget* topL, C3D_RenderTarget* topR, C3D_RenderTarget* bottom,
                            const char* title, const char* stage, float progress, float spinAngle) {
    if (!topL || !bottom) return;
    float slider = osGet3DSliderState();
    bool stereoOn = (slider > 0.02f && topR != NULL);

    ui_begin_frame();
    C3D_FrameBegin(C3D_FRAME_SYNCDRAW);
        draw_loading_top(topL, title, stage, progress, spinAngle);
        if (stereoOn) {
            draw_loading_top(topR, title, stage, progress, spinAngle);
        }

        // Bottom screen matching Aperture loading status
        C3D_FrameDrawOn(bottom);
        C3D_RenderTargetClear(bottom, C3D_CLEAR_ALL, 0x0B0F14FF, 0);
        render_begin_ui(320.0f, 240.0f);
        s_uiCurTex = NULL;

        ui_rect(0, 0, 320, 240, 0.06f, 0.08f, 0.11f, 1.0f);
        ui_rect(24, 52, 272, 136, 0.09f, 0.12f, 0.16f, 1.0f);
        ui_rect_outline(24, 52, 272, 136, 2.0f, 0.22f, 0.65f, 0.92f, 1.0f);
        ui_rect(26, 54, 134, 3, 0.15f, 0.68f, 1.0f, 1.0f);
        ui_rect(160, 54, 134, 3, 1.0f, 0.52f, 0.10f, 1.0f);

        ui_text_centered(24, 68, 272, 20, 2.0f, 0.95f, 0.98f, 1.0f, "LOADING");
        draw_aperture_spinner(160.0f, 122.0f, 15.0f, -spinAngle);

        int pct = (int)(clampf(progress, 0.0f, 1.0f) * 100.0f + 0.5f);
        char binfo[48];
        snprintf(binfo, sizeof(binfo), "%s - %d%%", stage ? stage : "WORKING", pct);
        ui_text_centered(24, 158, 272, 16, 1.0f, 0.72f, 0.88f, 0.98f, binfo);

        ui_flush();
    C3D_FrameEnd(0);
}

static FILE*    s_vidFile = NULL;
static C3D_Tex  s_vidTex;
static bool     s_vidTexInit = false;
static uint32_t s_vidW = 0, s_vidH = 0, s_vidFps = 15, s_vidFrames = 0;
static int      s_vidLastFrame = -1;

float ui_video_open(const char* mediaName) {
    ui_valve_intro_close();
    if (!mediaName || !mediaName[0]) return 0.0f;
    char path[256];
    snprintf(path, sizeof(path), "%s/media/%s.p3v", P3_BASE_DIR, mediaName);
    FILE* f = fopen(path, "rb");
    if (!f) return 0.0f;
    char magic[4];
    uint32_t w = 0, h = 0, fps = 0, nframes = 0;
    if (fread(magic, 1, 4, f) != 4 || memcmp(magic, "P3V1", 4) != 0 ||
        fread(&w, 4, 1, f) != 1 || fread(&h, 4, 1, f) != 1 ||
        fread(&fps, 4, 1, f) != 1 || fread(&nframes, 4, 1, f) != 1 ||
        w != 256 || h > 256 || fps == 0 || nframes == 0) {
        fclose(f);
        return 0.0f;
    }
    if (!C3D_TexInit(&s_vidTex, 256, 256, GPU_RGB565)) {
        fclose(f);
        return 0.0f;
    }
    setvbuf(f, NULL, _IOFBF, 65536);
    C3D_TexSetFilter(&s_vidTex, GPU_LINEAR, GPU_LINEAR);
    C3D_TexSetWrap(&s_vidTex, GPU_CLAMP_TO_EDGE, GPU_CLAMP_TO_EDGE);
    memset(s_vidTex.data, 0, 256 * 256 * 2);
    GSPGPU_FlushDataCache(s_vidTex.data, 256 * 256 * 2);
    s_vidTexInit = true;
    s_vidFile = f;
    s_vidW = w; s_vidH = h; s_vidFps = fps; s_vidFrames = nframes;
    s_vidLastFrame = -1;
    return (float)nframes / (float)fps;
}

float ui_valve_intro_open(void) {
    return ui_video_open("valve_intro");
}

bool ui_video_is_finished(float elapsed) {
    if (!s_vidFile || !s_vidTexInit || s_vidFrames == 0 || s_vidFps == 0) return true;
    float dur = (float)s_vidFrames / (float)s_vidFps;
    return (s_vidLastFrame >= (int)s_vidFrames - 1) && (elapsed >= dur);
}

void ui_valve_intro_close(void) {
    if (s_vidFile) { fclose(s_vidFile); s_vidFile = NULL; }
    if (s_vidTexInit) { C3D_TexDelete(&s_vidTex); s_vidTexInit = false; }
    s_vidW = s_vidH = s_vidFps = s_vidFrames = 0;
    s_vidLastFrame = -1;
}

static void draw_valve_intro_top(C3D_RenderTarget* target) {
    C3D_FrameDrawOn(target);
    C3D_RenderTargetClear(target, C3D_CLEAR_ALL, 0x000000FF, 0);
    if (!s_vidTexInit) return;
    render_begin_ui(400.0f, 240.0f);
    s_uiCurTex = NULL;
    ui_set_tex(&s_vidTex);
    float v1 = 1.0f - (float)s_vidH / 256.0f;
    // Widescreen (<= 160px tall, e.g. 256x144 16:9 ending clips) fills 400x240; 4:3 (valve_intro) stays pillarboxed
    if (s_vidH <= 160) {
        ui_quad(0.0f, 0.0f, 400.0f, 240.0f, 0.0f, 1.0f, 1.0f, v1, 1.0f, 1.0f, 1.0f, 1.0f);
    } else {
        ui_quad(40.0f, 0.0f, 320.0f, 240.0f, 0.0f, 1.0f, 1.0f, v1, 1.0f, 1.0f, 1.0f, 1.0f);
    }
    ui_flush();
}

void ui_draw_valve_intro(C3D_RenderTarget* topL, C3D_RenderTarget* topR, C3D_RenderTarget* bottom,
                         float elapsed, float duration) {
    (void)duration;
    if (!topL || !bottom) return;

    if (s_vidFile && s_vidTexInit && s_vidFrames > 0) {
        int fi = (int)(elapsed * (float)s_vidFps);
        if (fi < 0) fi = 0;
        if ((uint32_t)fi >= s_vidFrames) fi = (int)s_vidFrames - 1;
        if (fi != s_vidLastFrame) {
            size_t frameSz = (size_t)s_vidW * (size_t)s_vidH * 2;
            if (fi != s_vidLastFrame + 1) {
                fseek(s_vidFile, (long)(20 + (size_t)fi * frameSz), SEEK_SET);
            }
            if (fread(s_vidTex.data, 1, frameSz, s_vidFile) == frameSz) {
                GSPGPU_FlushDataCache(s_vidTex.data, frameSz);
            }
            s_vidLastFrame = fi;
        }
    }

    float slider = osGet3DSliderState();
    bool stereoOn = (slider > 0.02f && topR != NULL);

    ui_begin_frame();
    C3D_FrameBegin(C3D_FRAME_SYNCDRAW);
        draw_valve_intro_top(topL);
        if (stereoOn) {
            draw_valve_intro_top(topR);
        }
        C3D_FrameDrawOn(bottom);
        C3D_RenderTargetClear(bottom, C3D_CLEAR_ALL, 0x000000FF, 0);
    C3D_FrameEnd(0);
}
