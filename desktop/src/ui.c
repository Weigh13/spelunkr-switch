#include "ui.h"
#include "log.h"
#include <SDL_ttf.h>
#include <math.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#ifndef M_PI
#define M_PI 3.14159265358979323846
#endif

static SDL_Renderer* R;
static char font_dir[512];
static const char* FONT_FILES[FONT_COUNT] = { "Inter.ttf", "Inter.ttf", "VT323-Regular.ttf", "ShareTechMono-Regular.ttf" };

// ---------------------------------------------------------------- fonts (one TTF_Font per file and size)

typedef struct { int font, px; TTF_Font* f; } FontSlot;
static FontSlot fonts[48];
static int nfonts;

static TTF_Font* font_at(FontId id, int px) {
    for (int i = 0; i < nfonts; i++) if (fonts[i].font == (int)id && fonts[i].px == px) return fonts[i].f;
    if (nfonts >= (int)(sizeof(fonts) / sizeof(fonts[0]))) return fonts[0].f;
    char path[700];
    snprintf(path, sizeof(path), "%s/%s", font_dir, FONT_FILES[id]);
    TTF_Font* f = TTF_OpenFont(path, px);
    if (!f) { log_printf("ui: font %s: %s", path, TTF_GetError()); return nfonts ? fonts[0].f : NULL; }
    if (id == FONT_UI_BOLD) TTF_SetFontStyle(f, TTF_STYLE_BOLD);
    TTF_SetFontHinting(f, id == FONT_VCR ? TTF_HINTING_MONO : TTF_HINTING_LIGHT);
    fonts[nfonts].font = id; fonts[nfonts].px = px; fonts[nfonts].f = f;
    nfonts++;
    return f;
}

// ---------------------------------------------------------------- text cache

typedef struct {
    uint32_t hash;
    int font, px;
    char* s;
    SDL_Texture* t;
    int w, h;
    uint32_t used;          // frame number last drawn
} TextEntry;
#define TCACHE 512
static TextEntry tc[TCACHE];
static uint32_t frame_no;

unsigned ui_dbg_size, ui_dbg_render;     // per-frame counters (reset by the caller), for the slow-frame log
unsigned ui_dbg_deferred;                // texts left for the next frame (over the budget)
// Rendering a new string costs ~5-10 ms on the Switch (shaping + rasterizing + a texture
// upload); opening the guide needs 25-45 new ones at once, which froze the screen for
// 100-700 ms. Past this much rendering in one frame, new strings wait for the next frame
// (they fill in over a few frames instead) - cached ones always draw.
static double text_budget_ms, text_spent_ms;
void ui_set_text_budget(double ms) { text_budget_ms = ms; }

static uint32_t fnv(const char* s, int font, int px) {
    uint32_t h = 2166136261u ^ (uint32_t)(font * 131 + px);
    for (; *s; s++) h = (h ^ (uint8_t)*s) * 16777619u;
    return h;
}

static TextEntry* text_get(FontId f, int px, const char* s) {
    if (!s || !*s) return NULL;
    uint32_t h = fnv(s, f, px);
    int lru = 0;
    for (int i = 0; i < TCACHE; i++) {
        TextEntry* e = &tc[i];
        if (e->t && e->hash == h && e->font == (int)f && e->px == px && !strcmp(e->s, s)) { e->used = frame_no; return e; }
        if (!tc[i].t) { lru = i; break; }
        if (tc[i].used < tc[lru].used) lru = i;
    }
    if (text_budget_ms > 0 && text_spent_ms >= text_budget_ms) { ui_dbg_deferred++; return NULL; }
    TTF_Font* font = font_at(f, px);
    if (!font) return NULL;
    SDL_Color white = { 255, 255, 255, 255 };
    ui_dbg_render++;
    uint64_t t0 = SDL_GetPerformanceCounter();
    SDL_Surface* surf = TTF_RenderUTF8_Blended(font, s, white);
    if (!surf) return NULL;
    TextEntry* e = &tc[lru];
    if (e->t) { SDL_DestroyTexture(e->t); free(e->s); }
    e->t = SDL_CreateTextureFromSurface(R, surf);
    text_spent_ms += (SDL_GetPerformanceCounter() - t0) * 1000.0 / SDL_GetPerformanceFrequency();
    SDL_SetTextureBlendMode(e->t, SDL_BLENDMODE_BLEND);
    e->w = surf->w; e->h = surf->h;
    SDL_FreeSurface(surf);
    e->hash = h; e->font = f; e->px = px; e->s = strdup(s); e->used = frame_no;
    return e;
}

void ui_frame_begin(void) { frame_no++; text_spent_ms = 0; }

// Measures without rendering: TTF_SizeUTF8 uses the glyph cache, so asking about
// many candidate strings (fitting, wrapping) never fills the texture cache.
// Width cache: measuring shapes the text (HarfBuzz on the Switch), which is slow on its
// CPU, and the guide asks about the same strings every frame (wrapping, fitting, ticker).
typedef struct { uint32_t hash; int font, px; float w; char* s; } WidthEntry;
#define WCACHE 2048
static WidthEntry wc[WCACHE];

