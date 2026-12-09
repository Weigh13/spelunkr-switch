// Captions (3DS parity): a background worker finds the subtitle file that goes with
// the tape on screen (archive.org item file list -> core/captions.h caps_pick),
// downloads and parses it. The main thread asks for the line at a moment of the tape.
#include "subs.h"
#include "captions.h"
#include "http.h"
#include "log.h"
#include <SDL.h>
#include <stdio.h>
#include <string.h>

static SDL_Thread* th;
static SDL_mutex* lk;
static SDL_cond* cv;
static volatile int quit;
static char ca[700];
static char want_url[600];          // the tape URL asked for ("" = none / captions off)
static char have_url[600];          // what `caps` holds (or found nothing for)
static Caps caps;
static char status[80];
#define NONE_MAX 64
static char none[NONE_MAX][600];    // tapes without a subtitle file (asked this session)
static int none_n;

static bool known_none(const char* url) {
    for (int i = 0; i < none_n; i++) if (!strcmp(none[i], url)) return true;
    return false;
}

// archive.org's item for a tape URL. Tests: SPK_CAPS_URL=http://host/ serves
// metadata/test/files and download/test/<file> for tapes at http://host/tapes/<file>.
static bool split(const char* url, char* id, size_t idn, char* file, size_t fn, char* base, size_t bn) {
    if (!caps_split_url(url, id, idn, file, fn)) { snprintf(base, bn, "https://archive.org/"); return true; }
    const char* t = getenv("SPK_CAPS_URL");
    const char* s = strrchr(url, '/');
    if (!t || !t[0] || !s || !strstr(url, "/tapes/")) return false;
    snprintf(base, bn, "%s", t);
    snprintf(id, idn, "test");
    snprintf(file, fn, "%s", s + 1);
    return true;
}

static void load(Http* h, const char* url) {
    char id[200], file[512], base[200], pick[512], path[1600], u[2000];
    Caps c; memset(&c, 0, sizeof(c));
    const char* why = "no subtitle file";
    if (!split(url, id, sizeof(id), file, sizeof(file), base, sizeof(base))) why = "not an archive.org tape";
    else {
        char* body = NULL; size_t len = 0;
        snprintf(u, sizeof(u), "%smetadata/%s/files", base, id);
        int st = http_get(h, u, &body, &len, 4u << 20);
        if (st < 200 || st >= 300 || !body) why = "file list unavailable";
        else if (caps_pick(body, file, pick, sizeof(pick))) {
            free(body); body = NULL;
            caps_url_path(pick, path, sizeof(path));
            snprintf(u, sizeof(u), "%sdownload/%s/%s", base, id, path);
            st = http_get(h, u, &body, &len, 8u << 20);
            if (st >= 200 && st < 300 && body && caps_parse(body, len, &c)) why = NULL;
            else why = "subtitle file unreadable";
            if (!why) log_printf("captions: %d lines from %s", c.n, pick);
        }
        free(body);
    }
    if (why) log_printf("captions: none for this tape (%s)", why);
    SDL_LockMutex(lk);
    if (!strcmp(want_url, url)) {
        caps_free(&caps);
        caps = c;
        snprintf(have_url, sizeof(have_url), "%s", url);
        snprintf(status, sizeof(status), "%s", why ? "No captions for this tape" : "");
        if (why && !strstr(why, "unavailable")) {               // (a network failure may work next time)
            if (none_n == NONE_MAX) { memmove(none[0], none[1], sizeof(none[0]) * (NONE_MAX - 1)); none_n--; }
            snprintf(none[none_n++], sizeof(none[0]), "%s", url);
        }
    } else caps_free(&c);                                       // the tape changed meanwhile
    SDL_UnlockMutex(lk);
}

static int worker(void* unused) {
    (void)unused;
    Http* h = http_new(ca[0] ? ca : NULL);
    if (h) http_set_cancel(h, &quit);
    char url[600];
    while (!quit) {
        SDL_LockMutex(lk);
        while (!quit && (!want_url[0] || !strcmp(want_url, have_url))) SDL_CondWaitTimeout(cv, lk, 1000);
        snprintf(url, sizeof(url), "%s", want_url);
        SDL_UnlockMutex(lk);
        if (quit || !h) break;
        if (known_none(url)) {
            SDL_LockMutex(lk);
            if (!strcmp(want_url, url)) { caps_free(&caps); snprintf(have_url, sizeof(have_url), "%s", url); snprintf(status, sizeof(status), "No captions for this tape"); }
            SDL_UnlockMutex(lk);
            continue;
        }
        SDL_LockMutex(lk);
        snprintf(status, sizeof(status), "Looking for captions...");
        SDL_UnlockMutex(lk);
        load(h, url);
    }
    http_free(h);
    return 0;
}

void subs_start(const char* ca_path) {
    snprintf(ca, sizeof(ca), "%s", ca_path ? ca_path : "");
    lk = SDL_CreateMutex();
    cv = SDL_CreateCond();
    if (lk && cv) th = SDL_CreateThread(worker, "captions", NULL);
}

void subs_stop(void) {
    if (!th) return;
    quit = 1;
    SDL_LockMutex(lk); SDL_CondSignal(cv); SDL_UnlockMutex(lk);
    SDL_WaitThread(th, NULL);
    th = NULL;
    caps_free(&caps);
}

void subs_set_tape(const char* url) {
    if (!lk) return;
    SDL_LockMutex(lk);
    if (strcmp(want_url, url ? url : "")) {
        snprintf(want_url, sizeof(want_url), "%s", url ? url : "");
        if (strcmp(have_url, want_url)) status[0] = 0;
        SDL_CondSignal(cv);
    }
    SDL_UnlockMutex(lk);
}

bool subs_line(double tape_ms, char* out, size_t n, char* st, size_t stn) {
    out[0] = 0;
    if (!lk) return false;
    SDL_LockMutex(lk);
    if (st) snprintf(st, stn, "%s", status);
    const char* t = strcmp(have_url, want_url) ? NULL : caps_at(&caps, tape_ms);
    if (t) snprintf(out, n, "%s", t);
    SDL_UnlockMutex(lk);
    return out[0] != 0;
}
