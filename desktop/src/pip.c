// Picture-in-picture (see pip.h).
#include "pip.h"
#include "spelunkr.h"
#include "engine.h"
#include "http.h"
#include "tuner.h"
#include "mine.h"
#include "log.h"
#include "platform.h"
#include "hwdec.h"
#include <libavcodec/avcodec.h>
#include <libswscale/swscale.h>
#include <libavutil/imgutils.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <time.h>

double guide_now_ms(void);

#ifdef __SWITCH__
#define PIP_MAX_W 1024                        // (software: bigger tapes are too much for one core;
#define PIP_MAX_H 600                         //  with NVDEC the corner takes up to 1080p too)
#else
#define PIP_MAX_W 2048
#define PIP_MAX_H 1200
#endif
#define PIP_AHEAD_MS 10000.0                  // compressed video kept ahead of the clock
#define PIP_SLOTS 4
#define PIP_PROGS 4

static char* s_glue;
static char s_data[200], s_fallback[200], s_cache[300], s_ca[300];

typedef struct Au { struct Au* next; char type; double t; uint32_t len; uint8_t data[]; } Au;
typedef struct { uint16_t w, h, dw, dh; double fps, first, show, until; } Seg;

typedef struct PSess {
    volatile int quit, done, dec_done;
    char chan[64];
    SDL_Thread* th, *dth;
    SDL_mutex* m;
    Au* head, *tail;
    uint64_t qbytes;
    double q_last;
    Spelunkr* spk;
    volatile double srv_off;
    double sched0;
    volatile int have_sched0;
    volatile int state;                       // 0 tuning, 1 playing, 2 no picture
    char title[120];
    AVFrame* slot[PIP_SLOTS]; double slot_t[PIP_SLOTS]; float slot_aspect[PIP_SLOTS];
    int nslot;
    volatile double lag;                      // the corner plays this far behind live (ms): a slow download catches up this way
    uint32_t st_dec, st_shown, st_late;       // for the log, every 10 s
    double head_ms;                           // how far ahead of live this tune started (ms)
    int lag_noted;
    int still_shown;                          // the first pre-roll picture went up as a still
    // Programs as the tuner starts them (ahead of the clock): the one on now says whether the
    // corner is in a station break (no picture - the card is drawn instead) and what's on.
    TunerProgram prog[PIP_PROGS]; int nprog;
    char lastmsg[160];                        // the tuner's last message (why a tune failed)
    volatile int stale;                       // way behind live (the console slept) or the decoder stalled: start it again
    struct PSess* next;
} PSess;

// The corner's hardware decoder stalled twice: tapes software can carry (up to PIP_MAX_W x PIP_MAX_H -
// the corner asks archive.org for an 854x480 copy anyway) decode in software for a while. The next
// tape that needs the hardware tries it again; 30 s without a stall there and it's back for all.
static volatile int hw_soft;
// Corner decoders are kept and handed to the next channel instead of closed. Switch 0055191,
// 2abbe51 and 5d9f5d9: after a sleep, closing a corner decoder (one opened since the wake) while
// the main one ran hung the video engine 20 s on every call; channel changes before a sleep
// never did. The main picture keeps one decoder for every tape already - the corner now does too.
// (Two kept: the bridge and the new corner can run at once.)
static SDL_SpinLock spare_lk;
static AVCodecContext* spare[2]; static bool spare_hw[2];
static AVCodecContext* ctx_take(bool hw) {
    AVCodecContext* c = NULL;
    SDL_AtomicLock(&spare_lk);
    for (int i = 0; i < 2 && !c; i++) if (spare[i] && spare_hw[i] == hw) { c = spare[i]; spare[i] = NULL; }
    SDL_AtomicUnlock(&spare_lk);
    return c;
}
static void ctx_give(AVCodecContext** pc, bool hw) {
    AVCodecContext* c = *pc; *pc = NULL;
    if (!c) return;
    if (hw) hwdec_lock();
    avcodec_flush_buffers(c);
    SDL_AtomicLock(&spare_lk);
    int i = !spare[0] ? 0 : !spare[1] ? 1 : -1;
    if (i >= 0) { spare[i] = c; spare_hw[i] = hw; c = NULL; }
    SDL_AtomicUnlock(&spare_lk);
    if (c) avcodec_free_context(&c);              // (a third at once: rare)
    if (hw) hwdec_unlock();
}
static void spares_free(void) {                   // after a sleep: the kept ones are from before it
    hwdec_lock();
    SDL_AtomicLock(&spare_lk);
    for (int i = 0; i < 2; i++) if (spare[i]) avcodec_free_context(&spare[i]);
    SDL_AtomicUnlock(&spare_lk);
    hwdec_unlock();
}
static int hw_stalls;
static volatile int paused;                   // (Switch: a big main picture needs every core)
static PSess* cur;                            // the one showing
static PSess* gone;                           // stopped ones, finishing in the background
static SDL_Texture* tex;
static int tex_w, tex_h;
static float shown_aspect = 4.0f / 3;
static uint64_t last_shown_at;
static char now_title[120];                   // what's on in the corner right now (main thread)
static bool now_break; static char now_card[260];
// The bridge: on a swap, the corner's session carries on (picture only) as the big picture until
// the main player has tuned the same channel, so the swap shows the show at once.
static PSess* bridge;
static SDL_Texture* btex; static int btex_w, btex_h; static float b_aspect = 4.0f / 3;
static uint64_t bridge_shown_at, bridge_since;

