// Controls: which key / controller button does what, remappable from the menu,
// and the labels the hints use (keyboard keys, or the buttons of whatever
// controller was used last - Xbox, PlayStation or Nintendo).
#pragma once
#include <SDL.h>
#include <stdbool.h>
#include <stdio.h>

typedef enum {
    A_CH_UP, A_CH_DOWN, A_GUIDE, A_LAST, A_INFO, A_SPELUNK, A_LIVE, A_FAVORITE,
    A_PAUSE, A_MUTE, A_VOL_UP, A_VOL_DOWN, A_CRT, A_FULLSCREEN, A_MENU, A_CHAT, A_VIEWS,
    A_N
} Action;

// The triggers (ZL/ZR, LT/RT, L2/R2) are axes in SDL: main.c turns them into these buttons.
#define IN_BTN_ZL (SDL_CONTROLLER_BUTTON_MAX + 1)
#define IN_BTN_ZR (SDL_CONTROLLER_BUTTON_MAX + 2)

typedef enum { PAD_XBOX, PAD_PLAYSTATION, PAD_NINTENDO } PadStyle;

void        in_defaults(void);
const char* in_action_name(Action a);
SDL_Keycode in_canonical_key(Action a);      // the key the app's own handler understands
SDL_Keycode in_key(Action a);                 // bound key (0 = none)
int         in_button(Action a);              // bound controller button (-1 = none)
void        in_set_key(Action a, SDL_Keycode k);      // also unbinds k from any other action
void        in_set_button(Action a, int b);

// Watching (not in a menu or the guide): what a pressed key / button means.
// Returns the canonical key to act on, or 0 to ignore the press.
SDL_Keycode in_translate_key(SDL_Keycode k);
SDL_Keycode in_translate_button(int b);

// Last device used, for the prompts.
void     in_used_keyboard(void);
void     in_used_pad(SDL_GameController* gc);
bool     in_pad_mode(void);
PadStyle in_pad_style(void);
void     in_force_pad(PadStyle s);            // Switch: always a controller

// Labels: "G", "Esc", "A", "LB", "×", "L1"...
const char* in_key_label(SDL_Keycode k);
const char* in_button_label(int b);
const char* in_label(Action a);               // for the current device
const char* in_nav_label(int which);          // 0 choose, 1 change, 2 select, 3 back, 4 pages

// Settings file lines: "key.<action>=<keyname>" and "pad.<action>=<button>"
void in_migrate_pad_v2(void);
int  in_repair_guide(void);         // guide left with no button: back on A (returns 1 if it changed)        // old settings: guide on A, pause on Start / +
void in_load_line(const char* k, const char* v);
void in_save(FILE* f);
