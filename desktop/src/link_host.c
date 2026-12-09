// SPELUNKR link, host side (see link_host.h and core/spklink.h). Mirrors tools/link_host.py.
#include "link_host.h"
#include "spklink.h"
#include "log.h"
#include <SDL.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <time.h>

#ifdef _WIN32
#include <winsock2.h>
#include <ws2tcpip.h>
typedef SOCKET sock_t;
#define BAD_SOCK INVALID_SOCKET
#define sclose closesocket
typedef int socklen_t_;
#else
#include <sys/types.h>
#include <sys/socket.h>
#include <sys/select.h>
#include <netinet/in.h>
#include <arpa/inet.h>
#include <unistd.h>
typedef int sock_t;
#define BAD_SOCK (-1)
#define sclose close
typedef socklen_t socklen_t_;
#endif
#ifndef MSG_NOSIGNAL
#define MSG_NOSIGNAL 0
#endif

#define MAX_CLIENTS 4
#define MAX_TOKENS 16
#define QMAX 32

typedef struct {
    sock_t s;
    char buf[SPK_LINK_LINE_MAX * 2]; int n;
    char name[48];
    bool linked, pairing;
    uint64_t last_heard;
} Client;

static SDL_Thread* th;
static SDL_mutex* lk;
static volatile int quit;
static volatile bool enabled = true, forget_req;
static char tokens_path[700], host_name[64], host_kind[16];
static struct { char tok[40], name[48]; } toks[MAX_TOKENS];
static int ntoks;
static LinkCmd q[QMAX]; static int qh, qn;
static char st_chan[64]; static int st_vol = -1, st_muted = -1, st_paused = -1;
static uint32_t st_ver, st_sent;
static int nlinked;
static int pair_code; static uint64_t pair_until;
static char pair_name[48];
static char info[LINK_INFO_SLOTS][SPK_LINK_LINE_MAX]; static uint32_t info_ver[LINK_INFO_SLOTS], info_sent[LINK_INFO_SLOTS];
void link_host_info(int slot, const char* line) {
    if (!lk || slot < 0 || slot >= LINK_INFO_SLOTS) return;
    SDL_LockMutex(lk);
    if (strcmp(info[slot], line)) { snprintf(info[slot], sizeof(info[slot]), "%s", line); info_ver[slot]++; }
    SDL_UnlockMutex(lk);
}
bool link_host_pairing(int* code, char* name, int nn) {
    if (!pair_code || SDL_GetTicks64() > pair_until) return false;
    if (code) *code = pair_code;
    if (name) snprintf(name, nn, "%s", pair_name);
    return true;
}

static void push(LinkKind k, int num, const char* text) {
    SDL_LockMutex(lk);
    if (qn < QMAX) {
        LinkCmd* c = &q[(qh + qn) % QMAX];
        c->kind = k; c->num = num;
        snprintf(c->text, sizeof(c->text), "%s", text ? text : "");
        qn++;
    }
    SDL_UnlockMutex(lk);
}
bool link_host_poll(LinkCmd* out) {
    if (!lk) return false;
    SDL_LockMutex(lk);
    bool got = qn > 0;
    if (got) { *out = q[qh]; qh = (qh + 1) % QMAX; qn--; }
    SDL_UnlockMutex(lk);
    return got;
}
void link_host_publish(const char* chan, int vol, bool muted, bool paused) {
    if (!lk) return;
    SDL_LockMutex(lk);
    if (strcmp(st_chan, chan ? chan : "") || vol != st_vol || (int)muted != st_muted || (int)paused != st_paused) {
        snprintf(st_chan, sizeof(st_chan), "%s", chan ? chan : "");
        st_vol = vol; st_muted = muted; st_paused = paused;
        st_ver++;
    }
    SDL_UnlockMutex(lk);
}
void link_host_enable(bool on) { if (on != enabled) log_printf("link: 3DS remote %s", on ? "on" : "off"); enabled = on; }
bool link_host_enabled(void) { return enabled; }
void link_host_forget(void) { forget_req = true; }
int link_host_count(void) { return nlinked; }

