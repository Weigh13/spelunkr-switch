// TV frames and scenes (see views.h). Each view is painted once into a 1280x720 RGBA
// canvas by a small software painter (anti-aliased shapes, wood grain, wallpaper...),
// with see-through holes where the TV picture and other moving things show. At draw
// time: what's behind the holes (the TV picture, a snowy window...), then the painted
// view, then what moves in front (fire, tree lights, a swinging pendulum...).
#include "views.h"
#include "ui.h"
#include "log.h"
#include <stdio.h>
#include <math.h>
#include <stdlib.h>
#include <string.h>
#include <time.h>

#ifndef M_PI
#define M_PI 3.14159265358979323846
#endif
#define W UI_W
#define H UI_H

// ================================================================ the painter

static uint32_t* px;          // ARGB, W*H (only while painting)

static float clampf(float v, float a, float b) { return v < a ? a : v > b ? b : v; }
static uint32_t hash3(int x, int y, int s) {
    uint32_t h = (uint32_t)x * 374761393u + (uint32_t)y * 668265263u + (uint32_t)s * 2246822519u;
    h = (h ^ (h >> 13)) * 1274126177u;
    return h ^ (h >> 16);
}
static float rnd2(int x, int y, int s) { return (hash3(x, y, s) & 0xFFFF) / 65535.0f; }
static float vnoise(float x, float y, int s) {               // smooth value noise, 0..1
    int ix = (int)floorf(x), iy = (int)floorf(y);
    float fx = x - ix, fy = y - iy;
    fx = fx * fx * (3 - 2 * fx); fy = fy * fy * (3 - 2 * fy);
    float a = rnd2(ix, iy, s), b = rnd2(ix + 1, iy, s), c = rnd2(ix, iy + 1, s), d = rnd2(ix + 1, iy + 1, s);
    return a + (b - a) * fx + (c - a) * fy + (a - b - c + d) * fx * fy;
}
static uint32_t mix(uint32_t a, uint32_t b, float t) {      // 0xRRGGBB
    t = clampf(t, 0, 1);
    int r = (int)(((a >> 16) & 255) + ((((int)(b >> 16) & 255) - (int)((a >> 16) & 255)) * t));
    int g = (int)(((a >> 8) & 255) + ((((int)(b >> 8) & 255) - (int)((a >> 8) & 255)) * t));
    int bl = (int)((a & 255) + ((((int)b & 255) - (int)(a & 255)) * t));
    return (uint32_t)(r << 16 | g << 8 | bl);
}
static uint32_t shade(uint32_t c, float k) { return k >= 1 ? mix(c, 0xFFFFFF, k - 1) : mix(0x000000, c, k); }

// Source-over onto the canvas (straight alpha).
static void put(int x, int y, uint32_t c, float a) {
    if (x < 0 || y < 0 || x >= W || y >= H || a <= 0) return;
    if (a > 1) a = 1;
    uint32_t d = px[y * W + x];
    float da = (d >> 24) / 255.0f, oa = a + da * (1 - a);
    if (oa <= 0) return;
    float k = a / oa;
    uint32_t rgb = mix(d & 0xFFFFFF, c, da > 0 ? k : 1);
    px[y * W + x] = (uint32_t)(oa * 255 + 0.5f) << 24 | rgb;
}

// Paints: what colour a shape is at each pixel.
typedef struct { int kind; uint32_t a, b; float p1, p2; int seed; } Paint;
enum { P_SOLID, P_VGRAD, P_HGRAD, P_WOOD_H, P_WOOD_V, P_BRUSHED, P_FABRIC, P_SPECKLE, P_RADIAL };
#define SOL(c) (&(Paint){ P_SOLID, (c), 0, 0, 0, 0 })
#define VG(c0, c1, y0, y1) (&(Paint){ P_VGRAD, (c0), (c1), (y0), (y1), 0 })
#define HG(c0, c1, x0, x1) (&(Paint){ P_HGRAD, (c0), (c1), (x0), (x1), 0 })
#define WOODH(c0, c1, s) (&(Paint){ P_WOOD_H, (c0), (c1), 0, 0, (s) })
#define WOODV(c0, c1, s) (&(Paint){ P_WOOD_V, (c0), (c1), 0, 0, (s) })
#define BRUSH(c0, c1) (&(Paint){ P_BRUSHED, (c0), (c1), 0, 0, 3 })
#define FABRIC(c0, c1) (&(Paint){ P_FABRIC, (c0), (c1), 0, 0, 5 })
#define SPECK(c0, c1, s) (&(Paint){ P_SPECKLE, (c0), (c1), 0, 0, (s) })

static uint32_t paint_at(const Paint* p, int x, int y) {
    switch (p->kind) {
    case P_VGRAD: return mix(p->a, p->b, (y - p->p1) / (p->p2 - p->p1));
    case P_HGRAD: return mix(p->a, p->b, (x - p->p1) / (p->p2 - p->p1));
    case P_WOOD_H: case P_WOOD_V: {                       // grain rings along the board
        float u = p->kind == P_WOOD_H ? (float)x : (float)y, v = p->kind == P_WOOD_H ? (float)y : (float)x;
        float n = vnoise(u * 0.004f, v * 0.05f, p->seed) * 30 + vnoise(u * 0.02f, v * 0.2f, p->seed + 1) * 4;
        float ring = 0.5f + 0.5f * sinf((v + n) * 0.55f);
        float t = ring * ring * 0.6f + vnoise(u * 0.05f, v * 0.9f, p->seed + 2) * 0.25f;
        return mix(p->a, p->b, t);
    }
    case P_BRUSHED: return mix(p->a, p->b, 0.5f + 0.5f * (vnoise(x * 0.01f, y * 1.3f, p->seed) - 0.5f) * 1.6f);
    case P_FABRIC: {                                       // speaker cloth weave
        float w = ((x / 2 + y / 2) & 1) ? 0.35f : 0.65f;
        return mix(p->a, p->b, w * 0.6f + rnd2(x, y, 9) * 0.4f);
    }
    case P_SPECKLE: return mix(p->a, p->b, rnd2(x, y, p->seed) * 0.6f + vnoise(x * 0.08f, y * 0.08f, p->seed + 3) * 0.4f);
    default: return p->a;
    }
}

// Signed distance to a rounded box (negative inside).
static float sd_rrect(float x, float y, float bx, float by, float bw, float bh, float r) {
    float cx = bx + bw / 2, cy = by + bh / 2;
    float qx = fabsf(x - cx) - (bw / 2 - r), qy = fabsf(y - cy) - (bh / 2 - r);
    float ox = qx > 0 ? qx : 0, oy = qy > 0 ? qy : 0;
    return sqrtf(ox * ox + oy * oy) + (qx > qy ? (qx < 0 ? qx : 0) : (qy < 0 ? qy : 0)) - r;
}

static void rrect(float x, float y, float w, float h, float r, const Paint* p, float a) {
    int x0 = (int)floorf(x) - 1, y0 = (int)floorf(y) - 1, x1 = (int)ceilf(x + w) + 1, y1 = (int)ceilf(y + h) + 1;
    if (r > w / 2) r = w / 2;
    if (r > h / 2) r = h / 2;
    for (int j = y0; j < y1; j++) for (int i = x0; i < x1; i++) {
        float cov = clampf(0.5f - sd_rrect(i + 0.5f, j + 0.5f, x, y, w, h, r), 0, 1);
        if (cov > 0) put(i, j, paint_at(p, i, j), cov * a);
    }
}
static void rect(float x, float y, float w, float h, const Paint* p, float a) { rrect(x, y, w, h, 0, p, a); }

// Soft-edged (feathered) rounded box: shadows and glows.
static void soft(float x, float y, float w, float h, float r, float feather, uint32_t c, float a) {
    int x0 = (int)(x - feather), y0 = (int)(y - feather), x1 = (int)(x + w + feather), y1 = (int)(y + h + feather);
    for (int j = y0; j < y1; j++) for (int i = x0; i < x1; i++) {
        float d = sd_rrect(i + 0.5f, j + 0.5f, x, y, w, h, r);
        float cov = clampf(0.5f - d / feather, 0, 1);
        if (cov > 0) put(i, j, c, cov * cov * a);
    }
}

static void ellipse(float cx, float cy, float rx, float ry, const Paint* p, float a) {
    int x0 = (int)(cx - rx) - 1, x1 = (int)(cx + rx) + 2, y0 = (int)(cy - ry) - 1, y1 = (int)(cy + ry) + 2;
    float m = rx < ry ? rx : ry;
    for (int j = y0; j < y1; j++) for (int i = x0; i < x1; i++) {
        float dx = (i + 0.5f - cx) / rx, dy = (j + 0.5f - cy) / ry;
        float d = (sqrtf(dx * dx + dy * dy) - 1) * m;
        float cov = clampf(0.5f - d, 0, 1);
        if (cov > 0) put(i, j, paint_at(p, i, j), cov * a);
    }
}
static void soft_ellipse(float cx, float cy, float rx, float ry, uint32_t c, float a) {   // radial falloff
    for (int j = (int)(cy - ry); j < (int)(cy + ry) + 1; j++) for (int i = (int)(cx - rx); i < (int)(cx + rx) + 1; i++) {
        float dx = (i + 0.5f - cx) / rx, dy = (j + 0.5f - cy) / ry, d = 1 - sqrtf(dx * dx + dy * dy);
        if (d > 0) put(i, j, c, d * d * a);
    }
}

static bool in_poly(const float* p, int n, float x, float y) {
    bool in = false;
    for (int i = 0, j = n - 1; i < n; j = i++) {
        float xi = p[i * 2], yi = p[i * 2 + 1], xj = p[j * 2], yj = p[j * 2 + 1];
        if ((yi > y) != (yj > y) && x < (xj - xi) * (y - yi) / (yj - yi) + xi) in = !in;
    }
    return in;
}
static void poly(const float* p, int n, const Paint* pt, float a) {   // 4 samples a pixel
    float bx0 = 1e9f, by0 = 1e9f, bx1 = -1e9f, by1 = -1e9f;
    for (int i = 0; i < n; i++) {
        if (p[i * 2] < bx0) bx0 = p[i * 2];
        if (p[i * 2] > bx1) bx1 = p[i * 2];
        if (p[i * 2 + 1] < by0) by0 = p[i * 2 + 1];
        if (p[i * 2 + 1] > by1) by1 = p[i * 2 + 1];
    }
    static const float S[4][2] = { { 0.25f, 0.25f }, { 0.75f, 0.25f }, { 0.25f, 0.75f }, { 0.75f, 0.75f } };
    for (int j = (int)by0; j <= (int)by1; j++) for (int i = (int)bx0; i <= (int)bx1; i++) {
        int k = 0;
        for (int s = 0; s < 4; s++) k += in_poly(p, n, i + S[s][0], j + S[s][1]);
        if (k) put(i, j, paint_at(pt, i, j), k / 4.0f * a);
    }
}
#define POLY(pt, a, ...) do { const float pp_[] = { __VA_ARGS__ }; poly(pp_, (int)(sizeof(pp_) / sizeof(float) / 2), pt, a); } while (0)