float ui_text_width(FontId f, int px, const char* s) {
    if (!s || !*s) return 0;
    uint32_t h = fnv(s, f, px);
    WidthEntry* e = &wc[h % WCACHE];
    if (e->s && e->hash == h && e->font == (int)f && e->px == px && !strcmp(e->s, s)) return e->w;
    ui_dbg_size++;
    TTF_Font* font = font_at(f, px);
    int w = 0, hh = 0;
    if (!font || TTF_SizeUTF8(font, s, &w, &hh) != 0) return 0;
    free(e->s);
    e->s = strdup(s); e->hash = h; e->font = f; e->px = px; e->w = (float)w;
    return (float)w;
}

static float draw_entry(TextEntry* e, float x, float y, Rgba c, int align) {
    if (!e) return 0;
    if (align == ALIGN_CENTER) x -= e->w / 2.0f;
    else if (align == ALIGN_RIGHT) x -= e->w;
    SDL_SetTextureColorMod(e->t, c.r, c.g, c.b);
    SDL_SetTextureAlphaMod(e->t, c.a);
    SDL_FRect d = { roundf(x), roundf(y), (float)e->w, (float)e->h };
    SDL_RenderCopyF(R, e->t, NULL, &d);
    return (float)e->w;
}

float ui_text(FontId f, int px, float x, float y, Rgba c, int align, const char* s) {
    return draw_entry(text_get(f, px, s), x, y, c, align);
}

float ui_text_shadow(FontId f, int px, float x, float y, Rgba c, int align, const char* s) {
    TextEntry* e = text_get(f, px, s);
    int o = px >= 40 ? 3 : 2;
    draw_entry(e, x + o, y + o, rgba(0, (uint8_t)(c.a * 0.6f)), align);
    return draw_entry(e, x, y, c, align);
}

float ui_text_glow(FontId f, int px, float x, float y, Rgba c, Rgba glow, int align, const char* s) {
    TextEntry* e = text_get(f, px, s);
    if (!e) return 0;
    SDL_SetTextureBlendMode(e->t, SDL_BLENDMODE_ADD);
    static const float off[8][2] = { {-2,0},{2,0},{0,-2},{0,2},{-1.5f,-1.5f},{1.5f,1.5f},{-1.5f,1.5f},{1.5f,-1.5f} };
    for (int i = 0; i < 8; i++) draw_entry(e, x + off[i][0], y + off[i][1], glow, align);
    SDL_SetTextureBlendMode(e->t, SDL_BLENDMODE_BLEND);
    int o = px >= 40 ? 3 : 2;
    draw_entry(e, x + o, y + o, rgba(0, (uint8_t)(c.a * 0.55f)), align);
    return draw_entry(e, x, y, c, align);
}

typedef struct { uint32_t hash; int font, px, mw; char* s; char* fit; } FitEntry;
#define FCACHE 512
static FitEntry fc[FCACHE];

float ui_text_fit(FontId f, int px, float x, float y, Rgba c, int align, float max_w, const char* s) {
    if (!s || !*s) return 0;
    if (ui_text_width(f, px, s) <= max_w) return ui_text(f, px, x, y, c, align, s);
    uint32_t hk = fnv(s, f, px) ^ ((uint32_t)max_w * 2654435761u);
    FitEntry* fe = &fc[hk % FCACHE];
    if (fe->s && fe->hash == hk && fe->font == (int)f && fe->px == px && fe->mw == (int)max_w && !strcmp(fe->s, s))
        return ui_text(f, px, x, y, c, align, fe->fit);
    char buf[512];
    size_t len = strlen(s);
    if (len > sizeof(buf) - 4) len = sizeof(buf) - 4;
    // Binary search for the longest prefix that fits with an ellipsis (measured, not rendered).
    size_t lo = 1, hi = len, best = 1;
    while (lo <= hi) {
        size_t mid = (lo + hi) / 2, n = mid;
        while (n > 1 && ((unsigned char)s[n] & 0xC0) == 0x80) n--;     // don't cut a UTF-8 letter in half
        memcpy(buf, s, n);
        while (n > 1 && buf[n - 1] == ' ') n--;
        memcpy(buf + n, "\xE2\x80\xA6", 4);                             // …
        if (ui_text_width(f, px, buf) <= max_w) { best = mid; lo = mid + 1; } else { if (mid == 0) break; hi = mid - 1; }
    }
    size_t n = best;
    while (n > 1 && ((unsigned char)s[n] & 0xC0) == 0x80) n--;
    memcpy(buf, s, n);
    while (n > 1 && buf[n - 1] == ' ') n--;
    memcpy(buf + n, "\xE2\x80\xA6", 4);
    free(fe->s); free(fe->fit);
    fe->s = strdup(s); fe->fit = strdup(buf); fe->hash = hk; fe->font = f; fe->px = px; fe->mw = (int)max_w;
    return ui_text(f, px, x, y, c, align, buf);
}

