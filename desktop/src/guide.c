#include "guide.h"
#include "mine.h"
#include "spelunkr.h"
#include "engine.h"
#include "http.h"
#include "log.h"
#include <SDL.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <time.h>

#define REFRESH_MS (5 * 60 * 1000)        // timetable.json changes every few minutes
#define SPAN_BACK_MS (3 * 3600 * 1000.0)   // keep programmes from 3 h ago...
#define SPAN_AHEAD_MS (30 * 3600 * 1000.0) // ...to 30 h ahead

static GuideConfig cfg;
static char *s_glue, *s_js;
static char s_data[200], s_fallback[200], s_cache[400], s_ca[400];
static SDL_Thread* th;
static SDL_mutex* lk;
static volatile int quit;
static volatile int want_refresh;
static GuideData* shared;                  // the latest snapshot (under lk)
static volatile double offset_ms;          // spelunkr time - local unix time
static char status[160];
static volatile int net_state = -1;        // guide_online()
static char seen_path[600];
static char events[8][200]; static int ev_head, ev_n;   // (under lk)
// Live viewer counts by channel id (live.json), kept apart from the snapshot so a rebuild keeps them.
static struct { char id[48]; int n; } live[GUIDE_MAX_CHANNELS]; static int nlive;
// A program in the guide looked up as a full tune (to keep it in one of my channels from the
// guide): asked by the main thread, answered by the worker, which has the schedules' engine.
static struct { volatile int state; char id[48]; double at; SpkTune t; } tq;   // state: 0 idle, 1 asked, 2 found, 3 failed


static int64_t unix_ms(void) { struct timespec ts; timespec_get(&ts, TIME_UTC); return (int64_t)ts.tv_sec * 1000 + ts.tv_nsec / 1000000; }
double guide_now_ms(void) { return (double)unix_ms() + offset_ms; }
const char* guide_status(void) { return status; }

int guide_online(void) { return net_state; }
void guide_set_seen_file(const char* path) { snprintf(seen_path, sizeof(seen_path), "%s", path ? path : ""); }
static void post_event(const char* s) {
    SDL_LockMutex(lk);
    if (ev_n < 8) { snprintf(events[(ev_head + ev_n) % 8], sizeof(events[0]), "%s", s); ev_n++; }
    SDL_UnlockMutex(lk);
}
bool guide_take_event(char* out, size_t n) {
    bool got = false;
    SDL_LockMutex(lk);
    if (ev_n) { snprintf(out, n, "%s", events[ev_head]); ev_head = (ev_head + 1) % 8; ev_n--; got = true; }
    SDL_UnlockMutex(lk);
    return got;
}
static void apply_live(GuideData* g) {
    for (int i = 0; i < g->nch; i++) {
        g->ch[i].watching = 0;
        for (int k = 0; k < nlive; k++) if (!strcmp(live[k].id, g->ch[i].id)) { g->ch[i].watching = live[k].n; break; }
    }
}
// New channels since last time (channels-seen file; the first run only records them).
static void check_new_channels(const GuideData* g) {
    if (!seen_path[0] || !g->nch) return;
    FILE* f = fopen(seen_path, "rb");
    bool first = !f;
    static char known[8192]; size_t kl = 0;
    if (f) { kl = fread(known, 1, sizeof(known) - 1, f); fclose(f); }
    known[kl] = 0;
    int added = 0;
    for (int i = 0; i < g->nch; i++) {
        const GuideChannel* c = &g->ch[i];
        if (!strncmp(c->id, "my-", 3)) continue;                 // (my channels aren't news)
        char needle[64]; snprintf(needle, sizeof(needle), "\n%s\n", c->id);
        char hay[8200]; snprintf(hay, sizeof(hay), "\n%s", known);
        if (strstr(hay, needle)) continue;
        added++;
        if (!first) {
            char msg[200];
            if (c->dial[0]) snprintf(msg, sizeof(msg), "NEW CHANNEL: CH %s %s has joined the lineup - tune in!", c->dial, c->name);
            else snprintf(msg, sizeof(msg), "NEW CHANNEL: %s has joined the lineup - tune in!", c->name);
            post_event(msg);
        }
    }
    if (!added) return;
    log_printf("channels: %d new%s", added, first ? " (first run: noted, not announced)" : "");
    f = fopen(seen_path, "wb");
    if (!f) return;
    for (int i = 0; i < g->nch; i++) if (strncmp(g->ch[i].id, "my-", 3)) fprintf(f, "%s\n", g->ch[i].id);
    fclose(f);
}
// data.spelunkr.tv/live.json -> viewer counts; also our view of the network.
static void fetch_live(Http* h, Engine* js, GuideData* g, uint32_t* version) {
    static int fails;
    char url[300], *body = NULL; size_t len = 0;
    snprintf(url, sizeof(url), "%slive.json", s_data);
    int st = http_get(h, url, &body, &len, 1u << 20);
    if (st >= 200 && st < 300 && body) {
        char* lines = engine_call(js, "liveLines", "s", body);
        if (lines) {
            nlive = 0;
            char* save = NULL;
            for (char* l = strtok_r(lines, "\n", &save); l && nlive < GUIDE_MAX_CHANNELS; l = strtok_r(NULL, "\n", &save)) {
                char* tab = strchr(l, '\t'); if (!tab) continue;
                *tab = 0;
                snprintf(live[nlive].id, sizeof(live[0].id), "%s", l); live[nlive].n = atoi(tab + 1); nlive++;
            }
            free(lines);
            if (g->nch) {
                apply_live(g);
                g->version = ++*version;
                SDL_LockMutex(lk); memcpy(shared, g, sizeof(GuideData)); SDL_UnlockMutex(lk);
            }
        }
        if (net_state != 1) log_printf("net: online (live.json HTTP %d)", st);
        net_state = 1; fails = 0;
    } else if (st <= 0) {                                         // no answer at all: maybe offline
        if (++fails >= 2 && net_state != 0) { net_state = 0; log_printf("net: offline (live.json: %s)", http_error(h)); }
    }
    free(body);
}

