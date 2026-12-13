#include "guide_ui.h"
#include "log.h"
#include "favorites.h"
#include "input.h"
#include "ui.h"
#include <math.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <time.h>

// Layout on the 1280x720 canvas (matches the mockup)
#define PIP_X 40.0f
#define PIP_Y 36.0f
#define PIP_W 560.0f
#define PIP_H 315.0f
#define INFO_X 636.0f
#define INFO_W 604.0f
#define HEAD_Y g_head_y
#define ROWS_Y g_rows_y
#define ROW_H 46.0f
#define ROW_GAP 6.0f
#define ROWS g_rows
#define CH_X 40.0f
#define CH_W 240.0f
#define GRID_X0 290.0f
#define GRID_X1 1240.0f
#define TICK_Y 664.0f
#define PITCH (ROW_H + ROW_GAP)
#define SLOT_MS (30 * 60 * 1000.0)
#define WIN_MS (4 * SLOT_MS)

// The layout: the full guide (TV + info card + 5 rows), or on a room's TV just the grid, taller.
static float g_head_y = 370, g_rows_y = 396;
static int g_rows = 5;
static bool g_tv;
static double floor_slot(double t) { return floor(t / SLOT_MS) * SLOT_MS; }
static float max_view(const GuideData* g) { float m = (g->nch - ROWS) * PITCH; return m > 0 ? m : 0; }
static float clampv(const GuideData* g, float v) { float m = max_view(g); return v < 0 ? 0 : v > m ? m : v; }

void gui_set_tv_mode(bool on) {
    g_tv = on;
    g_head_y = on ? 30 : 370; g_rows_y = on ? 56 : 396; g_rows = on ? 11 : 5;
}
bool gui_autoscroll = true;
bool (*gui_fav_channel)(const char* id);
const char* (*gui_facts)(const char* title, const char* year);
static float x_of(const GuideUi* u, double t) { return GRID_X0 + (float)((t - u->win_t0) / WIN_MS) * (GRID_X1 - GRID_X0); }
static double t_of(const GuideUi* u, float x) { return u->win_t0 + (x - GRID_X0) / (GRID_X1 - GRID_X0) * WIN_MS; }

bool gui_clock24 = false;           // Menu > PICTURE > Clock

static void fmt_time(char* out, size_t n, double ms, bool ampm) {
    time_t t = (time_t)(ms / 1000);
    struct tm lt;
#ifdef _WIN32
    localtime_s(&lt, &t);
#else
    localtime_r(&t, &lt);
#endif
    if (gui_clock24) { snprintf(out, n, "%02d:%02d", lt.tm_hour, lt.tm_min); return; }
    int h = lt.tm_hour % 12; if (!h) h = 12;
    if (ampm) snprintf(out, n, "%d:%02d %s", h, lt.tm_min, lt.tm_hour < 12 ? "AM" : "PM");
    else snprintf(out, n, "%d:%02d", h, lt.tm_min);
}

static void fmt_day(char* out, size_t n, double ms) {
    static const char* D[7] = { "SUNDAY", "MONDAY", "TUESDAY", "WEDNESDAY", "THURSDAY", "FRIDAY", "SATURDAY" };
    static const char* M[12] = { "JAN", "FEB", "MAR", "APR", "MAY", "JUN", "JUL", "AUG", "SEP", "OCT", "NOV", "DEC" };
    time_t t = (time_t)(ms / 1000);
    struct tm lt;
#ifdef _WIN32
    localtime_s(&lt, &t);
#else
    localtime_r(&t, &lt);
#endif
    snprintf(out, n, "%s \xC2\xB7 %s %d", D[lt.tm_wday], M[lt.tm_mon], lt.tm_mday);
}

static void dial2(char* out, size_t n, const char* dial) { snprintf(out, n, "%s%s", strlen(dial) == 1 ? "0" : "", dial[0] ? dial : "MY"); }   // ("MY": one of your channels - no number)

// Left-aligned word wrap, at most max_lines (the last one cut with an ellipsis). Returns lines drawn.
// Each word is measured on its own (the width cache keeps them), never a trial line: the old
// way measured a fresh string per word, and a guide refresh cost 200-590 ms on the Switch.
static int wrap_left(FontId f, int px, float x, float y, float w, float lh, int max_lines, Rgba c, const char* s) {
    char buf[600], line[600] = "";
    snprintf(buf, sizeof(buf), "%s", s ? s : "");
    float spw = ui_text_width(f, px, " "), lw = 0;
    int lines = 0;
    char* save = NULL;
    for (char* word = strtok_r(buf, " ", &save); word && lines < max_lines; word = strtok_r(NULL, " ", &save)) {
        float ww = ui_text_width(f, px, word);
        if (line[0] && lw + spw + ww > w) {
            if (lines == max_lines - 1) {                       // last line: fit what's left with an ellipsis
                char rest[600];
                snprintf(rest, sizeof(rest), "%s %s", line, word);
                for (char* r = strtok_r(NULL, " ", &save); r; r = strtok_r(NULL, " ", &save)) {
                    size_t k = strlen(rest); if (k + strlen(r) + 2 < sizeof(rest)) { rest[k] = ' '; strcpy(rest + k + 1, r); }
                }
                ui_text_fit(f, px, x, y + lines * lh, c, ALIGN_LEFT, w, rest);
                return lines + 1;
            }
            ui_text(f, px, x, y + lines * lh, c, ALIGN_LEFT, line);
            lines++;
            snprintf(line, sizeof(line), "%s", word);
            lw = ww;
        } else {
            size_t k = strlen(line);
            if (k + strlen(word) + 2 < sizeof(line)) { if (k) line[k++] = ' '; strcpy(line + k, word); }
            lw += (k ? spw : 0) + ww;
        }
    }
    if (line[0] && lines < max_lines) { ui_text_fit(f, px, x, y + lines * lh, c, ALIGN_LEFT, w, line); lines++; }
    return lines;
}

