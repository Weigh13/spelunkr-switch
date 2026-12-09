// Drawing helpers for the desktop/Switch UI: cached text, rounded glass panels,
// gradients, TV snow and the CRT overlay. Everything is laid out on a fixed
// 1280x720 canvas (SDL scales it to the window), the Switch's handheld size.
#pragma once
#include <SDL.h>
#include <stdbool.h>
#include <stdint.h>

#define UI_W 1280
#define UI_H 720

typedef enum { FONT_UI, FONT_UI_BOLD, FONT_VCR, FONT_MONO, FONT_COUNT } FontId;
enum { ALIGN_LEFT = 0, ALIGN_CENTER = 1, ALIGN_RIGHT = 2 };

typedef struct { uint8_t r, g, b, a; } Rgba;
static inline Rgba rgba(uint32_t hex, uint8_t a) { Rgba c = { (uint8_t)(hex >> 16), (uint8_t)(hex >> 8), (uint8_t)hex, a }; return c; }

// The SPELUNKR palette (same as the 3DS app)
#define C_INDIGO 0x1C0A57
#define C_INK    0x0B0F26
#define C_ROW    0x2A3580
#define C_GOLD   0xFFD740
#define C_TEXT   0xE8EAF0
#define C_DIM    0x8899CC
#define C_RED    0xD2500C

bool  ui_init(SDL_Renderer* r, const char* font_dir);
void  ui_quit(void);
void  ui_frame_begin(void);                    // once per frame (text cache housekeeping)
void  ui_set_text_budget(double ms);           // ms of new-text rendering per frame (0 = no limit)

// Text: returns the drawn width. glow = soft VCR phosphor glow behind it.
float ui_text(FontId f, int px, float x, float y, Rgba c, int align, const char* s);
float ui_text_shadow(FontId f, int px, float x, float y, Rgba c, int align, const char* s);
float ui_text_glow(FontId f, int px, float x, float y, Rgba c, Rgba glow, int align, const char* s);
float ui_text_width(FontId f, int px, const char* s);
// Text cut to fit max_w (adds an ellipsis).
float ui_text_fit(FontId f, int px, float x, float y, Rgba c, int align, float max_w, const char* s);
// Word-wrapped, centred block; returns its height.
float ui_text_block(FontId f, int px, float cx, float y, float max_w, Rgba c, const char* s);

void ui_rect(float x, float y, float w, float h, Rgba c);
void ui_round_rect(float x, float y, float w, float h, float rad, Rgba c);
void ui_round_rect_grad(float x, float y, float w, float h, float rad, Rgba left, Rgba right);
void ui_round_outline(float x, float y, float w, float h, float rad, float thick, Rgba c);
void ui_grad_v(float x, float y, float w, float h, Rgba top, Rgba bottom);

// Covers the four corners outside a rounded rectangle (fakes rounded corners on video).
void ui_corner_mask(float x, float y, float w, float h, float rad, Rgba c);
void ui_clip(float x, float y, float w, float h);   // limit drawing to this canvas rect
void ui_unclip(void);
Rgba ui_text_on(Rgba bg);                           // black or white, whichever reads on bg
void ui_snow(float x, float y, float w, float h, uint8_t alpha);   // fresh TV static every frame
void ui_crt(float x, float y, float w, float h, float strength);    // scanlines + vignette (0..1)
enum { CRT_OFF, CRT_SCANLINES, CRT_TRINITRON, CRT_SLOT, CRT_SHADOW, CRT_PVM, CRT_STYLES };
// Off-screen pictures (render targets) are made in the renderer's own first format: the Switch's
// GLES2 driver swapped red and blue in an RGBA8888 one (Switch c853dec: every set and room).
void ui_set_target_format(uint32_t f);
uint32_t ui_target_format(void);
void ui_crt_style(float x, float y, float w, float h, int style, float strength);
const char* ui_crt_name(int style);
bool ui_crt_masked(int style);       // a phosphor mask (darkens: the picture is brightened to match)
void ui_button_glyph(float cx, float cy, const char* label, Rgba bg, Rgba fg);
Rgba ui_parse_color(const char* hex, uint32_t fallback);
void ui_ellipse(float cx, float cy, float rx, float ry, Rgba c);   // filled
void ui_tri(float x0, float y0, float x1, float y1, float x2, float y2, Rgba c);
void ui_line(float x0, float y0, float x1, float y1, float thick, Rgba c);
// Seasonal effect over a channel's name (spelunkr's Holiday Spirit): snow in the holidays, like
// the website's guide; leaves, hearts, petals or fireflies the rest of the year.
enum { SEASON_SNOW, SEASON_FLURRY, SEASON_HEARTS, SEASON_PETALS, SEASON_FIREFLIES, SEASON_LEAVES };
int  ui_season(void);
void ui_season_fx(float x, float y, float w, float h, uint8_t alpha);
bool ui_season_channel(const char* id);
