// TV sets and rooms: the picture shown on a period TV instead of full screen.
// Sets (50s, 70s, 80s, 90s) fill the sides of the screen with the front of a set, painted in
// code; the picture sits in the set's 4:3 screen (a wider picture gets bars top and bottom).
// Rooms are photoreal scenes (scenes/<name>/: a still, the TV's bezel cut out, short loops of
// what moves, scene.txt) with the channel warped onto the set's screen. Rooms come from the
// app's own assets and from a "scenes" folder next to the settings, where anyone can drop in
// a room of their own (see docs/SCENES.md).
#pragma once
#include <SDL.h>
#include <stdbool.h>
#include <stdint.h>

enum { VIEW_FULL, VIEW_F50, VIEW_F70, VIEW_F80, VIEW_F90, VIEW_ROOM0 };   // rooms: VIEW_ROOM0 + i
enum { OSD_VCR, OSD_50S, OSD_70S, OSD_90S };   // how the TV's own on-screen channel number looks
#define VIEW_MAX_ROOMS 24

bool view_thumb(int v, SDL_Renderer* r, SDL_Texture* pic, float aspect, SDL_FRect d);   // the picker's small pictures
void view_thumbs_free(void);
bool view_warm(SDL_Renderer* r);              // a frame at a time: sets and picker pictures made ready in the background (true when done)
void view_set_camera(float x, float y, float z);   // rooms: draw zoomed (photo pixels x,y at the top-left, z times)
int  view_count(void);                         // VIEW_ROOM0 + the rooms found
const char* view_name(int v);
bool view_is_frame(int v);
bool view_is_room(int v);
int  view_osd_style(int v);
const char* view_room_id(int v);               // a room's folder name ("" otherwise)
int  view_find_room(const char* id);           // -1: not there
bool view_room_is_user(int v);                 // from the user's scenes folder

// What the set shows that changes: knobs, the LED, the keypad, the Spelunk switch.
typedef struct {
    const char* dial;        // the channel number
    float vol;               // 0..1
    float ch_turn;           // channel knob / dial turn (radians; main moves it with the channel)
    const char* entry;       // a channel number being punched in ("" none)
    uint64_t spelunk_at;     // the Spelunk switch / button was used (ticks; animates)
    int pressed, pressed_num;   // a button being pressed (VT_*), for a moment
    uint64_t pressed_at;
} ViewState;

// The set's screen (sets only): where the picture goes.
bool view_screen(int v, SDL_FRect* scr);
bool view_room_tv_box(int v, SDL_FRect* box);   // a room's TV screen: its bounding box on the canvas (rooms only)
// Draws the view. Sets: over the picture the caller drew in the screen. Rooms: `tv` (the
// 1280x720 picture texture, src = its part to show) warped onto the room's TV.
void view_draw(int v, SDL_Renderer* r, SDL_Texture* tv, const SDL_Rect* src, const ViewState* st);
void view_prepare(int v);                      // start painting the sets now (this one first)
void view_quit(void);

// Touch on the set: what a press at (x, y) hits. num: the channel (VT_CH_NUM) or digit (VT_DIGIT);
// knobs (VT_KNOB_*): cx, cy = the knob's centre, for turning it with a drag.
enum { VT_NONE, VT_SCREEN, VT_CH_UP, VT_CH_DOWN, VT_CH_NUM, VT_VOL_UP, VT_VOL_DOWN, VT_POWER,
       VT_KNOB_CH, VT_KNOB_VOL, VT_DIGIT, VT_SPELUNK };
int  view_touch(int v, float x, float y, int* num, float* cx, float* cy);
// Rooms: where (x, y) on the room lands on the TV's screen, 0..1 across and down (false: off it).
bool view_screen_point(int v, float x, float y, float* u, float* w);

void view_set_assets(const char* dir);         // built-in scenes/<name>/ live here (assets/, romfs:/)
void view_scan_rooms(const char* user_dir);    // + rooms in the user's scenes folder
bool view_available(int v, SDL_Renderer* r);   // the view can be shown (a room's files load)
void view_set_overlay(float k);                // the rooms' glass and glow strength (1 = as made)