// ---------------------------------------------------------------- navigation

static void keep_visible(GuideUi* u, const GuideData* g, double now) {
    if (u->free) { u->top = (int)floorf(u->view / PITCH + 0.5f); u->free = false; }   // back from a roll / drag: move as little as possible
    u->hdrag = false;
    if (u->sel < 0) u->sel = 0;
    if (u->sel > g->nch - 1) u->sel = g->nch - 1;
    if (u->sel < u->top) u->top = u->sel;
    if (u->sel >= u->top + ROWS) u->top = u->sel - ROWS + 1;
    if (u->top > g->nch - ROWS) u->top = g->nch - ROWS;
    if (u->top < 0) u->top = 0;
    double back = floor_slot(now) - 3 * SLOT_MS * 2;                  // up to 3 hours of what already aired
    if (back < g->from_ms) back = g->from_ms;
    if (u->sel_t < back) u->sel_t = back;
    if (u->sel_t > g->to_ms - 1) u->sel_t = g->to_ms - 1;
    // spelunkr's guide lists shows only: station breaks and ads leave gaps between them. A cursor
    // that lands in a gap (Up/Down, a click, opening during a break) moves onto the next show.
    if (!guide_entry_at(g, u->sel, u->sel_t)) {
        const GuideEntry* nx = guide_next_after(g, u->sel, u->sel_t);
        if (nx) u->sel_t = nx->start_ms + 1;
    }
    double min0 = floor_slot(back);
    u->win_t0 = floor_slot(u->win_t0 + SLOT_MS / 2);                 // (a sideways drag may have left it between)
    while (u->sel_t >= u->win_t0 + WIN_MS - 1000) u->win_t0 += SLOT_MS;
    while (u->sel_t < u->win_t0) u->win_t0 -= SLOT_MS;
    if (u->win_t0 < min0) u->win_t0 = min0;
    u->win_goal = u->win_t0;
    u->goal = u->top * PITCH;
}

void gui_open(GuideUi* u, const GuideData* g, const char* tuned_id, double now) {
    gui_touch(u);
    u->open = true;
    u->opened_at = SDL_GetTicks64();
    int i = guide_find_channel(g, tuned_id ? tuned_id : "");
    u->sel = i < 0 ? 0 : i;
    u->top = u->sel - 2;
    u->sel_t = now;
    u->win_t0 = floor_slot(now);
    u->free = false;
    u->expanded = false;
    keep_visible(u, g, now);
    u->view = u->goal;
}

void gui_focus(GuideUi* u, const GuideData* g, int ch, double t, double now) {
    gui_touch(u);
    u->open = true;
    u->opened_at = SDL_GetTicks64();
    u->sel = ch < 0 ? 0 : ch;
    u->top = u->sel - 2;
    u->sel_t = t;
    u->win_t0 = floor_slot(now);
    u->free = false;
    keep_visible(u, g, now);
    u->view = u->goal;
}

const GuideEntry* gui_selected(const GuideUi* u, const GuideData* g) {
    return g->nch ? guide_entry_at(g, u->sel, u->sel_t) : NULL;
}

void gui_touch(GuideUi* u) {
    u->idle_at = SDL_GetTicks64();
    if (u->rolling) { u->rolling = false; u->free = false; u->goal = u->top * PITCH; }   // the roll never moved the highlight's row
}

void gui_tick(GuideUi* u, const GuideData* g, double now) {
    (void)now;
    uint64_t t = SDL_GetTicks64();
    float dt = u->tick_at && t > u->tick_at ? (t - u->tick_at) / 1000.0f : 0.016f;
    if (dt > 0.1f) dt = 0.1f;
    u->tick_at = t;
    if (!u->open || !g->nch) return;
    if (gui_autoscroll && g->nch > ROWS && u->idle_at && t - u->idle_at > 6000 && !u->hdrag) {
        if (!u->free) { u->free = true; u->goal = u->view; u->hold_until = t + 600; }
        u->rolling = true;
        float m = max_view(g);
        if (t > u->hold_until) {
            if (u->goal >= m) { u->goal = u->view = 0; u->hold_until = t + 1500; }          // over: start again at the top
            else {
                u->goal += 30.0f * dt;                                                      // ~half a row a second
                if (u->goal >= m) { u->goal = m; u->hold_until = t + 2500; }                // rest at the bottom
                u->view = u->goal;
            }
        }
    }
    u->goal = clampv(g, u->goal);
    float d = u->goal - u->view;                                  // ease (fast: a key press feels immediate)
    u->view = fabsf(d) < 0.5f ? u->goal : u->view + d * (1 - expf(-dt * 16));
    if (!u->hdrag && u->win_t0 != u->win_goal) {
        double dw = u->win_goal - u->win_t0;
        u->win_t0 = fabs(dw) < 1000 ? u->win_goal : u->win_t0 + dw * (1 - exp(-dt * 12));
    }
}

