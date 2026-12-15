// Hardware H.264 decoding (see hwdec.h). Only generic FFmpeg calls here - the device type and
// its picture format are looked up by name - so this file builds against any FFmpeg: with
// averne's nvtegra fork on the Switch it finds NVDEC; with a stock FFmpeg it finds nothing
// and everything stays in software.
#include "hwdec.h"
#include "log.h"
#include <SDL.h>
#include <libavutil/hwcontext.h>
#include <libavutil/pixdesc.h>
#include <stdlib.h>
#include <string.h>
#include "hwdec_red.h"

#ifdef __SWITCH__
#define HWDEC_DEFAULT "nvtegra"
#else
#define HWDEC_DEFAULT NULL
#endif

static SDL_SpinLock lock;
static int tried;                          // 0 not yet, 1 tried
static AVBufferRef* dev;                   // the one device, shared by every decoder that uses it
static enum AVHWDeviceType dev_type = AV_HWDEVICE_TYPE_NONE;
static enum AVPixelFormat hw_fmt = AV_PIX_FMT_NONE;
static volatile int disabled;
static char name[32] = "software";
static int uv_swap;                       // the hardware copy came out with U and V the wrong way round (self_test)
static void self_test(void);
static SDL_mutex* eng_lock;
static SDL_SpinLock eng_lock_init;
void hwdec_lock(void) {
    if (!eng_lock) { SDL_AtomicLock(&eng_lock_init); if (!eng_lock) eng_lock = SDL_CreateMutex(); SDL_AtomicUnlock(&eng_lock_init); }
    if (eng_lock) SDL_LockMutex(eng_lock);
}
void hwdec_unlock(void) { if (eng_lock) SDL_UnlockMutex(eng_lock); }

static void try_open(void) {
    const char* want = getenv("SPELUNKR_HWDEC");
    if (!want || !*want) want = HWDEC_DEFAULT;
    if (want && !strcmp(want, "off")) want = NULL;
    if (!want) return;
    enum AVHWDeviceType t = av_hwdevice_find_type_by_name(want);
    if (t == AV_HWDEVICE_TYPE_NONE) { log_printf("video: no %s hardware decoder in this build - software decoding", want); return; }
    const AVCodec* c = avcodec_find_decoder(AV_CODEC_ID_H264);
    enum AVPixelFormat f = AV_PIX_FMT_NONE;
    for (int i = 0; c; i++) {
        const AVCodecHWConfig* hc = avcodec_get_hw_config(c, i);
        if (!hc) break;
        if ((hc->methods & AV_CODEC_HW_CONFIG_METHOD_HW_DEVICE_CTX) && hc->device_type == t) { f = hc->pix_fmt; break; }
    }
    if (f == AV_PIX_FMT_NONE) { log_printf("video: the H.264 decoder has no %s support - software decoding", want); return; }
    AVBufferRef* d = NULL;
    int rc = av_hwdevice_ctx_create(&d, t, NULL, NULL, 0);
    if (rc < 0) {
        char e[128]; av_strerror(rc, e, sizeof(e));
        log_printf("video: the %s hardware decoder didn't open (%s) - software decoding", want, e);
        return;
    }
    dev = d; dev_type = t; hw_fmt = f;
    snprintf(name, sizeof(name), "%s", want);
    log_printf("video: hardware decoding ready (%s, pictures as %s)", want, av_get_pix_fmt_name(f));
    self_test();
}

bool hwdec_available(void) {
    SDL_AtomicLock(&lock);
    if (!tried) { tried = 1; try_open(); }
    SDL_AtomicUnlock(&lock);
    return dev && !disabled;
}

const char* hwdec_name(void) { return dev && !disabled ? name : "software"; }

void hwdec_enable(void) {
    if (!disabled || !dev) return;
    disabled = 0;
    log_printf("video: hardware decoding back on");
}
void hwdec_disable(const char* why) {
    if (disabled) return;
    disabled = 1;
    log_printf("video: hardware decoding off (%s) - software from the next picture size change", why);
}