float ui_text_block(FontId f, int px, float cx, float y, float max_w, Rgba c, const char* s) {
    // Splits on explicit newlines, then wraps each line by words.
    char line[512], word_line[512];
    float y0 = y, lh = px * 1.15f;
    const char* p = s;
    while (p && *p) {
        const char* nl = strchr(p, '\n');
        size_t n = nl ? (size_t)(nl - p) : strlen(p);
        if (n >= sizeof(line)) n = sizeof(line) - 1;
        memcpy(line, p, n); line[n] = 0;
        word_line[0] = 0;
        char* save = NULL;
        for (char* w = strtok_r(line, " ", &save); w; w = strtok_r(NULL, " ", &save)) {
            char tryb[600];
            snprintf(tryb, sizeof(tryb), "%s%s%s", word_line, word_line[0] ? " " : "", w);
            if (word_line[0] && ui_text_width(f, px, tryb) > max_w) {
                ui_text_shadow(f, px, cx, y, c, ALIGN_CENTER, word_line);
                y += lh;
                snprintf(word_line, sizeof(word_line), "%s", w);
            } else snprintf(word_line, sizeof(word_line), "%s", tryb);
        }
        if (word_line[0]) ui_text_shadow(f, px, cx, y, c, ALIGN_CENTER, word_line);
        y += lh;
        p = nl ? nl + 1 : NULL;
    }
    return y - y0;
}

// ---------------------------------------------------------------- shapes

void ui_rect(float x, float y, float w, float h, Rgba c) {
    SDL_SetRenderDrawBlendMode(R, SDL_BLENDMODE_BLEND);
    SDL_SetRenderDrawColor(R, c.r, c.g, c.b, c.a);
    SDL_FRect q = { x, y, w, h };
    SDL_RenderFillRectF(R, &q);
}

static SDL_Color sc(Rgba c) { SDL_Color s = { c.r, c.g, c.b, c.a }; return s; }
static Rgba mix(Rgba a, Rgba b, float t) {
    Rgba o = { (uint8_t)(a.r + (b.r - a.r) * t), (uint8_t)(a.g + (b.g - a.g) * t), (uint8_t)(a.b + (b.b - a.b) * t), (uint8_t)(a.a + (b.a - a.a) * t) };
    return o;
}

// Rounded rectangle as a triangle fan from its centre; colour runs left to right.
#define ARC 8
void ui_round_rect_grad(float x, float y, float w, float h, float rad, Rgba left, Rgba right) {
    if (rad > w / 2) rad = w / 2;
    if (rad > h / 2) rad = h / 2;
    SDL_FPoint pts[4 * (ARC + 1)];
    int n = 0;
    const float cxs[4] = { x + w - rad, x + rad, x + rad, x + w - rad };
    const float cys[4] = { y + rad, y + rad, y + h - rad, y + h - rad };
    for (int k = 0; k < 4; k++) {
        for (int i = 0; i <= ARC; i++) {
            float a = (float)(-M_PI / 2 * k - M_PI / 2 * i / ARC);     // corners: top-right, top-left, bottom-left, bottom-right
            pts[n].x = cxs[k] + cosf(a) * rad;
            pts[n].y = cys[k] + sinf(a) * rad;
            n++;
        }
    }
    SDL_Vertex v[4 * (ARC + 1) + 1];
    int idx[3 * 4 * (ARC + 1)];
    v[0].position.x = x + w / 2; v[0].position.y = y + h / 2;
    v[0].color = sc(mix(left, right, 0.5f));
    for (int i = 0; i < n; i++) {
        v[i + 1].position = pts[i];
        v[i + 1].color = sc(mix(left, right, w > 0 ? (pts[i].x - x) / w : 0));
        v[i + 1].tex_coord.x = v[i + 1].tex_coord.y = 0;
    }
    v[0].tex_coord.x = v[0].tex_coord.y = 0;
    int m = 0;
    for (int i = 0; i < n; i++) { idx[m++] = 0; idx[m++] = 1 + i; idx[m++] = 1 + (i + 1) % n; }
    SDL_RenderGeometry(R, NULL, v, n + 1, idx, m);
}

void ui_round_rect(float x, float y, float w, float h, float rad, Rgba c) { ui_round_rect_grad(x, y, w, h, rad, c, c); }

