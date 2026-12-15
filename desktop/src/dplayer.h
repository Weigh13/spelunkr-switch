// SPELUNKR desktop player: runs the shared tuner (3ds/source/core/tuner.c) and
// plays what it produces. Video is decoded with FFmpeg's libavcodec, sound goes
// out through SDL audio, and the sound card is the master clock (same rule as
// the 3DS player: stream time maps 1:1 to schedule time).
#pragma once
#include <SDL.h>
#include <stdbool.h>
#include <stdint.h>
#include "tuner.h"

typedef enum { DP_IDLE, DP_CONNECTING, DP_BUFFERING, DP_PLAYING, DP_ERROR } DpState;

typedef struct {
    TunerProgram p;          // as the tuner sent it (titles, type, channel, cards, schedule times)
    uint32_t     seq;        // bumps on every new program (UI animations)
} DpProgram;

typedef struct {
    const char* glue_js;     // contents of glue.js
    const char* data_base;   // "https://data.spelunkr.tv/"
    const char* fallback;    // "https://spelunkr.tv/broadcast/"
    const char* cache_dir;   // immutable schedule files (or NULL)
    const char* ca_path;     // PEM bundle, or NULL for the system's
} DpConfig;

bool dp_init(const DpConfig* cfg);         // after SDL_Init(AUDIO)
void dp_quit(void);
void dp_tune(const char* channel_id);       // returns at once: the old tune winds down in the background
void dp_stop(void);
void dp_decoder_refresh(void);              // back from sleep: a fresh video decoder at the next tune
void dp_update(SDL_Renderer* r);            // main thread, once per frame: events + newest picture

DpState     dp_state(void);
const char* dp_message(void);               // status / error text ("" when none)
const char* dp_notice(void);                // a short notice for the viewer, or NULL
const char* dp_channel(void);               // channel being played ("" = none)

SDL_Texture* dp_frame(int* w, int* h, float* aspect);
void dp_want_mono(bool on);                // keep a black-and-white copy of the picture too (period looks)
SDL_Texture* dp_frame_mono(void);
void dp_want_rgb(bool on);                 // dp_frame gives an RGB copy (for drivers that swap red/blue drawing YUV off-screen)          // that copy (NULL if none yet)   // NULL until a picture is up
bool        dp_has_video(void);             // a picture is showing for the current program
const DpProgram* dp_program(void);          // what's playing at the clock, or NULL
uint32_t    dp_clock_ms(void);              // stream clock (ms)
double      dp_sched_now_ms(void);          // spelunkr schedule time at the playback position (0 = unknown)
double      dp_live_lag_ms(void);           // how far behind live the picture is (+ = behind)
uint32_t    dp_buffered_ms(void);
bool        dp_sync_live(void);             // jump back to live in the buffer (false = re-tune needed)
uint32_t    dp_tune_elapsed_ms(void);       // since the current tune began

void  dp_set_volume(float gain);            // 0..4 (1 = as decoded)
float dp_volume(void);
void  dp_set_auto_volume(bool on);         // evens out loud and quiet tapes
float dp_auto_gain(void);
double dp_auto_level(void);
void  dp_log_status(const char* why);        // one line for the log: state, queues, decoder           // the sound level auto volume is working from (0 = off)
int   dp_video_height(void);              // the tape on now: its picture height (0 = not known yet / no picture)
bool  dp_hw_decoding(void);               // the main picture is decoded by the video engine (Switch NVDEC)
bool  dp_sound_dead(void);                // the sound device stopped (pictures go on, silently)                  // what auto volume applies now (1 = nothing)
uint64_t dp_last_dry(void);          // when the stream last ran dry (ticks; 0 never)
void  dp_set_muted(bool m);
bool  dp_muted(void);
void  dp_set_paused(bool p);
bool  dp_paused(void);
void  dp_set_av_offset(int ms);             // + shows video earlier
int   dp_av_offset(void);

typedef struct {
    double   kbs;                           // download speed (KB/s)
    int      w, h;                          // tape picture size
    float    decoded_fps, shown_fps;
    uint32_t late_frames;
    const char* decoder;                    // "software" / hardware name
} DpStats;
void dp_stats(DpStats* out);

// Waiting room while a channel tunes (core muzak): style -1 = no music, else MUZAK_JAZZ /
// MUZAK_CHIPTUNE / MUZAK_ELEVATOR; stat = soft TV static (also during short rebuffers).
void dp_set_waiting(int style, bool stat);
// A one-shot sound (22050 Hz mono, kept by the caller) over the programme: voice 0 = dial
// sounds (a new one cuts the old off), 1 = clicks. gain 1 = as is (times the volume).
void dp_play_sfx(const int16_t* pcm, int n, int voice, float gain);