static void line(float x0, float y0, float x1, float y1, float th, const Paint* p, float a) {   // capsule
    float minx = (x0 < x1 ? x0 : x1) - th, maxx = (x0 > x1 ? x0 : x1) + th;
    float miny = (y0 < y1 ? y0 : y1) - th, maxy = (y0 > y1 ? y0 : y1) + th;
    float dx = x1 - x0, dy = y1 - y0, L = dx * dx + dy * dy;
    for (int j = (int)miny; j <= (int)maxy; j++) for (int i = (int)minx; i <= (int)maxx; i++) {
        float t = L > 0 ? clampf(((i + 0.5f - x0) * dx + (j + 0.5f - y0) * dy) / L, 0, 1) : 0;
        float ex = i + 0.5f - (x0 + dx * t), ey = j + 0.5f - (y0 + dy * t);
        float cov = clampf(th / 2 + 0.5f - sqrtf(ex * ex + ey * ey), 0, 1);
        if (cov > 0) put(i, j, paint_at(p, i, j), cov * a);
    }
}

// Holes: make a rounded box (or polygon) see-through again.
static void punch(float x, float y, float w, float h, float r) {
    for (int j = (int)y - 1; j < (int)(y + h) + 2; j++) for (int i = (int)x - 1; i < (int)(x + w) + 2; i++) {
        if (i < 0 || j < 0 || i >= W || j >= H) continue;
        float cov = clampf(0.5f - sd_rrect(i + 0.5f, j + 0.5f, x, y, w, h, r), 0, 1);
        if (cov <= 0) continue;
        uint32_t d = px[j * W + i];
        float a = (d >> 24) / 255.0f * (1 - cov);
        px[j * W + i] = (uint32_t)(a * 255 + 0.5f) << 24 | (d & 0xFFFFFF);
    }
}
static void punch_poly(const float* p, int n) {
    float by0 = 1e9f, by1 = -1e9f, bx0 = 1e9f, bx1 = -1e9f;
    for (int i = 0; i < n; i++) {
        bx0 = fminf(bx0, p[i * 2]); bx1 = fmaxf(bx1, p[i * 2]); by0 = fminf(by0, p[i * 2 + 1]); by1 = fmaxf(by1, p[i * 2 + 1]);
    }
    static const float S[4][2] = { { 0.25f, 0.25f }, { 0.75f, 0.25f }, { 0.25f, 0.75f }, { 0.75f, 0.75f } };
    for (int j = (int)by0; j <= (int)by1; j++) for (int i = (int)bx0; i <= (int)bx1; i++) {
        int k = 0;
        for (int s = 0; s < 4; s++) k += in_poly(p, n, i + S[s][0], j + S[s][1]);
        if (!k || i < 0 || j < 0 || i >= W || j >= H) continue;
        uint32_t d = px[j * W + i];
        float a = (d >> 24) / 255.0f * (1 - k / 4.0f);
        px[j * W + i] = (uint32_t)(a * 255 + 0.5f) << 24 | (d & 0xFFFFFF);
    }
}

// A CRT's glass over a screen hole: darker toward the edges, a soft reflection top left.
static void glass(float x, float y, float w, float h, float r) {
    float edge = fminf(w, h) * 0.16f;
    for (int j = (int)y; j < (int)(y + h); j++) for (int i = (int)x; i < (int)(x + w); i++) {
        float d = -sd_rrect(i + 0.5f, j + 0.5f, x, y, w, h, r);
        if (d <= 0) continue;
        float v = clampf(1 - d / edge, 0, 1);
        if (v > 0) put(i, j, 0x000000, v * v * 0.55f);
        float gx = (i - x) / w, gy = (j - y) / h;                          // reflection
        float g = 1 - sqrtf((gx - 0.22f) * (gx - 0.22f) * 2.2f + (gy - 0.14f) * (gy - 0.14f) * 5);
        if (g > 0) put(i, j, 0xFFFFFF, g * 0.10f);
    }
}

// A round knob with ridges.
static void knob(float cx, float cy, float r, uint32_t c) {
    soft_ellipse(cx + 3, cy + 5, r + 6, r + 6, 0x000000, 0.45f);
    ellipse(cx, cy, r, r, VG(shade(c, 1.25f), shade(c, 0.6f), cy - r, cy + r), 1);
    for (int k = 0; k < 24; k++) {
        float an = k * (float)M_PI / 12;
        line(cx + cosf(an) * r * 0.78f, cy + sinf(an) * r * 0.78f, cx + cosf(an) * r * 0.97f, cy + sinf(an) * r * 0.97f, 1.2f, SOL(shade(c, 0.55f)), 0.7f);
    }
    ellipse(cx, cy, r * 0.7f, r * 0.7f, VG(shade(c, 1.15f), shade(c, 0.8f), cy - r, cy + r), 1);
}

// Speaker grille of round holes.
static void dot_grille(float x, float y, float w, float h, float pitch, uint32_t hole, float a) {
    for (float j = y + pitch / 2; j < y + h; j += pitch)
        for (float i = x + pitch / 2 + (((int)((j - y) / pitch)) & 1 ? pitch / 2 : 0); i < x + w - pitch / 3; i += pitch)
            ellipse(i, j, pitch * 0.22f, pitch * 0.22f, SOL(hole), a);
}

// ================================================================ views

typedef struct { float x, y, w, h, r; } Box;

typedef struct {
    const char* name;
    int osd;
    Box screen;                                   // the TV picture
    void (*paint)(void);
    void (*behind)(uint64_t t);                   // drawn before the painted view (seen through holes)
    void (*front)(uint64_t t, const ViewState* st);   // drawn after it (knobs, lights...)
} View;

static void tv_glass(const Box* s) { punch(s->x, s->y, s->w, s->h, s->r); glass(s->x, s->y, s->w, s->h, s->r); }

// ---- Sets: the set's front fills the sides of the screen; the picture sits in its 4:3 screen.
static const Box FR_S = { 160, 0, 960, 720, 26 };
static void frame_hole(void) {
    punch(FR_S.x, FR_S.y, FR_S.w, FR_S.h, FR_S.r);
    float edge = 46;                                              // a light CRT edge falloff
    for (int j = 0; j < H; j++) for (int i = (int)FR_S.x; i < (int)(FR_S.x + FR_S.w); i++) {
        float d = -sd_rrect(i + 0.5f, j + 0.5f, FR_S.x, FR_S.y, FR_S.w, FR_S.h, FR_S.r);
        if (d > 0 && d < edge) { float v = 1 - d / edge; put(i, j, 0x000000, v * v * 0.35f); }
    }
}
static void bezel_lip(uint32_t c) {                               // the inner lip right at the picture's edge
    rrect(FR_S.x - 10, -10, FR_S.w + 20, H + 20, FR_S.r + 10, SOL(c), 1);
}
// A raised push button (painted); its label is drawn live.
static void button(float x, float y, float w, float h, float r, uint32_t top, uint32_t bot) {
    soft(x + 2, y + 3, w, h, r, 5, 0x000000, 0.4f);
    rrect(x, y, w, h, r, VG(top, bot, y, y + h), 1);
    if (r * 2 >= h - 1) rrect(x + w * 0.3f, y + 3, w * 0.4f, 3, 1.5f, SOL(0xFFFFFF), 0.18f);   // round: a short highlight inside the curve
    else rrect(x + 2, y + 1, w - 4, 3, 2, SOL(0xFFFFFF), 0.18f);   // (a full-width one stuck out over the 90s power button)
}

// Realism passes shared by the sets: a light from above, worn edges, a fine grain, the depth
// of the screen's recess, screws.
static uint32_t hash2(int x, int y) { uint32_t h = (uint32_t)x * 374761393u + (uint32_t)y * 668265263u; h = (h ^ (h >> 13)) * 1274126177u; return h ^ (h >> 16); }
static void cabinet_light(void) {
    rect(0, 0, W, H, VG(0xFFFFFF, 0x000000, -200, H + 200), 0.10f);       // lit from above, darker low down
    rect(0, 0, 10, H, VG(0x000000, 0x000000, 0, H), 0.35f);               // the cabinet's rounded outer edges
    rect(W - 10, 0, 10, H, VG(0x000000, 0x000000, 0, H), 0.35f);
    rect(10, 0, 3, H, SOL(0xFFFFFF), 0.08f); rect(W - 13, 0, 3, H, SOL(0xFFFFFF), 0.06f);
}
static void grain(float a) {                                       // fine surface grain on the side panels
    for (int j = 0; j < H; j++) for (int i = 0; i < W; i++) {
        if (i >= FR_S.x - 14 && i < FR_S.x + FR_S.w + 14) { i = (int)(FR_S.x + FR_S.w + 14) - 1; continue; }
        uint32_t h = hash2(i, j);
        float n = ((h & 255) / 255.0f - 0.5f) * 2;
        put(i, j, n > 0 ? 0xFFFFFF : 0x000000, fabsf(n) * a);
    }
}
static void recess(float depth, float a) {                           // the screen sits in a shadowed recess
    for (int k = 0; k < (int)depth; k++) {
        float v = 1 - k / depth;
        rrect(FR_S.x - 14 - k, -14 - k, FR_S.w + 28 + 2 * k, H + 28 + 2 * k, FR_S.r + 14 + k, SOL(0x000000), a * v * v * 0.12f);
    }
}
static void screw(float cx, float cy, float r) {
    ellipse(cx + 1, cy + 1.5f, r, r, SOL(0x000000), 0.35f);
    ellipse(cx, cy, r, r, VG(0xE6E8EC, 0x7C8088, cy - r, cy + r), 1);
    line(cx - r * 0.65f, cy + r * 0.3f, cx + r * 0.65f, cy - r * 0.3f, r * 0.28f, SOL(0x3A3C42), 0.9f);
}

// Live parts drawn over the painted set.
static float vol_angle(float vol) { return (-135 + vol * 270) * (float)M_PI / 180 - (float)M_PI / 2; }   // (0 = straight up)
static void knob_mark(float cx, float cy, float r, float an, Rgba c) {     // the line across a knob that shows its turn
    ui_line(cx + cosf(an) * r * 0.18f, cy + sinf(an) * r * 0.18f, cx + cosf(an) * r * 0.92f, cy + sinf(an) * r * 0.92f, r * 0.13f, c);
    ui_ellipse(cx + cosf(an) * r * 0.78f, cy + sinf(an) * r * 0.78f, r * 0.08f, r * 0.08f, c);
}
static bool pressed(const ViewState* st, int what, int num) {
    return st->pressed == what && st->pressed_num == num && SDL_GetTicks64() - st->pressed_at < 180;
}
static bool flipped(const ViewState* st) { return st->spelunk_at && SDL_GetTicks64() - st->spelunk_at < 700; }

