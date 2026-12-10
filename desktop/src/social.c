// Chat and reactions worker (see social.h). Same requests and parsing as the 3DS
// app (3ds/source/main.c worker + romfs/glue.js), on its own thread with its own
// connection and JS engine, so it never slows the picture or the guide.
#include "social.h"
#include "spelunkr.h"
#include "engine.h"
#include "http.h"
#include "log.h"
#include <SDL.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <time.h>

#define WIDGETBOT_URL "https://stonks.widgetbot.io/api/graphql"
static const char* WIDGETBOT = WIDGETBOT_URL;   // (tests: SPK_CHAT_URL points it at the stand-in host)
#define CHAT_EVERY_MS 6000
#define REACT_EVERY_MS 60000
#define MAX_REACTIONS 5000

const char* const SOCIAL_REACT_IDS[SOCIAL_REACTIONS] = { "laugh", "skull", "shocked", "fire", "question", "sad", "heart" };

static SDL_Thread* th;
static SDL_mutex* lk;
static volatile int quit;
static char *s_glue, *s_rooms;
static char s_data[200], s_fallback[200], s_cache[400], s_ca[400];

// Shared state (under lk)
static char want_channel[48], want_tape[220];
static bool chat_open;
static ChatMsg chat[SOCIAL_MAX_CHAT];
static int chat_n;
static char chat_for[48], chat_status[96];
static uint32_t chat_version;
static volatile int chat_poke;                     // fetch now (channel changed / chat opened)
static char rx_key[220];
static Reaction* rx;                               // MAX_REACTIONS
static int rx_n;
typedef struct { char key[220]; double t; int which; } Pending;
static Pending q[16];
static int q_n;

static int64_t unix_ms(void) { struct timespec ts; timespec_get(&ts, TIME_UTC); return (int64_t)ts.tv_sec * 1000 + ts.tv_nsec / 1000000; }

static char* field(char** p) {                     // tab-separated
    char* s = *p; char* t = strchr(s, '\t');
    if (t) { *t = 0; *p = t + 1; } else *p = s + strlen(s);
    return s;
}
static void unesc(char* dst, size_t n, const char* src) {
    size_t w = 0;
    for (size_t r = 0; src[r] && w + 1 < n; r++) {
        if (src[r] == '\\' && src[r + 1] == 'n') { dst[w++] = ' '; r++; }
        else dst[w++] = src[r];
    }
    dst[w] = 0;
}
static int react_index(const char* e) {
    for (int i = 0; i < SOCIAL_REACTIONS; i++) if (!strcmp(e, SOCIAL_REACT_IDS[i])) return i;
    return -1;
}