// How far ahead of live a corner tune should start: it takes 5-8 s to get its first picture
// (Switch 324ee85), so a fixed 3 s head start always landed 2-9 s behind live. Each tune's
// head start plus how late its first pictures were is what it should have been: the average of
// the last few is the next one's head start.
static double head_hist[5]; static int head_n;
static double head_start(void) {
    if (!head_n) return 6000;
    double sum = 0; int n = head_n < 5 ? head_n : 5;
    for (int i = 0; i < n; i++) sum += head_hist[i];
    double h = sum / n;
    return h < 3000 ? 3000 : h > 12000 ? 12000 : h;
}
static void head_note(double ms) { memmove(head_hist + 1, head_hist, 4 * sizeof(double)); head_hist[0] = ms; head_n++; }

static int64_t unix_ms(void) {
    struct timespec ts;
    timespec_get(&ts, TIME_UTC);
    return (int64_t)ts.tv_sec * 1000 + ts.tv_nsec / 1000000;
}
static double clock_ms(PSess* s) { return (double)unix_ms() + s->srv_off - s->sched0 - s->lag; }   // stream time showing now
static void sleep_cb(int ms) { SDL_Delay((Uint32)ms); }

static void push(PSess* s, char type, double t, const void* d, uint32_t len) {
    Au* a = malloc(sizeof(Au) + len);
    if (!a) return;
    a->next = NULL; a->type = type; a->t = t; a->len = len;
    if (len) memcpy(a->data, d, len);
    SDL_LockMutex(s->m);
    if (s->tail) s->tail->next = a; else s->head = a;
    s->tail = a; s->qbytes += len;
    if (type == 'U') s->q_last = t;
    SDL_UnlockMutex(s->m);
}

// ---- the tuner's sink (tuner thread)
static void k_program(void* u, const TunerProgram* p) {
    PSess* s = u;
    if (s->spk) s->srv_off = spk_now_ms(s->spk) - (double)unix_ms();
    SDL_LockMutex(s->m);
    if (!s->have_sched0) { s->sched0 = p->info.start_ms + p->info.offset * 1000.0 - p->pts_ms; s->have_sched0 = 1; }
    if (!s->title[0]) snprintf(s->title, sizeof(s->title), "%s", p->info.title);
    if (s->nprog == PIP_PROGS) { memmove(s->prog, s->prog + 1, (PIP_PROGS - 1) * sizeof(TunerProgram)); s->nprog--; }
    s->prog[s->nprog++] = *p;
    SDL_UnlockMutex(s->m);
}
static void k_video_start(void* u, uint16_t w, uint16_t h, uint16_t dw, uint16_t dh, double fps, double first, double show, double until) {
    Seg g = { w, h, dw ? dw : w, dh ? dh : h, fps > 0 ? fps : 29.97, first, show, until };
    push(u, 'S', first, &g, sizeof(g));
}
static void k_video_au(void* u, double dts, const uint8_t* au, uint32_t len) { push(u, 'U', dts, au, len); }
static void k_audio(void* u, double pts, const int16_t* pcm, uint32_t frames) { (void)u; (void)pts; (void)pcm; (void)frames; }   // (picture only)
static void k_message(void* u, const char* text) {
    if (!text || !text[0]) return;
    if (strstr(text, "too big")) log_printf("pip: this tape is too big for the corner - no picture");   // (the core's words are the 3DS's)
    else log_printf("pip: %s", text);
    snprintf(((PSess*)u)->lastmsg, sizeof(((PSess*)u)->lastmsg), "%s", text);
}
static int  k_stop(void* u) { return ((PSess*)u)->quit; }
static void k_wait_room(void* u) {
    PSess* s = u;
    for (;;) {
        if (s->quit) return;
        SDL_LockMutex(s->m);
        bool full = s->qbytes > 24u << 20 || (s->have_sched0 && s->q_last > clock_ms(s) + PIP_AHEAD_MS);
        SDL_UnlockMutex(s->m);
        if (!full) return;
        SDL_Delay(30);
    }
}
static void k_reset_video(void* u) { push(u, 'R', 0, NULL, 0); }
static int  k_video_wanted(void* u) { (void)u; return 1; }