// 1950s: maroon Bakelite, cream speaker slats and knobs, a chrome Spelunk switch
static void paint_f50(void) {
    rect(0, 0, W, H, VG(0x6A1F1F, 0x3A0E0E, 0, H), 1);
    for (int i = 0; i < 2; i++) {
        float x = i ? 1134 : 14;
        rrect(x, 40, 132, 410, 34, VG(0x4A1414, 0x2E0A0A, 40, 450), 1);
        for (float y = 66; y < 430; y += 24) rrect(x + 18, y, 96, 11, 5, VG(0xEADBC0, 0xB9A47E, y, y + 11), 1);
    }
    soft(1160, 472, 80, 58, 12, 6, 0x000000, 0.45f);                         // the switch plate
    rrect(1158, 468, 84, 60, 12, BRUSH(0xE2DED4, 0xA8A296), 1);
    rrect(1191, 480, 18, 36, 9, SOL(0x24140E), 1);
    ellipse(1168, 498, 3, 3, SOL(0x6E685E), 1); ellipse(1232, 498, 3, 3, SOL(0x6E685E), 1);
    rrect(28, 462, 104, 30, 6, BRUSH(0xE8D49A, 0xA88E4E), 1);             // the maker's plate
    cabinet_light();
    grain(0.035f);
    recess(18, 1);
    bezel_lip(0xD8C8A4);
    rrect(FR_S.x - 10, -10, FR_S.w + 20, H + 20, FR_S.r + 10, VG(0xFFF4DC, 0xB8A27A, 0, H), 0.35f);   // the lip catches the light
    knob(80, 612, 44, 0xEADBC0);
    knob(1200, 612, 44, 0xEADBC0);
    frame_hole();
}
static void front_f50(uint64_t t, const ViewState* st) {
    (void)t;
    knob_mark(1200, 612, 44, st->ch_turn - (float)M_PI / 2, rgba(0x6A1F1F, 255));
    knob_mark(80, 612, 44, vol_angle(st->vol), rgba(0x6A1F1F, 255));
    float down = flipped(st) ? 1 : -1;                                       // the lever: up, down while it spins
    ui_line(1200, 498, 1200 + 4, 498 + down * 30, 8, rgba(0x9A968C, 255));
    ui_line(1199, 498, 1199 + 3, 498 + down * 30, 4, rgba(0xF4F2EC, 255));
    ui_ellipse(1202, 498 + down * 32, 9, 9, rgba(0xD8D4CA, 255));
    ui_ellipse(1200, 496 + down * 32, 4, 4, rgba(0xFFFFFF, 200));
    ui_text(FONT_UI_BOLD, 12, 1200, 536, rgba(0xEADBC0, 220), ALIGN_CENTER, "SPELUNK");
    ui_text(FONT_UI_BOLD, 12, 1200, 668, rgba(0xEADBC0, 220), ALIGN_CENTER, "CHANNEL");
    ui_text(FONT_UI_BOLD, 12, 80, 668, rgba(0xEADBC0, 220), ALIGN_CENTER, "VOLUME");
    ui_text(FONT_UI_BOLD, 15, 80, 468, rgba(0x4A3410, 255), ALIGN_CENTER, "Spelunkr");
}

// 1970s: walnut with chrome trim; a VHF dial that turns, a volume knob, a Spelunk toggle
static void paint_f70(void) {
    rect(0, 0, W, H, WOODV(0x6B3E1E, 0x3A1E0C, 7), 1);
    rrect(12, 24, 136, 672, 14, FABRIC(0x6B5A3E, 0x3E3322), 1);
    for (float y = 60; y < 690; y += 48) rect(12, y, 136, 3, SOL(0x2A2216), 0.6f);
    rrect(1132, 24, 136, 412, 14, BRUSH(0xB8A88A, 0x8E7E62), 1);
    ellipse(1200, 140, 62, 62, SOL(0x2A241C), 1);
    ellipse(1200, 140, 57, 57, VG(0x3A3228, 0x1E1A14, 80, 200), 1);
    knob(1200, 140, 25, 0xC9C2B4);
    knob(1200, 290, 36, 0xC9C2B4);
    rrect(1168, 372, 64, 34, 8, SOL(0x2A2216), 1);                           // the toggle's slot
    rrect(1171, 375, 58, 28, 6, VG(0x3E3426, 0x1E1810, 375, 403), 1);
    screw(1144, 36, 5); screw(1256, 36, 5); screw(1144, 424, 5); screw(1256, 424, 5);
    rrect(1132, 452, 136, 244, 14, FABRIC(0x6B5A3E, 0x3E3322), 1);
    cabinet_light();
    grain(0.03f);
    recess(16, 1);
    bezel_lip(0xC8C8C8);
    rrect(FR_S.x - 4, -4, FR_S.w + 8, H + 8, FR_S.r + 4, SOL(0x15120F), 1);
    frame_hole();
}
static void front_f70(uint64_t t, const ViewState* st) {
    (void)t;
    for (int n = 2; n <= 13; n++) {
        float an = (n - 2) * (float)M_PI / 6 - (float)M_PI / 2;
        char s[4]; snprintf(s, sizeof(s), "%d", n);
        bool on = atoi(st->dial ? st->dial : "0") == n;
        ui_text(FONT_UI_BOLD, 12, 1200 + cosf(an) * 43, 140 + sinf(an) * 43 - 7, rgba(on ? 0xFFB838 : 0xF2E6C8, 255), ALIGN_CENTER, s);
    }
    static float cur = -99;                                                  // the dial eases round to its place
    float want = st->ch_turn - (float)M_PI / 2;
    if (cur < -98) cur = want;
    cur += (want - cur) * 0.25f;
    knob_mark(1200, 140, 25, cur, rgba(0xD2500C, 255));
    knob_mark(1200, 290, 36, vol_angle(st->vol), rgba(0x3A2A14, 255));
    float lean = flipped(st) ? 1 : -1;                                       // the toggle: left, right while it spins
    ui_line(1200, 389, 1200 + lean * 18, 383, 9, rgba(0x8E8676, 255));
    ui_line(1200, 388, 1200 + lean * 18, 382, 5, rgba(0xEDE8DC, 255));
    ui_ellipse(1200 + lean * 19, 382, 6, 6, rgba(0xE0DACC, 255));
    ui_text(FONT_UI_BOLD, 12, 1200, 212, rgba(0x3A2A14, 230), ALIGN_CENTER, "VHF");
    ui_text(FONT_UI_BOLD, 12, 1200, 332, rgba(0x3A2A14, 230), ALIGN_CENTER, "VOLUME");
    ui_text(FONT_UI_BOLD, 12, 1200, 409, rgba(0x3A2A14, 230), ALIGN_CENTER, "SPELUNK");
    ui_text(FONT_UI_BOLD, 13, 1200, 30, rgba(0x2A1E0E, 240), ALIGN_CENTER, "SPELUNKR");
}

// 1980s: brushed silver, a red LED readout, a 0-9 keypad to punch in a channel
#define KP_X(c) (1129.0f + (c) * 48)
#define KP_Y(r) (110.0f + (r) * 50)
#define KP_S 46.0f
static const char* KP_LABEL[12] = { "1", "2", "3", "4", "5", "6", "7", "8", "9", "CH\xE2\x96\xBC", "0", "CH\xE2\x96\xB2" };
static void paint_f80(void) {
    rect(0, 0, W, H, BRUSH(0xC8CBD0, 0x9A9EA6), 1);
    dot_grille(14, 30, 132, 660, 12, 0x2A2C30, 1);
    rrect(1136, 30, 128, 70, 8, SOL(0x16080A), 1);
    rrect(1141, 35, 118, 60, 6, VG(0x2A0A0C, 0x120405, 35, 95), 1);
    for (int i = 0; i < 12; i++) button(KP_X(i % 3), KP_Y(i / 3), KP_S, KP_S, 7, 0xF0F1F4, 0xA8ABB2);
    button(1129, 318, 142, 46, 8, 0xF2B640, 0xB8781A);                       // Spelunk
    button(1129, 374, 142, 40, 8, 0xD84A3A, 0x8E2016);                       // Power
    dot_grille(1134, 446, 132, 246, 12, 0x2A2C30, 1);
    screw(24, 18, 5); screw(136, 18, 5); screw(24, 702, 5); screw(136, 702, 5);
    cabinet_light();
    grain(0.025f);
    recess(14, 1);
    bezel_lip(0x2A2C32);
    frame_hole();
}
static void front_f80(uint64_t t, const ViewState* st) {
    char d[8];
    if (st->entry && st->entry[0]) snprintf(d, sizeof(d), "%s%s", st->entry, (t / 300) % 2 ? "-" : " ");
    else if (st->dial && !st->dial[0]) snprintf(d, sizeof(d), "MY");             // (one of your channels)
    else snprintf(d, sizeof(d), "%02d", atoi(st->dial ? st->dial : "0"));
    ui_text_glow(FONT_VCR, 54, 1200, 40, rgba(0xFF3A2A, 255), rgba(0xFF2010, 120), ALIGN_CENTER, d);
    for (int i = 0; i < 12; i++) {
        bool p = i == 9 ? pressed(st, VT_CH_DOWN, 0) : i == 11 ? pressed(st, VT_CH_UP, 0) : pressed(st, VT_DIGIT, i == 10 ? 0 : i + 1);
        if (p) ui_round_rect(KP_X(i % 3), KP_Y(i / 3), KP_S, KP_S, 7, rgba(0x000000, 70));
        ui_text(FONT_UI_BOLD, i >= 9 && i != 10 ? 13 : 21, KP_X(i % 3) + KP_S / 2, KP_Y(i / 3) + (i >= 9 && i != 10 ? 15 : 10), rgba(0x30333A, 255), ALIGN_CENTER, KP_LABEL[i]);
    }
    if (pressed(st, VT_SPELUNK, 0) || flipped(st)) ui_round_rect(1129, 318, 142, 46, 8, rgba(0xFFFFFF, flipped(st) && (t / 120) % 2 ? 60 : 0));
    if (pressed(st, VT_SPELUNK, 0)) ui_round_rect(1129, 318, 142, 46, 8, rgba(0x000000, 60));
    ui_text(FONT_UI_BOLD, 16, 1200, 331, rgba(0x3A2200, 255), ALIGN_CENTER, "SPELUNK");
    if (pressed(st, VT_POWER, 0)) ui_round_rect(1129, 374, 142, 40, 8, rgba(0x000000, 60));
    ui_text(FONT_UI_BOLD, 14, 1200, 385, rgba(0xFFFFFF, 230), ALIGN_CENTER, "POWER");
    ui_text(FONT_UI_BOLD, 12, 1200, 424, rgba(0x4A4E56, 255), ALIGN_CENTER, "SPELUNKR  CX-80");
}