void ui_round_outline(float x, float y, float w, float h, float rad, float t, Rgba c) {
    // A ring: outer rounded rect minus inner, drawn as quads between the two outlines.
    SDL_FPoint o[4 * (ARC + 1)], in[4 * (ARC + 1)];
    int n = 0;
    float ri = rad - t > 0 ? rad - t : 0;
    const float cxs[4] = { x + w - rad, x + rad, x + rad, x + w - rad };
    const float cys[4] = { y + rad, y + rad, y + h - rad, y + h - rad };
    for (int k = 0; k < 4; k++) for (int i = 0; i <= ARC; i++) {
        float a = (float)(-M_PI / 2 * k - M_PI / 2 * i / ARC);
        o[n].x = cxs[k] + cosf(a) * rad;  o[n].y = cys[k] + sinf(a) * rad;
        in[n].x = cxs[k] + cosf(a) * ri;  in[n].y = cys[k] + sinf(a) * ri;
        n++;
    }
    SDL_Vertex v[8 * (ARC + 1)];
    int idx[6 * 4 * (ARC + 1)], m = 0;
    for (int i = 0; i < n; i++) {
        v[2 * i].position = o[i]; v[2 * i + 1].position = in[i];
        v[2 * i].color = v[2 * i + 1].color = sc(c);
        v[2 * i].tex_coord.x = v[2 * i].tex_coord.y = v[2 * i + 1].tex_coord.x = v[2 * i + 1].tex_coord.y = 0;
    }
    for (int i = 0; i < n; i++) {
        int a = 2 * i, b = 2 * ((i + 1) % n);
        idx[m++] = a; idx[m++] = a + 1; idx[m++] = b;
        idx[m++] = b; idx[m++] = a + 1; idx[m++] = b + 1;
    }
    SDL_RenderGeometry(R, NULL, v, 2 * n, idx, m);
}

void ui_grad_v(float x, float y, float w, float h, Rgba top, Rgba bottom) {
    SDL_Vertex v[4] = {
        { { x, y }, sc(top), { 0, 0 } }, { { x + w, y }, sc(top), { 0, 0 } },
        { { x + w, y + h }, sc(bottom), { 0, 0 } }, { { x, y + h }, sc(bottom), { 0, 0 } },
    };
    int idx[6] = { 0, 1, 2, 0, 2, 3 };
    SDL_RenderGeometry(R, NULL, v, 4, idx, 6);
}

void ui_corner_mask(float x, float y, float w, float h, float rad, Rgba c) {
    const float cx[4] = { x + rad, x + w - rad, x + w - rad, x + rad };
    const float cy[4] = { y + rad, y + rad, y + h - rad, y + h - rad };
    const float px[4] = { x, x + w, x + w, x };
    const float py[4] = { y, y, y + h, y + h };
    for (int k = 0; k < 4; k++) {
        SDL_Vertex v[ARC + 2];
        int idx[3 * ARC], m = 0;
        v[0].position.x = px[k]; v[0].position.y = py[k]; v[0].color = sc(c); v[0].tex_coord.x = v[0].tex_coord.y = 0;
        float a0 = (float)(M_PI + k * M_PI / 2);                 // top-left corner arc starts at 180 degrees
        for (int i = 0; i <= ARC; i++) {
            float a = a0 + (float)(M_PI / 2) * i / ARC;
            v[i + 1].position.x = cx[k] + cosf(a) * rad; v[i + 1].position.y = cy[k] + sinf(a) * rad;
            v[i + 1].color = sc(c); v[i + 1].tex_coord.x = v[i + 1].tex_coord.y = 0;
        }
        for (int i = 0; i < ARC; i++) { idx[m++] = 0; idx[m++] = 1 + i; idx[m++] = 2 + i; }
        SDL_RenderGeometry(R, NULL, v, ARC + 2, idx, m);
    }
}

void ui_clip(float x, float y, float w, float h) {
    SDL_Rect r = { (int)x, (int)y, (int)(w + 0.5f), (int)(h + 0.5f) };
    SDL_RenderSetClipRect(R, &r);
}
void ui_unclip(void) { SDL_RenderSetClipRect(R, NULL); }

Rgba ui_text_on(Rgba bg) {
    float l = 0.299f * bg.r + 0.587f * bg.g + 0.114f * bg.b;
    return l > 160 ? rgba(0x10131F, 255) : rgba(0xFFFFFF, 255);
}

// ---------------------------------------------------------------- TV snow and CRT

#define SNOW_W 320
#define SNOW_H 180
static SDL_Texture* snow_tex;
static SDL_Texture* scan_tex;
static SDL_Texture* vig_tex;
static uint32_t xs = 0x2545F491;

void ui_snow(float x, float y, float w, float h, uint8_t alpha) {
    if (!snow_tex) return;
    void* px; int pitch;
    if (SDL_LockTexture(snow_tex, NULL, &px, &pitch) == 0) {
        static float roll;
        roll += 0.9f; if (roll > SNOW_H + 40) roll = -40;   // a faint rolling band, like an old set
        for (int j = 0; j < SNOW_H; j++) {
            uint32_t* row = (uint32_t*)((uint8_t*)px + j * pitch);
            float band = fabsf(j - roll) < 18 ? 1.25f : 1.0f;
            for (int i = 0; i < SNOW_W; i++) {
                xs ^= xs << 13; xs ^= xs >> 17; xs ^= xs << 5;
                int v = (int)((xs >> 24) * band);
                if (v > 255) v = 255;
                row[i] = 0xFF000000u | (uint32_t)v << 16 | (uint32_t)v << 8 | (uint32_t)v;
            }
        }
        SDL_UnlockTexture(snow_tex);
    }
    SDL_SetTextureAlphaMod(snow_tex, alpha);
    SDL_FRect d = { x, y, w, h };
    SDL_RenderCopyF(R, snow_tex, NULL, &d);
}

