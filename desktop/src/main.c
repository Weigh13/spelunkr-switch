// SPELUNKR for PC (unofficial) - first light.
// The same tuner as the 3DS app (3ds/source/core), played with FFmpeg + SDL2 on
// a 1280x720 canvas. This UI is shared with the coming Switch build.

#include <SDL.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <time.h>
#include <sys/stat.h>

#include "dplayer.h"
#include "guide.h"
#include "guide_ui.h"
#include "ui.h"
#include "spelunkr.h"
#include "engine.h"
#include "http.h"
#include "log.h"
#include "input.h"
#include "favorites.h"
#include "platform.h"
#include "social.h"
#include "muzak.h"
#include "sfx.h"
#include "subs.h"
#include "profiles.h"
#include "views.h"
#include "mine.h"
#include "link_host.h"
#include "extras.h"
#include "pip.h"
#include "hwdec.h"
#include "spklink.h"
#define SPK_LINE SPK_LINK_LINE_MAX
#define spk_field spk_link_field
#include "media.h"

#ifndef APP_VERSION
#define APP_VERSION "1.1.1"
#endif
#ifndef BUILD_ID
#define BUILD_ID "dev"
#endif
#ifndef PLATFORM_NAME
#define PLATFORM_NAME "PC"
#endif
// Updates come from the public repo's newest release (Switch: the .nro, checked against GitHub's
// SHA-256 before it replaces this one; PC: a link to the download page).
#ifdef __SWITCH__
#define UPD_REPO  "Weigh13/spelunkr-switch"
#define UPD_ASSET "spelunkr.nro"
#else
#define UPD_REPO  "Weigh13/spelunkr-pc"
#define UPD_ASSET ""
#endif
static char nro_path[600];            // (Switch) where this .nro is, from the Homebrew Menu (argv[0])
#ifndef M_PI
#define M_PI 3.14159265358979323846
#endif

// ---------------------------------------------------------------- settings

static struct {
    char  last[64];
    char  prev[64];
    float volume;
    int   crt;          // CRT look: CRT_OFF .. CRT_PVM (ui.h); 1 = plain scanlines (the old "on")
    int   fullscreen;
    int   clock24;      // 0 = 12-hour clock, 1 = 24-hour
    int   hints;        // 1 = show the controls bar at start and on input
    int   av_offset;    // sound/picture sync (ms, + shows video earlier)
    int   start_mode;   // 0 = last channel, 1 = spelunk (a random channel)
    int   dim;          // dimmer: 0 off, 1..8 = 10%..80% darker
    int   reacts;       // 1 = show reactions floating over the picture
    float chat_scale;   // chat panel size (0.8 .. 1.7; the left stick changes it)
    int   ctrl_ver;     // controller defaults version (2: + pauses, A opens the guide)
    int   muzak;        // waiting music: 0 off, 1 + MUZAK_JAZZ / CHIPTUNE / ELEVATOR
    int   tv_static;    // static while tuning
    int   sfx;          // channel-change sounds and clicks (3DS parity)
    int   autoscroll;   // the guide rolls by on its own when idle
    int   captions;     // captions under the picture (archive.org subtitle files)
    int   frame;        // the TV set: VIEW_FULL (none) or VIEW_F50..VIEW_F90 (views.h)
    char  room[48];     // the room the TV is in (a scene's folder name; "" none) - over the set when on
    int   era_color;    // period colour on the sets and in the rooms (1950s black and white ...)
    int   room_guide;   // in a room, the guide: 1 = a TV-guide book in your hands, 0 = full screen
    // (newer settings go below, so the initializer's order holds)
    int   link;         // the 3DS remote (answers on the Wi-Fi)
    int   yuv_rgb;      // sets/rooms get an RGB copy of the picture: -1 = if the driver needs it (tested at start), 0 no, 1 yes
    int   chat_mini;    // the chat pop-out shows just the reactions bar (the chat folded away)
    float room_zoom;    // in a room: zoomed in on the TV, 1.0 (the whole room) .. 3.0
    int   auto_vol;     // auto volume: loud and quiet tapes evened out (3DS parity)
    int   tips_seen;    // the first-run tips were shown
    int   pip_mode;     // picture-in-picture: 0 off, 1 a mini guide, 2 a second channel
    char  pip_ch[64];   // ...that channel
    int   pip_size;     // ...its size: 0 small, 1 medium, 2 large
} cfg = { "", "", 1.0f, 1, 0, 0, 1, 0, 0, 0, 1, 1.0f, 2, 1, 1, 1, 1, 0, 0, "", 1, 1, 1, -1, 0, 1.0f, 0, 0, 0, "", 0 };

static char pref_dir[600], cfg_path[700];

static void config_load(void) {
    prof_defaults();
    FILE* f = fopen(cfg_path, "r");
    if (!f) return;
    cfg.ctrl_ver = 1;
    cfg.yuv_rgb = -1;
    cfg.link = 1;                 // (a settings file without "controls=" predates the new pad defaults)
    static char line[6000], v[5000];  // (profile lines carry channel lists)
    while (fgets(line, sizeof(line), f)) {
        char k[64];
        v[0] = 0;
        if (sscanf(line, "%63[^=]=%4999[^\n]", k, v) < 1) continue;
        if (prof_load_line(k, v)) continue;
        if (!strcmp(k, "last")) snprintf(cfg.last, sizeof(cfg.last), "%s", v);
        else if (!strcmp(k, "prev")) snprintf(cfg.prev, sizeof(cfg.prev), "%s", v);
        else if (!strcmp(k, "volume")) cfg.volume = (float)atof(v);
        else if (!strcmp(k, "crt")) cfg.crt = atoi(v);
        else if (!strcmp(k, "fullscreen")) cfg.fullscreen = atoi(v);
        else if (!strcmp(k, "clock24")) cfg.clock24 = atoi(v);
        else if (!strcmp(k, "hints")) cfg.hints = atoi(v);
        // (sync is per tape now - sync.txt; the old global "sync_ms" is ignored)
        else if (!strcmp(k, "dim")) cfg.dim = atoi(v);
        else if (!strcmp(k, "reacts")) cfg.reacts = atoi(v);
        else if (!strcmp(k, "chat_scale")) cfg.chat_scale = (float)atof(v);
        else if (!strcmp(k, "chat_mini")) cfg.chat_mini = atoi(v) != 0;
        else if (!strcmp(k, "room_zoom")) { cfg.room_zoom = (float)atof(v); if (!(cfg.room_zoom >= 1 && cfg.room_zoom <= 3)) cfg.room_zoom = 1; }
        else if (!strcmp(k, "controls")) cfg.ctrl_ver = atoi(v);
        else if (!strcmp(k, "muzak")) cfg.muzak = atoi(v) % 4;
        else if (!strcmp(k, "static")) cfg.tv_static = atoi(v);
        else if (!strcmp(k, "sfx")) cfg.sfx = atoi(v);
        else if (!strcmp(k, "autoscroll")) cfg.autoscroll = atoi(v);
        else if (!strcmp(k, "captions")) cfg.captions = atoi(v);
        else if (!strcmp(k, "view")) {                    // (before the set and the room were separate)
            int o = atoi(v);
            static const char* OLD[4] = { "xmas", "parlor40", "den70", "bedroom90" };
            if (o >= VIEW_F50 && o <= VIEW_F90) cfg.frame = o;
            else if (o >= 5 && o <= 8) snprintf(cfg.room, sizeof(cfg.room), "%s", OLD[o - 5]);
        }
        else if (!strcmp(k, "frame")) { cfg.frame = atoi(v); if (cfg.frame < 0 || cfg.frame > VIEW_F90) cfg.frame = 0; }
        else if (!strcmp(k, "room")) snprintf(cfg.room, sizeof(cfg.room), "%s", v);
        else if (!strcmp(k, "era_color")) cfg.era_color = atoi(v) != 0;
        else if (!strcmp(k, "room_guide")) cfg.room_guide = atoi(v) != 0;
        else if (!strcmp(k, "yuv_rgb")) cfg.yuv_rgb = atoi(v);
        else if (!strcmp(k, "link")) cfg.link = atoi(v) != 0;
        else if (!strncmp(k, "key.", 4) || !strncmp(k, "pad.", 4)) in_load_line(k, v);
        else if (!strcmp(k, "start")) cfg.start_mode = atoi(v);
        else if (!strcmp(k, "auto_vol")) cfg.auto_vol = atoi(v) != 0;
        else if (!strcmp(k, "tips_seen")) cfg.tips_seen = atoi(v);
        else if (!strcmp(k, "pip")) cfg.pip_mode = atoi(v) % 3;
        else if (!strcmp(k, "pip_ch")) snprintf(cfg.pip_ch, sizeof(cfg.pip_ch), "%s", v);
        else if (!strcmp(k, "pip_size")) cfg.pip_size = (atoi(v) % 3 + 3) % 3;
    }
    fclose(f);
}
static void config_save(void) {
    FILE* f = fopen(cfg_path, "w");
    if (!f) return;
    fprintf(f, "last=%s\nprev=%s\nvolume=%.2f\ncrt=%d\nfullscreen=%d\nclock24=%d\nhints=%d\nstart=%d\ndim=%d\nreacts=%d\nchat_scale=%.2f\ncontrols=%d\nmuzak=%d\nstatic=%d\nsfx=%d\nautoscroll=%d\ncaptions=%d\nframe=%d\nroom=%s\nera_color=%d\nroom_guide=%d\nyuv_rgb=%d\nlink=%d\nchat_mini=%d\nroom_zoom=%.2f\nauto_vol=%d\ntips_seen=%d\npip=%d\npip_ch=%s\npip_size=%d\n",
            cfg.last, cfg.prev, cfg.volume, cfg.crt, cfg.fullscreen, cfg.clock24, cfg.hints, cfg.start_mode, cfg.dim, cfg.reacts, cfg.chat_scale, cfg.ctrl_ver,
            cfg.muzak, cfg.tv_static, cfg.sfx, cfg.autoscroll, cfg.captions, cfg.frame, cfg.room, cfg.era_color, cfg.room_guide, cfg.yuv_rgb, cfg.link, cfg.chat_mini, cfg.room_zoom, cfg.auto_vol, cfg.tips_seen, cfg.pip_mode, cfg.pip_ch, cfg.pip_size);
    in_save(f);
    prof_save(f);
    fclose(f);
}

// ---------------------------------------------------------------- lineup and guide (background worker: guide.c)

typedef struct { char id[48], dial[8], name[64], color[12]; } Chan;
static Chan chans[SPK_MAX_CHANNELS];
static int nchans;
static SDL_mutex* chan_lock;
static char* glue_src;
static char data_base[200] = "https://data.spelunkr.tv/", fallback_base[200] = "https://spelunkr.tv/broadcast/";
static char cache_dir[700], ca_path[700];
static GuideData* G;                 // the guide as this profile sees it (hidden channels left out)
static GuideData* Gall;              // latest guide snapshot, every channel (main thread)
static GuideUi gui;                  // the guide screen

static int64_t unix_ms(void) { struct timespec ts; timespec_get(&ts, TIME_UTC); return (int64_t)ts.tv_sec * 1000 + ts.tv_nsec / 1000000; }

// The channel list (for Up/Down, numbers and SPELUNK) comes from the guide worker's lineup.
static void sync_channels(void) {
    SDL_LockMutex(chan_lock);
    nchans = 0;
    for (int i = 0; i < G->nch && nchans < SPK_MAX_CHANNELS; i++) {
        Chan* d = &chans[nchans++];
        snprintf(d->id, sizeof(d->id), "%s", G->ch[i].id);
        snprintf(d->dial, sizeof(d->dial), "%s", G->ch[i].dial);
        snprintf(d->name, sizeof(d->name), "%s", G->ch[i].name);
        snprintf(d->color, sizeof(d->color), "%s", G->ch[i].color);
    }
    SDL_UnlockMutex(chan_lock);
}

// The current profile's view: G = Gall minus hidden channels (programmes stay where they are:
// each channel keeps its first/count into the same entries). Up/Down, the dial, Spelunk and the
// guide all read G, so a hidden channel is skipped everywhere.
static void tune(const char* id);
static int chan_index(const char* id);
static void apply_profile(void) {
    memcpy(G, Gall, sizeof(GuideData));
    const Profile* me = prof_me();
    int k = 0;
    for (int i = 0; i < Gall->nch; i++) if (prof_shows(me, Gall->ch[i].id)) G->ch[k++] = Gall->ch[i];
    G->nch = k;
    sync_channels();
    if (cfg.last[0] && Gall->nch && guide_find_channel(G, cfg.last) < 0) {   // watching a channel this profile hides
        char id[48] = "";
        SDL_LockMutex(chan_lock);
        if (nchans) snprintf(id, sizeof(id), "%s", chans[0].id);
        SDL_UnlockMutex(chan_lock);
        if (id[0]) { log_printf("profiles: %s is hidden here - moving to %s", cfg.last, id); tune(id); }
    }
}

static int chan_index(const char* id) {
    for (int i = 0; i < nchans; i++) if (!strcmp(chans[i].id, id)) return i;
    return -1;
}

// ---------------------------------------------------------------- app state

static SDL_Window* win;
static SDL_Renderer* ren;
static uint64_t osd_until;          // big "CH 05" + clock
static uint64_t banner_until;       // lower third
static uint64_t hints_until;
static uint64_t vol_until;
static uint32_t seen_program_seq;
static char digits[4];
static uint64_t digits_at;
static uint64_t tune_at;
#define SYNTH_KEY 0xC0DE             // windowID of a key event made from a controller button (already translated)
static bool pending_spelunk;        // start with a random channel once the lineup is in

// Touch on the TV views: a double tap zooms a frame or room into full screen and back;
// shown_view is what this frame drew (for taps on the set's knobs and buttons).
static bool zoomed;
static int shown_view;
static bool powered_off;             // the set's power button: like the sleep timer, until a tap or key
// The set's moving parts (views.h ViewState): the channel knob turns a notch a channel.
static float ch_turn;                 // radians (main keeps it in step with the channel)
static uint64_t spelunk_at;           // the set's Spelunk switch was used
static struct { int what, num; uint64_t at; } set_press;
// A knob being turned with a finger: which, its centre, the finger's last angle, what's left over.
static struct { int which; float cx, cy, last, acc; bool turned; } knob;
static uint64_t zoom_dirty_at;
// Zoom (3DS parity): this tape's picture zoomed in around its centre, 1.0 .. 2.0, remembered per tape.
static float cur_zoom = 1.0f;
static uint64_t zoom_osd_until;
static float rs_x, rs_y;                // the right stick (-1..1, 0 inside the dead zone)
static float book_lower;                // how far the TV-guide book is lowered (the right stick; 0 = held up)
// Mouse versions of the stick-only controls (PC): drag the chat panel's left edge to size it, drag the
// TV-guide book down to see the TV past it (a press that doesn't move is still a click on the book).
static struct { int what; float x0, y0, v0; bool moved; } mdrag;   // what: 0 none, 1 chat edge, 2 book
#define BOOK_LOWER_MAX 416.0f              // lowered all the way, the book covers about the bottom third
static float clampf_(float v, float lo, float hi) { return v < lo ? lo : v > hi ? hi : v; }
static float zoom_stick;              // the left stick held up / down while watching (-1..1)
// The finger on the touch screen (axis: 1 up/down, 2 sideways; long: a long press fired).
static struct { bool on, drag, longp, ctrl; int axis; float x0, y0, lx, ly, acc, accx; uint64_t t0; } tf;
static struct { uint64_t at; float x, y; } last_tap;   // for double taps

static uint64_t pend_tune_at, last_step_at;   // channel up/down held or tapped fast: tune once it settles
static uint64_t snow_until;                   // TV snow over the picture while the dial turns (3DS parity)
static struct { bool open, guide, gkeep; int row, cat; char title[120], ch[48]; double at; uint64_t asked; } wm;   // "What you're watching" (right stick): keep / favorite / hide
                                                    // (guide: the highlighted program / channel, no keep)
static void draw_watch_menu(void);

static void play_sfx(int id) {
    if (!cfg.sfx) return;
    int n; const int16_t* p = sfx_get(id, &n);
    if (p) dp_play_sfx(p, n, id == SFX_CLICK || id >= SFX_PAGE ? 1 : 0, id == SFX_CLICK ? 0.8f : id >= SFX_PAGE ? 0.55f : 1.4f);   // (the flip and its static, louder; paper, quiet)
}
static void click(void) { play_sfx(SFX_CLICK); }

static void tune(const char* id) {
    if (!id || !id[0]) return;
    if (strcmp(cfg.last, id)) { snprintf(cfg.prev, sizeof(cfg.prev), "%s", cfg.last); }
    snprintf(cfg.last, sizeof(cfg.last), "%s", id);
    config_save();
    pend_tune_at = 0;
    mine_watch(id, guide_now_ms());                   // my channels: the one you left keeps its place
    if (dp_paused()) dp_set_paused(false);            // (a new channel plays: pause was for the last one)
    dp_tune(id);
    uint64_t now = SDL_GetTicks64();
    play_sfx(SFX_FLIP);                                // the channel-flip sound, everywhere
    snow_until = now + 420;
    tune_at = now;
    osd_until = now + 4000;
    banner_until = now + 600000;      // stays up while tuning; trimmed once the picture is up
}

static void step_channel(int d) {
    SDL_LockMutex(chan_lock);
    int n = nchans, i = chan_index(cfg.last);
    char id[48] = "";
    if (n) { i = i < 0 ? 0 : (i + d + n) % n; snprintf(id, sizeof(id), "%s", chans[i].id); }
    SDL_UnlockMutex(chan_lock);
    if (!id[0] || !strcmp(id, cfg.last)) return;       // (only one channel to watch)
    uint64_t now = SDL_GetTicks64();
    bool quick = now - last_step_at < 600;
    last_step_at = now;
    if (!quick) { tune(id); return; }
    // Flipping through: show each channel's number and name at once, but only start
    // downloading where the viewer stops (each tune opens connections to archive.org).
    if (strcmp(cfg.last, id)) snprintf(cfg.prev, sizeof(cfg.prev), "%s", cfg.last);
    snprintf(cfg.last, sizeof(cfg.last), "%s", id);
    pend_tune_at = now + 450;
    play_sfx(SFX_SURF0 + (int)(now % SFX_SURF_N));     // the dial racing past stations
    snow_until = now + 260;
    tune_at = now;
    osd_until = now + 4000;
    banner_until = now + 600000;
}

// Last channel (B / Backspace): pressed again within 0.6 s, it only flips the number and
// name and tunes where you stop - like flipping with up/down (Switch log 2026-12-01: 50
// back-and-forth presses in a minute each opened archive.org connections).
static void last_channel(void) {
    if (!cfg.prev[0]) return;
    char id[64]; snprintf(id, sizeof(id), "%s", cfg.prev);
    uint64_t now = SDL_GetTicks64();
    bool quick = now - last_step_at < 600 || pend_tune_at;
    last_step_at = now;
    if (!quick) { tune(id); return; }
    snprintf(cfg.prev, sizeof(cfg.prev), "%s", cfg.last);
    snprintf(cfg.last, sizeof(cfg.last), "%s", id);
    pend_tune_at = now + 450;
    play_sfx(SFX_SURF0 + (int)(now % SFX_SURF_N));
    snow_until = now + 260;
    tune_at = now;
    osd_until = now + 4000;
    banner_until = now + 600000;
}

static void toast(const char* text, int ch, double t);
// What the TV is on: the room when one is chosen (and its files are there), else the set.
static int active_view(void) {
    int r = cfg.room[0] ? view_find_room(cfg.room) : -1;
    return r >= 0 ? r : cfg.frame;
}
// The next / previous room (V, or a sideways swipe): off (just the set), then each room,
// skipping rooms whose files don't load. The set stays as it was underneath.
static void cycle_room(int dir) {
    int n = view_count() - VIEW_ROOM0 + 1;                    // (0 = no room)
    int cur = cfg.room[0] ? view_find_room(cfg.room) : -1;
    int i = cur >= 0 ? cur - VIEW_ROOM0 + 1 : 0;
    for (int k = 0; k < n; k++) {
        i = (i + n + dir) % n;
        if (i == 0 || view_available(VIEW_ROOM0 + i - 1, ren)) break;
    }
    snprintf(cfg.room, sizeof(cfg.room), "%s", i ? view_room_id(VIEW_ROOM0 + i - 1) : "");
    zoomed = false; config_save();
    int v = active_view();
    char lt[96]; snprintf(lt, sizeof(lt), "%s", i ? view_name(v) : cfg.frame ? view_name(cfg.frame) : "Full screen");
    toast(lt, -1, 0);
    log_printf("view: %s", lt);
}
static void cycle_frame(int dir) {
    cfg.frame = (cfg.frame + VIEW_ROOM0 + dir) % VIEW_ROOM0;
    if (cfg.frame) view_prepare(cfg.frame);
    zoomed = false;
}

// ---------------------------------------------------------------- the picker (ZL / P)
// Every TV set in a row and every room under it, each a small picture with what's on playing
// in it: left / right pick one, up / down switch rows, A puts it on, B or ZL again closes.
static bool hit(const SDL_FRect* r, float x, float y);
static struct { bool open; int row, col[2], scroll[2]; uint64_t at; float glide_x, glide_y; } pk;
static SDL_FRect pk_hit[2][32]; static int pk_n[2];
#define PK_W 216
#define PK_H 122
#define PK_GAP 20
#define PK_COLS 5
static int pk_row_count(int row) { return row == 0 ? VIEW_ROOM0 : view_count() - VIEW_ROOM0 + 1; }   // rooms: "no room" first
static void pk_open(void) {
    pk.open = true; pk.at = SDL_GetTicks64();
    int r = cfg.room[0] ? view_find_room(cfg.room) : -1;
    pk.row = r >= 0 ? 1 : 0;
    pk.col[0] = cfg.frame; pk.col[1] = r >= 0 ? r - VIEW_ROOM0 + 1 : 0;
    for (int i = 0; i < 2; i++) { pk.scroll[i] = pk.col[i] - PK_COLS + 1; if (pk.scroll[i] < 0) pk.scroll[i] = 0; }
    for (int v = VIEW_F50; v <= VIEW_F90; v++) view_prepare(v);
    pk.glide_x = pk.glide_y = -1;
    click();
    log_printf("picker: opened");
}
static void pk_close(void) { pk.open = false; log_printf("picker: closed"); }   // (its pictures stay ready for next time)
static void pk_choose(void) {
    int i = pk.col[pk.row];
    if (pk.row == 0) {                                         // a set (or full screen): no room
        cfg.room[0] = 0; cfg.frame = i; if (cfg.frame) view_prepare(cfg.frame);
    } else if (i == 0) {
        cfg.room[0] = 0;
    } else {
        int v = VIEW_ROOM0 + i - 1;
        if (!view_available(v, ren)) { toast("That room's files are missing", -1, 0); return; }
        snprintf(cfg.room, sizeof(cfg.room), "%s", view_room_id(v));
    }
    zoomed = false; config_save(); click();
    int v = active_view();
    char lt[96]; snprintf(lt, sizeof(lt), "%s", v ? view_name(v) : "Full screen");
    toast(lt, -1, 0);
    log_printf("view: %s (picker)", lt);
    pk_close();
}
static void pk_move(int dx, int dy) {
    if (dy) { pk.row = !pk.row; }
    int n = pk_row_count(pk.row);
    pk.col[pk.row] = (pk.col[pk.row] + n + dx) % n;
    int* sc = &pk.scroll[pk.row];
    if (pk.col[pk.row] < *sc) *sc = pk.col[pk.row];
    if (pk.col[pk.row] >= *sc + PK_COLS) *sc = pk.col[pk.row] - PK_COLS + 1;
    play_sfx(SFX_CLICK);
}
static void pk_key(SDL_Keycode k) {
    switch (k) {
    case SDLK_LEFT: case SDLK_MINUS: pk_move(-1, 0); break;
    case SDLK_RIGHT: case SDLK_EQUALS: pk_move(+1, 0); break;
    case SDLK_UP: case SDLK_DOWN: case SDLK_PAGEUP: case SDLK_PAGEDOWN: pk_move(0, 1); break;
    case SDLK_RETURN: case SDLK_KP_ENTER: pk_choose(); break;
    case SDLK_ESCAPE: case SDLK_BACKSPACE: case SDLK_p: pk_close(); break;
    default: break;
    }
}
static void pk_click(float x, float y) {
    for (int r = 0; r < 2; r++) for (int i = 0; i < pk_n[r]; i++) if (hit(&pk_hit[r][i], x, y)) {
        pk.row = r; pk.col[r] = pk.scroll[r] + i; pk_choose(); return;
    }
    pk_close();                                                // (a tap outside: put it away)
}
static void pk_draw(uint64_t now) {
    if (!pk.open) return;
    float t = (now - pk.at) / 180.0f; if (t > 1) t = 1;
    float e = 1 - (1 - t) * (1 - t);
    ui_rect(0, 0, UI_W, UI_H, rgba(0x05060F, (uint8_t)(170 * e)));
    float pw = PK_COLS * PK_W + (PK_COLS - 1) * PK_GAP + 64, ph = 470;
    float px = (UI_W - pw) / 2, py = (UI_H - ph) / 2 + (1 - e) * 40;
    ui_round_rect(px + 6, py + 12, pw, ph, 24, rgba(0, (uint8_t)(110 * e)));
    ui_round_rect_grad(px, py, pw, ph, 24, rgba(C_INK, (uint8_t)(240 * e)), rgba(C_INDIGO, (uint8_t)(235 * e)));
    ui_round_outline(px, py, pw, ph, 24, 1, rgba(0xFFFFFF, (uint8_t)(28 * e)));
    uint8_t A = (uint8_t)(255 * e);
    ui_text(FONT_UI_BOLD, 22, px + 32, py + 20, rgba(C_TEXT, A), ALIGN_LEFT, "TVs & rooms");
    char hint[96]; snprintf(hint, sizeof(hint), "%s choose   %s close", in_nav_label(2), in_nav_label(3));
    ui_text(FONT_UI, 15, px + pw - 32, py + 26, rgba(C_DIM, A), ALIGN_RIGHT, hint);
    int fw, fh; float asp = 16.0f / 9;
    SDL_Texture* pic = dp_has_video() ? dp_frame(&fw, &fh, &asp) : NULL;
    int cur_room = cfg.room[0] ? view_find_room(cfg.room) : -1;
    for (int r = 0; r < 2; r++) {
        float ry = py + 70 + r * 196;
        ui_text(FONT_UI_BOLD, 14, px + 32, ry, rgba(C_GOLD, A), ALIGN_LEFT, r ? "ROOMS" : "TV SETS");
        int n = pk_row_count(r); pk_n[r] = 0;
        if (pk.scroll[r] > 0) ui_text(FONT_UI_BOLD, 26, px + 12, ry + 70, rgba(C_TEXT, A), ALIGN_CENTER, "\xE2\x80\xB9");
        if (pk.scroll[r] + PK_COLS < n) ui_text(FONT_UI_BOLD, 26, px + pw - 12, ry + 70, rgba(C_TEXT, A), ALIGN_CENTER, "\xE2\x80\xBA");
        for (int k = 0; k < PK_COLS && pk.scroll[r] + k < n; k++) {
            int i = pk.scroll[r] + k;
            int v = r == 0 ? i : (i ? VIEW_ROOM0 + i - 1 : -1);
            SDL_FRect d = { px + 32 + k * (PK_W + PK_GAP), ry + 24, PK_W, PK_H };
            pk_hit[r][k] = d; pk_n[r] = k + 1;
            bool sel = pk.row == r && pk.col[r] == i;
            bool on = r == 0 ? (cur_room < 0 && cfg.frame == i) : (i == 0 ? cur_room < 0 : cur_room == v);
            ui_round_rect(d.x - 3, d.y - 3, d.w + 6, d.h + 6, 10, rgba(0x000000, (uint8_t)(120 * e)));
            if (v < 0) {                                   // no room: the set (or the picture) as it is
                ui_rect(d.x, d.y, d.w, d.h, rgba(0x101426, A));
                if (!view_thumb(cfg.frame, ren, pic, asp, d)) ui_rect(d.x, d.y, d.w, d.h, rgba(0x101426, A));
                ui_rect(d.x, d.y, d.w, d.h, rgba(0x05060F, (uint8_t)(110 * e)));
            } else if (!view_thumb(v, ren, pic, asp, d)) {
                ui_rect(d.x, d.y, d.w, d.h, rgba(0x101426, A));
                ui_text(FONT_UI, 14, d.x + d.w / 2, d.y + d.h / 2 - 8, rgba(C_DIM, A), ALIGN_CENTER, "loading...");
            }
            if (!sel) ui_rect(d.x, d.y, d.w, d.h, rgba(0x05060F, (uint8_t)(70 * e)));
            const char* nm = r == 0 ? (i ? view_name(i) : "Full screen") : (i ? view_name(v) : "No room");
            ui_text_fit(sel ? FONT_UI_BOLD : FONT_UI, 15, d.x + d.w / 2, d.y + d.h + 10, rgba(sel ? 0xFFFFFF : C_TEXT, A), ALIGN_CENTER, d.w, nm);
            if (on) {
                ui_round_rect(d.x + 8, d.y + 8, 40, 20, 10, rgba(C_RED, A));
                ui_text(FONT_UI_BOLD, 12, d.x + 28, d.y + 11, rgba(0xFFFFFF, A), ALIGN_CENTER, "ON");
            }
            if (sel) {                                     // a highlight that glides to the pick
                if (pk.glide_x < 0) { pk.glide_x = d.x; pk.glide_y = d.y; }
                pk.glide_x += (d.x - pk.glide_x) * 0.35f; pk.glide_y += (d.y - pk.glide_y) * 0.35f;
                ui_round_outline(pk.glide_x - 5, pk.glide_y - 5, d.w + 10, d.h + 10, 12, 3, rgba(C_GOLD, A));
            }
        }
    }
}

// A sideways swipe: in a room, the next room; otherwise the next TV set (full screen counts as one).
static void swipe_view(int dir) {
    if (cfg.room[0] && view_find_room(cfg.room) >= 0) {
        int r0 = view_find_room(cfg.room);
        cycle_room(dir);
        if (!cfg.room[0]) {                                   // (cycle_room wraps through "no room": skip it)
            if (r0 >= 0) cycle_room(dir);
        }
        return;
    }
    cycle_frame(dir);
    config_save();
    toast(cfg.frame ? view_name(cfg.frame) : "Full screen", -1, 0);
    log_printf("view: %s", cfg.frame ? view_name(cfg.frame) : "Full screen");
}

// A channel's badge: its number, or "MY" for one of your own (they have names, not numbers).
static const char* dtag(const char* dial) { return dial && dial[0] ? dial : "MY"; }
// "CH 05 Name", or just the name for one of your own.
static const char* chlabel(const char* dial, const char* name) {
    static char b[4][120]; static int k;
    char* o = b[k++ % 4];
    if (dial && dial[0]) snprintf(o, 120, "CH %s %s", dial, name); else snprintf(o, 120, "%s", name);
    return o;
}

static void tune_dial(const char* dial) {
    char id[48] = "";
    SDL_LockMutex(chan_lock);
    for (int i = 0; i < nchans; i++) if (chans[i].dial[0] && atoi(chans[i].dial) == atoi(dial)) snprintf(id, sizeof(id), "%s", chans[i].id);
    SDL_UnlockMutex(chan_lock);
    if (id[0]) tune(id);
}

static void spelunk(void) {          // a random channel (not this one)
    SDL_LockMutex(chan_lock);
    int n = nchans, cur = chan_index(cfg.last);
    char id[48] = "";
    if (n > 1) { int i; do i = rand() % n; while (i == cur); snprintf(id, sizeof(id), "%s", chans[i].id); }
    SDL_UnlockMutex(chan_lock);
    if (id[0]) tune(id);
}

static Chan cur_chan(void) {
    Chan c; memset(&c, 0, sizeof(c));
    SDL_LockMutex(chan_lock);
    int i = chan_index(cfg.last);
    if (i >= 0) c = chans[i];
    SDL_UnlockMutex(chan_lock);
    const DpProgram* p = dp_program();
    if (p && !strcmp(p->p.info.channel.id, cfg.last)) {         // the tuner's own copy is the freshest
        snprintf(c.id, sizeof(c.id), "%s", p->p.info.channel.id);
        snprintf(c.dial, sizeof(c.dial), "%s", p->p.info.channel.dial);
        snprintf(c.name, sizeof(c.name), "%s", p->p.info.channel.name);
        snprintf(c.color, sizeof(c.color), "%s", p->p.info.channel.color);
    }
    if (strlen(c.dial) == 1) { c.dial[2] = 0; c.dial[1] = c.dial[0]; c.dial[0] = '0'; }   // "05": VCR style
    return c;
}

static bool is_break(const DpProgram* p) {
    return p && strcmp(p->p.info.type, "video") && strcmp(p->p.info.type, "ad");
}

// ---------------------------------------------------------------- live
// Like the website, every channel plays live. If playback falls behind (a long pause, or
// the network stalled and we rebuffered), the LIVE badge turns into "BEHIND" and a click
// on it (or L) catches back up.
#define BEHIND_MS 3000
static SDL_FRect live_hit[2];        // where the badge / chip were drawn (for clicks)

static double behind_ms(void) {
    if (!dp_program()) return 0;
    DpState st = dp_state();
    if (st != DP_PLAYING && st != DP_BUFFERING) return 0;
    if (dp_tune_elapsed_ms() < 8000) return 0;       // still settling in after a tune
    double lag = dp_live_lag_ms();
    return lag > BEHIND_MS ? lag : 0;
}

static void fmt_lag(char* out, size_t n, double ms) {
    int s = (int)(ms / 1000 + 0.5);
    if (s < 60) snprintf(out, n, "%d s", s);
    else if (s < 3600) snprintf(out, n, "%d:%02d", s / 60, s % 60);
    else snprintf(out, n, "%d:%02d:%02d", s / 3600, s / 60 % 60, s % 60);
}

static void go_live(void) {
    uint64_t now = SDL_GetTicks64();
    if (dp_state() == DP_PLAYING && dp_live_lag_ms() < 1500) { if (banner_until < now + 4000) banner_until = now + 4000; return; }   // already live
    if (!dp_sync_live()) { char id_[64]; snprintf(id_, sizeof(id_), "%s", cfg.last); tune(id_); }
    if (banner_until < now + 4000) banner_until = now + 4000;
}

// ---------------------------------------------------------------- favorites (toast + heads-up)
static char toast_text[200];
static uint64_t toast_until;
static int toast_ch = -1;              // a favorite starting on this channel: the guide opens there
static double toast_t;

static void toast(const char* t, int ch, double at) {
    snprintf(toast_text, sizeof(toast_text), "%s", t);
    toast_until = SDL_GetTicks64() + (ch >= 0 ? 15000 : 4000);
    toast_ch = ch; toast_t = at;
}

// ---------------------------------------------------------------- bulletins (the 3DS's crawl)
// News that scrolls across the bottom of the TV one at a time, right to left, behind a red
// BULLETIN tag: a new channel, a favorite on now, no signal / signal restored, a slow tape,
// low battery, an update. A message already queued (or on screen) isn't queued twice.
static bool on_tv_layer;             // (below: drawing onto a set's / room's screen)
#define CRAWL_N 8
#define CRAWL_PX_S 170.0f                    // scroll speed
static struct {
    char q[CRAWL_N][240]; int n;
    char cur[240]; float x, w; bool on, placed;
    uint64_t last;
    int fav_ch; double fav_t;              // the current one is a favorite: the guide button opens it
    int q_ch[CRAWL_N]; double q_t[CRAWL_N];
} crawl = { .fav_ch = -1 };
static SDL_FRect crawl_hit;

static void crawl_post_ch(const char* t, int ch, double at) {
    if (crawl.on && !strcmp(crawl.cur, t)) return;
    for (int i = 0; i < crawl.n; i++) if (!strcmp(crawl.q[i], t)) return;
    if (crawl.n == CRAWL_N) { memmove(crawl.q, crawl.q + 1, sizeof(crawl.q[0]) * (CRAWL_N - 1)); memmove(crawl.q_ch, crawl.q_ch + 1, sizeof(int) * (CRAWL_N - 1)); memmove(crawl.q_t, crawl.q_t + 1, sizeof(double) * (CRAWL_N - 1)); crawl.n--; }
    snprintf(crawl.q[crawl.n], sizeof(crawl.q[0]), "%s", t);
    crawl.q_ch[crawl.n] = ch; crawl.q_t[crawl.n] = at;
    crawl.n++;
    log_printf("bulletin: %s", t);
}
static void crawl_post(const char* t) { crawl_post_ch(t, -1, 0); }

// Moves the crawl along (paused while `hold`: the banner is up, a menu is open...).
static void crawl_tick(uint64_t now, bool hold) {
    float dt = crawl.last ? (now - crawl.last) / 1000.0f : 0; crawl.last = now;
    if (dt > 0.1f) dt = 0.1f;
    if (hold) return;
    if (crawl.on && crawl.placed) {
        crawl.x -= CRAWL_PX_S * dt;
        if (crawl.x + crawl.w < 0) { crawl.on = false; crawl.fav_ch = -1; }
    }
    if (!crawl.on && crawl.n) {
        snprintf(crawl.cur, sizeof(crawl.cur), "%s", crawl.q[0]);
        crawl.fav_ch = crawl.q_ch[0]; crawl.fav_t = crawl.q_t[0];
        memmove(crawl.q, crawl.q + 1, sizeof(crawl.q[0]) * (CRAWL_N - 1));
        memmove(crawl.q_ch, crawl.q_ch + 1, sizeof(int) * (CRAWL_N - 1));
        memmove(crawl.q_t, crawl.q_t + 1, sizeof(double) * (CRAWL_N - 1));
        crawl.n--;
        crawl.w = ui_text_width(FONT_UI_BOLD, 27, crawl.cur);
        crawl.placed = false;                            // (placed at the right edge when first drawn)
        crawl.on = true;
    }
}
static bool crawl_showing(void) { return crawl.on; }
static bool fav_heads_up(void) { return crawl.on && crawl.fav_ch >= 0; }   // a favorite's bulletin is crossing
static float crawl_y_at = UI_H - 126.0f;     // just above the controls bar; above the banner while it's up
#define CRAWL_Y crawl_y_at
#define CRAWL_H 52.0f
static void draw_crawl(float right) {
    crawl_hit.w = 0;
    if (!crawl.on) return;
    const float TAG = 176;                               // (edge to edge: Switch 12-11, it looked thin)
    float x0 = 0, w = right, y = CRAWL_Y;
    if (!crawl.placed) { crawl.x = w - TAG; crawl.placed = true; }   // starts just off the band's right edge
    ui_rect(x0, y, w, CRAWL_H, rgba(C_INK, 235));
    ui_rect(x0, y, w, 3, rgba(C_RED, 255));
    ui_rect(x0, y + CRAWL_H - 2, w, 2, rgba(0xFFFFFF, 30));
    ui_rect(x0, y, TAG, CRAWL_H, rgba(C_RED, 255));
    ui_text(FONT_MONO, 24, x0 + TAG / 2, y + 13, rgba(0xFFFFFF, 255), ALIGN_CENTER, "BULLETIN");
    ui_clip(x0 + TAG + 4, y, w - TAG - 4, CRAWL_H);
    ui_text(FONT_UI_BOLD, 27, x0 + TAG + 16 + crawl.x, y + 10, rgba(0xFFFFFF, 255), ALIGN_LEFT, crawl.cur);
    ui_unclip();
    if (!on_tv_layer) crawl_hit = (SDL_FRect){ x0, y, w, CRAWL_H };
}

static void toggle_favorite(const char* title) {
    if (!title || !title[0]) { toast("Nothing to star right now", -1, 0); return; }
    char show[120]; fav_show_of(title, show, sizeof(show));
    bool on = fav_toggle(title);
    char t[200];
    snprintf(t, sizeof(t), on ? "\xE2\x98\x85 %s added to favorites" : "%s removed from favorites", show);
    toast(t, -1, 0);
    log_printf("favorites: %s %s", on ? "added" : "removed", show);
}

// Once a minute (and when the guide first arrives): did a favorite just start somewhere else?
static void check_favorite_starts(void) {
    static uint64_t next_check;
    static double seen[32]; static int nseen;
    static bool first = true;
    uint64_t t = SDL_GetTicks64();
    if (t < next_check || !G->nch || !fav_count()) return;
    next_check = t + 30000;
    double now = guide_now_ms();
    for (int c = 0; c < G->nch; c++) {
        if (!strcmp(G->ch[c].id, cfg.last)) continue;
        const GuideEntry* e = guide_entry_at(G, c, now);
        if (!e || !fav_is(e->title)) continue;
        if (!first && now - e->start_ms > 3 * 60000) continue;      // only ones that just began (or on at launch)
        bool dup = false;
        for (int i = 0; i < nseen; i++) if (seen[i] == e->start_ms + c) dup = true;
        if (dup) continue;
        seen[nseen++ % 32] = e->start_ms + c; if (nseen > 32) nseen = 32;
        char d[8]; snprintf(d, sizeof(d), "%s", G->ch[c].dial);
        char msg[200];
        snprintf(msg, sizeof(msg), "FAVORITE ON NOW: \xE2\x98\x85 %s on CH %s %s  \xC2\xB7  %s to see it", e->title, d, G->ch[c].name, in_label(A_GUIDE));
        crawl_post_ch(msg, c, e->start_ms + 1);
        log_printf("favorites: %s on %s", e->title, G->ch[c].id);
        break;
    }
    first = false;
}

static void fav_open_in_guide(int ch, double t) {
    gui_focus(&gui, G, ch, t, guide_now_ms());
    guide_refresh();
}

static bool hit(const SDL_FRect* r, float x, float y) { return r->w > 0 && x >= r->x && x < r->x + r->w && y >= r->y && y < r->y + r->h; }

// ---------------------------------------------------------------- drawing

// A phosphor mask darkens the picture by about a fifth (like the real thing); a second, added
// pass of the same frame brings it back up so the CRT looks don't just look dim.
static int pic_era = -1;              // OSD_* of the set or room being drawn, -1 = none (period looks below)
static bool book_shown;               // this frame drew the TV-guide book (input goes to it)
static void draw_book(uint64_t now);
static void book_prewarm(uint64_t now);
// The CRT look for what's being drawn: full screen, your Look. On a set or in a room it's the
// period's own (Period color on: each era its own tube, gently) or a plain picture (off) - Switch
// 956d365: your Look on every set made them all one color, and the switch seemed to do nothing.
static int pic_look(float* strength) {
    static const struct { int style; float s; } ERA[4] = {
        [OSD_50S] = { CRT_SCANLINES, 0.30f },          // round-cornered black and white: soft lines
        [OSD_70S] = { CRT_SLOT, 0.26f },               // a consumer slot mask, warm
        [OSD_VCR] = { CRT_SHADOW, 0.20f },             // 80s shadow mask, faint
        [OSD_90S] = { CRT_TRINITRON, 0.16f },          // 90s aperture grille: nearly clean
    };
    if (pic_era < 0) { *strength = 1.0f; return cfg.crt; }
    if (!cfg.era_color || pic_era > OSD_90S) { *strength = 0; return CRT_OFF; }
    *strength = ERA[pic_era].s;
    return ERA[pic_era].style;
}
static void copy_video(SDL_Texture* t, const SDL_FRect* d) {
    SDL_RenderCopyF(ren, t, NULL, d);
    float ls; int look = pic_look(&ls);
    if (!ui_crt_masked(look) || ls <= 0) return;
    SDL_BlendMode bm; SDL_GetTextureBlendMode(t, &bm);
    SDL_SetTextureBlendMode(t, SDL_BLENDMODE_ADD);
    SDL_SetTextureAlphaMod(t, (uint8_t)(70 * (ls < 1 ? ls * 1.6f : 1)));
    SDL_RenderCopyF(ren, t, NULL, d);
    SDL_SetTextureAlphaMod(t, 255);
    SDL_SetTextureBlendMode(t, bm);
}

// The picture, as big as fits in `area` (letterboxed), zoomed in around its centre if this tape
// is zoomed; nothing spills out of the area.
// Period looks: how a picture looked on each TV of its time (cfg.era_color). 1950s: black
// and white with a cool phosphor; 1970s: warm and a little faded; 1980s: slightly cool; 1990s: clean.
static bool pic_cover;                // fill the area (crop the sides) instead of fitting inside it
typedef struct { float mono; uint8_t r, g, b; uint32_t wash; uint8_t wash_a; } EraLook;
static const EraLook* era_look(int era) {
    // Each set its own picture, gently (Switch de2172a: only the 50s one showed - the rest were
    // too faint to see; now that the sets draw an RGB picture the tints come through as meant).
    static const EraLook L50 = { 0.85f, 236, 242, 255, 0xBFD4FF, 8 },     // black and white, a cool phosphor
                         L70 = { 0.22f, 255, 232, 196, 0xFF9A40, 16 },    // warm, faded, a little brown
                         L80 = { 0.08f, 228, 240, 255, 0x2040FF, 10 },    // cool and bright, a blue cast
                         L90 = { 0.00f, 255, 250, 244, 0xFFE0C0, 5 };     // nearly clean, a touch warm-white
    if (!cfg.era_color || era < 0) return NULL;
    return era == OSD_50S ? &L50 : era == OSD_70S ? &L70 : era == OSD_VCR ? &L80 : &L90;
}

static void draw_picture_in(const SDL_FRect* area) {
    int w, h; float aspect;
    SDL_Texture* t = dp_frame(&w, &h, &aspect);
    if (!t) return;
    float dw = area->w, dh = area->w / aspect;
    if (pic_cover ? dh < area->h : dh > area->h) { dh = area->h; dw = area->h * aspect; }
    dw *= cur_zoom; dh *= cur_zoom;
    SDL_FRect d = { area->x + (area->w - dw) / 2, area->y + (area->h - dh) / 2, dw, dh };
    bool clip = cur_zoom > 1.001f || area->w < UI_W || area->h < UI_H;
    clip = clip || pic_cover;
    if (clip) ui_clip(area->x, area->y, area->w, area->h);
    const EraLook* L = era_look(pic_era);
    dp_want_mono(L && L->mono > 0.01f);
    if (L) SDL_SetTextureColorMod(t, L->r, L->g, L->b);
    copy_video(t, &d);
    if (L) {
        SDL_SetTextureColorMod(t, 255, 255, 255);
        SDL_Texture* m = L->mono > 0.01f ? dp_frame_mono() : NULL;
        if (m) {
            SDL_SetTextureColorMod(m, L->r, L->g, L->b);
            SDL_SetTextureAlphaMod(m, (uint8_t)(L->mono * 255));
            SDL_RenderCopyF(ren, m, NULL, &d);
        }
        if (L->wash_a) ui_rect(d.x, d.y, d.w, d.h, rgba(L->wash, L->wash_a));
    }
    if (clip) ui_unclip();
}
static void draw_picture(void) { SDL_FRect all = { 0, 0, UI_W, UI_H }; draw_picture_in(&all); }

static void draw_tuning(void) {
    ui_snow(0, 0, UI_W, UI_H, 255);
    ui_rect(0, 0, UI_W, UI_H, rgba(C_INDIGO, 70));
    ui_text_shadow(FONT_VCR, 150, UI_W / 2, 200, rgba(0xFFFFFF, 120), ALIGN_CENTER, "SPELUNKR");
    ui_text(FONT_UI, 18, UI_W / 2, 356, rgba(C_TEXT, 200), ALIGN_CENTER, "for " PLATFORM_NAME " \xC2\xB7 unofficial \xC2\xB7 watch at spelunkr.tv");
    static const char* DOTS[6] = { "", ".", "..", "...", "..", "." };
    int k = (int)(SDL_GetTicks64() / 300 % 6);
    float x0 = UI_W / 2 - ui_text_width(FONT_VCR, 72, "Tuning...") / 2;
    char t[16]; snprintf(t, sizeof(t), "Tuning%s", DOTS[k]);
    ui_text_glow(FONT_VCR, 72, x0, 420, rgba(0xEAFFEA, 255), rgba(0x205030, 120), ALIGN_LEFT, t);
}

static void draw_break(const DpProgram* p, Chan* c) {
    Rgba col = ui_parse_color(c->color, C_ROW);
    ui_grad_v(0, 0, UI_W, UI_H, col, rgba((uint32_t)(col.r * 0.35f) << 16 | (uint32_t)(col.g * 0.35f) << 8 | (uint32_t)(col.b * 0.35f), 255));
    const TunerProgram* tp = &p->p;
    double in_break = tp->info.offset * 1000.0 + ((double)dp_clock_ms() - tp->pts_ms);
    const char* text = NULL;
    for (int i = 0; i < tp->info.ncards; i++)
        if (in_break >= tp->info.cards[i].start && in_break < tp->info.cards[i].end) text = tp->info.cards[i].text;
    if (!text && tp->info.ncards == 0) text = c->name[0] ? c->name : "SPELUNKR";
    if (text) {
        char t[260]; snprintf(t, sizeof(t), "%s", text);
        float h = ui_text_block(FONT_VCR, 76, UI_W / 2, 0, 1000, rgba(0, 0), t);   // measure
        ui_text_block(FONT_VCR, 76, UI_W / 2, (UI_H - h) / 2 - 20, 1000, rgba(0xFFFFFF, 255), t);
    }
    char dial[80]; if (c->dial[0]) snprintf(dial, sizeof(dial), "CH %s", c->dial); else snprintf(dial, sizeof(dial), "%s", c->name);
    ui_text_shadow(FONT_VCR, 40, UI_W - 60, 50, rgba(0xFFFFFF, 200), ALIGN_RIGHT, dial);
}

static void draw_sound_only(void) {
    static const uint32_t BARS[7] = { 0xC0C0C0, 0xC0C000, 0x00C0C0, 0x00C000, 0xC000C0, 0xC00000, 0x0000C0 };
    for (int i = 0; i < 7; i++) ui_rect(i * UI_W / 7.0f, 0, UI_W / 7.0f + 1, UI_H * 0.68f, rgba(BARS[i], 255));
    ui_rect(0, UI_H * 0.68f, UI_W, UI_H * 0.32f, rgba(0x101018, 255));
    ui_round_rect(UI_W / 2 - 220, 230, 440, 110, 16, rgba(C_INK, 235));
    ui_text_glow(FONT_VCR, 64, UI_W / 2, 238, rgba(0xEAFFEA, 255), rgba(0x205030, 120), ALIGN_CENTER, "SOUND ONLY");
    ui_text(FONT_UI, 17, UI_W / 2, 306, rgba(C_DIM, 255), ALIGN_CENTER, "This tape has no picture right now - the show goes on.");
}

static void fmt_clock(char* out, size_t n, double unix_ms_v, bool ampm) {
    time_t t = (time_t)(unix_ms_v / 1000);
    struct tm lt;
#ifdef _WIN32
    localtime_s(&lt, &t);
#else
    localtime_r(&t, &lt);
#endif
    if (cfg.clock24) { snprintf(out, n, "%02d:%02d", lt.tm_hour, lt.tm_min); return; }
    int h = lt.tm_hour % 12; if (!h) h = 12;
    if (ampm) snprintf(out, n, "%d:%02d %s", h, lt.tm_min, lt.tm_hour < 12 ? "AM" : "PM");
    else snprintf(out, n, "%d:%02d", h, lt.tm_min);
}

// Splits a channel name in two at the space nearest its middle (one word: all on line 1).
static void name_two_lines(const char* s, char* a, char* b, size_t n) {
    size_t len = strlen(s), mid = len / 2, best = 0;
    for (size_t i = 1; i + 1 < len; i++)
        if (s[i] == ' ' && (!best || (i > mid ? i - mid : mid - i) < (best > mid ? best - mid : mid - best))) best = i;
    if (!best) { snprintf(a, n, "%s", s); b[0] = 0; return; }
    snprintf(a, n, "%.*s", (int)best, s);
    snprintf(b, n, "%s", s + best + 1);
}

static void draw_lower_third(const DpProgram* p, Chan* c, float alpha) {
    if (alpha <= 0) return;
    uint8_t A = (uint8_t)(alpha * 255);
    float x = 56, y = UI_H - 92 - 118, w = UI_W - 112, h = 118;
    ui_round_rect(x + 4, y + 10, w, h, 18, rgba(0, (uint8_t)(A * 0.35f)));              // soft shadow
    ui_round_rect_grad(x, y, w, h, 18, rgba(C_INK, (uint8_t)(A * 0.90f)), rgba(C_INDIGO, (uint8_t)(A * 0.86f)));
    ui_round_outline(x, y, w, h, 18, 1, rgba(0xFFFFFF, (uint8_t)(A * 0.10f)));
    // channel tab
    Rgba col = ui_parse_color(c->color, C_ROW); col.a = A;
    Rgba col2 = col; col2.r = (uint8_t)(col.r * 0.6f); col2.g = (uint8_t)(col.g * 0.6f); col2.b = (uint8_t)(col.b * 0.6f);
    const float TW = 176;                                  // channel tab: number + name
    ui_round_rect_grad(x, y, TW, h, 18, col, col2);
    ui_rect(x + TW - 18, y, 18, h, col2);
    if (ui_season_channel(c->id)) ui_season_fx(x, y, TW, h, A);   // (Holiday Spirit: snow, like spelunkr.tv's guide)
    if (ui_text_width(FONT_UI_BOLD, 19, c->name) <= TW - 16) {
        ui_text_shadow(FONT_VCR, 64, x + TW / 2, y + 8, rgba(0xFFFFFF, A), ALIGN_CENTER, c->dial[0] ? c->dial : "MY");
        ui_text_fit(FONT_UI_BOLD, 19, x + TW / 2, y + 78, rgba(0xFFFFFF, A), ALIGN_CENTER, TW - 16, c->name);
    } else {                                               // a long name: two lines, split at the space nearest the middle
        char l1[64], l2[64];
        name_two_lines(c->name, l1, l2, sizeof(l1));
        ui_text_shadow(FONT_VCR, 54, x + TW / 2, y + 4, rgba(0xFFFFFF, A), ALIGN_CENTER, c->dial[0] ? c->dial : "MY");
        ui_text_fit(FONT_UI_BOLD, 17, x + TW / 2, y + 62, rgba(0xFFFFFF, A), ALIGN_CENTER, TW - 14, l1);
        ui_text_fit(FONT_UI_BOLD, 17, x + TW / 2, y + 84, rgba(0xFFFFFF, A), ALIGN_CENTER, TW - 14, l2);
    }
    float bx = x + TW + 26;
    const TunerProgram* tp = p ? &p->p : NULL;
    bool tuning = dp_state() != DP_PLAYING && !dp_has_video();
    const char* tag = tuning ? "TUNING IN" : (tp && is_break(p) ? "STATION BREAK" : "NOW PLAYING");
    float tw = ui_text(FONT_UI_BOLD, 13, bx, y + 18, rgba(C_GOLD, A), ALIGN_LEFT, tag);
    live_hit[0].w = 0;
    if (!tuning) {
        float lx = bx + tw + 10;
        double lag = behind_ms();
        if (lag > 0 || dp_paused()) {                      // behind live: a "go live" button
            char lt[64], lg[24]; fmt_lag(lg, sizeof(lg), dp_live_lag_ms());
            snprintf(lt, sizeof(lt), "%s BEHIND \xC2\xB7 GO LIVE \xE2\x80\xBA", lg);
            float bw = ui_text_width(FONT_MONO, 13, lt) + 16;
            ui_round_rect(lx, y + 17, bw, 18, 5, rgba(0x55607A, A));
            ui_round_outline(lx, y + 17, bw, 18, 5, 1, rgba(C_RED, A));
            ui_text(FONT_MONO, 13, lx + bw / 2, y + 18, rgba(0xFFFFFF, A), ALIGN_CENTER, lt);
            live_hit[0] = (SDL_FRect){ lx - 4, y + 10, bw + 8, 32 };
        } else {
            ui_round_rect(lx, y + 17, 42, 18, 5, rgba(C_RED, A));
            ui_text(FONT_MONO, 13, lx + 21, y + 18, rgba(0xFFFFFF, A), ALIGN_CENTER, "LIVE");
        }
    }
    float next_x = x + w - 310;
    const char* title = tp ? tp->info.title : (dp_message()[0] ? dp_message() : "Tuning...");
    bool fav = tp && !is_break(p) && fav_is(tp->info.title);
    float sx = 0;
    if (fav) { ui_text(FONT_UI_BOLD, 30, bx, y + 38, rgba(C_GOLD, A), ALIGN_LEFT, "\xE2\x98\x85"); sx = 36; }
    float t_w = sx + ui_text_fit(FONT_UI_BOLD, 32, bx + sx, y + 38, rgba(C_TEXT, A), ALIGN_LEFT, next_x - bx - 90 - sx, title);
    if (tp && tp->info.year[0]) ui_text(FONT_UI, 22, bx + t_w + 10, y + 46, rgba(C_DIM, A), ALIGN_LEFT, tp->info.year);
    if (tp && tp->info.end_ms > tp->info.start_ms) {
        double now = dp_sched_now_ms();
        double f = (now - tp->info.start_ms) / (tp->info.end_ms - tp->info.start_ms);
        if (f < 0) f = 0; if (f > 1) f = 1;
        float px0 = bx, pw = next_x - 30 - bx;
        ui_round_rect(px0, y + h - 24, pw, 5, 2.5f, rgba(0xFFFFFF, (uint8_t)(A * 0.14f)));
        ui_round_rect(px0, y + h - 24, (float)(pw * f), 5, 2.5f, rgba(C_GOLD, A));
        char a[24], b[24], line[96];
        fmt_clock(a, sizeof(a), tp->info.start_ms, false);
        fmt_clock(b, sizeof(b), tp->info.end_ms, false);
        int left = (int)((tp->info.end_ms - now) / 60000 + 0.5);
        if (left < 1) snprintf(line, sizeof(line), "%s \xE2\x80\x93 %s \xC2\xB7 ending", a, b);
        else snprintf(line, sizeof(line), "%s \xE2\x80\x93 %s \xC2\xB7 %d min left", a, b, left);
        ui_text(FONT_UI, 13, px0 + pw, y + h - 46, rgba(C_DIM, A), ALIGN_RIGHT, line);
    }
    // up next
    ui_rect(next_x - 2, y + 18, 1, h - 36, rgba(0xFFFFFF, (uint8_t)(A * 0.12f)));
    // Up next: the guide's next programme on this channel (it skips station breaks), else the tuner's.
    int gi = guide_find_channel(G, c->id);
    double gnow = guide_now_ms();
    const GuideEntry* ge = gi >= 0 ? guide_entry_at(G, gi, gnow) : NULL;
    const GuideEntry* gn = gi >= 0 ? guide_next_after(G, gi, ge ? ge->start_ms : gnow) : NULL;
    if (gn) {
        char when[40], hm[16];
        fmt_clock(hm, sizeof(hm), gn->start_ms, false);
        snprintf(when, sizeof(when), "UP NEXT \xC2\xB7 %s", hm);
        ui_text(FONT_UI_BOLD, 12, next_x + 20, y + 20, rgba(C_DIM, A), ALIGN_LEFT, when);
        ui_text_fit(FONT_UI_BOLD, 18, next_x + 20, y + 42, rgba(C_TEXT, A), ALIGN_LEFT, 270, gn->title);
        const GuideEntry* later = guide_next_after(G, gi, gn->start_ms);
        if (later) {
            char lt[200]; snprintf(lt, sizeof(lt), "Later: %s", later->title);
            ui_text_fit(FONT_UI, 14, next_x + 20, y + 68, rgba(C_DIM, A), ALIGN_LEFT, 270, lt);
        }
    } else if (tp && tp->info.next_title[0]) {
        char when[40] = "UP NEXT", hm[16];
        if (tp->info.end_ms > 0) { fmt_clock(hm, sizeof(hm), tp->info.end_ms, false); snprintf(when, sizeof(when), "UP NEXT \xC2\xB7 %s", hm); }
        ui_text(FONT_UI_BOLD, 12, next_x + 20, y + 20, rgba(C_DIM, A), ALIGN_LEFT, when);
        char nt[220]; snprintf(nt, sizeof(nt), "%s", tp->info.next_title);
        ui_text_fit(FONT_UI_BOLD, 18, next_x + 20, y + 42, rgba(C_TEXT, A), ALIGN_LEFT, 270, nt);
    } else {
        ui_text(FONT_UI_BOLD, 12, next_x + 20, y + 20, rgba(C_DIM, A), ALIGN_LEFT, "ON SPELUNKR");
        ui_text_fit(FONT_UI, 16, next_x + 20, y + 42, rgba(C_TEXT, A), ALIGN_LEFT, 270, "Free TV from the Internet Archive");
    }
}

static struct { SDL_FRect r; SDL_Keycode k; } hint_hit[12];   // the controls bar is tappable / clickable
static int nhint_hit;

static void draw_hints(float alpha) {
    nhint_hit = 0;
    if (alpha <= 0 || !cfg.hints) return;
    uint8_t A = (uint8_t)(alpha * 255);
    ui_grad_v(0, UI_H - 70, UI_W, 70, rgba(0, 0), rgba(0, (uint8_t)(A * 0.7f)));
    struct { const char* key; const char* what; SDL_Keycode k; } H[12];
    int nh = 0;
    char chl[24];
    snprintf(chl, sizeof(chl), "%s%s", in_label(A_CH_UP), in_label(A_CH_DOWN));
    H[nh].key = chl; H[nh].k = SDLK_UP; H[nh++].what = "Channel";
    H[nh].key = in_label(A_GUIDE); H[nh].k = SDLK_g; H[nh++].what = "Guide";
    H[nh].key = in_label(A_LAST); H[nh].k = SDLK_BACKSPACE; H[nh++].what = "Last";
    H[nh].key = in_label(A_INFO); H[nh].k = SDLK_i; H[nh++].what = "Info";
    H[nh].key = in_label(A_SPELUNK); H[nh].k = SDLK_s; H[nh++].what = "Spelunk";
    H[nh].key = in_label(A_FAVORITE); H[nh].k = SDLK_b; H[nh++].what = "\xE2\x98\x85";
    H[nh].key = in_label(A_CHAT); H[nh].k = SDLK_t; H[nh++].what = "Chat";
    H[nh].key = in_label(A_VIEWS); H[nh].k = SDLK_p; H[nh++].what = "TVs";
    // On a TV set the bar stays between the set's side panels (their knobs and labels sat under
    // the SPELUNKR mark - PC 5db8246), so the mark and the Fullscreen hint step aside there.
    bool framed = view_is_frame(shown_view) && !zoomed;
    if (!in_pad_mode() && !framed) { H[nh].key = in_label(A_FULLSCREEN); H[nh].k = SDLK_f; H[nh++].what = "Fullscreen"; }
    H[nh].key = in_label(A_MENU); H[nh].k = SDLK_ESCAPE; H[nh++].what = "Menu";
    // Measure first: the row must never run into the SPELUNKR mark on the left (or itself) -
    // with longer key names (a controller's "L-stick", a rebound key) the gaps close up first,
    // then the small "FOR ... UNOFFICIAL" line goes, then the mark itself.
    float tw[12], kw[12], need = 0;
    for (int i = 0; i < nh; i++) {
        tw[i] = ui_text_width(FONT_UI_BOLD, 16, H[i].what);
        kw[i] = ui_text_width(FONT_UI_BOLD, 15, H[i].key) + 14; if (kw[i] < 26) kw[i] = 26;
        need += tw[i] + 8 + kw[i];
    }
    float logo_w = ui_text_width(FONT_VCR, 30, "SPELUNKR");
    char fl[64]; snprintf(fl, sizeof(fl), "FOR %s \xC2\xB7 UNOFFICIAL", PLATFORM_NAME);
    for (char* q = fl; *q; q++) if (*q >= 'a' && *q <= 'z') *q -= 32;
    float fl_w = ui_text_width(FONT_UI_BOLD, 11, fl);
    float right = framed ? 1108 : UI_W - 56;
    float left_full = 56 + logo_w + 14 + fl_w + 28, left_logo = 56 + logo_w + 28;
    float gap = 26;
    int logo = framed ? 0 : 2;                          // 2: mark + line, 1: mark only, 0: neither
    for (;;) {
        float left = logo == 2 ? left_full : logo == 1 ? left_logo : framed ? 172 : 40;
        float avail = right - left;
        gap = nh > 1 ? (avail - need) / (nh - 1) : 26;
        if (gap > 26) gap = 26;
        if (gap >= 14 || logo == 0) break;
        logo--;
    }
    if (gap < 8) gap = 8;
    if (logo >= 1) ui_text(FONT_VCR, 30, 56, UI_H - 47, rgba(C_GOLD, A), ALIGN_LEFT, "SPELUNKR");
    if (logo == 2) ui_text(FONT_UI_BOLD, 11, 56 + logo_w + 14, UI_H - 36, rgba(C_DIM, A), ALIGN_LEFT, fl);
    float x = right;
    for (int i = nh - 1; i >= 0; i--) {
        float r_ = x;
        x -= tw[i];
        ui_text(FONT_UI_BOLD, 16, x, UI_H - 42, rgba(C_TEXT, A), ALIGN_LEFT, H[i].what);
        x -= 8 + kw[i] / 2;
        ui_button_glyph(x, UI_H - 32, H[i].key, rgba(C_TEXT, A), rgba(C_INK, A));
        if (nhint_hit < 12 && alpha > 0.5f) { hint_hit[nhint_hit].r = (SDL_FRect){ x - kw[i] / 2 - 6, UI_H - 56, r_ - x + kw[i] / 2 + 12, 50 }; hint_hit[nhint_hit++].k = H[i].k; }
        x -= kw[i] / 2 + gap;
    }
}

static void draw_bulletin_at(const char* msg, float y) {
    FontId f = strstr(msg, "\xE2\x98\x85") ? FONT_UI_BOLD : FONT_MONO;   // (the mono font has no star)
    int px = f == FONT_MONO ? 18 : 16;
    float w = ui_text_width(f, px, msg) + 40;
    if (w > UI_W - 112) w = UI_W - 112;
    float x = (UI_W - w) / 2;
    ui_round_rect(x, y, w, 40, 10, rgba(C_INK, 230));
    ui_rect(x, y, 6, 40, rgba(f == FONT_MONO ? C_RED : C_GOLD, 255));
    ui_text_fit(f, px, UI_W / 2 + 3, y + 10, rgba(C_TEXT, 255), ALIGN_CENTER, w - 40, msg);
}
static void draw_bulletin(const char* msg) { draw_bulletin_at(msg, 112); }

// The live picture inside the guide's TV frame (scaled-down versions of the full-screen views).
static void draw_pip(float x, float y, float w, float h) {
    const DpProgram* p = dp_program();
    Chan c = cur_chan();
    DpState st = dp_state();
    int tw, th; float aspect;
    SDL_Texture* t = dp_frame(&tw, &th, &aspect);
    if (t && dp_has_video()) {
        float dw = w, dh = w / aspect;
        if (dh > h) { dh = h; dw = h * aspect; }
        SDL_FRect d = { x + (w - dw) / 2, y + (h - dh) / 2, dw, dh };
        copy_video(t, &d);
    } else if (p && is_break(p) && (st == DP_PLAYING || st == DP_BUFFERING)) {
        Rgba col = ui_parse_color(c.color, C_ROW);
        ui_rect(x, y, w, h, col);
        const TunerProgram* tp = &p->p;
        double in_break = tp->info.offset * 1000.0 + ((double)dp_clock_ms() - tp->pts_ms);
        const char* text = tp->info.ncards ? NULL : c.name;
        for (int i = 0; i < tp->info.ncards; i++)
            if (in_break >= tp->info.cards[i].start && in_break < tp->info.cards[i].end) text = tp->info.cards[i].text;
        if (text) {
            char tt[260]; snprintf(tt, sizeof(tt), "%s", text);
            float hh = ui_text_block(FONT_VCR, 34, x + w / 2, 0, w - 50, rgba(0, 0), tt);
            ui_text_block(FONT_VCR, 34, x + w / 2, y + (h - hh) / 2, w - 50, rgba(0xFFFFFF, 255), tt);
        }
    } else {
        ui_snow(x, y, w, h, 255);
        ui_rect(x, y, w, h, rgba(C_INDIGO, 70));
        ui_text_glow(FONT_VCR, 44, x + w / 2, y + h / 2 - 24, rgba(0xEAFFEA, 255), rgba(0x205030, 120), ALIGN_CENTER, "Tuning...");
    }
    if (cfg.crt) ui_crt_style(x, y, w, h, cfg.crt, 1.0f);
}

static void draw_bulletin(const char* msg);
static void draw_menu(void);
#define MENU_A 206                      // menu panels: see-through enough that the TV shows behind them
static void draw_sleeping(void);
static bool menu_is_open(void);

// ---------------------------------------------------------------- chat + reactions (3DS parity)
// T / ZR opens the chat panel on the right: the tuned channel's Discord room (read-only, like
// the 3DS) and spelunkr's seven reactions. Reactions float up over the picture at the moment in
// the tape they were sent (Menu > PICTURE > Reactions). In the panel: Left/Right pick a reaction,
// Enter / A sends it (1-7 on a keyboard too). Up/Down keys, the mouse wheel or the right stick scroll
// the chat; the D-pad still changes channels.
static struct { bool open; int sel; uint64_t flash_until; int flash; float scroll; float stick, lstick; bool size_dirty; float mouse_x, mouse_y; } chat_ui;
// scroll: pixels up from the newest message (0 = following the chat). stick: the right stick (-1..1).
static uint64_t sync_until;             // "picture timing" readout after the shoulder buttons / [ ]
static char assets_dir[700];           // where the app's pictures are (the tour's, the reactions')
static SDL_Texture* react_tex;          // assets/reactions.bmp: the seven reactions as Twemoji art, 96 px each

static void react_load(const char* assets) {
    char path[600]; snprintf(path, sizeof(path), "%s/reactions.bmp", assets);
    SDL_Surface* s = SDL_LoadBMP(path);
    if (!s) { log_printf("reactions: no art (%s) - drawing simple shapes", SDL_GetError()); return; }
    react_tex = SDL_CreateTextureFromSurface(ren, s);
    SDL_FreeSurface(s);
    if (!react_tex) return;
    SDL_SetTextureBlendMode(react_tex, SDL_BLENDMODE_BLEND);
    SDL_SetTextureScaleMode(react_tex, SDL_ScaleModeLinear);
}
#define CHAT_W (410.0f * cfg.chat_scale)
#define CHAT_X (UI_W - CHAT_W - 20)

// The tape on screen and how far into it we are (seconds), or NULL in a break.
static const char* tape_now(double* pos) {
    const DpProgram* p = dp_program();
    if (!p || is_break(p) || !p->p.info.video_key[0]) return NULL;
    if (pos) *pos = p->p.info.seek + ((double)dp_clock_ms() - p->p.pts_ms) / 1000.0;
    return p->p.info.video_key;
}

// ---- sync per tape: some captures have their sound a little off; the fix is remembered for
// that tape (sync.txt), and every other tape plays as recorded.
#define SYNC_MAX 400
static struct { char key[128]; int ms; float zoom; } syncs[SYNC_MAX];
static int nsync;
static char sync_key[128];           // the tape whose offset is applied now ("" in a break)
static char sync_path[720];

// sync.txt: "<ms> <tape> [zoom]" a line.
static void sync_load(void) {
    FILE* f = fopen(sync_path, "r");
    if (!f) return;
    char line[200];
    while (nsync < SYNC_MAX && fgets(line, sizeof(line), f)) {
        int ms; char k[128]; float z = 1.0f;
        if (sscanf(line, "%d %127s %f", &ms, k, &z) >= 2 && (ms || z > 1.001f)) {
            snprintf(syncs[nsync].key, sizeof(syncs[0].key), "%s", k);
            syncs[nsync].ms = ms; syncs[nsync++].zoom = z < 1 ? 1 : z > 2 ? 2 : z;
        }
    }
    fclose(f);
}
static void sync_save(void) {
    FILE* f = fopen(sync_path, "w");
    if (!f) return;
    for (int i = 0; i < nsync; i++) {
        if (syncs[i].zoom > 1.001f) fprintf(f, "%d %s %.2f\n", syncs[i].ms, syncs[i].key, syncs[i].zoom);
        else if (syncs[i].ms) fprintf(f, "%d %s\n", syncs[i].ms, syncs[i].key);
    }
    fclose(f);
}
static int sync_find(const char* key) {
    for (int i = 0; i < nsync; i++) if (!strcmp(syncs[i].key, key)) return i;
    return -1;
}
static int sync_slot(const char* key) {
    int i = sync_find(key);
    if (i >= 0) return i;
    if (nsync == SYNC_MAX) { memmove(&syncs[0], &syncs[1], sizeof(syncs[0]) * (SYNC_MAX - 1)); nsync--; }   // oldest out
    snprintf(syncs[nsync].key, sizeof(syncs[0].key), "%s", key); syncs[nsync].ms = 0; syncs[nsync].zoom = 1.0f;
    return nsync++;
}
static int sync_get(const char* key) { int i = sync_find(key); return i >= 0 ? syncs[i].ms : 0; }
static void sync_set(const char* key, int ms) { syncs[sync_slot(key)].ms = ms; }
static void zoom_set(const char* key, float z) { syncs[sync_slot(key)].zoom = z; }
static void sync_apply(void) {       // each frame: a new tape on screen gets its own offset and zoom
    const char* k = tape_now(NULL);
    if (!k) k = "";
    if (!strcmp(k, sync_key)) return;
    snprintf(sync_key, sizeof(sync_key), "%s", k);
    int i = k[0] ? sync_find(k) : -1;
    cfg.av_offset = i >= 0 ? syncs[i].ms : 0;
    cur_zoom = i >= 0 ? syncs[i].zoom : 1.0f;
    dp_set_av_offset(cfg.av_offset);
    if (cfg.av_offset) log_printf("sync: %+d ms for this tape (saved)", cfg.av_offset);
    if (cur_zoom > 1.001f) log_printf("zoom: %.2fx for this tape (saved)", cur_zoom);
}
// Zoom this tape in (+) or out (-) by `d`; saved for the tape once it settles.
static int active_view(void);
static bool in_room_now(void);
static void zoom_by(float d) {
    if (in_room_now()) {                                    // in a room: zoom in on the room's TV instead
        float z = cfg.room_zoom + d * 2;
        z = z < 1 ? 1 : z > 3 ? 3 : z;
        if (fabsf(z - cfg.room_zoom) > 0.0005f) { cfg.room_zoom = z; zoom_dirty_at = SDL_GetTicks64(); }
        zoom_osd_until = SDL_GetTicks64() + 1200;
        return;
    }
    if (!sync_key[0]) { toast("Zoom works on shows, not station breaks", -1, 0); return; }
    float z = cur_zoom + d;
    z = z < 1.0f ? 1.0f : z > 2.0f ? 2.0f : z;
    if (fabsf(z - cur_zoom) < 0.0005f) { zoom_osd_until = SDL_GetTicks64() + 1200; return; }
    cur_zoom = z;
    zoom_set(sync_key, z);
    zoom_osd_until = SDL_GetTicks64() + 1200;
    zoom_dirty_at = SDL_GetTicks64();
}
static void zoom_settle(void) {      // (every frame) write the zoom once it stops changing
    if (zoom_dirty_at && SDL_GetTicks64() - zoom_dirty_at > 800) {
        zoom_dirty_at = 0;
        if (in_room_now()) { config_save(); log_printf("zoom: room %.2fx", cfg.room_zoom); }
        else { sync_save(); log_printf("zoom: %.2fx for %s", cur_zoom, sync_key); }
    }
}

static void react_send(int which) {
    double pos = 0;
    const char* key = tape_now(&pos);
    if (!key || which < 0 || which >= SOCIAL_REACTIONS) return;
    social_send(key, pos, which);
    chat_ui.flash = which; chat_ui.flash_until = SDL_GetTicks64() + 600;
}

// spelunkr's reactions as little drawn icons (Inter has no emoji) - the same shapes as the 3DS.
static void react_shape(int which, float cx, float cy, float r, uint8_t a);
static void react_icon(int which, float cx, float cy, float r, uint8_t a) {
    if (!react_tex) { react_shape(which, cx, cy, r, a); return; }
    SDL_Rect src = { which * 96, 0, 96, 96 };
    SDL_FRect dst = { cx - r, cy - r, r * 2, r * 2 };
    SDL_SetTextureAlphaMod(react_tex, a);
    SDL_RenderCopyF(ren, react_tex, &src, &dst);
}
static void react_shape(int which, float cx, float cy, float r, uint8_t a) {
    Rgba face = rgba(0xFFD23C, a), ink = rgba(0x3A2208, a), white = rgba(0xF2F2EE, a), dark = rgba(0x22222A, a);
    float e = r * 0.32f;
    switch (which) {
    case 0:   // laugh
        ui_ellipse(cx, cy, r, r, face);
        ui_rect(cx - e - r * 0.16f, cy - r * 0.32f, r * 0.32f, r * 0.1f, ink);
        ui_rect(cx + e - r * 0.16f, cy - r * 0.32f, r * 0.32f, r * 0.1f, ink);
        ui_ellipse(cx, cy + r * 0.35f, r * 0.55f, r * 0.4f, ink);
        ui_rect(cx - r * 0.6f, cy - r * 0.08f, r * 1.2f, r * 0.34f, face);
        break;
    case 1:   // skull
        ui_ellipse(cx, cy - r * 0.15f, r * 0.85f, r * 0.85f, white);
        ui_rect(cx - r * 0.45f, cy + r * 0.35f, r * 0.9f, r * 0.5f, white);
        ui_ellipse(cx - r * 0.33f, cy - r * 0.12f, r * 0.24f, r * 0.24f, dark);
        ui_ellipse(cx + r * 0.33f, cy - r * 0.12f, r * 0.24f, r * 0.24f, dark);
        ui_tri(cx, cy + r * 0.12f, cx - r * 0.1f, cy + r * 0.32f, cx + r * 0.1f, cy + r * 0.32f, dark);
        for (int t = -1; t <= 1; t++) ui_rect(cx + t * r * 0.22f - r * 0.03f, cy + r * 0.55f, r * 0.06f, r * 0.28f, dark);
        break;
    case 2:   // shocked
        ui_ellipse(cx, cy, r, r, face);
        ui_ellipse(cx - e, cy - r * 0.25f, r * 0.14f, r * 0.14f, ink);
        ui_ellipse(cx + e, cy - r * 0.25f, r * 0.14f, r * 0.14f, ink);
        ui_ellipse(cx, cy + r * 0.35f, r * 0.2f, r * 0.25f, ink);
        break;
    case 3: { // fire
        Rgba o = rgba(0xFF6A10, a), y = rgba(0xFFD430, a);
        ui_ellipse(cx, cy + r * 0.35f, r * 0.62f, r * 0.62f, o);
        ui_tri(cx - r * 0.62f, cy + r * 0.3f, cx + r * 0.62f, cy + r * 0.3f, cx + r * 0.1f, cy - r, o);
        ui_tri(cx - r * 0.62f, cy + r * 0.3f, cx - r * 0.1f, cy + r * 0.3f, cx - r * 0.55f, cy - r * 0.35f, o);
        ui_ellipse(cx, cy + r * 0.45f, r * 0.32f, r * 0.32f, y);
        ui_tri(cx - r * 0.32f, cy + r * 0.4f, cx + r * 0.32f, cy + r * 0.4f, cx, cy - r * 0.25f, y);
        break; }
    case 4:   // question
        ui_ellipse(cx, cy, r, r, rgba(0x4A7BE8, a));
        ui_text(FONT_UI_BOLD, (int)(r * 1.4f), cx, cy - r * 0.85f, rgba(0xFFFFFF, a), ALIGN_CENTER, "?");
        break;
    case 5:   // sad
        ui_ellipse(cx, cy, r, r, face);
        ui_ellipse(cx - e, cy - r * 0.2f, r * 0.11f, r * 0.11f, ink);
        ui_ellipse(cx + e, cy - r * 0.2f, r * 0.11f, r * 0.11f, ink);
        ui_ellipse(cx, cy + r * 0.53f, r * 0.4f, r * 0.25f, ink);
        ui_ellipse(cx, cy + r * 0.61f, r * 0.34f, r * 0.25f, face);
        ui_ellipse(cx + e + r * 0.05f, cy + r * 0.05f, r * 0.1f, r * 0.13f, rgba(0x5AB4FF, a));
        break;
    default: { // heart
        Rgba h = rgba(0xFF3D6E, a);
        ui_ellipse(cx - r * 0.42f, cy - r * 0.22f, r * 0.5f, r * 0.5f, h);
        ui_ellipse(cx + r * 0.42f, cy - r * 0.22f, r * 0.5f, r * 0.5f, h);
        ui_tri(cx - r * 0.9f, cy - r * 0.05f, cx + r * 0.9f, cy - r * 0.05f, cx, cy + r * 0.85f, h);
        break; }
    }
}

// Reactions float up for 3 s from the moment in the tape they were sent. Only while the tape is
// actually playing: during a tune, a pause or buffering the tape clock stands still, and the
// floating ones would hang in mid-air.
static void draw_reactions(void) {
    if (!cfg.reacts || dp_state() != DP_PLAYING || dp_paused()) return;
    double pos = 0;
    const char* key = tape_now(&pos);
    if (!key) return;
    const double LIFE = 3.2;
    float x0 = UI_W * 0.62f, span = UI_W * 0.30f;
    if (chat_ui.open) { x0 = CHAT_X - span - 30; }
    social_lock();
    const Reaction* rx = NULL;
    int n = social_reactions(key, &rx);
    int shown = 0;
    for (int i = 0; i < n && shown < 40; i++) {
        double age = pos - rx[i].t;
        if (age < 0 || age > LIFE) continue;
        shown++;
        float t = (float)(age / LIFE);
        uint32_t h = (uint32_t)i * 2654435761u;   // each its own spot, a little sway
        float rise = 1.0f - (1.0f - t) * (1.0f - t);                              // eases out as it climbs
        float pop = age < 0.22 ? (float)(age / 0.22) : 1.0f;                      // pops in: 0 -> 1.12 -> 1
        float scale = age < 0.22 ? 0.55f + 0.57f * pop : (age < 0.34 ? 1.12f - (float)((age - 0.22) / 0.12) * 0.12f : 1.0f);
        float fade = t < 0.65f ? 1.0f : 1.0f - (t - 0.65f) / 0.35f;              // fades only near the end
        float x = x0 + (float)(h % (uint32_t)span) + sinf((float)age * 2.4f + (float)(i % 7)) * 12.0f * t;
        float y = UI_H - 150 - (float)((h >> 9) % 60) - rise * 330.0f;
        react_icon(rx[i].which, x, y, (rx[i].own ? 30.0f : 25.0f) * scale, (uint8_t)(255 * fade * (age < 0.08 ? age / 0.08 : 1)));
    }
    social_unlock();
}

// Word wrap (left aligned) into lines; returns how many.
// Measures each word once (the width cache keeps common words), not every growing line: the
// old way measured a new string per word, and a full chat took 200+ ms on the Switch.
static int wrap_lines(FontId f, int px, float w, const char* s, char out[][160], int max) {
    int n = 0; char line[160] = "";
    float lw = 0, sp = ui_text_width(f, px, " ");
    char buf[420]; snprintf(buf, sizeof(buf), "%s", s ? s : "");
    char* save = NULL;
    for (char* word = strtok_r(buf, " ", &save); word && n < max; word = strtok_r(NULL, " ", &save)) {
        float ww = ui_text_width(f, px, word);
        if (line[0] && lw + sp + ww > w) { snprintf(out[n++], 160, "%s", line); line[0] = 0; lw = 0; }
        if (n >= max) break;
        size_t k = strlen(line);
        snprintf(line + k, sizeof(line) - k, "%s%s", k ? " " : "", word);
        lw += (k ? sp : 0) + ww;
    }
    if (line[0] && n < max) snprintf(out[n++], 160, "%s", line);
    return n;
}

static SDL_FRect react_hit[SOCIAL_REACTIONS];

// The chat laid out once per update (wrapping is text measuring - slow on the Switch).
#define CHAT_LINES 8
static struct { uint32_t ver; int n; float scale; float total; uint32_t key[SOCIAL_MAX_CHAT]; float h[SOCIAL_MAX_CHAT]; int nl[SOCIAL_MAX_CHAT]; char line[SOCIAL_MAX_CHAT][CHAT_LINES][160]; } chat_lay;
static uint32_t msg_key(const ChatMsg* m) {          // FNV-1a of who, when and what
    uint32_t h = 2166136261u;
    for (const char* p = m->user; *p; p++) h = (h ^ (uint8_t)*p) * 16777619u;
    for (const char* p = m->when; *p; p++) h = (h ^ (uint8_t)*p) * 16777619u;
    for (const char* p = m->text; *p; p++) h = (h ^ (uint8_t)*p) * 16777619u;
    return h ? h : 1;
}
static SDL_FRect newest_hit;
static float chat_view_h;            // height of the message area (for scroll limits)

static void chat_scroll(float dy) {  // + = up (older)
    chat_ui.scroll += dy;
    float mx = chat_lay.total - chat_view_h;
    if (chat_ui.scroll > mx) chat_ui.scroll = mx;
    if (chat_ui.scroll < 0) chat_ui.scroll = 0;
}

static SDL_FRect chat_fold_hit;        // the chip that folds the chat away / brings it back
static void chat_fold(void) {
    cfg.chat_mini = !cfg.chat_mini; chat_ui.scroll = 0; config_save(); click();
    log_printf("chat: %s", cfg.chat_mini ? "folded (reactions only)" : "unfolded");
}
static void draw_fold_chip(float x, float y, const char* t) {
    float cw = ui_text_width(FONT_UI_BOLD, 13, t) + 22;
    ui_round_rect(x - cw, y, cw, 26, 13, rgba(0xFFFFFF, 26));
    ui_text(FONT_UI_BOLD, 13, x - cw / 2, y + 5, rgba(C_TEXT, 235), ALIGN_CENTER, t);
    chat_fold_hit = (SDL_FRect){ x - cw - 4, y - 4, cw + 8, 34 };
}
static void react_row(float x, float y, float S, bool can);
static void draw_chat(void) {
    if (!chat_ui.open) return;
    if (cfg.chat_mini) {                                      // just the reactions bar, low on the right
        const float S = cfg.chat_scale, BS = 46 * S;
        float w = 22 * 2 + SOCIAL_REACTIONS * (BS + 7) - 7, h = 46 + BS + 30 * S;
        // Low on the right, over the controls bar; above the banner while that's up (it eases up and down).
        static float lift;
        float want = banner_until > SDL_GetTicks64() ? 1 : 0;
        lift += (want - lift) * 0.18f;
        float x = UI_W - w - 20, y = UI_H - 70 - h - lift * (UI_H - 70 - 498);
        double pos = 0;
        bool can = tape_now(&pos) != NULL;
        ui_round_rect(x, y, w, h, 18, rgba(C_INK, 215));
        ui_round_outline(x, y, w, h, 18, 1, rgba(0xFFFFFF, 26));
        ui_text(FONT_UI_BOLD, (int)(13 * S + 0.5f), x + 22, y + 16, rgba(C_DIM, 255), ALIGN_LEFT, can ? "REACT TO THIS MOMENT" : "REACTIONS (NOT DURING BREAKS)");
        char ft[48]; snprintf(ft, sizeof(ft), "%s  Show chat", in_pad_mode() ? in_label(A_SPELUNK) : "S");
        draw_fold_chip(x + w - 14, y + 11, ft);
        react_row(x + 22, y + 44, S, can);
        return;
    }
    static ChatMsg msgs[SOCIAL_MAX_CHAT];
    char status[96];
    uint32_t ver;
    int n = social_chat(msgs, SOCIAL_MAX_CHAT, status, sizeof(status), &ver);
    const float S = cfg.chat_scale;                           // the left stick sizes the panel and its text
    const int FT = (int)(15 * S + 0.5f), FN = (int)(14 * S + 0.5f), FS = (int)(12 * S + 0.5f);
    const float LH = 20 * S;
    float x = CHAT_X, y = 24, w = CHAT_W, h = UI_H - 100;    // (clear of the controls bar)
    if (ver != chat_lay.ver || n != chat_lay.n || S != chat_lay.scale) {
        // Lay out only the new messages; ones already laid out at this size are copied over.
        static uint32_t okey[SOCIAL_MAX_CHAT]; static float oh[SOCIAL_MAX_CHAT]; static int onl[SOCIAL_MAX_CHAT];
        static char oline[SOCIAL_MAX_CHAT][CHAT_LINES][160];
        int on = S == chat_lay.scale ? chat_lay.n : 0;
        memcpy(okey, chat_lay.key, sizeof(okey)); memcpy(oh, chat_lay.h, sizeof(oh)); memcpy(onl, chat_lay.nl, sizeof(onl));
        memcpy(oline, chat_lay.line, sizeof(oline));
        float old = chat_lay.total;
        chat_lay.ver = ver; chat_lay.n = n; chat_lay.scale = S; chat_lay.total = 0;
        for (int i = 0; i < n; i++) {
            uint32_t k = msg_key(&msgs[i]);
            int j = -1;
            for (int q = 0; q < on; q++) if (okey[q] == k) { j = q; break; }
            chat_lay.key[i] = k;
            if (j >= 0) { chat_lay.nl[i] = onl[j]; chat_lay.h[i] = oh[j]; memcpy(chat_lay.line[i], oline[j], sizeof(oline[0])); }
            else {
                chat_lay.nl[i] = wrap_lines(FONT_UI, FT, w - 44, msgs[i].text, chat_lay.line[i], CHAT_LINES);
                chat_lay.h[i] = LH + chat_lay.nl[i] * LH + 10;
            }
            chat_lay.total += chat_lay.h[i];
        }
        if (chat_ui.scroll > 0 && on) chat_ui.scroll += chat_lay.total - old;   // reading older ones: stay put
    }
    ui_round_rect(x, y, w, h, 18, rgba(C_INK, 215));
    ui_round_outline(x, y, w, h, 18, 1, rgba(0xFFFFFF, 26));
    if (!in_pad_mode()) {                                     // a grip: drag the edge to size the panel
        bool grip_hot = mdrag.what == 1 || (fabsf(chat_ui.mouse_x - x) < 10 && chat_ui.mouse_y > y && chat_ui.mouse_y < y + h);
        ui_round_rect(x - 6, y + h / 2 - 32, 12, 64, 6, rgba(C_INK, 230));
        ui_round_rect(x - 2, y + h / 2 - 24, 4, 48, 2, rgba(grip_hot ? C_GOLD : 0xFFFFFF, grip_hot ? 240 : 120));
    }
    Chan c = cur_chan();
    char head[96]; snprintf(head, sizeof(head), "CHAT \xC2\xB7 %s", chlabel(c.dial, c.name));
    ui_text_fit(FONT_UI_BOLD, FT, x + 22, y + 18, rgba(C_GOLD, 255), ALIGN_LEFT, w - 44, head);
    ui_text_fit(FONT_UI, FS, x + 22, y + 22 + FT * 1.2f, rgba(C_DIM, 255), ALIGN_LEFT, w - 44, "From the channel's Discord room (read-only)");
    // Messages, newest at the bottom; scrolled up by chat_ui.scroll.
    const float BS = 46 * S, ROWH = BS + 72;                  // reactions row: buttons, label, hint
    float top = y + 30 + FT * 1.2f + FS * 1.4f, bottom = y + h - ROWH;
    chat_view_h = bottom - top;
    chat_scroll(0);
    float ty = bottom + chat_ui.scroll;
    ui_clip(x + 10, top, w - 20, bottom - top);
    for (int i = n - 1; i >= 0 && ty > top; i--) {
        ty -= chat_lay.h[i];
        if (ty > bottom) continue;
        float nw = ui_text_fit(FONT_UI_BOLD, FN, x + 22, ty, rgba(0x9FD3FF, 255), ALIGN_LEFT, w - 140 * S, msgs[i].user);
        ui_text(FONT_UI, FS, x + 22 + nw + 8, ty + 2 * S, rgba(C_DIM, 255), ALIGN_LEFT, msgs[i].when);
        for (int l = 0; l < chat_lay.nl[i]; l++) ui_text(FONT_UI, FT, x + 22, ty + LH + l * LH, rgba(C_TEXT, 255), ALIGN_LEFT, chat_lay.line[i][l]);
    }
    if (chat_lay.total > chat_view_h) {                       // scroll bar
        float bh = chat_view_h * chat_view_h / chat_lay.total;
        float by = top + (chat_view_h - bh) * (1.0f - chat_ui.scroll / (chat_lay.total - chat_view_h));
        ui_round_rect(x + w - 12, by, 4, bh, 2, rgba(0xFFFFFF, 60));
    }
    if (chat_ui.scroll > 4) {                                 // reading older messages: the way back
        const char* pill = "\xE2\x86\x93 Newest";
        float pw = ui_text_width(FONT_UI_BOLD, 13, pill) + 24;
        ui_round_rect(x + w / 2 - pw / 2, bottom - 34, pw, 26, 13, rgba(C_GOLD, 235));
        ui_text(FONT_UI_BOLD, 13, x + w / 2, bottom - 29, rgba(C_INK, 255), ALIGN_CENTER, pill);
        newest_hit = (SDL_FRect){ x + w / 2 - pw / 2, bottom - 34, pw, 26 };
    } else newest_hit.w = 0;
    ui_unclip();
    if (!n) ui_text(FONT_UI, FT, x + w / 2, (top + bottom) / 2 - 10, rgba(C_DIM, 255), ALIGN_CENTER, status[0] ? status : "Loading chat...");
    // Reactions row
    double pos = 0;
    bool can = tape_now(&pos) != NULL;
    ui_rect(x + 18, bottom + 8, w - 36, 1, rgba(0xFFFFFF, 30));
    ui_text(FONT_UI_BOLD, (int)(13 * S + 0.5f), x + 22, bottom + 18, rgba(C_DIM, 255), ALIGN_LEFT, can ? "REACT TO THIS MOMENT" : "REACTIONS (NOT DURING BREAKS)");
    uint64_t now = SDL_GetTicks64();
    (void)now;
    react_row(x + 22, bottom + 22 + 20 * S, S, can);
    { char ft[48]; snprintf(ft, sizeof(ft), "%s  Hide chat", in_pad_mode() ? in_label(A_SPELUNK) : "S");
      draw_fold_chip(x + w - 16, y + 14, ft); }
    char hint[120];
    if (in_pad_mode()) snprintf(hint, sizeof(hint), "R stick scroll \xC2\xB7 L stick size \xC2\xB7 %s pick \xC2\xB7 %s send \xC2\xB7 %s close",
                                in_nav_label(1), in_nav_label(2), in_nav_label(3));
    else snprintf(hint, sizeof(hint), "\xE2\x86\x91\xE2\x86\x93 scroll \xC2\xB7 drag edge: size \xC2\xB7 %s pick \xC2\xB7 %s send \xC2\xB7 %s close", in_nav_label(1), in_nav_label(2), in_label(A_CHAT));
    ui_text_fit(FONT_UI, FS, x + 16, y + h - 22, rgba(C_DIM, 255), ALIGN_LEFT, w - 32, hint);
}

static void react_row(float x, float y, float S, bool can) {
    const float BS = 46 * S;
    uint64_t now = SDL_GetTicks64();
    for (int i = 0; i < SOCIAL_REACTIONS; i++) {
        float bs = BS, bx = x + i * (BS + 7), by = y;
        bool lit = chat_ui.flash == i && now < chat_ui.flash_until;
        ui_round_rect(bx, by, bs, bs, 12, lit ? rgba(C_GOLD, 255) : rgba(0xFFFFFF, 18));
        if (i == chat_ui.sel) ui_round_outline(bx - 2, by - 2, bs + 4, bs + 4, 14, 2, rgba(C_GOLD, 255));
        react_icon(i, bx + bs / 2, by + bs / 2, 15 * S, can ? 255 : 90);
        react_hit[i] = (SDL_FRect){ bx, by, bs, bs };
    }
}

// Captions (Menu > SOUND > Captions): the subtitle line for this moment of the tape, white on
// a dark box above the controls bar (left of the chat when it's open), like a TV's closed captions.
static void captions_update(void) {
    const DpProgram* p = dp_program();
    bool on = cfg.captions && p && !is_break(p) && p->p.info.url[0];
    subs_set_tape(on ? p->p.info.url : "");
}
static bool on_tv_layer;             // drawing onto the set's / room's screen (not the app's own layer)
static void draw_captions(float bottom) {
    if (!cfg.captions) return;
    const DpProgram* p = dp_program();
    if (!p || is_break(p) || dp_state() != DP_PLAYING) return;
    double ms = p->p.info.seek * 1000.0 + ((double)dp_clock_ms() - p->p.pts_ms);
    char line[400], st[80];
    bool have = subs_line(ms, line, sizeof(line), st, sizeof(st));
    static uint64_t note_until; static char last_st[80];
    uint64_t now = SDL_GetTicks64();
    if (strcmp(st, last_st)) { snprintf(last_st, sizeof(last_st), "%s", st); if (st[0]) note_until = now + 4000; }
    float right = chat_ui.open && !on_tv_layer ? CHAT_X - 20 : UI_W, cx = right / 2, maxw = right - 160;
    if (maxw > 980) maxw = 980;
    if (!have) {                                                  // "No captions for this tape", briefly
        if (st[0] && now < note_until) {
            float tw = ui_text_width(FONT_UI, 18, st) + 28;
            ui_round_rect(cx - tw / 2, bottom - 36, tw, 32, 8, rgba(0x000000, 150));
            ui_text(FONT_UI, 18, cx, bottom - 31, rgba(0xDDDDDD, 230), ALIGN_CENTER, st);
        }
        return;
    }
    // Lines: the file's own breaks, then word wrap (each word measured once); at most 3.
    const int PX = 28; const float LH = 38;
    char out[3][300]; int nl = 0;
    char buf[400]; snprintf(buf, sizeof(buf), "%s", line);
    float spw = ui_text_width(FONT_UI_BOLD, PX, " ");
    char* save1 = NULL;
    for (char* para = strtok_r(buf, "\n", &save1); para && nl < 3; para = strtok_r(NULL, "\n", &save1)) {
        char cur[300] = ""; float cw = 0;
        char* save2 = NULL;
        for (char* w = strtok_r(para, " ", &save2); w; w = strtok_r(NULL, " ", &save2)) {
            float ww = ui_text_width(FONT_UI_BOLD, PX, w);
            if (cur[0] && cw + spw + ww > maxw - 32) {
                if (nl < 3) snprintf(out[nl++], sizeof(out[0]), "%s", cur);
                cur[0] = 0; cw = 0;
            }
            size_t k = strlen(cur);
            if (k + strlen(w) + 2 < sizeof(cur)) { if (k) cur[k++] = ' '; strcpy(cur + k, w); }
            cw += (k ? spw : 0) + ww;
        }
        if (cur[0] && nl < 3) snprintf(out[nl++], sizeof(out[0]), "%s", cur);
    }
    for (int i = 0; i < nl; i++) {
        float y = bottom - (nl - i) * LH;
        float tw = ui_text_width(FONT_UI_BOLD, PX, out[i]) + 28;
        ui_rect(cx - tw / 2, y, tw, LH, rgba(0x000000, 190));
        ui_text(FONT_UI_BOLD, PX, cx, y + 3, rgba(0xFFFFFF, 255), ALIGN_CENTER, out[i]);
    }
}

// The TV's own on-screen display (channel number, name, clock, volume, sync, pause), in the
// style of the set it's on: VCR green (default, 80s), 50s cream numerals in a dial badge,
// 70s amber tuner digits, 90s white with an outline. x0: left edge of the visible picture.
static SDL_Texture* tv_tex;
static bool yuv_swaps;                // drawing a YUV picture off-screen swaps red and blue (Switch GLES2)

// Draws pure red, once as a YUV picture and once as an RGB one, into a small off-screen picture
// and reads them back: if the YUV one comes out blue the driver swaps them, and the sets and
// rooms use an RGB copy of the picture instead (dp_want_rgb).
static bool yuv_target_test(void) {
    SDL_Texture* t = SDL_CreateTexture(ren, ui_target_format(), SDL_TEXTUREACCESS_TARGET, 8, 8);
    SDL_Texture* y = SDL_CreateTexture(ren, SDL_PIXELFORMAT_IYUV, SDL_TEXTUREACCESS_STREAMING, 8, 8);
    SDL_Texture* c = SDL_CreateTexture(ren, SDL_PIXELFORMAT_ARGB8888, SDL_TEXTUREACCESS_STATIC, 8, 8);
    bool swaps = false;
    if (t && y && c) {
        uint8_t Y[64], U[16], V[16]; uint32_t px[64];
        memset(Y, 81, sizeof(Y)); memset(U, 90, sizeof(U)); memset(V, 240, sizeof(V));   // red, BT.601
        for (int i = 0; i < 64; i++) px[i] = 0xFFFF0000;
        SDL_UpdateYUVTexture(y, NULL, Y, 8, U, 4, V, 4);
        SDL_UpdateTexture(c, NULL, px, 32);
        uint8_t a[4] = { 0 }, b[4] = { 0 };
        SDL_Rect one = { 4, 4, 1, 1 };
        SDL_SetRenderTarget(ren, t);
        SDL_RenderCopy(ren, y, NULL, NULL); SDL_RenderReadPixels(ren, &one, SDL_PIXELFORMAT_RGBA32, a, 4);
        SDL_RenderCopy(ren, c, NULL, NULL); SDL_RenderReadPixels(ren, &one, SDL_PIXELFORMAT_RGBA32, b, 4);
        SDL_SetRenderTarget(ren, NULL);
        swaps = (a[0] < a[2]) != (b[0] < b[2]);
        log_printf("renderer: red drawn off-screen reads back %d,%d,%d from YUV and %d,%d,%d from RGB - %s",
                   a[0], a[1], a[2], b[0], b[1], b[2], swaps ? "YUV swaps red and blue: sets and rooms get an RGB copy" : "fine");
    }
    if (t) SDL_DestroyTexture(t);
    if (y) SDL_DestroyTexture(y);
    if (c) SDL_DestroyTexture(c);
    return swaps;
}
static void osd_text(int style, int px, float x, float y, int align, const char* t) {
    switch (style) {
    case OSD_50S: ui_text_shadow(FONT_UI_BOLD, px * 8 / 10, x, y, rgba(0xF6EEDA, 255), align, t); break;
    case OSD_70S: ui_text_glow(FONT_MONO, px * 85 / 100, x, y, rgba(0xFFB838, 255), rgba(0x8A3A00, 130), align, t); break;
    case OSD_90S: {
        static const int8_t O[8][2] = { { -2, 0 }, { 2, 0 }, { 0, -2 }, { 0, 2 }, { -2, -2 }, { 2, 2 }, { -2, 2 }, { 2, -2 } };
        for (int i = 0; i < 8; i++) ui_text(FONT_VCR, px, x + O[i][0], y + O[i][1], rgba(0x000000, 200), align, t);
        ui_text(FONT_VCR, px, x, y, rgba(0xFFFFFF, 255), align, t);
        break;
    }
    default: ui_text_glow(FONT_VCR, px, x, y, rgba(0xEAFFEA, 255), rgba(0x226633, 110), align, t);
    }
}
static void draw_tv_osd(const Chan* c, float x0, int style, uint64_t now) {
    float L = x0 + 56, R = UI_W - x0 - 56;
    if (now < osd_until || digits[0]) {
        char t[32], nm[80], clk[24];
        snprintf(nm, sizeof(nm), "%s", c->name);
        for (char* q = nm; *q; q++) if (*q >= 'a' && *q <= 'z') *q -= 32;          // caps, like a set's own display
        fmt_clock(clk, sizeof(clk), (double)unix_ms(), true);
        const char* num = digits[0] ? digits : (c->dial[0] ? c->dial : "MY");
        bool blink = digits[0] && (now / 400) % 2;
        switch (style) {
        case OSD_50S:                                                              // a numeral in a dial badge
            ui_ellipse(L + 70, 100, 72, 72, rgba(0x1A1410, 200));
            ui_ellipse(L + 70, 100, 64, 64, rgba(0xF6EEDA, 40));
            snprintf(t, sizeof(t), "%s%s", num, blink ? "_" : "");
            ui_text_shadow(FONT_UI_BOLD, 76, L + 70, 52, rgba(0xF6EEDA, 255), ALIGN_CENTER, t);
            if (!digits[0] && nm[0]) osd_text(style, 52, L + 160, 74, ALIGN_LEFT, nm);
            osd_text(style, 52, R, 40, ALIGN_RIGHT, clk);
            break;
        case OSD_90S:                                                              // number top right, clock top left
            if (!c->dial[0] && !digits[0]) { osd_text(style, 72, R, 30, ALIGN_RIGHT, nm); osd_text(style, 44, L, 36, ALIGN_LEFT, clk); break; }
            snprintf(t, sizeof(t), "%s%s", num, blink ? "_" : "");
            osd_text(style, 110, R, 22, ALIGN_RIGHT, t);
            if (!digits[0] && nm[0]) osd_text(style, 46, R, 140, ALIGN_RIGHT, nm);
            osd_text(style, 44, L, 36, ALIGN_LEFT, clk);
            break;
        default:                                                                   // VCR green / 70s amber
            if (!c->dial[0] && !digits[0]) {                                       // (one of yours: its name, no number)
                osd_text(style, 72, L, 34, ALIGN_LEFT, nm);
                osd_text(style, 48, R, 40, ALIGN_RIGHT, clk);
                break;
            }
            snprintf(t, sizeof(t), "CH %s%s", num, digits[0] ? (blink ? "_" : " ") : "");
            osd_text(style, 96, L, 26, ALIGN_LEFT, t);
            if (!digits[0] && nm[0]) osd_text(style, 52, L + 4, 128, ALIGN_LEFT, nm);
            osd_text(style, 48, R, 40, ALIGN_RIGHT, clk);
        }
    }
    if (dp_paused()) osd_text(style, 64, R, style == OSD_90S ? 200 : 100, ALIGN_RIGHT, "PAUSE \xE2\x96\x8C\xE2\x96\x8C");
    if (now < vol_until) {                                          // volume bar
        int bars = (int)(dp_volume() * 8 + 0.5f);
        char t[64]; int k = snprintf(t, sizeof(t), "VOL ");
        for (int i = 0; i < 16 && k < 60; i++) t[k++] = i < bars ? '|' : '.';
        t[k] = 0;
        osd_text(style, 48, L, UI_H - 280, ALIGN_LEFT, dp_muted() ? "MUTE" : t);
    }
    if (now < zoom_osd_until && now >= vol_until) {                 // zoom (left stick, Z / X, the wheel, a pinch)
        char t[32]; snprintf(t, sizeof(t), in_room_now() ? "ROOM ZOOM %.1fX" : "ZOOM %.1fX", in_room_now() ? cfg.room_zoom : cur_zoom);
        osd_text(style, 48, L, UI_H - 280, ALIGN_LEFT, t);
    }
    if (now < sync_until && now >= vol_until) {                     // shoulder buttons / [ ]: picture timing
        char t[64]; snprintf(t, sizeof(t), "SYNC %+d MS%s", cfg.av_offset, sync_key[0] ? "" : " (BREAK)");
        osd_text(style, 48, L, UI_H - 280, ALIGN_LEFT, t);
        ui_text(FONT_UI_BOLD, 15, L + 4, UI_H - 222, rgba(0xEAFFEA, 220), ALIGN_LEFT,
                cfg.av_offset > 0 ? "picture earlier than the sound" : cfg.av_offset < 0 ? "picture later than the sound" : "picture and sound as on the tape");
    }
}

static SDL_Texture* ovl_tex;          // the banner and captions, before they shrink onto a set's screen
// Rooms, zoomed in on the TV (Z / X, the wheel, a pinch or the left stick while in a room;
// Menu > PICTURE > Zoom): the room is drawn through a camera, the part round its TV filling the screen.
static bool in_room_now(void) { return !zoomed && tv_tex && view_is_room(active_view()); }
static float room_zoom_shown = 1.0f;
static void room_draw_zoomed(int vw, const SDL_Rect* crop, const ViewState* vs, uint64_t now) {
    static uint64_t last;
    float dt = last ? (now - last) / 1000.0f : 0; last = now;
    if (dt > 0.1f) dt = 0.1f;
    room_zoom_shown += (cfg.room_zoom - room_zoom_shown) * (1 - expf(-dt * 10));   // (eases in and out)
    if (fabsf(room_zoom_shown - cfg.room_zoom) < 0.002f) room_zoom_shown = cfg.room_zoom;
    SDL_FRect box;
    if (room_zoom_shown < 1.002f || !view_room_tv_box(vw, &box)) { view_draw(vw, ren, tv_tex, crop, vs); return; }
    // Drawn straight to the screen through the room's camera: the TV's picture is warped at the
    // screen's resolution (sharp), and the room's moving loops never go through an off-screen
    // copy (on the Switch that swapped their reds and blues: the blue/green patches when zoomed).
    float z = room_zoom_shown, w = UI_W / z, h = UI_H / z;
    float cx = box.x + box.w / 2, cy = box.y + box.h / 2;
    float x = cx - w / 2, y = cy - h / 2;
    if (x < 0) x = 0; if (x > UI_W - w) x = UI_W - w;
    if (y < 0) y = 0; if (y > UI_H - h) y = UI_H - h;
    view_set_camera(x, y, z);
    view_draw(vw, ren, tv_tex, crop, vs);
    view_set_camera(0, 0, 1);
}

// ---- the picture-in-picture corner (Menu > CHANNELS > Picture-in-picture)
static SDL_Texture* pip_tex; static float pip_asp = 4.0f / 3; static int pip_st;
static SDL_Texture* bridge_tex; static float bridge_asp = 4.0f / 3;   // (a swap: the corner's picture, big, until the main one plays)
static SDL_FRect pip_hit;
static uint64_t pip_pend_at;          // (pip_step, below: a new corner channel waiting to tune)
static int pip_browse;                // the mini guide: rows moved from this channel with the right stick (0 = on it)
static uint64_t pip_browse_at;        // ...when last moved (it drifts back after a few seconds)
static uint64_t pip_hint_until;       // the corner's footer shows its controls until then
static const float PIP_VW[3] = { 288, 352, 432 };   // second channel: width (16:9 window) by size
static const float PIP_GW[3] = { 330, 390, 440 };   // mini guide: width
static const float PIP_GRH[3] = { 31, 35, 40 };     // mini guide: row height
static void pip_hint(void) { pip_hint_until = SDL_GetTicks64() + 4000; }
static void draw_pip_corner(void) {
    pip_hit.w = 0;
    if (!cfg.pip_mode) return;
    // The very top-right corner (beside the chat when it's open), right up against the edges.
    float right = chat_ui.open ? CHAT_X - 8 : UI_W - 6;
    const float TOP = 6;
    int sz = cfg.pip_size < 0 || cfg.pip_size > 2 ? 0 : cfg.pip_size;
    bool hint = SDL_GetTicks64() < pip_hint_until;
    if (cfg.pip_mode == 2) {
        // A small set: a dark bezel with rounded corners around the picture, the channel's own
        // colour tab and what's on underneath (kept there while you change it - that's what you
        // want to see then), a soft shadow.
        const float W = PIP_VW[sz], H = W * 9 / 16, P = 4, FH = 30;
        float cw = W + 2 * P, chh = P + H + FH, cx = right - cw, cy = TOP;
        float x = cx + P, y = cy + P;
        ui_round_rect(cx + 1, cy + 7, cw, chh, 12, rgba(0, 60));
        ui_round_rect(cx, cy + 3, cw, chh, 11, rgba(0, 80));
        ui_round_rect_grad(cx, cy, cw, chh, 10, rgba(C_INK, 250), rgba(C_INDIGO, 248));
        ui_rect(x, y, W, H, rgba(0, 255));
        bool pend = pip_pend_at != 0;
        const char* card = NULL;
        if (!pend && pip_in_break(&card)) {                       // a station break: its card, like the big screen's
            int bi = guide_find_channel(Gall, cfg.pip_ch);
            Rgba col = bi >= 0 ? ui_parse_color(Gall->ch[bi].color, C_ROW) : rgba(C_ROW, 255);
            ui_grad_v(x, y, W, H, col, rgba((uint32_t)(col.r * 0.35f) << 16 | (uint32_t)(col.g * 0.35f) << 8 | (uint32_t)(col.b * 0.35f), 255));
            const char* text = card && card[0] ? card : bi >= 0 ? Gall->ch[bi].name : "SPELUNKR";
            char t[260]; snprintf(t, sizeof(t), "%s", text);
            int fs = sz == 2 ? 26 : sz == 1 ? 22 : 18;
            float th = ui_text_block(FONT_VCR, fs, x + W / 2, 0, W - 20, rgba(0, 0), t);   // measure
            if (th > H - 16) { fs = fs * 3 / 4; th = ui_text_block(FONT_VCR, fs, x + W / 2, 0, W - 20, rgba(0, 0), t); }
            ui_text_block(FONT_VCR, fs, x + W / 2, y + (H - th) / 2, W - 20, rgba(0xFFFFFF, 255), t);
        } else if (pip_tex && !pend) {
            float dw = W, dh = W / pip_asp;
            if (dh > H) { dh = H; dw = H * pip_asp; }
            SDL_FRect d = { x + (W - dw) / 2, y + (H - dh) / 2, dw, dh };
            SDL_RenderCopyF(ren, pip_tex, NULL, &d);
            if (pip_paused()) {
                ui_rect(x, y, W, H, rgba(0, 120));
                ui_text(FONT_VCR, 24, x + W / 2, y + H / 2 - 22, rgba(0xEAFFEA, 235), ALIGN_CENTER, "PAUSED");
                ui_text_fit(FONT_UI, 12, x + 8, y + H / 2 + 10, rgba(0xDDDDDD, 230), ALIGN_LEFT, W - 16, "a big picture on the main screen needs the console");
            }
        } else if (pip_paused() && !pend) {
            ui_rect(x, y, W, H, rgba(0x101018, 255));
            ui_text(FONT_VCR, 24, x + W / 2, y + H / 2 - 22, rgba(0xEAFFEA, 235), ALIGN_CENTER, "PAUSED");
            ui_text_fit(FONT_UI, 12, x + 8, y + H / 2 + 10, rgba(0xDDDDDD, 230), ALIGN_LEFT, W - 16, "a big picture on the main screen needs the console");
        } else {
            ui_snow(x, y, W, H, 200);
            ui_text(FONT_VCR, sz ? 28 : 22, x + W / 2, y + H / 2 - (sz ? 20 : 16), rgba(0xEAFFEA, 230), ALIGN_CENTER, pip_st == 2 ? "NO PICTURE" : "TUNING...");
            if (pip_st == 2) ui_text_fit(FONT_UI, 12, x + 8, y + H / 2 + 18, rgba(0xDDDDDD, 220), ALIGN_LEFT, W - 16, "too big a tape for a second picture here");
            else {                                                // (which channel it's tuning, under the word)
                int ti = guide_find_channel(Gall, cfg.pip_ch);
                if (ti >= 0) {
                    const char* nm = Gall->ch[ti].name;
                    float tw = ui_text_width(FONT_UI_BOLD, sz ? 15 : 13, nm) + 18;
                    if (tw > W - 16) tw = W - 16;
                    ui_round_rect(x + (W - tw) / 2, y + H / 2 + 8, tw, sz ? 24 : 21, 10, rgba(0, 170));
                    ui_text_fit(FONT_UI_BOLD, sz ? 15 : 13, x + W / 2, y + H / 2 + 10, rgba(C_TEXT, 255), ALIGN_CENTER, tw - 14, nm);
                }
            }
        }
        ui_round_outline(cx, cy, cw, chh, 10, 1, rgba(0xFFFFFF, 40));
        // Footer: the channel's tab and the program (its name while changing, until the title's known)
        int gi = guide_find_channel(Gall, cfg.pip_ch);
        if (gi >= 0) {
            const GuideChannel* c = &Gall->ch[gi];
            Rgba col = ui_parse_color(c->color, C_ROW);
            float fy = y + H;
            ui_round_rect(x, fy + 5, 36, FH - 10, 5, col);
            ui_text(FONT_VCR, 17, x + 18, fy + 6, ui_text_on(col), ALIGN_CENTER, dtag(c->dial));
            const char* what = !pend && pip_title()[0] ? pip_title() : c->name;
            ui_text_fit(FONT_UI_BOLD, 13, x + 44, fy + 7, rgba(C_TEXT, 255), ALIGN_LEFT, W - 46, what);
        }
        if (hint && !pend) {                                      // (just used: swapping is one button away)
            char sw[40]; snprintf(sw, sizeof(sw), "%s swap", in_label(A_LAST));
            float tw = ui_text_width(FONT_UI_BOLD, 12, sw) + 14;
            ui_round_rect(x + W - tw - 6, y + 6, tw, 20, 10, rgba(0, 175));
            ui_text(FONT_UI_BOLD, 12, x + W - tw / 2 - 6, y + 9, rgba(C_GOLD, 245), ALIGN_CENTER, sw);
        }
        pip_hit = (SDL_FRect){ cx, cy, cw, chh };
        return;
    }
    // A mini guide: this channel and its neighbours, what's on now (follows the channel you're on)
    if (!G->nch) return;
    const float W = PIP_GW[sz], RH = PIP_GRH[sz]; const int N = G->nch < 5 ? G->nch : 5;
    float x = right - W, y = TOP, H = 34 + N * RH + 8 + (hint ? 24 : 0);
    ui_round_rect(x + 5, y + 8, W, H, 14, rgba(0, 120));
    ui_round_rect_grad(x, y, W, H, 14, rgba(C_INK, 232), rgba(C_INDIGO, 228));
    ui_round_outline(x, y, W, H, 14, 1, rgba(0xFFFFFF, 30));
    char clk[24]; fmt_clock(clk, sizeof(clk), (double)unix_ms(), true);
    ui_text(FONT_MONO, 14, x + 16, y + 10, rgba(C_GOLD, 255), ALIGN_LEFT, "ON NOW");
    ui_text(FONT_MONO, 14, x + W - 16, y + 10, rgba(C_DIM, 255), ALIGN_RIGHT, clk);
    int ci = guide_find_channel(G, cfg.last);
    if (ci < 0) ci = 0;
    if (pip_browse && SDL_GetTicks64() - pip_browse_at > 5000) pip_browse = 0;   // (left alone: back to this channel)
    int sel = ((ci + pip_browse) % G->nch + G->nch) % G->nch;   // the highlighted row, centred
    double now = guide_now_ms();
    float tw = sz == 0 ? 12 : sz == 1 ? 13 : 15, ts = sz == 2 ? 12 : 11, tag = sz == 0 ? 38 : 46;
    for (int k = 0; k < N; k++) {
        int i = ((sel + k - N / 2) % G->nch + G->nch) % G->nch;
        const GuideChannel* c = &G->ch[i];
        float ry = y + 34 + k * RH;
        bool me = i == ci, hl = i == sel;
        if (hl) ui_round_rect(x + 8, ry, W - 16, RH - 4, 8, rgba(C_ROW, 255));
        if (hl && pip_browse) ui_round_outline(x + 8, ry, W - 16, RH - 4, 8, 2, rgba(C_GOLD, 230));
        Rgba col = ui_parse_color(c->color, C_ROW);
        ui_round_rect(x + 14, ry + 4, tag, RH - 12, 6, col);
        ui_text(FONT_VCR, RH > 34 ? 22 : 18, x + 14 + tag / 2, ry + (RH > 34 ? 6 : 5), ui_text_on(col), ALIGN_CENTER, dtag(c->dial));
        const GuideEntry* e = guide_entry_at(G, i, now);
        char t[200]; snprintf(t, sizeof(t), "%s%s", me && pip_browse ? "\xE2\x96\xB6 " : "", e ? e->title : c->name);
        float tx = x + 22 + tag;
        ui_text_fit(FONT_UI_BOLD, (int)tw, tx, ry + 2, rgba(C_TEXT, hl || me ? 255 : 215), ALIGN_LEFT, W - (tx - x) - 34, t);
        ui_text_fit(FONT_UI, (int)ts, tx, ry + RH * 0.5f + 1, rgba(C_DIM, 230), ALIGN_LEFT, W - (tx - x) - 34, c->name);
        if (c->watching > 0) { char v[16]; snprintf(v, sizeof(v), "%d", c->watching); ui_text(FONT_MONO, 12, x + W - 18, ry + RH / 2 - 8, rgba(C_DIM, 230), ALIGN_RIGHT, v); }
    }
    if (hint) {
        char sw[120];
        if (pip_browse) snprintf(sw, sizeof(sw), "%s watch it  \xC2\xB7  %s \xE2\x97\x80\xE2\x96\xB6 mode", in_label(A_LAST), in_pad_mode() ? "R" : "Shift");
        else snprintf(sw, sizeof(sw), "%s \xE2\x96\xB2\xE2\x96\xBC browse  \xE2\x97\x80\xE2\x96\xB6 mode", in_pad_mode() ? "R" : "Shift");
        ui_text_fit(FONT_UI, 13, x + W / 2, y + H - 28, rgba(C_GOLD, 235), ALIGN_CENTER, W - 16, sw);
    }
    pip_hit = (SDL_FRect){ x, y, W, H };
}

static void draw_frame(void) {
    uint64_t now = SDL_GetTicks64();
    SDL_SetRenderDrawColor(ren, 0, 0, 0, 255);
    SDL_RenderClear(ren);
    extern bool app_sleeping(void);
    if (app_sleeping()) { draw_sleeping(); return; }
    int vw = zoomed ? VIEW_FULL : active_view();
    bool room = view_is_room(vw) && tv_tex && view_available(vw, ren);
    bool set = view_is_frame(vw) && tv_tex;
    bool book = room && gui.open && cfg.room_guide == 1;
    if (gui.open && !book) {                                     // (a room can show the guide as a TV-guide book)
        gui_set_tv_mode(false);
        gui_draw(&gui, G, cfg.last, guide_now_ms(), draw_pip, guide_status());
        if (wm.open) draw_watch_menu();                      // (favorite / hide, for the highlighted program)
        if (toast_until > now && toast_ch < 0) draw_bulletin_at(toast_text, 606);
        if (dp_state() == DP_ERROR && dp_message()[0]) draw_bulletin(dp_message());
        shown_view = VIEW_FULL;
        return;
    }
    const DpProgram* p = dp_program();
    Chan c = cur_chan();
    if (p && p->seq != seen_program_seq) {                          // a new program: show the banner
        seen_program_seq = p->seq;
        if (banner_until < now + 7000) banner_until = now + 7000;
    }
    bool has_video = dp_has_video();
    DpState st = dp_state();
    bool playing = st == DP_PLAYING;
    // "Sound only" only after 2 s of playing with no picture: on the Switch the first frame can
    // trail the first sound by a moment, which flashed the card on almost every tune.
    static uint64_t no_video_since;
    if (has_video || !playing) no_video_since = 0;
    else if (!no_video_since) no_video_since = now;
    // On a set or in a room, the TV's picture (and its own on-screen display, the banner and the
    // captions) is drawn into tv_tex first; then the set goes around it, or the room warps it
    // onto its TV. A set's screen is 4:3: a wider picture gets bars top and bottom inside it.
    SDL_Rect crop = { 0, 0, UI_W, UI_H };
    int fw_, fh_; float asp_ = 16.0f / 9;
    bool four3 = has_video && dp_frame(&fw_, &fh_, &asp_) && asp_ < 1.45f;
    shown_view = room || set ? vw : VIEW_FULL;
    bool guide_on_tv = false;                                    // (the guide went back to full screen / the book)
    (void)four3;
    if (set || room) crop = (SDL_Rect){ 160, 0, 960, 720 };     // the TV's 4:3 screen
    pic_cover = room;                                            // a room's TV: the picture fills its screen
    pic_era = (room || set) ? view_osd_style(vw) : -1;
#ifdef __SWITCH__
    const bool swaps_known = true;    // (Switch 860fab6 screenshots: every set and room swapped red and blue)
#else
    const bool swaps_known = false;
#endif
    dp_want_rgb((room || set) && (cfg.yuv_rgb == 1 || (cfg.yuv_rgb < 0 && (yuv_swaps || swaps_known))));
    { float target = ((atoi(c.dial[0] ? c.dial : "2") - 2) % 12) * (float)M_PI / 6;   // the knob / dial follows the channel
      if (knob.which != VT_KNOB_CH) ch_turn += remainderf(target - ch_turn, 2 * (float)M_PI) * 0.3f; }
    if (room || set) {
        SDL_SetRenderTarget(ren, tv_tex);
        SDL_SetRenderDrawColor(ren, 0, 0, 0, 255);
        SDL_RenderClear(ren);
    }
    SDL_FRect area = { (float)crop.x, (float)crop.y, (float)crop.w, (float)crop.h };
    if (guide_on_tv) {
        gui_set_tv_mode(true);
        gui_draw(&gui, G, cfg.last, guide_now_ms(), NULL, guide_status());
    } else {
        if (has_video) draw_picture_in(&area);
        else if (p && is_break(p) && (playing || st == DP_BUFFERING)) draw_break(p, &c);
        else if (p && playing && now - tune_at > 4000 && no_video_since && now - no_video_since > 2000) draw_sound_only();
        else if (bridge_tex) {                                   // a swap: the corner's picture, big, until the main one plays
            float dw = area.w, dh = area.w / bridge_asp;
            if (dh > area.h) { dh = area.h; dw = area.h * bridge_asp; }
            ui_rect(area.x, area.y, area.w, area.h, rgba(0, 255));
            SDL_FRect d = { area.x + (area.w - dw) / 2, area.y + (area.h - dh) / 2, dw, dh };
            SDL_RenderCopyF(ren, bridge_tex, NULL, &d);
        }
        else draw_tuning();
        if (now < snow_until && has_video) ui_snow(0, 0, UI_W, UI_H, 235);   // channels flicking past
    }
    { float ls; int look = pic_look(&ls); if (look) ui_crt_style((float)crop.x, 0, (float)crop.w, UI_H, look, ls); }
    pic_era = -1; pic_cover = false;
    if (!room && !set && !menu_is_open()) draw_reactions();   // (the menu is see-through: keep what's under it plain)
    if (has_video && playing && banner_until > now + 7000) banner_until = now + 4000;   // picture is up: trim
    if (!guide_on_tv) draw_tv_osd(&c, (float)crop.x, view_osd_style(room || set ? vw : VIEW_FULL), now);
    float b_alpha = banner_until > now ? 1.0f : (now - banner_until < 400 ? 1.0f - (now - banner_until) / 400.0f : 0);
    if (guide_on_tv || menu_is_open()) b_alpha = 0;
    if (room || set) {
        // The banner and captions go on the TV too: drawn full size into ovl_tex, then shrunk
        // into the bottom of the screen (a 4:3 screen: three quarters size).
        bool caps = cfg.captions && p && !is_break(p) && playing;
        bool cr = crawl_showing() && !menu_is_open();
        crawl_y_at = b_alpha > 0 ? UI_H - 92 - 118 - 64.0f : UI_H - 126.0f;
        if ((b_alpha > 0 || caps || cr) && !ovl_tex) ovl_tex = SDL_CreateTexture(ren, ui_target_format(), SDL_TEXTUREACCESS_TARGET, UI_W, UI_H);
        if ((b_alpha > 0 || caps || cr) && ovl_tex) {
            SDL_SetRenderTarget(ren, ovl_tex);
            SDL_SetTextureBlendMode(ovl_tex, SDL_BLENDMODE_BLEND);
            SDL_SetRenderDrawColor(ren, 0, 0, 0, 0);
            SDL_RenderClear(ren);
            on_tv_layer = true;
            draw_lower_third(p, &c, b_alpha);
            draw_captions(cr ? CRAWL_Y - 8 : b_alpha > 0 ? UI_H - 92 - 118 - 14 : UI_H - 60);
            if (cr) draw_crawl(UI_W);
            on_tv_layer = false;
            live_hit[0].w = 0;                                      // (the GO LIVE chip isn't where it was drawn)
            SDL_SetRenderTarget(ren, tv_tex);
            float sc = (float)crop.w / UI_W;
            SDL_FRect d = { (float)crop.x, crop.y + crop.h - UI_H * sc, crop.w, UI_H * sc };
            SDL_RenderCopyF(ren, ovl_tex, NULL, &d);
        }
        SDL_SetRenderTarget(ren, NULL);
        ViewState vs = { c.dial, dp_muted() ? 0 : dp_volume() / 2, ch_turn, digits, spelunk_at, set_press.what, set_press.num, set_press.at };
        if (set) {
            SDL_RenderCopy(ren, tv_tex, NULL, NULL);
            view_draw(vw, ren, NULL, &crop, &vs);
        } else room_draw_zoomed(vw, &crop, &vs, now);
        if ((room || set) && !menu_is_open()) draw_reactions();
    }
    live_hit[1].w = 0;
    double lag = behind_ms();
    if (dp_paused() && now >= osd_until && !menu_is_open()) {          // paused: how far behind, and the way back
        char lg[24], t[96]; fmt_lag(lg, sizeof(lg), dp_live_lag_ms());
        snprintf(t, sizeof(t), "%s%s behind live", dp_paused() ? "PAUSED \xC2\xB7 " : "", lg);
        float tw = ui_text_width(FONT_UI_BOLD, 16, t);
        const char* go = "GO LIVE \xE2\x80\xBA";
        float gw = ui_text_width(FONT_UI_BOLD, 15, go) + 22;
        float w = tw + gw + 44, x = UI_W - 40 - w, y = dp_paused() ? 172 : 32;
        ui_round_rect(x, y, w, 40, 20, rgba(C_INK, 215));
        ui_round_outline(x, y, w, 40, 20, 1, rgba(0xFFFFFF, 30));
        ui_round_rect(x + 14, y + 15, 10, 10, 5, rgba(0x8899AA, 255));
        ui_text(FONT_UI_BOLD, 16, x + 32, y + 10, rgba(C_TEXT, 255), ALIGN_LEFT, t);
        ui_round_rect(x + w - gw - 6, y + 6, gw, 28, 14, rgba(C_RED, 255));
        ui_text(FONT_UI_BOLD, 15, x + w - 6 - gw / 2, y + 11, rgba(0xFFFFFF, 255), ALIGN_CENTER, go);
        live_hit[1] = (SDL_FRect){ x, y, w, 40 };
    }
    if (!room && !set && !menu_is_open()) {
        draw_lower_third(p, &c, b_alpha);
        bool cr = crawl_showing();
        crawl_y_at = b_alpha > 0 ? UI_H - 92 - 118 - 64.0f : UI_H - 126.0f;
        draw_captions(cr ? CRAWL_Y - 8 : b_alpha > 0 ? UI_H - 92 - 118 - 14 : UI_H - 96);   // (above the banner / the crawl)
        if (cr) draw_crawl(chat_ui.open ? CHAT_X - 8 : UI_W);
    }
    crawl_tick(now, menu_is_open() || gui.open);
    static bool was_book;
    if (was_book && !book) play_sfx(SFX_BOOK);                // put it down
    was_book = book;
    book_shown = false;
    if (!book) book_prewarm(now);
    if (book) { draw_book(now); if (menu_is_open()) draw_menu(); return; }
    const char* n = dp_notice();
    if (toast_until > now && !menu_is_open()) draw_bulletin(toast_text);
    else if (n) draw_bulletin(n);
    else if (st == DP_ERROR && dp_message()[0]) draw_bulletin(dp_message());
    if (!menu_is_open() && !wm.open) draw_pip_corner(); else pip_hit.w = 0;
    draw_chat();
    float h_alpha = hints_until > now ? 1.0f : (now - hints_until < 500 ? 1.0f - (now - hints_until) / 500.0f : 0);
    if (wm.open && !menu_is_open()) draw_watch_menu();
    else if (!menu_is_open() && !pk.open) draw_hints(h_alpha);
    else draw_menu();
}


// ---------------------------------------------------------------- the TV-guide book (in a room)
// In a room the guide is a printed TV-listings book you lift into view: two pages, six channels
// a page, what's on at the highlighted time and what's next. It shares the guide's state (gui):
// up / down pick a channel, left / right go later / earlier, A watches, B puts it down.
#define BOOK_ROWS 6
static SDL_Texture* book_tex;
static SDL_FRect book_row_hit[2 * BOOK_ROWS]; static int book_row_ch[2 * BOOK_ROWS];
static float book_dy;                   // how far the book is from its place (slides up when opened)
static const GuideEntry* book_entry(int ch, double t, const GuideEntry** next) {
    const GuideChannel* gc = &G->ch[ch];
    const GuideEntry* on = NULL; *next = NULL;
    for (int k = 0; k < gc->count; k++) {
        const GuideEntry* e = &G->ent[gc->first + k];
        if (t >= e->start_ms && t < e->start_ms + e->len_ms) on = e;
        else if (e->start_ms > t) { *next = e; break; }
    }
    return on;
}
static void book_page(float x, float y, float w, int base, int page, double t) {
    for (int r = 0; r < BOOK_ROWS; r++) {
        int ch = base + page * BOOK_ROWS + r, slot = page * BOOK_ROWS + r;
        book_row_ch[slot] = -1; book_row_hit[slot].w = 0;
        if (ch >= G->nch) continue;
        float ry = y + r * 80;
        book_row_ch[slot] = ch;
        book_row_hit[slot] = (SDL_FRect){ x, ry, w, 78 };
        if (ch == gui.sel) {                                                     // a highlighter stroke
            ui_round_rect(x - 8, ry + 2, w + 12, 74, 10, rgba(0xFFE45C, 150));
            ui_round_rect(x - 4, ry + 6, w + 2, 66, 8, rgba(0xFFE45C, 90));
        }
        ui_round_rect(x, ry + 12, 56, 52, 6, rgba(0x1A1A1A, 255));
        ui_text(FONT_UI_BOLD, 28, x + 28, ry + 21, rgba(0xF6F0E0, 255), ALIGN_CENTER, dtag(G->ch[ch].dial));
        const GuideEntry* nx; const GuideEntry* on = book_entry(ch, t, &nx);
        char ln[200];
        snprintf(ln, sizeof(ln), "%s%s%s", on ? on->title : "Station break", on && on->year[0] ? "  " : "", on && on->year[0] ? on->year : "");
        ui_text_fit(FONT_UI_BOLD, 21, x + 76, ry + 10, rgba(0x1A1610, 255), ALIGN_LEFT, w - 84, ln);
        float nw = ui_text_fit(FONT_UI_BOLD, 15, x + 76, ry + 42, rgba(0x8A2016, 255), ALIGN_LEFT, 150, G->ch[ch].name);
        if (nx) {
            char hm[16]; fmt_clock(hm, sizeof(hm), nx->start_ms - guide_now_ms() + (double)unix_ms(), false);
            snprintf(ln, sizeof(ln), "\xC2\xB7  %s  %s", hm, nx->title);
            ui_text_fit(FONT_UI, 15, x + 84 + nw, ry + 42, rgba(0x5A4E3A, 255), ALIGN_LEFT, w - 92 - nw, ln);
        }
        ui_rect(x, ry + 77, w, 1, rgba(0x8A7A5A, 90));
    }
}
// The book's spread is painted into book_tex only when what's on it changes (a page, the pick,
// the time): text is the slow part, so it's also painted ahead of time while you watch in a
// room (book_prewarm), and opening the book the first time is instant. Turning to another
// spread keeps the old one (book_old) and turns a page between them, with a paper sound.
#define BOOK_X 112
#define BOOK_Y 64
#define BOOK_W 1056
#define BOOK_H 610
static SDL_Texture* book_old, *book_view, *paper_tex;
static struct { int base, sel, nch; long tmin; bool dirty; } book_key = { -1, -1, -1, -1, true };
static struct { int dir; uint64_t at; } book_turn;
static int book_base_shown = -1;
// Paper: a grain of fibres and specks, multiplied over the pages.
static void make_paper(void) {
    if (paper_tex) return;
    SDL_Surface* s = SDL_CreateRGBSurfaceWithFormat(0, 256, 256, 32, SDL_PIXELFORMAT_RGBA32);
    if (!s) return;
    uint32_t rs = 0x2545F491;
    #define PRND() (rs ^= rs << 13, rs ^= rs >> 17, rs ^= rs << 5, (rs & 0xFFFF) / 65535.0f)
    float* f = calloc(256 * 256, sizeof(float));
    if (!f) { SDL_FreeSurface(s); return; }
    for (int i = 0; i < 256 * 256; i++) f[i] = PRND() * 0.5f;
    for (int k = 0; k < 260; k++) {                               // fibres: short faint strokes, mostly sideways
        float x = PRND() * 256, y = PRND() * 256, a = (PRND() - 0.5f) * 0.9f, len = 6 + PRND() * 22, v = 0.25f + PRND() * 0.5f;
        for (float t = 0; t < len; t += 0.7f) { int xi = ((int)(x + cosf(a) * t) + 256) & 255, yi = ((int)(y + sinf(a) * t) + 256) & 255; f[yi * 256 + xi] += v; }
    }
    uint8_t* p = s->pixels;
    for (int y = 0; y < 256; y++) for (int x = 0; x < 256; x++) {
        float v = f[y * 256 + x], spk = PRND() < 0.0015f ? 40 : 0;
        int c = 255 - (int)(v * 7) - (int)spk;
        if (c < 215) c = 215;
        uint8_t* q = p + y * s->pitch + x * 4;
        q[0] = (uint8_t)c; q[1] = (uint8_t)(c - 2 > 0 ? c - 2 : 0); q[2] = (uint8_t)(c - 7 > 0 ? c - 7 : 0); q[3] = 255;
    }
    #undef PRND
    free(f);
    paper_tex = SDL_CreateTextureFromSurface(ren, s);
    SDL_FreeSurface(s);
    if (paper_tex) SDL_SetTextureBlendMode(paper_tex, SDL_BLENDMODE_MOD);
}
static void paper_over(float x, float y, float w, float h) {
    if (!paper_tex) return;
    for (float ty = y; ty < y + h; ty += 256) for (float tx = x; tx < x + w; tx += 256) {
        float cw = fminf(256, x + w - tx), ch = fminf(256, y + h - ty);
        SDL_Rect sr = { 0, 0, (int)cw, (int)ch }; SDL_FRect d = { tx, ty, cw, ch };
        SDL_RenderCopyF(ren, paper_tex, &sr, &d);
    }
}
// One page: cream paper, darker and warmer toward its outer edge (age), the curve into the spine.
static void book_sheet(float x, float y, float w, float h, bool left) {
    ui_rect(x, y, w, h, rgba(left ? 0xF2E9D3 : 0xF4ECD7, 255));
    for (int i = 0; i < 40; i++) {                                // yellowed toward the outer edge
        float a = 1 - i / 40.0f; a *= a;
        ui_rect(left ? x + i : x + w - 1 - i, y, 1, h, rgba(0xC9A86A, (uint8_t)(70 * a)));
    }
    for (int i = 0; i < 18; i++) {                                // and a little along top and bottom
        float a = 1 - i / 18.0f; a *= a;
        ui_rect(x, y + i, w, 1, rgba(0xC9A86A, (uint8_t)(40 * a)));
        ui_rect(x, y + h - 1 - i, w, 1, rgba(0xC9A86A, (uint8_t)(50 * a)));
    }
    for (int i = 0; i < 34; i++) {                                // the paper curving down into the spine
        float a = 1 - i / 34.0f; a = a * a * a;
        ui_rect(left ? x + w - 1 - i : x + i, y, 1, h, rgba(0x5A4A2A, (uint8_t)((left ? 110 : 85) * a)));
    }
    paper_over(x, y, w, h);
}
// Paints the spread holding channel `sel` (at time t) into `target`.
static void book_paint(SDL_Texture* target, int sel, double t) {
    SDL_Texture* prev = SDL_GetRenderTarget(ren);
    SDL_SetRenderTarget(ren, target);
    SDL_SetTextureBlendMode(target, SDL_BLENDMODE_BLEND);
    SDL_SetRenderDrawColor(ren, 0, 0, 0, 0);
    SDL_RenderClear(ren);
    make_paper();
    float bx = BOOK_X, by = BOOK_Y, bw = BOOK_W, bh = BOOK_H;
    ui_round_rect(bx + 10, by + 14, bw, bh, 10, rgba(0x000000, 90));            // its shadow
    for (int i = 5; i >= 1; i--) {                                              // the page block's edges (thicker toward the outside)
        ui_round_rect(bx - i * 1.4f, by + i * 2, bw + i * 2.8f, bh, 6, rgba(i & 1 ? 0xD4C8A8 : 0xEDE3C6, 255));
        ui_rect(bx - i * 1.4f, by + bh - 2 + i * 2, bw + i * 2.8f, 1, rgba(0xA8996F, 140));
    }
    book_sheet(bx, by, bw / 2, bh, true);
    book_sheet(bx + bw / 2, by, bw / 2, bh, false);
    int sel_save = gui.sel; gui.sel = sel;                                      // (book_page highlights gui.sel)
    char when[64], hm[16];
    fmt_clock(hm, sizeof(hm), t - guide_now_ms() + (double)unix_ms(), true);
    bool live = fabs(t - guide_now_ms()) < 60000;
    snprintf(when, sizeof(when), "%s %s", live ? "ON NOW" : "AT", hm);
    ui_rect(bx + 34, by + 26, 250, 44, rgba(0xC8201A, 235));                     // the masthead (ink on paper: a touch see-through)
    ui_text(FONT_UI_BOLD, 30, bx + 46, by + 30, rgba(0xFFF8EC, 255), ALIGN_LEFT, "SPELUNKR");
    ui_text(FONT_UI_BOLD, 15, bx + 296, by + 40, rgba(0x8A2016, 235), ALIGN_LEFT, "TV LISTINGS");
    ui_text(FONT_UI_BOLD, 24, bx + bw - 40, by + 32, rgba(0x1A1610, 235), ALIGN_RIGHT, when);
    ui_rect(bx + 34, by + 82, bw / 2 - 68, 2, rgba(0x1A1610, 190));
    ui_rect(bx + 34, by + 86, bw / 2 - 68, 1, rgba(0x1A1610, 120));
    ui_rect(bx + bw / 2 + 34, by + 82, bw / 2 - 68, 2, rgba(0x1A1610, 190));
    ui_rect(bx + bw / 2 + 34, by + 86, bw / 2 - 68, 1, rgba(0x1A1610, 120));
    int base = G->nch ? (sel / (2 * BOOK_ROWS)) * (2 * BOOK_ROWS) : 0;
    if (G->nch) {
        book_page(bx + 40, by + 96, bw / 2 - 80, base, 0, t);
        book_page(bx + bw / 2 + 40, by + 96, bw / 2 - 80, base, 1, t);
    } else ui_text(FONT_UI_BOLD, 22, bx + bw / 4, by + 300, rgba(0x5A4E3A, 255), ALIGN_CENTER, "Listings are on their way...");
    gui.sel = sel_save;
    char pg[48]; snprintf(pg, sizeof(pg), "%d", base / (2 * BOOK_ROWS) * 2 + 1);
    ui_text(FONT_UI, 14, bx + 40, by + bh - 30, rgba(0x7A6A4A, 255), ALIGN_LEFT, pg);
    snprintf(pg, sizeof(pg), "%d", base / (2 * BOOK_ROWS) * 2 + 2);
    ui_text(FONT_UI, 14, bx + bw - 40, by + bh - 30, rgba(0x7A6A4A, 255), ALIGN_RIGHT, pg);
    ui_text(FONT_UI, 14, bx + bw / 2, by + bh - 30, rgba(0x7A6A4A, 255), ALIGN_CENTER, "\xE2\x96\xB2\xE2\x96\xBC choose  \xC2\xB7  A watch  \xC2\xB7  \xE2\x97\x80\xE2\x96\xB6 earlier / later  \xC2\xB7  B put it down");
    SDL_SetRenderTarget(ren, prev);
}
static bool book_textures(void) {
    if (!book_tex) book_tex = SDL_CreateTexture(ren, ui_target_format(), SDL_TEXTUREACCESS_TARGET, UI_W, UI_H);
    if (!book_old) book_old = SDL_CreateTexture(ren, ui_target_format(), SDL_TEXTUREACCESS_TARGET, UI_W, UI_H);
    if (!book_view) book_view = SDL_CreateTexture(ren, ui_target_format(), SDL_TEXTUREACCESS_TARGET, UI_W, UI_H);
    return book_tex && book_old && book_view;
}
// Repaints book_tex if what it shows changed; returns the spread's first channel.
static int book_update(int sel, double t) {
    int base = G->nch ? (sel / (2 * BOOK_ROWS)) * (2 * BOOK_ROWS) : 0;
    long tm = (long)(t / 60000);
    if (book_key.dirty || book_key.base != base || book_key.sel != sel || book_key.tmin != tm || book_key.nch != G->nch) {
        extern unsigned ui_dbg_deferred;
        unsigned before = ui_dbg_deferred;
        book_paint(book_tex, sel, t);
        book_key.base = base; book_key.sel = sel; book_key.tmin = tm; book_key.nch = G->nch;
        book_key.dirty = ui_dbg_deferred != before;                 // (text still coming: paint again next frame)
    }
    return base;
}
// Watching in a room with the book on: paint it now, so it opens instantly.
static void book_prewarm(uint64_t now) {
    static uint64_t next;
    if (gui.open || now < next || cfg.room_guide != 1 || !G || !G->nch || !in_room_now()) return;
    next = now + (book_key.dirty ? 250 : 2000);
    if (!book_textures()) return;
    int sel = guide_find_channel(G, cfg.last); if (sel < 0) sel = 0;
    book_update(sel, guide_now_ms());
    book_base_shown = -1;
}
// The turning page: a strip mesh hinged at the spine. Its front is the old spread's page, its
// back the new spread's; it lifts off the paper, foreshortens and darkens as it goes over.
static void book_turn_page(float k, int dir) {
    const float sx = BOOK_X + BOOK_W / 2.0f, pw = BOOK_W / 2.0f, y0 = BOOK_Y, ph = BOOK_H;
    float a = k * (float)M_PI;                                     // 0 flat .. pi over on the other side
    float side = dir > 0 ? 1 : -1;                                // which side the page starts on
    enum { N = 24 };
    float X[N + 1], YT[N + 1], YB[N + 1], C[N + 1], ANG[N + 1];
    float sa = sinf(a), ca = cosf(a);
    for (int i = 0; i <= N; i++) {
        float u = (float)i / N;                                   // 0 at the spine .. 1 at the page's edge
        float ang = a + sa * 0.30f * u * u;                       // the free edge leads: the page bends as it turns
        float lift = sinf(ang) * u;                               // up off the paper, toward you: a little bigger
        float grow = 1 + 0.06f * lift;
        X[i] = sx + side * pw * u * cosf(ang);
        YT[i] = y0 - ph * (grow - 1) / 2 - 6 * lift; YB[i] = y0 + ph * grow - ph * (grow - 1) / 2 - 6 * lift;
        C[i] = 255 * (0.62f + 0.38f * fabsf(cosf(ang)));
        ANG[i] = ang;
    }
    // its shadow on the page underneath, strongest when it's up off the paper
    float edge = sx + side * pw * ca;
    for (int i = 0; i < 40; i++) {
        float al = (1 - i / 40.0f); al = al * al * 60 * sa;
        ui_rect(ca > 0 ? edge + side * i : edge - side * i, y0, 1, ph, rgba(0x000000, (uint8_t)al));
    }
    // Each strip shows whichever face is toward you: the old spread's page (front) until it's
    // past upright, then the back of the sheet - the new spread's page on the other side.
    for (int face = 0; face < 2; face++) {
        SDL_Vertex v[N * 4]; int idx[N * 6], nv = 0, ni = 0;
        for (int i = 0; i < N; i++) {
            bool front = cosf((ANG[i] + ANG[i + 1]) / 2) > 0;
            if (front != (face == 0)) continue;
            for (int j = 0; j < 2; j++) {
                float u = (float)(i + j) / N;
                float tu = front ? sx + side * u * pw : sx - side * u * pw;
                uint8_t c = (uint8_t)C[i + j];
                v[nv + j * 2] = (SDL_Vertex){ { X[i + j], YT[i + j] }, { c, c, c, 255 }, { tu / UI_W, y0 / UI_H } };
                v[nv + j * 2 + 1] = (SDL_Vertex){ { X[i + j], YB[i + j] }, { c, c, c, 255 }, { tu / UI_W, (y0 + ph) / UI_H } };
            }
            int q[6] = { 0, 1, 2, 1, 3, 2 };
            for (int m = 0; m < 6; m++) idx[ni++] = nv + q[m];
            nv += 4;
        }
        if (ni) SDL_RenderGeometry(ren, face == 0 ? book_old : book_tex, v, nv, idx, ni);
    }
}
static void draw_book(uint64_t now) {
    float k = (float)(now - gui.opened_at) / 320.0f; if (k > 1) k = 1;
    static uint64_t last_drawn;
    if (now - last_drawn > 250) { play_sfx(SFX_BOOK); book_base_shown = -1; book_turn.at = 0; }   // just opened
    last_drawn = now;
    k = 1 - (1 - k) * (1 - k) * (1 - k);
    book_dy = (1 - k) * 640 + book_lower;                                       // (the right stick lowers it to see the TV)
    ui_rect(0, 0, UI_W, UI_H, rgba(0x000000, (uint8_t)(110 * k * (1 - 0.8f * book_lower / BOOK_LOWER_MAX))));   // looking down at the book
    if (!book_textures()) return;
    double t = gui.sel_t > 0 ? gui.sel_t : guide_now_ms();
    // A new spread: keep the old one to turn a page from it.
    int want = G->nch ? (gui.sel / (2 * BOOK_ROWS)) * (2 * BOOK_ROWS) : 0;
    if (book_base_shown >= 0 && want != book_base_shown && book_key.base == book_base_shown) {
        SDL_Texture* tmp = book_old; book_old = book_tex; book_tex = tmp;
        book_key.dirty = true;
        book_turn.dir = want > book_base_shown ? +1 : -1; book_turn.at = now;
        play_sfx(SFX_PAGE);
    }
    int base = book_update(gui.sel, t);
    book_base_shown = base;
    // The spread (and a page turning over it) into book_view, then held a little crooked.
    SDL_Texture* prev = SDL_GetRenderTarget(ren);
    SDL_SetRenderTarget(ren, book_view);
    SDL_SetTextureBlendMode(book_view, SDL_BLENDMODE_BLEND);
    SDL_SetRenderDrawColor(ren, 0, 0, 0, 0);
    SDL_RenderClear(ren);
    float tk = book_turn.at ? (now - book_turn.at) / 520.0f : 2;
    SDL_RenderCopy(ren, book_tex, NULL, NULL);
    if (tk < 1) {
        float e = tk < 0.5f ? 2 * tk * tk : 1 - 2 * (1 - tk) * (1 - tk);   // ease in and out
        int sx = BOOK_X + BOOK_W / 2;                                      // the old page the turning one lands on stays till it's covered
        SDL_Rect keep = book_turn.dir > 0 ? (SDL_Rect){ 0, 0, sx, UI_H } : (SDL_Rect){ sx, 0, UI_W - sx, UI_H };
        SDL_RenderCopy(ren, book_old, &keep, &keep);
        book_turn_page(e, book_turn.dir);
    } else book_turn.at = 0;
    ui_ellipse(BOOK_X + 70, BOOK_Y + BOOK_H + 12, 46, 30, rgba(0xD9A882, 255));               // our thumbs, holding it
    ui_ellipse(BOOK_X + 70, BOOK_Y + BOOK_H + 4, 30, 16, rgba(0xF0C8A8, 200));
    ui_ellipse(BOOK_X + BOOK_W - 70, BOOK_Y + BOOK_H + 12, 46, 30, rgba(0xD9A882, 255));
    ui_ellipse(BOOK_X + BOOK_W - 70, BOOK_Y + BOOK_H + 4, 30, 16, rgba(0xF0C8A8, 200));
    SDL_SetRenderTarget(ren, prev);
    SDL_FRect d = { 0, book_dy, UI_W, UI_H };
    SDL_FPoint c = { UI_W / 2.0f, UI_H / 2.0f };
    SDL_RenderCopyExF(ren, book_view, NULL, &d, -1.2 * k, &c, SDL_FLIP_NONE);   // held a little crooked
    // (row hit boxes: where book_page put them, moved with the book)
    for (int i = 0; i < 2 * BOOK_ROWS; i++) book_row_hit[i].y = BOOK_Y + 96 + (i % BOOK_ROWS) * 80 + book_dy;
    book_shown = true;
}
// A click / tap on the book: a row picks that channel, the picked one watches it, off it closes.
static void book_click(float x, float y) {
    for (int i = 0; i < 2 * BOOK_ROWS; i++)
        if (book_row_ch[i] >= 0 && hit(&book_row_hit[i], x, y)) {
            int ch = book_row_ch[i];
            if (ch == gui.sel) { char id[64]; snprintf(id, sizeof(id), "%s", G->ch[ch].id); gui.open = false; if (strcmp(id, cfg.last)) tune(id); }
            else gui.sel = ch;
            return;
        }
    if (x < BOOK_X || x > BOOK_X + BOOK_W || y < BOOK_Y + book_dy) gui.open = false;
}

// ---------------------------------------------------------------- menu (Esc / controller Select)
// Three pages like the 3DS Settings: PICTURE, SOUND, APP. Up/Down choose, Left/Right change,
// Enter changes or opens, Tab / shoulder buttons switch pages, Esc goes back. The picture keeps
// playing behind it. Cards: 2 about, 3 controls editor, 4 favorite shows.

enum { M_LOOK, M_VIEW, M_ROOM, M_ZOOM, M_ERA, M_RGUIDE, M_DIM, M_FULL, M_CLOCK, M_HINTS, M_REACTS, M_SCROLL,           // PICTURE
       M_VOL, M_MUTE, M_SYNC, M_AUTOVOL, M_MUZAK, M_STATIC, M_SFX, M_CAPS,      // SOUND
       M_SLEEP, M_START, M_PROFILES, M_MINE, M_LINK, M_FAVS, M_HELP, M_LOGS, M_SCENES, M_ABOUT, M_QUIT,   // APP (rows up to M_START have < > values)
       M_LOCK, M_UPDATES, M_STATS, M_TIPS, M_PIP, M_PIPSIZE,
       M_N };
// Five pages, seven rows at most (Switch de2172a: three crowded pages had text running into
// itself). Kids' profiles need the PIN for CHANNELS and APP (pages >= PG_LOCKED).
#define NPAGES 5
#define PG_LOCKED 3
static const char* PAGE_NAMES[NPAGES] = { "PICTURE", "SOUND", "SCREEN", "CHANNELS", "APP" };
#ifdef __SWITCH__
// No windows and no file browser on the Switch: Fullscreen and Open logs are hidden.
static const int PAGES[NPAGES][14] = {
    { M_VIEW, M_ROOM, M_ZOOM, M_LOOK, M_ERA, M_DIM, -1 },
    { M_VOL, M_MUTE, M_SYNC, M_AUTOVOL, M_MUZAK, M_STATIC, M_SFX, -1 },
    { M_CAPS, M_CLOCK, M_HINTS, M_REACTS, M_SCROLL, M_RGUIDE, -1 },
    { M_PROFILES, M_MINE, M_FAVS, M_START, M_SLEEP, M_PIP, M_PIPSIZE, M_LOCK, -1 },
    { M_LINK, M_HELP, M_UPDATES, M_STATS, M_TIPS, M_ABOUT, M_QUIT, -1 },
};
#else
static const int PAGES[NPAGES][14] = {
    { M_VIEW, M_ROOM, M_ZOOM, M_LOOK, M_ERA, M_DIM, M_FULL, -1 },
    { M_VOL, M_MUTE, M_SYNC, M_AUTOVOL, M_MUZAK, M_STATIC, M_SFX, -1 },
    { M_CAPS, M_CLOCK, M_HINTS, M_REACTS, M_SCROLL, M_RGUIDE, M_SCENES, -1 },
    { M_PROFILES, M_MINE, M_FAVS, M_START, M_SLEEP, M_PIP, M_PIPSIZE, M_LOCK, -1 },
    { M_LINK, M_HELP, M_UPDATES, M_STATS, M_TIPS, M_ABOUT, M_QUIT, -1 },
};
#endif
static const int SLEEP_MIN[] = { 0, 15, 30, 45, 60, 90, 120 };
#define N_SLEEP ((int)(sizeof(SLEEP_MIN) / sizeof(SLEEP_MIN[0])))

static struct {
    bool open;
    int  page, row;
    int  card;          // 0 none, 2 about, 12 stats, 13 tips, 14 updates, 3 controls, 4 favorites, 5 profiles (6 one profile, 7 its channels, 8 PIN, 9 name), 10 my channels
    uint64_t opened_at;
    int  ed_row, ed_col, ed_capture;   // controls editor: row (A_N = reset), column 0 key / 1 button, capturing 1 key / 2 button
    uint64_t ed_capture_at;
    int  fav_row;
    // profiles
    bool picker;        // card 5 as "Who's watching?" at launch
    bool unlocked;      // the PIN was given since the menu opened (kid profile)
    int  pf_row, pf_sel, pf_act, ch_row;
    int  pin_for, pin_next, pin_page;         // what the PIN unlocks / sets (PIN_*), then which card
    char pin[8], pin_first[8];
    int  pin_key;                   // keypad cursor 0..11
    uint64_t pin_bad_until;
    char name[MINE_NAME];           // rename (PC typing)
    int  name_for;                  // ... a profile (0) or one of my channels (1)
    int  my_ch, my_row, my_armed;
    int  tour_page; bool tour_first; uint64_t tour_at;   // card 13, the welcome tour: page, opened at first run (closes the menu too), page turned at
    int  ln_row; bool ln_armed;     // card 11, the 3DS remote: row, "forget" pressed once   // card 10 my channels: -1 the channel list / a channel's programs, row, delete pressed once (row+1)
} menu;
enum { PIN_APP = 1, PIN_SET, PIN_SET2 };
static int sleep_choice;            // index into SLEEP_MIN
static uint64_t sleep_at;           // ticks when the sleep timer fires (0 = off)
static bool sleeping;               // the timer fired: playback stopped until a key is pressed
static bool quit_requested;
#define PAD_REPEAT 0x52                                     // marks a controller event we re-sent for hold-to-repeat
static struct { bool on; SDL_Event ev; uint64_t next; } held;
static char logs_dir[700];

static int page_rows(int pg) { int n = 0; while (n < 14 && PAGES[pg][n] >= 0) n++; return n; }

static void menu_open(void) {
    menu.open = true; menu.card = 0; menu.opened_at = SDL_GetTicks64();
    menu.unlocked = false; menu.picker = false;
    wm.open = false;
    if (menu.page >= PG_LOCKED && prof_me()->kid) menu.page = 0;  // (CHANNELS and APP ask for the PIN)
    gui.open = false;
    if (menu.row >= page_rows(menu.page)) menu.row = 0;
}

static char scenes_dir[700];          // the user's own rooms (views.h)
static void open_folder(const char* dir, const char* what) {
    char url[1600] = "file:///";
    size_t k = strlen(url);
    const char* p = dir[0] == '/' ? dir + 1 : dir;
    for (; *p && k < sizeof(url) - 4; p++) {
        if (*p == '\\') url[k++] = '/';
        else if (*p == ' ') { memcpy(url + k, "%20", 3); k += 3; }
        else url[k++] = *p;
    }
    url[k] = 0;
    int r = SDL_OpenURL(url);
    log_printf("menu: open %s folder %s (%s)", what, url, r == 0 ? "ok" : SDL_GetError());
}
static void open_logs_folder(void) { open_folder(logs_dir, "logs"); }

// ---- lock the controls (3DS parity: L+R+Y). Everything is ignored but the unlock combo.
static bool controls_locked;
static void lock_controls(bool on) {
    controls_locked = on;
    held.on = false;
    menu.open = false;
    toast(on ? (in_pad_mode() ? "Controls locked - hold L + R and press Y to unlock" : "Controls locked - Ctrl+Alt+L to unlock (or L + R + Y)")
             : "Controls unlocked", -1, 0);
    log_printf("controls: %s", on ? "locked" : "unlocked");
}

// ---- picture-in-picture (pip.c): a mini guide or a second channel in a corner
static void pip_set_mode(int m) {
    cfg.pip_mode = m;
    if (m == 2) {
        if (!cfg.pip_ch[0] || !strcmp(cfg.pip_ch, cfg.last)) snprintf(cfg.pip_ch, sizeof(cfg.pip_ch), "%s", cfg.prev[0] && strcmp(cfg.prev, cfg.last) ? cfg.prev : "");
        if (!cfg.pip_ch[0]) {                                     // (no previous channel: the next one along)
            SDL_LockMutex(chan_lock);
            int i = chan_index(cfg.last);
            if (nchans > 1) snprintf(cfg.pip_ch, sizeof(cfg.pip_ch), "%s", chans[(i + 1) % nchans].id);
            SDL_UnlockMutex(chan_lock);
        }
        pip_tune(cfg.pip_ch);
    } else pip_tune("");
    config_save();
    log_printf("pip: mode %d%s%s", m, m == 2 ? " " : "", m == 2 ? cfg.pip_ch : "");
}
static void pip_show_channel(const char* id) {
    snprintf(cfg.pip_ch, sizeof(cfg.pip_ch), "%s", id);
    cfg.pip_mode = 2;
    pip_tune(cfg.pip_ch);
    config_save();
    log_printf("pip: showing %s", id);
}
// The corner's channel up / down while watching (right stick up / down, Shift+Up / Down, the
// wheel over it): the name changes at once, the tune follows when you stop (like the main dial).
static uint64_t pip_pend_at;
static void pip_step(int dir) {
    if (cfg.pip_mode != 2 || !G->nch) return;
    int i = guide_find_channel(G, cfg.pip_ch);
    for (int k = 0; k < G->nch; k++) {
        i = i < 0 ? 0 : (i + (dir > 0 ? 1 : -1) + G->nch) % G->nch;   // (up = the next channel, like the D-pad)
        if (strcmp(G->ch[i].id, cfg.last)) break;                     // (skip the one on the big screen)
    }
    snprintf(cfg.pip_ch, sizeof(cfg.pip_ch), "%s", G->ch[i].id);
    pip_pend_at = SDL_GetTicks64() + 550;
    pip_hint();
    click();
}
// Off -> second channel -> mini guide -> off (right stick left / right, Shift+Left / Right).
static void pip_cycle(int dir) {
    static const int ORD[3] = { 0, 2, 1 };
    int p = cfg.pip_mode == 2 ? 1 : cfg.pip_mode == 1 ? 2 : 0;
    p = (p + (dir > 0 ? 1 : 2)) % 3;
    pip_browse = 0;
    pip_set_mode(ORD[p]);
    pip_hint();
    click();
    toast(ORD[p] == 2 ? "Picture-in-picture: second channel" : ORD[p] == 1 ? "Picture-in-picture: mini guide" : "Picture-in-picture: off", -1, 0);
}
// The mini guide: move the highlight (right stick up / down); the last-channel button then watches it.
static void pip_browse_step(int dir) {
    if (cfg.pip_mode != 1 || !G->nch) return;
    pip_browse += dir;
    if (pip_browse > G->nch / 2) pip_browse -= G->nch; else if (pip_browse < -(G->nch / 2)) pip_browse += G->nch;
    pip_browse_at = SDL_GetTicks64();
    pip_hint();
    click();
}
static bool pip_browse_watch(void) {                              // true if it tuned the highlighted channel
    if (cfg.pip_mode != 1 || !pip_browse || !G->nch) return false;
    int ci = guide_find_channel(G, cfg.last); if (ci < 0) ci = 0;
    int i = ((ci + pip_browse) % G->nch + G->nch) % G->nch;
    pip_browse = 0;
    char id[64]; snprintf(id, sizeof(id), "%s", G->ch[i].id);
    tune(id);
    log_printf("pip: watching %s from the mini guide", id);
    return true;
}
static void pip_pending_tick(uint64_t now) {
    if (!pip_pend_at || now < pip_pend_at) return;
    pip_pend_at = 0;
    pip_tune(cfg.pip_ch);
    config_save();
    log_printf("pip: showing %s (changed while watching)", cfg.pip_ch);
}
static void pip_swap(void) {                                      // the corner's channel goes big, this one to the corner
    if (cfg.pip_mode != 2 || !cfg.pip_ch[0]) return;
    char big[64], small[64];
    snprintf(big, sizeof(big), "%s", cfg.pip_ch);
    snprintf(small, sizeof(small), "%s", cfg.last);
    snprintf(cfg.pip_ch, sizeof(cfg.pip_ch), "%s", small);
    pip_bridge_begin();                                  // (the corner's picture goes big straight away)
    pip_tune(small);
    tune(big);
    config_save();
    log_printf("pip: swapped (%s big, %s in the corner)", big, small);
}

// Change item `it` by dir (-1, +1); `activate` is Enter / A / a click.
static void menu_change(int it, int dir, bool activate) {
    uint64_t now = SDL_GetTicks64();
    if (!dir) dir = 1;
    switch (it) {
    case M_LOOK: cfg.crt = (cfg.crt + CRT_STYLES + dir) % CRT_STYLES; break;
    case M_VIEW: cycle_frame(dir); break;
    case M_ROOM: cycle_room(dir); break;
    case M_ZOOM: zoom_by(0.1f * dir); return;
    case M_ERA: cfg.era_color = !cfg.era_color; break;
    case M_RGUIDE: cfg.room_guide = !cfg.room_guide; break;
    case M_SCENES: if (activate) open_folder(scenes_dir, "rooms"); return;
    case M_DIM: cfg.dim = (cfg.dim + 9 + dir) % 9; break;               // Off, 10% .. 80%
    case M_FULL:
        cfg.fullscreen = !cfg.fullscreen;
        SDL_SetWindowFullscreen(win, cfg.fullscreen ? SDL_WINDOW_FULLSCREEN_DESKTOP : 0);
        break;
    case M_CLOCK: cfg.clock24 = !cfg.clock24; gui_clock24 = cfg.clock24 != 0; break;
    case M_HINTS: cfg.hints = !cfg.hints; break;
    case M_REACTS: cfg.reacts = !cfg.reacts; break;
    case M_VOL:
        dp_set_volume(dp_volume() + 0.125f * dir); cfg.volume = dp_volume();
        if (dp_muted() && dir > 0) dp_set_muted(false);
        break;
    case M_MUTE: dp_set_muted(!dp_muted()); break;
    case M_MUZAK: cfg.muzak = (cfg.muzak + 4 + dir) % 4; dp_set_waiting(cfg.muzak - 1, cfg.tv_static); break;
    case M_STATIC: cfg.tv_static = !cfg.tv_static; dp_set_waiting(cfg.muzak - 1, cfg.tv_static); break;
    case M_SFX: cfg.sfx = !cfg.sfx; break;
    case M_CAPS: cfg.captions = !cfg.captions; break;
    case M_SCROLL: cfg.autoscroll = !cfg.autoscroll; gui_autoscroll = cfg.autoscroll != 0; break;
    case M_PROFILES: if (activate) { menu.card = 5; menu.pf_row = prof_cur(); } return;
    case M_SYNC: {                                                  // this tape only (remembered)
        int v = cfg.av_offset + 20 * dir;
        if (v < -1000) v = -1000; if (v > 1000) v = 1000;
        cfg.av_offset = v; dp_set_av_offset(v);
        if (sync_key[0]) { sync_set(sync_key, v); sync_save(); }
        break;
    }
    case M_SLEEP:
        sleep_choice = (sleep_choice + N_SLEEP + dir) % N_SLEEP;
        sleep_at = SLEEP_MIN[sleep_choice] ? now + (uint64_t)SLEEP_MIN[sleep_choice] * 60000 : 0;
        break;
    case M_START: cfg.start_mode = !cfg.start_mode; break;
    case M_LINK: if (activate) { menu.card = 11; menu.ln_row = 0; menu.ln_armed = false; } return;
    case M_MINE: if (activate) { menu.card = 10; menu.my_ch = -1; menu.my_row = 0; menu.my_armed = 0; } return;
    case M_FAVS: if (activate) { menu.card = 4; menu.fav_row = 0; } return;
    case M_HELP: if (activate) { menu.card = 3; menu.ed_row = 0; menu.ed_col = in_pad_mode() ? 1 : 0; menu.ed_capture = 0; } return;
    case M_LOGS: if (activate) open_logs_folder(); return;
    case M_ABOUT: if (activate) menu.card = 2; return;
    case M_QUIT: if (activate) quit_requested = true; return;
    case M_AUTOVOL: cfg.auto_vol = !cfg.auto_vol; dp_set_auto_volume(cfg.auto_vol != 0); break;
    case M_LOCK: if (activate) lock_controls(true); return;
    case M_UPDATES: if (activate) { menu.card = 14; if (upd_state(NULL, 0) != 2) upd_check(UPD_REPO, APP_VERSION, UPD_ASSET); } return;
    case M_STATS: if (activate) menu.card = 12; return;
    case M_TIPS: if (activate) { menu.card = 13; menu.tour_page = 0; menu.tour_first = false; menu.tour_at = SDL_GetTicks64(); } return;
    case M_PIP: pip_set_mode((cfg.pip_mode + 3 + dir) % 3); return;
    case M_PIPSIZE: cfg.pip_size = (cfg.pip_size + 3 + dir) % 3; config_save(); return;
    default: return;
    }
    config_save();
    static const char* NAMES[M_N] = { "look", "tv", "room", "zoom", "period color", "room guide", "dimmer", "fullscreen", "clock", "controls bar", "reactions", "guide auto-scroll",
                                      "volume", "mute", "sync", "auto volume", "waiting music", "static", "sound effects", "captions",
                                      "sleep timer", "start with", "", "", "", "", "", "", "", "", "" };
    if (it == M_SYNC) log_printf("sync: picture %+d ms for %s", cfg.av_offset, sync_key[0] ? sync_key : "this break (not saved)");
    else log_printf("menu: %s changed", NAMES[it]);
}

// ---- favorites card
static void fav_open_in_guide(int ch, double t);      // (main loop helpers, below)
static void tune(const char* id);

// When is favorite show i on next? Fills ch (index) and the entry; returns false if not in the guide.
static bool fav_next(int i, int* ch, const GuideEntry** out) {
    double now = guide_now_ms();
    const GuideEntry* best = NULL; int best_ch = -1;
    for (int c = 0; c < G->nch; c++) {
        const GuideChannel* gc = &G->ch[c];
        for (int k = 0; k < gc->count; k++) {
            const GuideEntry* e = &G->ent[gc->first + k];
            if (e->start_ms + e->len_ms <= now) continue;
            if (fav_index(e->title) != i) continue;
            if (!best || e->start_ms < best->start_ms) { best = e; best_ch = c; }
            break;                                       // (entries are sorted: the first one is the soonest)
        }
    }
    *ch = best_ch; *out = best;
    return best != NULL;
}

static void fav_card_key(SDL_Keycode k) {
    int n = fav_count();
    switch (k) {
    case SDLK_ESCAPE: case SDLK_BACKSPACE: menu.card = 0; break;
    case SDLK_UP: if (n) menu.fav_row = (menu.fav_row + n - 1) % n; break;
    case SDLK_DOWN: if (n) menu.fav_row = (menu.fav_row + 1) % n; break;
    case SDLK_DELETE: case SDLK_x: case SDLK_b:
        if (n) { log_printf("favorites: removed %s", fav_get(menu.fav_row)); fav_remove(menu.fav_row); if (menu.fav_row >= fav_count() && menu.fav_row) menu.fav_row--; }
        break;
    case SDLK_RETURN: case SDLK_KP_ENTER: case SDLK_SPACE: {
        int ch; const GuideEntry* e;
        if (!n || !fav_next(menu.fav_row, &ch, &e)) break;
        menu.open = false; menu.card = 0;
        if (e->start_ms <= guide_now_ms()) { char id[64]; snprintf(id, sizeof(id), "%s", G->ch[ch].id); if (strcmp(id, cfg.last)) tune(id); }
        else fav_open_in_guide(ch, e->start_ms + 1);
        break;
    }
    default: break;
    }
}

// ---- controls editor card
static void ed_finish_capture(void) { menu.ed_capture = 0; config_save(); }

static void ed_key(SDL_Keycode k) {
    if (menu.ed_capture == 1) {                          // waiting for the new key
        if (k != SDLK_ESCAPE) { in_set_key((Action)menu.ed_row, k); log_printf("controls: %s -> key %s", in_action_name((Action)menu.ed_row), SDL_GetKeyName(k)); }
        ed_finish_capture();
        return;
    }
    if (menu.ed_capture == 2) { if (k == SDLK_ESCAPE) menu.ed_capture = 0; return; }   // (keyboard Esc cancels a button capture)
    switch (k) {
    case SDLK_ESCAPE: case SDLK_BACKSPACE: menu.card = 0; break;
    case SDLK_UP: menu.ed_row = (menu.ed_row + A_N) % (A_N + 1); break;
    case SDLK_DOWN: menu.ed_row = (menu.ed_row + 1) % (A_N + 1); break;
    case SDLK_LEFT: case SDLK_RIGHT: menu.ed_col = !menu.ed_col; break;
    case SDLK_DELETE:
        if (menu.ed_row < A_N) { if (menu.ed_col) in_set_button((Action)menu.ed_row, -1); else in_set_key((Action)menu.ed_row, 0); config_save(); }
        break;
    case SDLK_RETURN: case SDLK_KP_ENTER: case SDLK_SPACE:
        if (menu.ed_row == A_N) { in_defaults(); config_save(); log_printf("controls: reset to defaults"); }
        else { menu.ed_capture = menu.ed_col ? 2 : 1; menu.ed_capture_at = SDL_GetTicks64(); }
        break;
    default: break;
    }
}

static void ed_button(int b) {                           // a controller button while capturing
    in_set_button((Action)menu.ed_row, b);
    log_printf("controls: %s -> button %d (%s)", in_action_name((Action)menu.ed_row), b, in_button_label(b));
    ed_finish_capture();
}

// ---- profiles (cards 5-9)
static int kid_pending = -1;         // a profile waiting for its kid switch until the PIN is set

static int ids_shown_by(const Profile* p, const char** out, int max) {   // channels p sees now
    int n = 0;
    for (int i = 0; i < Gall->nch && n < max; i++) if (prof_shows(p, Gall->ch[i].id)) out[n++] = Gall->ch[i].id;
    return n;
}

static void switch_profile(int i) {
    if (i == prof_cur() || !prof_at(i)) return;
    prof_select(i);
    char fp[800]; prof_fav_file(fp, sizeof(fp), pref_dir); fav_init(fp);
    apply_profile();
    config_save();
    log_printf("profiles: now watching as %s%s", prof_me()->name, prof_me()->kid ? " (kid)" : "");
    char t[80]; snprintf(t, sizeof(t), "Watching as %s", prof_me()->name);
    toast(t, -1, 0);
}

static void pin_start(int purpose) {
    menu.pin_for = purpose; menu.pin[0] = 0; menu.pin_key = 0;
    menu.pin_next = menu.card;
    menu.card = 8;
}

static void name_start(int i) {
    Profile* q = prof_at(i);
    if (!q) return;
    menu.pf_sel = i;
#ifdef __SWITCH__
    char out[PROF_NAME];
    if (plat_text_input("Profile name", q->name, out, sizeof(out)) && out[0]) {
        for (char* c = out; *c; c++) if (*c == '|') *c = ' ';
        snprintf(q->name, sizeof(q->name), "%s", out);
        config_save();
        log_printf("profiles: renamed %d", i);
    }
    menu.card = 6;
#else
    snprintf(menu.name, sizeof(menu.name), "%s", q->name);
    menu.name_for = 0;
    SDL_StartTextInput();
    menu.card = 9;
#endif
}

static void set_kid(int i, bool on) {
    const char* ids[GUIDE_MAX_CHANNELS];
    Profile* q = prof_at(i);
    if (!q) return;
    int n = ids_shown_by(q, ids, GUIDE_MAX_CHANNELS);
    prof_set_kid(i, on, ids, n);
    config_save();
    if (i == prof_cur()) apply_profile();
    log_printf("profiles: %s is %s", q->name, on ? "a kid profile" : "a normal profile");
}

static void pin_done(void) {                          // four digits in
    uint64_t now = SDL_GetTicks64();
    switch (menu.pin_for) {
    case PIN_APP:
        if (!strcmp(menu.pin, prof_pin())) { menu.unlocked = true; menu.page = menu.pin_page >= PG_LOCKED ? menu.pin_page : PG_LOCKED; menu.row = 0; menu.card = 0; log_printf("profiles: unlocked"); }
        else { menu.pin_bad_until = now + 900; menu.pin[0] = 0; log_printf("profiles: wrong PIN"); }
        return;
    case PIN_SET:
        snprintf(menu.pin_first, sizeof(menu.pin_first), "%s", menu.pin);
        menu.pin[0] = 0; menu.pin_for = PIN_SET2;
        return;
    case PIN_SET2:
        if (strcmp(menu.pin, menu.pin_first)) { menu.pin_bad_until = now + 900; menu.pin[0] = 0; menu.pin_for = PIN_SET; return; }
        prof_set_pin(menu.pin);
        config_save();
        log_printf("profiles: PIN set");
        if (kid_pending >= 0) { set_kid(kid_pending, true); kid_pending = -1; }
        menu.card = menu.pin_next;
        return;
    }
}

static void pin_press(int key) {                      // keypad: 0-8 = 1-9, 9 = erase, 10 = 0, 11 = OK
    click();
    size_t n = strlen(menu.pin);
    if (key == 9) { if (n) menu.pin[n - 1] = 0; return; }
    if (key == 11) { if (n == 4) pin_done(); return; }
    if (n < 4) { menu.pin[n] = (char)('0' + (key == 10 ? 0 : key + 1)); menu.pin[n + 1] = 0; }
    if (strlen(menu.pin) == 4) pin_done();
}

static void pin_cancel(void) {
    if (menu.pin_for == PIN_APP) menu.card = 0;
    else { kid_pending = -1; menu.card = menu.pin_next; }
}

static void pin_card_key(SDL_Keycode k) {
    if (k >= SDLK_0 && k <= SDLK_9) { pin_press(k == SDLK_0 ? 10 : (int)(k - SDLK_1)); return; }
    if (k >= SDLK_KP_1 && k <= SDLK_KP_9) { pin_press((int)(k - SDLK_KP_1)); return; }
    if (k == SDLK_KP_0) { pin_press(10); return; }
    switch (k) {
    case SDLK_ESCAPE: pin_cancel(); break;
    case SDLK_BACKSPACE: if (menu.pin[0]) pin_press(9); else pin_cancel(); break;
    case SDLK_UP: menu.pin_key = (menu.pin_key + 9) % 12; break;
    case SDLK_DOWN: menu.pin_key = (menu.pin_key + 3) % 12; break;
    case SDLK_LEFT: menu.pin_key = menu.pin_key / 3 * 3 + (menu.pin_key + 2) % 3; break;
    case SDLK_RIGHT: menu.pin_key = menu.pin_key / 3 * 3 + (menu.pin_key + 1) % 3; break;
    case SDLK_RETURN: case SDLK_KP_ENTER: case SDLK_SPACE: pin_press(menu.pin_key); break;
    default: break;
    }
}

// Card 5: the profiles (or "Who's watching?" at launch).
static int pf_rows(void) {
    if (menu.picker) return prof_count();
    return prof_count() + (prof_count() < PROF_MAX ? 1 : 0) + (prof_pin()[0] ? 1 : 0);
}
static void pf_activate(int r) {
    int n = prof_count();
    click();
    if (menu.picker) {
        if (r < n) switch_profile(r);
        menu.open = false; menu.card = 0; menu.picker = false;
        return;
    }
    if (r < n) { menu.pf_sel = r; menu.pf_act = 0; menu.card = 6; return; }
    if (r == n && n < PROF_MAX) {                     // + New profile: name it right away
        char nm[PROF_NAME]; snprintf(nm, sizeof(nm), "Profile %d", n + 1);
        int i = prof_add(nm);
        if (i < 0) return;
        config_save();
        log_printf("profiles: added %d", i);
        menu.pf_row = i;
        name_start(i);
        return;
    }
    kid_pending = -1;                                  // Change PIN
    pin_start(PIN_SET);
}
static void pf_card_key(SDL_Keycode k) {
    int n = pf_rows();
    switch (k) {
    case SDLK_ESCAPE: case SDLK_BACKSPACE:
        if (menu.picker) { menu.open = false; menu.picker = false; }
        menu.card = 0; break;
    case SDLK_UP: if (n) menu.pf_row = (menu.pf_row + n - 1) % n; break;
    case SDLK_DOWN: if (n) menu.pf_row = (menu.pf_row + 1) % n; break;
    case SDLK_RETURN: case SDLK_KP_ENTER: case SDLK_SPACE: pf_activate(menu.pf_row); break;
    default: break;
    }
}

// Card 6: one profile. Rows: watch as, channels, rename, kid, delete.
static bool pa_armed;                 // delete: press twice
static int pa_rows(void) { return menu.pf_sel > 0 ? 5 : 4; }   // (Main can't be deleted)
static void pa_activate(int r) {
    Profile* q = prof_at(menu.pf_sel);
    if (!q) { menu.card = 5; return; }
    click();
    if (r != 4) pa_armed = false;
    switch (r) {
    case 0: switch_profile(menu.pf_sel); menu.open = false; menu.card = 0; break;
    case 1: menu.ch_row = 0; menu.card = 7; break;
    case 2: name_start(menu.pf_sel); break;
    case 3:
        if (q->kid) set_kid(menu.pf_sel, false);
        else if (!prof_pin()[0]) { kid_pending = menu.pf_sel; pin_start(PIN_SET); }   // a kid profile needs a PIN first
        else set_kid(menu.pf_sel, true);
        break;
    case 4:
        if (!pa_armed) { pa_armed = true; break; }
        pa_armed = false;
        log_printf("profiles: deleted %s", q->name);
        { bool was_me = menu.pf_sel == prof_cur();
          prof_delete(menu.pf_sel);
          if (was_me) { char fp[800]; prof_fav_file(fp, sizeof(fp), pref_dir); fav_init(fp); apply_profile(); } }
        config_save();
        menu.pf_row = 0; menu.card = 5;
        break;
    }
}
static void pa_card_key(SDL_Keycode k) {
    int n = pa_rows();
    switch (k) {
    case SDLK_ESCAPE: case SDLK_BACKSPACE: pa_armed = false; menu.card = 5; break;
    case SDLK_UP: menu.pf_act = (menu.pf_act + n - 1) % n; pa_armed = false; break;
    case SDLK_DOWN: menu.pf_act = (menu.pf_act + 1) % n; pa_armed = false; break;
    case SDLK_RETURN: case SDLK_KP_ENTER: case SDLK_SPACE: pa_activate(menu.pf_act); break;
    default: break;
    }
}

// Card 7: which channels the profile sees (every channel in the lineup, ticked = shown).
static void ch_toggle(int r) {
    Profile* q = prof_at(menu.pf_sel);
    if (!q || r < 0 || r >= Gall->nch) return;
    click();
    const char* id = Gall->ch[r].id;
    prof_set_shown(q, id, !prof_shows(q, id));
    config_save();
    if (menu.pf_sel == prof_cur()) apply_profile();
}
static void ch_card_key(SDL_Keycode k) {
    int n = Gall->nch;
    switch (k) {
    case SDLK_ESCAPE: case SDLK_BACKSPACE: menu.card = 6; break;
    case SDLK_UP: if (n) menu.ch_row = (menu.ch_row + n - 1) % n; break;
    case SDLK_DOWN: if (n) menu.ch_row = (menu.ch_row + 1) % n; break;
    case SDLK_PAGEUP: menu.ch_row = menu.ch_row > 9 ? menu.ch_row - 9 : 0; break;
    case SDLK_PAGEDOWN: menu.ch_row = menu.ch_row + 9 < n ? menu.ch_row + 9 : (n ? n - 1 : 0); break;
    case SDLK_RETURN: case SDLK_KP_ENTER: case SDLK_SPACE: ch_toggle(menu.ch_row); break;
    default: break;
    }
}

// Card 9: typing a name (PC).
static void name_card_key(SDL_Keycode k) {
    size_t n = strlen(menu.name);
    switch (k) {
    case SDLK_ESCAPE: SDL_StopTextInput(); menu.card = menu.name_for ? 10 : 6; break;
    case SDLK_BACKSPACE:
        while (n && (menu.name[n - 1] & 0xC0) == 0x80) n--;        // (a whole UTF-8 letter)
        if (n) menu.name[n - 1] = 0;
        break;
    case SDLK_RETURN: case SDLK_KP_ENTER: {
        SDL_StopTextInput();
        if (menu.name_for) {                           // one of my channels
            if (menu.name[0]) { mine_rename(menu.my_row, menu.name); log_printf("mine: renamed channel %d", menu.my_row); }
            menu.card = 10;
            break;
        }
        Profile* q = prof_at(menu.pf_sel);
        if (q && menu.name[0]) { snprintf(q->name, sizeof(q->name), "%s", menu.name); config_save(); log_printf("profiles: renamed %d", menu.pf_sel); }
        menu.card = 6;
        break;
    }
    default: break;
    }
}
static void name_text(const char* t) {
    for (; *t; t++) {
        size_t n = strlen(menu.name);
        if (*t == '|' || (unsigned char)*t < 32 || n + 1 >= (menu.name_for ? sizeof(menu.name) : PROF_NAME)) continue;
        menu.name[n] = *t; menu.name[n + 1] = 0;
    }
}

// ---- card 10: my channels - add, rename, delete, reorder; a channel's programs: play from, remove, reorder
static void my_rename(int c) {
    if (c < 0 || c >= mine_count_channels()) return;
#ifdef __SWITCH__
    char out[MINE_NAME];
    if (plat_text_input("Channel name", mine_name(c), out, sizeof(out)) && out[0]) { mine_rename(c, out); log_printf("mine: renamed channel %d", c); }
#else
    snprintf(menu.name, sizeof(menu.name), "%s", mine_name(c));
    menu.name_for = 1;
    menu.my_row = c;
    SDL_StartTextInput();
    menu.card = 9;
#endif
}
static void my_left_channel(void) {                    // (you deleted or emptied the one you're watching)
    if (!strncmp(cfg.last, "my-", 3) && (mine_find(cfg.last) < 0 || !mine_count(mine_find(cfg.last)))) step_channel(+1);
}
static void my_card_key(SDL_Keycode k) {
    int c = menu.my_ch, n = c < 0 ? mine_count_channels() + 1 : mine_count(c);
    if (menu.my_row >= n) menu.my_row = n ? n - 1 : 0;
    int r = menu.my_row;
    bool armed = menu.my_armed == r + 1;
    if (k != SDLK_DELETE && k != SDLK_x) menu.my_armed = 0;
    switch (k) {
    case SDLK_ESCAPE: case SDLK_BACKSPACE:
        if (c >= 0) { menu.my_row = c; menu.my_ch = -1; } else menu.card = 0;
        break;
    case SDLK_UP: if (n) menu.my_row = (r + n - 1) % n; break;
    case SDLK_DOWN: if (n) menu.my_row = (r + 1) % n; break;
    case SDLK_PAGEUP: case SDLK_PAGEDOWN: {             // move it up / down the list
        int d = k == SDLK_PAGEUP ? -1 : 1;
        if (c < 0) { if (r < n - 1 && r + d >= 0 && r + d < n - 1) { mine_move_channel(r, d); menu.my_row = r + d; } }
        else if (r + d >= 0 && r + d < n) { mine_move_item(c, r, d); menu.my_row = r + d; }
        break;
    }
    case SDLK_DELETE: case SDLK_x:
        if (c < 0 && r >= n - 1) break;
        if (!armed) { menu.my_armed = r + 1; break; }  // (press again to delete)
        menu.my_armed = 0;
        if (c < 0) { log_printf("mine: deleted channel \"%s\"", mine_name(r)); mine_delete_channel(r); }
        else mine_remove_at(c, r);
        if (menu.my_row > 0 && menu.my_row >= (c < 0 ? mine_count_channels() : mine_count(c))) menu.my_row--;
        my_left_channel();
        guide_refresh();
        break;
    case SDLK_r: case SDLK_F2: if (c < 0 && r < n - 1) my_rename(r); else if (c >= 0) my_rename(c); break;
    case SDLK_RETURN: case SDLK_KP_ENTER: case SDLK_SPACE:
        if (c < 0 && r == n - 1) {                     // + New channel
            char nm[MINE_NAME]; snprintf(nm, sizeof(nm), "My Channel %d", mine_count_channels() + 1);
            int nc = mine_new_channel(nm);
            if (nc < 0) { toast("That's as many channels as you can have", -1, 0); break; }
            menu.my_row = nc;
            my_rename(nc);
        } else if (c < 0) { menu.my_ch = r; menu.my_row = 0; }
        else if (n) {                                  // play the channel from this program
            mine_play_from(c, r);
            menu.open = false; menu.card = 0;
            tune(mine_channel_id(c));
        }
        break;
    default: break;
    }
}

// ---- card 11: the 3DS remote - on / off, forget the paired 3DSes
static void ln_card_key(SDL_Keycode k) {
    bool armed = menu.ln_armed;
    menu.ln_armed = false;
    switch (k) {
    case SDLK_ESCAPE: case SDLK_BACKSPACE: menu.card = 0; break;
    case SDLK_UP: case SDLK_DOWN: menu.ln_row = !menu.ln_row; break;
    case SDLK_LEFT: case SDLK_RIGHT: case SDLK_RETURN: case SDLK_KP_ENTER: case SDLK_SPACE:
        if (menu.ln_row == 0) { cfg.link = !cfg.link; link_host_enable(cfg.link); config_save(); click(); }
        else if (k != SDLK_LEFT && k != SDLK_RIGHT) {
            if (!armed) { menu.ln_armed = true; break; }        // (press again to forget)
            link_host_forget(); click();
            toast("Paired 3DSes forgotten - they'll need a code on the TV again", -1, 0);
        }
        break;
    default: break;
    }
}

// ---- the 3DS remote: its commands go through the same paths as this TV's own buttons
static char pend_tune[64];
static uint64_t link_tune_at;          // (its own name: pend_tune_at is the channel-step debounce above - sharing it re-tuned the channel on)
static void link_frame(uint64_t now) {
    LinkCmd c;
    while (link_host_poll(&c)) {
        switch (c.kind) {
        case LINK_TUNE:
            // A TUNE to the channel already on changes nothing: a 3DS closing its app sends one
            // (Switch 75403c0: the channel restarted each time). Quick presses are gathered up:
            // only where the flicking stops gets tuned (the tuner isn't restarted for each one).
            if (!strcmp(c.text, pend_tune[0] ? pend_tune : cfg.last)) { log_printf("link: 3DS tunes %s - already on", c.text); break; }
            snprintf(pend_tune, sizeof(pend_tune), "%s", c.text); link_tune_at = now + 280;
            break;
        case LINK_VOL: dp_set_volume(dp_volume() + 0.125f * c.num); cfg.volume = dp_volume(); config_save(); vol_until = now + 2000; break;
        case LINK_MUTE: dp_set_muted(c.num != 0); vol_until = now + 2000; break;
        case LINK_PAUSE: dp_set_paused(c.num != 0); break;
        case LINK_LIVE: go_live(); break;
        case LINK_PAIRING: log_printf("link: showing the pairing code"); break;   // (the card over everything: draw_pair_card)
        case LINK_CC: cfg.captions = c.num != 0; config_save(); toast(cfg.captions ? "Captions on" : "Captions off", -1, 0); break;
        case LINK_ZOOM: zoom_by(0.1f * c.num); break;
        case LINK_REACT: react_send(c.num); break;
        case LINK_VIEW:
            if (c.num >= 0 && c.num < view_count() && (c.num < VIEW_ROOM0 || view_available(c.num, ren))) {
                if (c.num < VIEW_ROOM0) { cfg.room[0] = 0; cfg.frame = c.num; if (cfg.frame) view_prepare(cfg.frame); }
                else snprintf(cfg.room, sizeof(cfg.room), "%s", view_room_id(c.num));
                zoomed = false; config_save();
                toast(c.num ? view_name(c.num) : "Full screen", -1, 0);
                log_printf("view: %s (from the 3DS)", c.num ? view_name(c.num) : "Full screen");
            }
            break;
        case LINK_LINKED: { char t[120]; snprintf(t, sizeof(t), "3DS remote linked: %s", c.text); toast(t, -1, 0); break; }
        case LINK_UNLINKED: { char t[120]; snprintf(t, sizeof(t), "3DS remote unlinked: %s", c.text); toast(t, -1, 0); break; }
        }
    }
    if (pend_tune[0] && now >= link_tune_at) {
        if (strcmp(pend_tune, cfg.last)) { log_printf("link: 3DS tunes %s", pend_tune); tune(pend_tune); }
        pend_tune[0] = 0;
    }
    int vol = (int)(dp_volume() / 2 * 100 + 0.5f); if (vol > 100) vol = 100;
    link_host_publish(cfg.last, vol, dp_muted(), dp_paused());
    if (!link_host_count()) return;
    static uint64_t next;                               // (the rest a few times a second is plenty)
    if (now < next) return;
    next = now + 300;
    char line[SPK_LINE], f1[96], f2[160];
    int n = snprintf(line, sizeof(line), "VIEWS\t%d", zoomed ? 0 : active_view());
    for (int v = 0; v < view_count() && n < (int)sizeof(line) - 80; v++) {
        spk_field(f1, sizeof(f1), v ? view_name(v) : "Full screen");
        n += snprintf(line + n, sizeof(line) - n, "\t%s", f1);
    }
    link_host_info(0, line);
    const DpProgram* fp = dp_program();
    Chan ch = cur_chan();
    if (fp) {
        const SpkTune* in = &fp->p.info;
        spk_field(f1, sizeof(f1), ch.name); spk_field(f2, sizeof(f2), is_break(fp) ? "" : in->title);
        char yr[16], aid[200]; spk_field(yr, sizeof(yr), in->year); spk_field(aid, sizeof(aid), is_break(fp) ? "" : in->archive_id);
        snprintf(line, sizeof(line), "NOW\t%s\t%s\t%s\t%s\t%s\t%s\t%.0f\t%.0f", cfg.last, f1, f2, yr, aid,
                 is_break(fp) ? "break" : in->type, in->start_ms, in->end_ms);
        link_host_info(1, line);
    }
    double pos = 0;
    snprintf(line, sizeof(line), "OPTS\t%d\t%d\t%d", cfg.captions ? 1 : 0, (int)((in_room_now() ? cfg.room_zoom : cur_zoom) * 100 + 0.5f), tape_now(&pos) ? 1 : 0);
    link_host_info(2, line);
}

// A 3DS asking to pair: the code, over everything (Switch de2172a: as a toast it hid behind the menu).
static void draw_pair_card(void) {
    int code; char name[48];
    if (!link_host_pairing(&code, name, sizeof(name))) return;
    float w = 560, h = 250, x = (UI_W - w) / 2, y = (UI_H - h) / 2;
    ui_rect(0, 0, UI_W, UI_H, rgba(0x05060F, 150));
    ui_round_rect(x + 6, y + 12, w, h, 22, rgba(0, 120));
    ui_round_rect_grad(x, y, w, h, 22, rgba(C_INK, 250), rgba(C_INDIGO, 250));
    ui_round_outline(x, y, w, h, 22, 2, rgba(C_GOLD, 200));
    ui_text(FONT_MONO, 14, x + w / 2, y + 26, rgba(C_DIM, 255), ALIGN_CENTER, "3DS REMOTE");
    char t[120]; snprintf(t, sizeof(t), "Type this code on %s", name[0] ? name : "your 3DS");
    ui_text_fit(FONT_UI_BOLD, 20, x + w / 2, y + 54, rgba(C_TEXT, 255), ALIGN_CENTER, w - 60, t);
    char c4[8]; snprintf(c4, sizeof(c4), "%04d", code);
    for (int i = 0; i < 4; i++) {
        float bx = x + w / 2 - 146 + i * 76;
        ui_round_rect(bx, y + 100, 64, 84, 12, rgba(0xFFFFFF, 22));
        char d[2] = { c4[i], 0 };
        ui_text_glow(FONT_VCR, 64, bx + 32, y + 108, rgba(0xEAFFEA, 255), rgba(0x205030, 120), ALIGN_CENTER, d);
    }
    ui_text(FONT_UI, 14, x + w / 2, y + h - 40, rgba(C_DIM, 230), ALIGN_CENTER, "It's asked for once: after that this 3DS links by itself.");
}

static void menu_goto_page(int pg) {
    click();
    if (pg >= PG_LOCKED && prof_me()->kid && !menu.unlocked) { menu.card = 0; menu.pin_page = pg; pin_start(PIN_APP); menu.pin_next = 0; return; }
    menu.page = pg; menu.row = 0;
}

static SDL_FRect pin_hit[12];        // the PIN keypad, as last drawn
static SDL_FRect my_hit[12]; static int my_hit_row[12];
static SDL_FRect ln_hit[2];                                      // card 11's rows   // card 10's rows, as last drawn

// ---- "What you're watching" (right stick / B while watching)
static SDL_FRect wm_hit[5], wm_arrow[2];
static void wm_open(void) { wm.open = true; wm.guide = wm.gkeep = false; wm.row = 0; click(); }
// The rows shown: 0 keep, 1 favorite the show, 2 favorite the channel, 3 hide it, 4 show it in
// the picture-in-picture corner (from the guide). Returns how many.
static int wm_ids(int* ids) {
    int n = 0;
    if (!(wm.guide && !wm.gkeep)) ids[n++] = 0;                // (no "keep" for my own channels' programs)
    ids[n++] = 1; ids[n++] = 2; ids[n++] = 3;
    if (wm.guide) ids[n++] = 4;
    return n;
}
static int wm_rows(void) { int ids[5]; return wm_ids(ids); }
// In the guide: the highlighted program's menu - keep it in one of my channels (looked up in
// the background: the guide only knows titles), favorite the show or the channel, or hide it.
static void wm_open_guide(void) {
    const GuideEntry* ge = gui_selected(&gui, G);
    wm_open(); wm.guide = true;
    snprintf(wm.title, sizeof(wm.title), "%s", ge ? ge->title : "");
    snprintf(wm.ch, sizeof(wm.ch), "%s", gui.sel >= 0 && gui.sel < G->nch ? G->ch[gui.sel].id : "");
    wm.gkeep = ge && wm.ch[0] && mine_find(wm.ch) < 0;   // (my own channels' programs are already kept)
    wm.at = ge ? ge->start_ms + 1000 : 0;
}
// A tune (the one on now, or one looked up from the guide) as a "my channels" item.
static bool item_from_tune(const SpkTune* in, MineItem* m) {
    if (strcmp(in->type, "video") && strcmp(in->type, "ad")) return false;
    memset(m, 0, sizeof(*m));
    snprintf(m->title, sizeof(m->title), "%s", in->title);
    snprintf(m->year, sizeof(m->year), "%s", in->year);
    snprintf(m->archive_id, sizeof(m->archive_id), "%s", in->archive_id);
    snprintf(m->url, sizeof(m->url), "%s", in->url);
    snprintf(m->key, sizeof(m->key), "%s", in->video_key[0] ? in->video_key : in->archive_id);
    m->file_ms = (in->seek - in->offset) * 1000.0;
    if (m->file_ms < 0) m->file_ms = 0;
    m->length_ms = in->end_ms - in->start_ms;
    m->moov = in->moov_bytes;
    return m->length_ms > 5000 && (m->url[0] || m->archive_id[0]);
}
// The program on now as a "my channels" item (false during a break or before the picture).
static bool wm_item(MineItem* m) {
    const DpProgram* fp = dp_program();
    if (!fp || is_break(fp)) return false;
    return item_from_tune(&fp->p.info, m);
}
// wm.cat: which of my channels to keep it in - 0..count-1, or count for a new one.
static const char* wm_cat_name(void) {
    int n = mine_count_channels();
    if (wm.cat < 0 || wm.cat > n) wm.cat = 0;
    return wm.cat == n ? "a new channel" : mine_name(wm.cat);
}
static void keep_item(const MineItem* m) {
    char t[200];
    wm_cat_name();
    int c = wm.cat;
    if (c == mine_count_channels()) {                 // a new channel: named for now, renamed in Menu > APP > My channels
        char nm[MINE_NAME]; snprintf(nm, sizeof(nm), "My Channel %d", c + 1);
        c = mine_new_channel(nm);
        if (c < 0) { toast("That's as many channels as you can have - delete one in Menu > APP > My channels", -1, 0); return; }
    }
    if (mine_add(c, m)) {
        snprintf(t, sizeof(t), "\xE2\x98\x85 Kept in %s - %d program%s there (end of the guide)", mine_name(c), mine_count(c), mine_count(c) == 1 ? "" : "s");
        guide_refresh();
    } else snprintf(t, sizeof(t), "Already kept in %s", mine_name(c));
    toast(t, -1, 0);
}
static void wm_keep(void) {
    MineItem m;
    if (wm.guide) {                                    // from the guide: look the program up first (wm_keep_poll)
        guide_request_tune(wm.ch, wm.at);
        wm.asked = SDL_GetTicks64();
        toast("Looking it up...", -1, 0);
        return;
    }
    int here = mine_find(cfg.last);
    if (!wm_item(&m)) { toast("Nothing to keep right now (a break, or still tuning)", -1, 0); return; }
    if (here >= 0) {                                   // on one of my channels: take it off
        char t[200];
        if (mine_remove(here, m.key, m.file_ms)) snprintf(t, sizeof(t), "Removed from %s", mine_name(here));
        else snprintf(t, sizeof(t), "That's not kept in %s", mine_name(here));
        guide_refresh();
        toast(t, -1, 0);
        if (!mine_count(here)) step_channel(+1);
        return;
    }
    keep_item(&m);
}
static void wm_keep_poll(void) {                       // (every frame) the guide's lookup came back
    if (!wm.asked) return;
    SpkTune t; MineItem m;
    int r = guide_tune_result(&t);
    if (r == -1 && SDL_GetTicks64() - wm.asked < 20000) return;
    wm.asked = 0;
    if (r == 1 && item_from_tune(&t, &m)) keep_item(&m);
    else toast(r == 1 ? "That one can't be kept (a break or a station card)" : "Couldn't look that program up - try again in a moment", -1, 0);
}
// The guide's highlighted channel, as a Chan (for its name).
static Chan wm_chan(void) {
    if (!wm.guide) return cur_chan();
    Chan c; memset(&c, 0, sizeof(c));
    for (int i = 0; i < G->nch; i++) if (!strcmp(G->ch[i].id, wm.ch)) {
        snprintf(c.id, sizeof(c.id), "%s", G->ch[i].id); snprintf(c.dial, sizeof(c.dial), "%s", G->ch[i].dial);
        snprintf(c.name, sizeof(c.name), "%s", G->ch[i].name);
    }
    return c;
}
static void wm_do(int r) {
    const DpProgram* fp = dp_program();
    Chan c = wm_chan();
    const char* cid = wm.guide ? wm.ch : cfg.last;
    click();
    wm.open = false;
    { int ids[5], n = wm_ids(ids); r = r >= 0 && r < n ? ids[r] : -1; }
    if (r == 4 && cid[0]) {                           // the picture-in-picture corner
        char id[64]; snprintf(id, sizeof(id), "%s", cid);
        pip_show_channel(id);
        gui.open = false;
        char t[160]; snprintf(t, sizeof(t), "%s in the corner - %s swaps it with this one", chlabel(c.dial, c.name), in_label(A_LAST));
        toast(t, -1, 0);
        return;
    }
    if (r == 0) { wm_keep(); return; }
    r--;
    if (r == 0) {
        toggle_favorite(wm.guide ? (wm.title[0] ? wm.title : NULL) : fp && !is_break(fp) ? fp->p.info.title : NULL);
        if (!wm.guide) banner_until = SDL_GetTicks64() + 4000;
    } else if (r == 1 && cid[0]) {
        bool on = prof_toggle_chan_fav(cid);
        config_save();
        char t[120]; snprintf(t, sizeof(t), on ? "\xE2\x98\x85 %s is a favorite channel" : "%s is no longer a favorite", chlabel(c.dial, c.name));
        toast(t, -1, 0);
        log_printf("favorites: channel %s %s", cid, on ? "added" : "removed");
    } else if (r == 2 && cid[0]) {
        char id[48]; snprintf(id, sizeof(id), "%s", cid);
        prof_set_shown(prof_me(), id, false);
        config_save();
        log_printf("profiles: hid %s for %s", id, prof_me()->name);
        char t[160]; snprintf(t, sizeof(t), "%s hidden - bring it back in Menu > APP > Profiles", chlabel(c.dial, c.name));
        apply_profile();                              // (moves to another channel if it was this one)
        if (wm.guide) gui_open(&gui, G, cfg.last, guide_now_ms());
        toast(t, -1, 0);
    }
}
static bool wm_key(SDL_Keycode k) {
    switch (k) {
    case SDLK_UP: wm.row = (wm.row + wm_rows() - 1) % wm_rows(); return true;
    case SDLK_DOWN: wm.row = (wm.row + 1) % wm_rows(); return true;
    case SDLK_LEFT: case SDLK_RIGHT:                  // which of my channels to keep it in
        if (wm.row == 0 && (wm.guide ? wm.gkeep : mine_find(cfg.last) < 0)) { int n = mine_count_channels() + 1; wm.cat = (wm.cat + n + (k == SDLK_RIGHT ? 1 : -1)) % n; click(); }
        return true;
    case SDLK_RETURN: case SDLK_KP_ENTER: case SDLK_SPACE: wm_do(wm.row); return true;
    case SDLK_ESCAPE: case SDLK_BACKSPACE: case SDLK_b: wm.open = false; return true;
    default: return true;                             // (everything else waits until it's closed)
    }
}
static void draw_watch_menu(void) {
    const DpProgram* fp = dp_program();
    Chan c = wm_chan();
    const char* title = wm.guide ? wm.title : fp && !is_break(fp) ? fp->p.info.title : "";
    const char* cid = wm.guide ? wm.ch : cfg.last;
    bool fs = title[0] && fav_is(title), fc = cid[0] && prof_chan_fav(cid);
    char lk[120], l0[80], l1[80], l2[80], show[120];
    fav_show_of(title, show, sizeof(show));
    int here = wm.guide ? -1 : mine_find(cfg.last);
    if (here >= 0) snprintf(lk, sizeof(lk), "Remove this from %s", mine_name(here));
    else snprintf(lk, sizeof(lk), "Keep this in  \xE2\x97\x80 %s \xE2\x96\xB6", wm_cat_name());
    snprintf(l0, sizeof(l0), title[0] ? (fs ? "Unfavorite this show" : "Favorite this show") : "Favorite this show (not during a break)");
    snprintf(l1, sizeof(l1), fc ? "Unfavorite this channel" : "Favorite this channel");
    snprintf(l2, sizeof(l2), "Hide this channel");
    const char* L[5] = { lk, l0, l1, l2, "Show in the picture-in-picture corner" };
    int ids[5], nr = wm_ids(ids);
    float w = 580, h = 132 + nr * 56, x = (UI_W - w) / 2, y = (UI_H - h) / 2;
    ui_rect(0, 0, UI_W, UI_H, rgba(0x05060F, 110));
    ui_round_rect(x + 6, y + 12, w, h, 20, rgba(0, 110));
    ui_round_rect_grad(x, y, w, h, 20, rgba(C_INK, MENU_A), rgba(C_INDIGO, MENU_A - 6));
    ui_round_outline(x, y, w, h, 20, 1, rgba(0xFFFFFF, 30));
    ui_text(FONT_MONO, 14, x + 30, y + 22, rgba(C_DIM, 255), ALIGN_LEFT, wm.guide ? "IN THE GUIDE" : "WHAT YOU'RE WATCHING");
    char sub[200]; snprintf(sub, sizeof(sub), "%s%s%s", chlabel(c.dial, c.name), show[0] ? " \xC2\xB7 " : "", show);
    ui_text_fit(FONT_UI_BOLD, 18, x + 30, y + 44, rgba(C_TEXT, 255), ALIGN_LEFT, w - 60, sub);
    for (int i = 0; i < 5; i++) wm_hit[i].w = 0;
    wm_arrow[0].w = wm_arrow[1].w = 0;
    for (int ri = 0; ri < nr; ri++) {
        int r = ids[ri];
        float ry = y + 90 + ri * 56;
        bool sel = ri == wm.row;
        ui_round_rect(x + 20, ry, w - 40, 48, 12, sel ? rgba(C_GOLD, 255) : rgba(0xFFFFFF, 16));
        const char* icon = r == 3 ? "\xE2\x8A\x98" : r == 0 ? (here >= 0 ? "\xE2\x80\x93" : "+") : r == 4 ? "\xE2\x96\xA3" : "\xE2\x98\x85";
        ui_text(FONT_UI_BOLD, 20, x + 46, ry + 11, sel ? rgba(C_INK, 255) : rgba(r == 3 ? 0xFF8A65 : C_GOLD, 255), ALIGN_CENTER, icon);
        ui_text(FONT_UI_BOLD, 19, x + 70, ry + 12, sel ? rgba(C_INK, 255) : rgba(C_TEXT, 235), ALIGN_LEFT, L[r]);
        wm_hit[ri] = (SDL_FRect){ x + 20, ry, w - 40, 48 };
        if (r == 0 && here < 0) {                     // (the arrows: taps change which channel)
            float lw = ui_text_width(FONT_UI_BOLD, 19, "Keep this in  ");
            wm_arrow[0] = (SDL_FRect){ x + 70 + lw - 10, ry, 34, 48 };
            float aw = ui_text_width(FONT_UI_BOLD, 19, lk);
            wm_arrow[1] = (SDL_FRect){ x + 70 + aw - 24, ry, 40, 48 };
        } else if (r == 0) wm_arrow[0].w = wm_arrow[1].w = 0;
    }
    char ft[120]; snprintf(ft, sizeof(ft), "%s choose  \xC2\xB7  %s select  \xC2\xB7  %s close", in_nav_label(0), in_nav_label(2), in_nav_label(3));
    ui_text(FONT_UI, 14, x + 30, y + h - 34, rgba(C_DIM, 220), ALIGN_LEFT, ft);
}

// Returns true when the key was used by the menu.
// The Updates card's button: check again / download and install / restart (Switch) or open
// the download page (PC).
static void upd_card_act(void) {
    char v[24]; int us = upd_state(v, sizeof(v));
    if (us != 2) { upd_check(UPD_REPO, APP_VERSION, UPD_ASSET); return; }
#ifdef __SWITCH__
    int is = upd_install_state(NULL, NULL, 0);
    if (is == 1) return;                                          // (downloading)
    if (is == 2) {                                                // ready: close, and the new one goes in on the way out
        // (No automatic restart: from a home-screen forwarder the Homebrew Menu's "start this next"
        // isn't there, and Switch 0f73dc6 ended on "closed because of an error". Start it again yourself.)
        log_printf("update: closing to put the new version in - start SPELUNKR again");
        quit_requested = true;
        return;
    }
    if (!nro_path[0]) { toast("Couldn't tell where SPELUNKR is on the SD card - get it from GitHub instead", -1, 0); return; }
    upd_install(nro_path);
#else
    const char* url = upd_page_url();
    if (url) { int r = SDL_OpenURL(url); log_printf("update: open %s (%s)", url, r == 0 ? "ok" : SDL_GetError()); }
#endif
}

static void tour_key(SDL_Keycode k);
static bool menu_key(SDL_Keycode k) {
    if (menu.card == 3) { ed_key(k); return true; }
    if (menu.card == 4) { fav_card_key(k); return true; }
    if (menu.card == 5) { pf_card_key(k); return true; }
    if (menu.card == 6) { pa_card_key(k); return true; }
    if (menu.card == 7) { ch_card_key(k); return true; }
    if (menu.card == 8) { pin_card_key(k); return true; }
    if (menu.card == 9) { name_card_key(k); return true; }
    if (menu.card == 10) { my_card_key(k); return true; }
    if (menu.card == 11) { ln_card_key(k); return true; }
    if (menu.card == 13) { tour_key(k); return true; }
    if (menu.card == 14 && (k == SDLK_RETURN || k == SDLK_KP_ENTER || k == SDLK_SPACE)) { upd_card_act(); return true; }
#ifndef __SWITCH__
    if (menu.card == 12 && (k == SDLK_RETURN || k == SDLK_KP_ENTER || k == SDLK_SPACE)) { open_logs_folder(); return true; }
#endif
    if (menu.card) {
        if (k == SDLK_ESCAPE || k == SDLK_BACKSPACE || k == SDLK_RETURN || k == SDLK_KP_ENTER || k == SDLK_SPACE) menu.card = 0;
        return true;
    }
    int n = page_rows(menu.page);
    int it = PAGES[menu.page][menu.row];
    switch (k) {
    case SDLK_ESCAPE: case SDLK_BACKSPACE: menu.open = false; break;
    case SDLK_UP: menu.row = (menu.row + n - 1) % n; break;
    case SDLK_DOWN: menu.row = (menu.row + 1) % n; break;
    case SDLK_TAB: case SDLK_PAGEDOWN: menu_goto_page((menu.page + 1) % NPAGES); break;
    case SDLK_PAGEUP: menu_goto_page((menu.page + NPAGES - 1) % NPAGES); break;
    case SDLK_LEFT: click(); menu_change(it, -1, false); break;
    case SDLK_RIGHT: click(); menu_change(it, +1, false); break;
    case SDLK_RETURN: case SDLK_KP_ENTER: case SDLK_SPACE: click(); menu_change(it, +1, true); break;
    default: break;
    }
    return true;
}

// Layout (shared by drawing and clicks)
#define MN_X 250.0f
#define MN_Y 72.0f
#define MN_W 780.0f
#define MN_H 576.0f
#define MN_TAB_Y (MN_Y + 86)
#define MN_TAB_STEP 142.0f
#define MN_TAB_W 134.0f
#define MN_ROWS_Y (MN_Y + 146)
#define MN_ROW_H (page_rows(menu.page) > 12 ? 29.0f : page_rows(menu.page) > 10 ? 32.0f : page_rows(menu.page) > 9 ? 35.0f : page_rows(menu.page) > 8 ? 38.0f : page_rows(menu.page) > 7 ? 43.0f : 46.0f)   // (rows clear the help line)
#define CARD_ROW_Y 150.0f
#define CARD_ROW_H 23.0f                 // (19 rows: every action plus "Reset" fit above the footer)

static float arrow_l_x[12];         // where each row's ‹ arrow was drawn (for clicks)

// A sideways drag on a setting with a value (volume, dimmer, look...): one step per 36 px.
static void menu_slide(float y0, float* acc) {
    if (menu.card) return;
    int r = (int)((y0 - MN_ROWS_Y + (MN_ROW_H < 46 ? 8 : 0)) / MN_ROW_H);
    if (y0 < MN_ROWS_Y || r < 0 || r >= page_rows(menu.page) || arrow_l_x[r] <= 0) return;   // (rows with ‹ › only)
    menu.row = r;
    int it = PAGES[menu.page][r];
    while (*acc > 36) { menu_change(it, +1, true); *acc -= 36; }
    while (*acc < -36) { menu_change(it, -1, true); *acc += 36; }
}

// The set's power button (80s, 90s frames): off like the sleep timer; a tap turns it back on.
static void power_off(void) {
    sleeping = true; powered_off = true;
    sleep_at = 0;
    menu.open = false; gui.open = false; wm.open = false;
    dp_stop();
    log_printf("tv: turned off (power button)");
}

// A tap / click on the picture while watching: the set's knobs and buttons when it's on a
// period TV, a double tap zooms a frame or room to full screen (and back), the banner opens
// the guide, a "favorite starting" notice opens the guide on it, a stopped tape retries;
// anywhere else shows what's on.
static void set_pressed(int what, int num) { set_press.what = what; set_press.num = num; set_press.at = SDL_GetTicks64(); }
static void set_spelunk(void) { click(); spelunk_at = SDL_GetTicks64(); spelunk(); }
static void vol_step(int d) {
    SDL_Event ke; SDL_zero(ke); ke.type = SDL_KEYDOWN; ke.key.keysym.sym = d > 0 ? SDLK_EQUALS : SDLK_MINUS; ke.key.windowID = SYNTH_KEY;
    SDL_PushEvent(&ke);
}
static void watch_tap(float mx, float my, uint64_t now) {
    int num = 0; float kx, ky;
    int vt = shown_view != VIEW_FULL ? view_touch(shown_view, mx, my, &num, &kx, &ky) : VT_NONE;
    switch (vt) {
    case VT_CH_UP: case VT_CH_DOWN: set_pressed(vt, 0); step_channel(vt == VT_CH_UP ? +1 : -1); return;
    case VT_CH_NUM: { char d[8]; snprintf(d, sizeof(d), "%d", num); click(); tune_dial(d); osd_until = now + 3000; return; }
    case VT_KNOB_CH:                                             // a tap on a knob: a notch that way
        if (num > 0) { char d[8]; snprintf(d, sizeof(d), "%d", num); click(); tune_dial(d); osd_until = now + 3000; }
        else step_channel(mx < kx ? -1 : +1);
        return;
    case VT_KNOB_VOL: vol_step(mx < kx ? -1 : +1); return;
    case VT_VOL_UP: case VT_VOL_DOWN: set_pressed(vt, 0); vol_step(vt == VT_VOL_UP ? +1 : -1); return;
    case VT_DIGIT: {                                             // the 80s keypad: punch in a channel number
        set_pressed(VT_DIGIT, num); click();
        size_t n = strlen(digits);
        if (n < 3) { digits[n] = (char)('0' + num); digits[n + 1] = 0; }
        digits_at = now;
        return;
    }
    case VT_SPELUNK: set_pressed(VT_SPELUNK, 0); set_spelunk(); return;
    case VT_POWER: set_pressed(VT_POWER, 0); click(); power_off(); return;
    default: break;
    }
    bool on_picture = shown_view == VIEW_FULL || vt == VT_SCREEN || (view_is_frame(shown_view) && mx >= 160 && mx < 1120);
    bool dbl = now - last_tap.at < 380 && fabsf(mx - last_tap.x) < 80 && fabsf(my - last_tap.y) < 80;
    last_tap.at = dbl ? 0 : now; last_tap.x = mx; last_tap.y = my;
    if (dbl && on_picture && (zoomed || active_view() != VIEW_FULL)) {
        zoomed = !zoomed;
        toast(zoomed ? "Full screen (double tap to go back to the TV)" : view_name(active_view()), -1, 0);
        log_printf("view: %s", zoomed ? "full screen for now" : "back on the set");
        return;
    }
    if (dp_state() == DP_ERROR) { char id_[64]; snprintf(id_, sizeof(id_), "%s", cfg.last); tune(id_); return; }
    if (pip_hit.w > 0 && hit(&pip_hit, mx, my)) { if (cfg.pip_mode == 2) pip_swap(); else { gui_open(&gui, G, cfg.last, guide_now_ms()); guide_refresh(); } return; }
    if (fav_heads_up() && hit(&crawl_hit, mx, my)) { fav_open_in_guide(crawl.fav_ch, crawl.fav_t); crawl.fav_ch = -1; return; }
    bool on_tv = shown_view != VIEW_FULL;                        // (on a set or in a room the banner is on its screen)
    if (banner_until > now + 300 && (on_tv ? on_picture : (mx >= 56 && mx < UI_W - 56 && my >= UI_H - 210 && my < UI_H - 92))) {   // the banner: the guide
        gui_open(&gui, G, cfg.last, guide_now_ms()); guide_refresh(); return;
    }
    banner_until = now + 5000;                                       // anywhere else: what's on
}

// Turning a set's knob with a finger or the mouse: the angle the pointer moves round the knob's
// centre turns it. The channel knob steps a channel every 30 degrees (clockwise = up); the
// volume knob's 270 degrees are the whole volume range.
// The chat's own buttons (the emoji row, the fold chip) sit over the set's side controls:
// they win (Switch 75403c0: an emoji over the 90s set's buttons pressed the set's button).
static bool over_chat_buttons(float x, float y) {
    if (!chat_ui.open) return false;
    if (chat_fold_hit.w > 0 && hit(&chat_fold_hit, x, y)) return true;
    for (int i = 0; i < SOCIAL_REACTIONS; i++) if (react_hit[i].w > 0 && hit(&react_hit[i], x, y)) return true;
    return false;
}
static bool knob_start(float x, float y) {
    knob.which = 0;
    if (over_chat_buttons(x, y)) return false;
    if (!view_is_frame(shown_view) || menu.open || gui.open || wm.open) return false;
    int num; float cx, cy;
    int vt = view_touch(shown_view, x, y, &num, &cx, &cy);
    if (vt != VT_KNOB_CH && vt != VT_KNOB_VOL) return false;
    knob.which = vt; knob.cx = cx; knob.cy = cy; knob.last = atan2f(y - cy, x - cx); knob.acc = 0; knob.turned = false;
    return true;
}
static void knob_move(float x, float y) {
    if (!knob.which) return;
    float a = atan2f(y - knob.cy, x - knob.cx);
    float d = remainderf(a - knob.last, 2 * (float)M_PI);
    knob.last = a;
    if ((x - knob.cx) * (x - knob.cx) + (y - knob.cy) * (y - knob.cy) < 64) return;   // too near the middle to tell
    knob.acc += d;
    if (fabsf(knob.acc) > 0.12f) knob.turned = true;
    if (!knob.turned) return;
    if (knob.which == VT_KNOB_CH) {
        ch_turn += d;
        const float NOTCH = (float)M_PI / 6;
        while (knob.acc >= NOTCH) { knob.acc -= NOTCH; step_channel(+1); }
        while (knob.acc <= -NOTCH) { knob.acc += NOTCH; step_channel(-1); }
    } else {
        float v = dp_volume() + d / (1.5f * (float)M_PI) * 2;
        v = v < 0 ? 0 : v > 2 ? 2 : v;
        dp_set_volume(v); cfg.volume = v;
        if (dp_muted() && d > 0) dp_set_muted(false);
        vol_until = SDL_GetTicks64() + 1500;
    }
}
static bool knob_end(void) {                     // true: it was turned (not a tap)
    bool t = knob.which && knob.turned;
    if (t && knob.which == VT_KNOB_VOL) config_save();
    knob.which = 0;
    return t;
}

static void menu_click(float x, float y) {
    if (menu.card == 3) {
        int r = (int)((y - CARD_ROW_Y) / CARD_ROW_H);
        if (y >= CARD_ROW_Y && r >= 0 && r <= A_N) { menu.ed_row = r; menu.ed_col = x > 840; ed_key(SDLK_RETURN); }
        else if (!menu.ed_capture) menu.card = 0;
        return;
    }
    if (menu.card == 4) {
        int r = (int)((y - CARD_ROW_Y) / 44);
        if (y >= CARD_ROW_Y && r >= 0 && r < fav_count()) { menu.fav_row = r; fav_card_key(SDLK_RETURN); }
        else menu.card = 0;
        return;
    }
    if (menu.card == 5) {
        int r = (int)((y - (CARD_ROW_Y + 14)) / 52);
        if (y >= CARD_ROW_Y + 14 && r >= 0 && r < pf_rows() && x > 290 && x < 990) { menu.pf_row = r; pf_activate(r); }
        else if (x < 290 || x > 990 || y < 90 || y > 630) pf_card_key(SDLK_ESCAPE);
        return;
    }
    if (menu.card == 6) {
        int r = (int)((y - (CARD_ROW_Y + 24)) / 52);
        if (y >= CARD_ROW_Y + 24 && r >= 0 && r < pa_rows() && x > 290 && x < 990) { menu.pf_act = r; pa_activate(r); }
        else if (x < 290 || x > 990 || y < 110 || y > 590) pa_card_key(SDLK_ESCAPE);
        return;
    }
    if (menu.card == 7) {
        int top = menu.ch_row > 8 ? menu.ch_row - 8 : 0;
        int r = (int)((y - (CARD_ROW_Y - 24)) / 42);
        if (y >= CARD_ROW_Y - 24 && r >= 0 && r < 10 && top + r < Gall->nch && x > 290 && x < 990) { menu.ch_row = top + r; ch_toggle(top + r); }
        else if (x < 290 || x > 990 || y < 50 || y > 670) ch_card_key(SDLK_ESCAPE);
        return;
    }
    if (menu.card == 8) {
        for (int i = 0; i < 12; i++) if (hit(&pin_hit[i], x, y)) { menu.pin_key = i; pin_press(i); return; }
        if (x < 390 || x > 890 || y < 70 || y > 650) pin_cancel();
        return;
    }
    if (menu.card == 9) { if (y < 220 || y > 470) name_card_key(SDLK_ESCAPE); return; }
    if (menu.card == 11) {
        for (int i = 0; i < 2; i++) if (ln_hit[i].w > 0 && hit(&ln_hit[i], x, y)) { menu.ln_row = i; ln_card_key(SDLK_RETURN); return; }
        if (x < 290 || x > 990 || y < 150 || y > 570) ln_card_key(SDLK_ESCAPE);
        return;
    }
    if (menu.card == 10) {                            // a row: pick it (again: open / play it); outside: back
        for (int i = 0; i < 12; i++) if (my_hit[i].w > 0 && hit(&my_hit[i], x, y)) {
            if (menu.my_row == my_hit_row[i]) my_card_key(SDLK_RETURN); else { menu.my_row = my_hit_row[i]; menu.my_armed = 0; }
            return;
        }
        if (x < 240 || x > 1040 || y < 40 || y > 680) my_card_key(SDLK_ESCAPE);
        return;
    }
    if (menu.card) { menu.card = 0; return; }
    if (x < MN_X || x > MN_X + MN_W || y < MN_Y || y > MN_Y + MN_H) { menu.open = false; return; }
    if (y >= MN_TAB_Y && y < MN_TAB_Y + 40) {
        int pg = (int)((x - (MN_X + 36)) / MN_TAB_STEP);
        if (pg >= 0 && pg < NPAGES && pg != menu.page) menu_goto_page(pg);
        return;
    }
    int r = (int)((y - MN_ROWS_Y + (MN_ROW_H < 46 ? 8 : 0)) / MN_ROW_H);
    if (y >= MN_ROWS_Y && r >= 0 && r < page_rows(menu.page)) {
        menu.row = r;
        click();
        int it = PAGES[menu.page][r];
        bool left = arrow_l_x[r] > 0 && x > arrow_l_x[r] - 24 && x < arrow_l_x[r] + 24;     // the ‹ arrow
        menu_change(it, left ? -1 : +1, true);
    }
}

static void menu_wheel(int dy) {
    if (menu.card == 3) { menu.ed_row = (menu.ed_row + A_N + 1 - (dy > 0 ? 1 : -1)) % (A_N + 1); return; }
    if (menu.card == 4) { int n = fav_count(); if (n) menu.fav_row = (menu.fav_row + n - (dy > 0 ? 1 : -1)) % n; return; }
    if (menu.card == 5) { pf_card_key(dy > 0 ? SDLK_UP : SDLK_DOWN); return; }
    if (menu.card == 6) { pa_card_key(dy > 0 ? SDLK_UP : SDLK_DOWN); return; }
    if (menu.card == 7) { ch_card_key(dy > 0 ? SDLK_UP : SDLK_DOWN); return; }
    if (menu.card == 10) { my_card_key(dy > 0 ? SDLK_UP : SDLK_DOWN); return; }
    if (menu.card == 11) { ln_card_key(dy > 0 ? SDLK_UP : SDLK_DOWN); return; }
    if (menu.card) return;
    int n = page_rows(menu.page);
    menu.row = (menu.row + n - (dy > 0 ? 1 : -1)) % n;
}

static const char* menu_label(int it) {
    static const char* L[M_N] = { "Look", "TV set", "Room", "Zoom", "Period color", "Guide in a room", "Dimmer", "Fullscreen", "Clock", "Controls bar", "Reactions", "Guide auto-scroll",
                                  "Volume", "Mute", "Sound sync", "Auto volume", "Waiting music", "Static while tuning", "Sound effects", "Captions",
                                  "Sleep timer", "Start with", "Profiles", "My channels", "3DS remote", "Favorite shows", "Controls", "Open logs folder", "Open rooms folder", "About SPELUNKR", "Quit SPELUNKR",
                                  "Lock controls", "Updates", "Stats", "Tips", "Picture-in-picture", "Picture-in-picture size" };
    return L[it];
}

static const char* menu_help(int it) {
    if (in_pad_mode()) switch (it) {   // a controller (always on the Switch): its buttons, not the keyboard's
    case M_ROOM: return "Put the TV in a room. The set above stays for when the room is off. ZL picks one, or flick the left stick sideways; double tap for full screen.";
    case M_ZOOM: return "Zoom into this tape's picture (remembered for it). Left stick up / down, or a pinch.";
    case M_VOL: return "Volume while watching: D-pad left / right.";
    case M_SYNC: return "For this tape only (remembered). + shows the picture earlier. L / R while watching.";
    case M_SLEEP: return "Stop playing after a while. Press any button to watch again.";
    case M_HELP: return "See and change every controller button.";
    default: break;
    }
    switch (it) {
    case M_LOOK: return "Clean, Scanlines, Trinitron (aperture grille), Consumer TV (slot mask, curved corners), Arcade (dot mask) or Studio PVM.";
    case M_VIEW: return "Watch on a period TV set: 50s, 70s, 80s or 90s. Turn its knobs, punch in channels, flip its Spelunk switch.";
    case M_ROOM: return "Put the TV in a room. The set above stays for when the room is off. V or swipe sideways; double tap for full screen.";
    case M_ERA: return "Each set and room colours the picture like a TV of its time: 1950s black and white, 1970s warm, 1980s cool.";
    case M_RGUIDE: return in_pad_mode() ? "In a room, the guide is a TV-guide book you hold and leaf through (right stick down lowers it), or the full-screen guide."
                                        : "In a room, the guide is a TV-guide book you hold and leaf through (drag it down or Shift+Down to see the TV), or the full-screen guide.";
    case M_ZOOM: return "Zoom into this tape's picture (remembered for it). Left stick up / down, Z and X, the mouse wheel or a pinch.";
    case M_SCENES: return "Rooms of your own go in here - the README in it says how.";
    case M_DIM: return "Darkens everything on screen - easier on the eyes at night.";
    case M_FULL: return "Fill the whole screen. Shortcut: F or F11.";
    case M_CLOCK: return "How times show on the clock, the banner and the guide.";
    case M_HINTS: return "The row of buttons along the bottom that shows when you press something.";
    case M_REACTS: return "Viewers' reactions float up over the picture as they happened. Send your own from the chat panel.";
    case M_VOL: return "Volume while watching: Left / Right (or + and -).";
    case M_MUTE: return "Silence the sound without changing the volume.";
    case M_MUZAK: return "Music while a channel tunes in (like the 3DS app's waiting room). Made up as it plays.";
    case M_STATIC: return "Soft TV static under the waiting music, and on its own during a short rebuffer.";
    case M_SYNC: return "For this tape only (remembered). + shows the picture earlier. Shoulder buttons or [ ] while watching.";
    case M_SCROLL: return "After a few seconds without input the guide rolls slowly through every channel, like the old cable guide channel.";
    case M_SFX: return "The dial clunk and a flash of static (and a stranger's station) when you change channel, plus button clicks.";
    case M_CAPS: return "Subtitles under the picture when the tape has them (about a third do; most are archive.org's automatic ones).";
    case M_PROFILES: return "Up to 4 people, each with their own channels and favorites. A kid profile only sees the channels you allow.";
    case M_SLEEP: return "Stop playing after a while. Press any key to watch again.";
    case M_START: return "What plays when the app opens: the channel you were watching, or a surprise.";
    case M_LINK: return "Use a New 3DS running SPELUNKR as a remote and second screen: on the 3DS, Settings > APP > TV remote > On.";
    case M_MINE: return "Channels of your own: programs you kept, playing in a loop. Add, rename, delete or reorder them, or their programs.";
    case M_FAVS: return "Shows you've starred, and when they're on next. Star a show with its button while watching.";
    case M_HELP: return "See and change every key and controller button.";
    case M_LOGS: return "Logs help track down bugs - each run writes one.";
    case M_ABOUT: return "Version and credits.";
    case M_QUIT: return "Close the app.";
    case M_AUTOVOL: return "Evens out loud and quiet tapes, so one channel isn't a whisper and the next a shout.";
    case M_LOCK: return in_pad_mode() ? "Ignore every button and the touch screen (for little hands). Hold L + R and press Y to unlock."
                                      : "Ignore keys, the mouse and the controller (for little hands). Ctrl+Alt+L, or L + R + Y on a controller, unlocks.";
#ifdef __SWITCH__
    case M_UPDATES: return "Check GitHub for a newer SPELUNKR and install it on the SD card (checked against GitHub's fingerprint).";
    case M_STATS: return "What the player is doing: speed, picture, frames, buffer, how far behind live.";
#else
    case M_UPDATES: return "Check GitHub for a newer SPELUNKR (it's checked when the app opens, too).";
    case M_STATS: return "What the player is doing: speed, picture, frames, buffer, how far behind live. The logs folder is here too.";
#endif
    case M_TIPS: return "A few things worth knowing.";
    case M_PIP: return in_pad_mode() ? "A window in the corner: a mini guide or a second channel. While watching: right stick left / right switches it, up / down changes its channel."
                                     : "A window in the corner: a mini guide or a second channel. While watching: Shift+Left / Right switches it, Shift+Up / Down changes its channel.";
    case M_PIPSIZE: return "How big the picture-in-picture window is.";
    default: return "";
    }
}

static void menu_value(int it, char* out, size_t n) {
    uint64_t now = SDL_GetTicks64();
    out[0] = 0;
    switch (it) {
    case M_LOOK: snprintf(out, n, "%s", ui_crt_name(cfg.crt)); break;
    case M_VIEW: snprintf(out, n, "%s", cfg.frame ? view_name(cfg.frame) : "None (full screen)"); break;
    case M_ROOM: { int r = cfg.room[0] ? view_find_room(cfg.room) : -1; snprintf(out, n, "%s%s", r >= 0 ? view_name(r) : "Off", r >= 0 && view_room_is_user(r) ? " (yours)" : ""); break; }
    case M_ERA: snprintf(out, n, "%s", cfg.era_color ? "On" : "Off"); break;
    case M_RGUIDE: snprintf(out, n, "%s", cfg.room_guide ? "Book" : "Full screen"); break;
    case M_ZOOM: if (in_room_now()) { if (cfg.room_zoom > 1.001f) snprintf(out, n, "%.1fx (on the room's TV)", cfg.room_zoom); else snprintf(out, n, "Whole room"); break; }
                 if (cur_zoom > 1.001f) snprintf(out, n, "%.1fx (this tape)", cur_zoom); else snprintf(out, n, "Off"); break;
    case M_DIM: if (cfg.dim) snprintf(out, n, "%d%% darker", cfg.dim * 10); else snprintf(out, n, "Off"); break;
    case M_FULL: snprintf(out, n, "%s", cfg.fullscreen ? "On" : "Off"); break;
    case M_CLOCK: snprintf(out, n, "%s", cfg.clock24 ? "24-hour" : "12-hour"); break;
    case M_HINTS: snprintf(out, n, "%s", cfg.hints ? "Show" : "Hide"); break;
    case M_REACTS: snprintf(out, n, "%s", cfg.reacts ? "On" : "Off"); break;
    case M_VOL: {
        int bars = (int)(dp_volume() * 8 + 0.5f);
        int k = 0;
        for (int i = 0; i < 16 && k < (int)n - 1; i++) out[k++] = i < bars ? '|' : '.';
        out[k] = 0;
        break;
    }
    case M_MUTE: snprintf(out, n, "%s", dp_muted() ? "On" : "Off"); break;
    case M_MUZAK: snprintf(out, n, "%s", cfg.muzak ? muzak_style_name(cfg.muzak - 1) : "Off"); break;
    case M_STATIC: snprintf(out, n, "%s", cfg.tv_static ? "On" : "Off"); break;
    case M_SFX: snprintf(out, n, "%s", cfg.sfx ? "On" : "Off"); break;
    case M_CAPS: snprintf(out, n, "%s", cfg.captions ? "On" : "Off"); break;
    case M_SCROLL: snprintf(out, n, "%s", cfg.autoscroll ? "On" : "Off"); break;
    case M_PROFILES: snprintf(out, n, "%s%s", prof_me()->name, prof_me()->kid ? " (kid)" : ""); break;
    case M_SYNC:
        if (!cfg.av_offset) snprintf(out, n, "In sync");
        else snprintf(out, n, "Picture %+d ms", cfg.av_offset);
        break;
    case M_SLEEP:
        if (!sleep_at) snprintf(out, n, "Off");
        else snprintf(out, n, "%d min left", (int)((sleep_at - (now < sleep_at ? now : sleep_at)) / 60000 + 1));
        break;
    case M_START: snprintf(out, n, "%s", cfg.start_mode ? "Spelunk (random)" : "Last channel"); break;
    case M_LINK: if (!cfg.link) snprintf(out, n, "Off"); else if (link_host_count()) snprintf(out, n, "%d linked", link_host_count()); else snprintf(out, n, "On"); break;
    case M_MINE: snprintf(out, n, "%d", mine_count_channels()); break;
    case M_FAVS: snprintf(out, n, "%d", fav_count()); break;
    case M_AUTOVOL: snprintf(out, n, "%s", cfg.auto_vol ? "On" : "Off"); break;
    case M_PIP: snprintf(out, n, "%s", cfg.pip_mode == 1 ? "Mini guide" : cfg.pip_mode == 2 ? "Second channel" : "Off"); break;
    case M_PIPSIZE: snprintf(out, n, "%s", cfg.pip_size == 2 ? "Large" : cfg.pip_size == 1 ? "Medium" : "Small"); break;
    case M_UPDATES: { char v[24]; int us = upd_state(v, sizeof(v));
        if (us == 2) snprintf(out, n, "v%s is out", v); else if (us == 1) snprintf(out, n, "Up to date"); else snprintf(out, n, "v" APP_VERSION); break; }
    default: break;
    }
}

static bool menu_has_arrows(int it) { return it <= M_START || it == M_PIP || it == M_PIPSIZE; }   // (M_ZOOM's < > step 0.1x)

static void draw_card(const char* title, const char* const* lines, int nlines) {
    float w = 760, h = 96 + nlines * 34.0f, x = (UI_W - w) / 2, y = (UI_H - h) / 2;
    ui_round_rect(x + 6, y + 12, w, h, 20, rgba(0, 110));
    ui_round_rect_grad(x, y, w, h, 20, rgba(C_INK, MENU_A), rgba(C_INDIGO, MENU_A - 6));
    ui_round_outline(x, y, w, h, 20, 1, rgba(0xFFFFFF, 30));
    ui_text(FONT_VCR, 40, x + 36, y + 22, rgba(C_GOLD, 255), ALIGN_LEFT, title);
    for (int i = 0; i < nlines; i++) {
        const char* l = lines[i];
        const char* tab = strchr(l, '\t');
        if (tab) {
            char key[48]; size_t kl = (size_t)(tab - l); if (kl > sizeof(key) - 1) kl = sizeof(key) - 1;
            memcpy(key, l, kl); key[kl] = 0;
            ui_text(FONT_UI_BOLD, 17, x + 36, y + 78 + i * 34, rgba(C_GOLD, 255), ALIGN_LEFT, key);
            ui_text_fit(FONT_UI, 17, x + 250, y + 78 + i * 34, rgba(C_TEXT, 255), ALIGN_LEFT, w - 286, tab + 1);
        } else ui_text_fit(FONT_UI, 17, x + 36, y + 78 + i * 34, rgba(C_TEXT, 255), ALIGN_LEFT, w - 72, l);
    }
}

// A big panel for the editor and favorites (same look as the menu).
static void draw_panel(float x, float y, float w, float h, const char* title) {
    ui_round_rect(x + 6, y + 14, w, h, 22, rgba(0, 110));
    ui_round_rect_grad(x, y, w, h, 22, rgba(C_INK, MENU_A), rgba(C_INDIGO, MENU_A - 6));
    ui_round_outline(x, y, w, h, 22, 1, rgba(0xFFFFFF, 28));
    ui_text(FONT_VCR, 40, x + 36, y + 20, rgba(C_GOLD, 255), ALIGN_LEFT, title);
}

static const char* pad_or_key_x(void) { return in_pad_mode() ? in_button_label(SDL_CONTROLLER_BUTTON_X) : "Del"; }
static void footer_hints(float x, float y, const char* extra) {
    char t[200];
    snprintf(t, sizeof(t), "%s choose  \xC2\xB7  %s select  \xC2\xB7  %s back%s%s",
             in_nav_label(0), in_nav_label(2), in_nav_label(3), extra ? "  \xC2\xB7  " : "", extra ? extra : "");
    ui_text(FONT_UI, 14, x, y, rgba(C_DIM, 220), ALIGN_LEFT, t);
}

static void draw_controls_editor(void) {
    float x = 200, y = 60, w = 880, h = 600;
    draw_panel(x, y, w, h, "CONTROLS");
    ui_text(FONT_UI_BOLD, 13, x + 470, CARD_ROW_Y - 24, rgba(C_DIM, 255), ALIGN_CENTER, "KEYBOARD");
    ui_text(FONT_UI_BOLD, 13, x + 720, CARD_ROW_Y - 24, rgba(C_DIM, 255), ALIGN_CENTER, "CONTROLLER");
    for (int r = 0; r <= A_N; r++) {
        float ry = CARD_ROW_Y + r * CARD_ROW_H;
        bool sel = r == menu.ed_row;
        if (sel) ui_round_rect(x + 24, ry - 2, w - 48, CARD_ROW_H, 8, rgba(C_ROW, 255));
        if (r == A_N) { ui_text(FONT_UI_BOLD, 16, x + 44, ry + 2, rgba(0xFF8A65, sel ? 255 : 210), ALIGN_LEFT, "Reset all to defaults"); continue; }
        ui_text(FONT_UI_BOLD, 16, x + 44, ry + 2, rgba(C_TEXT, sel ? 255 : 210), ALIGN_LEFT, in_action_name((Action)r));
        for (int c = 0; c < 2; c++) {
            float cx = x + (c ? 720 : 470);
            bool cap = sel && menu.ed_capture == c + 1;
            const char* v = cap ? (c ? "press a button..." : "press a key...")
                                : (c ? in_button_label(in_button((Action)r)) : in_key_label(in_key((Action)r)));
            if (sel && c == menu.ed_col) ui_round_outline(cx - 110, ry - 1, 220, CARD_ROW_H - 2, 7, 2, rgba(C_GOLD, 255));
            ui_text(FONT_UI_BOLD, 16, cx, ry + 2, cap ? rgba(C_GOLD, 255) : rgba(0xFFFFFF, sel ? 255 : 200), ALIGN_CENTER, v);
        }
    }
    float fy = y + h - 64;
    ui_rect(x + 24, fy - 10, w - 48, 1, rgba(0xFFFFFF, 26));
    ui_text_fit(FONT_UI, 14, x + 36, fy, rgba(C_DIM, 255), ALIGN_LEFT, w - 72,
                "Always work: arrows / D-pad, Enter / A, 0-9, PgUp / PgDn. Shoulder buttons: picture timing ([ ] on a keyboard).");
    footer_hints(x + 36, fy + 26, menu.ed_capture == 2 ? "keyboard Esc cancels" : "\xE2\x86\x90\xE2\x86\x92 key / button  \xC2\xB7  Del clears");
}

static void draw_favorites(void) {
    float x = 200, y = 60, w = 880, h = 600;
    draw_panel(x, y, w, h, "FAVORITE SHOWS");
    int n = fav_count();
    if (!n) {
        ui_text_block(FONT_UI, 19, UI_W / 2, 300, 640, rgba(C_TEXT, 230),
                      "No favorites yet. While a show is on, press its star button (or B on the keyboard) to add it - every episode on every channel counts.");
    }
    double now = guide_now_ms();
    int top = menu.fav_row > 8 ? menu.fav_row - 8 : 0;
    for (int r = top; r < n && r < top + 10; r++) {
        float ry = CARD_ROW_Y + (r - top) * 44;
        bool sel = r == menu.fav_row;
        if (sel) ui_round_rect(x + 24, ry - 4, w - 48, 40, 10, rgba(C_ROW, 255));
        ui_text(FONT_UI_BOLD, 20, x + 44, ry + 2, rgba(C_GOLD, 255), ALIGN_LEFT, "\xE2\x98\x85");
        ui_text_fit(FONT_UI_BOLD, 19, x + 76, ry + 3, rgba(C_TEXT, sel ? 255 : 220), ALIGN_LEFT, 430, fav_get(r));
        int ch; const GuideEntry* e; char when[120];
        if (fav_next(r, &ch, &e)) {
            char hm[16]; fmt_clock(hm, sizeof(hm), e->start_ms, true);
            if (e->start_ms <= now) snprintf(when, sizeof(when), "ON NOW \xC2\xB7 %s", chlabel(G->ch[ch].dial, G->ch[ch].name));
            else {
                int mins = (int)((e->start_ms - now) / 60000);
                if (mins < 60) snprintf(when, sizeof(when), "in %d min \xC2\xB7 %s", mins, chlabel(G->ch[ch].dial, G->ch[ch].name));
                else snprintf(when, sizeof(when), "%s \xC2\xB7 %s", hm, chlabel(G->ch[ch].dial, G->ch[ch].name));
            }
            ui_text_fit(FONT_UI, 16, x + w - 44, ry + 5, e->start_ms <= now ? rgba(C_GOLD, 255) : rgba(C_DIM, 255), ALIGN_RIGHT, 330, when);
        } else ui_text(FONT_UI, 16, x + w - 44, ry + 5, rgba(C_DIM, 160), ALIGN_RIGHT, "not in the guide right now");
    }
    float fy = y + h - 64;
    ui_rect(x + 24, fy - 10, w - 48, 1, rgba(0xFFFFFF, 26));
    ui_text_fit(FONT_UI, 14, x + 36, fy, rgba(C_DIM, 255), ALIGN_LEFT, w - 72,
                "Select: watch it if it's on now, or see it in the guide. You'll get a heads-up when a favorite starts.");
    footer_hints(x + 36, fy + 26, in_pad_mode() ? "X removes" : "Del removes");
}

// ---- drawing the profile cards
static void draw_profiles_card(void) {
    float x = 290, y = 90, w = 700, h = 540;
    draw_panel(x, y, w, h, menu.picker ? "WHO'S WATCHING?" : "PROFILES");
    int n = prof_count(), rows = pf_rows();
    for (int r = 0; r < rows; r++) {
        float ry = CARD_ROW_Y + 20 + r * 52;
        bool sel = r == menu.pf_row;
        if (sel) ui_round_rect(x + 24, ry - 6, w - 48, 46, 12, rgba(C_ROW, 255));
        if (r < n) {
            const Profile* q = prof_at(r);
            Rgba dot = q->kid ? rgba(0x6FD3FF, 255) : rgba(C_GOLD, 255);
            ui_ellipse(x + 58, ry + 17, 15, 15, dot);
            char ini[8]; snprintf(ini, sizeof(ini), "%c", q->name[0] ? q->name[0] : '?');
            ui_text(FONT_UI_BOLD, 17, x + 58, ry + 5, rgba(C_INK, 255), ALIGN_CENTER, ini);
            ui_text_fit(FONT_UI_BOLD, 21, x + 88, ry + 4, rgba(C_TEXT, sel ? 255 : 220), ALIGN_LEFT, 360, q->name);
            char tag[60] = "";
            if (q->kid) snprintf(tag, sizeof(tag), "KID");
            if (r == prof_cur()) snprintf(tag + strlen(tag), sizeof(tag) - strlen(tag), "%sWATCHING", tag[0] ? " \xC2\xB7 " : "");
            if (tag[0]) ui_text(FONT_MONO, 14, x + w - 48, ry + 9, rgba(r == prof_cur() ? C_GOLD : C_DIM, 255), ALIGN_RIGHT, tag);
        } else if (r == n && n < PROF_MAX) ui_text(FONT_UI_BOLD, 20, x + 88, ry + 5, rgba(C_GOLD, sel ? 255 : 210), ALIGN_LEFT, "+  New profile");
        else ui_text(FONT_UI_BOLD, 20, x + 88, ry + 5, rgba(C_TEXT, sel ? 255 : 200), ALIGN_LEFT, "Change kid PIN");
    }
    float fy = y + h - 64;
    ui_rect(x + 24, fy - 10, w - 48, 1, rgba(0xFFFFFF, 26));
    ui_text_fit(FONT_UI, 14, x + 36, fy, rgba(C_DIM, 255), ALIGN_LEFT, w - 72, menu.picker
                ? "Each profile has its own channels and favorites."
                : "Kid profiles only see the channels you allow, and need the PIN to leave or change settings.");
    footer_hints(x + 36, fy + 26, NULL);
}

static void draw_prof_actions(void) {
    const Profile* q = prof_at(menu.pf_sel);
    if (!q) return;
    float x = 290, y = 110, w = 700, h = 480;
    char title[60]; snprintf(title, sizeof(title), "%s", q->name);
    draw_panel(x, y, w, h, title);
    int shown = 0;
    for (int i = 0; i < Gall->nch; i++) shown += prof_shows(q, Gall->ch[i].id);
    char chv[40]; snprintf(chv, sizeof(chv), "%d of %d", shown, Gall->nch);
    const char* L[5] = { "Watch as this profile", "Channels", "Rename", "Kid profile", pa_armed ? "Delete - press again to confirm" : "Delete profile" };
    const char* V[5] = { menu.pf_sel == prof_cur() ? "watching now" : "", chv, "", q->kid ? "On" : "Off", "" };
    for (int r = 0; r < pa_rows(); r++) {
        float ry = CARD_ROW_Y + 30 + r * 52;
        bool sel = r == menu.pf_act;
        if (sel) ui_round_rect(x + 24, ry - 6, w - 48, 46, 12, rgba(C_ROW, 255));
        ui_text(FONT_UI_BOLD, 21, x + 52, ry + 4, r == 4 ? rgba(0xFF8A65, 255) : rgba(C_TEXT, sel ? 255 : 215), ALIGN_LEFT, L[r]);
        if (V[r][0]) ui_text(FONT_UI, 19, x + w - 52, ry + 6, rgba(C_DIM, 255), ALIGN_RIGHT, V[r]);
    }
    float fy = y + h - 64;
    ui_rect(x + 24, fy - 10, w - 48, 1, rgba(0xFFFFFF, 26));
    ui_text_fit(FONT_UI, 14, x + 36, fy, rgba(C_DIM, 255), ALIGN_LEFT, w - 72,
                q->kid ? "Kid: only ticked channels, Spelunk picks among them, and leaving needs the PIN."
                       : "Hidden channels are skipped by up / down, the guide, the number keys and Spelunk.");
    footer_hints(x + 36, fy + 26, NULL);
}

static void draw_chan_card(void) {
    const Profile* q = prof_at(menu.pf_sel);
    if (!q) return;
    float x = 290, y = 50, w = 700, h = 620;
    draw_panel(x, y, w, h, q->kid ? "ALLOWED CHANNELS" : "CHANNELS");
    int n = Gall->nch;
    if (!n) ui_text(FONT_UI, 19, UI_W / 2, 300, rgba(C_DIM, 255), ALIGN_CENTER, "The lineup hasn't loaded yet.");
    int top = menu.ch_row > 8 ? menu.ch_row - 8 : 0;
    for (int r = top; r < n && r < top + 10; r++) {
        float ry = CARD_ROW_Y - 20 + (r - top) * 42;
        bool sel = r == menu.ch_row, on = prof_shows(q, Gall->ch[r].id);
        if (sel) ui_round_rect(x + 24, ry - 4, w - 48, 38, 10, rgba(C_ROW, 255));
        ui_round_outline(x + 44, ry + 3, 24, 24, 6, 2, rgba(on ? C_GOLD : 0x8088A8, 255));
        if (on) ui_text(FONT_UI_BOLD, 18, x + 56, ry + 3, rgba(C_GOLD, 255), ALIGN_CENTER, "\xE2\x9C\x93");
        char d[64]; snprintf(d, sizeof(d), "%s", Gall->ch[r].dial[0] ? chlabel(Gall->ch[r].dial, Gall->ch[r].name) + 3 : Gall->ch[r].name);
        ui_text_fit(FONT_UI_BOLD, 19, x + 86, ry + 3, rgba(C_TEXT, on ? 255 : 140), ALIGN_LEFT, w - 140, d);
    }
    float fy = y + h - 64;
    ui_rect(x + 24, fy - 10, w - 48, 1, rgba(0xFFFFFF, 26));
    ui_text_fit(FONT_UI, 14, x + 36, fy, rgba(C_DIM, 255), ALIGN_LEFT, w - 72, "Ticked channels show for this profile. Select to tick or untick.");
    footer_hints(x + 36, fy + 26, NULL);
}

static void draw_pin_card(void) {
    float x = 390, y = 70, w = 500, h = 580;
    draw_panel(x, y, w, h, "KID PIN");
    const char* what = menu.pin_for == PIN_APP ? "Enter the PIN to change settings or profiles"
                     : menu.pin_for == PIN_SET ? "Choose a 4-digit PIN for kid profiles" : "Enter it again to confirm";
    uint64_t now = SDL_GetTicks64();
    bool bad = now < menu.pin_bad_until;
    ui_text_fit(FONT_UI, 17, x + w / 2, y + 74, bad ? rgba(0xFF8A65, 255) : rgba(C_TEXT, 230), ALIGN_CENTER, w - 60,
                bad ? (menu.pin_for == PIN_APP ? "Wrong PIN - try again" : "Those didn't match - start over") : what);
    float shake = bad ? sinf((float)now * 0.06f) * 6 : 0;
    for (int i = 0; i < 4; i++) {
        float bx = x + w / 2 - 130 + i * 68 + shake;
        ui_round_rect(bx, y + 114, 56, 64, 10, rgba(0xFFFFFF, 20));
        if (i < (int)strlen(menu.pin)) ui_ellipse(bx + 28, y + 146, 9, 9, rgba(C_GOLD, 255));
    }
    static const char* K[12] = { "1", "2", "3", "4", "5", "6", "7", "8", "9", "\xE2\x8C\xAB", "0", "OK" };
    for (int i = 0; i < 12; i++) {
        float kx = x + w / 2 - 150 + (i % 3) * 104, ky = y + 204 + (i / 3) * 74;
        bool sel = i == menu.pin_key;
        ui_round_rect(kx, ky, 92, 62, 14, sel ? rgba(C_GOLD, 255) : rgba(0xFFFFFF, 22));
        ui_text(FONT_UI_BOLD, 26, kx + 46, ky + 14, sel ? rgba(C_INK, 255) : rgba(C_TEXT, 240), ALIGN_CENTER, K[i]);
        pin_hit[i] = (SDL_FRect){ kx, ky, 92, 62 };
    }
}

static void draw_my_card(void) {
    float x = 240, y = 40, w = 800, h = 640;
    int c = menu.my_ch, n = c < 0 ? mine_count_channels() + 1 : mine_count(c);
    char head[80];
    if (c < 0) snprintf(head, sizeof(head), "MY CHANNELS");
    else { snprintf(head, sizeof(head), "%s", mine_name(c)); for (char* q = head; *q; q++) if (*q >= 'a' && *q <= 'z') *q -= 32; }
    draw_panel(x, y, w, h, head);
    for (int i = 0; i < 12; i++) my_hit[i].w = 0;
    if (c >= 0 && !n) ui_text(FONT_UI, 19, UI_W / 2, 300, rgba(C_DIM, 255), ALIGN_CENTER, "Nothing kept here yet - keep a program with its menu while you watch.");
    int top = menu.my_row > 9 ? menu.my_row - 9 : 0;
    for (int r = top, i = 0; r < n && i < 11; r++, i++) {
        float ry = CARD_ROW_Y - 20 + i * 44;
        bool sel = r == menu.my_row, armed = sel && menu.my_armed == r + 1;
        if (sel) ui_round_rect(x + 24, ry - 4, w - 48, 40, 10, armed ? rgba(0x8A2A20, 255) : rgba(C_ROW, 255));
        my_hit[i] = (SDL_FRect){ x + 24, ry - 4, w - 48, 40 }; my_hit_row[i] = r;
        char t[260], v[64] = "";
        if (c < 0 && r == n - 1) snprintf(t, sizeof(t), "+  New channel");
        else if (c < 0) {
            snprintf(t, sizeof(t), "%s", mine_name(r));
            int k = mine_count(r);
            snprintf(v, sizeof(v), k ? "%d program%s" : "empty (not in the guide)", k, k == 1 ? "" : "s");
            if (!strcmp(cfg.last, mine_channel_id(r))) strncat(v, "  \xC2\xB7  on now", sizeof(v) - strlen(v) - 1);
        } else {
            const MineItem* it = mine_item(c, r);
            snprintf(t, sizeof(t), "%d.  %s%s%s%s", r + 1, it->title, it->year[0] ? " (" : "", it->year, it->year[0] ? ")" : "");
            int s_ = (int)(it->length_ms / 1000);
            if (s_ >= 3600) snprintf(v, sizeof(v), "%d:%02d:%02d", s_ / 3600, s_ / 60 % 60, s_ % 60); else snprintf(v, sizeof(v), "%d:%02d", s_ / 60, s_ % 60);
        }
        if (armed) snprintf(v, sizeof(v), "%s again to delete", pad_or_key_x());
        ui_text_fit(FONT_UI_BOLD, 19, x + 44, ry + 3, rgba(C_TEXT, 255), ALIGN_LEFT, w - 330, t);
        ui_text(FONT_UI, 15, x + w - 44, ry + 6, armed ? rgba(0xFFD0C0, 255) : rgba(C_DIM, 255), ALIGN_RIGHT, v);
    }
    float fy = y + h - 64;
    ui_rect(x + 24, fy - 10, w - 48, 1, rgba(0xFFFFFF, 26));
    char t[240];
    bool pad = in_pad_mode();
    const char* mv = pad ? in_nav_label(4) : "PgUp PgDn";
    if (c < 0) snprintf(t, sizeof(t), "%s move  \xC2\xB7  %s rename  \xC2\xB7  %s delete  \xC2\xB7  select: its programs", mv, pad ? in_button_label(SDL_CONTROLLER_BUTTON_Y) : "R", pad_or_key_x());
    else snprintf(t, sizeof(t), "%s move  \xC2\xB7  %s remove  \xC2\xB7  select: play from there  \xC2\xB7  it loops, and carries on where you left it", mv, pad_or_key_x());
    ui_text_fit(FONT_UI, 14, x + 36, fy, rgba(C_DIM, 255), ALIGN_LEFT, w - 72, t);
    footer_hints(x + 36, fy + 26, NULL);
}

static void draw_link_card(void) {
    float x = 290, y = 150, w = 700, h = 420;
    draw_panel(x, y, w, h, "3DS REMOTE");
    const char* L[2] = { "3DS remote", "Forget paired 3DSes" };
    char v0[64], v1[64];
    snprintf(v0, sizeof(v0), "%s", !cfg.link ? "Off" : link_host_count() ? "On" : "On \xC2\xB7 waiting for a 3DS");
    snprintf(v1, sizeof(v1), "%s", menu.ln_armed ? "Again to forget" : "");
    const char* V[2] = { v0, v1 };
    for (int r = 0; r < 2; r++) {
        float ry = y + 90 + r * 50;
        bool sel = r == menu.ln_row;
        if (sel) ui_round_rect(x + 24, ry - 4, w - 48, 42, 10, menu.ln_armed && r == 1 ? rgba(0x8A2A20, 255) : rgba(C_ROW, 255));
        ui_text(FONT_UI_BOLD, 19, x + 44, ry + 4, rgba(C_TEXT, 255), ALIGN_LEFT, L[r]);
        ui_text(FONT_UI, 17, x + w - 44, ry + 6, rgba(r == 0 && cfg.link ? C_GOLD : C_DIM, 255), ALIGN_RIGHT, V[r]);
        ln_hit[r] = (SDL_FRect){ x + 24, ry - 4, w - 48, 42 };
    }
    char st[120];
    if (cfg.link && link_host_count()) snprintf(st, sizeof(st), "%d 3DS%s linked now.", link_host_count(), link_host_count() == 1 ? "" : "es");
    else snprintf(st, sizeof(st), "No 3DS linked right now.");
    ui_text(FONT_UI_BOLD, 17, x + 44, y + 210, rgba(C_TEXT, 230), ALIGN_LEFT, st);
    ui_text_block(FONT_UI, 16, x + w / 2, y + 244, w - 88, rgba(C_DIM, 255),
                  "On a New 3DS with SPELUNKR: Settings > APP > TV remote (PC/Switch) > On, on the same Wi-Fi. "
                  "The first time, type the 4-digit code this TV shows. Then the 3DS's guide, dial, volume, "
                  "mute and pause work this TV, and it follows what's on.");
    footer_hints(x + 36, y + h - 38, NULL);
}

static void draw_name_card(void) {
    float x = 340, y = 220, w = 600, h = 250;
    draw_panel(x, y, w, h, "NAME");
    ui_round_rect(x + 36, y + 90, w - 72, 56, 12, rgba(0xFFFFFF, 22));
    char t[MINE_NAME + 4]; snprintf(t, sizeof(t), "%s%s", menu.name, (SDL_GetTicks64() / 500) % 2 ? "_" : " ");
    ui_text_fit(FONT_UI_BOLD, 26, x + 56, y + 102, rgba(C_TEXT, 255), ALIGN_LEFT, w - 112, t);
    ui_text(FONT_UI, 14, x + 36, y + h - 48, rgba(C_DIM, 220), ALIGN_LEFT, "Type a name  \xC2\xB7  Enter saves  \xC2\xB7  Esc cancels");
}

static void draw_stats_card(void) {
    static char l[11][160];
    const char* L[11]; int n = 0;
    DpStats st; dp_stats(&st);
    int on = guide_online();
    snprintf(l[n++], sizeof(l[0]), "Version\tv%s (build %s) for %s", APP_VERSION, BUILD_ID, PLATFORM_NAME);
    snprintf(l[n++], sizeof(l[0]), "Network\t%s", on == 1 ? "online" : on == 0 ? "NO SIGNAL - can't reach spelunkr.tv" : "checking...");
    snprintf(l[n++], sizeof(l[0]), "Download\t%.0f KB/s", st.kbs);
    if (st.w) snprintf(l[n++], sizeof(l[0]), "Picture\t%d x %d \xC2\xB7 %s decoder", st.w, st.h, st.decoder ? st.decoder : "software");
    else snprintf(l[n++], sizeof(l[0]), "Picture\tnone right now");
    snprintf(l[n++], sizeof(l[0]), "Frames\t%.1f decoded \xC2\xB7 %.1f shown a second \xC2\xB7 %u late", st.decoded_fps, st.shown_fps, st.late_frames);
    snprintf(l[n++], sizeof(l[0]), "Buffered\t%.1f s", dp_buffered_ms() / 1000.0);
    { char lg[24]; double lag = dp_live_lag_ms(); if (lag > 500) { fmt_lag(lg, sizeof(lg), lag); snprintf(l[n++], sizeof(l[0]), "Live\t%s behind", lg); } else snprintf(l[n++], sizeof(l[0]), "Live\ton time"); }
    snprintf(l[n++], sizeof(l[0]), "Volume\t%d%%%s", (int)(dp_volume() * 100 + 0.5f), cfg.auto_vol ? "" : "");
    if (cfg.auto_vol) snprintf(l[n - 1] + strlen(l[n - 1]), sizeof(l[0]) - strlen(l[n - 1]), " \xC2\xB7 auto volume x%.2f", dp_auto_gain());
    snprintf(l[n++], sizeof(l[0]), "Tuning\t%s", guide_status()[0] ? guide_status() : "fine");
#ifdef __SWITCH__
    snprintf(l[n++], sizeof(l[0]), "Logs\tsdmc:/switch/spelunkr/logs (newest last)");
#else
    snprintf(l[n++], sizeof(l[0]), "Logs\tEnter opens the logs folder");
#endif
    for (int i = 0; i < n; i++) L[i] = l[i];
    draw_card("STATS", L, n);
}

// ---- the welcome tour (card 13): a few pages, one idea each, with a picture (assets/tour.bmp:
// five 320x220 illustrations side by side) and the buttons that go with it. First run, and
// Menu > APP > Tips.
#define TOUR_N 5
static SDL_Texture* tour_tex; static bool tour_tried;
static void tour_close(void) {
    menu.card = 0;
    if (menu.tour_first) { menu.open = false; menu.tour_first = false; }
}
static void tour_key(SDL_Keycode k) {
    int was = menu.tour_page;
    switch (k) {
    case SDLK_RIGHT: case SDLK_RETURN: case SDLK_KP_ENTER: case SDLK_SPACE:
        if (menu.tour_page + 1 < TOUR_N) menu.tour_page++; else { tour_close(); return; }
        break;
    case SDLK_LEFT: case SDLK_BACKSPACE:
        if (menu.tour_page > 0) menu.tour_page--; else if (k == SDLK_BACKSPACE) { tour_close(); return; }
        break;
    case SDLK_ESCAPE: tour_close(); return;
    default: return;
    }
    if (menu.tour_page != was) { click(); menu.tour_at = SDL_GetTicks64(); }
}
// Left-aligned, word-wrapped text; returns the height used.
static float tour_wrap(FontId f, int px, float x, float y, float max_w, float lh, Rgba c, const char* s) {
    char line[300]; size_t n = 0; float yy = y;
    const char* p = s;
    while (*p) {
        const char* w = p; while (*p && *p != ' ') p++;
        size_t wl = (size_t)(p - w);
        char trial[300];
        snprintf(trial, sizeof(trial), "%.*s%s%.*s", (int)n, line, n ? " " : "", (int)wl, w);
        if (n && ui_text_width(f, px, trial) > max_w) {
            line[n] = 0; ui_text(f, px, x, yy, c, ALIGN_LEFT, line); yy += lh;
            n = (size_t)snprintf(line, sizeof(line), "%.*s", (int)wl, w);
        } else n = (size_t)snprintf(line, sizeof(line), "%s", trial);
        while (*p == ' ') p++;
    }
    if (n) { line[n] = 0; ui_text(f, px, x, yy, c, ALIGN_LEFT, line); yy += lh; }
    return yy - y;
}
static float tour_glyph_w(const char* label) { float w = ui_text_width(FONT_UI_BOLD, 15, label); return w + 14 < 26 ? 26 : w + 14; }
static void draw_tour(void) {
    if (!tour_tried) {
        tour_tried = true;
        char path[700]; snprintf(path, sizeof(path), "%s/tour.bmp", assets_dir);
        SDL_Surface* sf = SDL_LoadBMP(path);
        if (sf) { tour_tex = SDL_CreateTextureFromSurface(ren, sf); SDL_FreeSurface(sf); }
        if (tour_tex) { SDL_SetTextureBlendMode(tour_tex, SDL_BLENDMODE_BLEND); SDL_SetTextureScaleMode(tour_tex, SDL_ScaleModeLinear); }
        else log_printf("tour: no pictures (%s)", SDL_GetError());
    }
    int pg = menu.tour_page < 0 ? 0 : menu.tour_page >= TOUR_N ? TOUR_N - 1 : menu.tour_page;
    bool pad = in_pad_mode();
    char chs[64]; snprintf(chs, sizeof(chs), "%s / %s", in_label(A_CH_UP), in_label(A_CH_DOWN));
    const char* pip_cycle = pad ? "R-stick \xE2\x86\x94" : "Shift+\xE2\x86\x90/\xE2\x86\x92";
    const char* pip_ch = pad ? "R-stick \xE2\x86\x95" : "Shift+\xE2\x86\x91/\xE2\x86\x93";
#ifdef __SWITCH__
    const char* lock_k = "L+R+Y"; const char* lock_t = "Unlock (lock it in Menu > CHANNELS)";
#else
    const char* lock_k = pad ? "L+R+Y" : "Ctrl+Alt+L"; const char* lock_t = "Lock and unlock the controls";
#endif
    static const char* KICK[TOUR_N] = { "FREE CABLE TV FROM THE INTERNET ARCHIVE", "THE GUIDE", "PICTURE-IN-PICTURE", "CHAT AND REACTIONS", "TV SETS, ROOMS AND MORE" };
    static const char* TITLE[TOUR_N] = { "Welcome to SPELUNKR", "What's on?", "Two channels at once", "Watch together", "Make it yours" };
    static const char* BODY[TOUR_N] = {
        "Every channel plays live on spelunkr.tv's schedule: the same show, at the same moment, as everyone else tuned in. Flip around like it's a Saturday morning in 1994.",
        "An old-school TV guide shows every channel, now and later. Can't decide? Spelunk drops you on a surprise channel.",
        "Keep an eye on a second channel, or a mini guide, in the corner of the screen. Swap it onto the big screen whenever you like.",
        "spelunkr.tv's live chat sits beside the picture, and reactions from everyone watching float up over the show.",
        "Watch on a 1950s-90s TV set or in a cozy room, set a sleep timer, and change any button in Menu > APP > Controls." };
    const char* K[3] = { 0 }; const char* T[3] = { 0 };
    switch (pg) {
    case 0: K[0] = chs; T[0] = "Change the channel"; K[1] = in_label(A_LAST); T[1] = "Back to the last one"; K[2] = in_label(A_INFO); T[2] = "What's on now"; break;
    case 1: K[0] = in_label(A_GUIDE); T[0] = "TV guide"; K[1] = in_label(A_SPELUNK); T[1] = "Spelunk: a surprise channel"; K[2] = in_label(A_FAVORITE); T[2] = "Star a show - a bulletin says when it's on"; break;
    case 2: K[0] = pip_cycle; T[0] = "Corner: off, a channel, a mini guide"; K[1] = pip_ch; T[1] = "Change the corner's channel"; K[2] = in_label(A_LAST); T[2] = "Swap it onto the big screen"; break;
    case 3: K[0] = in_label(A_CHAT); T[0] = "Chat and reactions"; break;
    case 4: K[0] = in_label(A_VIEWS); T[0] = "TV sets and rooms"; K[1] = in_label(A_MENU); T[1] = "Menu"; K[2] = lock_k; T[2] = lock_t; break;
    }
    // the page: a dark backdrop, a big card
    ui_rect(0, 0, UI_W, UI_H, rgba(0x05030f, 150));
    const float w = 1040, h = 520, x = (UI_W - w) / 2, y = (UI_H - h) / 2 - 6;
    ui_round_rect(x + 8, y + 16, w, h, 28, rgba(0, 120));
    ui_round_rect_grad(x, y, w, h, 28, rgba(C_INK, 250), rgba(C_INDIGO, 246));
    ui_round_outline(x, y, w, h, 28, 1, rgba(0xFFFFFF, 34));
    // the picture
    float t = (SDL_GetTicks64() - menu.tour_at) / 260.0f; if (t > 1) t = 1;
    float e = 1 - (1 - t) * (1 - t) * (1 - t);                 // (ease out: the page settles in)
    const float iw = 420, ih = 289, ix = x + 44, iy = y + 64;
    ui_round_rect(ix + 4, iy + 10 + (1 - e) * 10, iw, ih, 24, rgba(0, 90));
    if (tour_tex) {
        SDL_Rect src = { pg * 320, 0, 320, 220 };
        SDL_FRect dst = { ix, iy + (1 - e) * 10, iw, ih };
        SDL_SetTextureAlphaMod(tour_tex, (Uint8)(255 * e));
        SDL_RenderCopyF(ren, tour_tex, &src, &dst);
        SDL_SetTextureAlphaMod(tour_tex, 255);
    } else {
        ui_round_rect(ix, iy, iw, ih, 24, rgba(C_ROW, 255));
        char nb[8]; snprintf(nb, sizeof(nb), "%d", pg + 1);
        ui_text(FONT_VCR, 120, ix + iw / 2, iy + ih / 2 - 60, rgba(C_GOLD, 255), ALIGN_CENTER, nb);
    }
    // the words
    float tx = x + 510 + (1 - e) * 18, tw = w - 510 - 50, ty = y + 64;
    uint8_t a = (uint8_t)(255 * e);
    ui_text(FONT_MONO, 14, tx, ty, rgba(C_GOLD, a), ALIGN_LEFT, KICK[pg]);
    ui_text(FONT_UI_BOLD, 38, tx, ty + 24, rgba(0xFFFFFF, a), ALIGN_LEFT, TITLE[pg]);
    float bh = tour_wrap(FONT_UI, 19, tx, ty + 84, tw, 28, rgba(C_TEXT, (uint8_t)(225 * e)), BODY[pg]);
    float ky = ty + 84 + bh + 26;
    for (int i = 0; i < 3 && K[i]; i++) {
        float gw = tour_glyph_w(K[i]);
        ui_round_rect(tx - 6, ky - 6, tw + 12, 44, 12, rgba(0xFFFFFF, (uint8_t)(10 * e)));
        ui_button_glyph(tx + 8 + gw / 2, ky + 16, K[i], rgba(C_GOLD, a), rgba(C_INDIGO, a));
        ui_text_fit(FONT_UI_BOLD, 17, tx + 24 + gw, ky + 5, rgba(C_TEXT, a), ALIGN_LEFT, tw - gw - 28, T[i]);
        ky += 52;
    }
    // the dots and what the buttons do here
    float dy = y + h - 46, dw = TOUR_N * 26.0f, dx = x + (w - dw) / 2;
    for (int i = 0; i < TOUR_N; i++) {
        bool on = i == pg;
        if (on) ui_round_rect(dx + i * 26 + 2, dy, 22, 10, 5, rgba(C_GOLD, 255));
        else ui_ellipse(dx + i * 26 + 13, dy + 5, 5, 5, rgba(0xFFFFFF, 70));
    }
    char hb[80], hn[80];
    snprintf(hb, sizeof(hb), "%s %s", in_nav_label(3), pg ? "Back" : "Skip");
    snprintf(hn, sizeof(hn), "%s %s", in_nav_label(2), pg + 1 < TOUR_N ? "Next" : "Start watching");
    ui_text(FONT_UI_BOLD, 16, x + 44, dy - 6, rgba(C_DIM, 235), ALIGN_LEFT, hb);
    float nw = ui_text_width(FONT_UI_BOLD, 16, hn) + 30;
    ui_round_rect(x + w - 44 - nw, dy - 12, nw, 34, 17, rgba(pg + 1 < TOUR_N ? C_ROW : C_RED, 255));
    ui_text(FONT_UI_BOLD, 16, x + w - 44 - nw / 2, dy - 5, rgba(0xFFFFFF, 255), ALIGN_CENTER, hn);
}

static void draw_updates_card(void) {
    static char l[6][200];
    const char* L[6]; int n = 0;
    char v[24]; int us = upd_state(v, sizeof(v));
    snprintf(l[n++], sizeof(l[0]), "This one\tv%s", APP_VERSION);
    snprintf(l[n++], sizeof(l[0]), "Newest\t%s%s", us == 0 ? "checking GitHub..." : us < 0 ? "couldn't check (no connection?)" : "v", us > 0 ? v : "");
#ifdef __SWITCH__
    int pct = 0; char msg[160] = "";
    int is = upd_install_state(&pct, msg, sizeof(msg));
    if (us == 2 && is == 1) snprintf(l[n++], sizeof(l[0]), "Downloading\tabout 26 MB - keep SPELUNKR open...");
    else if (us == 2 && is == 2) snprintf(l[n++], sizeof(l[0]), "Ready\tA closes SPELUNKR to put it in - then start it again");
    else if (us == 2 && is < 0) snprintf(l[n++], sizeof(l[0]), "Didn't work\t%s - A tries again", msg);
    else if (us == 2) snprintf(l[n++], sizeof(l[0]), "Install\tA downloads it, checks it against GitHub, and swaps it in");
    else if (us == 1) snprintf(l[n++], sizeof(l[0]), "Up to date\tA checks again");
    else if (us < 0) snprintf(l[n++], sizeof(l[0]), "\tA tries again");
    snprintf(l[n++], sizeof(l[0]), "Where\t%s", nro_path[0] ? nro_path : "unknown - update from GitHub by hand");
#else
    if (us == 2) snprintf(l[n++], sizeof(l[0]), "Get it\tEnter opens the download page");
    else if (us == 1) snprintf(l[n++], sizeof(l[0]), "Up to date\tEnter checks again");
    else if (us < 0) snprintf(l[n++], sizeof(l[0]), "\tEnter tries again");
#endif
    snprintf(l[n++], sizeof(l[0]), "From\tgithub.com/" UPD_REPO "/releases");
    for (int i = 0; i < n; i++) L[i] = l[i];
    draw_card("UPDATES", L, n);
}

static void draw_menu(void) {
    uint64_t now = SDL_GetTicks64();
    float t = (now - menu.opened_at) / 160.0f; if (t > 1) t = 1;
    ui_rect(0, 0, UI_W, UI_H, rgba(0x05060F, (uint8_t)(70 * t)));      // (light: the TV stays in view behind the menu)
    if (menu.card == 3) { draw_controls_editor(); return; }
    if (menu.card == 4) { draw_favorites(); return; }
    if (menu.card == 5) { draw_profiles_card(); return; }
    if (menu.card == 6) { draw_prof_actions(); return; }
    if (menu.card == 7) { draw_chan_card(); return; }
    if (menu.card == 8) { draw_pin_card(); return; }
    if (menu.card == 9) { draw_name_card(); return; }
    if (menu.card == 10) { draw_my_card(); return; }
    if (menu.card == 11) { draw_link_card(); return; }
    if (menu.card == 12) { draw_stats_card(); return; }
    if (menu.card == 13) { draw_tour(); return; }
    if (menu.card == 14) { draw_updates_card(); return; }
    if (menu.card == 2) {
        static const char* L[] = {
            "SPELUNKR for " PLATFORM_NAME " (unofficial) v" APP_VERSION ", build " BUILD_ID,
            "A fan-made client for spelunkr.tv - free TV built from the Internet Archive.",
            "Not made by spelunkr. Watch it on the web at spelunkr.tv.",
            "Reaction art: Twemoji (CC-BY 4.0, Twitter, Inc. and contributors).",
            "The schedule comes straight from spelunkr's timetable, so every channel",
            "plays exactly what the website plays, at the same moment.",
            "Made by The Logical Shaman. Bug reports: send the newest log",
#ifdef __SWITCH__
            "(on the SD card in switch/spelunkr/logs).",
#else
            "(Menu > APP > Stats, then Enter opens the logs folder).",
#endif
        };
        draw_card("ABOUT", L, (int)(sizeof(L) / sizeof(L[0])));
        return;
    }
    float x = MN_X, y = MN_Y + (1 - t) * 16, w = MN_W, h = MN_H;
    ui_round_rect(x + 6, y + 14, w, h, 22, rgba(0, 110));
    ui_round_rect_grad(x, y, w, h, 22, rgba(C_INK, MENU_A), rgba(C_INDIGO, MENU_A - 6));
    ui_round_outline(x, y, w, h, 22, 1, rgba(0xFFFFFF, 28));
    ui_text(FONT_VCR, 46, x + 36, y + 20, rgba(C_GOLD, 255), ALIGN_LEFT, "SPELUNKR");
    ui_text(FONT_UI_BOLD, 13, x + 222, y + 40, rgba(C_DIM, 255), ALIGN_LEFT, "MENU");
    char clk[24]; fmt_clock(clk, sizeof(clk), (double)unix_ms(), true);
    ui_text(FONT_VCR, 34, x + w - 36, y + 26, rgba(0xEAFFEA, 230), ALIGN_RIGHT, clk);
    // page tabs
    for (int pg = 0; pg < NPAGES; pg++) {
        float tx = x + 36 + pg * MN_TAB_STEP;
        bool on = pg == menu.page;
        ui_round_rect(tx, MN_TAB_Y + (y - MN_Y), MN_TAB_W, 38, 19, on ? rgba(C_GOLD, 255) : rgba(0xFFFFFF, 18));
        ui_text(FONT_UI_BOLD, 15, tx + MN_TAB_W / 2, MN_TAB_Y + (y - MN_Y) + 10, on ? rgba(C_INK, 255) : rgba(C_TEXT, 220), ALIGN_CENTER, PAGE_NAMES[pg]);
        if (pg >= PG_LOCKED && prof_me()->kid && !menu.unlocked) ui_ellipse(tx + MN_TAB_W - 14, MN_TAB_Y + (y - MN_Y) + 19, 4, 4, rgba(on ? C_INK : C_GOLD, 200));   // (needs the PIN)
    }
    // rows
    int n = page_rows(menu.page);
    {   // the highlight glides to the row you're on (TV menus: focus you can follow from the sofa)
        static float hl = -1; static int hl_page = -1;
        float target = MN_ROWS_Y + (y - MN_Y) + menu.row * MN_ROW_H - (MN_ROW_H < 46 ? 8 : 0);
        if (hl < 0 || hl_page != menu.page || t < 1) hl = target;
        hl += (target - hl) * 0.35f;
        if (fabsf(target - hl) < 0.5f) hl = target;
        hl_page = menu.page;
        ui_round_rect(x + 24, hl, w - 48, MN_ROW_H - 6, 12, rgba(C_ROW, 255));
        ui_round_rect(x + 24, hl, 6, MN_ROW_H - 6, 3, rgba(C_GOLD, 255));
    }
    for (int r = 0; r < n; r++) {
        int it = PAGES[menu.page][r];
        float ry = MN_ROWS_Y + (y - MN_Y) + r * MN_ROW_H - (MN_ROW_H < 46 ? 8 : 0);
        bool sel = r == menu.row;
        Rgba lc = it == M_QUIT ? rgba(0xFF8A65, 255) : rgba(C_TEXT, sel ? 255 : 210);
        arrow_l_x[r] = 0;
        float rh = MN_ROW_H - 6, mid = ry + rh / 2;               // (everything on a row sits on its middle)
        ui_text(FONT_UI_BOLD, 21, x + 48, mid - 13, lc, ALIGN_LEFT, menu_label(it));
        char v[64]; menu_value(it, v, sizeof(v));
        // One column for every value, the same on every row; a row you change has ‹ › round its
        // value, a row that opens something has a › of its own (Switch de2172a: values and the
        // A badge sat at three different places and ran into each other).
        float vx = x + w - 52, vr = vx - 30;
        FontId vf = it == M_VOL ? FONT_VCR : FONT_UI;
        int vpx = it == M_VOL ? 28 : 19;
        float vw = v[0] ? ui_text_fit(vf, vpx, vr, mid - vpx * 0.62f, rgba(sel ? 0xFFFFFF : C_TEXT, sel ? 255 : 190), ALIGN_RIGHT, 300, v) : 0;
        if (menu_has_arrows(it)) {
            arrow_l_x[r] = vr - vw - 18;
            if (sel) {
                ui_text(FONT_UI_BOLD, 22, vx - 8, mid - 15, rgba(C_GOLD, 255), ALIGN_CENTER, "\xE2\x80\xBA");
                ui_text(FONT_UI_BOLD, 22, arrow_l_x[r], mid - 15, rgba(C_GOLD, 255), ALIGN_CENTER, "\xE2\x80\xB9");
            }
        } else if (sel && it != M_QUIT) ui_text(FONT_UI_BOLD, 22, vx - 8, mid - 15, rgba(C_GOLD, 255), ALIGN_CENTER, "\xE2\x80\xBA");
    }
    // description + key hints
    float fy = y + h - 74;
    // The panel is see-through; its footer gets a darker band so the help stays readable over a
    // busy picture (Switch 12-08: a tape's on-screen quiz text showed through the help lines).
    ui_round_rect(x + 12, fy - 14, w - 24, h - (fy - 14 - y) - 12, 14, rgba(C_INK, 190));
    ui_rect(x + 24, fy - 14, w - 48, 1, rgba(0xFFFFFF, 26));
    {   // the help line: up to two lines, never cut off
        static char hl[2][160];
        int nl = wrap_lines(FONT_UI, 15, w - 72, menu_help(PAGES[menu.page][menu.row]), hl, 2);
        for (int i = 0; i < nl; i++) ui_text(FONT_UI, 15, x + 36, fy - 4 + i * 19, rgba(0xC8D2F0, 255), ALIGN_LEFT, hl[i]);
    }
    char ft[200];
    snprintf(ft, sizeof(ft), "%s choose  \xC2\xB7  %s change  \xC2\xB7  %s select  \xC2\xB7  %s back  \xC2\xB7  %s page",
             in_nav_label(0), in_nav_label(1), in_nav_label(2), in_nav_label(3), in_nav_label(4));
    ui_text(FONT_UI, 14, x + 36, fy + 42, rgba(C_DIM, 230), ALIGN_LEFT, ft);
}

static bool menu_is_open(void) { return menu.open; }
bool app_sleeping(void) { return sleeping; }

static void wake_up(void) {
    sleeping = false;
    powered_off = false;
    log_printf("sleep timer: waking up");
    { char id_[64]; snprintf(id_, sizeof(id_), "%s", cfg.last); tune(id_); }
}

// Sleep timer: playback stopped until any key.
static void draw_sleeping(void) {
    ui_rect(0, 0, UI_W, UI_H, rgba(0x05060F, 255));
    ui_text_glow(FONT_VCR, 96, UI_W / 2, 230, rgba(0xEAFFEA, 255), rgba(0x226633, 110), ALIGN_CENTER, powered_off ? "TV OFF" : "GOOD NIGHT");
    ui_text(FONT_UI, 20, UI_W / 2, 360, rgba(C_DIM, 255), ALIGN_CENTER, powered_off ? "The TV is off. Tap the screen or press any key to turn it on."
                                                                                   : "The sleep timer stopped the show. Press any key to watch again.");
    char clk[24]; fmt_clock(clk, sizeof(clk), (double)unix_ms(), true);
    ui_text_glow(FONT_VCR, 48, UI_W - 56, 40, rgba(0xEAFFEA, 255), rgba(0x226633, 110), ALIGN_RIGHT, clk);
}

// ---------------------------------------------------------------- screenshots (tests and marketing)

static void save_screenshot(const char* path) {
    int w, h;
    SDL_GetRendererOutputSize(ren, &w, &h);
    SDL_Surface* s = SDL_CreateRGBSurfaceWithFormat(0, w, h, 32, SDL_PIXELFORMAT_ARGB8888);
    if (!s) return;
    if (SDL_RenderReadPixels(ren, NULL, SDL_PIXELFORMAT_ARGB8888, s->pixels, s->pitch) == 0) {
        SDL_SaveBMP(s, path);
        log_printf("screenshot: %s", path);
    }
    SDL_FreeSurface(s);
}

static void mkdir_p(const char* p);

// Once a frame: what the crawl should announce (guide events, signal, a slow tape, battery, updates).
static void bulletins_tick(uint64_t now) {
    char ev[220];
    while (guide_take_event(ev, sizeof(ev))) crawl_post(ev);
    static int last_net = -1; static uint64_t no_sig_at;
    int on = guide_online();
    if (on == 0 && (last_net != 0 || now - no_sig_at > 45000)) { no_sig_at = now; crawl_post("NO SIGNAL: can't reach spelunkr.tv - check the connection. Still trying..."); }
    if (on == 1 && last_net == 0) crawl_post("SIGNAL RESTORED: back on the air");
    last_net = on;
    static uint32_t last_el; static uint64_t tuning_said;
    uint32_t el = dp_tune_elapsed_ms();
    if (el < last_el) tuning_said = 0;                         // (a new tune)
    last_el = el;
    if (dp_state() == DP_BUFFERING && !dp_has_video() && el > 20000 && (!tuning_said || now - tuning_said > 40000)) {
        tuning_said = now;
        crawl_post("STILL TUNING: this tape is taking a while to load - hang tight");
    }
    static uint64_t bat_at; static int bat_said = 101;
    if (now - bat_at > 30000) {
        bat_at = now;
        bool chg = false; int pct = plat_battery(&chg);
        if (pct >= 0 && !chg && ((pct <= 15 && bat_said > 15) || (pct <= 5 && bat_said > 5))) {
            char m[120]; snprintf(m, sizeof(m), "LOW BATTERY: %d%% left - plug in to keep watching", pct);
            crawl_post(m); bat_said = pct;
        } else if (chg || pct > 20) bat_said = 101;
    }
    static bool upd_said; static uint64_t upd_next;
    char v[24];
    if (!upd_said && upd_state(v, sizeof(v)) == 2) {
        upd_said = true;
        char m[160]; snprintf(m, sizeof(m), "UPDATE: SPELUNKR v%s is out - Menu > APP > Updates", v);
        crawl_post(m);
    }
    if (!upd_next) upd_next = now + 12ull * 3600000;
    else if (now >= upd_next) { upd_next = now + 12ull * 3600000; if (upd_state(NULL, 0) != 2) upd_check(UPD_REPO, APP_VERSION, UPD_ASSET); }
}

static const char* facts_hook(const char* title, const char* year) { return facts_get(title, year, NULL); }

#ifndef __SWITCH__
// F12: a PNG of what's on screen in Pictures/SPELUNKR (taken after the frame is drawn).
static bool user_shot_pending;
static void user_screenshot(void) {
    char dir[700];
    const char* xdg = getenv("XDG_PICTURES_DIR");
#ifdef _WIN32
    const char* home = getenv("USERPROFILE");
    snprintf(dir, sizeof(dir), "%s\\Pictures", home ? home : ".");
    mkdir_p(dir);
    strncat(dir, "\\SPELUNKR", sizeof(dir) - strlen(dir) - 1);
    (void)xdg;
#else
    const char* home = getenv("HOME");
    if (xdg && xdg[0]) snprintf(dir, sizeof(dir), "%s", xdg);
    else snprintf(dir, sizeof(dir), "%s/Pictures", home ? home : ".");
    mkdir_p(dir);
    strncat(dir, "/SPELUNKR", sizeof(dir) - strlen(dir) - 1);
#endif
    mkdir_p(dir);
    time_t t = time(NULL); struct tm* lt = localtime(&t);
    char name[64]; strftime(name, sizeof(name), "SPELUNKR-%Y-%m-%d-%H%M%S.png", lt);
    char path[800]; snprintf(path, sizeof(path), "%s/%s", dir, name);
    int w, h;
    SDL_GetRendererOutputSize(ren, &w, &h);
    uint8_t* px = malloc((size_t)w * h * 4);
    bool ok = px && SDL_RenderReadPixels(ren, NULL, SDL_PIXELFORMAT_RGBA32, px, w * 4) == 0 && png_write_rgba(path, px, w, h, w * 4);
    free(px);
    log_printf("screenshot: %s %s", path, ok ? "saved" : "FAILED");
    char m[200]; snprintf(m, sizeof(m), ok ? "Screenshot saved: Pictures/SPELUNKR/%s" : "Couldn't save the screenshot", name);
    toast(m, -1, 0);
}
#endif

// ---------------------------------------------------------------- startup

static char* slurp(const char* path) {
    FILE* f = fopen(path, "rb");
    if (!f) return NULL;
    fseek(f, 0, SEEK_END);
    long n = ftell(f);
    rewind(f);
    char* b = malloc((size_t)n + 1);
    if (b && fread(b, 1, (size_t)n, f) != (size_t)n) { free(b); b = NULL; }
    if (b) b[n] = 0;
    fclose(f);
    return b;
}

static SDL_mutex* log_mx;
static void log_lock(void) { SDL_LockMutex(log_mx); }
static void log_unlock(void) { SDL_UnlockMutex(log_mx); }
static long long ticks_ms(void) { return (long long)SDL_GetTicks64(); }

static SDL_mutex* share_mx[10];
static void share_lock(int d) { SDL_LockMutex(share_mx[(unsigned)d % 10]); }
static void share_unlock(int d) { SDL_UnlockMutex(share_mx[(unsigned)d % 10]); }

static void mkdir_p(const char* p) { mkdir(p, 0777); }    // (Windows: compat.h maps it to _mkdir)

int main(int argc, char** argv) {
    const char* want_channel = NULL;
    const char* shot_prefix = NULL;
    double shots[16]; int nshots = 0, shot_i = 0;
    double quit_after = 0;
    struct { double at; SDL_Keycode key; char name[24]; } keys[32]; int nkeys = 0, key_i = 0;   // --keys 5:Up,10:Backspace (tests)
    int win_w = 1280, win_h = 720;
#ifdef __SWITCH__
    if (argc > 0 && argv[0] && !strncmp(argv[0], "sdmc:/", 6) && strstr(argv[0], ".nro")) snprintf(nro_path, sizeof(nro_path), "%s", argv[0]);
    bool upd_leftover = false;
    if (nro_path[0]) {                                   // an update downloaded last time that didn't go in
        char nw[640]; snprintf(nw, sizeof(nw), "%s.new", nro_path);
        FILE* f = fopen(nw, "rb");
        if (f) { fclose(f); remove(nw); upd_leftover = true; }
    }
#endif
    for (int i = 1; i < argc; i++) {
        if (!strcmp(argv[i], "--data") && i + 1 < argc) snprintf(data_base, sizeof(data_base), "%s", argv[++i]);
        else if (!strcmp(argv[i], "--fallback") && i + 1 < argc) snprintf(fallback_base, sizeof(fallback_base), "%s", argv[++i]);
        else if (!strcmp(argv[i], "--channel") && i + 1 < argc) want_channel = argv[++i];
        else if (!strcmp(argv[i], "--shots") && i + 2 < argc) {          // --shots <prefix> 5,12,20
            shot_prefix = argv[++i];
            for (char* t = strtok(argv[++i], ","); t && nshots < 16; t = strtok(NULL, ",")) shots[nshots++] = atof(t);
        }
        else if (!strcmp(argv[i], "--bulletin") && i + 1 < argc) crawl_post(argv[++i]);   // (tests: a crawl from the start)
        else if (!strcmp(argv[i], "--quit-after") && i + 1 < argc) quit_after = atof(argv[++i]);
        else if (!strcmp(argv[i], "--keys") && i + 1 < argc) {
            for (char* t = strtok(argv[++i], ","); t && nkeys < 32; t = strtok(NULL, ",")) {
                char* c = strchr(t, ':');
                if (!c) continue;
                *c = 0; keys[nkeys].at = atof(t); keys[nkeys].key = 0;
                snprintf(keys[nkeys].name, sizeof(keys[nkeys].name), "%s", c + 1);   // resolved after SDL_Init
                nkeys++;
            }
        }
        else if (!strcmp(argv[i], "--window") && i + 2 < argc) { win_w = atoi(argv[++i]); win_h = atoi(argv[++i]); }
    }
    plat_init();
    SDL_SetHint(SDL_HINT_TOUCH_MOUSE_EVENTS, "0");      // touch is handled directly (taps, drags), not as a mouse
    if (SDL_Init(SDL_INIT_VIDEO | SDL_INIT_AUDIO | SDL_INIT_GAMECONTROLLER) < 0) { fprintf(stderr, "SDL: %s\n", SDL_GetError()); return 1; }
    for (int k = 0; k < nkeys; k++) keys[k].key = SDL_GetKeyFromName(strncmp(keys[k].name, "S-", 2) ? keys[k].name : keys[k].name + 2);   // (S-Right = Shift+Right)
#ifdef __SWITCH__
    snprintf(pref_dir, sizeof(pref_dir), "sdmc:/switch/spelunkr/");   // settings, cache, logs on the SD card
    mkdir_p("sdmc:/switch/spelunkr");
#else
    char* pref = SDL_GetPrefPath("TheLogicalShaman", "SPELUNKR");
    snprintf(pref_dir, sizeof(pref_dir), "%s", pref ? pref : "./");
    SDL_free(pref);
#endif
    snprintf(cfg_path, sizeof(cfg_path), "%ssettings.txt", pref_dir);
    snprintf(cache_dir, sizeof(cache_dir), "%scache", pref_dir);
    mkdir_p(cache_dir);
    char logs[700]; snprintf(logs, sizeof(logs), "%slogs", pref_dir);
    mkdir_p(logs);
    log_mx = SDL_CreateMutex();
    for (int i = 0; i < 10; i++) share_mx[i] = SDL_CreateMutex();
    http_enable_share(share_lock, share_unlock);       // DNS + TLS-session reuse across every connection
    log_set_lock(log_lock, log_unlock);
    log_set_clock(ticks_ms);
    {
        time_t t = time(NULL); struct tm lt;
#ifdef _WIN32
        localtime_s(&lt, &t);
#else
        localtime_r(&t, &lt);
#endif
        char stamp[32]; strftime(stamp, sizeof(stamp), "%Y-%m-%d_%H-%M-%S", &lt);
        log_open_session(logs, stamp, PLATFORM_NAME, BUILD_ID);
    }
    log_printf("SPELUNKR for " PLATFORM_NAME " (unofficial) build %s - data %s", BUILD_ID, data_base);
#ifdef __SWITCH__
    log_printf("app: v%s at %s", APP_VERSION, nro_path[0] ? nro_path : "(unknown path)");
    if (upd_leftover) log_printf("update: a downloaded update was left from last time (it didn't go in) - removed");
    { char tr[200]; plat_last_exit(tr, sizeof(tr)); if (tr[0]) log_printf("app: last exit got to: %s", tr); }
    {   // (a long line goes in pieces: the log takes ~500 characters a line)
        static char cr[1600]; plat_last_crash(cr, sizeof(cr));
        for (size_t o = 0, L = strlen(cr); o < L; o += 400) log_printf("app: %s%.400s", o ? "  ...crash " : "the last run crashed - ", cr + o);
    }
#endif

    char assets[700], path[800];
#ifdef __SWITCH__
    snprintf(assets, sizeof(assets), "romfs:");                        // packed into the .nro
#else
    char* base = SDL_GetBasePath();
    snprintf(assets, sizeof(assets), "%sassets", base ? base : "./");
    SDL_free(base);
#endif
    snprintf(path, sizeof(path), "%s/glue.js", assets);
    glue_src = slurp(path);
    snprintf(path, sizeof(path), "%s/mychannels.js", assets);       // my channels: wraps a few of glue's functions
    char* mine_js = slurp(path);
    if (glue_src && mine_js) {
        size_t a = strlen(glue_src), b = strlen(mine_js);
        char* both = malloc(a + b + 2);
        if (both) { memcpy(both, glue_src, a); both[a] = '\n'; memcpy(both + a + 1, mine_js, b + 1); free(glue_src); glue_src = both; }
    }
    free(mine_js);
    snprintf(path, sizeof(path), "%s/cacert.pem", assets);
    FILE* caf = fopen(path, "rb");
    if (caf) { fclose(caf); snprintf(ca_path, sizeof(ca_path), "%s", path); }
    if (!glue_src) { log_printf("missing %s", path); SDL_ShowSimpleMessageBox(SDL_MESSAGEBOX_ERROR, "SPELUNKR", "App files are missing (assets/glue.js). Reinstall the app.", NULL); return 1; }

    in_defaults();
    config_load();
    if (cfg.ctrl_ver < 2) {                               // new pad defaults: + pauses, A opens the guide
        in_migrate_pad_v2();
        cfg.ctrl_ver = 2;
        config_save();
        log_printf("controls: controller defaults updated (+ pause, A guide)");
    }
    if (cfg.ctrl_ver < 3) {
        if (in_repair_guide()) log_printf("controls: the guide had no button - it's on A again");
        cfg.ctrl_ver = 3;
        config_save();
    }
    if (cfg.chat_scale < 0.8f || cfg.chat_scale > 1.7f) cfg.chat_scale = 1.0f;
    snprintf(sync_path, sizeof(sync_path), "%ssync.txt", pref_dir);
    sync_load();
    { char fp[800]; prof_fav_file(fp, sizeof(fp), pref_dir); fav_init(fp); }
    log_printf("profiles: %d, watching as %s%s", prof_count(), prof_me()->name, prof_me()->kid ? " (kid)" : "");
#ifdef __SWITCH__
    in_force_pad(PAD_NINTENDO);                                          // Joy-Con / Pro Controller labels everywhere
#endif
    win = SDL_CreateWindow("SPELUNKR for " PLATFORM_NAME " (unofficial)", SDL_WINDOWPOS_CENTERED, SDL_WINDOWPOS_CENTERED, win_w, win_h,
                           SDL_WINDOW_RESIZABLE | SDL_WINDOW_ALLOW_HIGHDPI | (cfg.fullscreen ? SDL_WINDOW_FULLSCREEN_DESKTOP : 0));
    ren = SDL_CreateRenderer(win, -1, SDL_RENDERER_ACCELERATED | SDL_RENDERER_PRESENTVSYNC);
    if (!ren) ren = SDL_CreateRenderer(win, -1, 0);
    SDL_RendererInfo ri; SDL_GetRendererInfo(ren, &ri);
    log_printf("renderer: %s", ri.name);
    ui_set_target_format(ri.num_texture_formats ? ri.texture_formats[0] : SDL_PIXELFORMAT_ARGB8888);
    log_printf("renderer: off-screen pictures in %s", SDL_GetPixelFormatName(ui_target_format()));
    SDL_RenderSetLogicalSize(ren, UI_W, UI_H);
    SDL_SetHint(SDL_HINT_RENDER_SCALE_QUALITY, "linear");
    snprintf(path, sizeof(path), "%s/fonts", assets);
    if (!ui_init(ren, path)) { SDL_ShowSimpleMessageBox(SDL_MESSAGEBOX_ERROR, "SPELUNKR", "Couldn't load the fonts (assets/fonts).", NULL); return 1; }
    react_load(assets);
    snprintf(assets_dir, sizeof(assets_dir), "%s", assets);
    view_set_assets(assets);
    snprintf(scenes_dir, sizeof(scenes_dir), "%sscenes", pref_dir);
    view_scan_rooms(scenes_dir);
    { char mp[800]; snprintf(mp, sizeof(mp), "%smychannels.txt", pref_dir); mine_init(mp); }
    { char lp[800]; snprintf(lp, sizeof(lp), "%slink-tokens.txt", pref_dir);           // the 3DS remote
#ifdef __SWITCH__
      link_host_start(lp, "Switch", "switch");
#else
      link_host_start(lp, NULL, "pc");
#endif
      link_host_enable(cfg.link); }
    if (cfg.frame) view_prepare(cfg.frame);
#ifndef __SWITCH__
    {   // the window / taskbar icon (Windows also gets it from the .exe's own icon)
        snprintf(path, sizeof(path), "%s/icon.png", assets);
        SDL_Surface* ic = media_load_image(path);
        if (ic) { SDL_SetWindowIcon(win, ic); SDL_FreeSurface(ic); }
    }
#endif
    if (SDL_RenderTargetSupported(ren)) tv_tex = SDL_CreateTexture(ren, ui_target_format(), SDL_TEXTUREACCESS_TARGET, UI_W, UI_H);
    if (!tv_tex) log_printf("views: no render-target support - TV frames and scenes are off");
    else yuv_swaps = yuv_target_test();

    DpConfig dc = { glue_src, data_base, fallback_base, cache_dir, ca_path[0] ? ca_path : NULL };
    if (!dp_init(&dc)) log_printf("player: no sound device - playing silently is not supported yet");
    dp_set_volume(cfg.volume);
    pip_init(&dc);
    chan_lock = SDL_CreateMutex();
    G = calloc(1, sizeof(GuideData));
    Gall = calloc(1, sizeof(GuideData));
    sfx_init();
    subs_start(ca_path[0] ? ca_path : NULL);
    snprintf(path, sizeof(path), "%s/guide.js", assets);
    char* guide_js = slurp(path);
    if (!guide_js) log_printf("missing %s - the guide will be empty", path);
    GuideConfig gc = { glue_src, guide_js ? guide_js : "", data_base, fallback_base, cache_dir, ca_path[0] ? ca_path : NULL };
    { char sp[800]; snprintf(sp, sizeof(sp), "%schannels-seen.txt", pref_dir); guide_set_seen_file(sp); }   // (NEW CHANNEL bulletins)
    guide_start(&gc);
    extras_start(ca_path[0] ? ca_path : NULL, cache_dir);          // show facts, update checks
    gui_facts = facts_hook;
    upd_check(UPD_REPO, APP_VERSION, UPD_ASSET);
    dp_set_auto_volume(cfg.auto_vol != 0);
    {   // chat + reactions worker
        snprintf(path, sizeof(path), "%s/chat-rooms.json", assets);
        char* rooms = slurp(path);
        SocialConfig sc = { glue_src, rooms, data_base, fallback_base, cache_dir, ca_path[0] ? ca_path : NULL };
        social_start(&sc);
        free(rooms);
    }
    srand((unsigned)time(NULL));

    gui_clock24 = cfg.clock24 != 0;
    gui_autoscroll = cfg.autoscroll != 0;
    gui_fav_channel = prof_chan_fav;
    dp_set_av_offset(cfg.av_offset);
    dp_set_waiting(cfg.muzak - 1, cfg.tv_static);
    snprintf(logs_dir, sizeof(logs_dir), "%s", logs);
    // First channel: --channel, else the last one watched (or a random one: Menu > APP > Start with),
    // else the first in the lineup.
    char first[64] = "";
    if (!want_channel && cfg.start_mode == 1 && cfg.last[0]) pending_spelunk = true;
    else snprintf(first, sizeof(first), "%s", want_channel ? want_channel : cfg.last);
    if (first[0]) tune(first);
    hints_until = SDL_GetTicks64() + 6000;
    if (cfg.pip_mode == 2 && cfg.pip_ch[0]) pip_tune(cfg.pip_ch);
    if (prof_count() >= 2 && !prof_me()->kid && !want_channel) {   // "Who's watching?" (a kid profile reopens as itself)
        menu.open = true; menu.card = 5; menu.picker = true; menu.pf_row = prof_cur(); menu.opened_at = SDL_GetTicks64();
    } else if ((cfg.tips_seen < 2 && !want_channel && !shot_prefix) || getenv("SPELUNKR_TEST_TOUR")) {
        // The welcome tour: on the first run, and once for everyone updating from before it
        // (tips_seen 1 was the old one-card tips; 2 = this tour seen).
        menu.open = true; menu.card = 13; menu.opened_at = SDL_GetTicks64();
        menu.tour_page = 0; menu.tour_first = true; menu.tour_at = menu.opened_at;
        if (cfg.tips_seen == 1) log_printf("tour: new since the last version - showing it once");
        cfg.tips_seen = 2; config_save();
    }

    uint64_t t0 = SDL_GetTicks64();
    bool running = true;
    while (running) {
        SDL_Event e;
        {   // Back from sleep: the loop stops while the console sleeps, the wall clock doesn't. Everything
            // that was playing is minutes behind and the video hardware was powered down under it
            // (Switch 0c189db: slow tunes, "sound only", a stalled corner, then a crash). Fresh
            // decoders and fresh tunes, all at once.
            static int64_t last_u;
            int64_t u = unix_ms();
            if (last_u && u - last_u > 10000 && !sleeping) {
                log_printf("app: back from sleep after %.0f s - fresh decoders, both pictures tuned again", (u - last_u) / 1000.0);
                hwdec_enable();                                  // (if a hang had turned it off: worth trying again)
                dp_decoder_refresh();
                pip_wake();
                if (cfg.last[0] && dp_state() != DP_IDLE) { char id_[48]; snprintf(id_, sizeof(id_), "%s", cfg.last); tune(id_); }
            }
            last_u = u;
        }
        {   // Warm-up: once the first tape is playing, the TV sets are painted and the ZL picker's pictures
            // made in the background, a frame at a time - the first set change and the first picker came up
            // 1.3-1.9 s a set late (Switch 0c189db), the picker taking a 320 ms frame to open.
            static int warm; static uint64_t warm_at;
            uint64_t tk = SDL_GetTicks64();
            if (warm == 0 && dp_state() == DP_PLAYING && tk - t0 > 6000) { warm = 1; warm_at = tk; }
            else if (warm == 1 && view_warm(ren)) { warm = 2; log_printf("view: sets and picker pictures ready (%.1f s in the background)", (tk - warm_at) / 1000.0); }
        }
        if (key_i < nkeys && (SDL_GetTicks64() - t0) / 1000.0 >= keys[key_i].at) {      // scripted key (tests)
            SDL_Event k; SDL_zero(k);
            int tx, ty;
            if (sscanf(keys[key_i].name, "tap:%d:%d", &tx, &ty) == 2) {          // tap:x:y = a click there
                k.type = SDL_MOUSEBUTTONDOWN; k.button.button = SDL_BUTTON_LEFT; k.button.x = tx; k.button.y = ty; k.button.windowID = SYNTH_KEY;
                log_printf("test: tap %d,%d", tx, ty);
            } else {
                k.type = SDL_KEYDOWN; k.key.keysym.sym = keys[key_i].key;
                if (!strncmp(keys[key_i].name, "S-", 2)) k.key.keysym.mod = KMOD_SHIFT;
                log_printf("test: key %s", SDL_GetKeyName(keys[key_i].key));
            }
            SDL_PushEvent(&k);
            key_i++;
        }
        while (SDL_PollEvent(&e)) {
            uint64_t now = SDL_GetTicks64();
            if (e.type == SDL_QUIT) { running = false; continue; }
            if (e.type == SDL_WINDOWEVENT && (e.window.event == SDL_WINDOWEVENT_SIZE_CHANGED || e.window.event == SDL_WINDOWEVENT_RESIZED)) {
                int ow = 0, oh = 0; SDL_GetRendererOutputSize(ren, &ow, &oh);
                log_printf("screen: now %dx%d (window %dx%d)", ow, oh, e.window.data1, e.window.data2);
            }
            if (e.type == SDL_RENDER_TARGETS_RESET || e.type == SDL_RENDER_DEVICE_RESET)
                log_printf("screen: the renderer %s", e.type == SDL_RENDER_DEVICE_RESET ? "was reset (textures lost)" : "lost its off-screen pictures");
#ifndef __SWITCH__
            if (e.type == SDL_KEYDOWN && e.key.windowID != SYNTH_KEY && e.key.keysym.sym == SDLK_F12) { if (!e.key.repeat) user_shot_pending = true; continue; }
#endif
            {   // lock / unlock: L + R + Y on a controller, Ctrl+Alt+L on a keyboard
#ifdef __SWITCH__
                const SDL_GameControllerButton LOCK_Y = SDL_CONTROLLER_BUTTON_X;   // (by position: the printed Y)
#else
                const SDL_GameControllerButton LOCK_Y = SDL_CONTROLLER_BUTTON_Y;
#endif
                bool combo = false;
                if (e.type == SDL_KEYDOWN && e.key.windowID != SYNTH_KEY && !e.key.repeat && e.key.keysym.sym == SDLK_l &&
                    (e.key.keysym.mod & KMOD_CTRL) && (e.key.keysym.mod & KMOD_ALT)) combo = true;
                if (e.type == SDL_CONTROLLERBUTTONDOWN && e.cbutton.padding1 != PAD_REPEAT) {
                    SDL_GameController* lgc = SDL_GameControllerFromInstanceID(e.cbutton.which);
                    if (lgc && SDL_GameControllerGetButton(lgc, SDL_CONTROLLER_BUTTON_LEFTSHOULDER) && SDL_GameControllerGetButton(lgc, SDL_CONTROLLER_BUTTON_RIGHTSHOULDER) &&
                        SDL_GameControllerGetButton(lgc, LOCK_Y)) combo = true;
                }
                if (combo) { lock_controls(!controls_locked); continue; }
                if (controls_locked) {
                    static uint64_t note_at;
                    bool press = e.type == SDL_KEYDOWN || e.type == SDL_MOUSEBUTTONDOWN || e.type == SDL_FINGERDOWN || (e.type == SDL_CONTROLLERBUTTONDOWN && e.cbutton.padding1 != PAD_REPEAT);
                    bool input = press || e.type == SDL_KEYUP || e.type == SDL_MOUSEBUTTONUP || e.type == SDL_MOUSEWHEEL || e.type == SDL_FINGERUP || e.type == SDL_FINGERMOTION ||
                                 e.type == SDL_MULTIGESTURE || e.type == SDL_CONTROLLERBUTTONDOWN || e.type == SDL_CONTROLLERBUTTONUP || e.type == SDL_CONTROLLERAXISMOTION || e.type == SDL_TEXTINPUT;
                    if (press && now - note_at > 3000) {
                        note_at = now;
                        toast(in_pad_mode() ? "Controls locked - hold L + R and press Y to unlock" : "Controls locked - Ctrl+Alt+L to unlock", -1, 0);
                    }
                    if (input) continue;
                }
            }
            if (e.type == SDL_CONTROLLERAXISMOTION && (e.caxis.axis == SDL_CONTROLLER_AXIS_LEFTX || e.caxis.axis == SDL_CONTROLLER_AXIS_LEFTY)) {
                // The left stick: with the chat open it only sizes the chat, as before (any direction:
                // left / up bigger); otherwise a flick left / right is a sideways swipe - the next TV
                // set, or the next room when in one (in the picker: the next one along) - and up / down zooms.
                static float lx, ly;
                static bool flicked;
                float v = e.caxis.value / 32767.0f;
                if (e.caxis.axis == SDL_CONTROLLER_AXIS_LEFTX) lx = v; else ly = v;
                bool chat_mode = chat_ui.open && !menu.open && !gui.open && !wm.open && !pk.open;
                if (!flicked && !chat_mode && fabsf(lx) > 0.7f && fabsf(lx) > 1.5f * fabsf(ly)) {
                    flicked = true;
                    hints_until = now + 4000;
                    if (pk.open) pk_move(lx > 0 ? +1 : -1, 0);
                    else if (!menu.open && !gui.open && !wm.open && !sleeping) swipe_view(lx > 0 ? +1 : -1);
                } else if (flicked && fabsf(lx) < 0.35f) flicked = false;
                float m = !chat_mode ? 0 : fabsf(lx) > fabsf(ly) ? -lx : -ly;
                chat_ui.lstick = m > 0.5f ? 1 : m < -0.5f ? -1 : 0;
                zoom_stick = fabsf(ly) > 0.2f && fabsf(ly) > fabsf(lx) ? -ly : 0;   // (watching: up zooms in, like the 3DS circle pad)
                continue;
            }
            if (e.type == SDL_CONTROLLERAXISMOTION && (e.caxis.axis == SDL_CONTROLLER_AXIS_RIGHTX || e.caxis.axis == SDL_CONTROLLER_AXIS_RIGHTY)) {
                // The right stick: up / down scrolls the chat, the guide's list, or lowers the TV-guide
                // book so you can see the TV; left / right is the dimmer (all in the frame loop).
                float v = e.caxis.value / 32767.0f;
                if (e.caxis.axis == SDL_CONTROLLER_AXIS_RIGHTY) { rs_y = fabsf(v) > 0.25f ? v : 0; chat_ui.stick = rs_y; }
                else rs_x = fabsf(v) > 0.25f ? v : 0;
                continue;
            }
            if (e.type == SDL_CONTROLLERAXISMOTION &&
                (e.caxis.axis == SDL_CONTROLLER_AXIS_TRIGGERLEFT || e.caxis.axis == SDL_CONTROLLER_AXIS_TRIGGERRIGHT)) {
                // Triggers are axes in SDL: pressed past 16000 = a button down, back under 8000 = up.
                static bool down[2];
                int ti = e.caxis.axis == SDL_CONTROLLER_AXIS_TRIGGERRIGHT;
                bool d = e.caxis.value > 16000 ? true : e.caxis.value < 8000 ? false : down[ti];
                if (d != down[ti]) {
                    down[ti] = d;
                    SDL_Event b; SDL_zero(b);
                    b.type = d ? SDL_CONTROLLERBUTTONDOWN : SDL_CONTROLLERBUTTONUP;
                    b.cbutton.which = e.caxis.which;
                    b.cbutton.button = (Uint8)(ti ? IN_BTN_ZR : IN_BTN_ZL);
                    b.cbutton.padding1 = PAD_REPEAT;                      // (already a real button number: no Switch swap)
                    SDL_PushEvent(&b);
                }
                continue;
            }
            if ((e.type == SDL_CONTROLLERBUTTONDOWN || e.type == SDL_CONTROLLERBUTTONUP) && e.cbutton.padding1 != PAD_REPEAT) {
#ifdef __SWITCH__
                // SDL's Switch driver reports the face buttons by position (Xbox layout);
                // swap them back so A is the right-hand button, as printed on the Joy-Con.
                static const uint8_t SWAP[4] = { SDL_CONTROLLER_BUTTON_B, SDL_CONTROLLER_BUTTON_A, SDL_CONTROLLER_BUTTON_Y, SDL_CONTROLLER_BUTTON_X };
                if (e.cbutton.button <= SDL_CONTROLLER_BUTTON_Y) e.cbutton.button = SWAP[e.cbutton.button];
#endif
                int b = e.cbutton.button;
                bool repeats = b == SDL_CONTROLLER_BUTTON_DPAD_UP || b == SDL_CONTROLLER_BUTTON_DPAD_DOWN || b == SDL_CONTROLLER_BUTTON_DPAD_LEFT ||
                               b == SDL_CONTROLLER_BUTTON_DPAD_RIGHT || b == SDL_CONTROLLER_BUTTON_LEFTSHOULDER || b == SDL_CONTROLLER_BUTTON_RIGHTSHOULDER;
                if (e.type == SDL_CONTROLLERBUTTONDOWN && repeats) { held.on = true; held.ev = e; held.ev.cbutton.padding1 = PAD_REPEAT; held.next = now + 400; }
                else if (e.type == SDL_CONTROLLERBUTTONUP && held.on && held.ev.cbutton.button == b) held.on = false;
            }
            if (e.type == SDL_MULTIGESTURE && e.mgesture.numFingers >= 2) {   // a pinch zooms the tape (watching)
                if (!menu.open && !gui.open && !wm.open && !sleeping && fabsf(e.mgesture.dDist) > 0.002f) {
                    zoom_by(e.mgesture.dDist * 3.0f);
                    tf.drag = true; tf.axis = 3; knob.which = 0;            // (not a swipe or a tap)
                }
                continue;
            }
            if (e.type == SDL_FINGERDOWN || e.type == SDL_FINGERMOTION || e.type == SDL_FINGERUP) {
                // Touch (the Switch screen in handheld, touch PCs): a tap is a click; a drag scrolls
                // the guide, the menu or the chat; a swipe up/down while watching changes channel.
                int ww, wh; SDL_GetWindowSize(win, &ww, &wh);
                float lx, ly;
                SDL_RenderWindowToLogical(ren, (int)(e.tfinger.x * ww), (int)(e.tfinger.y * wh), &lx, &ly);
                static bool on_set_ctrl;                                 // a finger on the set's knobs / buttons: no controls bar
                if (e.type == SDL_FINGERDOWN) {
                    int num_; float kx_, ky_;
                    int vt_ = !menu.open && !gui.open && !wm.open && !pk.open && view_is_frame(shown_view) && !over_chat_buttons(lx, ly)
                              ? view_touch(shown_view, lx, ly, &num_, &kx_, &ky_) : VT_NONE;
                    on_set_ctrl = vt_ != VT_NONE && vt_ != VT_SCREEN;
                }
                if (!on_set_ctrl) hints_until = now + 4000;
                if (sleeping) { if (e.type == SDL_FINGERUP) wake_up(); continue; }
                if (e.type == SDL_FINGERDOWN) {
                    knob_start(lx, ly);
                    {   // a finger on a knob, button or switch of the set: no long press ("What you're watching")
                        int num; float kx, ky; int vt = shown_view != VIEW_FULL && !over_chat_buttons(lx, ly) ? view_touch(shown_view, lx, ly, &num, &kx, &ky) : VT_NONE;
                        tf.ctrl = vt != VT_NONE && vt != VT_SCREEN;
                    }
                    tf.on = true; tf.drag = tf.longp = false; tf.axis = 0; tf.x0 = lx; tf.y0 = ly; tf.lx = lx; tf.ly = ly; tf.acc = tf.accx = 0; tf.t0 = now; chat_ui.mouse_x = lx; chat_ui.mouse_y = ly; continue; }
                if (!tf.on) continue;
                if (e.type == SDL_FINGERMOTION) {
                    if (knob.which) { knob_move(lx, ly); tf.drag = false; tf.lx = lx; tf.ly = ly; continue; }   // turning a knob
                    float dy = ly - tf.ly, dx = lx - tf.lx; tf.ly = ly; tf.lx = lx;
                    if (!tf.drag && fabsf(ly - tf.y0) + fabsf(lx - tf.x0) > 14) {
                        tf.drag = true;
                        tf.axis = fabsf(lx - tf.x0) > fabsf(ly - tf.y0) ? 2 : 1;
                    }
                    if (!tf.drag) continue;
                    tf.acc += dy; tf.accx += dx;
                    if (menu.open && tf.axis == 2) menu_slide(tf.y0, &tf.accx);   // sideways on a setting: slide its value
                    else if (menu.open) { while (tf.acc > 40) { menu_wheel(1); tf.acc -= 40; } while (tf.acc < -40) { menu_wheel(-1); tf.acc += 40; } }
                    else if (gui.open) {                                  // the list / time axis follow the finger
                        if (tf.axis == 2 && tf.y0 >= 380) gui_drag(&gui, G, dx, 0);
                        else if (tf.axis == 1) gui_drag(&gui, G, 0, dy);
                    }
                    else if (chat_ui.open && tf.x0 >= CHAT_X) { chat_scroll(tf.acc); tf.acc = 0; }
                    continue;
                }
                tf.on = false;                                           // finger up
                if (knob.which && knob_end()) continue;                  // (a knob was turned)
                if (gui.open) gui_drag_end(&gui);
                if (tf.longp) continue;                                  // (the long press already acted)
                if (tf.drag) {
                    float dy = ly - tf.y0, dx = lx - tf.x0;
                    bool watching = !menu.open && !gui.open && !wm.open && !pk.open && !(chat_ui.open && tf.x0 >= CHAT_X);
                    if (tf.axis == 3) continue;                          // (a pinch)
                    if (watching && fabsf(dy) > 90 && fabsf(dy) > 2 * fabsf(dx))
                        step_channel(dy < 0 ? +1 : -1);                  // swipe up: next channel
                    else if (watching && fabsf(dx) > 140 && fabsf(dx) > 2 * fabsf(dy))
                        swipe_view(dx < 0 ? +1 : -1);                    // swipe sideways: next room (in a room) or TV set
                    continue;
                }
                SDL_Event c; SDL_zero(c);                                 // a tap: same as a left click there
                c.type = SDL_MOUSEBUTTONDOWN; c.button.button = SDL_BUTTON_LEFT; c.button.x = (int)lx; c.button.y = (int)ly; c.button.windowID = SYNTH_KEY;
                SDL_PushEvent(&c);
                continue;
            }
            if ((e.type == SDL_MOUSEBUTTONDOWN || e.type == SDL_MOUSEMOTION || e.type == SDL_MOUSEWHEEL) && e.button.which == SDL_TOUCH_MOUSEID) continue;
            if (e.type == SDL_QUIT) running = false;
            else if (e.type == SDL_MOUSEMOTION) {
                hints_until = now + 3000; chat_ui.mouse_x = (float)e.motion.x; chat_ui.mouse_y = (float)e.motion.y;
                if (knob.which && !tf.on) knob_move((float)e.motion.x, (float)e.motion.y);
                if (mdrag.what == 1) {                            // the chat's edge: width follows the mouse
                    float sc = clampf_((UI_W - 20 - (float)e.motion.x) / 410.0f, 0.8f, 1.7f);
                    sc = roundf(sc * 20) / 20;
                    if (sc != cfg.chat_scale) { cfg.chat_scale = sc; chat_ui.size_dirty = true; }
                } else if (mdrag.what == 2) {                     // the book: down lowers it
                    float dy = (float)e.motion.y - mdrag.y0;
                    if (fabsf(dy) > 8) mdrag.moved = true;
                    if (mdrag.moved) book_lower = clampf_(mdrag.v0 + dy, 0, BOOK_LOWER_MAX);
                }
            }
            else if (e.type == SDL_CONTROLLERDEVICEADDED) {
                SDL_GameController* gc = SDL_GameControllerOpen(e.cdevice.which);
                log_printf("input: controller %s", gc ? SDL_GameControllerName(gc) : SDL_GetError());
            }
            else if (e.type == SDL_CONTROLLERBUTTONDOWN) {          // pads map onto the keyboard controls
                in_used_pad(SDL_GameControllerFromInstanceID(e.cbutton.which));
                hints_until = now + 4000;
                int bt = e.cbutton.button;
                if (menu.open && menu.card == 3 && menu.ed_capture == 2) { ed_button(bt); continue; }
                if (bt == SDL_CONTROLLER_BUTTON_LEFTSHOULDER || bt == SDL_CONTROLLER_BUTTON_RIGHTSHOULDER) {   // both shoulders: the lock combo coming, not sync
                    SDL_GameController* sgc = SDL_GameControllerFromInstanceID(e.cbutton.which);
                    if (sgc && SDL_GameControllerGetButton(sgc, SDL_CONTROLLER_BUTTON_LEFTSHOULDER) && SDL_GameControllerGetButton(sgc, SDL_CONTROLLER_BUTTON_RIGHTSHOULDER)) { held.on = false; continue; }
                }
                if (sleeping) { wake_up(); continue; }
                SDL_Keycode k = 0;
                if (menu.open || gui.open || wm.open || pk.open) {   // menus, the guide and the picker: fixed navigation
                    switch (bt) {
                    case SDL_CONTROLLER_BUTTON_DPAD_UP: k = SDLK_UP; break;
                    case SDL_CONTROLLER_BUTTON_DPAD_DOWN: k = SDLK_DOWN; break;
                    case SDL_CONTROLLER_BUTTON_DPAD_LEFT: k = SDLK_LEFT; break;
                    case SDL_CONTROLLER_BUTTON_DPAD_RIGHT: k = SDLK_RIGHT; break;
                    case SDL_CONTROLLER_BUTTON_A: k = SDLK_RETURN; break;
                    case SDL_CONTROLLER_BUTTON_B: k = SDLK_ESCAPE; break;
                    case SDL_CONTROLLER_BUTTON_X: k = menu.open ? (menu.card == 3 || menu.card == 4 || menu.card == 10 ? SDLK_DELETE : 0) : wm.open ? 0 : SDLK_b; break;
                    case SDL_CONTROLLER_BUTTON_Y: k = gui.open ? SDLK_s : (menu.open && menu.card == 10) ? SDLK_r : 0; break;   // guide: spelunk; my channels: rename
                    case SDL_CONTROLLER_BUTTON_RIGHTSTICK: k = gui.open && !wm.open ? SDLK_b : 0; break;   // guide: the highlighted program's menu
                    case SDL_CONTROLLER_BUTTON_LEFTSHOULDER: k = SDLK_PAGEUP; break;
                    case SDL_CONTROLLER_BUTTON_RIGHTSHOULDER: k = SDLK_PAGEDOWN; break;
                    case SDL_CONTROLLER_BUTTON_BACK: k = SDLK_ESCAPE; break;
                    case SDL_CONTROLLER_BUTTON_START: k = gui.open ? SDLK_g : SDLK_ESCAPE; break;
                    case IN_BTN_ZL: k = pk.open ? SDLK_ESCAPE : 0; break;
                    case IN_BTN_ZR: k = gui.open && !wm.open && !menu.open ? SDLK_i : 0; break;   // guide: the info card, big
                    default: break;
                    }
                } else if (chat_ui.open && (bt == SDL_CONTROLLER_BUTTON_A || bt == SDL_CONTROLLER_BUTTON_B)) {
                    if (bt == SDL_CONTROLLER_BUTTON_B) { chat_ui.open = false; log_printf("chat: closed"); continue; }
                    k = SDLK_RETURN;                                // A: send the picked reaction
                } else k = in_translate_button(bt);                  // watching: your bindings
                if (k) { SDL_Event ke; SDL_zero(ke); ke.type = SDL_KEYDOWN; ke.key.keysym.sym = k; ke.key.windowID = SYNTH_KEY; SDL_PushEvent(&ke); }
            }
            else if (e.type == SDL_KEYDOWN && e.key.windowID != SYNTH_KEY && (in_used_keyboard(), false)) {}   // (note the device)
            else if (sleeping && (e.type == SDL_KEYDOWN || e.type == SDL_MOUSEBUTTONDOWN)) wake_up();
            else if (e.type == SDL_MOUSEBUTTONDOWN && e.button.button == SDL_BUTTON_LEFT && menu.open) {
                float lx = (float)e.button.x, ly = (float)e.button.y;
                menu_click(lx, ly);
            }
            else if (e.type == SDL_MOUSEWHEEL && menu.open) menu_wheel(e.wheel.y);
            else if (e.type == SDL_TEXTINPUT && menu.open && menu.card == 9) name_text(e.text.text);
            else if (e.type == SDL_KEYDOWN && pk.open) { hints_until = now + 4000; pk_key(e.key.keysym.sym); }
            else if (e.type == SDL_MOUSEBUTTONDOWN && e.button.button == SDL_BUTTON_LEFT && pk.open) pk_click((float)e.button.x, (float)e.button.y);
            else if (e.type == SDL_MOUSEWHEEL && pk.open) pk_move(e.wheel.y > 0 ? -1 : +1, 0);
            else if (e.type == SDL_KEYDOWN && menu.open) menu_key(e.key.keysym.sym);
            else if (e.type == SDL_KEYDOWN && wm.open) wm_key(e.key.keysym.sym);
            else if (e.type == SDL_MOUSEBUTTONDOWN && e.button.button == SDL_BUTTON_LEFT && wm.open) {
                int r = -1;
                float mx_ = (float)e.button.x, my_ = (float)e.button.y;
                if (hit(&wm_arrow[0], mx_, my_) || hit(&wm_arrow[1], mx_, my_)) { wm.row = 0; wm_key(hit(&wm_arrow[1], mx_, my_) ? SDLK_RIGHT : SDLK_LEFT); continue; }
                for (int i = 0; i < 5; i++) if (hit(&wm_hit[i], mx_, my_)) r = i;
                if (r >= 0) { wm.row = r; wm_do(r); } else wm.open = false;
            }
            else if (e.type == SDL_MOUSEBUTTONDOWN && e.button.button == SDL_BUTTON_LEFT && gui.open) {
                char id[64] = "";
                float gx = (float)e.button.x, gy = (float)e.button.y;
                if (book_shown && e.button.windowID == SYNTH_KEY) { book_click(gx, gy); continue; }   // (a tap: touch has its own drags)
                if (book_shown) { mdrag.what = 2; mdrag.x0 = gx; mdrag.y0 = gy; mdrag.v0 = book_lower; mdrag.moved = false; continue; }   // the book: a click on let-go, or a drag
                int r = gui_click(&gui, G, gx, gy, guide_now_ms(), id, sizeof(id));
                if (r == 3) { wm_open_guide(); continue; }
                if (r == 4) { spelunk(); gui_open(&gui, G, cfg.last, guide_now_ms()); continue; }
                if (r) gui.open = false;
                if (r == 2 && strcmp(id, cfg.last)) tune(id);
            }
            else if (e.type == SDL_MOUSEBUTTONUP && e.button.button == SDL_BUTTON_LEFT && mdrag.what) {
                if (mdrag.what == 2 && !mdrag.moved && gui.open && book_shown) book_click(mdrag.x0, mdrag.y0);
                if (mdrag.what == 1 && chat_ui.size_dirty) { chat_ui.size_dirty = false; config_save(); log_printf("chat: size %.0f%% (mouse)", cfg.chat_scale * 100); }
                mdrag.what = 0;
            }
            else if (e.type == SDL_MOUSEBUTTONDOWN && e.button.button == SDL_BUTTON_LEFT && chat_ui.open && !gui.open && !menu.open && !wm.open && !pk.open &&
                     e.button.windowID != SYNTH_KEY && fabsf((float)e.button.x - CHAT_X) < 10 && e.button.y > 24 && e.button.y < UI_H - 76) {
                mdrag.what = 1; mdrag.x0 = (float)e.button.x; mdrag.moved = false;     // grabbed the chat's edge
            }
            else if (e.type == SDL_MOUSEWHEEL && gui.open && book_shown && (SDL_GetModState() & KMOD_SHIFT))
                book_lower = clampf_(book_lower - e.wheel.y * 52.0f, 0, BOOK_LOWER_MAX);   // Shift+wheel: lower / lift the book
            else if (e.type == SDL_MOUSEWHEEL && gui.open && book_shown) { char id_[64]; gui_key(&gui, G, e.wheel.y > 0 ? SDLK_UP : SDLK_DOWN, guide_now_ms(), id_, sizeof(id_)); }
            else if (e.type == SDL_MOUSEWHEEL && gui.open) gui_wheel(&gui, G, e.wheel.y);
            else if (e.type == SDL_MOUSEWHEEL && chat_ui.open && chat_ui.mouse_x >= CHAT_X && (SDL_GetModState() & KMOD_CTRL)) {
                float sc = clampf_(cfg.chat_scale + (e.wheel.y > 0 ? 0.1f : -0.1f), 0.8f, 1.7f);   // Ctrl+wheel: chat size
                if (sc != cfg.chat_scale) { cfg.chat_scale = sc; config_save(); log_printf("chat: size %.0f%% (wheel)", sc * 100); }
            }
            else if (e.type == SDL_MOUSEWHEEL && chat_ui.open && chat_ui.mouse_x >= CHAT_X) chat_scroll(e.wheel.y * 60.0f);
            else if (e.type == SDL_MOUSEBUTTONDOWN && e.button.button == SDL_BUTTON_LEFT && !gui.open && !menu.open && !wm.open &&
                     e.button.windowID != SYNTH_KEY && knob_start((float)e.button.x, (float)e.button.y)) {}   // (the mouse turns a knob)
            else if (e.type == SDL_MOUSEMOTION && knob.which && !tf.on) knob_move((float)e.motion.x, (float)e.motion.y);
            else if (e.type == SDL_MOUSEBUTTONUP && e.button.button == SDL_BUTTON_LEFT && knob.which && !tf.on) {
                float mx = (float)e.button.x, my = (float)e.button.y;
                if (!knob_end()) watch_tap(mx, my, now);                 // pressed and let go: a click on the knob
            }
            else if (e.type == SDL_MOUSEWHEEL && !gui.open && !menu.open && !wm.open && pip_hit.w > 0 && cfg.pip_mode == 2 && hit(&pip_hit, chat_ui.mouse_x, chat_ui.mouse_y))
                pip_step(e.wheel.y > 0 ? +1 : -1);                    // the wheel over the corner: its channel
            else if (e.type == SDL_MOUSEWHEEL && !gui.open && !menu.open && !wm.open && !(chat_ui.open && chat_ui.mouse_x >= CHAT_X)) {
                int num; float kx, ky;                                   // the wheel: over a knob turns it, else zooms
                int vt = view_is_frame(shown_view) ? view_touch(shown_view, chat_ui.mouse_x, chat_ui.mouse_y, &num, &kx, &ky) : VT_NONE;
                if (vt == VT_KNOB_CH) { ch_turn += e.wheel.y > 0 ? 0.52f : -0.52f; step_channel(e.wheel.y > 0 ? +1 : -1); }
                else if (vt == VT_KNOB_VOL) vol_step(e.wheel.y > 0 ? +1 : -1);
                else zoom_by(e.wheel.y > 0 ? 0.1f : -0.1f);
            }
            else if (e.type == SDL_MOUSEBUTTONDOWN && e.button.button == SDL_BUTTON_LEFT && !gui.open && !menu.open) {
                float mx = (float)e.button.x, my = (float)e.button.y;
                if (view_is_frame(shown_view) && (mx < 160 || mx >= 1120) && !wm.open && !over_chat_buttons(mx, my)) { watch_tap(mx, my, now); continue; }   // the set's controls (after the chat's buttons)
                int hb = -1;
                for (int i = 0; i < nhint_hit; i++) if (hit(&hint_hit[i].r, mx, my)) hb = i;
                if (hb >= 0) {                                   // a tap / click on the controls bar
                    SDL_Event ke; SDL_zero(ke); ke.type = SDL_KEYDOWN; ke.key.keysym.sym = hint_hit[hb].k; ke.key.windowID = SYNTH_KEY;
                    SDL_PushEvent(&ke);
                    continue;
                }
                int rb = -1;
                if (chat_ui.open && chat_fold_hit.w > 0 && hit(&chat_fold_hit, mx, my)) { chat_fold(); continue; }
                if (chat_ui.open) for (int i = 0; i < SOCIAL_REACTIONS; i++) if (hit(&react_hit[i], mx, my)) rb = i;
                if (rb >= 0) { chat_ui.sel = rb; react_send(rb); }
                else if (chat_ui.open && newest_hit.w > 0 && hit(&newest_hit, mx, my)) chat_ui.scroll = 0;   // "Newest"
                else if (chat_ui.open && mx >= CHAT_X) {}                              // (a click in the chat panel)

                else if (hit(&live_hit[0], mx, my) || hit(&live_hit[1], mx, my)) go_live();
                else watch_tap(mx, my, now);
            }
            else if (e.type == SDL_KEYDOWN && gui.open && book_shown && (e.key.keysym.mod & KMOD_SHIFT) &&
                     (e.key.keysym.sym == SDLK_UP || e.key.keysym.sym == SDLK_DOWN))   // Shift+Down lowers the book, Shift+Up lifts it
                book_lower = clampf_(book_lower + (e.key.keysym.sym == SDLK_DOWN ? 104.0f : -104.0f), 0, BOOK_LOWER_MAX);
            else if (e.type == SDL_KEYDOWN && gui.open && !(e.key.keysym.sym >= SDLK_0 && e.key.keysym.sym <= SDLK_9)) {
                SDL_Keycode gk = e.key.keysym.sym;
                bool synth = e.key.windowID == SYNTH_KEY;
                if ((synth && gk == SDLK_b) || (!synth && gk == in_key(A_FAVORITE) && gk != SDLK_UP && gk != SDLK_DOWN && gk != SDLK_LEFT && gk != SDLK_RIGHT)) {
                    wm_open_guide();
                    continue;
                }
                if ((synth && gk == SDLK_s) || (!synth && gk == in_key(A_SPELUNK))) {      // a random channel, straight from the guide
                    spelunk();                                    // tunes it in the TV corner; the guide jumps to it
                    gui_open(&gui, G, cfg.last, guide_now_ms());
                    continue;
                }
                char id[64] = "";
                int r = gui_key(&gui, G, gk, guide_now_ms(), id, sizeof(id));
                if (r) gui.open = false;
                if (r == 2) {
                    if (strcmp(id, cfg.last)) tune(id);
                    else { banner_until = now + 5000; osd_until = now + 3000; }
                }
            }
            else if (e.type == SDL_KEYDOWN) {
                SDL_Keycode k = e.key.keysym.sym;
                if (e.key.windowID != SYNTH_KEY) k = in_translate_key(k);   // your key bindings
                hints_until = now + 4000;
                if (!k) continue;
                if (gui.open) gui.open = false;                         // (a channel number typed in the guide)
                if (k == SDLK_t) { chat_ui.open = !chat_ui.open; chat_ui.scroll = 0; log_printf("chat: %s", chat_ui.open ? "opened" : "closed"); continue; }
                if (chat_ui.open) {                                     // the chat panel: scroll, pick and send reactions
                    if (k == SDLK_s) { chat_fold(); continue; }          // (the spelunk button folds the chat away / back)
                    if (e.key.windowID != SYNTH_KEY && (k == SDLK_UP || k == SDLK_DOWN)) { chat_scroll(k == SDLK_UP ? 60.0f : -60.0f); continue; }
                    if (k == SDLK_LEFT || k == SDLK_MINUS) { chat_ui.sel = (chat_ui.sel + SOCIAL_REACTIONS - 1) % SOCIAL_REACTIONS; continue; }
                    if (k == SDLK_RIGHT || k == SDLK_EQUALS) { chat_ui.sel = (chat_ui.sel + 1) % SOCIAL_REACTIONS; continue; }
                    if ((k == SDLK_RETURN || k == SDLK_KP_ENTER) && !digits[0] && !fav_heads_up()) { react_send(chat_ui.sel); continue; }
                    if (k >= SDLK_1 && k <= SDLK_7 && e.key.windowID != SYNTH_KEY) { chat_ui.sel = (int)(k - SDLK_1); react_send(chat_ui.sel); continue; }
                }
                if (k >= SDLK_0 && k <= SDLK_9) {
                    size_t n = strlen(digits);
                    if (n < 3) { digits[n] = (char)('0' + (k - SDLK_0)); digits[n + 1] = 0; }
                    digits_at = now;
                    continue;
                }
                // A favorite just started somewhere: the guide button opens the guide right on it.
                if ((k == SDLK_g || k == SDLK_TAB || (k == SDLK_RETURN && !digits[0])) && fav_heads_up()) {
                    fav_open_in_guide(crawl.fav_ch, crawl.fav_t); crawl.fav_ch = -1;
                    continue;
                }
                SDL_Keycode raw = e.key.keysym.sym;                     // (Shift+arrows: the arrows themselves, not their bindings)
                bool shift = ((SDL_GetModState() | e.key.keysym.mod) & KMOD_SHIFT) && e.key.windowID != SYNTH_KEY;
                if ((raw == SDLK_UP || raw == SDLK_DOWN) && shift && cfg.pip_mode) {
                    if (cfg.pip_mode == 2) pip_step(raw == SDLK_UP ? +1 : -1);   // Shift+Up / Down: the corner's channel
                    else pip_browse_step(raw == SDLK_UP ? -1 : +1);             // ...or the mini guide's highlight
                    continue;
                }
                if ((raw == SDLK_LEFT || raw == SDLK_RIGHT) && shift) {
                    pip_cycle(raw == SDLK_RIGHT ? +1 : -1);                    // Shift+Left / Right: the corner's mode
                    continue;
                }
                switch (k) {
                case SDLK_ESCAPE: menu_open(); break;
                case SDLK_UP: case SDLK_PAGEUP: step_channel(+1); break;
                case SDLK_DOWN: case SDLK_PAGEDOWN: step_channel(-1); break;
                case SDLK_BACKSPACE: if (cfg.pip_mode == 2 && cfg.pip_ch[0]) pip_swap(); else if (!pip_browse_watch()) last_channel(); break;
                case SDLK_RETURN: case SDLK_KP_ENTER:
                    if (digits[0]) { tune_dial(digits); digits[0] = 0; }
                    else if (dp_state() == DP_ERROR) { char id_[64]; snprintf(id_, sizeof(id_), "%s", cfg.last); tune(id_); }
                    else { gui_open(&gui, G, cfg.last, guide_now_ms()); guide_refresh(); }
                    break;
                case SDLK_g: case SDLK_TAB: gui_open(&gui, G, cfg.last, guide_now_ms()); guide_refresh(); break;
                case SDLK_l: go_live(); break;
                case SDLK_b: wm_open(); break;                        // what you're watching: favorite / hide
                case SDLK_i: banner_until = banner_until > now ? now : now + 8000; osd_until = now + 4000; break;
                case SDLK_s: spelunk(); break;
                case SDLK_v: cycle_room(+1); break;
                case SDLK_p: pk_open(); break;
                case SDLK_z: zoom_by(+0.1f); break;
                case SDLK_x: zoom_by(-0.1f); break;
                case SDLK_c: cfg.crt = (cfg.crt + 1) % CRT_STYLES; config_save(); { char lt[64]; snprintf(lt, sizeof(lt), "Look: %s", ui_crt_name(cfg.crt)); toast(lt, -1, 0); } break;
                case SDLK_f: case SDLK_F11:
                    cfg.fullscreen = !cfg.fullscreen;
                    SDL_SetWindowFullscreen(win, cfg.fullscreen ? SDL_WINDOW_FULLSCREEN_DESKTOP : 0);
                    config_save();
                    break;
                case SDLK_SPACE: dp_set_paused(!dp_paused()); break;
                case SDLK_m: dp_set_muted(!dp_muted()); vol_until = now + 2000; break;
                case SDLK_EQUALS: case SDLK_PLUS: case SDLK_KP_PLUS: case SDLK_RIGHT:
                    dp_set_volume(dp_volume() + 0.125f); cfg.volume = dp_volume(); config_save(); vol_until = now + 2000; break;
                case SDLK_MINUS: case SDLK_KP_MINUS: case SDLK_LEFT:
                    dp_set_volume(dp_volume() - 0.125f); cfg.volume = dp_volume(); config_save(); vol_until = now + 2000; break;
                case SDLK_LEFTBRACKET: menu_change(M_SYNC, -1, false); sync_until = now + 2500; vol_until = 0; break;
                case SDLK_RIGHTBRACKET: menu_change(M_SYNC, +1, false); sync_until = now + 2500; vol_until = 0; break;
                default: break;
                }
            }
        }
        uint64_t now = SDL_GetTicks64();
        wm_keep_poll();
        {   // right stick, the rest: the book lowers, the guide scrolls, left / right dims
            static uint64_t last_r, step_at, dim_at;
            float dt = last_r ? (now - last_r) / 1000.0f : 0; last_r = now;
            if (dt > 0.25f) dt = 0;
            bool free_ui = !menu.open && !wm.open && !pk.open && !sleeping;
            if (free_ui && !chat_ui.open && gui.open && book_shown && rs_y != 0)
                book_lower = clampf_(book_lower + rs_y * 700.0f * dt, 0, BOOK_LOWER_MAX);   // (down lowers it, up lifts it)
            else if (free_ui && !chat_ui.open && gui.open && !book_shown && rs_y != 0) {
                float push = (fabsf(rs_y) - 0.25f) / 0.75f;               // the guide's list: faster pushed further
                uint64_t every = (uint64_t)(240 - 190 * push);
                if (now - step_at >= every) {
                    step_at = now;
                    SDL_Event ke; SDL_zero(ke); ke.type = SDL_KEYDOWN; ke.key.keysym.sym = rs_y > 0 ? SDLK_DOWN : SDLK_UP; ke.key.windowID = SYNTH_KEY;
                    SDL_PushEvent(&ke);
                }
            } else if (rs_y == 0) step_at = 0;
            {   // watching with a second channel in the corner: up / down changes the corner's channel
                static uint64_t pip_at;
                if (free_ui && !chat_ui.open && !gui.open && cfg.pip_mode && fabsf(rs_y) > 0.6f && fabsf(rs_y) > fabsf(rs_x)) {
                    if (now - pip_at > (cfg.pip_mode == 1 ? 220 : 380)) {
                        pip_at = now;
                        if (cfg.pip_mode == 2) pip_step(rs_y < 0 ? +1 : -1);   // up: the next channel, like the D-pad
                        else pip_browse_step(rs_y < 0 ? -1 : +1);           // the mini guide: up moves up the list
                    }
                } else if (fabsf(rs_y) <= 0.6f) pip_at = 0;
            }
            {   // left / right: the corner's mode, a step per push (the dimmer is in the Menu)
                static bool rx_held;
                if (free_ui && !chat_ui.open && !gui.open && fabsf(rs_x) > 0.6f && fabsf(rs_x) > fabsf(rs_y)) {
                    if (!rx_held) { rx_held = true; pip_cycle(rs_x > 0 ? +1 : -1); }
                } else if (fabsf(rs_x) <= 0.35f) rx_held = false;
                (void)dim_at;
            }
        }
        {   static uint64_t last_f;                                    // right stick: smooth chat scrolling
            float dt = last_f ? (float)(now - last_f) / 1000.0f : 0; last_f = now;
            if (chat_ui.open && chat_ui.stick != 0 && dt < 0.25f) chat_scroll(-chat_ui.stick * 900.0f * dt);
            static uint64_t size_at;                                   // left stick: chat size, a step at a time
            if (chat_ui.open && chat_ui.lstick != 0 && now - size_at > 160) {
                size_at = now;
                float sc = cfg.chat_scale + (chat_ui.lstick > 0 ? 0.1f : -0.1f);
                sc = sc < 0.8f ? 0.8f : sc > 1.7f ? 1.7f : sc;
                sc = (float)(int)(sc * 10 + 0.5f) / 10.0f;
                if (sc != cfg.chat_scale) { cfg.chat_scale = sc; chat_ui.size_dirty = true; }
            }
            if (chat_ui.size_dirty && chat_ui.lstick == 0) { chat_ui.size_dirty = false; config_save(); log_printf("chat: size %.0f%%", cfg.chat_scale * 100); }
        }
        if (gui.open) gui_tick(&gui, G, guide_now_ms());
        sync_apply();
        {   // zoom with the left stick: slow with a small push, faster pushed all the way (3DS parity)
            static uint64_t zt;
            if (zoom_stick != 0 && !chat_ui.open && !menu.open && !gui.open && !wm.open && !pk.open && (sync_key[0] || in_room_now())) {
                float push = (fabsf(zoom_stick) - 0.2f) / 0.8f, dt = zt ? (now - zt) / 1000.0f : 0;
                if (dt > 0.1f) dt = 0.1f;
                zoom_by((zoom_stick > 0 ? 1 : -1) * (0.05f + 0.6f * push * push) * dt);
            }
            zt = now;
            zoom_settle();
            view_set_overlay(plat_handheld() ? 0.6f : 1.0f);     // the room's glass and glow: gentler on the small screen
        }
        {   // Fell behind live (a stall while the network caught up) and not paused: catch up on our
            // own - a silent skip inside the buffer, or a re-tune if it's still behind after 15 s.
            static uint64_t behind_since, next_try;
            double lag_now = dp_paused() || sleeping ? 0 : behind_ms();
            // Only a tape that was at live and then fell 30 s behind is tuned again. One that came up
            // 30 s behind (a slow server) would come up behind again: Switch 0c189db re-tuned Cubby Bear
            // three times that way, 30-40 s each.
            static uint64_t best_for; static double best_lag;
            if (best_for != tune_at) { best_for = tune_at; best_lag = 1e12; }
            if (dp_state() == DP_PLAYING && !dp_paused() && lag_now < best_lag) best_lag = lag_now;
            if (lag_now > 30000 && best_lag < 10000 && dp_state() == DP_PLAYING && now >= next_try) {
                // The console slept (the Switch's clock jumps; ours doesn't): nothing buffered can cover it.
                log_printf("live: %.0f s behind (the console slept, or the tape's server is slow) - re-tuning now", lag_now / 1000);
                next_try = now + 5000; behind_since = 0;
                char id_[48]; snprintf(id_, sizeof(id_), "%s", cfg.last); tune(id_);
            }
            else if (!dp_paused() && !sleeping && dp_state() == DP_PLAYING && behind_ms() > 0) {   // not while (re)buffering
                if (!behind_since) behind_since = now;
                if (now - behind_since > 4000 && now >= next_try) {
                    next_try = now + 2000;
                    if (dp_sync_live()) behind_since = 0;
                    else if (now - behind_since > 15000 && dp_last_dry() && now - dp_last_dry() < 45000) {
                        // It keeps running dry: the tape needs more than the connection gives (big HD
                        // tapes on Switch Wi-Fi). A re-tune would only start over 20 s behind again.
                        static uint64_t said;
                        if (now - said > 60000) { said = now; log_printf("live: behind because the tape outruns the connection - staying (no re-tune)"); }
                        static uint64_t slow_for;
                        if (slow_for != tune_at) { slow_for = tune_at; crawl_post("SLOW TAPE: this one's bigger than the connection can carry - it may pause to catch up"); }
                        behind_since = now - 4000;
                    }
                    else if (now - behind_since > 15000) {
                        log_printf("live: still behind after 15 s - re-tuning");
                        char id_[48]; snprintf(id_, sizeof(id_), "%s", cfg.last); tune(id_);
                        behind_since = 0;
                    }
                }
            } else behind_since = 0;
        }
        if (tf.on && !tf.drag && !tf.longp && !tf.ctrl && !knob.which && now - tf.t0 > 650 && !menu.open && !gui.open && !wm.open && !sleeping &&
            !(chat_ui.open && tf.x0 >= CHAT_X)) {                   // a long press on the picture: "What you're watching"
            tf.longp = true;
            wm_open();
        }
        if (pend_tune_at && now >= pend_tune_at) { char id_[48]; snprintf(id_, sizeof(id_), "%s", cfg.last); tune(id_); }
        if (held.on && now >= held.next) {                  // hold a button: it keeps going (slower when it changes channel)
            SDL_PushEvent(&held.ev);
            held.next = now + ((menu.open || gui.open) ? 110 : 220);
        }
        if (digits[0] && (strlen(digits) >= 2 || now - digits_at > 1500) && now - digits_at > 900) { tune_dial(digits); digits[0] = 0; }
        if (quit_requested) running = false;
        mine_tick(guide_now_ms());
        link_frame(now);
        if (sleep_at && now >= sleep_at) {
            sleep_at = 0; sleep_choice = 0; sleeping = true;
            menu.open = false; gui.open = false;
            dp_stop();
            log_printf("sleep timer: stopped playback");
        }
        if (pending_spelunk && nchans) { pending_spelunk = false; spelunk(); }
        if (!cfg.last[0] && nchans) { SDL_LockMutex(chan_lock); char id[48]; snprintf(id, sizeof(id), "%s", chans[0].id); SDL_UnlockMutex(chan_lock); tune(id); }

        if (guide_snapshot(Gall)) apply_profile();
        social_set_channel(cfg.last);
        social_set_tape(tape_now(NULL));
        captions_update();
        social_set_chat_open(chat_ui.open && !cfg.chat_mini && !gui.open);   // (folded: no messages to fetch)
        dp_update(ren);
        {   // Switch: a big tape on the main screen (or a sound device that gave out) pauses the corner
#ifdef __SWITCH__
            bool heavy = (!dp_hw_decoding() && dp_video_height() > 576) || dp_sound_dead();   // (NVDEC: no pause)
#else
            bool heavy = false;
#endif
            pip_set_paused(cfg.pip_mode == 2 && heavy);
            pip_pending_tick(now);
        }
        pip_tex = pip_update(ren, &pip_asp, &pip_st);
        {   // a swap's bridge: until the main picture plays the channel (or another tune, or 20 s)
            const char* bc = pip_bridge_channel();
            if (bc[0] && (strcmp(bc, cfg.last) || (dp_state() == DP_PLAYING && dp_has_video()) || now - tune_at > 20000)) pip_bridge_end();
            bridge_tex = pip_bridge_update(ren, &bridge_asp);
        }
        check_favorite_starts();
        bulletins_tick(now);
        {   // for the log: what auto volume is doing, and the console docking / undocking
            static uint64_t av_at;
            if (cfg.auto_vol && dp_state() == DP_PLAYING && now - av_at > 30000) {
                av_at = now;
                log_printf("sound: auto volume x%.2f (level %.0f)", dp_auto_gain(), dp_auto_level());
                {   // the level stuck at one value: nothing is playing through (Switch 0c189db sat 47 min like this after
                    // opening chat, with no other word in the log) - say what the player is doing
                    static double last_lvl; static int same; static uint64_t said;
                    double lv = dp_auto_level();
                    same = lv > 0 && lv == last_lvl ? same + 1 : 0; last_lvl = lv;
                    if (same >= 2 && (!said || SDL_GetTicks64() - said > 300000)) { said = SDL_GetTicks64(); dp_log_status("no sound has moved for a minute"); }
                }
            }
#ifdef __SWITCH__
            static int mode = -1;
            int m = plat_handheld() ? 0 : 1;
            if (m != mode) { if (mode >= 0) log_printf("console: %s", m ? "docked (TV)" : "handheld"); mode = m; }
#endif
        }
        ui_frame_begin();
        uint64_t f0 = SDL_GetPerformanceCounter();
        extern unsigned ui_dbg_size, ui_dbg_render, ui_dbg_deferred; ui_dbg_size = ui_dbg_render = ui_dbg_deferred = 0;
        ui_set_text_budget(shot_prefix ? 0 : 14);         // (test screenshots want every frame complete)
        draw_frame();
        if (pk.open && (menu.open || gui.open || wm.open)) pk_close();
        pk_draw(SDL_GetTicks64());
        if (menu.open && toast_until > now) draw_bulletin_at(toast_text, 14);   // (what a menu action did, above the menu)
        draw_pair_card();                                 // (over the menu and the guide too)
        if (cfg.dim > 0) ui_rect(0, 0, UI_W, UI_H, rgba(0x000000, (uint8_t)(cfg.dim * 25)));   // dimmer (over everything)
#ifndef __SWITCH__
        if (user_shot_pending) { user_shot_pending = false; user_screenshot(); }
#endif
        double el = (now - t0) / 1000.0;
        if (shot_prefix && shot_i < nshots && el >= shots[shot_i]) {
            char sp[700]; snprintf(sp, sizeof(sp), "%s_%02d.bmp", shot_prefix, (int)shots[shot_i]);
            save_screenshot(sp);
            DpStats s; dp_stats(&s);
            { int aw, ah; float aa = 0; dp_frame(&aw, &ah, &aa); log_printf("test: picture aspect %.2f", aa); }
            log_printf("test: t=%.1f s state=%d clock=%u lag=%.0f ms buffered=%u ms video=%d %dx%d dec=%.1f fps shown=%.1f fps late=%u break=%d",
                       el, dp_state(), dp_clock_ms(), dp_live_lag_ms(), dp_buffered_ms(), dp_has_video(), s.w, s.h, s.decoded_fps, s.shown_fps, s.late_frames,
                       is_break(dp_program()) ? 1 : 0);
            shot_i++;
        }
        {
            static uint64_t slow_logged;
            double fms = (SDL_GetPerformanceCounter() - f0) * 1000.0 / SDL_GetPerformanceFrequency();
            if (fms > 50 && now - slow_logged > 10000) {
                slow_logged = now;
                extern double gui_dbg_ms[4];
                if (gui.open) log_printf("ui: slow frame %.0f ms (guide: tv %.0f, info %.0f, grid %.0f, ticker %.0f ms; %u measured, %u rendered, %u for the next frame)", fms,
                                         gui_dbg_ms[0], gui_dbg_ms[1], gui_dbg_ms[2], gui_dbg_ms[3], ui_dbg_size, ui_dbg_render, ui_dbg_deferred);
                else log_printf("ui: slow frame %.0f ms (%s; %u measured, %u rendered, %u for the next frame)", fms, menu.open ? "menu" : "tv", ui_dbg_size, ui_dbg_render, ui_dbg_deferred);
            }
        }
        SDL_RenderPresent(ren);
        if (quit_after > 0 && el >= quit_after) running = false;
    }
    social_stop();
    pip_quit();
    extras_stop();
    subs_stop();
    guide_stop();
    view_quit();
    if (tv_tex) SDL_DestroyTexture(tv_tex);
    dp_quit();
    ui_quit();
    config_save();
    mine_watch("", guide_now_ms());                    // (keeps your channel's place for next time)
    link_host_stop();
    log_printf("bye");
    log_close();
    SDL_DestroyRenderer(ren);
    SDL_DestroyWindow(win);
    SDL_Quit();
    return 0;
}
