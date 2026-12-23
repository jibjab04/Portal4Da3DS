#include "tex.h"
#include "config.h"
#include <3ds.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <math.h>

#define MAX_TEXTURES 512

static P3Tex g_texs[MAX_TEXTURES];
static int g_texCount = 0;

static C3D_Tex g_whiteTex;
static C3D_Tex g_fontTex;
static C3D_Tex g_ringTex;
static C3D_Tex g_fizzTex;

// Crisp 5x7 ASCII bitmap font (chars 32..126, 5px wide x 7px tall in top-left of each 8x8 cell).
// Rendered at exact integer pixel scales (5x7, 10x14, 25x35) so every letter is tall, razor-sharp, and legible on 3DS!
static const uint8_t s_font5x7[95][7] = {
    {0x00,0x00,0x00,0x00,0x00,0x00,0x00}, // ' '
    {0x20,0x20,0x20,0x20,0x20,0x00,0x20}, // '!'
    {0x50,0x50,0x50,0x00,0x00,0x00,0x00}, // '"'
    {0x50,0xF8,0x50,0x50,0xF8,0x50,0x00}, // '#'
    {0x20,0x78,0xA0,0x70,0x28,0xF0,0x20}, // '$'
    {0xC8,0xC8,0x10,0x20,0x40,0x98,0x98}, // '%'
    {0x40,0xA0,0xA0,0x40,0xA8,0x90,0x68}, // '&'
    {0x20,0x20,0x40,0x00,0x00,0x00,0x00}, // '''
    {0x10,0x20,0x40,0x40,0x40,0x20,0x10}, // '('
    {0x40,0x20,0x10,0x10,0x10,0x20,0x40}, // ')'
    {0x00,0x20,0xA8,0x70,0xA8,0x20,0x00}, // '*'
    {0x00,0x20,0x20,0xF8,0x20,0x20,0x00}, // '+'
    {0x00,0x00,0x00,0x00,0x00,0x20,0x40}, // ','
    {0x00,0x00,0x00,0xF8,0x00,0x00,0x00}, // '-'
    {0x00,0x00,0x00,0x00,0x00,0x60,0x60}, // '.'
    {0x08,0x10,0x10,0x20,0x40,0x40,0x80}, // '/'
    {0x70,0x88,0x98,0xA8,0xC8,0x88,0x70}, // '0'
    {0x20,0x60,0x20,0x20,0x20,0x20,0x70}, // '1'
    {0x70,0x88,0x08,0x10,0x20,0x40,0xF8}, // '2'
    {0xF8,0x10,0x20,0x10,0x08,0x88,0x70}, // '3'
    {0x10,0x30,0x50,0x90,0xF8,0x10,0x10}, // '4'
    {0xF8,0x80,0xF0,0x08,0x08,0x88,0x70}, // '5'
    {0x30,0x40,0x80,0xF0,0x88,0x88,0x70}, // '6'
    {0xF8,0x08,0x10,0x20,0x40,0x40,0x40}, // '7'
    {0x70,0x88,0x88,0x70,0x88,0x88,0x70}, // '8'
    {0x70,0x88,0x88,0x78,0x08,0x10,0x60}, // '9'
    {0x00,0x20,0x20,0x00,0x20,0x20,0x00}, // ':'
    {0x00,0x20,0x20,0x00,0x20,0x20,0x40}, // ';'
    {0x10,0x20,0x40,0x80,0x40,0x20,0x10}, // '<'
    {0x00,0x00,0xF8,0x00,0xF8,0x00,0x00}, // '='
    {0x40,0x20,0x10,0x08,0x10,0x20,0x40}, // '>'
    {0x70,0x88,0x08,0x10,0x20,0x00,0x20}, // '?'
    {0x70,0x88,0xB8,0xA8,0xB8,0x80,0x70}, // '@'
    {0x70,0x88,0x88,0xF8,0x88,0x88,0x88}, // 'A'
    {0xF0,0x88,0x88,0xF0,0x88,0x88,0xF0}, // 'B'
    {0x70,0x88,0x80,0x80,0x80,0x88,0x70}, // 'C'
    {0xE0,0x90,0x88,0x88,0x88,0x90,0xE0}, // 'D'
    {0xF8,0x80,0x80,0xF0,0x80,0x80,0xF8}, // 'E'
    {0xF8,0x80,0x80,0xF0,0x80,0x80,0x80}, // 'F'
    {0x70,0x88,0x80,0xB8,0x88,0x88,0x78}, // 'G'
    {0x88,0x88,0x88,0xF8,0x88,0x88,0x88}, // 'H'
    {0x70,0x20,0x20,0x20,0x20,0x20,0x70}, // 'I'
    {0x38,0x10,0x10,0x10,0x10,0x90,0x60}, // 'J'
    {0x88,0x90,0xA0,0xC0,0xA0,0x90,0x88}, // 'K'
    {0x80,0x80,0x80,0x80,0x80,0x80,0xF8}, // 'L'
    {0x88,0xD8,0xA8,0xA8,0x88,0x88,0x88}, // 'M'
    {0x88,0xC8,0xA8,0x98,0x88,0x88,0x88}, // 'N'
    {0x70,0x88,0x88,0x88,0x88,0x88,0x70}, // 'O'
    {0xF0,0x88,0x88,0xF0,0x80,0x80,0x80}, // 'P'
    {0x70,0x88,0x88,0x88,0xA8,0x90,0x68}, // 'Q'
    {0xF0,0x88,0x88,0xF0,0xA0,0x90,0x88}, // 'R'
    {0x78,0x80,0x80,0x70,0x08,0x08,0xF0}, // 'S'
    {0xF8,0x20,0x20,0x20,0x20,0x20,0x20}, // 'T'
    {0x88,0x88,0x88,0x88,0x88,0x88,0x70}, // 'U'
    {0x88,0x88,0x88,0x88,0x88,0x50,0x20}, // 'V'
    {0x88,0x88,0x88,0xA8,0xA8,0xD8,0x88}, // 'W'
    {0x88,0x88,0x50,0x20,0x50,0x88,0x88}, // 'X'
    {0x88,0x88,0x50,0x20,0x20,0x20,0x20}, // 'Y'
    {0xF8,0x08,0x10,0x20,0x40,0x80,0xF8}, // 'Z'
    {0x70,0x40,0x40,0x40,0x40,0x40,0x70}, // '['
    {0x80,0x40,0x40,0x20,0x10,0x10,0x08}, // '\'
    {0x70,0x10,0x10,0x10,0x10,0x10,0x70}, // ']'
    {0x20,0x50,0x88,0x00,0x00,0x00,0x00}, // '^'
    {0x00,0x00,0x00,0x00,0x00,0x00,0xF8}, // '_'
    {0x40,0x20,0x10,0x00,0x00,0x00,0x00}, // '`'
    {0x00,0x00,0x70,0x08,0x78,0x88,0x78}, // 'a'
    {0x80,0x80,0xF0,0x88,0x88,0x88,0xF0}, // 'b'
    {0x00,0x00,0x70,0x80,0x80,0x80,0x70}, // 'c'
    {0x08,0x08,0x78,0x88,0x88,0x88,0x78}, // 'd'
    {0x00,0x00,0x70,0x88,0xF8,0x80,0x70}, // 'e'
    {0x30,0x48,0x40,0xE0,0x40,0x40,0x40}, // 'f'
    {0x00,0x00,0x78,0x88,0x78,0x08,0x70}, // 'g'
    {0x80,0x80,0xF0,0x88,0x88,0x88,0x88}, // 'h'
    {0x20,0x00,0x60,0x20,0x20,0x20,0x70}, // 'i'
    {0x10,0x00,0x30,0x10,0x10,0x90,0x60}, // 'j'
    {0x80,0x80,0x90,0xA0,0xC0,0xA0,0x90}, // 'k'
    {0x60,0x20,0x20,0x20,0x20,0x20,0x70}, // 'l'
    {0x00,0x00,0xD0,0xA8,0xA8,0xA8,0x88}, // 'm'
    {0x00,0x00,0xF0,0x88,0x88,0x88,0x88}, // 'n'
    {0x00,0x00,0x70,0x88,0x88,0x88,0x70}, // 'o'
    {0x00,0x00,0xF0,0x88,0xF0,0x80,0x80}, // 'p'
    {0x00,0x00,0x78,0x88,0x78,0x08,0x08}, // 'q'
    {0x00,0x00,0xB0,0xC8,0x80,0x80,0x80}, // 'r'
    {0x00,0x00,0x78,0x80,0x70,0x08,0xF0}, // 's'
    {0x40,0x40,0xF0,0x40,0x40,0x48,0x30}, // 't'
    {0x00,0x00,0x88,0x88,0x88,0x88,0x78}, // 'u'
    {0x00,0x00,0x88,0x88,0x88,0x50,0x20}, // 'v'
    {0x00,0x00,0x88,0x88,0xA8,0xA8,0x50}, // 'w'
    {0x00,0x00,0x88,0x50,0x20,0x50,0x88}, // 'x'
    {0x00,0x00,0x88,0x88,0x78,0x08,0x70}, // 'y'
    {0x00,0x00,0xF8,0x10,0x20,0x40,0xF8}, // 'z'
    {0x18,0x20,0x20,0x40,0x20,0x20,0x18}, // '{'
    {0x20,0x20,0x20,0x20,0x20,0x20,0x20}, // '|'
    {0xC0,0x20,0x20,0x10,0x20,0x20,0xC0}, // '}'
    {0x40,0xA8,0x10,0x00,0x00,0x00,0x00}, // '~'
};

