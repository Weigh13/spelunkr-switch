// Picture-in-picture: a second channel, picture only, in a small window over the main one.
// It runs its own copy of the shared tuner and its own H.264 decoder (single-threaded,
// deblocking off: a fraction of the main picture's cost), and keeps to live by the schedule
// clock instead of a sound card. Tapes bigger than PIP_MAX_* show a card instead of a picture.
#pragma once
#include <SDL.h>
#include <stdbool.h>
#include "dplayer.h"

void pip_init(const DpConfig* cfg);
void pip_quit(void);
void pip_tune(const char* channel_id);   // "" or NULL stops it
const char* pip_channel(void);           // "" when off
// Main thread, once a frame: uploads the newest due picture. Returns it (or NULL), with the
// picture's display aspect. *state: 0 tuning, 1 playing, 2 no picture (too big / failed).
SDL_Texture* pip_update(SDL_Renderer* r, float* aspect, int* state);
const char* pip_title(void);
// Stop decoding for a while (the picture stays, still); tuning carries on so it comes back at once.
void pip_set_paused(bool on);
bool pip_paused(void);             // what's on in the PiP ("" until known)
// The corner is in a station break now (no picture): *card is the card's text ("" = none).
bool pip_in_break(const char** card);
// A swap: the corner's session becomes the big picture until the main player has the channel
// (false: nothing showing to carry over). End it once the main picture plays, or on any tune.
bool pip_bridge_begin(void);
void pip_bridge_end(void);
const char* pip_bridge_channel(void);        // "" when there's no bridge
SDL_Texture* pip_bridge_update(SDL_Renderer* r, float* aspect);   // once a frame; NULL = nothing to show
void pip_wake(void);                          // back from sleep: the corner starts over (fresh tune, fresh decoder)