void gui_drag(GuideUi* u, const GuideData* g, float dx, float dy) {
    gui_touch(u);
    if (!u->free) { u->free = true; u->goal = u->view; }
    u->goal = u->view = clampv(g, u->view - dy);
    if (dx != 0) {                                                // the time axis follows the finger
        u->hdrag = true;
        u->win_t0 -= dx / (GRID_X1 - GRID_X0) * WIN_MS;
        double back = floor_slot(g->nch ? g->from_ms : u->win_t0);
        if (u->win_t0 < back) u->win_t0 = back;
        if (g->nch && u->win_t0 > g->to_ms - SLOT_MS) u->win_t0 = g->to_ms - SLOT_MS;
    }
}

void gui_drag_end(GuideUi* u) {
    if (u->hdrag) { u->hdrag = false; u->win_goal = floor_slot(u->win_t0 + SLOT_MS / 2); }   // settle on a half hour
}

static SDL_FRect act_hit[6];          // the action chips, as last drawn (Watch, star, Time, Spelunk, More, Back)
static SDL_FRect info_hit;            // the info card (a tap opens it bigger)

int gui_key(GuideUi* u, const GuideData* g, SDL_Keycode k, double now, char* tune_id, size_t n) {
    gui_touch(u);
    const GuideEntry* e = g->nch ? guide_entry_at(g, u->sel, u->sel_t) : NULL;
    if (u->expanded && (k == SDLK_ESCAPE || k == SDLK_BACKSPACE)) { u->expanded = false; return 0; }   // (back to the grid first)
    switch (k) {
    case SDLK_i: u->expanded = !u->expanded; return 0;          // the info card, big (the grid hides)
    case SDLK_ESCAPE: case SDLK_BACKSPACE: case SDLK_g: case SDLK_TAB: return 1;
    case SDLK_UP: u->sel = u->sel > 0 ? u->sel - 1 : g->nch - 1; break;          // wraps around, top <-> bottom
    case SDLK_DOWN: u->sel = u->sel < g->nch - 1 ? u->sel + 1 : 0; break;
    case SDLK_PAGEUP: u->sel -= ROWS; break;
    case SDLK_PAGEDOWN: u->sel += ROWS; break;
    case SDLK_HOME: u->sel_t = now; break;
    case SDLK_LEFT: {                                   // the previous show (not the break before this one)
        // Inside a long show (a 4-hour marathon), step back half an hour at a time first,
        // so the grid scrolls instead of leaping hours. Then on into what already aired.
        if (e && e->start_ms < u->win_t0) {
            u->win_t0 -= SLOT_MS;
            if (u->sel_t > u->win_t0 + WIN_MS - SLOT_MS) u->sel_t = u->win_t0 + WIN_MS - SLOT_MS;   // (well inside the window)
            if (u->sel_t < e->start_ms + 1) u->sel_t = e->start_ms + 1;
            break;
        }
        const GuideEntry* pv = guide_prev_before(g, u->sel, e ? e->start_ms : u->sel_t);
        if (pv) {   // its last half hour (a long one then scrolls back as above), or its start
            double end = pv->start_ms + pv->len_ms;
            u->sel_t = end - SLOT_MS > pv->start_ms ? end - SLOT_MS : pv->start_ms + 1;
        }
        break;
    }
    case SDLK_RIGHT: {
        const GuideEntry* nx = guide_next_after(g, u->sel, u->sel_t);
        // Same for a long show going forward: half an hour at a time until its end is on screen.
        if (e && e->start_ms + e->len_ms > u->win_t0 + WIN_MS + SLOT_MS) {
            u->win_t0 += SLOT_MS;
            if (u->sel_t < u->win_t0) u->sel_t = u->win_t0;
            break;
        }
        u->sel_t = nx ? nx->start_ms + 1 : u->sel_t + SLOT_MS;
        break;
    }
    case SDLK_RETURN: case SDLK_KP_ENTER: case SDLK_SPACE:
        if (g->nch) { snprintf(tune_id, n, "%s", g->ch[u->sel].id); return 2; }
        return 0;
    default: return 0;
    }
    if (g->nch) keep_visible(u, g, now);
    return 0;
}

int gui_click(GuideUi* u, const GuideData* g, float x, float y, double now, char* tune_id, size_t n) {
    gui_touch(u);
    for (int i = 0; i < 6 && !g_tv; i++) {
        const SDL_FRect* r = &act_hit[i];
        if (r->w > 0 && x >= r->x && x < r->x + r->w && y >= r->y && y < r->y + r->h) {
            if (i == 0 && g->nch) { snprintf(tune_id, n, "%s", g->ch[u->sel].id); return 2; }
            if (i == 1) return 3;
            if (i == 3) return 4;
            if (i == 4) { u->expanded = !u->expanded; return 0; }
            if (i == 5) { if (u->expanded) { u->expanded = false; return 0; } return 1; }
            return 0;
        }
    }
    if (!g_tv && info_hit.w > 0 && x >= info_hit.x && x < info_hit.x + info_hit.w && y >= info_hit.y && y < info_hit.y + info_hit.h) {
        u->expanded = !u->expanded; return 0;                     // (a tap on the card: bigger / back)
    }
    if (u->expanded) return 0;
    if (!g_tv && x >= PIP_X && x < PIP_X + PIP_W && y >= PIP_Y && y < PIP_Y + PIP_H) return 1;   // the TV: back to full screen
    if (!g->nch || y < ROWS_Y || y >= ROWS_Y + ROWS * PITCH) return 0;
    int ch = (int)floorf((y - ROWS_Y + u->view) / PITCH);
    if (ch < 0 || ch >= g->nch || fmodf(y - ROWS_Y + u->view, PITCH) >= ROW_H) return 0;
    if (u->free) { u->top = (int)floorf(u->view / PITCH + 0.5f); u->free = false; }
    double t = x < GRID_X0 ? now : t_of(u, x);
    const GuideEntry* was = guide_entry_at(g, u->sel, u->sel_t);
    const GuideEntry* now_e = guide_entry_at(g, ch, t);
    if (ch == u->sel && (x < GRID_X0 || (was && was == now_e))) { snprintf(tune_id, n, "%s", g->ch[ch].id); return 2; }
    u->sel = ch;
    u->sel_t = t;
    keep_visible(u, g, now);
    return 0;
}