static int tuner_thread(void* arg) {
    PSess* s = arg;
    SDL_SetThreadPriority(SDL_THREAD_PRIORITY_LOW);           // (the main picture and its sound come first)
    const char* ca = s_ca[0] ? s_ca : NULL;
    Http* h = http_new(ca);
    // Two more connections for the tape: one archive.org connection carries 300-500 KB/s, less than
    // many 640x480 tapes need (Switch 0d3f796: the corner ran at 0.4-0.9x realtime, so its pictures
    // all arrived late and were thrown away). The main picture already reads over three.
    Http* h2 = http_new(ca), *h3 = http_new(ca);
    if (h2) http_set_cancel(h2, &s->quit);
    if (h3) http_set_cancel(h3, &s->quit);
    Engine* js = engine_create("", s_glue);
    if (js && !engine_failed(js)) { char* mj = mine_json(guide_now_ms()); free(engine_call(js, "setMine", "s", mj)); free(mj); }
    Spelunkr* spk = NULL;
    if (h) http_set_cancel(h, &s->quit);
    if (js) engine_set_interrupt(js, &s->quit);
    if (h && js && !engine_failed(js)) spk = spk_new(h, js, s_data, s_fallback, s_cache[0] ? s_cache : NULL, unix_ms);
    log_printf("pip: start %s", s->chan);
    if (!spk) { s->state = 2; goto done; }
    s->spk = spk;
    while (spk_load_lineup(spk, 10 * 60 * 1000.0)) {
        if (s->quit) goto done;
        for (int i = 0; i < 30 && !s->quit; i++) SDL_Delay(100);
    }
    TunerConfig tc;
    memset(&tc, 0, sizeof(tc));
    tc.max_width = PIP_MAX_W; tc.max_height = PIP_MAX_H;
    if (hwdec_available()) { tc.max_width = 1920; tc.max_height = 1088; }   // (NVDEC decodes it)
    tc.http2 = h2; tc.http3 = h2 ? h3 : NULL;
#ifdef __SWITCH__
    tc.soft_width = 854; tc.soft_height = 480;   // a corner picture: archive.org's smaller copy, when there is one
#endif
    {   // tests: SPELUNKR_TEST_PIP_SOFT=WxH
        const char* e = getenv("SPELUNKR_TEST_PIP_SOFT"); unsigned w, h;
        if (e && sscanf(e, "%ux%u", &w, &h) == 2) { tc.soft_width = (uint16_t)w; tc.soft_height = (uint16_t)h; }
    }
    tc.now_ms = unix_ms;
    s->head_ms = head_start();
    tc.head_start_ms = s->head_ms; tc.head_start_cached_ms = s->head_ms * 0.7;
    tc.sleep_ms = sleep_cb;
    TunerSink sink = { s, k_program, k_video_start, k_video_au, k_audio, k_message, k_stop, k_wait_room,
                       NULL, k_reset_video, NULL, NULL, k_video_wanted };
    // A failed tune is tried again: after the console sleeps its Wi-Fi takes a while to come
    // back, and the corner gave up at the first "couldn't resolve host" and stayed dead (Switch
    // 322cc50: three corner channels in a row finished in a second, the big picture came back).
    for (int tries = 1; !s->quit; tries++) {
        if (!tuner_run(spk, h, &tc, s->chan, 0, &sink) || s->quit) break;
        if (strstr(s->lastmsg, "not in the timetable")) { s->state = 2; break; }
        int wait = tries <= 3 ? 5 : 15;
        log_printf("pip: %s didn't tune (%s) - trying again in %d s", s->chan, s->lastmsg[0] ? s->lastmsg : "no reason given", wait);
        SDL_LockMutex(s->m);                                  // (a fresh start: the next run's timeline begins at 0 again)
        for (Au* a = s->head; a;) { Au* nx = a->next; free(a); a = nx; }
        s->head = s->tail = NULL; s->qbytes = 0; s->q_last = 0;
        s->have_sched0 = 0; s->nprog = 0; s->lag = 0; s->lag_noted = 0;
        SDL_UnlockMutex(s->m);
        push(s, 'R', 0, NULL, 0);
        s->state = 0;
        for (int i = 0; i < wait * 10 && !s->quit; i++) SDL_Delay(100);
    }
done:
    SDL_LockMutex(s->m); s->spk = NULL; SDL_UnlockMutex(s->m);
    spk_free(spk);
    engine_destroy(js);
    http_free(h); if (h2) http_free(h2); if (h3) http_free(h3);
    log_printf("pip: %s finished", s->chan);
    s->done = 1;
    return 0;
}

