#pragma once
// Hardware H.264 decoding, where FFmpeg has a backend for this machine.
// Switch: NVDEC through averne's "nvtegra" FFmpeg backend (the one SwitchWave uses) - the
// console's video engine decodes, the CPU cores stay free for sound, the picture-in-picture
// and the UI. Elsewhere (or if it fails): FFmpeg's software decoder, as before.
// PC: off unless SPELUNKR_HWDEC names an FFmpeg device type (vaapi, d3d11va, videotoolbox...).
#include <stdbool.h>
#include <libavcodec/avcodec.h>

// True if the hardware decoder opened (tried once, on first use).
bool hwdec_available(void);
// Before avcodec_open2: hand the decoder the hardware device. False = software.
bool hwdec_attach(AVCodecContext* ctx);
// A decoded frame that lives in the video engine's memory.
bool hwdec_is_hw(const AVFrame* f);
// Copies a hardware frame out as 8-bit 4:2:0 (YUV420P) for the textures; NULL on failure.
// who: 0 the main picture, 1 the picture-in-picture (each keeps its own buffers).
AVFrame* hwdec_download(const AVFrame* f, int who);
// Its name for the log ("nvtegra"), or "software".
const char* hwdec_name(void);
// Too many failures: stop using it (the next decoder opens in software).
void hwdec_disable(const char* why);
// Every call into the video engine goes through this one lock (decode, copy out, open, close,
// flush, letting go of a picture): Switch 5d9f5d9 showed the main picture's decoder stalling
// 6-20 s each time the corner's decoder started or stopped, until it stuck for good ("sound
// only" on every channel). Recursive; a no-op cost when nothing else holds it.
void hwdec_lock(void);
void hwdec_unlock(void);
// After a sleep: a new hardware device for decoders opened from now on.
void hwdec_reset_device(void);
// Back on after hwdec_disable (a fresh start after a sleep).
void hwdec_enable(void);
// At exit, after every decoder is closed: lets the video engine go.
void hwdec_quit(void);