// ---- paired 3DSes (tokens), kept in <settings folder>/link-tokens.txt: token<TAB>name
static void load_tokens(void) {
    ntoks = 0;
    FILE* f = fopen(tokens_path, "r");
    if (!f) return;
    char line[200];
    while (ntoks < MAX_TOKENS && fgets(line, sizeof(line), f)) {
        char* fl[3]; int k = spk_link_split(line, fl, 3);
        if (k < 1 || strlen(fl[0]) < 8) continue;
        snprintf(toks[ntoks].tok, sizeof(toks[0].tok), "%s", fl[0]);
        snprintf(toks[ntoks].name, sizeof(toks[0].name), "%s", k > 1 ? fl[1] : "");
        ntoks++;
    }
    fclose(f);
}
static void save_tokens(void) {
    FILE* f = fopen(tokens_path, "w");
    if (!f) { log_printf("link: couldn't save %s", tokens_path); return; }
    for (int i = 0; i < ntoks; i++) fprintf(f, "%s\t%s\n", toks[i].tok, toks[i].name);
    fclose(f);
}
static bool known_token(const char* t) {
    if (!t || !t[0] || !strcmp(t, "-")) return false;
    for (int i = 0; i < ntoks; i++) if (!strcmp(toks[i].tok, t)) return true;
    return false;
}
static uint32_t rnd(void) {
    static uint32_t s;
    if (!s) s = (uint32_t)time(NULL) ^ (uint32_t)SDL_GetPerformanceCounter() ^ 0x9E3779B9u;
    s ^= s << 13; s ^= s >> 17; s ^= s << 5;
    return s ^ (uint32_t)SDL_GetPerformanceCounter();
}
static void new_token(const char* name, char* out, size_t n) {
    snprintf(out, n, "%08x%08x", rnd(), rnd());
    if (ntoks == MAX_TOKENS) { memmove(&toks[0], &toks[1], sizeof(toks[0]) * (MAX_TOKENS - 1)); ntoks--; }   // (the oldest goes)
    snprintf(toks[ntoks].tok, sizeof(toks[0].tok), "%s", out);
    spk_link_field(toks[ntoks].name, sizeof(toks[0].name), name);
    ntoks++;
    save_tokens();
}

// ---- sockets
static void send_line(Client* c, const char* line) {
    char b[SPK_LINK_LINE_MAX + 2];
    int n = snprintf(b, sizeof(b), "%s\n", line);
    if (c->s != BAD_SOCK) send(c->s, b, n, MSG_NOSIGNAL);
}
static void send_state(Client* c) {
    char chan[64], b[200];
    SDL_LockMutex(lk);
    spk_link_field(chan, sizeof(chan), st_chan);
    snprintf(b, sizeof(b), "STATE\t%s\t%d\t%d\t%d", chan, st_vol < 0 ? 0 : st_vol, st_muted > 0, st_paused > 0);
    SDL_UnlockMutex(lk);
    send_line(c, b);
}
static void send_info(Client* c, int slot) {
    char b[SPK_LINK_LINE_MAX];
    SDL_LockMutex(lk); snprintf(b, sizeof(b), "%s", info[slot]); SDL_UnlockMutex(lk);
    if (b[0]) send_line(c, b);
}
static void welcome(Client* c, const char* token) {
    char b[200];
    snprintf(b, sizeof(b), "WELCOME\t%d\t%s\t%s", SPK_LINK_VERSION, host_name, token);
    send_line(c, b);
    c->linked = true; c->pairing = false;
    nlinked++;
    if (pair_code && !strcmp(pair_name, c->name)) { pair_code = 0; pair_name[0] = 0; }   // (its card goes away)
    log_printf("link: 3DS \"%s\" linked", c->name);
    push(LINK_LINKED, 0, c->name);
    send_state(c);
    for (int i = 0; i < LINK_INFO_SLOTS; i++) send_info(c, i);
}
static void drop(Client* c, const char* why) {
    if (c->s == BAD_SOCK) return;
    sclose(c->s);
    c->s = BAD_SOCK;
    if (c->linked) { nlinked--; log_printf("link: 3DS \"%s\" unlinked (%s)", c->name, why); push(LINK_UNLINKED, 0, c->name); }
    c->linked = c->pairing = false; c->n = 0;
}