void gui_wheel(GuideUi* u, const GuideData* g, int dy) {
    gui_touch(u);
    if (!u->free) { u->free = true; u->goal = u->view; }
    u->goal = clampv(g, u->goal - dy * PITCH);
}

// ---------------------------------------------------------------- drawing

// The ticker is kept as separate items: one long string would be a texture wider
// than the GPU allows (the Switch tops out well below the PC), which then gets
// re-rendered every frame.
#define TK_MAX 16
static char ticker[TK_MAX][300];
static int ticker_n;
static uint32_t ticker_ver;
static uint64_t ticker_at;

static void build_ticker(const GuideData* g, double now) {
    typedef struct { double t; int ch; const GuideEntry* e; } Up;
    Up ups[64];
    int n = 0;
    for (int c = 0; c < g->nch; c++) {
        const GuideEntry* e = guide_next_after(g, c, now);
        if (e && e->start_ms < now + 90 * 60000.0 && n < 64) { ups[n].t = e->start_ms; ups[n].ch = c; ups[n].e = e; n++; }
    }
    for (int i = 1; i < n; i++) for (int j = i; j > 0 && ups[j].t < ups[j - 1].t; j--) { Up tmp = ups[j]; ups[j] = ups[j - 1]; ups[j - 1] = tmp; }
    ticker_n = 0;
    snprintf(ticker[ticker_n++], sizeof(ticker[0]), "Free TV from the Internet Archive \xC2\xB7 ");
    for (int i = 0; i < n && i < 12 && ticker_n < TK_MAX - 1; i++) {
        char hm[16], d[8];
        fmt_time(hm, sizeof(hm), ups[i].t, false);
        dial2(d, sizeof(d), g->ch[ups[i].ch].dial);
        snprintf(ticker[ticker_n++], sizeof(ticker[0]), "%s%s%s%s: %s at %s \xC2\xB7 ", g->ch[ups[i].ch].dial[0] ? "CH " : "", g->ch[ups[i].ch].dial[0] ? d : "",
                 g->ch[ups[i].ch].dial[0] ? " " : "", g->ch[ups[i].ch].name, ups[i].e->title, hm);
    }
    snprintf(ticker[ticker_n++], sizeof(ticker[0]), "Watch on the web at spelunkr.tv \xC2\xB7 ");
}

// Wrapped text in a box that rolls slowly upward when it doesn't fit (pauses at the top and
// the bottom, then starts over), like a station's text crawl. Wrapping is cached per text.
static void draw_scroll_text(FontId f, int px, float x, float y, float w, float h, float lh, Rgba c, const char* s) {
    static char key[700]; static float key_w; static int key_px;
    static char lines[48][200]; static int nl;
    static uint64_t t0;
    if (!s) s = "";
    if (strncmp(key, s, sizeof(key) - 1) || key_w != w || key_px != px) {     // (re)wrap
        snprintf(key, sizeof(key), "%s", s); key_w = w; key_px = px; nl = 0; t0 = SDL_GetTicks64();
        char buf[700]; snprintf(buf, sizeof(buf), "%s", s);
        float spw = ui_text_width(f, px, " "), lw = 0;
        char line[200] = ""; char* save = NULL;
        for (char* word = strtok_r(buf, " ", &save); word && nl < 48; word = strtok_r(NULL, " ", &save)) {
            float ww = ui_text_width(f, px, word);
            if (line[0] && lw + spw + ww > w) { snprintf(lines[nl++], sizeof(lines[0]), "%s", line); line[0] = 0; lw = 0; }
            size_t k = strlen(line);
            if (k + strlen(word) + 2 < sizeof(line)) { if (k) line[k++] = ' '; strcpy(line + k, word); }
            lw += (k ? spw : 0) + ww;
        }
        if (line[0] && nl < 48) snprintf(lines[nl++], sizeof(lines[0]), "%s", line);
    }
    float total = nl * lh, over = total - h;
    float off = 0;
    if (over > 0) {
        const float PAUSE = 3500, SPEED = 0.018f;                 // ms at each end, px per ms
        float run = over / SPEED, cycle = PAUSE + run + PAUSE;
        float ph = fmodf((float)(SDL_GetTicks64() - t0), cycle);
        off = ph < PAUSE ? 0 : ph < PAUSE + run ? (ph - PAUSE) * SPEED : over;
    }
    ui_clip(x, y, w + 4, h);
    for (int i = 0; i < nl; i++) {
        float ly = y + i * lh - off;
        if (ly + lh < y || ly > y + h) continue;
        ui_text(f, px, x, ly, c, ALIGN_LEFT, lines[i]);
    }
    ui_unclip();
    if (over > 0 && off < over - 1) ui_grad_v(x, y + h - 14, w + 4, 14, rgba(C_INK, 0), rgba(C_INK, 150));   // (more below)
}