// ---- the decoder (its own thread): decodes just ahead of the clock, keeps a few pictures
static bool has_picture(const uint8_t* b, uint32_t n) {
    for (uint32_t i = 0; i + 3 < n; i++)
        if (b[i] == 0 && b[i + 1] == 0 && b[i + 2] == 1) { int t = b[i + 3] & 0x1F; if (t == 1 || t == 5) return true; }
    return false;
}

static int dec_thread(void* arg) {
    PSess* s = arg;
    SDL_SetThreadPriority(SDL_THREAD_PRIORITY_LOW);
#ifdef __SWITCH__
    plat_thread_core(2, "pip-decoder");          // its own core, shared only with the sound (which comes first)
#endif
    bool need_key = false, hw = false, hw_broken = false;
    int hw_fails = 0;
    uint64_t hw_trial_at = 0;                  // trying the hardware again (hw_soft) since then
    uint64_t st_at = SDL_GetTicks64();
    const AVCodec* codec = avcodec_find_decoder(AV_CODEC_ID_H264);
    AVCodecContext* ctx = NULL;
    AVPacket* pkt = av_packet_alloc();
    AVFrame* fr = av_frame_alloc();
    Seg seg; bool have_seg = false;
    double tq[64]; int tq_n = 0;
    int64_t n = 0;
    while (!s->quit) {
        SDL_LockMutex(s->m);
        Au* a = s->head;
        bool due = a && (a->type != 'U' || !s->have_sched0 || a->t <= clock_ms(s) + 400 ||
                         (!s->still_shown && s->nslot == 0));   // (the first picture straight away, for the still)
        bool room = s->nslot < PIP_SLOTS;
        if (a && due && room) { s->head = a->next; if (!s->head) s->tail = NULL; s->qbytes -= a->len; }
        else a = NULL;
        SDL_UnlockMutex(s->m);
        if (!a) { SDL_Delay(8); continue; }
        if (paused && s != bridge && a->type == 'U') { need_key = true; free(a); continue; }   // paused: drop it undecoded
        if (need_key && a->type == 'U') {                     // back from a pause: wait for a keyframe
            bool idr = false;
            for (uint32_t i = 0; i + 3 < a->len; i++) if (a->data[i] == 0 && a->data[i + 1] == 0 && a->data[i + 2] == 1 && (a->data[i + 3] & 0x1F) == 5) { idr = true; break; }
            if (!idr) { free(a); continue; }
            need_key = false; tq_n = 0;
            if (ctx) { if (hw) hwdec_lock(); avcodec_flush_buffers(ctx); if (hw) hwdec_unlock(); }
        }
        bool locked = hw;                                     // (every video-engine call under the one lock)
        if (locked) hwdec_lock();
        if (a->type == 'S') {
            memcpy(&seg, a->data, sizeof(seg)); have_seg = true; n = 0; tq_n = 0;
            bool big = seg.w > PIP_MAX_W || seg.h > PIP_MAX_H;
            bool want_hw = !hw_broken && (!hw_soft || big) && hwdec_available();
            if (ctx && hw != want_hw) ctx_give(&ctx, hw);           // (hardware <-> software for this tape)
            if (!ctx && (ctx = ctx_take(want_hw))) {
                hw = want_hw;
                if (hw && !locked) { hwdec_lock(); locked = true; }
                log_printf("pip: decoding %ux%u in %s (the decoder kept from the last channel)", seg.w, seg.h, hw ? hwdec_name() : "software");
            } else if (!ctx && codec) {
                ctx = avcodec_alloc_context3(codec);
                hw = want_hw && hwdec_attach(ctx);                  // NVDEC, sharing the main picture's device
                if (hw && !locked) { hwdec_lock(); locked = true; }
                if (hw && hw_soft) { hw_trial_at = SDL_GetTicks64(); log_printf("pip: %ux%u is too big for software - trying the hardware decoder again", seg.w, seg.h); }
                ctx->thread_count = 1;
                ctx->skip_loop_filter = AVDISCARD_ALL;               // (a small window: deblocking isn't visible)
                if (avcodec_open2(ctx, codec, NULL) < 0) avcodec_free_context(&ctx);
                log_printf("pip: decoding %ux%u in %s", seg.w, seg.h, ctx ? (hw ? hwdec_name() : "software") : "nothing (the decoder didn't open)");
            } else if (ctx) avcodec_flush_buffers(ctx);
        } else if (a->type == 'R') {
            if (ctx) avcodec_flush_buffers(ctx);
            tq_n = 0;
        } else if (ctx && have_seg && s->have_sched0 && a->t < clock_ms(s) - 30000) {
            // Half a minute and more behind live: the console slept (its clock jumped) or the
            // download stalled. Switch 0c189db woke from an 11-minute sleep and the corner decoded
            // the whole 11 minutes as fast as it could download them, throwing every picture away
            // (2877 in 10 s, the Wi-Fi full for a minute) - the main picture starved meanwhile.
            // Nothing decoded: the session starts over at live instead.
            s->st_late++;
            if (!s->stale) { s->stale = 1; log_printf("pip: %s is %.0f s behind live - starting it again at live", s->chan, (clock_ms(s) - a->t) / 1000); }
        } else if (ctx && have_seg) {
            if (has_picture(a->data, a->len)) {
                if (tq_n == 64) { memmove(tq, tq + 1, 63 * sizeof(double)); tq_n--; }
                int i = tq_n++;
                while (i > 0 && tq[i - 1] > a->t) { tq[i] = tq[i - 1]; i--; }
                tq[i] = a->t;
            }
            pkt->data = a->data; pkt->size = (int)a->len;
            uint64_t t0 = SDL_GetTicks64();
            int src = avcodec_send_packet(ctx, pkt);
            uint64_t took = SDL_GetTicks64() - t0;
            if (took > 2000 && hw) {
                // The hardware decoder hung on one picture (Switch 0c189db, after a sleep: about
                // 20 s a picture, and the main picture couldn't open its decoder meanwhile).
                hw_trial_at = 0;
                log_printf("pip: the hardware decoder took %.1f s on one picture - starting the corner again%s", took / 1000.0,
                           ++hw_stalls >= 2 && !hw_soft ? "; it stalled before - software for tapes up to 1024x600 until one needs the hardware" : "");
                if (hw_stalls >= 2) hw_soft = 1;
                if (took >= 10000) hwdec_disable("the video engine hung for 10 s and more (the corner)");   // (the engine itself, not this tape)
                s->stale = 1;
            }
            if (src >= 0 && !s->stale) {
                while (avcodec_receive_frame(ctx, fr) == 0) {
                    double t = seg.first + n * 1000.0 / seg.fps;
                    if (tq_n) { t = tq[0]; memmove(tq, tq + 1, (size_t)(tq_n - 1) * sizeof(double)); tq_n--; }
                    n++;
                    s->st_dec++;
                    double now = s->have_sched0 ? clock_ms(s) : t;
                    if (t < seg.show) {                                   // pre-roll (from the keyframe before the start)
                        // The first one shows at once as a still, so the corner isn't snow while a
                        // slow server sends the seconds up to the start (Switch 324ee85: a 1080p tape
                        // at 0.4x realtime showed nothing for 10 s and more).
                        bool still = false;
                        SDL_LockMutex(s->m);
                        if (s->state == 0 && s->nslot == 0 && !s->still_shown) { s->still_shown = 1; still = true; }
                        SDL_UnlockMutex(s->m);
                        if (!still) { av_frame_unref(fr); continue; }
                        AVFrame* c0 = hwdec_is_hw(fr) ? hwdec_download(fr, 1) : NULL;
                        if (!c0) { c0 = av_frame_alloc(); if (!hwdec_is_hw(fr)) av_frame_move_ref(c0, fr); else { av_frame_free(&c0); av_frame_unref(fr); continue; } }
                        av_frame_unref(fr);
                        SDL_LockMutex(s->m);
                        s->slot[s->nslot] = c0; s->slot_t[s->nslot] = -1e18;   // (due now)
                        s->slot_aspect[s->nslot] = seg.dh ? (float)seg.dw / seg.dh : 4.0f / 3;
                        s->nslot++;
                        SDL_UnlockMutex(s->m);
                        continue;
                    }
                    if (t < now - 300) {
                        // Late. Nothing waiting to show: the download (or the decoder) fell behind -
                        // let the corner run that much behind live instead of throwing every picture
                        // away (up to 20 s; it never catches up past that, so then it skips).
                        SDL_LockMutex(s->m);
                        double behind = now - t + 500;
                        bool absorb = s->nslot == 0 && s->lag + behind <= 20000;
                        if (absorb) {
                            s->lag += behind;
                            log_printf("pip: running %.1f s behind live (pictures arriving late)", s->lag / 1000);
                            if (!s->lag_noted) { s->lag_noted = 1; head_note(s->head_ms + s->lag); }
                        }
                        SDL_UnlockMutex(s->m);
                        if (!absorb) { s->st_late++; av_frame_unref(fr); continue; }
                    }
                    if (!s->lag_noted && t >= seg.show) {                 // on time (or early): the head start was enough
                        s->lag_noted = 1;
                        double early = t > now ? t - now : 0;
                        head_note(s->head_ms - early);
                    }
                    AVFrame* c = NULL;
                    if (hwdec_is_hw(fr)) {                                // NVDEC: copy it out (the VIC does)
                        c = hwdec_download(fr, 1);
                        av_frame_unref(fr);
                        if (!c) { if (++hw_fails >= 5 && !hw_broken) { hw_broken = true; log_printf("pip: hardware pictures couldn't be copied out - software from the next tape"); } continue; }
                        hw_fails = 0;
                    }
                    SDL_LockMutex(s->m);
                    if (s->nslot < PIP_SLOTS) {
                        if (!c) { c = av_frame_alloc(); av_frame_move_ref(c, fr); }
                        s->slot[s->nslot] = c; s->slot_t[s->nslot] = t;
                        s->slot_aspect[s->nslot] = seg.dh ? (float)seg.dw / seg.dh : 4.0f / 3;
                        s->nslot++;
                        if (s->state == 0) s->state = 1;
                    } else { av_frame_unref(fr); av_frame_free(&c); }
                    SDL_UnlockMutex(s->m);
                }
            }
        }
        if (locked) hwdec_unlock();
        free(a);
        if (hw_trial_at && SDL_GetTicks64() - hw_trial_at > 30000) {     // 30 s on the hardware without a stall
            hw_trial_at = 0;
            if (hw_soft) { hw_soft = 0; hw_stalls = 0; log_printf("pip: the hardware decoder is fine again - every tape uses it"); }
        }
        if (SDL_GetTicks64() - st_at >= 10000) {                    // (for the log: is it keeping up?)
            double ahead = 0;
            SDL_LockMutex(s->m);
            if (s->have_sched0 && s->q_last > 0) ahead = (s->q_last - clock_ms(s)) / 1000;
            uint32_t sh = s->st_shown; s->st_shown = 0;
            SDL_UnlockMutex(s->m);
            log_printf("pip: last 10 s - decoded %u, shown %u, late %u; %.1f s behind live, %.1f s downloaded ahead (%s)",
                       s->st_dec, sh, s->st_late, s->lag / 1000, ahead, hw ? hwdec_name() : "software");
            s->st_dec = s->st_late = 0;
            st_at = SDL_GetTicks64();
        }
    }
    ctx_give(&ctx, hw);                               // (kept for the next channel - see ctx_take)
    av_packet_free(&pkt);
    av_frame_free(&fr);
    s->dec_done = 1;
    return 0;
}