// 1990s: glossy black, speaker perforations, big channel / volume buttons, a green power light
static const float B90[5][4] = { { 1138, 446, 60, 56 }, { 1204, 446, 60, 56 }, { 1138, 510, 60, 56 }, { 1204, 510, 60, 56 }, { 1138, 576, 126, 54 } };
static void paint_f90(void) {
    rect(0, 0, W, H, VG(0x2A2B2F, 0x0B0B0D, 0, H), 1);
    rect(0, 0, W, 300, VG(0xFFFFFF, 0x000000, 0, 300), 0.05f);
    dot_grille(20, 60, 120, 500, 10, 0x050506, 1);
    dot_grille(1140, 60, 120, 366, 10, 0x050506, 1);
    for (int i = 0; i < 5; i++) button(B90[i][0], B90[i][1], B90[i][2], B90[i][3], 7, i == 4 ? 0x46484E : 0x3A3B40, i == 4 ? 0x202125 : 0x1A1B1E);
    button(56, 622, 48, 48, 24, 0x3A3B40, 0x1A1B1E);                          // power
    cabinet_light();
    rect(0, 0, W, 160, VG(0xFFFFFF, 0x000000, 0, 160), 0.04f);              // the glossy top catches the room light
    grain(0.02f);
    recess(12, 1);
    bezel_lip(0x08080A);
    frame_hole();
}
static void front_f90(uint64_t t, const ViewState* st) {
    (void)t;
    ui_ellipse(80, 596, 5, 5, rgba(0x3AFF6A, 255));
    ui_ellipse(80, 596, 12, 12, rgba(0x3AFF6A, 50));
    ui_text(FONT_UI_BOLD, 11, 80, 676, rgba(0xB8BCC6, 200), ALIGN_CENTER, "POWER");
    ui_text(FONT_UI_BOLD, 15, 80, 24, rgba(0xC8CCD4, 210), ALIGN_CENTER, "SPELUNKR");
    if (pressed(st, VT_POWER, 0)) ui_ellipse(80, 646, 24, 24, rgba(0x000000, 80));
    static const char* L[5] = { "CH \xE2\x80\x93", "CH +", "VOL \xE2\x80\x93", "VOL +", "SPELUNK" };
    static const int A[5] = { VT_CH_DOWN, VT_CH_UP, VT_VOL_DOWN, VT_VOL_UP, VT_SPELUNK };
    for (int i = 0; i < 5; i++) {
        if (pressed(st, A[i], 0)) ui_round_rect(B90[i][0], B90[i][1], B90[i][2], B90[i][3], 7, rgba(0x000000, 90));
        bool lit = i == 4 && flipped(st);
        ui_text(FONT_UI_BOLD, 16, B90[i][0] + B90[i][2] / 2, B90[i][1] + B90[i][3] / 2 - 10, rgba(lit ? 0x3AFF6A : 0xB8BCC6, 230), ALIGN_CENTER, L[i]);
    }
}

// Painting a set takes 50-150 ms on a PC and up to 600 ms on a Switch, so all four are painted
// once, on a worker thread, as soon as a set is first wanted (that one first): changing sets
// is then instant, and nothing stalls the picture while one is painted.
static const struct { const char* name; int osd; void (*paint)(void); void (*front)(uint64_t, const ViewState*); } SETS[5] = {
    { "Full screen", OSD_VCR, NULL, NULL },
    { "1950s Bakelite set", OSD_50S, paint_f50, front_f50 },
    { "1970s wood console", OSD_70S, paint_f70, front_f70 },
    { "1980s silver set", OSD_VCR, paint_f80, front_f80 },
    { "1990s black CRT", OSD_90S, paint_f90, front_f90 },
};
static SDL_Thread* painter;
static void thumbs_decode_all(void);          // (the picker's room pictures: after the sets, same thread)
static SDL_atomic_t set_ready[5];
static uint32_t* set_px[5];
static double set_ms[5];
static SDL_Texture* set_tex[5];
static int paint_first = VIEW_F50;
static int painter_main(void* u) {
    (void)u;
    SDL_SetThreadPriority(SDL_THREAD_PRIORITY_LOW);           // (the picture, its sound and the UI come first)
    int order[4] = { paint_first }, n = 1;
    for (int v = VIEW_F50; v <= VIEW_F90; v++) if (v != paint_first) order[n++] = v;
    for (int k = 0; k < 4; k++) {
        int v = order[k];
        uint64_t t0 = SDL_GetPerformanceCounter();
        px = calloc((size_t)W * H, 4);
        if (!px) break;
        SETS[v].paint();
        set_ms[v] = (SDL_GetPerformanceCounter() - t0) * 1000.0 / SDL_GetPerformanceFrequency();
        set_px[v] = px; px = NULL;
        SDL_AtomicSet(&set_ready[v], 1);
    }
    thumbs_decode_all();
    return 0;
}
void view_prepare(int v) {
    if (painter) return;
    if (v >= VIEW_F50 && v <= VIEW_F90) paint_first = v;
    painter = SDL_CreateThreadWithStackSize(painter_main, "paint-sets", 256 * 1024, NULL);
}
static SDL_Texture* set_texture(SDL_Renderer* r, int v) {
    if (set_tex[v]) return set_tex[v];
    view_prepare(v);
    if (!SDL_AtomicGet(&set_ready[v]) || !set_px[v]) return NULL;
    set_tex[v] = SDL_CreateTexture(r, SDL_PIXELFORMAT_ARGB8888, SDL_TEXTUREACCESS_STATIC, W, H);
    if (set_tex[v]) { SDL_UpdateTexture(set_tex[v], NULL, set_px[v], W * 4); SDL_SetTextureBlendMode(set_tex[v], SDL_BLENDMODE_BLEND); }
    free(set_px[v]); set_px[v] = NULL;
    log_printf("view: painted %s in %.0f ms (in the background)", SETS[v].name, set_ms[v]);
    return set_tex[v];
}

// ================================================================ rooms
// A real-looking room (a still made with an image model) where a few things move (short
// loops cut from a video made from that still), and a period TV whose screen was solid
// green: scripts/make_scene.py found its exact outline. The channel is warped onto that
// screen in perspective, under a cut-out of the TV's own bezel, with a glass sheen on top
// and the TV's light spilling into the room in the colour of what's on. Each loop is blended
// into the still at its edges (or through its own mask), so no rectangle shows.
#include "media.h"
#include <dirent.h>
#include <sys/stat.h>

typedef struct { SDL_FRect r; double fps; char file[64], mask[64]; MediaLoop* loop; SDL_Texture* cover; } Patch;
typedef struct {
    char id[48], name[64], dir[640];
    bool user, tried, ok;
    int osd, order;
    float glass_k, glow_k;
    SDL_Texture* bg, *front;
    SDL_FRect front_r, glow;
    float q[8];                                  // screen corners: TL, TR, BR, BL
    Patch p[8]; int np;
    bool stars; float sq[8];                     // a computer screen with a starfield screensaver
    SDL_FRect snow[8]; int nsnow;                // snow falling outside: window panes (clear glass)
    SDL_Texture* snow_occ;                       // the frost and frames in front of it (from the photo)
    SDL_FRect snow_box;
} Photo;
static Photo rooms[VIEW_MAX_ROOMS];
static int nrooms;
static char assets_dir[600] = "assets";
static SDL_Texture* glass_tex, *glow_tex, *avg_tex, *star_tex;
static Rgba tv_light = { 120, 140, 200, 255 };
static float overlay_k = 1.0f;

void view_set_assets(const char* dir) { snprintf(assets_dir, sizeof(assets_dir), "%s", dir); }
void view_set_overlay(float k) { overlay_k = k; }
int view_count(void) { return VIEW_ROOM0 + nrooms; }
bool view_is_frame(int v) { return v >= VIEW_F50 && v <= VIEW_F90; }
bool view_is_room(int v) { return v >= VIEW_ROOM0 && v < VIEW_ROOM0 + nrooms; }
const char* view_name(int v) { return v >= 0 && v < VIEW_ROOM0 ? SETS[v].name : view_is_room(v) ? rooms[v - VIEW_ROOM0].name : ""; }
int view_osd_style(int v) { return v >= 0 && v < VIEW_ROOM0 ? SETS[v].osd : view_is_room(v) ? rooms[v - VIEW_ROOM0].osd : OSD_VCR; }
const char* view_room_id(int v) { return view_is_room(v) ? rooms[v - VIEW_ROOM0].id : ""; }
bool view_room_is_user(int v) { return view_is_room(v) && rooms[v - VIEW_ROOM0].user; }
int view_find_room(const char* id) {
    for (int i = 0; i < nrooms; i++) if (id && !strcmp(rooms[i].id, id)) return VIEW_ROOM0 + i;
    return -1;
}
bool view_screen(int v, SDL_FRect* s) {
    if (!view_is_frame(v)) return false;
    *s = (SDL_FRect){ FR_S.x, FR_S.y, FR_S.w, FR_S.h };
    return true;
}

