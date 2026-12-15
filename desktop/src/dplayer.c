// SPELUNKR desktop player.
//
// Threads:
//   - one tuner thread per tune (core/tuner.c): reads spelunkr's timetable and
//     archive.org, and pushes H.264 access units, 32 kHz stereo PCM and program
//     events into the queues below. A channel change never waits for it: the old
//     tune is told to stop and finishes in the background (its packets are dropped
//     by generation number), so slow downloads can't stall the screen.
//   - one decoder thread: libavcodec turns access units into pictures, timed by
//     the tuner's rule (frame n of a segment shows at first + n * 1000 / fps).
//   - SDL's audio thread: plays the PCM and keeps the master clock.
//   - the main thread (dp_update): delivers events and uploads the picture due now.

#include "dplayer.h"
#include "mine.h"
double guide_now_ms(void);
#include <sys/stat.h>
#include "spelunkr.h"
#include "engine.h"
#include "http.h"
#include "audio.h"
#include "log.h"
#include "hwdec.h"
#include "platform.h"

#include <libavcodec/avcodec.h>
#include <libavutil/imgutils.h>
#include <libswscale/swscale.h>
#include <math.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <time.h>

#define START_BUFFER_MS   1000      // first picture after this much sound is queued
#define REBUFFER_MS       4000      // after a stall, refill this much before resuming
#define MAX_WAIT_MS       12000     // ...but never wait longer than this with something to play
#define DIRECT_BUFFER_MS  30000     // the tuner may run this far ahead of playback
#define NFRAMES           8         // decoded pictures waiting for their time
#define VIDEO_EARLY_MS    8         // a picture takes about one refresh to reach the screen
#define AUDIO_SAMPLES     1024      // SDL device buffer (32 ms at 32 kHz)

// ---------------------------------------------------------------- packets

typedef struct Packet {
    struct Packet* next;
    int      type;       // 'S' video segment, 'U' access unit, 'R' reset decoder, 'A' PCM, 'P' program
    int      gen;        // which tune it belongs to
    double   pts;        // stream ms
    uint32_t len;
    uint8_t  data[];
} Packet;

typedef struct { Packet* head; Packet* tail; uint64_t bytes; } Queue;

typedef struct {
    uint16_t w, h, dw, dh;
    double fps, first, show, until;
} VSeg;

static SDL_mutex* qm;
static volatile uint64_t last_dry_at;   // when the stream last ran dry
static SDL_cond*  vcond;
static Queue vq, aq, eq;
static volatile int cur_gen;

static void q_push(Queue* q, Packet* p) {
    p->next = NULL;
    if (q->tail) q->tail->next = p; else q->head = p;
    q->tail = p;
    q->bytes += p->len;
}
static Packet* q_pop(Queue* q) {
    Packet* p = q->head;
    if (p) { q->head = p->next; if (!q->head) q->tail = NULL; q->bytes -= p->len; }
    return p;
}
static void q_clear(Queue* q) { Packet* p; while ((p = q_pop(q))) free(p); }

static void push(int gen, int type, double pts, const void* data, uint32_t len) {
    Packet* p = malloc(sizeof(Packet) + len + 1);
    if (!p) return;
    p->type = type; p->gen = gen; p->pts = pts; p->len = len;
    if (len) memcpy(p->data, data, len);
    p->data[len] = 0;
    SDL_LockMutex(qm);
    if (gen != cur_gen) { SDL_UnlockMutex(qm); free(p); return; }     // an old tune still winding down
    if (type == 'S' || type == 'U' || type == 'R') { q_push(&vq, p); SDL_CondSignal(vcond); }
    else if (type == 'A') q_push(&aq, p);
    else q_push(&eq, p);
    SDL_UnlockMutex(qm);
}

// ---------------------------------------------------------------- state

static DpConfig cfg;
static char* s_glue;
static char  s_data[200], s_fallback[200], s_cache[300], s_ca[300], s_idx[320];

static volatile DpState state = DP_IDLE;
static char message[200];
static char notice[200];
static uint64_t notice_until;
static char channel_id[64];

static DpProgram program;
static bool have_program;
static uint32_t program_seq;

static uint64_t tune_t0;                 // when the current tune began (ticks)
static bool     had_stall;
static uint64_t buffering_since;
static bool     first_play_done;
static volatile double srv_offset_ms;    // spelunkr time - local unix time
static double   sched0;                  // spelunkr schedule time at stream time 0 (this tune)
static bool     have_sched0;
static double   lock_waited_ms, lock_skipped_ms;   // how the first picture was lined up with live
static uint64_t ready_at;                // when the first picture was ready (before any wait for live)
static volatile double st_kbs;
// High-bitrate tapes on a slow link (Wi-Fi): a cushion. The connection's speed (kept across
// tunes) against the tape's bitrate (its first seconds of video): when the download can't stay
// well ahead, playback starts that much behind live, so the buffer has room before it runs dry.
static volatile double net_kbs;               // last download speeds seen, smoothed (KB/s)
static volatile int    vb_gen; static volatile double vb_bytes, vb_t0, vb_t1;   // this tune's video so far
static double cushion_ms;
static volatile int st_w, st_h;
static float vol_gain = 1.0f;
// Auto volume (3DS parity): loud tapes down, quiet ones up. The level is measured in the sound
// callback and the gain eases toward it over a second or two, so it never pumps between words.
static bool  auto_vol;
static float auto_g = 1.0f;
static double auto_lvl;
static uint32_t auto_lvl_n;               // level readings since the last tune
static bool  muted, paused;
static int   av_offset_ms;

static uint32_t tune_ms_hist[5], tune_ms_n;      // recent tune times: the tuner's first guess
static uint32_t tune_ms_hist_c[5], tune_ms_n_c;  // ...for tunes whose program was remembered

static int64_t unix_ms_local(void) {
    struct timespec ts;
    timespec_get(&ts, TIME_UTC);
    return (int64_t)ts.tv_sec * 1000 + ts.tv_nsec / 1000000;
}
static void sleep_ms_cb(int ms) { SDL_Delay((Uint32)ms); }

static void set_message_gen(int gen, const char* m) {
    SDL_LockMutex(qm);
    if (gen == cur_gen) snprintf(message, sizeof(message), "%s", m ? m : "");
    SDL_UnlockMutex(qm);
}

static uint32_t queued_audio_ms_locked(void) { return (uint32_t)(aq.bytes / 4 * 1000 / AUDIO_OUT_RATE); }
static uint32_t queued_audio_ms(void) {
    SDL_LockMutex(qm);
    uint32_t v = queued_audio_ms_locked();
    SDL_UnlockMutex(qm);
    return v;
}

// ---------------------------------------------------------------- tune sessions

typedef struct Session {
    int gen;
    volatile int quit;
    volatile int done;
    volatile int was_cached;
    char chan[64];
    SDL_Thread* th;
    Spelunkr* spk;
    struct Session* next;
} Session;

static Session* sessions;     // the current one first; older ones finishing in the background

static void s_program(void* u, const TunerProgram* p) {
    Session* s = u;
    if (s->spk) srv_offset_ms = spk_now_ms(s->spk) - (double)unix_ms_local();
    SDL_LockMutex(qm);
    if (s->gen == cur_gen && !have_sched0) {              // stream time 0 = this schedule time
        sched0 = p->info.start_ms + p->info.offset * 1000.0 - p->pts_ms;
        have_sched0 = true;
    }
    SDL_UnlockMutex(qm);
    push(s->gen, 'P', p->pts_ms, p, sizeof(*p));
}
static volatile int seg_h_now;               // the tape being played: its picture height (0 = none yet)
static void s_video_start(void* u, uint16_t w, uint16_t h, uint16_t dw, uint16_t dh, double fps,
                          double first, double show, double until) {
    Session* s = u;
    if (s->gen == cur_gen) seg_h_now = h;
    VSeg v = { w, h, dw ? dw : w, dh ? dh : h, fps > 0 ? fps : 29.97, first, show, until };
    push(s->gen, 'S', first, &v, sizeof(v));
}
static void s_video_au(void* u, double dts, const uint8_t* au, uint32_t len) {
    Session* s = u;
    if (vb_gen != s->gen) { vb_gen = s->gen; vb_bytes = 0; vb_t0 = vb_t1 = dts; }
    vb_bytes += len; if (dts > vb_t1) vb_t1 = dts;
    push(s->gen, 'U', dts, au, len);
}
static void s_audio(void* u, double pts, const int16_t* pcm, uint32_t frames) {
    Session* s = u;
    while (frames) {
        uint32_t n = frames < 4096 ? frames : 4096;
        push(s->gen, 'A', pts, pcm, n * 4);
        pcm += n * 2; frames -= n; pts += n * 1000.0 / AUDIO_OUT_RATE;
    }
}
static void s_message(void* u, const char* text) { Session* s = u; set_message_gen(s->gen, text); log_printf("tuner: %s", text); }
static int  s_stop(void* u) { Session* s = u; return s->quit; }
static void s_wait_room(void* u) {
    Session* s = u;
    while (!s->quit && queued_audio_ms() > DIRECT_BUFFER_MS) SDL_Delay(20);
}
static void s_stats(void* u, double kbs, uint16_t w, uint16_t h, int video_ok) {
    Session* s = u; (void)video_ok;
    if (s->gen != cur_gen) return;
    if (kbs > 0) st_kbs = kbs;
    // (a reading taken while the buffer was full is low - the tuner was mostly waiting - so the
    // estimate follows rises at once and falls only slowly)
    // (and a reading with plenty buffered says nothing: the tuner spent that window waiting for room)
    if (kbs > 50 && queued_audio_ms() < 15000) net_kbs = net_kbs <= 0 ? kbs : kbs > net_kbs ? net_kbs * 0.4 + kbs * 0.6 : net_kbs * 0.95 + kbs * 0.05;
    st_w = w; st_h = h;
}
static void s_reset_video(void* u) { Session* s = u; push(s->gen, 'R', 0, NULL, 0); }
static void s_notice(void* u, const char* text) {
    Session* s = u;
    SDL_LockMutex(qm);
    if (s->gen == cur_gen) { snprintf(notice, sizeof(notice), "%s", text); notice_until = SDL_GetTicks64() + 8000; }
    SDL_UnlockMutex(qm);
    log_printf("notice: %s", text);
}
static void s_slideshow(void* u) { (void)u; }
static int  s_video_wanted(void* u) { (void)u; return 1; }