static enum AVPixelFormat get_fmt(AVCodecContext* c, const enum AVPixelFormat* fmts) {
    (void)c;
    if (!disabled)
        for (const enum AVPixelFormat* p = fmts; *p != AV_PIX_FMT_NONE; p++) if (*p == hw_fmt) return *p;
    for (const enum AVPixelFormat* p = fmts; *p != AV_PIX_FMT_NONE; p++) {       // software: the first plain format
        const AVPixFmtDescriptor* d = av_pix_fmt_desc_get(*p);
        if (d && !(d->flags & AV_PIX_FMT_FLAG_HWACCEL)) {
            static uint64_t said;                       // (each time, at most every 30 s: it means a decoder went software silently)
            if (!said || SDL_GetTicks64() - said > 30000) { said = SDL_GetTicks64(); log_printf("video: a decoder fell back to software (%s offered no %s pictures, %dx%d)", c->codec ? c->codec->name : "decoder", name, c->width, c->height); }
            return *p;
        }
    }
    return AV_PIX_FMT_NONE;
}

bool hwdec_attach(AVCodecContext* ctx) {
    if (!hwdec_available()) return false;
    hwdec_lock();
    ctx->hw_device_ctx = dev ? av_buffer_ref(dev) : NULL;
    hwdec_unlock();
    if (!ctx->hw_device_ctx) return false;
    ctx->get_format = get_fmt;
    return true;
}

bool hwdec_is_hw(const AVFrame* f) { return f && f->hw_frames_ctx && f->format == hw_fmt; }

#define AL 256                                    // the Switch's VIC wants 256-byte rows and planes
#define ALIGN_UP(x, a) (((x) + (a) - 1) / (a) * (a))
#define NWHO 2

// Pictures are copied out by the VIC engine as NV12 (the decoder's own layout: Y, then U and V
// interleaved) into 256-byte-aligned memory, then U and V are split on the CPU (a quarter of the
// picture's bytes; the Y plane isn't copied again). Switch 0d3f796 asked the VIC for YUV420P
// directly: every picture came out blue (its U and V landed the wrong way round).
// One per user (0 the main picture, 1 the corner). The corner can have two decoders running at
// once - the bridge carrying on big while the new corner tunes - so the pools are guarded and kept
// per size: Switch 0c189db rebuilt the one pool on every picture, from two threads at once
// (570x320 and 640x480 taking turns, each throwing the other's pool away mid-use), and the corner
// showed torn green and pink pictures.
typedef struct { SDL_SpinLock lk; AVBufferPool* pool[2]; size_t size[2]; int next; int fails; int logged[4][2]; int nlogged; } Who;
static Who who_[NWHO];

static AVFrame* aligned_nv12(Who* w_, int w, int h) {
    int ly = ALIGN_UP(w, AL), luv = ALIGN_UP(w + (w & 1), AL);
    size_t sy = ALIGN_UP((size_t)ly * h, AL), suv = (size_t)luv * ((h + 1) / 2);
    size_t need = sy + suv + AL;
    AVFrame* o = av_frame_alloc();
    if (!o) return NULL;
    SDL_AtomicLock(&w_->lk);
    int k = w_->pool[0] && w_->size[0] == need ? 0 : w_->pool[1] && w_->size[1] == need ? 1 : -1;
    if (k < 0) {
        k = w_->next; w_->next ^= 1;
        av_buffer_pool_uninit(&w_->pool[k]);      // (frames still out keep their buffers alive)
        w_->pool[k] = av_buffer_pool_init(need, NULL);
        w_->size[k] = need;
    }
    o->buf[0] = w_->pool[k] ? av_buffer_pool_get(w_->pool[k]) : NULL;
    SDL_AtomicUnlock(&w_->lk);
    if (!o->buf[0]) { av_frame_free(&o); return NULL; }
    uint8_t* base = (uint8_t*)ALIGN_UP((uintptr_t)o->buf[0]->data, AL);
    o->format = AV_PIX_FMT_NV12; o->width = w; o->height = h;
    o->data[0] = base;      o->linesize[0] = ly;
    o->data[1] = base + sy; o->linesize[1] = luv;
    return o;
}

