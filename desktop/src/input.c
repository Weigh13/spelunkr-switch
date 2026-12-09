#include "input.h"
#include <string.h>
#include <stdlib.h>

typedef struct {
    const char* id;        // settings name
    const char* name;      // shown in the menu
    SDL_Keycode canon;     // what main.c's handler acts on
    SDL_Keycode def_key;
    int         def_btn;
} ActionDef;

static const ActionDef DEF[A_N] = {
    [A_CH_UP]      = { "ch_up",      "Channel up",          SDLK_UP,        SDLK_UP,        SDL_CONTROLLER_BUTTON_DPAD_UP },
    [A_CH_DOWN]    = { "ch_down",    "Channel down",        SDLK_DOWN,      SDLK_DOWN,      SDL_CONTROLLER_BUTTON_DPAD_DOWN },
    [A_GUIDE]      = { "guide",      "Guide",               SDLK_g,         SDLK_g,         SDL_CONTROLLER_BUTTON_A },
    [A_LAST]       = { "last",       "Last channel",        SDLK_BACKSPACE, SDLK_BACKSPACE, SDL_CONTROLLER_BUTTON_B },
    [A_INFO]       = { "info",       "What's on (banner)",  SDLK_i,         SDLK_i,         SDL_CONTROLLER_BUTTON_X },
    [A_SPELUNK]    = { "spelunk",    "Spelunk (random)",    SDLK_s,         SDLK_s,         SDL_CONTROLLER_BUTTON_Y },
    [A_LIVE]       = { "live",       "Go live",             SDLK_l,         SDLK_l,         SDL_CONTROLLER_BUTTON_LEFTSTICK },
    [A_FAVORITE]   = { "favorite",   "Favorite / hide...",   SDLK_b,         SDLK_b,         SDL_CONTROLLER_BUTTON_RIGHTSTICK },
    [A_PAUSE]      = { "pause",      "Pause",               SDLK_SPACE,     SDLK_SPACE,     SDL_CONTROLLER_BUTTON_START },
    [A_MUTE]       = { "mute",       "Mute",                SDLK_m,         SDLK_m,         -1 },
    [A_VOL_UP]     = { "vol_up",     "Volume up",           SDLK_EQUALS,    SDLK_RIGHT,     SDL_CONTROLLER_BUTTON_DPAD_RIGHT },
    [A_VOL_DOWN]   = { "vol_down",   "Volume down",         SDLK_MINUS,     SDLK_LEFT,      SDL_CONTROLLER_BUTTON_DPAD_LEFT },
    [A_CRT]        = { "crt",        "CRT look",            SDLK_c,         SDLK_c,         -1 },
    [A_FULLSCREEN] = { "fullscreen", "Fullscreen",          SDLK_f,         SDLK_f,         -1 },
    [A_MENU]       = { "menu",       "Menu",                SDLK_ESCAPE,    SDLK_ESCAPE,    SDL_CONTROLLER_BUTTON_BACK },
    [A_CHAT]       = { "chat",       "Chat & reactions",    SDLK_t,         SDLK_t,         IN_BTN_ZR },
    [A_VIEWS]      = { "views",      "TV sets & rooms",     SDLK_p,         SDLK_p,         IN_BTN_ZL },
};

static SDL_Keycode keys[A_N];
static int btns[A_N];
static bool pad_mode, forced;
static PadStyle style = PAD_XBOX;

void in_defaults(void) {
    for (int i = 0; i < A_N; i++) { keys[i] = DEF[i].def_key; btns[i] = DEF[i].def_btn; }
}
const char* in_action_name(Action a) { return DEF[a].name; }
SDL_Keycode in_canonical_key(Action a) { return DEF[a].canon; }
SDL_Keycode in_key(Action a) { return keys[a]; }
int in_button(Action a) { return btns[a]; }

void in_set_key(Action a, SDL_Keycode k) {
    for (int i = 0; i < A_N; i++) if (keys[i] == k) keys[i] = 0;
    keys[a] = k;
}
void in_set_button(Action a, int b) {
    for (int i = 0; i < A_N; i++) if (btns[i] == b) btns[i] = -1;
    btns[a] = b;
}

