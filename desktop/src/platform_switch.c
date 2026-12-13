// Switch-only start-up and shut-down (libnx). Kept apart from main.c so libnx's
// type names (Event, Thread, Mutex...) never meet the app's.
#ifdef __SWITCH__
#include <switch.h>
#include <stdio.h>
#include <stdlib.h>
#include <time.h>
#include "platform.h"
#include "log.h"
#include <malloc.h>
#include <string.h>

// devkitA64's newlib declares C11 timespec_get() but doesn't ship it.
int timespec_get(struct timespec* ts, int base) {
    if (base != TIME_UTC || clock_gettime(CLOCK_REALTIME, ts) != 0) return 0;
    return base;
}

// The update: the running .nro can't be replaced while the app runs (its RomFS - fonts, rooms,
// scripts - is read from that file, which keeps it open: Switch f048b06 "Couldn't replace the app
// file"). The new one waits beside it as <name>.nro.new and goes in here, after RomFS is closed.
static char swap_tmp[640], swap_dst[640];
void plat_replace_on_exit(const char* tmp, const char* dst) {
    snprintf(swap_tmp, sizeof(swap_tmp), "%s", tmp);
    snprintf(swap_dst, sizeof(swap_dst), "%s", dst);
}
static void do_swap(void) {
    if (!swap_tmp[0]) return;
    char bak[660]; snprintf(bak, sizeof(bak), "%s.bak", swap_dst);
    remove(bak);
    bool moved = rename(swap_dst, bak) == 0;
    if (rename(swap_tmp, swap_dst) == 0) { remove(bak); return; }
    // (rename refused: copy the bytes instead)
    FILE* in = fopen(swap_tmp, "rb"); FILE* out = in ? fopen(swap_dst, "wb") : NULL;
    bool ok = in && out;
    static char buf[1 << 16];
    size_t n;
    while (ok && (n = fread(buf, 1, sizeof(buf), in)) > 0) ok = fwrite(buf, 1, n, out) == n;
    if (in) fclose(in);
    if (out && fclose(out) != 0) ok = false;
    if (ok) { remove(swap_tmp); remove(bak); }
    else if (moved) { remove(swap_dst); rename(bak, swap_dst); }   // (put the old one back)
}

// How far the exit got, for the next start's log (an exit that crashes leaves no other trace).
static void exit_trace(const char* step) {
    FILE* f = fopen("sdmc:/switch/spelunkr/exit-trace.txt", "a");
    if (f) { fprintf(f, "%s\n", step); fclose(f); }
}
static void plat_exit(void) {
    remove("sdmc:/switch/spelunkr/exit-trace.txt");
    exit_trace("exit: started");
    appletSetMediaPlaybackState(false);
    psmExit();
    socketExit();
    romfsExit();
    exit_trace("exit: services closed");
    if (swap_tmp[0]) { do_swap(); exit_trace("exit: update swapped in"); }
    exit_trace("exit: done");
}
// The last exit's trace, for the log (then cleared). Empty if there's none.
void plat_last_exit(char* out, size_t n) {
    out[0] = 0;
    FILE* f = fopen("sdmc:/switch/spelunkr/exit-trace.txt", "r");
    if (!f) return;
    size_t k = 0; int c;
    while ((c = fgetc(f)) != EOF && k + 1 < n) out[k++] = c == '\n' ? ' ' : (char)c;
    out[k] = 0;
    fclose(f);
}

// newlib's localtime() is UTC unless TZ is set. Ask the console for its local
// offset and hand it to newlib as a fixed zone (POSIX TZ signs are inverted).
static void set_local_zone(void) {
    u64 now = 0;
    if (R_FAILED(timeGetCurrentTime(TimeType_UserSystemClock, &now))) return;
    TimeCalendarTime cal; TimeCalendarAdditionalInfo info;
    if (R_FAILED(timeToCalendarTimeWithMyRule(now, &cal, &info))) return;
    int off = info.offset;                       // seconds east of UTC
    int a = off < 0 ? -off : off;
    char tz[40];
    snprintf(tz, sizeof(tz), "LOC%c%d:%02d", off >= 0 ? '-' : '+', a / 3600, (a / 60) % 60);
    setenv("TZ", tz, 1);
    tzset();
}