static double avg_of(const uint32_t* h, uint32_t n) {
    if (!n) return 0;
    uint32_t k = n < 5 ? n : 5; double sum = 0;
    for (uint32_t i = 0; i < k; i++) sum += h[i];
    return sum / k;
}

// Median of the recent tune times: one slow tune (a Wi-Fi timeout took 45 s on the Switch)
// shouldn't make every later tune start far ahead and then sit waiting for live.
static double median_of(const uint32_t* h, uint32_t n) {
    uint32_t k = n < 5 ? n : 5, v[5];
    if (!k) return 0;
    memcpy(v, h, k * sizeof(uint32_t));
    for (uint32_t i = 1; i < k; i++) for (uint32_t j = i; j > 0 && v[j] < v[j - 1]; j--) { uint32_t t = v[j]; v[j] = v[j - 1]; v[j - 1] = t; }
    return k % 2 ? v[k / 2] : (v[k / 2 - 1] + v[k / 2]) / 2.0;
}

// ---------------------------------------------------------------- background writer
// Index-cache saves (core/idxcache.h) run here instead of on the tuner thread, so a
// multi-megabyte write never delays the first picture of a tune.

typedef struct Job { struct Job* next; void (*fn)(void*); void* arg; } Job;
static SDL_mutex* jm;
static SDL_cond*  jc;
static Job* jobs_head, *jobs_tail;
static int jobs_n;
static SDL_Thread* job_th;
static volatile int jobs_quit, write_cancel;

static int job_thread(void* unused) {
    (void)unused;
    for (;;) {
        SDL_LockMutex(jm);
        while (!jobs_head && !jobs_quit) SDL_CondWait(jc, jm);
        Job* j = jobs_head;
        if (j) { jobs_head = j->next; if (!jobs_head) jobs_tail = NULL; jobs_n--; }
        SDL_UnlockMutex(jm);
        if (!j) return 0;                          // quitting with nothing left
        j->fn(j->arg);                             // (cut short by write_cancel at exit)
        free(j);
    }
}

static int run_later(void (*fn)(void* arg), void* arg) {
    if (!jm || jobs_quit) return 0;
    Job* j = malloc(sizeof(Job));
    if (!j) return 0;
    j->fn = fn; j->arg = arg; j->next = NULL;
    SDL_LockMutex(jm);
    if (jobs_n >= 16) { SDL_UnlockMutex(jm); free(j); return 0; }   // a backlog: drop (the cache is optional)
    if (jobs_tail) jobs_tail->next = j; else jobs_head = j;
    jobs_tail = j; jobs_n++;
    SDL_CondSignal(jc);
    SDL_UnlockMutex(jm);
    return 1;
}

static void jobs_finish(void) {
    if (!job_th) return;
    write_cancel = 1;                              // a half-written index is discarded by idxcache
    SDL_LockMutex(jm);
    jobs_quit = 1;
    SDL_CondSignal(jc);
    SDL_UnlockMutex(jm);
    SDL_WaitThread(job_th, NULL);
    job_th = NULL;
}

static int tuner_thread(void* arg) {
    Session* s = arg;
    const char* ca = s_ca[0] ? s_ca : NULL;
    Http* h1 = http_new(ca), *h2 = http_new(ca), *h3 = http_new(ca);
    Engine* js = engine_create("", s_glue);
    if (js && !engine_failed(js)) { char* mj = mine_json(guide_now_ms()); free(engine_call(js, "setMine", "s", mj)); free(mj); }   // my channels
    Spelunkr* spk = NULL;
    if (h1) http_set_cancel(h1, &s->quit);
    if (h2) http_set_cancel(h2, &s->quit);
    if (h3) http_set_cancel(h3, &s->quit);
    if (js) engine_set_interrupt(js, &s->quit);
    if (h1 && js && !engine_failed(js))
        spk = spk_new(h1, js, s_data, s_fallback, s_cache[0] ? s_cache : NULL, unix_ms_local);
    log_printf("tuner: start %s (glue %s)", s->chan, js && !engine_failed(js) ? "ok" : (js ? engine_error(js) : "no engine"));
    if (!spk) { set_message_gen(s->gen, "Couldn't start the tuner."); state = DP_ERROR; goto done; }
    s->spk = spk;
    for (int attempt = 0; spk_load_lineup(spk, 10 * 60 * 1000.0); attempt++) {     // lineup: reused for 10 min
        if (s->quit) goto done;
        if (attempt == 0) log_printf("tuner: lineup unavailable (%s) - retrying", spk_error(spk));
        set_message_gen(s->gen, "Waiting for the network...");
        for (int i = 0; i < 20 && !s->quit; i++) SDL_Delay(100);
        if (attempt % 5 == 4) { http_reset(h1); http_reset(h2); http_reset(h3); }
    }
    set_message_gen(s->gen, "");
    SDL_LockMutex(qm);
    if (s->gen == cur_gen && state == DP_CONNECTING) state = DP_BUFFERING;
    SDL_UnlockMutex(qm);

    TunerConfig tc;
    memset(&tc, 0, sizeof(tc));
    tc.max_width = 4096;                 // a PC decodes anything archive.org has
    tc.max_height = 2304;
#ifdef __SWITCH__
    // Without the hardware decoder the Switch's cores struggle past 720 lines: still play those,
    // but first ask archive.org for a smaller copy of the same tape.
    if (!hwdec_available()) { tc.soft_width = 1280; tc.soft_height = 720; }
#endif
    {   // tests: SPELUNKR_TEST_SOFT=WxH (the smaller-copy search on a PC)
        const char* e = getenv("SPELUNKR_TEST_SOFT"); unsigned w, h;
        if (e && sscanf(e, "%ux%u", &w, &h) == 2) { tc.soft_width = (uint16_t)w; tc.soft_height = (uint16_t)h; }
    }
    tc.now_ms = unix_ms_local;
    {   // A first guess at the tune time, so the tuner starts about where live will be when
        // the picture is ready (real tunes here take 3-7 s, mostly archive.org round trips).
        // The player then locks to live exactly: it waits out any lead or skips any lag.
        // Aim a little short: arriving late costs a quick skip inside the buffer (the download
        // runs at 3-6x realtime), arriving early costs the whole lead as a frozen wait.
        double hs = tune_ms_n ? median_of(tune_ms_hist, tune_ms_n) * 0.75 : 4000;
        if (hs < 2000) hs = 2000;
        if (hs > 10000) hs = 10000;
        double hc = tune_ms_n_c ? median_of(tune_ms_hist_c, tune_ms_n_c) * 0.75 : hs * 0.7;
        if (hc < 1000) hc = 1000;
        if (hc > hs) hc = hs;
        tc.head_start_ms = hs;
        tc.head_start_cached_ms = hc > 1 ? hc : 1;
        tc.was_cached = &s->was_cached;
        log_printf("tuner: starting %.1f s ahead of live (%.1f s if remembered); playback locks to live", hs / 1000, hc / 1000);
    }
    tc.http2 = h2;
    tc.index_cache_dir = s_idx[0] ? s_idx : NULL;        // reopening a tape reads its index from disk (core/idxcache.h)
    if (job_th) { tc.run_later = run_later; tc.write_cancel = &write_cancel; }   // saves happen off the tuner thread
    tc.http3 = h3;
    tc.sleep_ms = sleep_ms_cb;
    tc.slideshow_ok = 0;
    TunerSink sink = { s, s_program, s_video_start, s_video_au, s_audio, s_message, s_stop, s_wait_room,
                       s_stats, s_reset_video, s_notice, s_slideshow, s_video_wanted };
    if (tuner_run(spk, h1, &tc, s->chan, 0, &sink) && !s->quit) {
        set_message_gen(s->gen, "Tuning failed. Press Enter to retry.");
        SDL_LockMutex(qm);
        if (s->gen == cur_gen) state = DP_ERROR;
        SDL_UnlockMutex(qm);
    }
done:
    SDL_LockMutex(qm);
    s->spk = NULL;
    SDL_UnlockMutex(qm);
    spk_free(spk);
    engine_destroy(js);
    http_free(h1); http_free(h2); http_free(h3);
    log_printf("tuner: %s finished", s->chan);
    s->done = 1;
    return 0;
}

static void reap_sessions(bool wait_all) {
    Session* gone = NULL;
    SDL_LockMutex(qm);                                  // (the audio thread reads the list too)
    Session** pp = &sessions;
    while (*pp) {
        Session* s = *pp;
        if (s->gen != cur_gen && (s->done || wait_all)) {
            s->quit = 1;
            *pp = s->next;
            s->next = gone; gone = s;
        } else pp = &s->next;
    }
    SDL_UnlockMutex(qm);
    while (gone) {                                      // finished (or told to stop): join outside the lock
        Session* s = gone; gone = s->next;
        SDL_WaitThread(s->th, NULL);
        free(s);
    }
}

// ---------------------------------------------------------------- audio (master clock)