SDL_Keycode in_translate_key(SDL_Keycode k) {
    for (int i = 0; i < A_N; i++) if (keys[i] == k) return DEF[i].canon;
    // An action's own key still works if nothing else took it - unless the action was
    // moved to another key and this one is now free (then it does nothing).
    for (int i = 0; i < A_N; i++) if (DEF[i].canon == k && DEF[i].def_key == k && keys[i] != k && keys[i] != 0) return 0;
    switch (k) {   // extras that always work
    case SDLK_PLUS: case SDLK_KP_PLUS: return SDLK_EQUALS;
    case SDLK_KP_MINUS: return SDLK_MINUS;
    default: return k;
    }
}

SDL_Keycode in_translate_button(int b) {
    for (int i = 0; i < A_N; i++) if (btns[i] == b) return DEF[i].canon;
    switch (b) {   // fixed: A opens the guide (or enters a channel number), shoulders nudge the picture timing
    case SDL_CONTROLLER_BUTTON_A: return SDLK_RETURN;
    case SDL_CONTROLLER_BUTTON_LEFTSHOULDER: return SDLK_LEFTBRACKET;
    case SDL_CONTROLLER_BUTTON_RIGHTSHOULDER: return SDLK_RIGHTBRACKET;
    default: return 0;
    }
}

// Settings saved before the new controller defaults (Start/+ opened the guide, nothing paused):
// move the guide to A and pause to Start/+, unless the player already put something else there.
void in_migrate_pad_v2(void) {
    if (btns[A_GUIDE] == SDL_CONTROLLER_BUTTON_START) btns[A_GUIDE] = SDL_CONTROLLER_BUTTON_A;
    bool a_taken = false, start_taken = false;
    for (int i = 0; i < A_N; i++) {
        if (i != A_GUIDE && btns[i] == SDL_CONTROLLER_BUTTON_A) a_taken = true;
        if (i != A_PAUSE && btns[i] == SDL_CONTROLLER_BUTTON_START) start_taken = true;
    }
    if (a_taken && btns[A_GUIDE] == SDL_CONTROLLER_BUTTON_A) btns[A_GUIDE] = -1;
    if (btns[A_PAUSE] < 0 && !start_taken) btns[A_PAUSE] = SDL_CONTROLLER_BUTTON_START;
}

// The guide with no button (the v2 move found A taken - the controls bar showed "-" for it):
// A opens the guide again, and whatever held A goes back to its own default button.
int in_repair_guide(void) {
    if (btns[A_GUIDE] >= 0) return 0;
    for (int i = 0; i < A_N; i++)
        if (i != A_GUIDE && btns[i] == SDL_CONTROLLER_BUTTON_A) {
            int d = DEF[i].def_btn;
            bool free_ = d >= 0 && d != SDL_CONTROLLER_BUTTON_A;
            for (int j = 0; j < A_N && free_; j++) if (j != i && btns[j] == d) free_ = false;
            btns[i] = free_ ? d : -1;
        }
    btns[A_GUIDE] = SDL_CONTROLLER_BUTTON_A;
    return 1;
}

void in_used_keyboard(void) { if (!forced) pad_mode = false; }
void in_used_pad(SDL_GameController* gc) {
    pad_mode = true;
    if (forced || !gc) return;
    switch (SDL_GameControllerGetType(gc)) {
    case SDL_CONTROLLER_TYPE_PS3: case SDL_CONTROLLER_TYPE_PS4: case SDL_CONTROLLER_TYPE_PS5: style = PAD_PLAYSTATION; break;
    case SDL_CONTROLLER_TYPE_NINTENDO_SWITCH_PRO: style = PAD_NINTENDO; break;
    default: style = PAD_XBOX; break;
    }
}
bool in_pad_mode(void) { return pad_mode; }
PadStyle in_pad_style(void) { return style; }
void in_force_pad(PadStyle s) { forced = true; pad_mode = true; style = s; }