bool plat_text_input(const char* guide, const char* initial, char* out, size_t n) {
    SwkbdConfig kbd;
    if (R_FAILED(swkbdCreate(&kbd, 0))) return false;
    swkbdConfigMakePresetDefault(&kbd);
    swkbdConfigSetGuideText(&kbd, guide);
    swkbdConfigSetInitialText(&kbd, initial);
    swkbdConfigSetStringLenMax(&kbd, (u32)(n > 1 ? n - 1 : 1));
    Result rc = swkbdShow(&kbd, out, n);
    swkbdClose(&kbd);
    return R_SUCCEEDED(rc);
}

void plat_init(void) {
    romfsInit();
    socketInitializeDefault();
    appletSetMediaPlaybackState(true);           // watching TV: don't dim or auto-sleep
    set_local_zone();
    psmInitialize();
    atexit(plat_exit);
}
bool plat_handheld(void) { return appletGetOperationMode() == AppletOperationMode_Handheld; }
bool plat_relaunch(const char* nro_path) {
    if (!envHasNextLoad()) return false;
    return R_SUCCEEDED(envSetNextLoad(nro_path, nro_path));
}
int plat_battery(bool* charging) {
    u32 pct = 0; PsmChargerType ct = PsmChargerType_Unconnected;
    if (R_FAILED(psmGetBatteryChargePercentage(&pct))) return -1;
    if (charging) *charging = R_SUCCEEDED(psmGetChargerType(&ct)) && ct != PsmChargerType_Unconnected;
    return (int)pct;
}

// ---------------------------------------------------------------- threads on cores

static u64 core_mask(void) {
    u64 m = 0;
    if (R_FAILED(svcGetInfo(&m, InfoType_CoreMask, CUR_PROCESS_HANDLE, 0))) m = 1;
    return m;
}
bool plat_thread_core(int core, const char* who) {
    u64 m = core_mask();
    u32 was = svcGetCurrentProcessorNumber();
    if (core < 0 || core > 3 || !(m & (1ULL << core))) {
        log_printf("threads: %s stays on core %u (core %d isn't the app's - cores 0x%llx)", who, was, core, (unsigned long long)m);
        return false;
    }
    Result rc = svcSetThreadCoreMask(CUR_THREAD_HANDLE, core, 1u << core);
    if (R_FAILED(rc)) { log_printf("threads: %s couldn't move to core %d (0x%x), stays on %u", who, core, rc, was); return false; }
    svcSleepThread(0);                               // (moves at the next schedule)
    log_printf("threads: %s on core %d (was %u)", who, core, was);
    return true;
}

// ---------------------------------------------------------------- sound (audout)
// SDL's Switch sound thread sat on core 0 with everything else; under a heavy picture it
// starved, and once starved it never came back (Switch 56c7426, 382fe35). This one has core 2
// and a priority above the app's, and if the service stops answering it starts it again.

#define A_NBUF 3
static Thread a_th;
static volatile int a_quit, a_stall_ms, a_running;
static void (*a_cb)(void*, unsigned char*, int);
static int a_frames;
static AudioOutBuffer a_bufs[A_NBUF];
static void* a_mem[A_NBUF];
static size_t a_size;

static bool a_open(void) {
    Result rc = audoutInitialize();
    if (R_FAILED(rc)) { log_printf("sound: audout didn't start (0x%x)", rc); return false; }
    rc = audoutStartAudioOut();
    if (R_FAILED(rc)) { log_printf("sound: audout didn't play (0x%x)", rc); audoutExit(); return false; }
    for (int i = 0; i < A_NBUF; i++) {             // a short run of silence to start
        memset(a_mem[i], 0, a_size);
        memset(&a_bufs[i], 0, sizeof(a_bufs[i]));
        a_bufs[i].buffer = a_mem[i];
        a_bufs[i].buffer_size = a_size;
        a_bufs[i].data_size = (u64)a_frames * 4;
        a_bufs[i].data_offset = 0;
        audoutAppendAudioOutBuffer(&a_bufs[i]);
    }
    return true;
}
static void a_close(void) { audoutStopAudioOut(); audoutExit(); }