static SDL_AudioDeviceID adev;
static int own_audio;                  // Switch: our own sound output (plat_audio_start), not SDL's
static uint32_t a_off;                 // bytes already played from aq.head
static double   cb_pts = -1;           // stream time of the first sample of the last buffer
static uint64_t cb_ticks;
static double   clock_last;            // last clock value handed out (monotonic per tune)
static double   lat_ms = 1000.0 * AUDIO_SAMPLES / AUDIO_OUT_RATE;

static void record_tune_time(void) {
    uint32_t ms = (uint32_t)((ready_at ? ready_at : SDL_GetTicks64()) - tune_t0);   // (the tuner's part, not our wait for live)
    Session* s = sessions;
    bool cached = s && s->gen == cur_gen && s->was_cached;
    uint32_t* h = cached ? tune_ms_hist_c : tune_ms_hist;
    uint32_t* n = cached ? &tune_ms_n_c : &tune_ms_n;
    memmove(h + 1, h, 4 * sizeof(uint32_t));
    h[0] = ms;
    (*n)++;
    log_printf("tune: playing after %.1f s%s, at live (%s %.1f s)", ms / 1000.0, cached ? " (remembered program)" : "",
               lock_skipped_ms > 0 ? "skipped" : "waited", (lock_skipped_ms > 0 ? lock_skipped_ms : lock_waited_ms) / 1000.0);
}

// Lines the first picture of a tune up with live, like the website: if the stream
// starts ahead of live, wait; if it's behind (the tune took longer than the tuner's
// guess), skip the sound (and so the pictures) that are already in the past.
// Called with the queue locked. Returns true when playback can start now.
static double live_now_ms(void) { return (double)unix_ms_local() + srv_offset_ms; }
static void drop_audio_locked(double ms) {
    while (ms > 0.5 && aq.head) {
        Packet* p = aq.head;
        if (p->gen != cur_gen) { free(q_pop(&aq)); a_off = 0; continue; }
        double avail = (p->len - a_off) / 4 * 1000.0 / AUDIO_OUT_RATE;
        if (avail <= ms) { ms -= avail; free(q_pop(&aq)); a_off = 0; }
        else { a_off += (uint32_t)(ms * AUDIO_OUT_RATE / 1000) * 4; ms = 0; }
    }
}
static bool lock_to_live(void) {
    Packet* h = aq.head;
    while (h && h->gen != cur_gen) h = h->next;
    if (!h || !have_sched0) return true;                 // nothing to line up with: just play
    double head = h->pts + (h == aq.head ? (a_off / 4) * 1000.0 / AUDIO_OUT_RATE : 0);
    if (cushion_ms < 0 && vb_gen == cur_gen && vb_t1 - vb_t0 >= 1500) {   // the tape's bitrate vs the connection: once per tune
        double tape_kbs = vb_bytes / 1024 / ((vb_t1 - vb_t0) / 1000) + 24;   // (+ the sound, roughly)
        double r = net_kbs > 0 ? net_kbs / tape_kbs : 99;
        cushion_ms = r < 1.3 ? 8000 : r < 1.7 ? 5000 : r < 2.3 ? 3000 : 0;   // (a frozen wait while it fills: kept short)
        if (cushion_ms > 0)
            log_printf("live: high-bitrate tape (%.0f KB/s, connection %.0f KB/s, %.1fx) - playing %.0f s behind live as a cushion",
                       tape_kbs, net_kbs, r, cushion_ms / 1000);
    }
    double cush = cushion_ms > 0 ? cushion_ms : 0;
    double lead = sched0 + head - (live_now_ms() - cush + lat_ms);   // + = ahead of live (the sample is heard one buffer from now)
    if (lead > 15) {                                     // wait for live to catch up
        if (!ready_at) { ready_at = SDL_GetTicks64(); lock_waited_ms = lead; }
        return false;
    }
    if (lead < -15) {
        double skip = -lead > 20000 ? 20000 : -lead;
        double q = (aq.bytes - a_off) / 4 * 1000.0 / AUDIO_OUT_RATE;
        if (q - skip < 400) {                           // not enough downloaded yet: keep buffering...
            // ...unless the buffer is full (the tuner is waiting for room, so it can't get any
            // further ahead): then play from here, behind live. (Switch de2172a: a 1080p tape
            // downloading at about 1.1x real time sat at "Tuning..." with 30 s of sound queued.)
            if (q < DIRECT_BUFFER_MS - 2000) return false;
            log_printf("live: %.1f s behind with the buffer full - playing from here (behind live)", -lead / 1000);
            return true;
        }
        drop_audio_locked(skip);
        lock_skipped_ms = skip;
    }
    return true;
}

// ---- waiting room (3DS parity): core/muzak.c's procedural music under soft TV static while a
// channel tunes; static only during a short rebuffer while watching. Fades in after 1.2 s so
// quick tunes stay silent, fades out as the channel's sound starts.
#include "muzak.h"
static int    mz_style = 0;                  // -1 off, else MUZAK_JAZZ ..
static bool   mz_static = true;
static float  mz_gain;
static uint64_t mz_want_since, mz_last_want;
static int16_t mzb[1100];
static int    mzn, mzi;
static double mzf;
static bool   mz_seeded;

void dp_set_waiting(int style, bool stat) {
    SDL_LockMutex(qm);
    if (!mz_seeded) { muzak_reset((unsigned)SDL_GetTicks()); muzak_set_level(0.5f); mz_seeded = true; }
    mz_style = style; mz_static = stat;
    if (style >= 0) muzak_set_style(style);
    muzak_set_static(stat ? 0.8f : 0.0f);             // (louder: Switch 956d365 - the static was too quiet)
    SDL_UnlockMutex(qm);
}

static int16_t mz_sample(void) {             // 22050 Hz mono -> the output rate (linear)
    if (mzi + 1 >= mzn) {
        int16_t last = mzn ? mzb[mzn - 1] : 0;
        mzb[0] = last;
        muzak_render(mzb + 1, 1024);
        mzn = 1025; mzi = 0;
    }
    int v = (int)(mzb[mzi] * (1 - mzf) + mzb[mzi + 1] * mzf);
    mzf += 22050.0 / AUDIO_OUT_RATE;
    while (mzf >= 1) { mzf -= 1; mzi++; }
    return (int16_t)v;
}

static void mix_waiting(int16_t* out, int frames) {   // (qm held)
    if (!mz_seeded) return;
    bool tuning = !paused && (state == DP_CONNECTING || state == DP_BUFFERING);
    bool music = tuning && !first_play_done;
    bool want = tuning && (music ? mz_style >= 0 : mz_static);
    uint64_t now = SDL_GetTicks64();
    if (want) { mz_last_want = now; if (!mz_want_since) mz_want_since = now; }
    else if (now - mz_last_want > 1500) mz_want_since = 0;
    float target = (mz_want_since && now - mz_want_since > 1200 && now - mz_last_want <= 1500) ? 1.0f : 0.0f;
    if (mz_gain <= 0 && target == 0) return;
    muzak_set_music(music && mz_style >= 0 ? 1.0f : 0.0f);
    // The music sits well under the programs (it was too loud) and drifts in and out; static is
    // nearer full level.
    float vol = muted ? 0.0f : vol_gain * (music && mz_style >= 0 ? 0.38f : 0.95f);
    const float up = 1.0f / (2.5f * AUDIO_OUT_RATE), down = 1.0f / (1.4f * AUDIO_OUT_RATE);
    for (int i = 0; i < frames; i++) {
        mz_gain += mz_gain < target ? up : -down;
        if (mz_gain < 0) mz_gain = 0;
        if (mz_gain > 1) mz_gain = 1;
        float g = mz_gain * mz_gain * (3 - 2 * mz_gain);             // (an S-curve: no sudden start or stop)
        int v = (int)(mz_sample() * g * vol);
        for (int c = 0; c < 2; c++) {
            int o = out[i * 2 + c] + v;
            out[i * 2 + c] = (int16_t)(o > 32767 ? 32767 : o < -32768 ? -32768 : o);
        }
    }
}

// One-shot sounds (sfx.c: channel flips, clicks), 22050 Hz mono, mixed over whatever is
// playing. Voice 0: dial sounds (a new one cuts the last off, like a real dial). Voice 1: clicks.
static struct { const int16_t* pcm; int n; double pos; float gain; } fx[2];

void dp_play_sfx(const int16_t* pcm, int n, int voice, float gain) {
    if (!qm || voice < 0 || voice > 1) return;
    SDL_LockMutex(qm);
    fx[voice].pcm = pcm; fx[voice].n = n; fx[voice].pos = 0; fx[voice].gain = gain;
    SDL_UnlockMutex(qm);
}

static void mix_fx(int16_t* out, int frames) {        // (qm held)
    // The dial clunk and static follow the TV's volume all the way down (Switch 12-11: with the
    // volume low, a channel change was much louder than the show - it used to stop at 60%).
    float vol = muted ? 0.0f : (vol_gain < 1.5f ? vol_gain : 1.5f);
    const double step = 22050.0 / AUDIO_OUT_RATE;
    for (int v = 0; v < 2; v++) {
        if (!fx[v].pcm) continue;
        for (int i = 0; i < frames; i++) {
            int k = (int)fx[v].pos;
            if (k + 1 >= fx[v].n) { fx[v].pcm = NULL; break; }
            float f = (float)(fx[v].pos - k);
            int s = (int)((fx[v].pcm[k] * (1 - f) + fx[v].pcm[k + 1] * f) * fx[v].gain * vol);
            for (int c = 0; c < 2; c++) {
                int o = out[i * 2 + c] + s;
                out[i * 2 + c] = (int16_t)(o > 32767 ? 32767 : o < -32768 ? -32768 : o);
            }
            fx[v].pos += step;
        }
    }
}