const char* in_key_label(SDL_Keycode k) {
    switch (k) {
    case 0: return "-";
    case SDLK_UP: return "\xE2\x86\x91";
    case SDLK_DOWN: return "\xE2\x86\x93";
    case SDLK_LEFT: return "\xE2\x86\x90";
    case SDLK_RIGHT: return "\xE2\x86\x92";
    case SDLK_BACKSPACE: return "Bksp";
    case SDLK_ESCAPE: return "Esc";
    case SDLK_SPACE: return "Space";
    case SDLK_RETURN: return "Enter";
    case SDLK_PAGEUP: return "PgUp";
    case SDLK_PAGEDOWN: return "PgDn";
    case SDLK_EQUALS: return "+";
    case SDLK_MINUS: return "-";
    default: {
        // SDL_GetKeyName reuses one buffer: copy into a small ring so several labels can coexist.
        static char ring[24][32]; static int ri;
        char* o = ring[ri++ % 24];
        snprintf(o, 32, "%s", SDL_GetKeyName(k));
        return o;
    }
    }
}

const char* in_button_label(int b) {
    static const char* XB[] = { "A", "B", "X", "Y", "View", "Xbox", "Menu", "LS", "RS", "LB", "RB",
                                "\xE2\x86\x91", "\xE2\x86\x93", "\xE2\x86\x90", "\xE2\x86\x92" };
    static const char* PS[] = { "\xC3\x97", "\xE2\x97\x8B", "\xE2\x96\xA1", "\xE2\x96\xB3", "Share", "PS", "Options", "L3", "R3", "L1", "R1",
                                "\xE2\x86\x91", "\xE2\x86\x93", "\xE2\x86\x90", "\xE2\x86\x92" };
    // SDL reports Nintendo buttons by their printed labels (A on the right), so the names match.
    static const char* NT[] = { "A", "B", "X", "Y", "\xE2\x88\x92", "Home", "+", "L-stick", "R-stick", "L", "R",
                                "\xE2\x86\x91", "\xE2\x86\x93", "\xE2\x86\x90", "\xE2\x86\x92" };
    if (b == IN_BTN_ZL || b == IN_BTN_ZR) {
        bool r = b == IN_BTN_ZR;
        return style == PAD_PLAYSTATION ? (r ? "R2" : "L2") : style == PAD_NINTENDO ? (r ? "ZR" : "ZL") : (r ? "RT" : "LT");
    }
    if (b < 0 || b > SDL_CONTROLLER_BUTTON_DPAD_RIGHT) return "-";
    return style == PAD_PLAYSTATION ? PS[b] : style == PAD_NINTENDO ? NT[b] : XB[b];
}

const char* in_label(Action a) { return pad_mode ? in_button_label(btns[a]) : in_key_label(keys[a]); }

const char* in_nav_label(int which) {
    if (!pad_mode) {
        static const char* K[] = { "\xE2\x86\x91\xE2\x86\x93", "\xE2\x86\x90\xE2\x86\x92", "Enter", "Esc", "Tab" };
        return K[which];
    }
    static char buf[5][24];
    switch (which) {
    case 0: return "\xE2\x86\x91\xE2\x86\x93";
    case 1: return "\xE2\x86\x90\xE2\x86\x92";
    case 2: snprintf(buf[2], sizeof(buf[2]), "%s", in_button_label(SDL_CONTROLLER_BUTTON_A)); return buf[2];
    case 3: snprintf(buf[3], sizeof(buf[3]), "%s", in_button_label(SDL_CONTROLLER_BUTTON_B)); return buf[3];
    default:
        snprintf(buf[4], sizeof(buf[4]), "%s %s", in_button_label(SDL_CONTROLLER_BUTTON_LEFTSHOULDER), in_button_label(SDL_CONTROLLER_BUTTON_RIGHTSHOULDER));
        return buf[4];
    }
}

void in_load_line(const char* k, const char* v) {
    for (int i = 0; i < A_N; i++) {
        if (!strncmp(k, "key.", 4) && !strcmp(k + 4, DEF[i].id)) { keys[i] = !strcmp(v, "-") ? 0 : SDL_GetKeyFromName(v); return; }
        if (!strncmp(k, "pad.", 4) && !strcmp(k + 4, DEF[i].id)) { btns[i] = atoi(v); return; }
    }
}

void in_save(FILE* f) {
    for (int i = 0; i < A_N; i++) {
        fprintf(f, "key.%s=%s\n", DEF[i].id, keys[i] ? SDL_GetKeyName(keys[i]) : "-");
        fprintf(f, "pad.%s=%d\n", DEF[i].id, btns[i]);
    }
}
