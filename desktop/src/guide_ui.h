// The guide screen (Prevue style): the live picture in a framed "TV" top left, an
// info card for the highlighted programme top right, a time grid of every channel
// below, and a ticker of what's coming up along the bottom.
#pragma once
#include <SDL.h>
#include <stdbool.h>
#include "guide.h"

typedef struct {
    bool   open;
    int    sel;            // highlighted channel (index into the guide's channels)
    int    top;            // first channel row on screen
    double sel_t;          // highlighted time (the programme on then is highlighted)
    double win_t0;         // grid window start (30-minute steps)
    uint64_t opened_at;
    uint64_t idle_at;      // last input (ticks): after 6 s idle the list rolls by on its own
    // The channel list scrolls by pixels: `view` is drawn, it eases to `goal`. Normally the
    // goal follows the highlight; while rolling or dragged ("free") it doesn't, and the
    // highlight stays where it is until you move it.
    float  view, goal;
    bool   free;
    bool   rolling;        // free because of the idle roll (input then snaps back to the highlight)
    uint64_t hold_until;   // roll: pause at the bottom / top
    uint64_t tick_at;      // last gui_tick (for frame time)
    double win_goal;       // after a sideways drag the time axis settles on a half hour
    bool   hdrag;
    bool   expanded;       // the info card big, the grid hidden (I / ZR / a tap on the card)
} GuideUi;

// What the PiP "TV" shows: the caller draws the live picture into the given rect.
typedef void (*GuidePipFn)(float x, float y, float w, float h);

extern bool gui_clock24;            // 24-hour times in the guide (set from the menu)

void gui_open(GuideUi* u, const GuideData* g, const char* tuned_id, double now);
void gui_focus(GuideUi* u, const GuideData* g, int ch, double t, double now);   // open on a channel / time
const GuideEntry* gui_selected(const GuideUi* u, const GuideData* g);
// Handles a key. Returns 0 = handled, 1 = close the guide, 2 = watch *tune_id (and close).
int  gui_key(GuideUi* u, const GuideData* g, SDL_Keycode k, double now, char* tune_id, size_t n);
// Mouse / touch: a click on a programme highlights it; a second click on it watches it (returns 2).
// Also 1 = the TV corner or Back (full screen), 3 = the ★ chip, 4 = the Spelunk chip.
int  gui_click(GuideUi* u, const GuideData* g, float x, float y, double now, char* tune_id, size_t n);
void gui_wheel(GuideUi* u, const GuideData* g, int dy);          // scrolls the list (not the highlight)
// Touch drag by (dx, dy) pixels: up/down scrolls the channel list, left/right the time axis.
void gui_drag(GuideUi* u, const GuideData* g, float dx, float dy);
void gui_drag_end(GuideUi* u);
// Every frame while open: eases the scroll, and (gui_autoscroll) after 6 s without input
// rolls the list slowly down, pauses at the bottom, and starts over from the top, like
// the old cable guide channel (3DS parity). The highlight doesn't move.
void gui_tick(GuideUi* u, const GuideData* g, double now);
void gui_touch(GuideUi* u);          // any input: restarts the idle timer
extern bool gui_autoscroll;
extern const char* (*gui_facts)(const char* title, const char* year);   // about a show: text, "" none, NULL still looking
extern bool (*gui_fav_channel)(const char* id);   // a ★ beside favorite channels (profiles)          // Menu > PICTURE > Guide auto-scroll
// On a room's TV the guide is just its listings (no picture, no info card), more rows of them.
void gui_set_tv_mode(bool on);
void gui_draw(GuideUi* u, const GuideData* g, const char* tuned_id, double now, GuidePipFn pip, const char* status);