static char* read_text(const char* path, size_t max) {
    SDL_RWops* f = SDL_RWFromFile(path, "rb");
    if (!f) return NULL;
    char* t = malloc(max + 1);
    size_t n = t ? SDL_RWread(f, t, 1, max) : 0;
    SDL_RWclose(f);
    if (t) t[n] = 0;
    return t;
}
static int osd_from(const char* s) {
    return !strncmp(s, "50", 2) || !strncmp(s, "40", 2) ? OSD_50S : !strncmp(s, "70", 2) || !strncmp(s, "60", 2) ? OSD_70S : !strncmp(s, "90", 2) ? OSD_90S : OSD_VCR;
}
// Name, era and order: what the menu needs, without loading the room.
static void room_add(const char* base, const char* id, bool user) {
    char path[800];
    snprintf(path, sizeof(path), "%s/%s/scene.txt", base, id);
    char* t = read_text(path, 8192);
    if (!t) return;
    int slot = -1;
    for (int i = 0; i < nrooms; i++) if (!strcmp(rooms[i].id, id)) slot = i;     // a user room can replace a built-in one
    if (slot < 0) { if (nrooms >= VIEW_MAX_ROOMS) { free(t); return; } slot = nrooms++; }
    Photo* ph = &rooms[slot];
    memset(ph, 0, sizeof(*ph));
    snprintf(ph->id, sizeof(ph->id), "%s", id);
    snprintf(ph->name, sizeof(ph->name), "%s", id);
    snprintf(ph->dir, sizeof(ph->dir), "%s/%s", base, id);
    ph->user = user; ph->order = 100; ph->osd = OSD_VCR; ph->glass_k = ph->glow_k = 1;
    char* save = NULL;
    for (char* l = strtok_r(t, "\r\n", &save); l; l = strtok_r(NULL, "\r\n", &save)) {
        while (*l == ' ' || *l == '\t') l++;
        if (!strncmp(l, "name ", 5)) snprintf(ph->name, sizeof(ph->name), "%s", l + 5);
        else if (!strncmp(l, "era ", 4)) ph->osd = osd_from(l + 4);
        else if (!strncmp(l, "order ", 6)) ph->order = atoi(l + 6);
    }
    free(t);
}
static int room_cmp(const void* a, const void* b) {
    const Photo* x = a, *y = b;
    if (x->order != y->order) return x->order - y->order;
    return strcmp(x->name, y->name);
}
static void scan_dir(const char* base, bool user) {
    DIR* d = opendir(base);
    if (!d) return;
    struct dirent* e;
    char names[VIEW_MAX_ROOMS * 2][48]; int n = 0;
    while ((e = readdir(d)) && n < VIEW_MAX_ROOMS * 2) {
        if (e->d_name[0] == '.' || strlen(e->d_name) >= 48) continue;
        snprintf(names[n++], 48, "%s", e->d_name);
    }
    closedir(d);
    for (int i = 0; i < n; i++) room_add(base, names[i], user);
}
static const char SCENES_README[] =
    "SPELUNKR rooms\n"
    "==============\n\n"
    "Every folder in here is a room you can watch TV in (Menu > PICTURE > Room, or swipe sideways).\n"
    "Copy one of the app's own rooms as a start, or make your own:\n\n"
    "  my-room/\n"
    "    scene.txt   what goes where (below)\n"
    "    bg.jpg      the room, 1280x720\n"
    "    front.png   the TV's bezel around its screen, the screen itself transparent\n"
    "    p0.h264     short loops of what moves (raw H.264, baseline profile), optional\n"
    "    p0.png      a mask for a loop: white = the loop shows, black = the still room shows (optional)\n\n"
    "scene.txt, one thing per line (# starts a comment), all in 1280x720 pixels:\n\n"
    "  name My living room                 shown in the menu\n"
    "  era 70s                             the TV's on-screen number style: 50s, 70s, 90s or vcr\n"
    "  quad 520 334 751 334 749 513 522 513   the TV screen's corners: top-left, top-right, bottom-right, bottom-left\n"
    "  front 510 324 252 200               where front.png goes: x y width height\n"
    "  glow 337 227 598 465                the TV's light in the room: x y width height (optional)\n"
    "  glass 0.5                           how strong the glass reflection is (0 = none, 1 = full)\n"
    "  patch 16 298 108 274 24 p0.h264 p0.png   a loop: x y width height fps file [mask]\n"
    "  starfield 970 260 1097 259 1094 366 967 360   a computer screen with a starfield screensaver (corners)\n"
    "  snow 767 35 128 132                 snow falling outside a window pane: x y width height (up to 8)\n"
    "                                      (snowmask.png, white = clear glass, keeps it off frames and the tree)\n"
    "  order 10                            where it sits in the list (smaller first)\n\n"
    "A loop without a mask fades into the room at its edges. The app's scripts/make_scene.py turns\n"
    "a video of a room with a solid green TV screen into all of these files.\n";
void view_scan_rooms(const char* user_dir) {
    char base[640];
    snprintf(base, sizeof(base), "%s/scenes", assets_dir);
    scan_dir(base, false);
    if (user_dir && user_dir[0]) {
        struct stat st;
        if (stat(user_dir, &st) != 0) {                                     // make the folder, with how-to
            mkdir(user_dir, 0777);
            char rp[700]; snprintf(rp, sizeof(rp), "%s/README.txt", user_dir);
            FILE* f = fopen(rp, "w");
            if (f) { fputs(SCENES_README, f); fclose(f); }
        }
        scan_dir(user_dir, true);
    }
    qsort(rooms, (size_t)nrooms, sizeof(Photo), room_cmp);
    char list[600] = ""; size_t k = 0;
    for (int i = 0; i < nrooms && k < sizeof(list) - 60; i++) k += (size_t)snprintf(list + k, sizeof(list) - k, "%s%s%s", i ? ", " : "", rooms[i].id, rooms[i].user ? " (yours)" : "");
    log_printf("view: %d rooms: %s", nrooms, list);
}

static SDL_Texture* tex_from(SDL_Renderer* r, SDL_Surface* s) {
    if (!s) return NULL;
    SDL_Texture* t = SDL_CreateTextureFromSurface(r, s);
    SDL_FreeSurface(s);
    if (t) SDL_SetTextureBlendMode(t, SDL_BLENDMODE_BLEND);
    return t;
}

static void photo_free(Photo* ph) {
    if (ph->bg) SDL_DestroyTexture(ph->bg);
    if (ph->front) SDL_DestroyTexture(ph->front);
    for (int i = 0; i < ph->np; i++) { media_loop_close(ph->p[i].loop); if (ph->p[i].cover) SDL_DestroyTexture(ph->p[i].cover); }
    if (ph->snow_occ) SDL_DestroyTexture(ph->snow_occ);
    ph->snow_occ = NULL; ph->nsnow = 0;
    ph->bg = ph->front = NULL; ph->np = 0; ph->ok = false; ph->tried = false; ph->stars = false;
}

// The still room over a loop's edges (or wherever its mask is dark), so the loop blends in.
static SDL_Texture* make_cover(SDL_Renderer* r, SDL_Surface* bg, const Patch* pt, const char* mask_path) {
    int w = (int)pt->r.w, h = (int)pt->r.h, x0 = (int)pt->r.x, y0 = (int)pt->r.y;
    if (w <= 0 || h <= 0) return NULL;
    SDL_Surface* m = mask_path ? media_load_image(mask_path) : NULL;
    SDL_Surface* mm = m ? SDL_ConvertSurfaceFormat(m, SDL_PIXELFORMAT_RGBA32, 0) : NULL;
    if (m) SDL_FreeSurface(m);
    SDL_Surface* s = SDL_CreateRGBSurfaceWithFormat(0, w, h, 32, SDL_PIXELFORMAT_RGBA32);
    if (!s) { if (mm) SDL_FreeSurface(mm); return NULL; }
    float fe = fminf(14.0f, fminf(w, h) / 5.0f);
    for (int y = 0; y < h; y++) for (int x = 0; x < w; x++) {
        int bx = x0 + x, by = y0 + y;
        uint8_t* d = (uint8_t*)s->pixels + y * s->pitch + x * 4;
        if (bx < 0 || by < 0 || bx >= bg->w || by >= bg->h) { d[3] = 0; continue; }
        const uint8_t* b = (const uint8_t*)bg->pixels + by * bg->pitch + bx * 4;
        d[0] = b[0]; d[1] = b[1]; d[2] = b[2];
        float a;
        if (mm) {
            int mx = x * mm->w / w, my = y * mm->h / h;
            a = 1 - ((const uint8_t*)mm->pixels)[my * mm->pitch + mx * 4] / 255.0f;
        } else {
            float e = fminf(fminf(x + 0.5f, w - x - 0.5f), fminf(y + 0.5f, h - y - 0.5f));
            float v = clampf(1 - e / fe, 0, 1);
            a = v * v * (3 - 2 * v);
        }
        d[3] = (uint8_t)(255 * clampf(a, 0, 1));
    }
    if (mm) SDL_FreeSurface(mm);
    return tex_from(r, s);
}

// Snow outside a window: the panes' glass is dark, the frost round it and the frames are light.
// The occluder is the photo itself over the panes' box, see-through where the glass is clear and
// solid where it's frost or frame: drawn over the falling flakes, it puts them behind the window.
// A room can carry snowmask.png (1280x720, white = clear glass): then only that shows the flakes,
// so nothing in front of the window (frames, frost, the tree's branches) ever gets snow on it.
static SDL_Texture* make_snow_occluder(SDL_Renderer* r, SDL_Surface* bg, Photo* ph) {
    char mp[800]; snprintf(mp, sizeof(mp), "%s/snowmask.png", ph->dir);
    SDL_Surface* m0 = media_load_image(mp);
    SDL_Surface* mk = m0 ? SDL_ConvertSurfaceFormat(m0, SDL_PIXELFORMAT_RGBA32, 0) : NULL;
    if (m0) SDL_FreeSurface(m0);
    float x0 = 1e9f, y0 = 1e9f, x1 = -1e9f, y1 = -1e9f;
    for (int i = 0; i < ph->nsnow; i++) {
        SDL_FRect q = ph->snow[i];
        x0 = fminf(x0, q.x); y0 = fminf(y0, q.y); x1 = fmaxf(x1, q.x + q.w); y1 = fmaxf(y1, q.y + q.h);
    }
    int w = (int)(x1 - x0), h = (int)(y1 - y0);
    if (w <= 0 || h <= 0) return NULL;
    ph->snow_box = (SDL_FRect){ x0, y0, (float)w, (float)h };
    SDL_Surface* s = SDL_CreateRGBSurfaceWithFormat(0, w, h, 32, SDL_PIXELFORMAT_RGBA32);
    if (!s) { if (mk) SDL_FreeSurface(mk); return NULL; }
    for (int y = 0; y < h; y++) for (int x = 0; x < w; x++) {
        int bx = (int)x0 + x, by = (int)y0 + y;
        uint8_t* d = (uint8_t*)s->pixels + y * s->pitch + x * 4;
        if (bx < 0 || by < 0 || bx >= bg->w || by >= bg->h) { d[3] = 0; continue; }
        const uint8_t* b = (const uint8_t*)bg->pixels + by * bg->pitch + bx * 4;
        d[0] = b[0]; d[1] = b[1]; d[2] = b[2];
        float lum = (0.3f * b[0] + 0.59f * b[1] + 0.11f * b[2]) / 255.0f;
        float a = clampf((lum - 0.16f) / 0.22f, 0, 1);              // clear glass 0 .. frost / frame 1
        a = a * a * (3 - 2 * a);
        if (mk) {
            int mx = bx * mk->w / 1280, my = by * mk->h / 720;
            a = mx < mk->w && my < mk->h ? 1 - ((const uint8_t*)mk->pixels)[my * mk->pitch + mx * 4] / 255.0f : 1;
        }
        d[3] = (uint8_t)(255 * clampf(a, 0, 1));
    }
    if (mk) SDL_FreeSurface(mk);
    return tex_from(r, s);
}
// The camera: rooms can be drawn zoomed in on their TV. Everything in a room is placed in its
// 1280x720 photo's pixels; the camera maps those to the screen, so a zoomed room is drawn at the
// screen's own resolution (a sharp picture, and no off-screen copy).
static float cam_x, cam_y, cam_z = 1;
void view_set_camera(float x, float y, float z) { cam_x = x; cam_y = y; cam_z = z > 0 ? z : 1; }
static SDL_FRect cam_r(SDL_FRect a) { return (SDL_FRect){ (a.x - cam_x) * cam_z, (a.y - cam_y) * cam_z, a.w * cam_z, a.h * cam_z }; }
static void cam_q(const float* q, float* o) { for (int k = 0; k < 4; k++) { o[2 * k] = (q[2 * k] - cam_x) * cam_z; o[2 * k + 1] = (q[2 * k + 1] - cam_y) * cam_z; } }