static bool fetch_chat(Http* h, Engine* e, Spelunkr* spk, const char* cid) {
    static uint64_t last_rooms;
    static int rooms_loaded;
    uint64_t now = SDL_GetTicks64();
    if (!rooms_loaded && s_rooms) { free(engine_call(e, "setChatRooms", "s", s_rooms)); rooms_loaded = 1; }
    // Rooms from the Discord server's channel list: once, and again (at most every
    // 10 min) if this channel has no room yet - new channels get chat by themselves.
    char* known = engine_call(e, "chatRoom", "s", cid);
    bool need = !last_rooms || (!(known && known[0]) && now - last_rooms > 600000);
    free(known);
    if (need) {
        last_rooms = now;
        char* guild0 = engine_call(e, "chatGuild", "");
        char* qb = guild0 ? engine_call(e, "channelsQueryBody", "s", guild0) : NULL;
        const char* hdr0[] = { "Content-Type: application/json", NULL };
        char* resp0 = NULL;
        int st0 = qb ? http_post_body(h, WIDGETBOT, hdr0, qb, &resp0, 1u << 20) : -1;
        char* cnt = st0 == 200 && resp0 ? engine_call(e, "setLiveRooms", "s", resp0) : NULL;
        log_printf("chat: room list from Discord: %s rooms (HTTP %d)", cnt ? cnt : "0", st0);
        free(cnt); free(resp0); free(qb); free(guild0);
    }
    char* room = engine_call(e, "chatRoom", "s", cid);
    char* guild = engine_call(e, "chatGuild", "");
    if (!(room && room[0] && guild)) {
        SDL_LockMutex(lk);
        chat_n = 0; snprintf(chat_for, sizeof(chat_for), "%s", cid);
        snprintf(chat_status, sizeof(chat_status), "This channel has no chat room");
        chat_version++;
        SDL_UnlockMutex(lk);
        free(room); free(guild);
        return true;
    }
    char* body = engine_call(e, "chatQueryBody", "ssd", guild, room, 30.0);
    const char* hdr[] = { "Content-Type: application/json", NULL };
    char* resp = NULL;
    int st = body ? http_post_body(h, WIDGETBOT, hdr, body, &resp, 1u << 20) : -1;
    char* lines = (st == 200 && resp) ? engine_call(e, "chatLines", "s", resp) : NULL;
    double off = spk ? spk_now_ms(spk) - (double)unix_ms() : 0;   // server clock - ours
    SDL_LockMutex(lk);
    if (strcmp(chat_for, cid)) { chat_n = 0; snprintf(chat_for, sizeof(chat_for), "%s", cid); }
    if (lines) {
        chat_n = 0;
        char* save = NULL;
        for (char* l = strtok_r(lines, "\n", &save); l && chat_n < SOCIAL_MAX_CHAT; l = strtok_r(NULL, "\n", &save)) {
            char* c = l;
            ChatMsg* m = &chat[chat_n++];
            unesc(m->user, sizeof(m->user), field(&c));
            unesc(m->text, sizeof(m->text), field(&c));
            double sent = atof(field(&c));
            m->when[0] = 0;
            if (sent > 0) {
                time_t t = (time_t)((sent - off) / 1000), today = time(NULL);
                struct tm lt, lt_now;
#ifdef _WIN32
                localtime_s(&lt, &t); localtime_s(&lt_now, &today);
#else
                localtime_r(&t, &lt); localtime_r(&today, &lt_now);
#endif
                int h12 = lt.tm_hour % 12 ? lt.tm_hour % 12 : 12;
                if (lt.tm_yday == lt_now.tm_yday && lt.tm_year == lt_now.tm_year)
                    snprintf(m->when, sizeof(m->when), "%d:%02d%c", h12, lt.tm_min, lt.tm_hour < 12 ? 'a' : 'p');
                else {
                    static const char* MON[12] = { "Jan","Feb","Mar","Apr","May","Jun","Jul","Aug","Sep","Oct","Nov","Dec" };
                    snprintf(m->when, sizeof(m->when), "%s %d %d:%02d%c", MON[lt.tm_mon], lt.tm_mday, h12, lt.tm_min, lt.tm_hour < 12 ? 'a' : 'p');
                }
            }
        }
        snprintf(chat_status, sizeof(chat_status), "%s", chat_n ? "" : "No messages yet");
    } else if (!chat_n) snprintf(chat_status, sizeof(chat_status), "Couldn't load chat (%d)", st);   // (a hiccup keeps what's shown)
    chat_version++;
    SDL_UnlockMutex(lk);
    if (!lines) log_printf("chat: load failed (HTTP %d)", st);
    bool ok = lines != NULL;
    free(lines); free(resp); free(body); free(room); free(guild);
    return ok;
}

static void fetch_reactions(Http* h, Engine* e, Spelunkr* spk, const char* key) {
    double now = spk ? spk_now_ms(spk) : (double)unix_ms();
    char* url = engine_call(e, "reactionsUrl", "sd", key, now);
    // Tests (--data http://127.0.0.1...): reactions come from the same stand-in host.
    static const char REAL[] = "https://data.spelunkr.tv/";
    if (url && s_data[0] && strcmp(s_data, REAL) && !strncmp(url, REAL, sizeof(REAL) - 1)) {
        char* u2 = malloc(strlen(s_data) + strlen(url) + 1);
        if (u2) { sprintf(u2, "%s%s", s_data, url + sizeof(REAL) - 1); free(url); url = u2; }
    }
    char* body = NULL; size_t blen = 0;
    int st = url ? http_get(h, url, &body, &blen, 2u << 20) : -1;
    char* lines = st == 200 && body ? engine_call(e, "tapeReactionLines", "ss", body, key) : NULL;
    SDL_LockMutex(lk);
    int keep = 0;                                  // our own recent taps stay until the file has them
    if (!strcmp(rx_key, key)) for (int i = 0; i < rx_n; i++) if (rx[i].own) rx[keep++] = rx[i];
    rx_n = keep;
    snprintf(rx_key, sizeof(rx_key), "%s", key);
    char* save = NULL;
    for (char* l = lines ? strtok_r(lines, "\n", &save) : NULL; l && rx_n < MAX_REACTIONS; l = strtok_r(NULL, "\n", &save)) {
        char* c = l;
        float t = (float)atof(field(&c));
        char em[24]; unesc(em, sizeof(em), field(&c));
        int k = react_index(em);
        if (k >= 0) { rx[rx_n].t = t; rx[rx_n].which = (int8_t)k; rx[rx_n].own = false; rx_n++; }
    }
    int n = rx_n;
    SDL_UnlockMutex(lk);
    log_printf("reactions: %d for this tape (HTTP %d)", n, st);
    free(lines); free(body); free(url);
}