static void make_crt_textures(void) {
    // Scanlines: every third row of the 720-line canvas darkened (scaled with the window).
    scan_tex = SDL_CreateTexture(R, SDL_PIXELFORMAT_ARGB8888, SDL_TEXTUREACCESS_STATIC, 4, UI_H);
    uint32_t* sp = calloc((size_t)4 * UI_H, 4);
    for (int j = 0; j < UI_H; j++) {
        uint32_t a = (j % 3 == 2) ? 0x70 : (j % 3 == 1 ? 0x18 : 0x00);
        for (int i = 0; i < 4; i++) sp[j * 4 + i] = a << 24;
    }
    SDL_UpdateTexture(scan_tex, NULL, sp, 4 * 4);
    free(sp);
    SDL_SetTextureBlendMode(scan_tex, SDL_BLENDMODE_BLEND);
    // Vignette: darker toward the corners, like a curved tube.
    const int VW = 320, VH = 180;
    vig_tex = SDL_CreateTexture(R, SDL_PIXELFORMAT_ARGB8888, SDL_TEXTUREACCESS_STATIC, VW, VH);
    uint32_t* vp = malloc((size_t)VW * VH * 4);
    for (int j = 0; j < VH; j++) for (int i = 0; i < VW; i++) {
        float dx = (i + 0.5f) / VW * 2 - 1, dy = (j + 0.5f) / VH * 2 - 1;
        float d = sqrtf(dx * dx * 0.85f + dy * dy * 1.0f);
        float a = d < 0.62f ? 0 : (d - 0.62f) / 0.75f;
        if (a > 1) a = 1;
        a = a * a * 235;
        vp[j * VW + i] = (uint32_t)a << 24;
    }
    SDL_UpdateTexture(vig_tex, NULL, vp, VW * 4);
    free(vp);
    SDL_SetTextureBlendMode(vig_tex, SDL_BLENDMODE_BLEND);
    SDL_SetTextureScaleMode(vig_tex, SDL_ScaleModeLinear);
}

// CRT looks, after the masks people pick most in CRT shaders (libretro's crt-royale,
// guest-advanced, Megatron): Trinitron aperture grille, consumer-TV slot mask, arcade/monitor
// dot (shadow) mask, and the sharp studio PVM. SDL's renderer has no shaders, so each look is
// a pre-made texture multiplied over the picture (SDL_BLENDMODE_MOD), plus scanlines, a
// vignette and, for the consumer set, rounded tube corners.
static SDL_Texture* mask_tex[CRT_STYLES], *mask_soft[CRT_STYLES];   // (soft: a faint mask, for the TVs in the sets and rooms)
static SDL_Texture* corner_tex;
static SDL_Texture* pvm_tex;

static uint32_t target_fmt = SDL_PIXELFORMAT_ARGB8888;
void ui_set_target_format(uint32_t f) { target_fmt = f; }
uint32_t ui_target_format(void) { return target_fmt; }

const char* ui_crt_name(int style) {
    static const char* N[CRT_STYLES] = { "Clean", "Scanlines", "Trinitron", "Consumer TV", "Arcade", "Studio PVM" };
    return style >= 0 && style < CRT_STYLES ? N[style] : N[0];
}

// Multiply masks at the 1280x720 canvas: 3-pixel RGB triads (about 430 across, like a 20" set).
static SDL_Texture* make_mask(int style, float depth) {
    uint32_t* px = malloc((size_t)UI_W * UI_H * 4);
    if (!px) return NULL;
    const uint8_t HI = 255, LO = (uint8_t)(255 - 87 * depth);   // lit / unlit phosphor (multiplier; 168 at full depth)
    for (int y = 0; y < UI_H; y++) for (int x = 0; x < UI_W; x++) {
        int c;                                          // which phosphor this pixel is (0 R, 1 G, 2 B)
        uint8_t dim = 255;
        if (style == CRT_TRINITRON) c = x % 3;                                  // vertical stripes
        else if (style == CRT_SLOT) {                                           // stripes cut into slots, staggered
            c = x % 3;
            int col = x / 3, row = (y + (col & 1) * 2) % 4;
            if (row == 3) dim = (uint8_t)(255 - 115 * depth);
        } else {                                                                // dot triads, every other row shifted
            c = (x + (y / 2 % 2) * 2) % 3;
            if (y % 2 == 1) dim = (uint8_t)(255 - 50 * depth);
        }
        uint8_t r = c == 0 ? HI : LO, g = c == 1 ? HI : LO, b = c == 2 ? HI : LO;
        r = (uint8_t)(r * dim / 255); g = (uint8_t)(g * dim / 255); b = (uint8_t)(b * dim / 255);
        px[y * UI_W + x] = 0xFF000000u | (uint32_t)r << 16 | (uint32_t)g << 8 | b;
    }
    SDL_Texture* t = SDL_CreateTexture(R, SDL_PIXELFORMAT_ARGB8888, SDL_TEXTUREACCESS_STATIC, UI_W, UI_H);
    if (t) {
        SDL_UpdateTexture(t, NULL, px, UI_W * 4);
        SDL_SetTextureBlendMode(t, SDL_BLENDMODE_MOD);
        SDL_SetTextureScaleMode(t, SDL_ScaleModeNearest);
    }
    free(px);
    return t;
}