static void draw_info(const GuideUi* u, const GuideData* g, double now) {
    bool big = u->expanded;
    float x = INFO_X, y = PIP_Y, w = INFO_W, h = big ? TICK_Y - PIP_Y - 18 : PIP_H;
    ui_round_rect(x, y, w, h, 20, rgba(C_INK, big ? 215 : 160));
    ui_round_outline(x, y, w, h, 20, 1, rgba(0xFFFFFF, 22));
    // Day and clock tucked into the top, so the show's description gets the room (Switch 12-11)
    char day[40], clk[16];
    fmt_day(day, sizeof(day), now);
    fmt_time(clk, sizeof(clk), now, false);
    ui_text(FONT_UI_BOLD, 13, x + 26, y + 16, rgba(C_DIM, 255), ALIGN_LEFT, day);
    ui_text_glow(FONT_VCR, 44, x + w - 26, y + 4, rgba(C_GOLD, 255), rgba(0x403000, 90), ALIGN_RIGHT, clk);
    for (int i = 0; i < 6; i++) act_hit[i].w = 0;
    if (!g->nch) return;
    const GuideChannel* c = &g->ch[u->sel];
    const GuideEntry* e = guide_entry_at(g, u->sel, u->sel_t);
    char d[8]; dial2(d, sizeof(d), c->dial);
    float ty = y + 40;
    int tpx = big ? 30 : 26, tlh = big ? 34 : 30;
    int lines = wrap_left(FONT_UI_BOLD, tpx, x + 26, ty, w - 52, (float)tlh, 2, rgba(C_TEXT, 255), e ? e->title : c->name);
    ty += lines * tlh + 4;
    char meta[300];
    if (e) {
        char a[16], b[16];
        fmt_time(a, sizeof(a), e->start_ms, false);
        fmt_time(b, sizeof(b), e->start_ms + e->len_ms, true);
        snprintf(meta, sizeof(meta), "%s%s%s%s%s%s \xC2\xB7 %s \xE2\x80\x93 %s", c->dial[0] ? "CH " : "", c->dial[0] ? d : "", c->dial[0] ? " \xC2\xB7 " : "", c->name, e->year[0] ? " \xC2\xB7 " : "", e->year, a, b);
    } else if (c->dial[0]) snprintf(meta, sizeof(meta), "CH %s \xC2\xB7 %s", d, c->name);
    else snprintf(meta, sizeof(meta), "%s", c->name);
    if (c->watching > 0 && strlen(meta) < sizeof(meta) - 40)        // spelunkr.tv's live.json
        snprintf(meta + strlen(meta), sizeof(meta) - strlen(meta), " \xC2\xB7 %d watching", c->watching);
    ui_text_fit(FONT_UI, 15, x + 26, ty, rgba(C_DIM, 255), ALIGN_LEFT, w - 52, meta);
    ty += 24;
    // When: on now (time left) or starting later
    if (e) {
        char when[64];
        Rgba bg;
        if (now >= e->start_ms + e->len_ms) {
            char hm[16]; fmt_time(hm, sizeof(hm), e->start_ms, true);
            snprintf(when, sizeof(when), "AIRED AT %s", hm);
            bg = rgba(0x4A4F6A, 255);
        } else if (now >= e->start_ms) {
            int left = (int)((e->start_ms + e->len_ms - now) / 60000 + 0.5);
            snprintf(when, sizeof(when), "ON NOW \xC2\xB7 %d MIN LEFT", left < 1 ? 1 : left);
            bg = rgba(C_RED, 255);
        } else {
            int in = (int)((e->start_ms - now) / 60000 + 0.5);
            if (in < 90) snprintf(when, sizeof(when), "STARTS IN %d MIN", in < 1 ? 1 : in);
            else { char hm[16]; fmt_time(hm, sizeof(hm), e->start_ms, true); snprintf(when, sizeof(when), "STARTS AT %s", hm); }
            bg = rgba(C_ROW, 255);
        }
        float bw = ui_text_width(FONT_MONO, 13, when) + 18;
        ui_round_rect(x + 26, ty, bw, 22, 6, bg);
        ui_text(FONT_MONO, 13, x + 35, ty + 3, rgba(0xFFFFFF, 255), ALIGN_LEFT, when);
        if (fav_is(e->title)) {
            const char* fv = "\xE2\x98\x85 FAVORITE";
            float fw = ui_text_width(FONT_UI_BOLD, 12, fv) + 18;
            ui_round_rect(x + 26 + bw + 8, ty, fw, 22, 6, rgba(C_GOLD, 255));
            ui_text(FONT_UI_BOLD, 12, x + 35 + bw + 8, ty + 4, rgba(C_INK, 255), ALIGN_LEFT, fv);
        }
        ty += 32;
    }
    // Actions along the bottom, centred and low; the description gets everything between and
    // rolls up slowly when it's longer than that.
    float ay = y + h - 36;
    // About the show (Wikipedia, else the tape's archive.org description; 3DS parity), else
    // the channel's own line while it's looked up or when nothing is found.
    const char* about = e && gui_facts ? gui_facts(e->title, e->year) : NULL;
    const char* text = about && about[0] ? about : c->desc;
    int dpx = big ? 20 : 15; float dlh = big ? 29 : 21;
    if (ay - 8 - ty > dlh) draw_scroll_text(FONT_UI, dpx, x + 26, ty, w - 52, ay - 8 - ty, dlh, rgba(0xC9CFE6, 255), text);
    char more[24]; snprintf(more, sizeof(more), "%s", in_pad_mode() ? in_button_label(IN_BTN_ZR) : "I");
    struct { const char* k; const char* t; bool on; } A[] = {
        { in_nav_label(2), "Watch", true }, { in_label(A_FAVORITE), "\xE2\x98\x85 Menu", false },
        { "\xE2\x86\x90\xE2\x86\x92", "Time", false }, { in_label(A_SPELUNK), "Spelunk", false },
        { more, big ? "Less" : "More", false }, { in_nav_label(3), "Back", false },
    };
    char lab[6][64]; float bwv[6], tot = 0;
    for (int i = 0; i < 6; i++) {
        snprintf(lab[i], sizeof(lab[0]), "%s  %s", A[i].k, A[i].t);
        bwv[i] = ui_text_width(FONT_UI_BOLD, 13, lab[i]) + 18;
        tot += bwv[i] + (i ? 6 : 0);
    }
    float ax = x + (w - tot) / 2;
    if (ax < x + 10) ax = x + 10;
    for (int i = 0; i < 6; i++) {
        ui_round_rect(ax, ay, bwv[i], 26, 8, A[i].on ? rgba(C_GOLD, 255) : rgba(0xFFFFFF, 20));
        ui_text(FONT_UI_BOLD, 13, ax + 9, ay + 5, A[i].on ? rgba(C_INK, 255) : rgba(C_TEXT, 255), ALIGN_LEFT, lab[i]);
        act_hit[i] = (SDL_FRect){ ax, ay, bwv[i], 26 };
        ax += bwv[i] + 6;
    }
    info_hit = (SDL_FRect){ x, y, w, ay - 4 - y };
}