static void a_main(void* arg) {
    (void)arg;
    int quiet = 0, reopen = 0;
    bool open = true;
    while (!a_quit) {
        if (!open) {
            svcSleepThread(250000000ULL);
            open = a_open();
            if (open) log_printf("sound: the sound service restarted (%d)", ++reopen);
            continue;
        }
        AudioOutBuffer* rel = NULL; u32 n = 0;
        Result rc = audoutWaitPlayFinish(&rel, &n, 200000000ULL);   // 200 ms
        if (a_stall_ms) { int ms = a_stall_ms; a_stall_ms = 0; log_printf("test: sound thread sleeping %d ms", ms); svcSleepThread((u64)ms * 1000000ULL); }
        if (R_FAILED(rc) || !rel || !n) {
            // Nothing finished in 200 ms (three buffers are 64 ms): the service is stuck. Two
            // seconds of that and it's closed and started again (the player plays on meanwhile).
            if (++quiet >= 10) {
                log_printf("sound: the sound service stopped answering (0x%x) - starting it again", rc);
                a_close(); open = false; quiet = 0;
            }
            continue;
        }
        quiet = 0;
        while (rel && n) {
            a_cb(NULL, (unsigned char*)rel->buffer, a_frames * 4);
            rel->data_size = (u64)a_frames * 4;
            if (R_FAILED(audoutAppendAudioOutBuffer(rel))) { log_printf("sound: a buffer wasn't taken - starting the service again"); a_close(); open = false; break; }
            rel = NULL; n = 0;
            if (R_FAILED(audoutGetReleasedAudioOutBuffer(&rel, &n))) break;
        }
    }
    if (open) a_close();
}

bool plat_audio_start(void (*cb)(void*, unsigned char*, int), int rate, int frames, double* lat_ms) {
    if (rate != 48000) return false;                 // (the service's own rate; no resampling here)
    a_cb = cb; a_frames = frames;
    a_size = ((size_t)frames * 4 + 0xfff) & ~(size_t)0xfff;
    for (int i = 0; i < A_NBUF; i++) if (!(a_mem[i] = memalign(0x1000, a_size))) return false;
    if (!a_open()) return false;
    if (audoutGetSampleRate() != 48000 || audoutGetChannelCount() != 2 || audoutGetPcmFormat() != PcmFormat_Int16) {
        log_printf("sound: audout is %u Hz, %u channels, format %d - using SDL's sound instead", audoutGetSampleRate(), audoutGetChannelCount(), (int)audoutGetPcmFormat());
        a_close(); return false;
    }
    u64 m = core_mask();
    int core = (m & 4) ? 2 : (m & 2) ? 1 : -2;
    a_quit = 0;
    Result rc = threadCreate(&a_th, a_main, NULL, NULL, 0x8000, 0x20, core);   // 0x20: ahead of the app (0x2C) and its helpers (0x3B)
    if (R_FAILED(rc)) { log_printf("sound: no sound thread (0x%x)", rc); a_close(); return false; }
    if (R_FAILED(threadStart(&a_th))) { threadClose(&a_th); a_close(); return false; }
    a_running = 1;
    if (lat_ms) *lat_ms = 1000.0 * frames * (A_NBUF - 1) / rate;
    log_printf("sound: own output (audout), %d buffers of %d frames, priority 0x20, core %d", A_NBUF, frames, core);
    return true;
}
void plat_audio_stop(void) {
    if (!a_running) return;
    a_quit = 1;
    // (a stuck sound service mustn't keep the app from closing: wait a second at most)
    if (R_SUCCEEDED(waitSingleHandle(a_th.handle, 1000000000ULL))) threadClose(&a_th);
    else log_printf("sound: the sound thread didn't stop - leaving it");
    a_running = 0;
}
void plat_audio_test_stall(int ms) { a_stall_ms = ms; }
#endif
