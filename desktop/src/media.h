// Small media helpers for the photo scenes, using the FFmpeg already in the app:
// PNG / JPEG images, and short looping H.264 clips (raw Annex-B, baseline, no B-frames).
#pragma once
#include <SDL.h>
#include <stdbool.h>

SDL_Surface* media_load_image(const char* path);           // RGBA32, or NULL

typedef struct MediaLoop MediaLoop;
MediaLoop* media_loop_open(const char* path, double fps);  // reads the whole file
// Shows the frame for time t (seconds, loops forever) in an IYUV texture made on first use.
SDL_Texture* media_loop_texture(MediaLoop* l, SDL_Renderer* r, double t);
void media_loop_close(MediaLoop* l);
