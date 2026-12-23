#pragma once
#include <citro3d.h>
#include <stdbool.h>
#include "math3d.h"

void render_init(void);
void render_shutdown(void);

// Build shared per-frame visibility & model-view matrices ONCE for both Left & Right eyes in 3D mode!
void render_begin_frame(float timeSec, bool stereoOn, bool allowPortalViews);

// Draw 3D top screen for a given eye (iod == 0 for 2D/center, -iod left, +iod right)
void render_top_eye(C3D_RenderTarget* target, float iod, float timeSec, float fps, bool allowPortalViews);

// 2D UI helpers called by ui.c
void render_begin_ui(float screenW, float screenH);
void render_draw_ui_verts(const void* verts, int count, C3D_Tex* tex);

// Stats for optional debug
extern int g_statDrawCalls;
extern int g_statTris;
