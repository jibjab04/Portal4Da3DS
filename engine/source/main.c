#include <3ds.h>
#include <citro3d.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "config.h"
#include "math3d.h"
#include "tex.h"
#include "model.h"
#include "map.h"
#include "portal.h"
#include "entity.h"
#include "save.h"
#include "sound.h"
#include "input.h"
#include "ui.h"
#include "render.h"

// Reserve 10 MB for standard C heap (largest map uses <2 MB malloc!) so libctru assigns
// the remaining ~48 MB on Old 3DS (~110 MB on New 3DS) to linear RAM for PICA200 textures,
// lightmaps, world verts, and studio models (fixes Ch 19 & Escape 00-02 OOM/fragmentation!).
u32 __ctru_heap_size = 10 * 1024 * 1024;

#define DISPLAY_TRANSFER_FLAGS \
    (GX_TRANSFER_FLIP_VERT(0) | GX_TRANSFER_OUT_TILED(0) | GX_TRANSFER_RAW_COPY(0) | \
     GX_TRANSFER_IN_FORMAT(GX_TRANSFER_FMT_RGBA8) | GX_TRANSFER_OUT_FORMAT(GX_TRANSFER_FMT_RGB8) | \
     GX_TRANSFER_SCALING(GX_TRANSFER_SCALE_NO))

static C3D_RenderTarget* s_topLeft = NULL;
static C3D_RenderTarget* s_topRight = NULL;
static C3D_RenderTarget* s_bottom = NULL;
static char  s_loadTitle[64] = "LOADING...";
static float s_loadSpin = 0.0f;

static void show_load_progress(float progress, const char* stage) {
    if (!s_topLeft || !s_bottom) return;
    s_loadSpin += 0.42f;
    sound_update_music();
    ui_draw_loading_screen(s_topLeft, s_topRight, s_bottom, s_loadTitle, stage, progress, s_loadSpin);
}

static bool load_chamber_index(int idx, bool unlockAndAutosave) {
    if (idx < 0 || idx >= g_mapCount) return false;
    g_currentMapIdx = idx;
    snprintf(s_loadTitle, sizeof(s_loadTitle), "TEST CHAMBER %s", g_mapList[idx].chamber);
    show_load_progress(0.04f, "PREPARING CHAMBER...");
    model_clear_map_cache();
    if (!map_load(g_mapList[idx].name, g_mapList[idx].chamber)) {
        entity_clear();
        ui_enter_title();
        return false;
    }
    show_load_progress(0.90f, "SPAWNING ENTITIES...");
    entity_spawn_from_map();
    show_load_progress(0.96f, "BUILDING MINIMAP...");
    ui_rebuild_minimap(g_player.pos.z);
    ui_reset_intro_tutorial();
    sound_play_music(sound_music_for_map(g_mapList[idx].name));
    save_write_chamber_checkpoint();
    if (unlockAndAutosave) {
        save_unlock_map(g_mapList[idx].name);
        save_write_slot(SAVE_SLOT_AUTOSAVE);
    }
    show_load_progress(1.00f, "READY");
    char msg[64];
    snprintf(msg, sizeof(msg), "TEST CHAMBER %s", g_mapList[idx].chamber);
    player_show_msg(msg, 3.0f);
    return true;
}