static volatile uint32_t cb_count;
static volatile int dec_lighten;            // the sound starved: decode lighter (audio_watchdog)
static SDL_AudioSpec audio_want;           // the sound device calling back (the watchdog in dp_update)
static uint64_t ready_wait_since;             // sound ready but playback not started (lock_to_live waiting)
static volatile int pumping;                // audio_cb run by dp_update for a dead sound device (see audio_watchdog)
static void audio_cb(void* u, Uint8* stream, int len) {
    (void)u;
    if (!pumping) cb_count++;
    int16_t* out = (int16_t*)stream;
    int frames = len / 4, w = 0;
    double first = -1;
    SDL_LockMutex(qm);
    if (state == DP_BUFFERING) {
        uint32_t q = queued_audio_ms_locked();
        uint32_t target = had_stall ? REBUFFER_MS : START_BUFFER_MS;
        uint64_t waited = buffering_since ? SDL_GetTicks64() - buffering_since : 0;
        bool ready = q >= target || (q > 500 && waited > MAX_WAIT_MS);
        if (ready && !first_play_done) {
            ready = lock_to_live();
            uint64_t tnow = SDL_GetTicks64();
            if (ready) ready_wait_since = 0;
            else if (!ready_wait_since) ready_wait_since = tnow;
            else if (tnow - ready_wait_since > 15000) {     // something keeps it waiting: play anyway, and say why
                Packet* hh = aq.head;
                double lead = hh && have_sched0 ? sched0 + hh->pts - live_now_ms() : 0;
                log_printf("player: sound ready but waiting 15 s for live (%.1f s %s, %u ms queued, cushion %.0f) - playing now",
                           fabs(lead) / 1000, lead >= 0 ? "ahead" : "behind", q, cushion_ms);
                ready = true; ready_wait_since = 0;
            }
        }
        if (ready) {
            state = DP_PLAYING;
            if (!first_play_done) { first_play_done = true; record_tune_time(); }
            else log_printf("player: resumed after %.1f s of buffering", waited / 1000.0);
        }
    }
    if (state != DP_PLAYING || paused) { memset(stream, 0, (size_t)len); mix_waiting((int16_t*)stream, len / 4); mix_fx((int16_t*)stream, len / 4); SDL_UnlockMutex(qm); return; }
    float g = muted ? 0.0f : vol_gain * (auto_vol ? auto_g : 1.0f);
    int gq = (int)(g * 256);
    double ss = 0; uint32_t sn = 0; float peak = 0;
    while (w < frames) {
        Packet* p = aq.head;
        if (!p) break;
        if (p->gen != cur_gen) { free(q_pop(&aq)); a_off = 0; continue; }
        uint32_t avail = (p->len - a_off) / 4;
        uint32_t take = avail < (uint32_t)(frames - w) ? avail : (uint32_t)(frames - w);
        if (first < 0) first = p->pts + (a_off / 4) * 1000.0 / AUDIO_OUT_RATE;
        const int16_t* src = (const int16_t*)(p->data + a_off);
        for (uint32_t k = 0; k < take * 2; k++) {
            ss += (double)src[k] * src[k];
            { int a = src[k] < 0 ? -src[k] : src[k]; if (a > peak) peak = (float)a; }
            int v = (src[k] * gq) >> 8;
            out[w * 2 + k] = (int16_t)(v > 32767 ? 32767 : v < -32768 ? -32768 : v);
        }
        w += take;
        sn += take * 2;
        a_off += take * 4;
        if (a_off >= p->len) { free(q_pop(&aq)); a_off = 0; }
    }
    if (w < frames) {
        memset(out + w * 2, 0, (size_t)(frames - w) * 4);
        if (w == 0) {                                   // ran dry: refill before going on
            state = DP_BUFFERING;
            had_stall = true;
            buffering_since = SDL_GetTicks64();
            last_dry_at = buffering_since;
            log_printf("player: buffering (stream ran dry at %.1f s)", clock_last / 1000);
        }
    }
    if (auto_vol && sn) {
        // Auto volume evens out loud and quiet *tapes*, not the loud and quiet moments in one: it
        // followed the sound within a second or two (level and gain both), so it pumped - quiet
        // lines came up, loud ones went down, and the volume seemed to wander (Switch 322cc50).
        // Now the level is a ~8 s average of the sound that isn't a pause or quiet background
        // (gated at a third of the level), the gain moves at most ~1.5 dB a second, and a peak
        // that would clip pulls it down at once.
        double rms = sqrt(ss / sn);
        if (rms > 150 && (auto_lvl <= 0 || rms > auto_lvl * 0.33)) {
            double k = auto_lvl_n < 150 ? 0.03 : 0.0026;   // (the first ~3 s of a tune: learn quickly)
            auto_lvl = auto_lvl > 0 ? auto_lvl * (1 - k) + rms * k : rms;
            auto_lvl_n++;
        }
        if (auto_lvl > 0) {
            float want = (float)(3200.0 / auto_lvl);
            want = want < 0.5f ? 0.5f : want > 2.5f ? 2.5f : want;
            float step = want - auto_g, most = auto_g * 0.004f;
            auto_g += step > most ? most : step < -most ? -most : step;
            if (peak > 0 && peak * vol_gain * auto_g > 32000.0f) {
                float cap = 32000.0f / (peak * (vol_gain > 0.01f ? vol_gain : 0.01f));
                if (cap < auto_g) auto_g = cap < 0.3f ? 0.3f : cap;
            }
        }
    }
    if (mz_gain > 0) mix_waiting(out, frames);
    mix_fx(out, frames);
    if (first >= 0) { cb_pts = first; cb_ticks = SDL_GetTicks64(); }
    SDL_UnlockMutex(qm);
}

static double clock_locked(void) {
    if (cb_pts < 0) return clock_last;
    if (state == DP_PLAYING && !paused) {
        double since = (double)(SDL_GetTicks64() - cb_ticks);
        if (since > 2 * lat_ms) since = 2 * lat_ms;     // the next buffer is late: hold, don't run ahead
        double c = cb_pts + since - lat_ms;
        if (c > clock_last) clock_last = c;
    }
    return clock_last;
}

uint32_t dp_clock_ms(void) {
    SDL_LockMutex(qm);
    double c = clock_locked();
    SDL_UnlockMutex(qm);
    return c > 0 ? (uint32_t)c : 0;
}

// ---------------------------------------------------------------- video decoder

typedef struct { AVFrame* f; double t; int gen; float aspect; } Slot;
static Slot ring[NFRAMES];
static int  ring_head, ring_n;
static SDL_Thread* dec_th;
static volatile int dec_quit;
static volatile uint64_t dec_busy_since;     // inside one decoder call since (ticks; 0 = not)
static volatile int dec_refresh;            // back from sleep: drop the decoder, a new one opens at the next segment
void dp_decoder_refresh(void) { dec_refresh = 1; }
static volatile float st_dec_fps, st_shown_fps;
static volatile uint32_t st_late;
static uint32_t dec_count, shown_count;
static uint64_t fps_t0;

static void ring_clear_locked(void) {
    while (ring_n) { av_frame_free(&ring[ring_head].f); ring_head = (ring_head + 1) % NFRAMES; ring_n--; }
}

typedef struct {
    AVCodecContext* ctx;
    const AVCodec* codec;
    struct SwsContext* sws;
    AVFrame* tmp;           // converted picture (when the tape isn't 8-bit 4:2:0)
    VSeg seg;
    bool have_seg;
    int64_t n;              // frames out of the decoder in this segment
    int gen;
    // Frame timing, as the 3DS player does: every picture fed in leaves its
    // timestamp (decode order) here, sorted; each frame that comes out (display
    // order) takes the earliest. Variable frame-rate tapes (an "average" 24.39 fps)
    // stay in sync - spacing frames evenly at the average rate drifted by seconds.
    double tq[64];
    int tq_n;
    double drift_max;       // largest gap seen between the timestamps and an even fps (for the log)
    bool drift_logged;
    bool hw;                // this decoder hands its pictures to the video engine (hwdec)
    uint8_t* ps_keep;       // the last parameter sets sent (SPS/PPS): a decoder reopened mid-tape needs them
    uint32_t ps_keep_len;
} Dec;
static volatile int dec_hw_now;     // the main decoder is decoding in hardware (for dp_hw_decoding)

static void tq_push(Dec* d, double t) {
    if (d->tq_n == 64) { memmove(d->tq, d->tq + 1, 63 * sizeof(double)); d->tq_n--; }   // outputs went missing
    int i = d->tq_n++;
    while (i > 0 && d->tq[i - 1] > t) { d->tq[i] = d->tq[i - 1]; i--; }
    d->tq[i] = t;
}

static void dec_open(Dec* d) {
    if (d->ctx) return;
    d->ctx = avcodec_alloc_context3(d->codec);
    d->hw = hwdec_attach(d->ctx);
#ifdef __SWITCH__
    // One thread, on its own core (dec_thread pins itself to core 1). FFmpeg's helper threads
    // would all start on the app's main core (libnx puts new threads there), next to the UI and,
    // before, the sound - that's what starved it. With NVDEC the CPU barely works anyway.
    d->ctx->thread_count = 1;
#else
    d->ctx->thread_count = d->hw ? 1 : 0;               // software: as many as there are cores
    d->ctx->thread_type = FF_THREAD_FRAME | FF_THREAD_SLICE;
#endif
    if (d->hw) hwdec_lock();
    int orc = avcodec_open2(d->ctx, d->codec, NULL);
    if (d->hw) hwdec_unlock();
    if (orc < 0) {
        avcodec_free_context(&d->ctx); log_printf("video: couldn't open the H.264 decoder (%s)", d->hw ? hwdec_name() : "software");
        if (d->hw) { hwdec_disable("the decoder didn't open with it"); d->hw = false; dec_open(d); return; }
    }
    dec_hw_now = d->ctx && d->hw;
}