static void make_extra_crt(void) {
    // PVM: fine, dark lines between every pair of canvas rows (sharp 480-line studio look).
    pvm_tex = SDL_CreateTexture(R, SDL_PIXELFORMAT_ARGB8888, SDL_TEXTUREACCESS_STATIC, 4, UI_H);
    uint32_t* sp = calloc((size_t)4 * UI_H, 4);
    for (int j = 0; j < UI_H; j++) for (int i = 0; i < 4; i++) sp[j * 4 + i] = (uint32_t)(j % 3 == 2 ? 0xA8 : 0) << 24;
    SDL_UpdateTexture(pvm_tex, NULL, sp, 4 * 4); free(sp);
    SDL_SetTextureBlendMode(pvm_tex, SDL_BLENDMODE_BLEND);
    // Tube corners: black outside a softly rounded rectangle.
    const int CW = 640, CH = 360; const float RAD = 34;
    corner_tex = SDL_CreateTexture(R, SDL_PIXELFORMAT_ARGB8888, SDL_TEXTUREACCESS_STATIC, CW, CH);
    uint32_t* cp = malloc((size_t)CW * CH * 4);
    for (int y = 0; y < CH; y++) for (int x = 0; x < CW; x++) {
        float dx = x < RAD ? RAD - x : x > CW - 1 - RAD ? x - (CW - 1 - RAD) : 0;
        float dy = y < RAD ? RAD - y : y > CH - 1 - RAD ? y - (CH - 1 - RAD) : 0;
        float d = sqrtf(dx * dx + dy * dy) - RAD + 1.5f;               // > 0 outside the rounded edge
        float a = d <= 0 ? 0 : d >= 1.5f ? 1 : d / 1.5f;
        cp[y * CW + x] = (uint32_t)(a * 255) << 24;
    }
    SDL_UpdateTexture(corner_tex, NULL, cp, CW * 4); free(cp);
    SDL_SetTextureBlendMode(corner_tex, SDL_BLENDMODE_BLEND);
    SDL_SetTextureScaleMode(corner_tex, SDL_ScaleModeLinear);
}

bool ui_crt_masked(int style) { return style == CRT_TRINITRON || style == CRT_SLOT || style == CRT_SHADOW; }

void ui_crt(float x, float y, float w, float h, float strength) { ui_crt_style(x, y, w, h, CRT_SCANLINES, strength); }

void ui_crt_style(float x, float y, float w, float h, int style, float strength) {
    if (strength <= 0 || style <= CRT_OFF || style >= CRT_STYLES) return;
    uint8_t a = (uint8_t)(strength > 1 ? 255 : strength * 255);
    SDL_FRect d = { x, y, w, h };
    if (!pvm_tex) make_extra_crt();
    if (ui_crt_masked(style)) {
        bool soft = strength < 0.6f;                            // (a mask can't fade - MOD ignores alpha - so a faint one is its own texture)
        SDL_Texture** mt = soft ? &mask_soft[style] : &mask_tex[style];
        if (!*mt) *mt = make_mask(style, soft ? 0.4f : 1.0f);
        if (*mt) {                                              // the mask, at canvas scale (crop for a small PiP)
            SDL_Rect src = { 0, 0, (int)(w < UI_W ? w : UI_W), (int)(h < UI_H ? h : UI_H) };
            SDL_RenderCopyF(R, *mt, &src, &d);
        }
    }
    SDL_Texture* lines = style == CRT_PVM ? pvm_tex : scan_tex;
    SDL_SetTextureAlphaMod(lines, (uint8_t)(a * (style == CRT_TRINITRON || style == CRT_SHADOW ? 0.55f : 1.0f)));
    SDL_RenderCopyF(R, lines, NULL, &d);
    float vig = style == CRT_PVM ? 0.45f : style == CRT_SLOT ? 1.0f : 0.8f;
    SDL_SetTextureAlphaMod(vig_tex, (uint8_t)(a * vig));
    SDL_RenderCopyF(R, vig_tex, NULL, &d);
    if (style == CRT_SLOT && corner_tex) { SDL_SetTextureAlphaMod(corner_tex, a); SDL_RenderCopyF(R, corner_tex, NULL, &d); }
}

void ui_button_glyph(float cx, float cy, const char* label, Rgba bg, Rgba fg) {
    float w = ui_text_width(FONT_UI_BOLD, 15, label);
    float bw = w + 14 < 26 ? 26 : w + 14;
    ui_round_rect(cx - bw / 2, cy - 13, bw, 26, 13, bg);
    ui_text(FONT_UI_BOLD, 15, cx, cy - 10, fg, ALIGN_CENTER, label);
}