static void handle(Client* c, char* line) {
    char* f[6];
    int k = spk_link_split(line, f, 6);
    if (!k || !f[0][0]) return;
    c->last_heard = SDL_GetTicks64();
    if (!strcmp(f[0], "HELLO") && k >= 3) {
        spk_link_field(c->name, sizeof(c->name), f[2]);
        if (known_token(k >= 4 ? f[3] : NULL)) { welcome(c, f[3]); return; }
        uint64_t now = SDL_GetTicks64();
        if (!pair_code || now > pair_until) { pair_code = 1000 + (int)(rnd() % 9000); }
        pair_until = now + 60000;
        snprintf(pair_name, sizeof(pair_name), "%s", c->name);
        c->pairing = true;
        send_line(c, "PAIR");
        log_printf("link: 3DS \"%s\" wants to pair - code on the TV", c->name);
        push(LINK_PAIRING, pair_code, c->name);
        return;
    }
    if (!strcmp(f[0], "CODE") && k >= 2 && c->pairing) {
        if (pair_code && SDL_GetTicks64() <= pair_until && atoi(f[1]) == pair_code) {
            char tok[40]; new_token(c->name, tok, sizeof(tok));
            pair_code = 0; pair_name[0] = 0;
            welcome(c, tok);
        } else { send_line(c, "DENIED"); log_printf("link: wrong code from \"%s\"", c->name); }
        return;
    }
    // PING is answered before linking too: a 3DS waiting for its code is pinging, and without a
    // reply it gave up after 15 s and asked again (Switch de2172a: "wants to pair" six times).
    if (!strcmp(f[0], "PING")) { send_line(c, "PONG"); return; }
    if (!c->linked) return;                               // (everything below needs a linked 3DS)
    else if (!strcmp(f[0], "TUNE") && k >= 2 && f[1][0]) push(LINK_TUNE, 0, f[1]);
    else if (!strcmp(f[0], "VOL") && k >= 2) push(LINK_VOL, atoi(f[1]) < 0 ? -1 : 1, NULL);
    else if (!strcmp(f[0], "MUTE") && k >= 2) push(LINK_MUTE, atoi(f[1]) != 0, NULL);
    else if (!strcmp(f[0], "PAUSE") && k >= 2) push(LINK_PAUSE, atoi(f[1]) != 0, NULL);
    else if (!strcmp(f[0], "LIVE")) push(LINK_LIVE, 0, NULL);
    else if (!strcmp(f[0], "CC") && k >= 2) push(LINK_CC, atoi(f[1]) != 0, NULL);
    else if (!strcmp(f[0], "ZOOM") && k >= 2) push(LINK_ZOOM, atoi(f[1]) < 0 ? -1 : 1, NULL);
    else if (!strcmp(f[0], "REACT") && k >= 2) push(LINK_REACT, atoi(f[1]), NULL);
    else if (!strcmp(f[0], "VIEW") && k >= 2) push(LINK_VIEW, atoi(f[1]), NULL);
}

static sock_t open_udp(void) {
    sock_t u = socket(AF_INET, SOCK_DGRAM, 0);
    if (u == BAD_SOCK) return u;
    int one = 1;
    setsockopt(u, SOL_SOCKET, SO_REUSEADDR, (const char*)&one, sizeof(one));
    setsockopt(u, SOL_SOCKET, SO_BROADCAST, (const char*)&one, sizeof(one));
    struct sockaddr_in a; memset(&a, 0, sizeof(a));
    a.sin_family = AF_INET; a.sin_port = htons(SPK_LINK_UDP_PORT); a.sin_addr.s_addr = htonl(INADDR_ANY);
    if (bind(u, (struct sockaddr*)&a, sizeof(a)) != 0) { log_printf("link: UDP %d is taken (another SPELUNKR host running?)", SPK_LINK_UDP_PORT); sclose(u); return BAD_SOCK; }
    return u;
}
static sock_t open_tcp(void) {
    sock_t t = socket(AF_INET, SOCK_STREAM, 0);
    if (t == BAD_SOCK) return t;
    int one = 1;
    setsockopt(t, SOL_SOCKET, SO_REUSEADDR, (const char*)&one, sizeof(one));
    struct sockaddr_in a; memset(&a, 0, sizeof(a));
    a.sin_family = AF_INET; a.sin_port = htons(SPK_LINK_TCP_PORT); a.sin_addr.s_addr = htonl(INADDR_ANY);
    if (bind(t, (struct sockaddr*)&a, sizeof(a)) != 0 || listen(t, 4) != 0) {
        log_printf("link: TCP %d is taken (another SPELUNKR host running?)", SPK_LINK_TCP_PORT); sclose(t); return BAD_SOCK;
    }
    return t;
}

