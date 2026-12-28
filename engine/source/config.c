#include "config.h"
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

GameConfig g_cfg = {
    .control_scheme = CTRL_CLASSIC,
    .sensitivity = 1.0f,
    .invert_y = false,
    .gyro_invert_x = false,
    .gyro_invert_y = false,
    .portal_views = true,
    .stereo_portals = true,
    .show_fps = true,
    .show_minimap = false,
    .auto_dual_portal = false,
    .stereo_depth = 1.0f,
    .target_fps = 60,
    .subtitles = true,
    .death_mode = 1
};

void config_load(void) {
    char path[256];
    snprintf(path, sizeof(path), "%s/config.ini", P3_BASE_DIR);
    FILE* f = fopen(path, "r");
    if (!f) return;
    char line[256];
    while (fgets(line, sizeof(line), f)) {
        if (line[0] == '#' || line[0] == '\n' || line[0] == '\r') continue;
        char* eq = strchr(line, '=');
        if (!eq) continue;
        *eq = 0;
        char* k = line;
        char* v = eq + 1;
        while (*k == ' ' || *k == '\t') k++;
        while (*v == ' ' || *v == '\t') v++;
        if (strcmp(k, "control_scheme") == 0) {
            int s = atoi(v);
            if (s >= 0 && s < CTRL_SCHEME_COUNT) g_cfg.control_scheme = s;
        } else if (strcmp(k, "sensitivity") == 0) {
            float s = strtof(v, NULL);
            if (s >= 0.2f && s <= 3.0f) g_cfg.sensitivity = s;
        } else if (strcmp(k, "invert_y") == 0) g_cfg.invert_y = atoi(v) != 0;
        else if (strcmp(k, "gyro_invert_x") == 0) g_cfg.gyro_invert_x = atoi(v) != 0;
        else if (strcmp(k, "gyro_invert_y") == 0) g_cfg.gyro_invert_y = atoi(v) != 0;
        else if (strcmp(k, "portal_views") == 0) g_cfg.portal_views = atoi(v) != 0;
        else if (strcmp(k, "stereo_portals") == 0) g_cfg.stereo_portals = atoi(v) != 0;
        else if (strcmp(k, "show_fps") == 0) g_cfg.show_fps = atoi(v) != 0;
        else if (strcmp(k, "show_minimap") == 0) g_cfg.show_minimap = atoi(v) != 0;
        else if (strcmp(k, "auto_dual_portal") == 0) g_cfg.auto_dual_portal = atoi(v) != 0;
        else if (strcmp(k, "stereo_depth") == 0) {
            float s = strtof(v, NULL);
            if (s >= 0.2f && s <= 2.5f) g_cfg.stereo_depth = s;
        } else if (strcmp(k, "target_fps") == 0) {
            int f = atoi(v);
            g_cfg.target_fps = (f >= 45) ? 60 : 30;
        } else if (strcmp(k, "subtitles") == 0) g_cfg.subtitles = atoi(v) != 0;
        else if (strcmp(k, "death_mode") == 0) g_cfg.death_mode = atoi(v) != 0 ? 1 : 0;
    }
    fclose(f);
}

void config_save(void) {
    char path[256];
    snprintf(path, sizeof(path), "%s/config.ini", P3_BASE_DIR);
    FILE* f = fopen(path, "w");
    if (!f) return;
    fprintf(f, "# Portal3DS settings\n");
    fprintf(f, "control_scheme=%d\n", g_cfg.control_scheme);
    fprintf(f, "sensitivity=%.2f\n", g_cfg.sensitivity);
    fprintf(f, "invert_y=%d\n", g_cfg.invert_y ? 1 : 0);
    fprintf(f, "gyro_invert_x=%d\n", g_cfg.gyro_invert_x ? 1 : 0);
    fprintf(f, "gyro_invert_y=%d\n", g_cfg.gyro_invert_y ? 1 : 0);
    fprintf(f, "portal_views=%d\n", g_cfg.portal_views ? 1 : 0);
    fprintf(f, "stereo_portals=%d\n", g_cfg.stereo_portals ? 1 : 0);
    fprintf(f, "show_fps=%d\n", g_cfg.show_fps ? 1 : 0);
    fprintf(f, "show_minimap=%d\n", g_cfg.show_minimap ? 1 : 0);
    fprintf(f, "auto_dual_portal=%d\n", g_cfg.auto_dual_portal ? 1 : 0);
    fprintf(f, "stereo_depth=%.2f\n", g_cfg.stereo_depth);
    fprintf(f, "target_fps=%d\n", g_cfg.target_fps == 60 ? 60 : 30);
    fprintf(f, "subtitles=%d\n", g_cfg.subtitles ? 1 : 0);
    fprintf(f, "death_mode=%d\n", g_cfg.death_mode ? 1 : 0);
    fclose(f);
}

const char* config_scheme_name(int scheme) {
    switch (scheme) {
        case CTRL_CLASSIC:     return "Classic (ABXY Look)";
        case CTRL_TOUCH_CAM:   return "Touch Screen Look";
        case CTRL_GYRO:        return "Gyro (ABXY Actions)";
        case CTRL_CSTICK:      return "N3DS C-Stick";
        case CTRL_LEFTY_TOUCH: return "Lefty Touch Look";
        default:               return "Classic";
    }
}

const char* config_scheme_desc(int scheme) {
    switch (scheme) {
        case CTRL_CLASSIC:     return "Pad:Move ABXY:Look D-Up:Jump D-L/R:Use L/R:Portals";
        case CTRL_TOUCH_CAM:   return "Pad:Move Touch:Look B/D-Up:Jump A/D-LR:Use L/R:Prt";
        case CTRL_GYRO:        return "Pad:Move Gyro:Look A:Jump B:Crouch X:Use Y:Reset";
        case CTRL_CSTICK:      return "Pad:Move C-Stk:Look B/D-Up:Jump A/D-LR:Use L/R:Prt";
        case CTRL_LEFTY_TOUCH: return "ABXY:Move Touch:Look D-Up:Jump D-L/R:Use L/R:Prt";
        default:               return "";
    }
}