Rgba ui_parse_color(const char* hex, uint32_t fallback) {
    if (!hex || hex[0] != '#' || strlen(hex) < 7) return rgba(fallback, 255);
    return rgba((uint32_t)strtoul(hex + 1, NULL, 16), 255);
}

// ---------------------------------------------------------------- init

bool ui_init(SDL_Renderer* r, const char* dir) {
    R = r;
    snprintf(font_dir, sizeof(font_dir), "%s", dir);
    if (TTF_Init() < 0) { log_printf("ui: TTF_Init failed: %s", TTF_GetError()); return false; }
    snow_tex = SDL_CreateTexture(R, SDL_PIXELFORMAT_ARGB8888, SDL_TEXTUREACCESS_STREAMING, SNOW_W, SNOW_H);
    SDL_SetTextureBlendMode(snow_tex, SDL_BLENDMODE_BLEND);
    make_crt_textures();
    return font_at(FONT_UI, 20) != NULL;
}

void ui_quit(void) {
    for (int i = 0; i < TCACHE; i++) if (tc[i].t) { SDL_DestroyTexture(tc[i].t); free(tc[i].s); tc[i].t = NULL; }
    for (int i = 0; i < nfonts; i++) TTF_CloseFont(fonts[i].f);
    nfonts = 0;
    if (snow_tex) SDL_DestroyTexture(snow_tex);
    if (scan_tex) SDL_DestroyTexture(scan_tex);
    if (vig_tex) SDL_DestroyTexture(vig_tex);
    for (int i = 0; i < CRT_STYLES; i++) { if (mask_tex[i]) SDL_DestroyTexture(mask_tex[i]); if (mask_soft[i]) SDL_DestroyTexture(mask_soft[i]); }
    if (corner_tex) SDL_DestroyTexture(corner_tex);
    if (pvm_tex) SDL_DestroyTexture(pvm_tex);
    TTF_Quit();
}

// ---------------------------------------------------------------- shapes (reaction icons)

void ui_ellipse(float cx, float cy, float rx, float ry, Rgba c) {
    enum { N = 28 };
    SDL_Vertex v[N + 1];
    int idx[N * 3];
    SDL_Color col = { c.r, c.g, c.b, c.a };
    v[0].position = (SDL_FPoint){ cx, cy }; v[0].color = col; v[0].tex_coord = (SDL_FPoint){ 0, 0 };
    for (int i = 0; i < N; i++) {
        float a = (float)i / N * 6.2831853f;
        v[i + 1].position = (SDL_FPoint){ cx + cosf(a) * rx, cy + sinf(a) * ry };
        v[i + 1].color = col; v[i + 1].tex_coord = (SDL_FPoint){ 0, 0 };
        idx[i * 3] = 0; idx[i * 3 + 1] = i + 1; idx[i * 3 + 2] = (i + 1) % N + 1;
    }
    SDL_RenderGeometry(R, NULL, v, N + 1, idx, N * 3);
}

void ui_tri(float x0, float y0, float x1, float y1, float x2, float y2, Rgba c) {
    SDL_Color col = { c.r, c.g, c.b, c.a };
    SDL_Vertex v[3] = {
        { { x0, y0 }, col, { 0, 0 } }, { { x1, y1 }, col, { 0, 0 } }, { { x2, y2 }, col, { 0, 0 } },
    };
    SDL_RenderGeometry(R, NULL, v, 3, NULL, 0);
}

void ui_line(float x0, float y0, float x1, float y1, float thick, Rgba c) {
    float dx = x1 - x0, dy = y1 - y0, l = sqrtf(dx * dx + dy * dy);
    if (l <= 0) return;
    float nx = -dy / l * thick / 2, ny = dx / l * thick / 2;
    SDL_Color col = { c.r, c.g, c.b, c.a };
    SDL_Vertex v[4] = {
        { { x0 + nx, y0 + ny }, col, { 0, 0 } }, { { x1 + nx, y1 + ny }, col, { 0, 0 } },
        { { x1 - nx, y1 - ny }, col, { 0, 0 } }, { { x0 - nx, y0 - ny }, col, { 0, 0 } },
    };
    int idx[6] = { 0, 1, 2, 0, 2, 3 };
    SDL_RenderGeometry(R, NULL, v, 4, idx, 6);
}