static void set_status(const char* s) { SDL_LockMutex(lk); snprintf(status, sizeof(status), "%s", s); SDL_UnlockMutex(lk); }

static char* read_file(const char* path, size_t* len) {
    FILE* f = fopen(path, "rb");
    if (!f) return NULL;
    fseek(f, 0, SEEK_END);
    long n = ftell(f);
    rewind(f);
    char* b = n > 0 ? malloc((size_t)n + 1) : NULL;
    if (b && fread(b, 1, (size_t)n, f) != (size_t)n) { free(b); b = NULL; }
    if (b) { b[n] = 0; if (len) *len = (size_t)n; }
    fclose(f);
    return b;
}

// Guide files are named by their content (a hash), so a cached copy never goes stale.
static char* fetch_guide_file(Http* h, const char* path) {
    char cp[700];
    snprintf(cp, sizeof(cp), "%s/", s_cache);
    size_t k = strlen(cp);
    for (const char* p = path; *p && k + 1 < sizeof(cp); p++) cp[k++] = (*p == '/') ? '_' : *p;
    cp[k] = 0;
    char* text = s_cache[0] ? read_file(cp, NULL) : NULL;
    if (text) { log_printf("guide: %s (cached)", path); return text; }
    const char* bases[2] = { s_data, s_fallback };
    for (int i = 0; i < 2 && !text; i++) {
        if (!bases[i][0]) continue;
        char url[500];
        snprintf(url, sizeof(url), "%s%s", bases[i], path);
        size_t len = 0;
        int st = http_get(h, url, &text, &len, 16u << 20);
        if (st < 200 || st >= 300) { free(text); text = NULL; continue; }
        log_printf("guide: %s (%.0f KB downloaded)", path, len / 1024.0);
        if (s_cache[0]) {
            FILE* f = fopen(cp, "wb");
            if (f) { fwrite(text, 1, len, f); fclose(f); }
        }
    }
    return text;
}

static int cmp_entry(const void* a, const void* b) {
    const GuideEntry* x = a; const GuideEntry* y = b;
    return x->start_ms < y->start_ms ? -1 : x->start_ms > y->start_ms;
}

static void unescape(char* dst, size_t n, const char* src) {
    size_t w = 0;
    for (size_t r = 0; src[r] && w + 1 < n; r++) {
        if (src[r] == '\\' && src[r + 1] == 'n') { dst[w++] = ' '; r++; }
        else dst[w++] = src[r];
    }
    dst[w] = 0;
}