// Flakes: positions in the panes' box, near ones bigger and faster; they loop seamlessly.
static void draw_snow(SDL_Renderer* r, Photo* ph, double t) {
    if (!ph->nsnow || !ph->snow_occ) return;
    SDL_FRect b = ph->snow_box;
    for (int i = 0; i < ph->nsnow; i++) {
        SDL_FRect cr = cam_r(ph->snow[i]);
        SDL_Rect c = { (int)floorf(cr.x), (int)floorf(cr.y), (int)ceilf(cr.w), (int)ceilf(cr.h) };
        SDL_RenderSetClipRect(r, &c);
        for (int k = 0; k < 150; k++) {
            uint32_t h = (uint32_t)k * 2654435761u;
            float depth = ((h >> 4) & 255) / 255.0f;                     // 0 far .. 1 near
            float speed = 14 + depth * 34, size = 0.7f + depth * 1.7f;
            float fx = ((h >> 12) & 1023) / 1023.0f * b.w;
            float fy = fmodf((float)(((h >> 22) & 1023) / 1023.0 * (b.h + 20) + t * speed), b.h + 20) - 10;
            float sway = sinf((float)t * (0.6f + depth) + k) * (3 + depth * 5);
            ui_ellipse((b.x + fx + sway - cam_x) * cam_z, (b.y + fy - cam_y) * cam_z, size * cam_z, size * cam_z, rgba(0xF4F8FF, (uint8_t)(110 + depth * 120)));
        }
    }
    SDL_RenderSetClipRect(r, NULL);
    SDL_FRect bb = cam_r(b);
    SDL_RenderCopyF(r, ph->snow_occ, NULL, &bb);
}

static bool photo_load(SDL_Renderer* r, Photo* ph) {
    if (ph->tried) return ph->ok;
    ph->tried = true;
    uint64_t t0 = SDL_GetPerformanceCounter();
    char path[800], line[300];
    snprintf(path, sizeof(path), "%s/scene.txt", ph->dir);
    char* txt = read_text(path, 8192);
    if (!txt) { log_printf("view: no scene %s", path); return false; }
    snprintf(path, sizeof(path), "%s/bg.jpg", ph->dir);
    SDL_Surface* bs = media_load_image(path);
    if (!bs) { snprintf(path, sizeof(path), "%s/bg.png", ph->dir); bs = media_load_image(path); }
    SDL_Surface* bg = bs ? SDL_ConvertSurfaceFormat(bs, SDL_PIXELFORMAT_RGBA32, 0) : NULL;
    if (bs) SDL_FreeSurface(bs);
    char* save = NULL;
    for (char* l = strtok_r(txt, "\r\n", &save); l; l = strtok_r(NULL, "\r\n", &save)) {
        snprintf(line, sizeof(line), "%s", l);
        float a[8];
        Patch* pt = &ph->p[ph->np];
        if (sscanf(line, "snow %f %f %f %f", &a[0], &a[1], &a[2], &a[3]) == 4 && ph->nsnow < 8) {
            ph->snow[ph->nsnow++] = (SDL_FRect){ a[0], a[1], a[2], a[3] };
            continue;
        }
        if (sscanf(line, "quad %f %f %f %f %f %f %f %f", &a[0], &a[1], &a[2], &a[3], &a[4], &a[5], &a[6], &a[7]) == 8) {
            // A little bigger than measured (2.5% from its centre): the bezel cut-out (front.png)
            // hides the overlap, and no dark sliver of room shows round the picture's edge.
            float mx = (a[0] + a[2] + a[4] + a[6]) / 4, my = (a[1] + a[3] + a[5] + a[7]) / 4;
            for (int k = 0; k < 4; k++) { a[2 * k] = mx + (a[2 * k] - mx) * 1.025f; a[2 * k + 1] = my + (a[2 * k + 1] - my) * 1.025f; }
            memcpy(ph->q, a, sizeof(a));
        }
        else if (sscanf(line, "starfield %f %f %f %f %f %f %f %f", &a[0], &a[1], &a[2], &a[3], &a[4], &a[5], &a[6], &a[7]) == 8) { memcpy(ph->sq, a, sizeof(a)); ph->stars = true; }
        else if (sscanf(line, "front %f %f %f %f", &a[0], &a[1], &a[2], &a[3]) == 4) ph->front_r = (SDL_FRect){ a[0], a[1], a[2], a[3] };
        else if (sscanf(line, "glow %f %f %f %f", &a[0], &a[1], &a[2], &a[3]) == 4) ph->glow = (SDL_FRect){ a[0], a[1], a[2], a[3] };
        else if (sscanf(line, "glass %f", &a[0]) == 1) ph->glass_k = clampf(a[0], 0, 2);
        else if (sscanf(line, "glowk %f", &a[0]) == 1) ph->glow_k = clampf(a[0], 0, 2);
        else if (ph->np < 8 && !strncmp(line, "patch ", 6)) {
            pt->mask[0] = 0;
            int got = sscanf(line, "patch %f %f %f %f %lf %63s %63s", &a[0], &a[1], &a[2], &a[3], &pt->fps, pt->file, pt->mask);
            if (got < 6) continue;
            pt->r = (SDL_FRect){ a[0], a[1], a[2], a[3] };
            snprintf(path, sizeof(path), "%s/%s", ph->dir, pt->file);
            pt->loop = media_loop_open(path, pt->fps);
            if (!pt->loop) continue;
            char mp[800]; snprintf(mp, sizeof(mp), "%s/%s", ph->dir, pt->mask);
            pt->cover = bg ? make_cover(r, bg, pt, got >= 7 ? mp : NULL) : NULL;
            ph->np++;
        }
    }
    free(txt);
    if (bg && ph->nsnow) ph->snow_occ = make_snow_occluder(r, bg, ph);
    ph->bg = tex_from(r, bg);
    snprintf(path, sizeof(path), "%s/front.png", ph->dir);
    ph->front = tex_from(r, media_load_image(path));
    ph->ok = ph->bg && ph->front;
    log_printf("view: room %s %s (%d moving parts%s%s) in %.0f ms", ph->id, ph->ok ? "loaded" : "incomplete", ph->np, ph->stars ? ", a starfield" : "", ph->snow_occ ? ", snow outside" : "",
               (SDL_GetPerformanceCounter() - t0) * 1000.0 / SDL_GetPerformanceFrequency());
    if (!ph->ok) { photo_free(ph); ph->tried = true; }
    return ph->ok;
}

static void make_helpers(SDL_Renderer* r) {
    if (!glass_tex) {                                // CRT glass: a little darker toward the edges, a soft reflection
        SDL_Surface* s = SDL_CreateRGBSurfaceWithFormat(0, 256, 192, 32, SDL_PIXELFORMAT_RGBA32);
        if (s) {
            uint8_t* px8 = s->pixels;
            for (int y = 0; y < 192; y++) for (int x = 0; x < 256; x++) {
                float u = x / 255.0f, v = y / 191.0f;
                float e = fminf(fminf(u, 1 - u) * 1.33f, fminf(v, 1 - v));         // distance to the edge
                float dark = clampf(1 - e / 0.12f, 0, 1); dark *= dark * 0.32f;
                float g = 1 - sqrtf((u - 0.28f) * (u - 0.28f) * 2.0f + (v - 0.18f) * (v - 0.18f) * 4.5f);
                float sheen = g > 0 ? g * 0.08f : 0;
                float a = dark + sheen;
                float c = a > 0 ? sheen / a : 0;                                    // white for sheen, black for edges
                uint8_t* p = px8 + y * s->pitch + x * 4;
                p[0] = p[1] = p[2] = (uint8_t)(255 * c); p[3] = (uint8_t)(255 * clampf(a, 0, 1));
            }
            glass_tex = tex_from(r, s);
        }
    }
    if (!glow_tex) {                                 // a soft round light
        SDL_Surface* s = SDL_CreateRGBSurfaceWithFormat(0, 128, 128, 32, SDL_PIXELFORMAT_RGBA32);
        if (s) {
            uint8_t* px8 = s->pixels;
            for (int y = 0; y < 128; y++) for (int x = 0; x < 128; x++) {
                float dx = (x - 63.5f) / 64, dy = (y - 63.5f) / 64, d = clampf(1 - sqrtf(dx * dx + dy * dy), 0, 1);
                uint8_t* p = px8 + y * s->pitch + x * 4;
                p[0] = p[1] = p[2] = 255; p[3] = (uint8_t)(255 * d * d);
            }
            glow_tex = tex_from(r, s);
            if (glow_tex) SDL_SetTextureBlendMode(glow_tex, SDL_BLENDMODE_ADD);
        }
    }
    if (!avg_tex) avg_tex = SDL_CreateTexture(r, ui_target_format(), SDL_TEXTUREACCESS_TARGET, 4, 3);
}

// Unit square -> the screen quad (projective), and back.
static void homog_m(const float* q, float m[9]) {
    float x0 = q[0], y0 = q[1], x1 = q[2], y1 = q[3], x2 = q[4], y2 = q[5], x3 = q[6], y3 = q[7];
    float dx1 = x1 - x2, dx2 = x3 - x2, dx3 = x0 - x1 + x2 - x3, dy1 = y1 - y2, dy2 = y3 - y2, dy3 = y0 - y1 + y2 - y3;
    float den = dx1 * dy2 - dx2 * dy1, g = 0, h = 0;
    if (fabsf(den) > 1e-6f) { g = (dx3 * dy2 - dx2 * dy3) / den; h = (dx1 * dy3 - dx3 * dy1) / den; }
    m[0] = x1 - x0 + g * x1; m[1] = x3 - x0 + h * x3; m[2] = x0;
    m[3] = y1 - y0 + g * y1; m[4] = y3 - y0 + h * y3; m[5] = y0;
    m[6] = g; m[7] = h; m[8] = 1;
}
static void homog(const float* q, float u, float v, float* x, float* y) {
    float m[9]; homog_m(q, m);
    float w = m[6] * u + m[7] * v + 1;
    *x = (m[0] * u + m[1] * v + m[2]) / w; *y = (m[3] * u + m[4] * v + m[5]) / w;
}
static bool homog_inv(const float* q, float x, float y, float* u, float* v) {
    float m[9]; homog_m(q, m);
    float a = m[0], b = m[1], c = m[2], d = m[3], e = m[4], f = m[5], g = m[6], h = m[7], i = m[8];
    float A = e * i - f * h, B = -(d * i - f * g), C = d * h - e * g;
    float det = a * A + b * B + c * C;
    if (fabsf(det) < 1e-9f) return false;
    float iv[9] = { A / det, -(b * i - c * h) / det, (b * f - c * e) / det,
                    B / det, (a * i - c * g) / det, -(a * f - c * d) / det,
                    C / det, -(a * h - b * g) / det, (a * e - b * d) / det };
    float w = iv[6] * x + iv[7] * y + iv[8];
    if (fabsf(w) < 1e-9f) return false;
    *u = (iv[0] * x + iv[1] * y + iv[2]) / w; *v = (iv[3] * x + iv[4] * y + iv[5]) / w;
    return true;
}