static inline int morton8(int x, int y) {
    return (x & 1) | ((y & 1) << 1) | ((x & 2) << 1) | ((y & 2) << 2) | ((x & 4) << 2) | ((y & 4) << 3);
}

void tex_upload_rgb565_linear(C3D_Tex* tex, const uint16_t* src, int w, int h) {
    uint16_t* dst = (uint16_t*)tex->data;
    // PICA200 tile row 0 = top of image (v=1.0), tile row H/8-1 = bottom (v=0.0)
    for (int y = 0; y < h; y++) {
        int ty = y >> 3, my = y & 7;
        for (int x = 0; x < w; x++) {
            int tile = ty * (w >> 3) + (x >> 3);
            dst[tile * 64 + morton8(x & 7, my)] = src[y * w + x];
        }
    }
    GSPGPU_FlushDataCache(tex->data, (size_t)w * (size_t)h * 2);
}

void tex_upload_rgba4_linear(C3D_Tex* tex, const uint16_t* src, int w, int h) {
    uint16_t* dst = (uint16_t*)tex->data;
    for (int y = 0; y < h; y++) {
        int ty = y >> 3, my = y & 7;
        for (int x = 0; x < w; x++) {
            int tile = ty * (w >> 3) + (x >> 3);
            dst[tile * 64 + morton8(x & 7, my)] = src[y * w + x];
        }
    }
    GSPGPU_FlushDataCache(tex->data, (size_t)w * (size_t)h * 2);
}