static void sess_free(PSess* s) {
    SDL_WaitThread(s->th, NULL);
    SDL_WaitThread(s->dth, NULL);
    for (Au* a = s->head; a;) { Au* nx = a->next; free(a); a = nx; }
    for (int i = 0; i < s->nslot; i++) av_frame_free(&s->slot[i]);
    SDL_DestroyMutex(s->m);
    free(s);
}

void pip_init(const DpConfig* c) {
    free(s_glue);
    s_glue = c->glue_js ? strdup(c->glue_js) : strdup("");
    snprintf(s_data, sizeof(s_data), "%s", c->data_base ? c->data_base : "");
    snprintf(s_fallback, sizeof(s_fallback), "%s", c->fallback ? c->fallback : "");
    snprintf(s_cache, sizeof(s_cache), "%s", c->cache_dir ? c->cache_dir : "");
    snprintf(s_ca, sizeof(s_ca), "%s", c->ca_path ? c->ca_path : "");
}

void pip_tune(const char* id) {
    if (!id) id = "";
    if (cur && !strcmp(cur->chan, id) && !cur->stale) return;
    if (cur) { cur->quit = 1; cur->next = gone; gone = cur; cur = NULL; }
    if (!id[0]) { log_printf("pip: off"); return; }
    PSess* s = calloc(1, sizeof(PSess));
    if (!s) return;
    snprintf(s->chan, sizeof(s->chan), "%s", id);
    s->m = SDL_CreateMutex();
    s->th = SDL_CreateThread(tuner_thread, "pip-tuner", s);
    s->dth = SDL_CreateThread(dec_thread, "pip-decoder", s);
    cur = s;
    last_shown_at = 0;
}