static bool reset_current_chamber(void) {
    if (!g_map.loaded || g_currentMapIdx < 0 || g_currentMapIdx >= g_mapCount) return false;
    char curLabel[16];
    strncpy(curLabel, g_map.chamberLabel, sizeof(curLabel) - 1);
    curLabel[sizeof(curLabel) - 1] = 0;

    // Reload the map 100% fresh from disk (fresh cubes, doors, buttons, triggers, zero portals — never a stale save!)
    if (!load_chamber_index(g_currentMapIdx, false)) return false;

    // If the player was in the SECOND chamber of a 2-chamber map, place them cleanly at that chamber's entrance!
    bool isSecond = false;
    Vec3 spawnP = v3(0, 0, 0);
    float spawnYaw = 0.0f;
    if (strncmp(g_map.name, "testchmb_a_00", 13) == 0 && strcmp(curLabel, "01") == 0) {
        isSecond = true; spawnP = v3(-1088.0f, -752.0f, 768.0f); spawnYaw = 90.0f;
        g_player.hasPortalGun = g_cfg.auto_dual_portal;
        g_player.canBlue = g_player.hasPortalGun;
        g_player.canOrange = g_cfg.auto_dual_portal;
    } else if (strncmp(g_map.name, "testchmb_a_01", 13) == 0 && strcmp(curLabel, "03") == 0) {
        isSecond = true; spawnP = v3(-448.0f, -16.0f, 704.0f); spawnYaw = 180.0f;
        g_player.hasPortalGun = true;
        g_player.canBlue = true;
        g_player.canOrange = g_cfg.auto_dual_portal;
    } else if (strncmp(g_map.name, "testchmb_a_02", 13) == 0 && strcmp(curLabel, "05") == 0) {
        isSecond = true; spawnP = v3(656.0f, 224.0f, 635.0f); spawnYaw = 180.0f;
        g_player.hasPortalGun = true;
        g_player.canBlue = true;
        g_player.canOrange = g_cfg.auto_dual_portal;
    } else if (strncmp(g_map.name, "testchmb_a_03", 13) == 0 && strcmp(curLabel, "07") == 0) {
        isSecond = true; spawnP = v3(400.0f, 0.0f, 1408.0f); spawnYaw = 180.0f;
        g_player.hasPortalGun = true;
        g_player.canBlue = true;
        g_player.canOrange = g_cfg.auto_dual_portal;
    } else if (strncmp(g_map.name, "testchmb_a_07", 13) == 0 && strcmp(curLabel, "12") == 0) {
        isSecond = true; spawnP = v3(-544.0f, -1120.0f, 820.0f); spawnYaw = 0.0f;
        g_player.hasPortalGun = true;
        g_player.canBlue = true;
        g_player.canOrange = true;
    }

    if (isSecond) {
        TraceResult tr = map_trace_box(v3(spawnP.x, spawnP.y, spawnP.z + 24.0f),
                                       v3(spawnP.x, spawnP.y, spawnP.z - 128.0f),
                                       v3(15.0f, 15.0f, 34.0f), MASK_PLAYERSOLID, false);
        g_player.pos = tr.endpos;
        g_player.pos.z += 1.0f;
        g_player.vel = v3(0, 0, 0);
        g_player.yaw = spawnYaw;
        g_player.pitch = 0.0f;
        g_player.spawnPos = g_player.pos;
        g_player.spawnYaw = spawnYaw;
        g_player.checkpointPos = g_player.pos;
        g_player.checkpointYaw = spawnYaw;
        g_player.hasCheckpoint = true;
        strncpy(g_map.chamberLabel, curLabel, sizeof(g_map.chamberLabel) - 1);
        g_map.chamberLabel[sizeof(g_map.chamberLabel) - 1] = 0;
        ui_rebuild_minimap(g_player.pos.z);
    }

    char msg[64];
    snprintf(msg, sizeof(msg), "CHAMBER %s RESET", g_map.chamberLabel);
    player_show_msg(msg, 2.5f);
    return true;
}

static void load_chamber_by_name(const char* mapName) {
    for (int i = 0; i < g_mapCount; i++) {
        if (strcmp(g_mapList[i].name, mapName) == 0) {
            load_chamber_index(i, true);
            return;
        }
    }
    if (g_currentMapIdx + 1 < g_mapCount) {
        load_chamber_index(g_currentMapIdx + 1, true);
    }
}

static void load_title_backdrop(void) {
    // Load Chamber 00 silently as the live 3D Portal title screen backdrop!
    if (!g_map.loaded || strcmp(g_map.name, g_mapList[0].name) != 0) {
        snprintf(s_loadTitle, sizeof(s_loadTitle), "PORTAL 3DS");
        show_load_progress(0.05f, "INITIALIZING APERTURE...");
        model_clear_map_cache();
        if (map_load(g_mapList[0].name, g_mapList[0].chamber)) {
            show_load_progress(0.92f, "PREPARING TITLE SCREEN...");
            entity_spawn_from_map();
            show_load_progress(1.00f, "READY");
        }
    }
    sound_set_elevator_moving(false, 0.0f);
    sound_stop_voice();
    sound_play_music("portal_subject_name_here");
    sound_set_music_mix(0.45f, 0.45f);
}