// Pictures over 720 lines on the Switch (and any picture once the sound has starved): skip
// H.264's deblocking filter - a quarter or so of the decoding work, barely visible on a TV set.
static void dec_lighten_apply(Dec* d) {
    if (!d->ctx) return;
#ifdef __SWITCH__
    bool big = d->have_seg && d->seg.h > 720 && !d->hw;    // (NVDEC: the CPU isn't decoding)
#else
    bool big = false;
#endif
    enum AVDiscard want = big || dec_lighten ? AVDISCARD_ALL : AVDISCARD_DEFAULT;
    if (d->ctx->skip_loop_filter != want) {
        d->ctx->skip_loop_filter = want;
        if (want == AVDISCARD_ALL) log_printf("video: lighter decoding (no deblocking) - %s", big ? "a big picture for this console" : "the sound was starved");
    }
}

static void emit(Dec* d, AVFrame* fr) {
    double even = d->seg.first + d->n * 1000.0 / d->seg.fps;
    double t = even;
    if (d->tq_n) {
        t = d->tq[0];
        memmove(d->tq, d->tq + 1, (size_t)(--d->tq_n) * sizeof(double));
        // A decoder that swallowed frames leaves extra stamps behind: keep the queue
        // no deeper than the reorder delay needs, so the picture can't fall behind.
        while (d->tq_n > 24) { memmove(d->tq, d->tq + 1, (size_t)(--d->tq_n) * sizeof(double)); }
        double gap = t - even; if (gap < 0) gap = -gap;
        if (gap > d->drift_max) d->drift_max = gap;
        if (!d->drift_logged && d->drift_max > 500) {
            d->drift_logged = true;
            log_printf("video: frame times differ from an even %.2f fps by %.1f s (variable frame rate) - using the tape's timestamps", d->seg.fps, d->drift_max / 1000);
        }
    }
    d->n++;
    dec_count++;
    if (t < d->seg.show || (d->seg.until > 0 && t >= d->seg.until)) return;
    AVFrame* sw = NULL;                                 // a hardware picture: copied out first (the VIC engine does it)
    if (hwdec_is_hw(fr)) { if (!(sw = hwdec_download(fr, 0))) return; fr = sw; }
    float aspect = d->seg.dh ? (float)d->seg.dw / d->seg.dh : (float)fr->width / fr->height;
    if (fr->sample_aspect_ratio.num > 0 && fr->sample_aspect_ratio.den > 0 && d->seg.dw == d->seg.w && d->seg.dh == d->seg.h)
        aspect = (float)fr->width * fr->sample_aspect_ratio.num / ((float)fr->height * fr->sample_aspect_ratio.den);
    AVFrame* keep = av_frame_alloc();
    if (fr->format == AV_PIX_FMT_YUV420P || fr->format == AV_PIX_FMT_YUVJ420P) av_frame_ref(keep, fr);
    else {                                              // anything else: convert to 8-bit 4:2:0
        d->sws = sws_getCachedContext(d->sws, fr->width, fr->height, fr->format, fr->width, fr->height,
                                      AV_PIX_FMT_YUV420P, SWS_BILINEAR, NULL, NULL, NULL);
        keep->format = AV_PIX_FMT_YUV420P; keep->width = fr->width; keep->height = fr->height;
        if (!d->sws || av_frame_get_buffer(keep, 32) < 0) { av_frame_free(&keep); av_frame_free(&sw); return; }
        sws_scale(d->sws, (const uint8_t* const*)fr->data, fr->linesize, 0, fr->height, keep->data, keep->linesize);
    }
    av_frame_free(&sw);
    for (;;) {                                          // wait for a free slot (the clock frees them)
        SDL_LockMutex(qm);
        if (d->gen != cur_gen || dec_quit) { SDL_UnlockMutex(qm); av_frame_free(&keep); return; }
        if (ring_n < NFRAMES) {
            int i = (ring_head + ring_n) % NFRAMES;
            ring[i].f = keep; ring[i].t = t; ring[i].gen = d->gen; ring[i].aspect = aspect;
            ring_n++;
            SDL_UnlockMutex(qm);
            return;
        }
        SDL_UnlockMutex(qm);
        SDL_Delay(3);
    }
}

static void receive_all(Dec* d, AVFrame* fr) {
    for (;;) {                                          // (video-engine calls under its lock; emit waits for room without it)
        if (!d->ctx) break;
        if (d->hw) hwdec_lock();
        int r = avcodec_receive_frame(d->ctx, fr);
        if (d->hw) hwdec_unlock();
        if (r != 0) break;
        emit(d, fr);
        if (d->hw) hwdec_lock();
        av_frame_unref(fr);
        if (d->hw) hwdec_unlock();
    }
}

static void dec_drain_and_flush(Dec* d, AVFrame* fr) {
    if (!d->ctx) return;
    if (d->have_seg) { if (d->hw) hwdec_lock(); avcodec_send_packet(d->ctx, NULL); if (d->hw) hwdec_unlock(); receive_all(d, fr); }
    if (d->hw) hwdec_lock();
    avcodec_flush_buffers(d->ctx);
    if (d->hw) hwdec_unlock();
}

// True if an Annex-B access unit holds a coded picture (NAL types 1-5), not just SPS / PPS / SEI.
static bool has_picture(const uint8_t* b, uint32_t n) {
    for (uint32_t i = 0; i + 3 < n; i++)
        if (b[i] == 0 && b[i + 1] == 0 && b[i + 2] == 1) { int t = b[i + 3] & 0x1F; if (t >= 1 && t <= 5) return true; i += 2; }
    return false;
}
static uint8_t* ps_buf;          // parameter sets waiting for the next picture
static uint32_t ps_len;

static int dec_thread(void* arg) {
    (void)arg;
    Dec d;
    memset(&d, 0, sizeof(d));
    d.codec = avcodec_find_decoder(AV_CODEC_ID_H264);
    d.gen = -1;
    AVPacket* pkt = av_packet_alloc();
    AVFrame* fr = av_frame_alloc();
#ifdef __SWITCH__
    plat_thread_core(1, "decoder");                     // a core of its own (the UI is on 0, the sound on 2)
#endif
    while (!dec_quit) {
        SDL_LockMutex(qm);
        while (!vq.head && !dec_quit) SDL_CondWaitTimeout(vcond, qm, 50);
        Packet* p = q_pop(&vq);
        int gen = cur_gen;
        SDL_UnlockMutex(qm);
        if (!p) continue;
        if (p->gen != gen) { free(p); continue; }
        if (dec_refresh) {
            // The hardware decoder from before a sleep (Switch 0c189db: after waking, pictures took
            // up to 20 s each and tunes came up "sound only"): a fresh one, from the next segment.
            dec_refresh = 0;
            if (d.ctx) { if (d.hw) hwdec_lock(); avcodec_free_context(&d.ctx); if (d.hw) hwdec_unlock(); log_printf("video: a fresh decoder after the sleep"); }
            d.have_seg = false; d.tq_n = 0;
        }
        if (d.gen != p->gen) {                          // a new tune: start clean
            if (d.ctx) { if (d.hw) hwdec_lock(); avcodec_flush_buffers(d.ctx); if (d.hw) hwdec_unlock(); }
            d.gen = p->gen; d.have_seg = false; d.n = 0; ps_len = 0; d.tq_n = 0;
        }
        if (p->type == 'S') {
            dec_drain_and_flush(&d, fr);
            memcpy(&d.seg, p->data, sizeof(VSeg));
            d.have_seg = true; d.n = 0; d.tq_n = 0; d.drift_max = 0; d.drift_logged = false;
            dec_open(&d);
            dec_lighten_apply(&d);
            log_printf("video: segment %ux%u (shown as %ux%u) at %.2f fps, from %.0f ms, %s decoding", d.seg.w, d.seg.h, d.seg.dw, d.seg.dh, d.seg.fps, d.seg.show,
                       d.hw ? hwdec_name() : "software");
        } else if (p->type == 'R') {
            if (d.ctx) { if (d.hw) hwdec_lock(); avcodec_flush_buffers(d.ctx); if (d.hw) hwdec_unlock(); }
            d.have_seg = false; d.tq_n = 0;
        } else if (p->type == 'U' && d.have_seg && d.ctx) {
            if (dec_lighten && d.ctx->skip_loop_filter != AVDISCARD_ALL) dec_lighten_apply(&d);
            // SPS / PPS arrive as their own units: hold them and send them with the
            // next picture (on their own, FFmpeg complains "no frame!" for each).
            if (!has_picture(p->data, p->len)) {
                uint8_t* np = realloc(ps_buf, ps_len + p->len);
                if (np) { ps_buf = np; memcpy(ps_buf + ps_len, p->data, p->len); ps_len += p->len; }
                free(p);
                continue;
            }
            uint8_t* joined = NULL;
            if (ps_len) {
                joined = malloc(ps_len + p->len + AV_INPUT_BUFFER_PADDING_SIZE);
                if (joined) {
                    memcpy(joined, ps_buf, ps_len); memcpy(joined + ps_len, p->data, p->len);
                    memset(joined + ps_len + p->len, 0, AV_INPUT_BUFFER_PADDING_SIZE);
                }
            }
            if (ps_len) {                               // remembered for a decoder reopened mid-tape
                uint8_t* k = realloc(d.ps_keep, ps_len);
                if (k) { d.ps_keep = k; memcpy(k, ps_buf, ps_len); d.ps_keep_len = ps_len; }
            }
            pkt->data = joined ? joined : p->data;
            pkt->size = (int)(joined ? ps_len + p->len : p->len);
            ps_len = 0;
            tq_push(&d, p->pts);
            uint64_t t0 = SDL_GetTicks64();
            dec_busy_since = t0;
            if (d.hw) hwdec_lock();
            uint64_t t1 = SDL_GetTicks64();                // (t1 - t0: waiting for the corner's decoder)
            int rc = avcodec_send_packet(d.ctx, pkt);
            if (d.hw) hwdec_unlock();
            dec_busy_since = 0;
            uint64_t t2 = SDL_GetTicks64(), took = t2 - t0;
            bool stalled = took > 2000;
            if (stalled) log_printf("video: the %s decoder took %.1f s on one picture (%.1f s of it waiting for the corner's)", d.hw ? hwdec_name() : "software", took / 1000.0, (t1 - t0) / 1000.0);
            if (rc == AVERROR(EAGAIN)) { receive_all(&d, fr); if (d.hw) hwdec_lock(); rc = avcodec_send_packet(d.ctx, pkt); if (d.hw) hwdec_unlock(); }
            receive_all(&d, fr);
            free(joined);
            if (stalled && d.hw && t2 - t1 > 2000) {
                // The engine itself hung on our picture. A fresh decoder (a new channel) clears it; a second
                // hang turns hardware decoding off until the next sleep or restart - pictures in software
                // rather than "sound only" (Switch 5d9f5d9: every channel came up sound only from then on).
                static int main_stalls;
                if (++main_stalls >= 2 || t2 - t1 >= 10000) hwdec_disable(t2 - t1 >= 10000 ? "the video engine hung for 10 s and more" : "the hardware decoder hung twice on the main picture");
                else {
                    hwdec_lock(); avcodec_free_context(&d.ctx); hwdec_unlock();
                    dec_open(&d);
                    dec_lighten_apply(&d);
                    uint8_t* np = d.ps_keep_len ? realloc(ps_buf, d.ps_keep_len) : NULL;
                    if (np) { ps_buf = np; memcpy(ps_buf, d.ps_keep, d.ps_keep_len); ps_len = d.ps_keep_len; }
                    log_printf("video: the hardware decoder hung - a fresh one from the next keyframe");
                }
            }
            if (d.hw && !hwdec_available()) {           // the hardware decoder gave up: carry on in software
                hwdec_lock(); avcodec_free_context(&d.ctx); hwdec_unlock();
                dec_open(&d);
                dec_lighten_apply(&d);
                uint8_t* np = d.ps_keep_len ? realloc(ps_buf, d.ps_keep_len) : NULL;
                if (np) { ps_buf = np; memcpy(ps_buf, d.ps_keep, d.ps_keep_len); ps_len = d.ps_keep_len; }
                log_printf("video: decoder reopened in software (from the next keyframe)");
            }
        }
        free(p);
    }
    av_frame_free(&fr);
    av_packet_free(&pkt);
    free(d.ps_keep);
    if (d.sws) sws_freeContext(d.sws);
    if (d.ctx && d.hw) hwdec_lock();
    bool hl = d.ctx && d.hw;
    avcodec_free_context(&d.ctx);
    if (hl) hwdec_unlock();
    return 0;
}