void pip_set_paused(bool on) {
    if (on != (paused != 0)) log_printf("pip: %s", on ? "paused (a big picture on the main screen)" : "playing again");
    paused = on;
}
bool pip_paused(void) { return paused != 0; }
const char* pip_channel(void) { return cur ? cur->chan : ""; }
const char* pip_title(void) { return cur ? now_title : ""; }

static void reap(bool all) {
    (void)all;
    PSess** pp = &gone;
    while (*pp) {
        PSess* s = *pp;
        // (a stopped session ends quickly: its HTTP calls and script are interrupted)
        // Only once both its threads are done: a decoder stuck in the video engine kept the whole app
        // waiting here (Switch 2abbe51 locked up after the corner's decoder hung).
        if (s->done && s->dec_done) {
            *pp = s->next;
            sess_free(s);
        } else pp = &s->next;
    }
}

// The newest due picture of session s into *t (made or resized as needed). True if one went up.
static bool upload(PSess* s, SDL_Renderer* r, SDL_Texture** t, int* tw, int* th, float* asp_io) {
    AVFrame* pick = NULL; float asp = *asp_io;
    SDL_LockMutex(s->m);
    double now = s->have_sched0 ? clock_ms(s) : 0;
    int k = -1;
    for (int i = 0; i < s->nslot; i++) if (s->slot_t[i] <= now) k = i;      // the newest one due
    if (k >= 0) {
        pick = s->slot[k]; asp = s->slot_aspect[k];
        for (int i = 0; i < k; i++) av_frame_free(&s->slot[i]);
        int rest = s->nslot - k - 1;
        memmove(s->slot, s->slot + k + 1, (size_t)rest * sizeof(AVFrame*));
        memmove(s->slot_t, s->slot_t + k + 1, (size_t)rest * sizeof(double));
        memmove(s->slot_aspect, s->slot_aspect + k + 1, (size_t)rest * sizeof(float));
        s->nslot = rest;
    } else if (s->nslot && !s->still_shown) {      // landed ahead of live: its first picture as a still meanwhile
        pick = av_frame_clone(s->slot[0]); asp = s->slot_aspect[0];
        s->still_shown = 1;
    }
    if (pick) s->st_shown++;
    SDL_UnlockMutex(s->m);
    if (!pick) return false;
    if (!*t || *tw != pick->width || *th != pick->height) {
        if (*t) SDL_DestroyTexture(*t);
        *t = SDL_CreateTexture(r, SDL_PIXELFORMAT_IYUV, SDL_TEXTUREACCESS_STREAMING, pick->width, pick->height);
        *tw = pick->width; *th = pick->height;
    }
    if (*t) {
        if (pick->format == AV_PIX_FMT_YUV420P || pick->format == AV_PIX_FMT_YUVJ420P)
            SDL_UpdateYUVTexture(*t, NULL, pick->data[0], pick->linesize[0], pick->data[1], pick->linesize[1], pick->data[2], pick->linesize[2]);
        else {                                                    // (10-bit or 4:2:2 tapes: convert)
            static struct SwsContext* sws; static AVFrame* tmp;
            sws = sws_getCachedContext(sws, pick->width, pick->height, pick->format, pick->width, pick->height, AV_PIX_FMT_YUV420P, SWS_POINT, NULL, NULL, NULL);
            if (!tmp || tmp->width != pick->width || tmp->height != pick->height) {
                av_frame_free(&tmp); tmp = av_frame_alloc();
                tmp->width = pick->width; tmp->height = pick->height; tmp->format = AV_PIX_FMT_YUV420P;
                av_frame_get_buffer(tmp, 32);
            }
            if (sws && tmp) {
                sws_scale(sws, (const uint8_t* const*)pick->data, pick->linesize, 0, pick->height, tmp->data, tmp->linesize);
                SDL_UpdateYUVTexture(*t, NULL, tmp->data[0], tmp->linesize[0], tmp->data[1], tmp->linesize[1], tmp->data[2], tmp->linesize[2]);
            }
        }
    }
    av_frame_free(&pick);
    *asp_io = asp;
    return true;
}

