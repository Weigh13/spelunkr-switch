#pragma once
// Platform hooks. Only the Switch needs any so far (platform_switch.c).
#ifdef __SWITCH__
void plat_init(void);
#include <stdbool.h>
#include <stddef.h>
// The system keyboard (swkbd): true if the user entered something.
bool plat_text_input(const char* guide, const char* initial, char* out, size_t n);
// Handheld (the console's own small screen) rather than docked on a TV.
bool plat_handheld(void);
// Battery: percent left (0..100), or -1 with no battery; *charging set when plugged in.
int plat_battery(bool* charging);
// After an update: ask the Homebrew Menu to start this .nro again when the app exits.
bool plat_relaunch(const char* nro_path);
// After an update: put tmp in place of dst when the app exits (the running .nro is in use until then).
void plat_replace_on_exit(const char* tmp, const char* dst);
// How far the last exit got, from its trace file; empty when unknown.
void plat_last_exit(char* out, size_t n);
// The last run's crash (where it happened, in function names), then cleared. Empty if none.
void plat_last_crash(char* out, size_t n);
// Moves the calling thread onto CPU core `core` (0 = where the app and every new thread start;
// 1 and 2 are otherwise idle). False if the console doesn't let the app use it. `who` is for the log.
bool plat_thread_core(int core, const char* who);
// Sound output of our own (audout), on a high-priority thread with a core of its own: calls cb
// (same shape as SDL's audio callback) for each buffer of `frames` stereo 16-bit frames at `rate`.
// If the console's sound service stops answering it closes and reopens it by itself.
// *lat_ms: how long before a buffer filled now is heard. False = not started (use SDL's).
bool plat_audio_start(void (*cb)(void* u, unsigned char* buf, int len), int rate, int frames, double* lat_ms);
void plat_audio_stop(void);
void plat_audio_test_stall(int ms);        // tests: the sound thread sleeps this long once
#else
#include <SDL.h>
#include <stdbool.h>
static inline void plat_init(void) {}
static inline bool plat_handheld(void) { return false; }
static inline bool plat_thread_core(int core, const char* who) { (void)core; (void)who; return false; }
static inline bool plat_audio_start(void (*cb)(void*, unsigned char*, int), int rate, int frames, double* lat_ms) { (void)cb; (void)rate; (void)frames; (void)lat_ms; return false; }
static inline void plat_audio_stop(void) {}
static inline void plat_audio_test_stall(int ms) { (void)ms; }
static inline int plat_battery(bool* charging) {          // (laptops)
    int pct = -1;
    SDL_PowerState ps = SDL_GetPowerInfo(NULL, &pct);
    if (charging) *charging = ps == SDL_POWERSTATE_CHARGING || ps == SDL_POWERSTATE_CHARGED;
    return ps == SDL_POWERSTATE_ON_BATTERY || ps == SDL_POWERSTATE_CHARGING || ps == SDL_POWERSTATE_CHARGED ? pct : -1;
}
#endif