// ---------------------------------------------------------------- public API

bool dp_init(const DpConfig* c) {
    cfg = *c;
    s_glue = strdup(c->glue_js ? c->glue_js : "");
    snprintf(s_data, sizeof(s_data), "%s", c->data_base ? c->data_base : "https://data.spelunkr.tv/");
    snprintf(s_fallback, sizeof(s_fallback), "%s", c->fallback ? c->fallback : "");
    snprintf(s_cache, sizeof(s_cache), "%s", c->cache_dir ? c->cache_dir : "");
    if (s_cache[0]) {   // tape index cache: <cache>/idx (up to 80 tapes, 6 MB each, 21 days)
        snprintf(s_idx, sizeof(s_idx), "%s/idx", s_cache);
        mkdir(s_idx, 0777);                              // (Windows: compat.h maps it to _mkdir)
    }
    snprintf(s_ca, sizeof(s_ca), "%s", c->ca_path ? c->ca_path : "");
    qm = SDL_CreateMutex();
    vcond = SDL_CreateCond();
    SDL_AudioSpec want, have;
    SDL_zero(want);
    want.freq = AUDIO_OUT_RATE;
    want.format = AUDIO_S16SYS;
    want.channels = 2;
    want.samples = AUDIO_SAMPLES;
    want.callback = audio_cb;
    audio_want = want;
    double own_lat = 0;
    if (getenv("SPELUNKR_SDL_AUDIO") == NULL && plat_audio_start(audio_cb, AUDIO_OUT_RATE, AUDIO_SAMPLES, &own_lat)) {
        own_audio = 1;
        have = want;
        lat_ms = own_lat;
    } else {
        adev = SDL_OpenAudioDevice(NULL, 0, &want, &have, 0);
        if (!adev) { log_printf("audio: couldn't open a device (%s)", SDL_GetError()); return false; }
        lat_ms = 1000.0 * have.samples / have.freq;
        SDL_PauseAudioDevice(adev, 0);
    }
    dec_th = SDL_CreateThread(dec_thread, "decoder", NULL);
    jm = SDL_CreateMutex();
    jc = SDL_CreateCond();
    if (jm && jc) job_th = SDL_CreateThread(job_thread, "idxwrite", NULL);
    log_printf("player: audio %d Hz, %d samples per buffer (%s, %.0f ms ahead); decoder %s, %s", have.freq, have.samples,
               own_audio ? "own output" : "SDL", lat_ms, avcodec_find_decoder(AV_CODEC_ID_H264) ? "ready" : "missing",
               hwdec_available() ? hwdec_name() : "software");
    return true;
}

static void reset_playback_locked(void) {
    q_clear(&vq); q_clear(&aq); q_clear(&eq);
    ring_clear_locked();
    a_off = 0; cb_pts = -1; clock_last = 0;
    have_program = false;
    message[0] = 0; notice[0] = 0; notice_until = 0;
    had_stall = false; first_play_done = false;
    have_sched0 = false; sched0 = 0; lock_waited_ms = lock_skipped_ms = 0; ready_at = 0;
    cushion_ms = -1;
    ready_wait_since = 0;
    auto_lvl_n = 0;                                  // (auto volume: learn the new tape's level quickly)
    st_kbs = 0; st_w = st_h = 0;
}

void dp_tune(const char* id) {
    Session* s = calloc(1, sizeof(Session));
    if (!s) return;
    SDL_LockMutex(qm);
    for (Session* o = sessions; o; o = o->next) o->quit = 1;    // old tunes stop in the background
    cur_gen++;
    seg_h_now = 0;
    reset_playback_locked();
    s->gen = cur_gen;
    // One of my channels carries on from where you left it, which moves its timetable each visit:
    // the tuner's remembered programs (kept by channel id) mustn't outlive the visit, so each
    // tune asks for "my-<n>@<generation>" (the script answers it as my-<n>).
    if (!strncmp(id, "my-", 3)) snprintf(s->chan, sizeof(s->chan), "%s@%d", id, s->gen);
    else snprintf(s->chan, sizeof(s->chan), "%s", id);
    snprintf(channel_id, sizeof(channel_id), "%s", id);
    snprintf(message, sizeof(message), "Tuning...");
    state = DP_CONNECTING;
    tune_t0 = SDL_GetTicks64();
    buffering_since = tune_t0;
    s->next = sessions;
    sessions = s;
    SDL_UnlockMutex(qm);
    log_printf("tune: %s (generation %d)", id, s->gen);
    s->th = SDL_CreateThread(tuner_thread, "tuner", s);
}

void dp_stop(void) {
    SDL_LockMutex(qm);
    for (Session* o = sessions; o; o = o->next) o->quit = 1;
    cur_gen++;
    reset_playback_locked();
    channel_id[0] = 0;
    state = DP_IDLE;
    SDL_UnlockMutex(qm);
}

void dp_quit(void) {
    dp_stop();
    reap_sessions(true);
    jobs_finish();
    dec_quit = 1;
    SDL_CondSignal(vcond);
    if (dec_th) SDL_WaitThread(dec_th, NULL);
    hwdec_quit();                                       // (the picture-in-picture closed before this)
    if (adev) SDL_CloseAudioDevice(adev);
    if (own_audio) plat_audio_stop();
    SDL_LockMutex(qm);
    reset_playback_locked();
    SDL_UnlockMutex(qm);
}

static SDL_Texture* tex;
static int tex_w, tex_h;
// A black-and-white copy of the picture (same brightness, no colour) for the period looks:
// drawn over the colour picture at some strength, it takes colour out (a 1950s set: none).
static SDL_Texture* tex_m;
static bool want_mono, mono_ok;
// tex_m's own size. PC 300d91c crashed here: it was checked against the colour picture's size,
// already updated for the new tape, so a smaller tape (474x360 -> 426x240, in the Christmas room)
// kept the old, bigger tex_m and the update read past the end of the new picture.
static int tm_w, tm_h;
// An RGB copy of the picture, converted here: some GLES2 drivers (the Switch's) swap red and blue
// when a YUV texture is drawn into an off-screen picture, which the sets and rooms use.
static SDL_Texture* tex_rgb;
static struct SwsContext* rgb_sws;
static uint8_t* rgb_px; static size_t rgb_n;
static bool want_rgb, rgb_ok;
static AVFrame* rgb_last;
static SDL_Texture* tex_mrgb;           // black-and-white twin of the RGB copy (period looks on sets)
static bool mrgb_ok; static int mrgb_w, mrgb_h;
static int rgb_w, rgb_h;
static uint8_t* gray_uv; static size_t gray_n;
static float tex_aspect = 4.0f / 3;
static double shown_t = -1;          // stream time of the picture on screen
static int shown_gen = -1;