// What's on in session s now (main thread): the title, and the station-break card if it's a break.
static void now_info(PSess* s) {
    SDL_LockMutex(s->m);
    double now = s->have_sched0 ? clock_ms(s) : 0;
    const TunerProgram* p = NULL;
    for (int i = 0; i < s->nprog; i++) if (s->prog[i].pts_ms <= now + 1) p = &s->prog[i];
    if (!p && s->nprog) p = &s->prog[0];
    now_break = false; now_card[0] = 0;
    if (p) {
        snprintf(now_title, sizeof(now_title), "%s", p->info.title);
        now_break = strcmp(p->info.type, "video") && strcmp(p->info.type, "ad");
        if (now_break) {
            double in_break = p->info.offset * 1000.0 + (now - p->pts_ms);
            for (int i = 0; i < p->info.ncards; i++)
                if (in_break >= p->info.cards[i].start && in_break < p->info.cards[i].end) snprintf(now_card, sizeof(now_card), "%s", p->info.cards[i].text);
        }
    } else snprintf(now_title, sizeof(now_title), "%s", s->title);
    SDL_UnlockMutex(s->m);
}

// Starts the corner's channel over (a fresh tune and a fresh decoder).
static void restart(void) {
    if (!cur) return;
    char ch[64]; snprintf(ch, sizeof(ch), "%s", cur->chan);
    cur->stale = 1;
    pip_tune(ch);
}
void pip_wake(void) {
    spares_free();
    if (bridge) pip_bridge_end();
    if (cur) { log_printf("pip: back from sleep - starting %s again", cur->chan); restart(); }
}