static int worker(void* arg) {
    (void)arg;
    Http* h = http_new(s_ca[0] ? s_ca : NULL);       // chat, reactions files, the site's key
    Http* hs = http_new(s_ca[0] ? s_ca : NULL);      // posting reactions (no engine needed)
    Engine* e = engine_create("", s_glue);
    if (getenv("SPK_CHAT_URL")) WIDGETBOT = getenv("SPK_CHAT_URL");
    Spelunkr* spk = (h && e && !engine_failed(e)) ? spk_new(h, e, s_data, s_fallback, s_cache[0] ? s_cache : NULL, unix_ms) : NULL;
    if (h) http_set_cancel(h, &quit);
    if (hs) http_set_cancel(hs, &quit);
    if (!spk) log_printf("social: couldn't start (%s)", e ? engine_error(e) : "no engine");
    uint64_t last_chat = 0, last_rx = 0, last_prime = 0, next_send = 0;
    char rx_for[220] = "", chat_cid[48] = "";
    int reprime = 0, chat_retries = 0;
    while (!quit && spk) {
        uint64_t now = SDL_GetTicks64();
        char cid[48], key[220];
        bool open;
        SDL_LockMutex(lk);
        snprintf(cid, sizeof(cid), "%s", want_channel);
        snprintf(key, sizeof(key), "%s", want_tape);
        open = chat_open;
        SDL_UnlockMutex(lk);
        // Chat: only while it's on screen; at once on a new channel or when opened.
        if (open && cid[0] && (chat_poke || strcmp(cid, chat_cid) || now - last_chat > CHAT_EVERY_MS)) {
            chat_poke = 0;
            last_chat = now;
            snprintf(chat_cid, sizeof(chat_cid), "%s", cid);
            static int chat_fails;                         // in a row, after the quick retries
            if (fetch_chat(h, e, spk, cid)) chat_retries = 0, chat_fails = 0;
            else if (chat_retries < 2) {                   // a 503 now and then: try again in 3 s, not a full round
                chat_retries++;
                last_chat = now - CHAT_EVERY_MS + 3000;
            } else {                                       // still failing: back off (12 s, 24 s ... 2 min), like the 3DS
                if (chat_fails < 5) chat_fails++;
                uint64_t wait = (uint64_t)CHAT_EVERY_MS << chat_fails;
                if (wait > 120000) wait = 120000;
                last_chat = now - CHAT_EVERY_MS + wait;
            }
        }
        // Reactions for the tape on screen: one small file, again every minute.
        if (key[0] && (strcmp(rx_for, key) || now - last_rx > REACT_EVERY_MS)) {
            last_rx = now;
            snprintf(rx_for, sizeof(rx_for), "%s", key);
            fetch_reactions(h, e, spk, key);
        }
        // Sending: the site's public key is looked up once (or again if it was refused).
        SDL_LockMutex(lk);
        int pending = q_n;
        SDL_UnlockMutex(lk);
        if (pending && (!spk_reactions_ready() || reprime) && now - last_prime > 15000) {
            last_prime = now;
            if (spk_prime_reactions(spk, reprime) == 0) reprime = 0;
        }
        if (pending && spk_reactions_ready() && now >= next_send) {
            Pending p;
            SDL_LockMutex(lk);
            p = q[0];
            SDL_UnlockMutex(lk);
            int retry = 0;
            int st = spk_post_reaction(hs, p.key, p.t, SOCIAL_REACT_IDS[p.which], &retry);
            if (st == 429) next_send = now + (retry > 0 ? (uint64_t)retry : 2000);
            else if (st == 401 || st == 403) { reprime = 1; next_send = now + 2000; }
            else {                                 // sent (or refused for good): next one
                SDL_LockMutex(lk);
                memmove(q, q + 1, (size_t)(q_n - 1) * sizeof(Pending));
                q_n--;
                SDL_UnlockMutex(lk);
                next_send = now + 600;             // spaced like the site
            }
        }
        SDL_Delay(100);
    }
    if (spk) spk_free(spk);
    if (e) engine_destroy(e);
    if (h) http_free(h);
    if (hs) http_free(hs);
    return 0;
}