// Expanded info: under the TV, what's on later on that channel.
static void draw_later(const GuideUi* u, const GuideData* g, double now) {
    float x = PIP_X, y = PIP_Y + PIP_H + 22, w = PIP_W, h = TICK_Y - 18 - y;
    ui_round_rect(x, y, w, h, 18, rgba(C_INK, 170));
    ui_round_outline(x, y, w, h, 18, 1, rgba(0xFFFFFF, 22));
    if (!g->nch) return;
    const GuideChannel* c = &g->ch[u->sel];
    char hd[120]; snprintf(hd, sizeof(hd), "LATER ON %s", c->name);
    for (char* q = hd; *q; q++) if (*q >= 'a' && *q <= 'z') *q -= 32;
    ui_text_fit(FONT_MONO, 15, x + 22, y + 14, rgba(C_GOLD, 255), ALIGN_LEFT, w - 44, hd);
    const GuideEntry* e = guide_entry_at(g, u->sel, u->sel_t);
    double t = e ? e->start_ms : u->sel_t;
    for (int i = 0; i < 6; i++) {
        const GuideEntry* nx = guide_next_after(g, u->sel, t);
        if (!nx) break;
        t = nx->start_ms;
        char hm[16]; fmt_time(hm, sizeof(hm), nx->start_ms, true);
        float ry = y + 46 + i * 36;
        if (ry + 30 > y + h) break;
        ui_text(FONT_MONO, 15, x + 22, ry + 4, rgba(C_DIM, 255), ALIGN_LEFT, hm);
        ui_text_fit(FONT_UI_BOLD, 17, x + 130, ry + 2, rgba(C_TEXT, 240), ALIGN_LEFT, w - 152, nx->title);
    }
    (void)now;
}

