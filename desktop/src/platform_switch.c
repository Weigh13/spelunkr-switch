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

// ---------------------------------------------------------------- crashes
// A crash used to leave nothing behind but the console's "closed because of an error" (Switch
// 322cc50: docking after a sleep). libnx hands CPU exceptions to this: it writes where it happened
// (offsets into the app - the build's symbols in romfs:/syms.txt turn them into function names at
// the next start) and the code addresses on the stack, then ends the app.
#include <fcntl.h>
#include <unistd.h>
u32 __nx_exception_ignoredebug = 1;
u8 __nx_exception_stack[0x4000] __attribute__((aligned(16)));
u64 __nx_exception_stack_size = sizeof(__nx_exception_stack);
extern char __start__[];
static const char* CRASH_FILE = "sdmc:/switch/spelunkr/crash.txt";
static int hx(char* o, u64 v) {                     // (no printf in here: its locks may be the crashed thread's)
    static const char D[] = "0123456789abcdef";
    char t[17]; int n = 0;
    do { t[n++] = D[v & 15]; v >>= 4; } while (v && n < 16);
    for (int i = 0; i < n; i++) o[i] = t[n - 1 - i];
    return n;
}
static int put(char* o, const char* s) { int n = 0; while (s[n]) { o[n] = s[n]; n++; } return n; }
static int addr(char* o, u64 v, u64 base, u64 end) {   // an offset into the app, or "abs:<address>" outside it
    if (v >= base && v < end) return hx(o, v - base);
    int n = put(o, "abs:");
    return n + hx(o + n, v);
}
void __libnx_exception_handler(ThreadExceptionDump* ctx) {
    static char b[2048];
    u64 base = (u64)(uintptr_t)__start__, text_end = base + 0x8000000;
    MemoryInfo mi; u32 pi;
    if (R_SUCCEEDED(svcQueryMemory(&mi, &pi, base)) && mi.addr == base) text_end = base + mi.size;
    int n = 0;
    n += put(b + n, "desc 0x"); n += hx(b + n, ctx->error_desc);
    n += put(b + n, " pc "); n += addr(b + n, ctx->pc.x, base, text_end);
    n += put(b + n, " lr "); n += addr(b + n, ctx->lr.x, base, text_end);
    n += put(b + n, " far "); n += hx(b + n, ctx->far.x);
    n += put(b + n, " esr 0x"); n += hx(b + n, ctx->esr);
    n += put(b + n, "\nstack");
    u64 sp = ctx->sp.x, top = sp + 0x4000;
    if (R_SUCCEEDED(svcQueryMemory(&mi, &pi, sp)) && mi.addr + mi.size < top) top = mi.addr + mi.size;
    int found = 0;
    for (u64 a = sp & ~7ULL; a + 8 <= top && found < 24 && n < (int)sizeof(b) - 40; a += 8) {
        u64 v = *(volatile u64*)(uintptr_t)a;
        if (v > base + 0x100 && v < text_end && !(v & 3)) { b[n++] = ' '; n += hx(b + n, v - base); found++; }
    }
    b[n++] = '\n';
    int fd = open(CRASH_FILE, O_WRONLY | O_CREAT | O_TRUNC, 0644);
    if (fd >= 0) { write(fd, b, (size_t)n); close(fd); }
    svcExitProcess();
}

// The last run's crash, if there was one, with function names from romfs:/syms.txt (then
// moved aside to crash-last.txt). Empty if there wasn't.
static void sym_name(unsigned long long off, char* out, size_t n) {
    snprintf(out, n, "0x%llx", off);
    FILE* f = fopen("romfs:/syms.txt", "r");
    if (!f) return;
    char line[200], best[160] = ""; unsigned long long best_a = 0;
    while (fgets(line, sizeof(line), f)) {
        unsigned long long a; char nm[160];
        if (sscanf(line, "%llx %159s", &a, nm) != 2) continue;
        if (a > off) break;                          // (sorted by address)
        best_a = a; snprintf(best, sizeof(best), "%s", nm);
    }
    fclose(f);
    if (best[0]) snprintf(out, n, "%s+0x%llx", best, off - best_a);
}
void plat_last_crash(char* out, size_t n) {
    out[0] = 0;
    FILE* f = fopen(CRASH_FILE, "r");
    if (!f) return;
    char l1[300] = "", l2[600] = "";
    if (!fgets(l1, sizeof(l1), f)) l1[0] = 0;
    if (!fgets(l2, sizeof(l2), f)) l2[0] = 0;
    fclose(f);
    char old[80]; snprintf(old, sizeof(old), "%s", "sdmc:/switch/spelunkr/crash-last.txt");
    remove(old); rename(CRASH_FILE, old);
    unsigned desc = 0; unsigned long long pc = 0, lr = 0, far_ = 0, esr = 0;
    char spc[200], slr[200];
    if (sscanf(l1, "desc 0x%x pc %llx lr %llx far %llx esr 0x%llx", &desc, &pc, &lr, &far_, &esr) == 5) {
        sym_name(pc, spc, sizeof(spc)); sym_name(lr, slr, sizeof(slr));
        size_t k = (size_t)snprintf(out, n, "error 0x%x at %s, called from %s (address 0x%llx, esr 0x%llx); on the stack:", desc, spc, slr, far_, esr);
        char* p = l2; int count = 0;
        while (k + 1 < n && count < 12 && (p = strchr(p, ' '))) {
            unsigned long long a; p++;
            if (sscanf(p, "%llx", &a) != 1) break;
            char nm[200]; sym_name(a, nm, sizeof(nm));
            k += (size_t)snprintf(out + k, n - k, " %s", nm);
            if (k >= n) { out[n - 1] = 0; break; }
            count++;
        }
    } else snprintf(out, n, "%.*s", (int)(n - 1), l1);   // (the PC or LR was outside the app: as written)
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