// Builds a snapshot from the lineup and the staged guide files.
static void build_snapshot(Spelunkr* spk, Engine* js, GuideData* g, double now) {
    memset(g, 0, sizeof(*g));
    g->nch = spk_channel_count(spk);
    if (g->nch > GUIDE_MAX_CHANNELS) g->nch = GUIDE_MAX_CHANNELS;
    for (int i = 0; i < g->nch; i++) {
        const SpkChannel* c = spk_channel(spk, i);
        GuideChannel* d = &g->ch[i];
        snprintf(d->id, sizeof(d->id), "%s", c->id);
        snprintf(d->dial, sizeof(d->dial), "%s", c->dial);
        snprintf(d->name, sizeof(d->name), "%s", c->name);
        snprintf(d->color, sizeof(d->color), "%s", c->color);
        snprintf(d->desc, sizeof(d->desc), "%s", c->description);
    }
    g->from_ms = now - SPAN_BACK_MS;
    g->to_ms = now + SPAN_AHEAD_MS;
    char* lines = engine_call(js, "guideDump", "dd", g->from_ms, g->to_ms);
    if (!lines) { log_printf("guide: dump failed (%s)", engine_error(js)); return; }
    // Pass 1: parse into a temporary list with the channel index.
    typedef struct { int ch; GuideEntry e; } Tmp;
    Tmp* tmp = malloc(sizeof(Tmp) * GUIDE_MAX_ENTRIES);
    int nt = 0;
    char* save = NULL;
    for (char* l = strtok_r(lines, "\n", &save); l && tmp && nt < GUIDE_MAX_ENTRIES; l = strtok_r(NULL, "\n", &save)) {
        char* f[5] = { 0 };
        int nf = 0;
        f[nf++] = l;
        for (char* c = l; *c && nf < 5; c++) if (*c == '\t') { *c = 0; f[nf++] = c + 1; }
        if (nf < 5) continue;
        int ch = guide_find_channel(g, f[0]);
        if (ch < 0) continue;
        tmp[nt].ch = ch;
        tmp[nt].e.start_ms = atof(f[1]);
        tmp[nt].e.len_ms = atof(f[2]);
        unescape(tmp[nt].e.title, sizeof(tmp[nt].e.title), f[3]);
        unescape(tmp[nt].e.year, sizeof(tmp[nt].e.year), f[4]);
        nt++;
    }
    free(lines);
    // Pass 2: group by channel (lineup order), sorted by start.
    for (int c = 0; c < g->nch && tmp; c++) {
        g->ch[c].first = g->nent;
        for (int i = 0; i < nt; i++) if (tmp[i].ch == c && g->nent < GUIDE_MAX_ENTRIES) g->ent[g->nent++] = tmp[i].e;
        g->ch[c].count = g->nent - g->ch[c].first;
        qsort(&g->ent[g->ch[c].first], (size_t)g->ch[c].count, sizeof(GuideEntry), cmp_entry);
    }
    free(tmp);
}

static int worker(void* arg) {
    (void)arg;
    Http* h = http_new(s_ca[0] ? s_ca : NULL);
    Engine* js = engine_create(s_js, s_glue);
    Spelunkr* spk = (h && js && !engine_failed(js)) ? spk_new(h, js, s_data, s_fallback, s_cache[0] ? s_cache : NULL, unix_ms) : NULL;
    if (h) http_set_cancel(h, &quit);
    if (!spk) { log_printf("guide: couldn't start (%s)", js ? engine_error(js) : "no engine"); set_status("The guide couldn't start."); }
    GuideData* g = calloc(1, sizeof(GuideData));
    uint32_t version = 0, mine_v = 0;
    uint64_t next = 0;
    int fails = 0;                                         // lineup loads failed in a row
    while (!quit && spk && g) {
        uint64_t t = SDL_GetTicks64();
        if (mine_version() != mine_v) {                    // my channels changed: the script gets the new list
            mine_v = mine_version();
            char* mj = mine_json(guide_now_ms()); free(engine_call(js, "setMine", "s", mj)); free(mj);
            want_refresh = 1;
        }
        if (t >= next || want_refresh) {
            want_refresh = 0;
            if (spk_load_lineup(spk, REFRESH_MS) == 0) {
                double now = spk_now_ms(spk);
                offset_ms = now - (double)unix_ms();
                free(engine_call(js, "setNow", "d", now));
                char* paths = engine_call(js, "guidePaths", "d", now);
                int missing = 0;
                for (char* p = paths ? strchr(paths, '"') : NULL; p && !quit; p = strchr(p, '"')) {
                    char* q = strchr(p + 1, '"');
                    if (!q) break;
                    *q = 0;
                    const char* path = p + 1;
                    char* have = engine_call(js, "guideHave", "s", path);
                    if (!have || !have[0]) {
                        char* text = fetch_guide_file(h, path);
                        if (text) {
                            char* ok = engine_call(js, "stage", "ss", path, text);
                            if (!ok) log_printf("guide: %s: %s", path, engine_error(js));
                            free(ok);
                            free(text);
                        } else missing++;
                    }
                    free(have);
                    p = q + 1;
                }
                free(paths);
                engine_gc(js);
                build_snapshot(spk, js, g, now);
                apply_live(g);
                check_new_channels(g);
                g->version = ++version;
                SDL_LockMutex(lk);
                memcpy(shared, g, sizeof(GuideData));
                snprintf(status, sizeof(status), "%s", missing ? "Some guide listings couldn't be loaded." : "");
                SDL_UnlockMutex(lk);
                log_printf("guide: %d channels, %d programmes%s", g->nch, g->nent, missing ? " (some files missing)" : "");
                next = t + REFRESH_MS;
                fails = 0;
            } else {
                // Back off while it keeps failing (5 s, 10 s, 20 s ... 2 min), like the 3DS; reset on success.
                uint64_t wait = 5000ull << (fails < 5 ? fails : 5);
                if (wait > 120000) wait = 120000;
                if (fails < 5) fails++;
                if (fails >= 2 && net_state != 0) { net_state = 0; log_printf("net: offline (lineup: %s)", spk_error(spk)); }
                log_printf("guide: lineup unavailable (%s) - retrying in %d s", spk_error(spk), (int)(wait / 1000));
                set_status("Waiting for the network...");
                next = t + wait;
            }
        }
        static uint64_t live_at;
        if (t >= live_at) {                       // viewer counts every minute (every 10 s while offline)
            fetch_live(h, js, g, &version);
            live_at = t + (net_state == 0 ? 10000 : 60000);
        }
        if (tq.state == 1) {
            char id[48]; double at;
            SDL_LockMutex(lk); snprintf(id, sizeof(id), "%s", tq.id); at = tq.at; SDL_UnlockMutex(lk);
            SpkTune t;
            int ok = spk_load_channel(spk, id) == 0 && spk_tune(spk, id, at, &t) == 0;
            if (!ok) log_printf("guide: couldn't look up %s at %.0f (%s)", id, at, spk_error(spk));
            spk_unload_channel(spk, id);
            SDL_LockMutex(lk);
            if (ok) tq.t = t;
            if (tq.state == 1 && !strcmp(tq.id, id)) tq.state = ok ? 2 : 3;
            SDL_UnlockMutex(lk);
        }
        SDL_Delay(100);
    }
    free(g);
    spk_free(spk);
    engine_destroy(js);
    http_free(h);
    return 0;
}