static void draw_grid(const GuideUi* u, const GuideData* g, const char* tuned_id, double now) {
    // Header: the four half-hour columns
    ui_text(FONT_MONO, 15, CH_X + 6, HEAD_Y, rgba(C_DIM, 255), ALIGN_LEFT, "CHANNEL");
    ui_clip(GRID_X0, HEAD_Y - 4, GRID_X1 - GRID_X0, 26);
    for (double t = floor_slot(u->win_t0); t < u->win_t0 + WIN_MS; t += SLOT_MS) {
        char hm[16]; fmt_time(hm, sizeof(hm), t, true);
        bool cur = now >= t && now < t + SLOT_MS;
        ui_text(FONT_MONO, 15, x_of(u, t) + 12, HEAD_Y, rgba(cur ? C_GOLD : C_DIM, 255), ALIGN_LEFT, hm);
    }
    ui_unclip();
    if (!g->nch) {
        ui_text(FONT_UI_BOLD, 20, (GRID_X0 + GRID_X1) / 2, ROWS_Y + 100, rgba(C_DIM, 255), ALIGN_CENTER, "Loading the guide...");
        return;
    }
    int first = (int)floorf(u->view / PITCH);
    float off = u->view - first * PITCH, list_y1 = ROWS_Y + ROWS * PITCH - ROW_GAP;
    for (int r = 0; r <= ROWS; r++) {
        int ci = first + r;
        if (ci < 0) continue;
        if (ci >= g->nch) break;
        const GuideChannel* c = &g->ch[ci];
        float y = ROWS_Y + r * PITCH - off;
        float cy0 = y < ROWS_Y ? ROWS_Y : y, cy1 = y + ROW_H > list_y1 ? list_y1 : y + ROW_H;
        if (cy1 <= cy0) continue;
        ui_clip(CH_X - 4, cy0, GRID_X1 - CH_X + 4, cy1 - cy0);    // rows slide under the edges of the list
        bool sel_row = ci == u->sel;
        bool tuned = tuned_id && !strcmp(tuned_id, c->id);
        if (sel_row) ui_round_rect(CH_X, y, CH_W, ROW_H, 10, rgba(C_GOLD, 30));
        if (ui_season_channel(c->id)) ui_season_fx(CH_X, y, CH_W, ROW_H, 255);   // (spelunkr's Holiday Spirit: snow, like the website)
        Rgba col = ui_parse_color(c->color, C_ROW);
        char d[8]; dial2(d, sizeof(d), c->dial);
        float bw = d[2] ? 64 : 52;
        ui_round_rect(CH_X + 6, y + 5, bw, ROW_H - 10, 9, col);
        ui_text(FONT_VCR, 30, CH_X + 6 + bw / 2, y + 7, ui_text_on(col), ALIGN_CENTER, d);
        float vw = 0;                                             // viewers on spelunkr.tv now, dim at the right
        if (c->watching > 0) {
            char vc[16]; snprintf(vc, sizeof(vc), "%d", c->watching);
            vw = ui_text(FONT_MONO, 12, CH_X + CH_W - 18, y + 15, rgba(C_DIM, 230), ALIGN_RIGHT, vc) + 8;
        }
        if (gui_fav_channel && gui_fav_channel(c->id)) {
            ui_text(FONT_UI_BOLD, 15, CH_X + 18 + bw, y + 12, rgba(C_GOLD, 255), ALIGN_LEFT, "\xE2\x98\x85");
            ui_text_fit(FONT_UI_BOLD, 15, CH_X + 38 + bw, y + 13, rgba(C_TEXT, 255), ALIGN_LEFT, CH_W - bw - 48 - vw, c->name);
        } else ui_text_fit(FONT_UI_BOLD, 15, CH_X + 18 + bw, y + 13, rgba(C_TEXT, 255), ALIGN_LEFT, CH_W - bw - 28 - vw, c->name);
        if (tuned) ui_round_rect(CH_X + CH_W - 10, y + ROW_H / 2 - 4, 8, 8, 4, rgba(0xFF5A5A, 255));   // watching now
        // Programme cells
        int drawn = 0;
        for (int i = 0; i < c->count; i++) {
            const GuideEntry* e = &g->ent[c->first + i];
            double s = e->start_ms, en = e->start_ms + e->len_ms;
            if (en <= u->win_t0 || s >= u->win_t0 + WIN_MS) continue;
            float x0 = x_of(u, s < u->win_t0 ? u->win_t0 : s);
            float x1 = x_of(u, en > u->win_t0 + WIN_MS ? u->win_t0 + WIN_MS : en) - 6;
            if (x1 - x0 < 4) continue;
            drawn++;
            bool on_now = now >= s && now < en;
            bool hi = sel_row && u->sel_t >= s && u->sel_t < en;
            Rgba bg = hi ? rgba(C_GOLD, 255) : on_now ? rgba(0x34408F, 235) : rgba(C_ROW, 140);
            ui_round_rect(x0, y, x1 - x0, ROW_H, 9, bg);
            if (on_now && tuned && !hi) ui_rect(x0, y + 6, 3, ROW_H - 12, rgba(0xFF5A5A, 255));
            float tw = x1 - x0 - 24;
            if (tw > 24) {
                Rgba fg = hi ? rgba(C_INK, 255) : rgba(C_TEXT, 255);
                float sx = 0;
                if (fav_is(e->title) && tw > 40) {                          // a favorite show
                    ui_text(FONT_UI_BOLD, 15, x0 + 12, y + 12, hi ? rgba(C_INK, 255) : rgba(C_GOLD, 255), ALIGN_LEFT, "\xE2\x98\x85");
                    sx = 20; tw -= 20;
                }
                float used = sx + ui_text_fit(FONT_UI_BOLD, 15, x0 + 14 + sx, y + 13, fg, ALIGN_LEFT, tw, e->title);
                if (e->year[0] && used + 50 < tw)
                    ui_text(FONT_UI, 13, x0 + 14 + used + 8, y + 15, hi ? rgba(0x5A4B10, 255) : rgba(C_DIM, 255), ALIGN_LEFT, e->year);
            }
        }
        if (!drawn) {
            ui_round_rect(GRID_X0, y, GRID_X1 - GRID_X0 - 6, ROW_H, 9, rgba(C_ROW, 70));
            ui_text(FONT_UI, 14, GRID_X0 + 14, y + 14, rgba(C_DIM, 255), ALIGN_LEFT, "No listings for this time");
        }
        ui_unclip();
    }
    // Scroll hint
    if (u->view > 1) ui_text(FONT_UI_BOLD, 12, CH_X + CH_W / 2, ROWS_Y - 14, rgba(C_DIM, 200), ALIGN_CENTER, "\xE2\x96\xB2");
    if (u->view < max_view(g) - 1) ui_text(FONT_UI_BOLD, 12, CH_X + CH_W / 2, ROWS_Y + ROWS * (ROW_H + ROW_GAP) - 6, rgba(C_DIM, 200), ALIGN_CENTER, "\xE2\x96\xBC");
    // The "now" line
    if (now >= u->win_t0 && now < u->win_t0 + WIN_MS) {
        float x = x_of(u, now);
        ui_rect(x - 1, HEAD_Y + 22, 2, ROWS * (ROW_H + ROW_GAP) + 6, rgba(C_GOLD, 220));
        ui_rect(x - 3, HEAD_Y + 22, 6, 2, rgba(C_GOLD, 255));
    }
}