void social_start(const SocialConfig* c) {
    if (th) return;
    s_glue = strdup(c->glue_js ? c->glue_js : "");
    s_rooms = c->chat_rooms_json ? strdup(c->chat_rooms_json) : NULL;
    snprintf(s_data, sizeof(s_data), "%s", c->data_base ? c->data_base : "");
    snprintf(s_fallback, sizeof(s_fallback), "%s", c->fallback ? c->fallback : "");
    snprintf(s_cache, sizeof(s_cache), "%s", c->cache_dir ? c->cache_dir : "");
    snprintf(s_ca, sizeof(s_ca), "%s", c->ca_path ? c->ca_path : "");
    rx = calloc(MAX_REACTIONS, sizeof(Reaction));
    lk = SDL_CreateMutex();
    quit = 0;
    th = SDL_CreateThread(worker, "social", NULL);
}

void social_stop(void) {
    if (!th) return;
    quit = 1;
    SDL_WaitThread(th, NULL);
    th = NULL;
}

void social_set_channel(const char* id) {
    if (!lk) return;
    SDL_LockMutex(lk);
    if (strcmp(want_channel, id ? id : "")) { snprintf(want_channel, sizeof(want_channel), "%s", id ? id : ""); chat_poke = 1; }
    SDL_UnlockMutex(lk);
}
void social_set_chat_open(bool open) {
    if (!lk) return;
    SDL_LockMutex(lk);
    if (open && !chat_open) chat_poke = 1;
    chat_open = open;
    SDL_UnlockMutex(lk);
}
void social_set_tape(const char* key) {
    if (!lk) return;
    SDL_LockMutex(lk);
    snprintf(want_tape, sizeof(want_tape), "%s", key ? key : "");
    SDL_UnlockMutex(lk);
}

int social_chat(ChatMsg* out, int max, char* status, int status_n, uint32_t* version) {
    if (!lk) { if (status && status_n) status[0] = 0; return 0; }
    SDL_LockMutex(lk);
    bool mine = !strcmp(chat_for, want_channel);
    int n = mine ? (chat_n < max ? chat_n : max) : 0;
    if (n) memcpy(out, chat + (chat_n - n), (size_t)n * sizeof(ChatMsg));
    if (status && status_n) snprintf(status, (size_t)status_n, "%s", mine ? chat_status : "Loading chat...");
    if (version) *version = chat_version ^ (mine ? 0 : 0x80000000u);
    SDL_UnlockMutex(lk);
    return n;
}

void social_lock(void) { if (lk) SDL_LockMutex(lk); }
void social_unlock(void) { if (lk) SDL_UnlockMutex(lk); }
int social_reactions(const char* key, const Reaction** out) {
    if (!rx || !key || !key[0] || strcmp(rx_key, key)) return 0;
    *out = rx;
    return rx_n;
}

void social_send(const char* key, double t_s, int which) {
    if (!lk || !key || !key[0] || which < 0 || which >= SOCIAL_REACTIONS) return;
    SDL_LockMutex(lk);
    if (q_n < 16) {
        snprintf(q[q_n].key, sizeof(q[q_n].key), "%s", key);
        q[q_n].t = t_s; q[q_n].which = which; q_n++;
    }
    if (strcmp(rx_key, key)) { rx_n = 0; snprintf(rx_key, sizeof(rx_key), "%s", key); }
    if (rx && rx_n < MAX_REACTIONS) { rx[rx_n].t = (float)t_s; rx[rx_n].which = (int8_t)which; rx[rx_n].own = true; rx_n++; }
    SDL_UnlockMutex(lk);
    log_printf("reactions: queued %s at %.0f s", SOCIAL_REACT_IDS[which], t_s);
}