static void build_white_tex(void) {
    C3D_TexInit(&g_whiteTex, 8, 8, GPU_RGB565);
    C3D_TexSetFilter(&g_whiteTex, GPU_NEAREST, GPU_NEAREST);
    uint16_t buf[64];
    for (int i = 0; i < 64; i++) buf[i] = 0xFFFF;
    tex_upload_rgb565_linear(&g_whiteTex, buf, 8, 8);
}

static void build_font_tex(void) {
    // 16x8 grid of 8x8 glyphs = 128x64 RGBA4444
    C3D_TexInit(&g_fontTex, 128, 64, GPU_RGBA4);
    C3D_TexSetFilter(&g_fontTex, GPU_NEAREST, GPU_NEAREST);
    C3D_TexSetWrap(&g_fontTex, GPU_CLAMP_TO_EDGE, GPU_CLAMP_TO_EDGE);
    uint16_t* buf = (uint16_t*)calloc(128 * 64, sizeof(uint16_t));
    for (int c = 0; c < 95; c++) {
        int gx = (c & 15) * 8;
        int gy = (c >> 4) * 8;
        for (int row = 0; row < 7; row++) {
            uint8_t bits = s_font5x7[c][row];
            for (int col = 0; col < 5; col++) {
                if (bits & (0x80 >> col)) {
                    buf[(gy + row) * 128 + (gx + col)] = 0xFFFF;
                }
            }
        }
    }
    tex_upload_rgba4_linear(&g_fontTex, buf, 128, 64);
    free(buf);
}

