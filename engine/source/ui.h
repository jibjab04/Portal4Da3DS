#pragma once
#include <citro3d.h>
#include <stdbool.h>
#include <stdint.h>

#define MAX_MAPS 32

typedef struct {
    char name[48];
    char chamber[12];
} MapEntry;

extern MapEntry g_mapList[MAX_MAPS];
extern int g_mapCount;
extern int g_currentMapIdx;

extern bool g_inTitleScreen;
extern bool g_inPauseMenu;
extern bool g_requestQuit;
extern bool g_requestNewGame;
extern bool g_requestResetChamber;
extern bool g_requestSaveAndExit;
extern int  g_requestLoadMapIdx;
extern int  g_requestSaveSlot;
extern int  g_requestLoadSlot;

void ui_init(void);
void ui_shutdown(void);
void ui_begin_frame(void);
void ui_load_maplist(void);
void ui_rebuild_minimap(float sliceZ);
void ui_enter_title(void);
void ui_start_credits(void);
void ui_stop_credits(void);
bool ui_update_credits(float dt);
void ui_reset_intro_tutorial(void);

// Process bottom-screen touch & button input across Title, Pause, Save/Load, Options, Cheats, and Gameplay HUD
void ui_update(float dt, float fps);

// Render bottom screen
void ui_draw_bottom(C3D_RenderTarget* target, float fps);

// Render top-screen 2D HUD overlay (Crosshair, messages, PAUSED banner)
void ui_draw_top_hud(float fps);

// Render top-screen PORTAL 3DS Splash/Title overlay over live 3D Portal backdrop
void ui_draw_top_title(float timeSec);

// Render animated Aperture loading screen (spinning wheel + Blue-to-Orange progress bar) on both screens
void ui_draw_loading_screen(C3D_RenderTarget* topL, C3D_RenderTarget* topR, C3D_RenderTarget* bottom,
                            const char* title, const char* stage, float progress, float spinAngle);

// Render Valve boot intro video or optional ending cutscenes (media/<name>.p3v)
float ui_video_open(const char* mediaName);
float ui_valve_intro_open(void);
bool  ui_video_is_finished(float elapsed);
void  ui_valve_intro_close(void);
void  ui_draw_valve_intro(C3D_RenderTarget* topL, C3D_RenderTarget* topR, C3D_RenderTarget* bottom,
                          float elapsed, float duration);