static bool play_optional_ending_video(C3D_RenderTarget* topL, C3D_RenderTarget* topR, C3D_RenderTarget* bottom,
                                       const char* mediaName, const char* fallbackVo) {
    float vidDur = ui_video_open(mediaName);
    if (vidDur <= 0.1f) return false;
    sound_stop_core_voice();
    sound_stop_voice();
    sound_stop_music();
    bool hasMusic = sound_play_music_oneshot(mediaName);
    if (hasMusic) sound_set_music_mix(0.54f, 0.54f); // +20% boost over default 0.45f BGM mix for ending cutscenes
    if (!hasMusic && fallbackVo && fallbackVo[0]) sound_play_voice(fallbackVo);
    float elapsed = 0.0f;
    float lastVidTime = 0.0f;
    u64 tPrev = svcGetSystemTick();
    while (aptMainLoop()) {
        u64 tNow = svcGetSystemTick();
        float dt = (float)(tNow - tPrev) / (float)SYSCLOCK_ARM11;
        tPrev = tNow;
        if (dt > 0.067f) dt = 0.067f;
        elapsed += dt;
        float vidTime = (hasMusic && sound_music_active()) ? sound_music_elapsed_sec() : elapsed;
        if (vidTime < lastVidTime) vidTime = lastVidTime;
        lastVidTime = vidTime;
        hidScanInput();
        u32 kd = hidKeysDown();
        if (elapsed > 1.0f && (kd & (KEY_START | KEY_A | KEY_B))) break;
        sound_update_music();
        sound_update_voice();
        ui_draw_valve_intro(topL, topR, bottom, vidTime, vidDur);
        bool audDone = hasMusic ? !sound_music_active() : !sound_voice_active();
        if (ui_video_is_finished(vidTime) && audDone) break;
        if (elapsed > vidDur + 8.0f) break;
    }
    sound_stop_music();
    sound_stop_voice();
    ui_valve_intro_close();
    return true;
}