static void build_portal_ring_tex(void) {
    // 64x64 procedural elliptical portal ring (white tintable to blue/orange)
    C3D_TexInit(&g_ringTex, 64, 64, GPU_RGBA4);
    C3D_TexSetFilter(&g_ringTex, GPU_LINEAR, GPU_LINEAR);
    C3D_TexSetWrap(&g_ringTex, GPU_CLAMP_TO_EDGE, GPU_CLAMP_TO_EDGE);
    uint16_t* buf = (uint16_t*)calloc(64 * 64, sizeof(uint16_t));
    for (int y = 0; y < 64; y++) {
        float ny = (y + 0.5f) / 32.0f - 1.0f;
        for (int x = 0; x < 64; x++) {
            float nx = (x + 0.5f) / 32.0f - 1.0f;
            float r = sqrtf(nx * nx + ny * ny);
            // Glowing ring around r = 0.86 (inner hole < 0.72 transparent, outer > 1.0 transparent)
            float d = fabsf(r - 0.86f);
            float a = 1.0f - d / 0.16f;
            if (a < 0.0f) a = 0.0f;
            if (a > 1.0f) a = 1.0f;
            float core = 1.0f - d / 0.06f;
            if (core < 0.0f) core = 0.0f;
            // white core, slightly tinted outer halo (shader multiplies by portal color)
            int lum = (int)((0.75f + 0.25f * core) * 15.0f);
            if (lum > 15) lum = 15;
            int alpha = (int)(a * 15.0f + 0.5f);
            buf[y * 64 + x] = (uint16_t)((lum << 12) | (lum << 8) | (lum << 4) | alpha);
        }
    }
    tex_upload_rgba4_linear(&g_ringTex, buf, 64, 64);
    free(buf);
}

static void build_fizzler_tex(void) {
    // 64x64 semi-transparent blue stained-glass / crystalline emancipation grill texture
    C3D_TexInit(&g_fizzTex, 64, 64, GPU_RGBA4);
    C3D_TexSetFilter(&g_fizzTex, GPU_LINEAR, GPU_LINEAR);
    C3D_TexSetWrap(&g_fizzTex, GPU_REPEAT, GPU_REPEAT);
    uint16_t* buf = (uint16_t*)calloc(64 * 64, sizeof(uint16_t));
    for (int y = 0; y < 64; y++) {
        for (int x = 0; x < 64; x++) {
            // Diamond stained-glass pane pattern + subtle horizontal energy scanlines
            int d1 = (x + y) & 15;
            int d2 = (x - y + 64) & 15;
            bool seam = (d1 == 0 || d2 == 0);
            int cell = (((x + y) >> 4) ^ ((x - y + 64) >> 4)) & 3;
            float wave = 0.5f + 0.5f * sinf((float)y * 0.3927f + (float)x * 0.098f);
            int r, g, b, a;
            if (seam) {
                // Bright glowing cyan-white stained-glass lead line
                r = 9; g = 14; b = 15; a = 11;
            } else {
                // Translucent blue/cyan glass panes with subtle variation per facet
                r = 2 + cell;
                g = 8 + cell + (int)(wave * 2.5f);
                b = 14 + (cell > 1 ? 1 : 0);
                a = 6 + (int)(wave * 2.0f);
            }
            if (r > 15) r = 15;
            if (g > 15) g = 15;
            if (b > 15) b = 15;
            if (a > 15) a = 15;
            buf[y * 64 + x] = (uint16_t)((r << 12) | (g << 8) | (b << 4) | a);
        }
    }
    tex_upload_rgba4_linear(&g_fizzTex, buf, 64, 64);
    free(buf);
}

void tex_init(void) {
    memset(g_texs, 0, sizeof(g_texs));
    g_texCount = 0;
    build_white_tex();
    build_font_tex();
    build_portal_ring_tex();
    build_fizzler_tex();
}

void tex_clear_map_cache(void) {
    // Never shift pinned textures so pointers stored in pinned models (like w_portalgun.mdl) stay valid forever!
    for (int i = 0; i < MAX_TEXTURES; i++) {
        if (g_texs[i].loaded && !g_texs[i].pinned) {
            C3D_TexDelete(&g_texs[i].tex);
            g_texs[i].loaded = false;
            g_texs[i].name[0] = 0;
        }
    }
    int high = 0;
    for (int i = 0; i < MAX_TEXTURES; i++) {
        if (g_texs[i].loaded) high = i + 1;
    }
    g_texCount = high;
}

