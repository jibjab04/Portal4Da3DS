#pragma once
#include <stdbool.h>
#include <stdint.h>

#define P3_BASE_DIR "sdmc:/3ds/Portal3DS"

typedef enum {
    CTRL_CLASSIC = 0,       // Circle Pad move, ABXY camera, L/R portals, Touch Jump/Crouch/Use
    CTRL_TOUCH_CAM = 1,     // Circle Pad move, Touch drag camera, L/R portals, B Jump / A Use / X Crouch
    CTRL_GYRO = 2,          // Circle Pad move, Gyro tilt + ABXY camera, L/R portals, Touch Jump/Crouch
    CTRL_CSTICK = 3,        // Circle Pad move, New 3DS C-Stick camera, L/R or ZL/ZR portals, B Jump / X Crouch
    CTRL_LEFTY_TOUCH = 4,   // ABXY move, Touch drag camera, L/R portals, Circle Pad/D-Pad Jump/Crouch
    CTRL_SCHEME_COUNT = 5
} ControlScheme;

typedef struct {
    int control_scheme;
    float sensitivity;
    bool invert_y;
    bool gyro_invert_x;     // Invert Gyro yaw ONLY (leaves ABXY/Touch/C-Stick untouched)
    bool gyro_invert_y;     // Invert Gyro pitch ONLY (leaves ABXY/Touch/C-Stick untouched)
    bool portal_views;      // Render real see-through stencil portals
    bool stereo_portals;    // Render portal views in both eyes when 3D slider is up
    bool show_fps;
    bool show_minimap;      // Optional bottom-screen minimap (OFF by default to avoid puzzle spoilers)
    bool auto_dual_portal;  // Allow both portals immediately even in early chambers if toggled
    float stereo_depth;     // Multiplier for 3D slider IOD (default 1.0)
    int target_fps;         // 30 or 60 FPS target (default 60)
    bool subtitles;         // Show GLaDOS dialogue subtitles (default ON)
    int death_mode;         // 0 = Safe Nearby Spot (default), 1 = Reload Last Save (classic)
} GameConfig;

extern GameConfig g_cfg;

void config_load(void);
void config_save(void);
const char* config_scheme_name(int scheme);
const char* config_scheme_desc(int scheme);