// NV12 -> YUV420P: the Y plane is shared (a reference), U and V are split out.
static AVFrame* split_uv(const AVFrame* nv) {
    AVFrame* o = av_frame_alloc();
    if (!o) return NULL;
    int w2 = (nv->width + 1) / 2, h2 = (nv->height + 1) / 2, lc = ALIGN_UP(w2, 64);
    o->format = AV_PIX_FMT_YUV420P; o->width = nv->width; o->height = nv->height;
    o->buf[0] = av_buffer_ref(nv->buf[0]);
    o->buf[1] = av_buffer_alloc((size_t)lc * h2 * 2 + 64);
    if (!o->buf[0] || !o->buf[1]) { av_frame_free(&o); return NULL; }
    o->data[0] = nv->data[0]; o->linesize[0] = nv->linesize[0];
    o->data[1] = o->buf[1]->data; o->linesize[1] = lc;
    o->data[2] = o->data[1] + (size_t)lc * h2; o->linesize[2] = lc;
    for (int y = 0; y < h2; y++) {
        const uint8_t* s = nv->data[1] + (size_t)y * nv->linesize[1];
        uint8_t* u = o->data[1] + (size_t)y * lc; uint8_t* v = o->data[2] + (size_t)y * lc;
        for (int x = 0; x < w2; x++) { u[x] = s[2 * x]; v[x] = s[2 * x + 1]; }
    }
    if (uv_swap) { uint8_t* t = o->data[1]; o->data[1] = o->data[2]; o->data[2] = t; }
    return o;
}

AVFrame* hwdec_download(const AVFrame* f, int who) {
    Who* w_ = &who_[who < 0 || who >= NWHO ? 0 : who];
    AVFrame* nv = aligned_nv12(w_, f->width, f->height);
    hwdec_lock();
    uint64_t t0 = SDL_GetTicks64();
    int rc = nv ? av_hwframe_transfer_data(nv, f, 0) : AVERROR(ENOMEM);
    uint64_t took = SDL_GetTicks64() - t0;
    hwdec_unlock();
    if (took > 1000) log_printf("video: copying a %dx%d picture out of the hardware took %.1f s%s", f->width, f->height, took / 1000.0, who ? " (pip)" : "");
    AVFrame* o = NULL;
    if (rc >= 0) o = split_uv(nv);
    else {                                         // its own way (the CPU copy): the player converts
        char e[128]; av_strerror(rc, e, sizeof(e));
        if (!w_->fails) log_printf("video: the %s copy failed (%s)%s", name, e, who ? " (picture-in-picture)" : "");
        av_frame_free(&nv);
        nv = av_frame_alloc();
        hwdec_lock();
        rc = nv ? av_hwframe_transfer_data(nv, f, 0) : AVERROR(ENOMEM);
        hwdec_unlock();
        if (rc >= 0) { o = nv; nv = NULL; }
    }
    av_frame_free(&nv);
    if (!o) {
        if (++w_->fails >= 5 && who == 0) hwdec_disable("pictures couldn't be copied out");
        return NULL;
    }
    w_->fails = 0;
    av_frame_copy_props(o, f);
    bool seen = false;                                  // (once per size: is the colour right?)
    SDL_AtomicLock(&w_->lk);
    for (int i = 0; i < w_->nlogged && i < 4; i++) if (w_->logged[i][0] == o->width && w_->logged[i][1] == o->height) seen = true;
    if (!seen) { int i = w_->nlogged++ % 4; w_->logged[i][0] = o->width; w_->logged[i][1] = o->height; }
    SDL_AtomicUnlock(&w_->lk);
    if (!seen && o->format == AV_PIX_FMT_YUV420P) {
        unsigned long su = 0, sv = 0, sy = 0; int n = 0;
        for (int y = 0; y < o->height / 2; y += 8) for (int x = 0; x < o->width / 2; x += 8) {
            su += o->data[1][y * o->linesize[1] + x]; sv += o->data[2][y * o->linesize[2] + x];
            sy += o->data[0][2 * y * o->linesize[0] + 2 * x]; n++;
        }
        if (n) log_printf("video: %s picture %dx%d out%s: average Y %lu, U %lu, V %lu", name, o->width, o->height, who ? " (pip)" : "", sy / n, su / n, sv / n);
    }
    return o;
}