// Texture `t` (its part s0..s1 in 0..1 coordinates) mapped onto the quad, outset by `grow` (fraction).
static void warp(SDL_Renderer* r, SDL_Texture* t, const float* q, float su0, float sv0, float su1, float sv1, float grow, SDL_Color col) {
    enum { GX = 16, GY = 12 };
    static SDL_Vertex v[(GX + 1) * (GY + 1)];
    static int idx[GX * GY * 6];
    int k = 0;
    for (int j = 0; j <= GY; j++) for (int i = 0; i <= GX; i++) {
        float u = (float)i / GX, w = (float)j / GY, x, y;
        homog(q, -grow + u * (1 + 2 * grow), -grow + w * (1 + 2 * grow), &x, &y);
        v[k].position = (SDL_FPoint){ x, y };
        v[k].color = col;
        v[k].tex_coord = (SDL_FPoint){ su0 + u * (su1 - su0), sv0 + w * (sv1 - sv0) };
        k++;
    }
    k = 0;
    for (int j = 0; j < GY; j++) for (int i = 0; i < GX; i++) {
        int a = j * (GX + 1) + i;
        idx[k++] = a; idx[k++] = a + 1; idx[k++] = a + GX + 1;
        idx[k++] = a + 1; idx[k++] = a + GX + 2; idx[k++] = a + GX + 1;
    }
    SDL_RenderGeometry(r, t, v, (GX + 1) * (GY + 1), idx, GX * GY * 6);
}

static void sample_tv_light(SDL_Renderer* r, SDL_Texture* tv, const SDL_Rect* src) {
    static uint64_t at;
    uint64_t now = SDL_GetTicks64();
    if (!avg_tex || now - at < 150) return;
    at = now;
    SDL_Texture* old = SDL_GetRenderTarget(r);
    SDL_SetRenderTarget(r, avg_tex);
    SDL_RenderCopy(r, tv, src, NULL);
    uint8_t px4[4 * 3 * 4];
    SDL_Rect all = { 0, 0, 4, 3 };
    if (SDL_RenderReadPixels(r, &all, SDL_PIXELFORMAT_RGBA32, px4, 16) == 0) {
        int rs = 0, gs = 0, bs = 0;
        for (int i = 0; i < 12; i++) { rs += px4[i * 4]; gs += px4[i * 4 + 1]; bs += px4[i * 4 + 2]; }
        Rgba want = { (uint8_t)(rs / 12), (uint8_t)(gs / 12), (uint8_t)(bs / 12), 255 };
        tv_light.r = (uint8_t)((tv_light.r * 2 + want.r) / 3);                 // (eased: no strobing)
        tv_light.g = (uint8_t)((tv_light.g * 2 + want.g) / 3);
        tv_light.b = (uint8_t)((tv_light.b * 2 + want.b) / 3);
    }
    SDL_SetRenderTarget(r, old);
}

// The classic flying-through-stars screensaver: each star's depth is a function of time,
// so it runs forever with no seam.
static void draw_starfield(SDL_Renderer* r, const float* q, double t) {
    enum { SW = 200, SH = 150, NS = 140 };
    if (!star_tex) {
        star_tex = SDL_CreateTexture(r, ui_target_format(), SDL_TEXTUREACCESS_TARGET, SW, SH);
        if (!star_tex) return;
    }
    SDL_Texture* old = SDL_GetRenderTarget(r);
    SDL_SetRenderTarget(r, star_tex);
    SDL_SetRenderDrawColor(r, 2, 3, 8, 255);
    SDL_RenderClear(r);
    for (int i = 0; i < NS; i++) {
        float sx = rnd2(i, 1, 77) * 2 - 1, sy = rnd2(i, 2, 77) * 2 - 1;
        float z = 1 - (float)fmod(rnd2(i, 3, 77) + t * 0.22, 1.0);          // 1 far .. 0 near
        if (z < 0.04f) continue;
        float x = SW / 2 + sx / z * SW * 0.18f, y = SH / 2 + sy / z * SH * 0.18f;
        if (x < 0 || y < 0 || x >= SW || y >= SH) continue;
        uint8_t b = (uint8_t)(255 * clampf(1.15f - z, 0.15f, 1));
        float s = z < 0.25f ? 2 : 1;
        SDL_SetRenderDrawColor(r, b, b, b, 255);
        SDL_FRect d = { x, y, s, s };
        SDL_RenderFillRectF(r, &d);
    }
    SDL_SetRenderTarget(r, old);
    warp(r, star_tex, q, 0, 0, 1, 1, 0.0f, (SDL_Color){ 235, 240, 255, 255 });
}

static void photo_draw(SDL_Renderer* r, Photo* ph, SDL_Texture* tv, const SDL_Rect* src) {
    double t = SDL_GetTicks64() / 1000.0;
    SDL_FRect all = cam_r((SDL_FRect){ 0, 0, 1280, 720 });
    SDL_RenderCopyF(r, ph->bg, NULL, &all);
    for (int i = 0; i < ph->np; i++) {
        SDL_FRect pr = cam_r(ph->p[i].r);
        SDL_Texture* pt = media_loop_texture(ph->p[i].loop, r, t);
        if (pt) SDL_RenderCopyF(r, pt, NULL, &pr);
        if (ph->p[i].cover) SDL_RenderCopyF(r, ph->p[i].cover, NULL, &pr);
    }
    draw_snow(r, ph, t);
    float q[8], sq[8];
    cam_q(ph->q, q); cam_q(ph->sq, sq);
    if (ph->stars) draw_starfield(r, sq, t);
    // The picture: the visible part of the TV texture, letterboxed into a 4:3 screen if wider.
    int tw, th; SDL_QueryTexture(tv, NULL, NULL, &tw, &th);
    float su0 = (float)src->x / tw, su1 = (float)(src->x + src->w) / tw, sv0 = (float)src->y / th, sv1 = (float)(src->y + src->h) / th;
    float aspect = (float)src->w / src->h;
    if (aspect > 1.4f) {                           // 16:9: bars top and bottom inside the 4:3 screen
        float frac = (4.0f / 3) / aspect;
        float qq[8], pad = (1 - frac) / 2;
        homog(q, 0, pad, &qq[0], &qq[1]); homog(q, 1, pad, &qq[2], &qq[3]);
        homog(q, 1, 1 - pad, &qq[4], &qq[5]); homog(q, 0, 1 - pad, &qq[6], &qq[7]);
        SDL_SetTextureColorMod(tv, 0, 0, 0);
        warp(r, tv, q, su0, sv0, su0 + 0.001f, sv0 + 0.001f, 0.03f, (SDL_Color){ 0, 0, 0, 255 });   // black behind
        SDL_SetTextureColorMod(tv, 255, 255, 255);
        warp(r, tv, qq, su0, sv0, su1, sv1, 0.0f, (SDL_Color){ 255, 255, 255, 255 });
    } else warp(r, tv, q, su0, sv0, su1, sv1, 0.03f, (SDL_Color){ 255, 255, 255, 255 });
    float gk = clampf(ph->glass_k * overlay_k, 0, 1);
    if (glass_tex && gk > 0.01f) {
        SDL_SetTextureAlphaMod(glass_tex, (uint8_t)(255 * gk));
        warp(r, glass_tex, q, 0, 0, 1, 1, 0.0f, (SDL_Color){ 255, 255, 255, 255 });
    }
    SDL_FRect fr = cam_r(ph->front_r), gl = cam_r(ph->glow);
    SDL_RenderCopyF(r, ph->front, NULL, &fr);
    float lk = ph->glow_k * overlay_k;
    if (glow_tex && ph->glow.w > 0 && lk > 0.01f) {   // the TV lights up the room in its colours
        SDL_SetTextureColorMod(glow_tex, tv_light.r, tv_light.g, tv_light.b);
        SDL_SetTextureAlphaMod(glow_tex, (uint8_t)clampf(40 * lk, 0, 255));
        SDL_RenderCopyF(r, glow_tex, NULL, &gl);
    }
    sample_tv_light(r, tv, src);
}

bool view_available(int v, SDL_Renderer* r) {
    if (v >= 0 && v < VIEW_ROOM0) return true;
    if (!view_is_room(v)) return false;
    return photo_load(r, &rooms[v - VIEW_ROOM0]);
}

void view_draw(int v, SDL_Renderer* r, SDL_Texture* tv, const SDL_Rect* src, const ViewState* st) {
    if (view_is_frame(v)) {                          // a set: the caller drew the picture in its screen
        SDL_Texture* t = set_texture(r, v);
        if (!t) return;                              // (still being painted: a moment of plain picture)
        SDL_RenderCopy(r, t, NULL, NULL);
        SETS[v].front(SDL_GetTicks64(), st);
        return;
    }
    if (!view_is_room(v)) return;
    Photo* ph = &rooms[v - VIEW_ROOM0];
    for (int i = 0; i < nrooms; i++) if (&rooms[i] != ph && rooms[i].ok) photo_free(&rooms[i]);   // one room in memory
    if (!photo_load(r, ph)) return;
    make_helpers(r);
    photo_draw(r, ph, tv, src);
}

// Touch: what a press at (x, y) lands on.
static bool in_ell(float x, float y, float cx, float cy, float r) { return (x - cx) * (x - cx) + (y - cy) * (y - cy) <= r * r; }
static bool in_rect(float x, float y, float rx, float ry, float rw, float rh) { return x >= rx - 4 && x < rx + rw + 4 && y >= ry - 4 && y < ry + rh + 4; }
int view_touch(int v, float x, float y, int* num, float* cx, float* cy) {
    *num = 0; *cx = *cy = 0;
    switch (v) {
    case VIEW_F50:
        if (in_ell(x, y, 1200, 612, 62)) { *cx = 1200; *cy = 612; return VT_KNOB_CH; }
        if (in_ell(x, y, 80, 612, 62)) { *cx = 80; *cy = 612; return VT_KNOB_VOL; }
        if (in_rect(x, y, 1150, 462, 100, 84)) return VT_SPELUNK;
        break;
    case VIEW_F70:
        if (in_ell(x, y, 1200, 140, 68)) {
            *cx = 1200; *cy = 140;
            if (!in_ell(x, y, 1200, 140, 30)) {                                   // a number on the dial
                float an = atan2f(y - 140, x - 1200) + (float)M_PI / 2;
                int k = (int)lroundf(an / ((float)M_PI / 6));
                *num = ((k % 12) + 12) % 12 + 2;
            }
            return VT_KNOB_CH;
        }
        if (in_ell(x, y, 1200, 290, 58)) { *cx = 1200; *cy = 290; return VT_KNOB_VOL; }
        if (in_rect(x, y, 1160, 364, 80, 60)) return VT_SPELUNK;
        break;
    case VIEW_F80:
        for (int i = 0; i < 12; i++) if (in_rect(x, y, KP_X(i % 3), KP_Y(i / 3), KP_S, KP_S)) {
            if (i == 9) return VT_CH_DOWN;
            if (i == 11) return VT_CH_UP;
            *num = i == 10 ? 0 : i + 1;
            return VT_DIGIT;
        }
        if (in_rect(x, y, 1129, 318, 142, 46)) return VT_SPELUNK;
        if (in_rect(x, y, 1129, 374, 142, 40)) return VT_POWER;
        if (in_rect(x, y, 1136, 30, 128, 70)) return VT_CH_UP;
        break;
    case VIEW_F90: {
        static const int A[5] = { VT_CH_DOWN, VT_CH_UP, VT_VOL_DOWN, VT_VOL_UP, VT_SPELUNK };
        for (int i = 0; i < 5; i++) if (in_rect(x, y, B90[i][0], B90[i][1], B90[i][2], B90[i][3])) return A[i];
        if (in_ell(x, y, 80, 646, 40)) return VT_POWER;
        break;
    }
    default: {
        float u, w;
        if (view_screen_point(v, x, y, &u, &w)) return VT_SCREEN;
        break;
    }
    }
    return VT_NONE;
}
bool view_room_tv_box(int v, SDL_FRect* b) {
    if (!view_is_room(v)) return false;
    const Photo* ph = &rooms[v - VIEW_ROOM0];
    if (!ph->ok) return false;
    float x0 = ph->q[0], x1 = ph->q[0], y0 = ph->q[1], y1 = ph->q[1];
    for (int i = 1; i < 4; i++) {
        if (ph->q[i * 2] < x0) x0 = ph->q[i * 2]; if (ph->q[i * 2] > x1) x1 = ph->q[i * 2];
        if (ph->q[i * 2 + 1] < y0) y0 = ph->q[i * 2 + 1]; if (ph->q[i * 2 + 1] > y1) y1 = ph->q[i * 2 + 1];
    }
    *b = (SDL_FRect){ x0, y0, x1 - x0, y1 - y0 };
    return true;
}