// ---- Seasonal touches (spelunkr.tv's Holiday Spirit channel): its row in the website's guide
// has snow falling through it; this follows the calendar the same way all year.
#include <time.h>
int ui_season(void) {
    time_t t = time(NULL); struct tm lt;
#ifdef _WIN32
    localtime_s(&lt, &t);
#else
    localtime_r(&t, &lt);
#endif
    int md = (lt.tm_mon + 1) * 100 + lt.tm_mday;
    if (md >= 1125 || md <= 106) return SEASON_SNOW;          // the holidays: snow, like the website
    if (md >= 201 && md <= 214) return SEASON_HEARTS;
    if (md >= 320 && md <= 620) return SEASON_PETALS;
    if (md >= 621 && md <= 921) return SEASON_FIREFLIES;
    if (md >= 922 && md <= 1124) return SEASON_LEAVES;
    return SEASON_FLURRY;                                     // the rest of winter: a lighter snow
}
static float season_rnd(int i, int k) { uint32_t h = (uint32_t)i * 374761393u + (uint32_t)k * 668265263u; h = (h ^ (h >> 13)) * 1274126177u; return ((h ^ (h >> 16)) & 0xFFFF) / 65535.0f; }
void ui_season_fx(float x, float y, float w, float h, uint8_t a) {
    double t = SDL_GetTicks64() / 1000.0;
    int s = ui_season();
    if (s == SEASON_SNOW || s == SEASON_FLURRY) {
        // Two tiled layers of flakes drifting down (the website's: 40 px tiles every 3.5 s, 60 px every 8 s).
        static const float L1[4][3] = { { 6, 7, 1.9f }, { 27, 15, 1.7f }, { 17, 29, 1.9f }, { 35, 35, 1.6f } };
        static const float L2[5][3] = { { 12, 4, 1.3f }, { 44, 13, 1.4f }, { 30, 31, 1.3f }, { 53, 42, 1.4f }, { 7, 49, 1.3f } };
        for (int layer = 0; layer < 2; layer++) {
            float tile = layer ? 60 : 40, period = layer ? 8.0f : 3.5f;
            int n = layer ? 5 : 4;
            if (s == SEASON_FLURRY && layer == 0) continue;
            float off = (float)fmod(t / period, 1.0) * tile;
            uint8_t al = (uint8_t)(a * (layer ? 0.6f : 0.9f));
            for (float ty = -tile; ty < h; ty += tile) for (float tx = 0; tx < w; tx += tile) for (int i = 0; i < n; i++) {
                const float* d = layer ? L2[i] : L1[i];
                float px = x + tx + d[0], py = y + ty + d[1] + off;
                if (px < x + 2 || px > x + w - 2 || py < y + 2 || py > y + h - 2) continue;
                ui_ellipse(px, py, d[2], d[2], rgba(0xFFFFFF, al));
            }
        }
        return;
    }
    int n = (int)(w * h / 900) + 2;
    for (int i = 0; i < n; i++) {
        float sp = 0.6f + season_rnd(i, 1) * 0.8f;
        float u = season_rnd(i, 2), ph = season_rnd(i, 3);
        if (s == SEASON_FIREFLIES) {                             // slow glowing dots that blink
            float px = x + fmodf(u * w + sinf((float)t * 0.5f * sp + ph * 6) * 12 + w, w), py = y + 4 + season_rnd(i, 4) * (h - 8) + cosf((float)t * 0.4f * sp + ph * 5) * 5;
            float b = 0.5f + 0.5f * sinf((float)t * 2.2f * sp + ph * 6.28f);
            if (py < y + 2 || py > y + h - 2) continue;
            ui_ellipse(px, py, 5, 5, rgba(0xFFE070, (uint8_t)(a * 0.18f * b)));
            ui_ellipse(px, py, 1.8f, 1.8f, rgba(0xFFF4B0, (uint8_t)(a * b)));
            continue;
        }
        bool up = s == SEASON_HEARTS;                            // hearts float up; leaves and petals fall
        float travel = h + 20, prog = (float)fmod(t * 9 * sp / travel + ph, 1.0);
        float py = up ? y + h + 6 - prog * travel : y - 6 + prog * travel;
        float px = x + u * w + sinf((float)t * 1.3f * sp + ph * 6.28f) * 6;
        if (py < y + 3 || py > y + h - 3 || px < x + 3 || px > x + w - 3) continue;
        if (s == SEASON_HEARTS) {
            Rgba c = rgba(i % 2 ? 0xFF6B8A : 0xFF3D5E, (uint8_t)(a * 0.85f));
            ui_ellipse(px - 2, py - 1, 2.4f, 2.4f, c); ui_ellipse(px + 2, py - 1, 2.4f, 2.4f, c);
            ui_tri(px - 4.3f, py - 0.2f, px + 4.3f, py - 0.2f, px, py + 4.5f, c);
        } else {
            static const uint32_t LEAF[3] = { 0xE0782A, 0xC8501E, 0xE8B040 }, PETAL[2] = { 0xFFC8DC, 0xFFE4EE };
            uint32_t col = s == SEASON_LEAVES ? LEAF[i % 3] : PETAL[i % 2];
            float an = (float)t * 2 * sp + ph * 6.28f, r = s == SEASON_LEAVES ? 3.2f : 2.4f;
            float ca = cosf(an) * r, sa = sinf(an) * r * 0.55f;
            ui_tri(px - ca, py - sa, px + sa, py - ca * 0.4f, px + ca, py + sa, rgba(col, (uint8_t)(a * 0.85f)));
            ui_tri(px - ca, py - sa, px - sa, py + ca * 0.4f, px + ca, py + sa, rgba(col, (uint8_t)(a * 0.85f)));
        }
    }
}
bool ui_season_channel(const char* id) { return id && !strcmp(id, "holiday-spirit"); }