int main(int argc, char** argv) {
    (void)argc; (void)argv;

    gfxInitDefault();
    gfxSet3D(true);
    C3D_Init(C3D_DEFAULT_CMDBUF_SIZE * 2);
    C3D_FrameRate(60.0f);

    C3D_RenderTarget* topLeft  = C3D_RenderTargetCreate(240, 400, GPU_RB_RGBA8, GPU_RB_DEPTH24_STENCIL8);
    C3D_RenderTarget* topRight = C3D_RenderTargetCreate(240, 400, GPU_RB_RGBA8, GPU_RB_DEPTH24_STENCIL8);
    C3D_RenderTarget* bottom   = C3D_RenderTargetCreate(240, 320, GPU_RB_RGBA8, GPU_RB_DEPTH16);
    s_topLeft = topLeft;
    s_topRight = topRight;
    s_bottom = bottom;

    C3D_RenderTargetSetOutput(topLeft,  GFX_TOP,    GFX_LEFT,  DISPLAY_TRANSFER_FLAGS);
    C3D_RenderTargetSetOutput(topRight, GFX_TOP,    GFX_RIGHT, DISPLAY_TRANSFER_FLAGS);
    C3D_RenderTargetSetOutput(bottom,   GFX_BOTTOM, GFX_LEFT,  DISPLAY_TRANSFER_FLAGS);

    config_load();
    C3D_FrameRate((float)(g_cfg.target_fps == 60 ? 60 : 30));
    tex_init();
    model_init();
    sound_init();
    input_init();
    render_init();
    ui_init();
    map_set_progress_cb(show_load_progress);
    ui_load_maplist();
    save_init();

    // Play the real Valve boot intro video (valve_intro.p3v) & full-buffer audio (valve_intro.p3b) on launch!
    {
        gspWaitForVBlank();
        float vidDur = ui_valve_intro_open();
        float audDur = sound_play_intro_full();
        float introDur = (vidDur > 0.1f) ? vidDur : audDur;
        if (introDur > 0.1f) {
            float elapsed = 0.0f;
            u64 tPrev = svcGetSystemTick();
            while (aptMainLoop() && elapsed < introDur) {
                u64 tNow = svcGetSystemTick();
                float dt = (float)(tNow - tPrev) / (float)SYSCLOCK_ARM11;
                tPrev = tNow;
                if (dt > 0.1f) dt = 0.033f;
                elapsed += dt;
                hidScanInput();
                u32 kd = hidKeysDown();
                if (elapsed > 0.35f && (kd & (KEY_A | KEY_B | KEY_START | KEY_SELECT | KEY_TOUCH))) break;
                ui_draw_valve_intro(topLeft, topRight, bottom, elapsed, introDur);
            }
        }
        sound_stop_intro_full();
        ui_valve_intro_close();
    }

    // Boot directly into the PORTAL 3DS Splash / Title Screen!
    ui_enter_title();
    load_title_backdrop();

    float timeSec = 0.0f;
    u64 prevTick = svcGetSystemTick();
    float fpsSmooth = 30.0f;

    while (aptMainLoop() && !g_requestQuit) {
        u64 nowTick = svcGetSystemTick();
        float realDt = (float)(nowTick - prevTick) / (float)SYSCLOCK_ARM11;
        prevTick = nowTick;
        if (realDt > 0.001f && realDt < 0.5f) {
            fpsSmooth = fpsSmooth * 0.85f + (1.0f / realDt) * 0.15f;
        }
        float simDt = clampf(realDt, 0.002f, 0.06f);
        timeSec += simDt;

        bool inMenu = g_inTitleScreen || g_inPauseMenu;
        sound_set_paused(g_inPauseMenu && !g_inCredits);
        input_poll(simDt, inMenu || g_inCredits);
        if (!g_inCredits) {
            ui_update(simDt, fpsSmooth);
        }

        // Handle menu-triggered state transitions
        if (g_requestNewGame) {
            g_requestNewGame = false;
            g_inTitleScreen = false;
            g_inPauseMenu = false;
            g_playTimeSec = 0.0f;
            load_chamber_index(0, true);
        }
        if (g_requestLoadMapIdx >= 0) {
            int idx = g_requestLoadMapIdx;
            g_requestLoadMapIdx = -1;
            g_inTitleScreen = false;
            g_inPauseMenu = false;
            load_chamber_index(idx, true);
        }
        if (g_requestResetChamber) {
            g_requestResetChamber = false;
            g_inPauseMenu = false;
            g_inTitleScreen = false;
            reset_current_chamber();
        }
        if (g_requestSaveSlot >= 0) {
            int slot = g_requestSaveSlot;
            g_requestSaveSlot = -1;
            save_write_slot(slot);
        }
        if (g_requestLoadSlot >= 0) {
            int slot = g_requestLoadSlot;
            g_requestLoadSlot = -1;
            const SaveSlotInfo* si = save_get_slot(slot);
            snprintf(s_loadTitle, sizeof(s_loadTitle), "LOADING CHAMBER %s", (si && si->valid) ? si->chamber : "SAVE");
            show_load_progress(0.05f, "READING SAVE FILE...");
            model_clear_map_cache();
            if (save_load_slot(slot)) {
                g_inTitleScreen = false;
                g_inPauseMenu = false;
                show_load_progress(0.95f, "BUILDING MINIMAP...");
                ui_rebuild_minimap(g_player.pos.z);
                if (slot == SAVE_SLOT_AUTOSAVE) save_write_chamber_checkpoint();
                show_load_progress(1.00f, "READY");
            }
        }
        if (g_requestSaveAndExit) {
            g_requestSaveAndExit = false;
            if (g_map.loaded) save_write_slot(SAVE_SLOT_AUTOSAVE);
            config_save();
            ui_enter_title();
            load_title_backdrop();
        }

        if (g_inCredits) {
            if (!ui_update_credits(simDt)) {
                ui_stop_credits();
                ui_enter_title();
                load_title_backdrop();
            }
        } else if (!g_inTitleScreen && !g_inPauseMenu && g_map.loaded) {
            // Gyro Reset View button (touch button or Y button in Gyro mode): levels camera pitch cleanly!
            if (g_input.recenterGyro) {
                g_player.pitch = 0.0f;
                player_show_msg("VIEW RESET", 1.2f);
            }

            if (!g_player.dead && g_wakeupTimer <= 0.0f) {
                g_player.yaw   += g_input.lookYaw;
                g_player.pitch = clampf(g_player.pitch + g_input.lookPitch, -88.0f, 88.0f);

                if (g_input.fireBlue && g_player.hasPortalGun && g_player.canBlue) {
                    Vec3 fwd;
                    angles_to_basis(g_player.pitch, g_player.yaw, 0.0f, &fwd, NULL, NULL);
                    portal_fire(0, player_eye_pos(), fwd, g_player.yaw);
                    g_player.gunRecoil = 1.0f;
                }
                if (g_input.fireOrange && g_player.hasPortalGun && g_player.canOrange) {
                    Vec3 fwd;
                    angles_to_basis(g_player.pitch, g_player.yaw, 0.0f, &fwd, NULL, NULL);
                    portal_fire(1, player_eye_pos(), fwd, g_player.yaw);
                    g_player.gunRecoil = 1.0f;
                }
                if (g_input.resetPortals && !g_portalTimerActive) {
                    portal_fizzle_all();
                }
            }

            int prevEndingPhase = g_endingPhase;
            int substeps = (simDt > 0.026f) ? 2 : 1;
            float sdt = simDt / (float)substeps;
            for (int sub = 0; sub < substeps; sub++) {
                player_update(sdt, g_input.moveFwd, g_input.moveRight,
                              g_input.jumpPressed,
                              g_input.crouchHeld,
                              sub == 0 ? g_input.usePressed : false,
                              sub == 0 ? g_input.throwPressed : false);
                entity_update(sdt);
                portal_update(sdt);
            }
            portal_update_aim();

            // Play optional user-supplied pre-rendered ending videos (ending_surface.p3v / ending_cake.p3v) if present!
            if (prevEndingPhase != END_PARKING_LOT && g_endingPhase == END_PARKING_LOT) {
                if (play_optional_ending_video(topLeft, topRight, bottom, "ending_surface", "the_surface")) {
                    g_endingPhase = END_CAKE_ROOM;
                    g_endingTimer = 0.0f;
                    g_endingFade = -1.0f;
                    sound_play_voice("cake_ride");
                }
            }
            if (prevEndingPhase != END_CAKE_ROOM && g_endingPhase == END_CAKE_ROOM) {
                if (play_optional_ending_video(topLeft, topRight, bottom, "ending_cake", "cake_ride")) {
                    g_endingPhase = END_NONE;
                    g_endingTimer = 0.0f;
                    g_endingFade = 0.0f;
                    ui_start_credits();
                }
            }

            if (g_pendingAutosave) {
                g_pendingAutosave = false;
                // Update Chamber Checkpoint too so "Reset Chamber" restarts e.g. Ch 5 -> Ch 5 (not Ch 4)!
                save_write_chamber_checkpoint();
                if (save_write_slot(SAVE_SLOT_AUTOSAVE)) {
                    player_show_msg("SAVING...", 1.5f);
                }
            }

            if (g_pendingMapChange[0]) {
                char next[64];
                strncpy(next, g_pendingMapChange, sizeof(next) - 1);
                next[63] = 0;
                g_pendingMapChange[0] = 0;
                load_chamber_by_name(next);
            }
        }

        // Spatial 3D distance attenuation & stereo panning for Chamber 00's radio during gameplay!
        if (!g_inTitleScreen && !g_inCredits && g_map.loaded && strncmp(g_map.name, "testchmb_a_00", 13) == 0) {
            Vec3 rPos;
            if (entity_get_radio_pos(&rPos)) {
                Vec3 toR = v3_sub(rPos, player_eye_pos());
                float dist = v3_len(toR);
                float vol = 0.0f;
                if (dist < 680.0f) {
                    float t = clampf((dist - 70.0f) / 610.0f, 0.0f, 1.0f);
                    vol = 0.62f * (1.0f - t) * (1.0f - t);
                }
                Vec3 right;
                angles_to_basis(g_player.pitch, g_player.yaw, 0.0f, NULL, &right, NULL);
                float pan = (dist > 8.0f) ? clampf(v3_dot(toR, right) / dist, -1.0f, 1.0f) : 0.0f;
                float lVol = vol * clampf(1.0f - pan * 0.45f, 0.35f, 1.0f);
                float rVol = vol * clampf(1.0f + pan * 0.45f, 0.35f, 1.0f);
                sound_set_music_mix(lVol, rVol);
            }
        }
        sound_update_music();
        sound_update_voice();

        float slider = osGet3DSliderState();
        bool stereoOn = (slider > 0.02f);
        float iod = stereoOn ? (slider * 2.4f * g_cfg.stereo_depth) : 0.0f;

        g_statDrawCalls = 0;
        g_statTris = 0;

        static uint32_t s_frameNum = 0;
        s_frameNum++;
        // In 3D gameplay mode, refresh the static bottom HUD every 2nd frame (unless touched/menu) to save GPU bandwidth!
        bool drawBottom = !stereoOn || inMenu || g_inCredits || g_input.touchDown || g_input.touchJustPressed || ((s_frameNum & 1u) == 0);

        render_begin_frame(timeSec, stereoOn, true);
        ui_begin_frame();
        C3D_FrameBegin(C3D_FRAME_SYNCDRAW);
            render_top_eye(topLeft, -iod, timeSec, fpsSmooth, true);
            if (stereoOn) {
                render_top_eye(topRight, +iod, timeSec, fpsSmooth, g_cfg.stereo_portals);
            }
            if (drawBottom) {
                ui_draw_bottom(bottom, fpsSmooth);
            }
        C3D_FrameEnd(0);
    }

    config_save();
    ui_shutdown();
    render_shutdown();
    input_shutdown();
    sound_shutdown();
    map_unload();
    model_shutdown();
    tex_shutdown();
    C3D_Fini();
    gfxExit();
    return 0;
}