void tex_shutdown(void) {
    for (int i = 0; i < MAX_TEXTURES; i++) {
        if (g_texs[i].loaded) C3D_TexDelete(&g_texs[i].tex);
    }
    g_texCount = 0;
    C3D_TexDelete(&g_whiteTex);
    C3D_TexDelete(&g_fontTex);
    C3D_TexDelete(&g_ringTex);
    C3D_TexDelete(&g_fizzTex);
}

C3D_Tex* tex_white(void) { return &g_whiteTex; }
C3D_Tex* tex_font(void) { return &g_fontTex; }
C3D_Tex* tex_portal_ring(void) { return &g_ringTex; }
C3D_Tex* tex_fizzler(void) { return &g_fizzTex; }

P3Tex* tex_load(const char* name) {
    if (!name || !name[0]) return NULL;
    int freeSlot = -1;
    for (int i = 0; i < MAX_TEXTURES; i++) {
        if (g_texs[i].loaded) {
            if (strcmp(g_texs[i].name, name) == 0) return &g_texs[i];
        } else if (freeSlot < 0) {
            freeSlot = i;
        }
    }
    if (freeSlot < 0) return NULL;

    char path[256];
    snprintf(path, sizeof(path), "%s/tex/%s.p3t", P3_BASE_DIR, name);
    FILE* f = fopen(path, "rb");
    if (!f) return NULL;

    char magic[4];
    if (fread(magic, 1, 4, f) != 4 || memcmp(magic, "P3T1", 4) != 0) { fclose(f); return NULL; }
    uint16_t w = 0, h = 0, flags = 0;
    uint8_t fmt = 0, levels = 1, avg[4] = {255, 255, 255, 0};
    fread(&w, 2, 1, f);
    fread(&h, 2, 1, f);
    fread(&fmt, 1, 1, f);
    fread(&levels, 1, 1, f);
    fread(&flags, 2, 1, f);
    fread(avg, 1, 4, f);

    GPU_TEXCOLOR gfmt = (fmt == 1) ? GPU_RGBA4 : (fmt == 2 ? GPU_RGBA5551 : GPU_RGB565);
    int maxLvl = (levels > 1) ? (levels - 1) : 0;
    int calcMax = C3D_TexCalcMaxLevel(w, h);
    if (maxLvl > calcMax) maxLvl = calcMax;

    P3Tex* t = &g_texs[freeSlot];
    memset(t, 0, sizeof(*t));
    strncpy(t->name, name, sizeof(t->name) - 1);
    t->w = w; t->h = h; t->fmt = fmt; t->levels = (uint8_t)(maxLvl + 1);
    t->flags = flags;
    t->avgR = avg[0]; t->avgG = avg[1]; t->avgB = avg[2];

    C3D_TexInitParams p = { w, h, (u8)maxLvl, gfmt, GPU_TEX_2D, false };
    if (!C3D_TexInitWithParams(&t->tex, NULL, p)) {
        fclose(f);
        return NULL;
    }

    // Read mip levels directly into PICA200 tiled linear buffer
    size_t off = 0;
    int mw = w, mh = h;
    for (int l = 0; l <= maxLvl; l++) {
        size_t sz = (size_t)mw * (size_t)mh * 2;
        if (fread((uint8_t*)t->tex.data + off, 1, sz, f) != sz) break;
        off += sz;
        mw >>= 1; mh >>= 1;
    }
    fclose(f);

    GSPGPU_FlushDataCache(t->tex.data, off);
    C3D_TexSetFilter(&t->tex, GPU_LINEAR, GPU_LINEAR);
    if (maxLvl > 0) C3D_TexSetFilterMipmap(&t->tex, GPU_NEAREST);
    C3D_TexSetWrap(&t->tex, GPU_REPEAT, GPU_REPEAT);
    t->loaded = true;
    if (freeSlot + 1 > g_texCount) g_texCount = freeSlot + 1;
    return t;
}