static void draw_ticker(const GuideData* g, double now) {
    if (ticker_ver != g->version || SDL_GetTicks64() - ticker_at > 60000 || !ticker_n) {
        build_ticker(g, now);
        ticker_ver = g->version;
        ticker_at = SDL_GetTicks64();
    }
    ui_rect(0, TICK_Y, UI_W, UI_H - TICK_Y, rgba(C_INK, 255));
    ui_rect(0, TICK_Y, UI_W, 2, rgba(C_GOLD, 255));
    float tag_w = ui_text_width(FONT_VCR, 30, "SPELUNKR") + 44;
    float x0 = tag_w + 20, w = UI_W - x0;
    static float iw[TK_MAX];
    float tw = 0;
    for (int i = 0; i < ticker_n; i++) { iw[i] = ui_text_width(FONT_MONO, 18, ticker[i]); tw += iw[i]; }
    if (tw > 0) {
        float off = fmodf((float)(SDL_GetTicks64() % 10000000ULL) * 0.09f, tw);
        ui_clip(x0, TICK_Y + 2, w, UI_H - TICK_Y - 2);
        for (float x = x0 - off; x < UI_W; x += tw) {
            float ix = x;
            for (int i = 0; i < ticker_n && ix < UI_W; i++) {
                if (ix + iw[i] > x0) ui_text(FONT_MONO, 18, ix, TICK_Y + 17, rgba(0xCFD6F5, 255), ALIGN_LEFT, ticker[i]);
                ix += iw[i];
            }
        }
        ui_unclip();
    }
    ui_rect(0, TICK_Y + 2, tag_w, UI_H - TICK_Y - 2, rgba(C_RED, 255));
    ui_text(FONT_VCR, 30, tag_w / 2, TICK_Y + 12, rgba(0xFFFFFF, 255), ALIGN_CENTER, "SPELUNKR");
}

double gui_dbg_ms[4];      // last frame: TV, info card, grid, ticker (for the slow-frame log)
static double ms_since(uint64_t* t) { uint64_t n = SDL_GetPerformanceCounter(); double d = (n - *t) * 1000.0 / SDL_GetPerformanceFrequency(); *t = n; return d; }

void gui_draw(GuideUi* u, const GuideData* g, const char* tuned_id, double now, GuidePipFn pip, const char* status) {
    uint64_t tk = SDL_GetPerformanceCounter();
    Rgba bg = rgba(C_INDIGO, 255);
    ui_rect(0, 0, UI_W, UI_H, bg);
    if (g_tv) {                                         // on a room's TV: just the listings
        ui_grad_v(0, 0, UI_W, 200, rgba(0x2B1680, 255), rgba(C_INDIGO, 255));
        gui_dbg_ms[0] = gui_dbg_ms[1] = ms_since(&tk);
    } else {
    ui_grad_v(0, 0, UI_W, 360, rgba(0x2B1680, 255), rgba(C_INDIGO, 255));
    // The TV: live picture in a rounded frame with a gold bezel
    ui_rect(PIP_X, PIP_Y, PIP_W, PIP_H, rgba(0, 255));
    if (pip) pip(PIP_X, PIP_Y, PIP_W, PIP_H);
    ui_corner_mask(PIP_X, PIP_Y, PIP_W, PIP_H, 22, rgba(0x0D0A2A, 255));   // (same colour as the bezel)
    ui_round_outline(PIP_X - 6, PIP_Y - 6, PIP_W + 12, PIP_H + 12, 28, 7, rgba(0x0D0A2A, 255));
    ui_round_outline(PIP_X - 8, PIP_Y - 8, PIP_W + 16, PIP_H + 16, 30, 2, rgba(C_GOLD, 150));
    if (g->nch) {
        int ti = guide_find_channel(g, tuned_id ? tuned_id : "");
        if (ti >= 0) {
            char t[80], d[8]; dial2(d, sizeof(d), g->ch[ti].dial);
            if (g->ch[ti].dial[0]) snprintf(t, sizeof(t), "CH %s", d); else snprintf(t, sizeof(t), "%.20s", g->ch[ti].name);   // (yours: by name)
            ui_text_glow(FONT_VCR, 40, PIP_X + 22, PIP_Y + 12, rgba(0xEAFFEA, 255), rgba(0x226633, 110), ALIGN_LEFT, t);
        }
    }
    gui_dbg_ms[0] = ms_since(&tk);
    draw_info(u, g, now);
    if (u->expanded) draw_later(u, g, now);
    gui_dbg_ms[1] = ms_since(&tk);
    }
    if (!u->expanded || g_tv) draw_grid(u, g, tuned_id, now);
    gui_dbg_ms[2] = ms_since(&tk);
    draw_ticker(g, now);
    gui_dbg_ms[3] = ms_since(&tk);
    if (status && status[0]) ui_text(FONT_UI, 13, UI_W - 40, HEAD_Y, rgba(0xFF8A80, 255), ALIGN_RIGHT, status);
}