// Decodes RED_H264 through the hardware and looks at the colour: red is U ~90, V ~240. If U and V
// come out swapped (Switch 0d3f796: every picture blue), they're swapped back from then on; if the
// colour is something else entirely, hardware decoding is turned off rather than show it wrong.
static void self_test(void) {
    const AVCodec* c = avcodec_find_decoder(AV_CODEC_ID_H264);
    AVCodecContext* x = c ? avcodec_alloc_context3(c) : NULL;
    AVPacket* pk = av_packet_alloc(); AVFrame* fr = av_frame_alloc();
    const char* verdict = "couldn't run";
    if (x && pk && fr) {
        x->hw_device_ctx = av_buffer_ref(dev); x->get_format = get_fmt; x->thread_count = 1;
        if (avcodec_open2(x, c, NULL) >= 0) {
            pk->data = (uint8_t*)av_malloc(sizeof(RED_H264) + AV_INPUT_BUFFER_PADDING_SIZE);
            if (pk->data) {
                memcpy(pk->data, RED_H264, sizeof(RED_H264)); memset(pk->data + sizeof(RED_H264), 0, AV_INPUT_BUFFER_PADDING_SIZE);
                pk->size = sizeof(RED_H264);
                avcodec_send_packet(x, pk);
                av_free(pk->data); pk->data = NULL; pk->size = 0;
            }
            avcodec_send_packet(x, NULL);
            if (avcodec_receive_frame(x, fr) == 0) {
                if (!hwdec_is_hw(fr)) verdict = "the frame came back in software";
                else {
                    AVFrame* o = hwdec_download(fr, 0);
                    if (!o) verdict = "the frame couldn't be copied out";
                    else if (o->format != AV_PIX_FMT_YUV420P) verdict = "copied out in another format (not checked)";
                    else {
                        int cy = o->height / 4, cx = o->width / 4;
                        int Y = o->data[0][2 * cy * o->linesize[0] + 2 * cx], U = o->data[1][cy * o->linesize[1] + cx], V = o->data[2][cy * o->linesize[2] + cx];
                        log_printf("video: hardware self-test: red came out as Y %d U %d V %d", Y, U, V);
                        if (U < 140 && V > 190) verdict = "colours right";
                        else if (U > 190 && V < 140) { uv_swap = !uv_swap; verdict = "U and V swapped - corrected"; }
                        else { verdict = "colours wrong - hardware decoding off"; disabled = 1; }
                    }
                    av_frame_free(&o);
                }
            } else verdict = "no frame came back";
        }
    }
    log_printf("video: hardware self-test: %s", verdict);
    av_frame_free(&fr); av_packet_free(&pk); avcodec_free_context(&x);
}

// After a sleep: a new device for every decoder opened from now on. Switch 2abbe51: decoders
// opened after a wake on the device from before it worked - until one was closed, and then the
// engine hung 20 s on every call (both pictures), then for good. Decoders still open keep the
// old device until they're closed (FFmpeg counts its users).
void hwdec_reset_device(void) {
    if (!dev) return;
    AVBufferRef* d = NULL;
    int rc = av_hwdevice_ctx_create(&d, dev_type, NULL, NULL, 0);
    if (rc < 0) { log_printf("video: couldn't reopen the hardware decoder after the sleep - keeping the old one"); return; }
    hwdec_lock();
    AVBufferRef* old = dev; dev = d;
    for (int i = 0; i < NWHO; i++) {             // (the copy-out buffers: fresh too)
        SDL_AtomicLock(&who_[i].lk);
        for (int k = 0; k < 2; k++) { av_buffer_pool_uninit(&who_[i].pool[k]); who_[i].size[k] = 0; }
        SDL_AtomicUnlock(&who_[i].lk);
    }
    hwdec_unlock();
    av_buffer_unref(&old);
    log_printf("video: hardware decoder reopened after the sleep");
}

void hwdec_quit(void) {
    for (int i = 0; i < NWHO; i++) for (int k = 0; k < 2; k++) { av_buffer_pool_uninit(&who_[i].pool[k]); who_[i].size[k] = 0; }
    // (a decoder stuck in the engine may hold the lock: don't wait on it at exit)
    bool got = false;
    for (int i = 0; i < 100 && eng_lock && !(got = SDL_TryLockMutex(eng_lock) == 0); i++) SDL_Delay(10);
    if (got || !eng_lock) { av_buffer_unref(&dev); if (got) SDL_UnlockMutex(eng_lock); }
    else log_printf("video: the hardware decoder is still busy at exit - leaving it to the system");
}
