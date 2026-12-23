#pragma once
#include <citro3d.h>
#include <stdbool.h>
#include <stdint.h>

typedef struct {
    char name[64];
    C3D_Tex tex;
    uint16_t w, h;
    uint8_t fmt;
    uint8_t levels;
    uint16_t flags;
    uint8_t avgR, avgG, avgB;
    bool loaded;
    bool pinned; // kept across map loads
} P3Tex;

void tex_init(void);
void tex_shutdown(void);
void tex_clear_map_cache(void);

P3Tex* tex_load(const char* name);
C3D_Tex* tex_white(void);
C3D_Tex* tex_font(void);
C3D_Tex* tex_portal_ring(void);
C3D_Tex* tex_fizzler(void);

// Utility: upload a linear RGBA8 or RGB565 buffer into a tiled 3DS C3D_Tex (top-down input)
void tex_upload_rgb565_linear(C3D_Tex* tex, const uint16_t* src, int w, int h);
void tex_upload_rgba4_linear(C3D_Tex* tex, const uint16_t* src, int w, int h);