bool view_screen_point(int v, float x, float y, float* u, float* w) {
    if (!view_is_room(v)) return false;
    const Photo* ph = &rooms[v - VIEW_ROOM0];
    if (!ph->ok || !homog_inv(ph->q, x, y, u, w)) return false;
    return *u >= 0 && *u <= 1 && *w >= 0 && *w <= 1;
}

void view_thumbs_free(void);
void view_quit(void) {
    if (painter) { SDL_WaitThread(painter, NULL); painter = NULL; }
    for (int v = 0; v < 5; v++) { if (set_tex[v]) SDL_DestroyTexture(set_tex[v]); set_tex[v] = NULL; free(set_px[v]); set_px[v] = NULL; }
    for (int i = 0; i < nrooms; i++) photo_free(&rooms[i]);
    view_thumbs_free();
    if (glass_tex) SDL_DestroyTexture(glass_tex);
    if (glow_tex) SDL_DestroyTexture(glow_tex);
    if (avg_tex) SDL_DestroyTexture(avg_tex);
    if (star_tex) SDL_DestroyTexture(star_tex);
    glass_tex = glow_tex = avg_tex = star_tex = NULL;
}

// ---------------------------------------------------------------- thumbnails (the picker, ZL)
// Small pictures of each set and room, with what's on playing in them. A room's thumbnail is
// only its photo, its TV's bezel and the picture (none of its loops): cheap enough for all of them.
// The photos are decoded on the painter thread (after the sets) into small surfaces, and only
// turned into textures here: Switch 0c189db spent 320 ms of one frame opening the picker,
// decoding every room's photo on the spot.
typedef struct { bool uploaded; SDL_atomic_t ready; SDL_Surface* sbg, *sfront; SDL_Texture* bg, *front; float q[8]; SDL_FRect fr; } Thumb;
static Thumb thumbs[VIEW_MAX_ROOMS];
static SDL_Surface* scaled(SDL_Surface* s, int w, int h) {
    if (!s) return NULL;
    SDL_Surface* c = SDL_ConvertSurfaceFormat(s, SDL_PIXELFORMAT_RGBA32, 0);
    SDL_FreeSurface(s);
    if (!c) return NULL;
    if (w < 1) w = 1; if (h < 1) h = 1;
    SDL_Surface* sm = SDL_CreateRGBSurfaceWithFormat(0, w, h, 32, SDL_PIXELFORMAT_RGBA32);
    if (sm) { SDL_SetSurfaceBlendMode(c, SDL_BLENDMODE_NONE); SDL_BlitScaled(c, NULL, sm, NULL); }
    SDL_FreeSurface(c);
    return sm;
}
static void thumb_decode(int i) {
    Thumb* th = &thumbs[i];
    if (SDL_AtomicGet(&th->ready)) return;
    char path[800];
    snprintf(path, sizeof(path), "%s/scene.txt", rooms[i].dir);
    char* t = read_text(path, 8192);
    if (t) {
        char* save = NULL;
        for (char* l = strtok_r(t, "\r\n", &save); l; l = strtok_r(NULL, "\r\n", &save)) {
            float a[8];
            if (sscanf(l, "quad %f %f %f %f %f %f %f %f", &a[0], &a[1], &a[2], &a[3], &a[4], &a[5], &a[6], &a[7]) == 8) {
                float mx = (a[0] + a[2] + a[4] + a[6]) / 4, my = (a[1] + a[3] + a[5] + a[7]) / 4;
                for (int k = 0; k < 4; k++) { th->q[2 * k] = mx + (a[2 * k] - mx) * 1.025f; th->q[2 * k + 1] = my + (a[2 * k + 1] - my) * 1.025f; }
            } else if (sscanf(l, "front %f %f %f %f", &a[0], &a[1], &a[2], &a[3]) == 4) th->fr = (SDL_FRect){ a[0], a[1], a[2], a[3] };
        }
        free(t);
        snprintf(path, sizeof(path), "%s/bg.jpg", rooms[i].dir);
        SDL_Surface* b = media_load_image(path);
        if (!b) { snprintf(path, sizeof(path), "%s/bg.png", rooms[i].dir); b = media_load_image(path); }
        th->sbg = scaled(b, 384, 216);
        snprintf(path, sizeof(path), "%s/front.png", rooms[i].dir);
        SDL_Surface* f = media_load_image(path);
        if (f && th->fr.w > 0) th->sfront = scaled(f, (int)(th->fr.w * 0.3f + 0.5f), (int)(th->fr.h * 0.3f + 0.5f));   // (thumbnails are 216-384 wide)
        else if (f) th->sfront = f;
    }
    SDL_AtomicSet(&th->ready, 1);
}
static void thumbs_decode_all(void) { for (int i = 0; i < nrooms; i++) thumb_decode(i); }
static void thumb_upload(SDL_Renderer* r, int i) {
    Thumb* th = &thumbs[i];
    if (th->uploaded || !SDL_AtomicGet(&th->ready)) return;
    th->uploaded = true;
    th->bg = tex_from(r, th->sbg); th->sbg = NULL;
    th->front = tex_from(r, th->sfront); th->sfront = NULL;
}
static void thumb_load(SDL_Renderer* r, int i) {
    if (!SDL_AtomicGet(&thumbs[i].ready)) {
        if (painter) return;                          // (the painter gets to it: shown when it's ready)
        thumb_decode(i);                              // (no painter: here and now)
    }
    thumb_upload(r, i);
}
// Background warm-up (main thread, a frame at a time): one painted set or room picture becomes
// a texture per call, so the first change of set and the first ZL picker come up at once.
// True once everything is ready.
bool view_warm(SDL_Renderer* r) {
    view_prepare(paint_first);
    for (int v = VIEW_F50; v <= VIEW_F90; v++)
        if (!set_tex[v]) { if (SDL_AtomicGet(&set_ready[v])) { set_texture(r, v); return false; } return false; }
    for (int i = 0; i < nrooms; i++)
        if (!thumbs[i].uploaded) { if (SDL_AtomicGet(&thumbs[i].ready)) { thumb_upload(r, i); return false; } return false; }
    return true;
}
void view_thumbs_free(void) {                        // (at quit: the painter is done or never ran)
    if (painter) { SDL_WaitThread(painter, NULL); painter = NULL; }
    for (int i = 0; i < VIEW_MAX_ROOMS; i++) {
        if (thumbs[i].bg) SDL_DestroyTexture(thumbs[i].bg);
        if (thumbs[i].front) SDL_DestroyTexture(thumbs[i].front);
        if (thumbs[i].sbg) SDL_FreeSurface(thumbs[i].sbg);
        if (thumbs[i].sfront) SDL_FreeSurface(thumbs[i].sfront);
        memset(&thumbs[i], 0, sizeof(thumbs[i]));
    }
}
// pic: the picture (NULL: a dark screen); aspect: its shape. Returns false while it isn't ready.
bool view_thumb(int v, SDL_Renderer* r, SDL_Texture* pic, float aspect, SDL_FRect d) {
    float k = d.w / 1280;
    float su0 = 0, su1 = 1;                                       // a wide picture on a 4:3 screen: its middle
    if (aspect > 1.4f) { su0 = (1 - (4.0f / 3) / aspect) / 2; su1 = 1 - su0; }
    if (v == VIEW_FULL) {
        ui_rect(d.x, d.y, d.w, d.h, rgba(0x000000, 255));
        if (pic) {
            float dw = d.w, dh = d.w / (aspect > 0 ? aspect : 16.0f / 9);
            if (dh > d.h) { dh = d.h; dw = d.h * aspect; }
            SDL_FRect p = { d.x + (d.w - dw) / 2, d.y + (d.h - dh) / 2, dw, dh };
            SDL_RenderCopyF(r, pic, NULL, &p);
        }
        return true;
    }
    if (view_is_frame(v)) {
        SDL_Texture* t = set_texture(r, v);
        if (!t) return false;
        SDL_FRect s = { d.x + FR_S.x * k, d.y + FR_S.y * k, FR_S.w * k, FR_S.h * k };
        ui_rect(s.x, s.y, s.w, s.h, rgba(0x000000, 255));
        if (pic) { int tw, th; SDL_QueryTexture(pic, NULL, NULL, &tw, &th);
                   SDL_Rect sr = { (int)(su0 * tw), 0, (int)((su1 - su0) * tw), th }; SDL_RenderCopyF(r, pic, &sr, &s); }
        SDL_RenderCopyF(r, t, NULL, &d);
        return true;
    }
    if (!view_is_room(v)) return false;
    int i = v - VIEW_ROOM0;
    thumb_load(r, i);
    Thumb* th = &thumbs[i];
    if (!th->bg) return false;
    SDL_RenderCopyF(r, th->bg, NULL, &d);
    float q[8];
    for (int j = 0; j < 4; j++) { q[2 * j] = d.x + th->q[2 * j] * k; q[2 * j + 1] = d.y + th->q[2 * j + 1] * k; }
    if (pic) warp(r, pic, q, su0, 0, su1, 1, 0.03f, (SDL_Color){ 255, 255, 255, 255 });
    else warp(r, glow_tex ? glow_tex : th->bg, q, 0, 0, 0.001f, 0.001f, 0.03f, (SDL_Color){ 0, 0, 0, 255 });
    if (th->front) { SDL_FRect f = { d.x + th->fr.x * k, d.y + th->fr.y * k, th->fr.w * k, th->fr.h * k }; SDL_RenderCopyF(r, th->front, NULL, &f); }
    return true;
}