static int run(void* u_) {
    (void)u_;
    Client cl[MAX_CLIENTS];
    for (int i = 0; i < MAX_CLIENTS; i++) { memset(&cl[i], 0, sizeof(cl[i])); cl[i].s = BAD_SOCK; }
    sock_t us = BAD_SOCK, ts = BAD_SOCK;
    uint64_t next_beacon = 0, next_try = 0;
    char beacon[200];
    snprintf(beacon, sizeof(beacon), "SPKLINK\t%d\t%d\t%s\t%s", SPK_LINK_VERSION, SPK_LINK_TCP_PORT, host_kind, host_name);
    while (!quit) {
        uint64_t now = SDL_GetTicks64();
        if (forget_req) {
            forget_req = false;
            ntoks = 0; save_tokens();
            for (int i = 0; i < MAX_CLIENTS; i++) drop(&cl[i], "forgotten");
            log_printf("link: forgot every paired 3DS");
        }
        if (!enabled) {                                  // off: nothing open
            for (int i = 0; i < MAX_CLIENTS; i++) drop(&cl[i], "remote off");
            if (us != BAD_SOCK) { sclose(us); us = BAD_SOCK; }
            if (ts != BAD_SOCK) { sclose(ts); ts = BAD_SOCK; }
            SDL_Delay(200);
            continue;
        }
        if ((us == BAD_SOCK || ts == BAD_SOCK) && now >= next_try) {
            if (us == BAD_SOCK) us = open_udp();
            if (ts == BAD_SOCK) ts = open_tcp();
            if (us != BAD_SOCK && ts != BAD_SOCK) log_printf("link: listening for a 3DS (UDP %d, TCP %d) as \"%s\"", SPK_LINK_UDP_PORT, SPK_LINK_TCP_PORT, host_name);
            next_try = now + 10000;
        }
        if (us != BAD_SOCK && now >= next_beacon) {      // "here I am", to the whole Wi-Fi
            struct sockaddr_in b; memset(&b, 0, sizeof(b));
            b.sin_family = AF_INET; b.sin_port = htons(SPK_LINK_UDP_PORT); b.sin_addr.s_addr = htonl(INADDR_BROADCAST);
            sendto(us, beacon, (int)strlen(beacon), 0, (struct sockaddr*)&b, sizeof(b));
            next_beacon = now + 2000;
        }
        // The state, to every linked 3DS, when it changed.
        SDL_LockMutex(lk); uint32_t v = st_ver; SDL_UnlockMutex(lk);
        if (v != st_sent) { st_sent = v; for (int i = 0; i < MAX_CLIENTS; i++) if (cl[i].linked) send_state(&cl[i]); }
        for (int s_ = 0; s_ < LINK_INFO_SLOTS; s_++) {
            SDL_LockMutex(lk); uint32_t iv = info_ver[s_]; SDL_UnlockMutex(lk);
            if (iv != info_sent[s_]) { info_sent[s_] = iv; for (int i = 0; i < MAX_CLIENTS; i++) if (cl[i].linked) send_info(&cl[i], s_); }
        }
        for (int i = 0; i < MAX_CLIENTS; i++)            // gone quiet (the 3DS pings every 5 s)
            if (cl[i].s != BAD_SOCK && now - cl[i].last_heard > 20000) drop(&cl[i], "no reply for 20 s");

        fd_set rd; FD_ZERO(&rd);
        sock_t mx = 0;
#define ADD(s_) do { FD_SET((s_), &rd); if ((s_) > mx) mx = (s_); } while (0)
        if (us != BAD_SOCK) ADD(us);
        if (ts != BAD_SOCK) ADD(ts);
        for (int i = 0; i < MAX_CLIENTS; i++) if (cl[i].s != BAD_SOCK) ADD(cl[i].s);
#undef ADD
        struct timeval tv = { 0, 100000 };
        int r = (us == BAD_SOCK && ts == BAD_SOCK) ? (SDL_Delay(100), 0) : select((int)mx + 1, &rd, NULL, NULL, &tv);
        if (r <= 0) continue;
        if (us != BAD_SOCK && FD_ISSET(us, &rd)) {       // SPKFIND: answer the sender directly
            char m[SPK_LINK_LINE_MAX];
            struct sockaddr_in from; socklen_t_ fl = sizeof(from);
            int n = recvfrom(us, m, sizeof(m) - 1, 0, (struct sockaddr*)&from, &fl);
            if (n > 0) {
                m[n] = 0;
                if (!strncmp(m, "SPKFIND\t", 8)) sendto(us, beacon, (int)strlen(beacon), 0, (struct sockaddr*)&from, fl);
            }
        }
        if (ts != BAD_SOCK && FD_ISSET(ts, &rd)) {       // a 3DS connecting
            struct sockaddr_in from; socklen_t_ fl = sizeof(from);
            sock_t c = accept(ts, (struct sockaddr*)&from, &fl);
            if (c != BAD_SOCK) {
                int slot = -1;
                for (int i = 0; i < MAX_CLIENTS; i++) if (cl[i].s == BAD_SOCK) { slot = i; break; }
                if (slot < 0) sclose(c);                 // (four is plenty)
                else {
                    memset(&cl[slot], 0, sizeof(cl[slot]));
                    cl[slot].s = c; cl[slot].last_heard = now;
                    snprintf(cl[slot].name, sizeof(cl[slot].name), "%s", inet_ntoa(from.sin_addr));
                }
            }
        }
        for (int i = 0; i < MAX_CLIENTS; i++) {
            Client* c = &cl[i];
            if (c->s == BAD_SOCK || !FD_ISSET(c->s, &rd)) continue;
            int n = recv(c->s, c->buf + c->n, (int)sizeof(c->buf) - 1 - c->n, 0);
            if (n <= 0) { drop(c, "closed"); continue; }
            c->n += n; c->buf[c->n] = 0;
            char* nl;
            while ((nl = memchr(c->buf, '\n', (size_t)c->n))) {
                *nl = 0;
                char line[SPK_LINK_LINE_MAX * 2];
                snprintf(line, sizeof(line), "%s", c->buf);
                int used = (int)(nl - c->buf) + 1;
                memmove(c->buf, nl + 1, (size_t)(c->n - used));
                c->n -= used;
                handle(c, line);
                if (c->s == BAD_SOCK) break;
            }
            if (c->n >= (int)sizeof(c->buf) - 1) drop(c, "line too long");
        }
    }
    for (int i = 0; i < MAX_CLIENTS; i++) drop(&cl[i], "quitting");
    if (us != BAD_SOCK) sclose(us);
    if (ts != BAD_SOCK) sclose(ts);
    return 0;
}

void link_host_start(const char* path, const char* name, const char* kind) {
    if (th) return;
#ifdef _WIN32
    WSADATA wd; WSAStartup(MAKEWORD(2, 2), &wd);
#endif
    lk = SDL_CreateMutex();
    snprintf(tokens_path, sizeof(tokens_path), "%s", path);
    char hn[64] = "";
#ifndef __SWITCH__
    if (!name || !name[0]) { if (gethostname(hn, sizeof(hn)) != 0) hn[0] = 0; hn[sizeof(hn) - 1] = 0; }
#endif
    spk_link_field(host_name, sizeof(host_name), name && name[0] ? name : hn[0] ? hn : "SPELUNKR");
    snprintf(host_kind, sizeof(host_kind), "%s", kind);
    load_tokens();
    quit = 0;
    th = SDL_CreateThread(run, "link", NULL);
    log_printf("link: 3DS remote host started (%d paired 3DS%s)", ntoks, ntoks == 1 ? "" : "es");
}
void link_host_stop(void) {
    if (!th) return;
    quit = 1;
    SDL_WaitThread(th, NULL);
    th = NULL;
}