void guide_start(const GuideConfig* c) {
    cfg = *c;
    s_glue = strdup(c->glue_js ? c->glue_js : "");
    s_js = strdup(c->guide_js ? c->guide_js : "");
    snprintf(s_data, sizeof(s_data), "%s", c->data_base ? c->data_base : "");
    snprintf(s_fallback, sizeof(s_fallback), "%s", c->fallback ? c->fallback : "");
    snprintf(s_cache, sizeof(s_cache), "%s", c->cache_dir ? c->cache_dir : "");
    snprintf(s_ca, sizeof(s_ca), "%s", c->ca_path ? c->ca_path : "");
    lk = SDL_CreateMutex();
    shared = calloc(1, sizeof(GuideData));
    th = SDL_CreateThread(worker, "guide", NULL);
}

void guide_stop(void) {
    quit = 1;
    if (th) SDL_WaitThread(th, NULL);
    th = NULL;
    free(shared); shared = NULL;
}

void guide_refresh(void) { want_refresh = 1; }

bool guide_snapshot(GuideData* out) {
    bool copied = false;
    SDL_LockMutex(lk);
    if (shared && shared->version != out->version) { memcpy(out, shared, sizeof(GuideData)); copied = true; }
    SDL_UnlockMutex(lk);
    return copied;
}

int guide_find_channel(const GuideData* g, const char* id) {
    for (int i = 0; i < g->nch; i++) if (!strcmp(g->ch[i].id, id)) return i;
    return -1;
}

const GuideEntry* guide_entry_at(const GuideData* g, int ch, double t) {
    if (ch < 0 || ch >= g->nch) return NULL;
    const GuideChannel* c = &g->ch[ch];
    for (int i = 0; i < c->count; i++) {
        const GuideEntry* e = &g->ent[c->first + i];
        if (t >= e->start_ms && t < e->start_ms + e->len_ms) return e;
    }
    return NULL;
}

const GuideEntry* guide_prev_before(const GuideData* g, int ch, double t) {
    if (ch < 0 || ch >= g->nch) return NULL;
    const GuideChannel* c = &g->ch[ch];
    const GuideEntry* best = NULL;
    for (int i = 0; i < c->count; i++) if (g->ent[c->first + i].start_ms < t) best = &g->ent[c->first + i];
    return best;
}

const GuideEntry* guide_next_after(const GuideData* g, int ch, double t) {
    if (ch < 0 || ch >= g->nch) return NULL;
    const GuideChannel* c = &g->ch[ch];
    for (int i = 0; i < c->count; i++) if (g->ent[c->first + i].start_ms > t) return &g->ent[c->first + i];
    return NULL;
}

void guide_request_tune(const char* id, double at_ms) {
    SDL_LockMutex(lk);
    snprintf(tq.id, sizeof(tq.id), "%s", id); tq.at = at_ms; tq.state = 1;
    SDL_UnlockMutex(lk);
}
int guide_tune_result(SpkTune* out) {
    int r = -1;
    SDL_LockMutex(lk);
    if (tq.state == 2) { *out = tq.t; r = 1; tq.state = 0; }
    else if (tq.state == 3) { r = 0; tq.state = 0; }
    else if (tq.state == 0) r = -2;
    SDL_UnlockMutex(lk);
    return r;
}
