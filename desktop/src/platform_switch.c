// Switch-only start-up and shut-down (libnx). Kept apart from main.c so libnx's
// type names (Event, Thread, Mutex...) never meet the app's.
#ifdef __SWITCH__
#include <switch.h>
#include <stdio.h>
#include <stdlib.h>
#include <time.h>
#include "platform.h"

// devkitA64's newlib declares C11 timespec_get() but doesn't ship it.
int timespec_get(struct timespec* ts, int base) {
    if (base != TIME_UTC || clock_gettime(CLOCK_REALTIME, ts) != 0) return 0;
    return base;
}

static void plat_exit(void) {
    appletSetMediaPlaybackState(false);
    socketExit();
    romfsExit();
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
    atexit(plat_exit);
}
bool plat_handheld(void) { return appletGetOperationMode() == AppletOperationMode_Handheld; }
#endif