// The sound device must keep calling back: playback only starts from its callback. When it
// stops it's starved, not broken: Switch 56c7426 on Elf (1920x1080) with a TV set on - the decoder
// and the set's RGB copy took every core, the callback went quiet, and closing the device to
// reopen it waited for that thread forever (the app froze). So: never reopen it; say so, and
// make the decoder lighter (dec_lighten), which gives the sound its time back.
// If it stays quiet (Switch 382fe35: a 1920x1080 tape with the picture-in-picture also decoding,
// and the sound thread never came back - every tape after that sat at "tuning" because playback
// only moves in the callback), the player runs the callback itself from dp_update at real time,
// output thrown away: pictures keep playing, silent, and a notice says to restart for sound.
// If the device ever calls back again, it takes over again.
static volatile int audio_dead;
static uint64_t pump_at;
static void audio_watchdog(void) {
    static uint32_t last; static uint64_t since, checked, said;
    uint64_t now = SDL_GetTicks64();
    if (now - checked < 500 || (!adev && !own_audio)) return;
    checked = now;
    if (cb_count != last) {
        last = cb_count; since = now;
        if (audio_dead) { audio_dead = 0; log_printf("audio: the sound device is calling back again - sound restored"); }
        return;
    }
    if (!since) { since = now; return; }
    if (now - since >= 3000 && !audio_dead) {
        audio_dead = 1; pump_at = now;
        log_printf("audio: the sound device stopped calling back (picture %dx%d) - playing on silently%s", tex_w, tex_h,
                   own_audio ? " while it restarts" : "; restart the app for sound");
        SDL_LockMutex(qm);
        snprintf(notice, sizeof(notice), own_audio ? "The sound dropped out - pictures carry on while it comes back."
                                                   : "The sound stopped working - pictures carry on. Restart SPELUNKR to get the sound back.");
        notice_until = now + 15000;
        SDL_UnlockMutex(qm);
    }
    if (now - since < 3000 || now - said < 30000) return;
    said = now;
    log_printf("audio: the sound device hasn't called back for %.1f s (state %d, picture %dx%d) - out of time to play; lightening the decoder",
               (now - since) / 1000.0, (int)state, tex_w, tex_h);
    dec_lighten = 1;
}
static void audio_pump(void) {                    // (main thread) stands in for the dead device
    if (!audio_dead) return;
    uint64_t now = SDL_GetTicks64();
    int frames = (int)((now - pump_at) * AUDIO_OUT_RATE / 1000);
    if (frames <= 0) return;
    if (frames > AUDIO_OUT_RATE / 2) frames = AUDIO_OUT_RATE / 2;    // (a long frame: don't race ahead)
    pump_at = now;
    static int16_t scratch[2048 * 2];
    pumping = 1;
    while (frames > 0) {
        int n = frames < 2048 ? frames : 2048;
        audio_cb(NULL, (Uint8*)scratch, n * 4);
        frames -= n;
    }
    pumping = 0;
}

void dp_update(SDL_Renderer* r) {
    {   // tests: SPELUNKR_TEST_STOP_SOUND=<s> stops the sound device after that long (the dead-device path)
        static int stop_at = -1; static uint64_t t0;
        if (stop_at < 0) { const char* e = getenv("SPELUNKR_TEST_STOP_SOUND"); stop_at = e ? atoi(e) : 0; t0 = SDL_GetTicks64(); }
        if (stop_at > 0 && (adev || own_audio) && SDL_GetTicks64() - t0 > (uint64_t)stop_at * 1000) {
            if (own_audio) plat_audio_test_stall(6000); else SDL_PauseAudioDevice(adev, 1);
            stop_at = 0; log_printf("test: sound device stopped");
        }
    }
    audio_watchdog();
    {   // a decoder call that never comes back (Switch 0c189db: the picture and sound stopped, no word in the log)
        static uint64_t said_for;
        uint64_t b = dec_busy_since;
        if (b && SDL_GetTicks64() - b > 5000 && said_for != b) {
            said_for = b;
            log_printf("video: the %s decoder has been on one picture for %.0f s - it may be stuck", dec_hw_now ? hwdec_name() : "software", (SDL_GetTicks64() - b) / 1000.0);
        }
    }
    audio_pump();
    reap_sessions(false);
    AVFrame* show = NULL;
    float aspect = tex_aspect;
    SDL_LockMutex(qm);
    double c = clock_locked();
    // Events due by now (programs carry their stream start time).
    while (eq.head && (eq.head->gen != cur_gen || eq.head->pts <= c + 1)) {
        Packet* p = q_pop(&eq);
        if (p->gen == cur_gen && p->type == 'P') {
            memcpy(&program.p, p->data, sizeof(TunerProgram));
            program.seq = ++program_seq;
            have_program = true;
            log_printf("program: %s \"%s\" %s at %.1f s (%.0f s long)", program.p.info.type, program.p.info.title,
                       program.p.info.year, p->pts / 1000, program.p.dur_ms / 1000);
        }
        free(p);
    }
    // The newest picture that's due; anything older is skipped.
    double due = c + av_offset_ms + VIDEO_EARLY_MS;
    if (state == DP_PLAYING || shown_gen != cur_gen) {
        while (ring_n) {
            Slot* sl = &ring[ring_head];
            if (sl->gen != cur_gen) { av_frame_free(&sl->f); ring_head = (ring_head + 1) % NFRAMES; ring_n--; continue; }
            // Before playback starts, show the first picture as a still (no black screen while buffering).
            bool first_still = shown_gen != cur_gen && state != DP_PLAYING;
            if (sl->t > due && !first_still) break;
            if (show) { av_frame_free(&show); st_late++; }
            show = sl->f; sl->f = NULL;
            aspect = sl->aspect;
            shown_t = sl->t; shown_gen = sl->gen;
            ring_head = (ring_head + 1) % NFRAMES; ring_n--;
            if (first_still) break;
        }
    }
    SDL_UnlockMutex(qm);
    if (show) {
        if (!tex || tex_w != show->width || tex_h != show->height) {
            if (tex) SDL_DestroyTexture(tex);
            tex = SDL_CreateTexture(r, SDL_PIXELFORMAT_IYUV, SDL_TEXTUREACCESS_STREAMING, show->width, show->height);
            tex_w = show->width; tex_h = show->height;
            SDL_SetTextureScaleMode(tex, SDL_ScaleModeLinear);
        }
        if (tex) SDL_UpdateYUVTexture(tex, NULL, show->data[0], show->linesize[0], show->data[1], show->linesize[1],
                                      show->data[2], show->linesize[2]);
        mono_ok = false;
        if (want_mono && tex && !want_rgb) {       // (with the RGB copy on, its own B&W twin is used: tex_mrgb)
            if (!tex_m || tm_w != show->width || tm_h != show->height) {
                tm_w = show->width; tm_h = show->height;
                if (tex_m) SDL_DestroyTexture(tex_m);
                tex_m = SDL_CreateTexture(r, SDL_PIXELFORMAT_IYUV, SDL_TEXTUREACCESS_STREAMING, show->width, show->height);
                if (tex_m) SDL_SetTextureScaleMode(tex_m, SDL_ScaleModeLinear);
                if (tex_m) SDL_SetTextureBlendMode(tex_m, SDL_BLENDMODE_BLEND);
            }
            size_t need = (size_t)((show->width + 1) / 2) * ((show->height + 1) / 2);
            if (gray_n < need) { free(gray_uv); gray_uv = malloc(need); gray_n = gray_uv ? need : 0; if (gray_uv) memset(gray_uv, 128, need); }
            if (tex_m && gray_uv)
                mono_ok = SDL_UpdateYUVTexture(tex_m, NULL, show->data[0], show->linesize[0], gray_uv, (show->width + 1) / 2,
                                               gray_uv, (show->width + 1) / 2) == 0;
        }
        rgb_ok = false;
        av_frame_free(&rgb_last);                        // (kept, so a paused picture can still get its RGB copy)
        rgb_last = av_frame_clone(show);
        tex_aspect = aspect > 0.1f ? aspect : (float)show->width / show->height;
        av_frame_free(&show);
        shown_count++;
    }
    if (want_mono && !want_rgb && !mono_ok && rgb_last && tex) {      // (a paused picture, or period colour turned on while paused)
        AVFrame* f = rgb_last;
        if (!tex_m || tm_w != f->width || tm_h != f->height) {
            tm_w = f->width; tm_h = f->height;
            if (tex_m) SDL_DestroyTexture(tex_m);
            tex_m = SDL_CreateTexture(r, SDL_PIXELFORMAT_IYUV, SDL_TEXTUREACCESS_STREAMING, f->width, f->height);
            if (tex_m) { SDL_SetTextureScaleMode(tex_m, SDL_ScaleModeLinear); SDL_SetTextureBlendMode(tex_m, SDL_BLENDMODE_BLEND); }
        }
        size_t need = (size_t)((f->width + 1) / 2) * ((f->height + 1) / 2);
        if (gray_n < need) { free(gray_uv); gray_uv = malloc(need); gray_n = gray_uv ? need : 0; if (gray_uv) memset(gray_uv, 128, need); }
        if (tex_m && gray_uv)
            mono_ok = SDL_UpdateYUVTexture(tex_m, NULL, f->data[0], f->linesize[0], gray_uv, (f->width + 1) / 2, gray_uv, (f->width + 1) / 2) == 0;
    }
    if (want_rgb && !rgb_ok && rgb_last && tex) {
        // The sets and rooms show the picture small (a zoomed room's TV is under 900 pixels high),
        // so the RGB copy is at most 720 lines: a 1080p tape's copy is under half the work.
        AVFrame* show = rgb_last;
        int sw = show->width, sh = show->height, w = sw, h = sh;
        if (h > 720) { w = (int)((int64_t)sw * 720 / sh) & ~1; h = 720; }
        if (!tex_rgb || rgb_w != w || rgb_h != h) {
            if (tex_rgb) SDL_DestroyTexture(tex_rgb);
            tex_rgb = SDL_CreateTexture(r, SDL_PIXELFORMAT_ARGB8888, SDL_TEXTUREACCESS_STREAMING, w, h);
            rgb_w = w; rgb_h = h;
            if (tex_rgb) SDL_SetTextureScaleMode(tex_rgb, SDL_ScaleModeLinear);
        }
        size_t need = (size_t)w * h * 4;
        if (rgb_n < need) { free(rgb_px); rgb_px = malloc(need); rgb_n = rgb_px ? need : 0; }
        rgb_sws = sws_getCachedContext(rgb_sws, sw, sh, show->format, w, h, AV_PIX_FMT_BGRA, w == sw ? SWS_POINT : SWS_FAST_BILINEAR, NULL, NULL, NULL);
        if (rgb_sws) {                               // (the same colour maths SDL uses for the YUV picture: BT.709 above 576 lines)
            const int* cs = sws_getCoefficients(sh > 576 ? SWS_CS_ITU709 : SWS_CS_ITU601);
            sws_setColorspaceDetails(rgb_sws, cs, show->format == AV_PIX_FMT_YUVJ420P, cs, 1, 0, 1 << 16, 1 << 16);
        }
        if (tex_rgb && rgb_px && rgb_sws) {
            uint8_t* dst[4] = { rgb_px, NULL, NULL, NULL }; int dls[4] = { w * 4, 0, 0, 0 };
            uint64_t t0 = SDL_GetPerformanceCounter();
            sws_scale(rgb_sws, (const uint8_t* const*)show->data, show->linesize, 0, sh, dst, dls);
            static double tot; static int n;
            tot += (double)(SDL_GetPerformanceCounter() - t0) * 1000.0 / SDL_GetPerformanceFrequency();
            if (++n == 120) { log_printf("player: RGB copy %dx%d%s takes %.1f ms a frame", sw, sh, w == sw ? "" : " (made 720 lines)", tot / n); tot = 0; n = 0; }
            rgb_ok = SDL_UpdateTexture(tex_rgb, NULL, rgb_px, w * 4) == 0;   // (BGRA bytes = SDL's ARGB8888 here)
            // Its black-and-white twin for the period looks, from the very same pixels: the YUV one
            // (tex_m) drawn into the set's off-screen picture came out shifted on the Switch - a
            // doubled picture on the 50s, 70s and 80s sets (Switch 56c7426).
            mrgb_ok = false;
            if (rgb_ok && want_mono) {
                if (!tex_mrgb || mrgb_w != w || mrgb_h != h) {
                    if (tex_mrgb) SDL_DestroyTexture(tex_mrgb);
                    tex_mrgb = SDL_CreateTexture(r, SDL_PIXELFORMAT_ARGB8888, SDL_TEXTUREACCESS_STREAMING, w, h);
                    mrgb_w = w; mrgb_h = h;
                    if (tex_mrgb) { SDL_SetTextureScaleMode(tex_mrgb, SDL_ScaleModeLinear); SDL_SetTextureBlendMode(tex_mrgb, SDL_BLENDMODE_BLEND); }
                }
                if (tex_mrgb) {
                    uint8_t* px = rgb_px;                  // luma in place (the colour copy is already uploaded)
                    for (size_t i = 0; i < (size_t)w * h; i++, px += 4) {
                        uint8_t y = (uint8_t)((px[2] * 77 + px[1] * 150 + px[0] * 29) >> 8);
                        px[0] = px[1] = px[2] = y;
                    }
                    mrgb_ok = SDL_UpdateTexture(tex_mrgb, NULL, rgb_px, w * 4) == 0;
                }
            }
        }
    }
    uint64_t now = SDL_GetTicks64();
    if (!fps_t0) fps_t0 = now;
    if (now - fps_t0 >= 2000) {
        st_dec_fps = dec_count * 1000.0f / (now - fps_t0);
        st_shown_fps = shown_count * 1000.0f / (now - fps_t0);
        dec_count = shown_count = 0;
        fps_t0 = now;
    }
}