SDL_Texture* pip_update(SDL_Renderer* r, float* aspect, int* state) {
    if (gone) reap(false);
    if (cur && cur->stale) restart();
    if (bridge && bridge->stale) pip_bridge_end();
    if (!cur) { now_title[0] = 0; now_break = false; if (state) *state = 2; return NULL; }
    PSess* s = cur;
    if (upload(s, r, &tex, &tex_w, &tex_h, &shown_aspect)) last_shown_at = SDL_GetTicks64();
    now_info(s);
    int st = s->state;
    if (aspect) *aspect = shown_aspect;
    bool fresh = last_shown_at && (paused || SDL_GetTicks64() - last_shown_at < 5000 || (st == 0 && s->still_shown));   // (the still stays up while it tunes)
    if (state) *state = fresh ? 1 : st == 2 ? 2 : 0;
    return fresh ? tex : NULL;
}

bool pip_in_break(const char** card) {
    if (card) *card = now_card;
    return cur && now_break;
}

// ---- the bridge
bool pip_bridge_begin(void) {
    pip_bridge_end();
    if (!cur || !last_shown_at || SDL_GetTicks64() - last_shown_at > 1500 || now_break) return false;
    bridge = cur; cur = NULL;
    // its last picture carries straight on as the big one
    SDL_Texture* t = btex; btex = tex; tex = t;
    int w = btex_w, h = btex_h; btex_w = tex_w; btex_h = tex_h; tex_w = w; tex_h = h;
    b_aspect = shown_aspect;
    bridge_shown_at = last_shown_at; last_shown_at = 0;
    bridge_since = SDL_GetTicks64();
    log_printf("pip: %s goes big at once (the main picture tunes it meanwhile)", bridge->chan);
    return true;
}
void pip_bridge_end(void) {
    if (!bridge) return;
    log_printf("pip: the main picture has %s now (after %.1f s)", bridge->chan, (SDL_GetTicks64() - bridge_since) / 1000.0);
    bridge->quit = 1; bridge->next = gone; gone = bridge; bridge = NULL;
}
const char* pip_bridge_channel(void) { return bridge ? bridge->chan : ""; }
SDL_Texture* pip_bridge_update(SDL_Renderer* r, float* aspect) {
    if (!bridge) return NULL;
    if (upload(bridge, r, &btex, &btex_w, &btex_h, &b_aspect)) bridge_shown_at = SDL_GetTicks64();
    if (aspect) *aspect = b_aspect;
    return btex && bridge_shown_at && SDL_GetTicks64() - bridge_shown_at < 3000 ? btex : NULL;
}

void pip_quit(void) {
    pip_bridge_end();
    if (cur) { cur->quit = 1; cur->next = gone; gone = cur; cur = NULL; }
    for (int i = 0; i < 200 && gone; i++) { reap(true); if (gone) SDL_Delay(10); }   // (up to 2 s)
    for (PSess* s = gone; s;) {                       // still stuck (in the video engine): let them be, don't hang the exit
        PSess* nx = s->next;
        log_printf("pip: %s's decoder is still busy at exit - leaving it", s->chan);
        SDL_DetachThread(s->th); SDL_DetachThread(s->dth);
        s = nx;
    }
    gone = NULL;
    if (tex) { SDL_DestroyTexture(tex); tex = NULL; }
    if (btex) { SDL_DestroyTexture(btex); btex = NULL; }
}