DpState dp_state(void) { return state; }
const char* dp_message(void) { return message; }
int dp_video_height(void) { return seg_h_now; }
bool dp_sound_dead(void) { return audio_dead != 0; }
bool dp_hw_decoding(void) { return dec_hw_now != 0; }
const char* dp_notice(void) { return SDL_GetTicks64() < notice_until ? notice : NULL; }
const char* dp_channel(void) { return channel_id; }

void dp_want_mono(bool on) { if (on && !want_mono) rgb_ok = false; want_mono = on; if (!on) mono_ok = mrgb_ok = false; }
SDL_Texture* dp_frame_mono(void) {
    if (want_rgb && rgb_ok && tex_rgb) return want_mono && mrgb_ok && tex_mrgb ? tex_mrgb : NULL;   // (matches the RGB picture)
    return want_mono && mono_ok && tex_m ? tex_m : NULL;
}

void dp_want_rgb(bool on) { if (on && !want_rgb) log_printf("player: RGB picture copy on (sets and rooms)"); want_rgb = on; if (!on) rgb_ok = false; }

SDL_Texture* dp_frame(int* w, int* h, float* aspect) {
    if (!tex || shown_gen != cur_gen) return NULL;
    if (w) *w = tex_w;
    if (h) *h = tex_h;
    if (aspect) *aspect = tex_aspect;
    return want_rgb && rgb_ok && tex_rgb ? tex_rgb : tex;
}

bool dp_has_video(void) {
    if (shown_gen != cur_gen || shown_t < 0) return false;
    double c = dp_clock_ms();
    if (state != DP_PLAYING) return true;
    return c - shown_t < 1500;
}

const DpProgram* dp_program(void) { return have_program ? &program : NULL; }

double dp_sched_now_ms(void) {
    if (!have_program) return 0;
    const TunerProgram* p = &program.p;
    return p->info.start_ms + p->info.offset * 1000.0 + ((double)dp_clock_ms() - p->pts_ms);
}

uint64_t dp_last_dry(void) { return last_dry_at; }
double dp_live_lag_ms(void) {
    double s = dp_sched_now_ms();
    if (s <= 0) return 0;
    return (double)unix_ms_local() + srv_offset_ms - s - (cushion_ms > 0 ? cushion_ms : 0);   // (the cushion counts as live)
}

uint32_t dp_buffered_ms(void) { return queued_audio_ms(); }

// Back to live without re-tuning: skip the sound (and so the pictures) we're behind by,
// if it's already downloaded. Returns false when a re-tune is needed instead.
bool dp_sync_live(void) {
    double lag = dp_live_lag_ms();
    bool ok = false;
    SDL_LockMutex(qm);
    paused = false;
    double q = (aq.bytes - a_off) / 4 * 1000.0 / AUDIO_OUT_RATE;
    if (state == DP_PLAYING && lag > 0 && lag <= 20000 && q - lag > 400) { drop_audio_locked(lag); ok = true; }
    SDL_UnlockMutex(qm);
    log_printf("live: %.1f s behind, %s", lag / 1000.0, ok ? "skipped ahead in the buffer" : "not enough in the buffer");
    return ok;
}
uint32_t dp_tune_elapsed_ms(void) { return tune_t0 ? (uint32_t)(SDL_GetTicks64() - tune_t0) : 0; }

void  dp_set_volume(float g) { SDL_LockMutex(qm); vol_gain = g < 0 ? 0 : g > 4 ? 4 : g; SDL_UnlockMutex(qm); }
float dp_volume(void) { return vol_gain; }
void  dp_set_auto_volume(bool on) { SDL_LockMutex(qm); auto_vol = on; if (!on) { auto_g = 1.0f; auto_lvl = 0; auto_lvl_n = 0; } SDL_UnlockMutex(qm); }
float dp_auto_gain(void) { return auto_vol ? auto_g : 1.0f; }
void dp_log_status(const char* why) {
    SDL_LockMutex(qm);
    int vn = 0; for (Packet* p = vq.head; p; p = p->next) vn++;
    uint32_t am = queued_audio_ms_locked();
    int st = (int)state; bool pz = paused;
    SDL_UnlockMutex(qm);
    uint64_t b = dec_busy_since;
    log_printf("player: %s - state %d%s, %u ms of sound and %d video units queued, decoder %s, sound callbacks %u",
               why, st, pz ? " (paused)" : "", am, vn, b ? "busy" : "idle", (unsigned)cb_count);
}
double dp_auto_level(void) { return auto_vol ? auto_lvl : 0; }
void  dp_set_muted(bool m) { muted = m; }
bool  dp_muted(void) { return muted; }
void  dp_set_paused(bool p) { SDL_LockMutex(qm); paused = p; SDL_UnlockMutex(qm); }
bool  dp_paused(void) { return paused; }
void  dp_set_av_offset(int ms) { av_offset_ms = ms < -1000 ? -1000 : ms > 1000 ? 1000 : ms; }
int   dp_av_offset(void) { return av_offset_ms; }

void dp_stats(DpStats* o) {
    o->kbs = st_kbs; o->w = st_w; o->h = st_h;
    o->decoded_fps = st_dec_fps; o->shown_fps = st_shown_fps; o->late_frames = st_late;
    o->decoder = "software";
}
