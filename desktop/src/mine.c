#include "mine.h"
#include <SDL.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <math.h>
#include "log.h"

typedef struct {
    int id;                          // my-<id>
    char name[MINE_NAME];
    MineItem* items; int n;
    int pos_item; double pos_ms;     // where it carries on from
} MineChan;

static MineChan ch[MINE_CHANNELS];
static int nch, next_id = 1;
static char path_[700];
static uint32_t version = 1;
static SDL_mutex* lk;
static int watching = -1;            // the channel on now (index), its place counted from anchor
static double anchor_ms, saved_at_ms;
#define MINE_JOIN_MS 2000

#define LOCK() SDL_LockMutex(lk)
#define UNLOCK() SDL_UnlockMutex(lk)

static const char* COLORS[MINE_CHANNELS] = { "#C8201A", "#E07A10", "#4A2A8A", "#1A6A8A", "#2A8A5A", "#B02A8A",
                                             "#2A6AB0", "#1E7A2E", "#8A5A1A", "#5A5A6A", "#A0302A", "#3A3A9A" };

int mine_count_channels(void) { return nch; }
const char* mine_name(int c) { return c >= 0 && c < nch ? ch[c].name : ""; }
const char* mine_channel_id(int c) {
    static char ids[MINE_CHANNELS][16];
    if (c < 0 || c >= nch) return "";
    snprintf(ids[c], sizeof(ids[c]), "my-%d", ch[c].id);
    return ids[c];
}
int mine_find(const char* id) {
    if (!id || strncmp(id, "my-", 3)) return -1;
    int n = atoi(id + 3);
    for (int c = 0; c < nch; c++) if (ch[c].id == n) return c;
    return -1;
}
int mine_count(int c) { return c >= 0 && c < nch ? ch[c].n : 0; }
const MineItem* mine_item(int c, int i) { return c >= 0 && c < nch && i >= 0 && i < ch[c].n ? &ch[c].items[i] : NULL; }
uint32_t mine_version(void) { return version; }

static double len_of(const MineItem* m) { return m->length_ms < 5000 ? 5000 : m->length_ms; }
// Moves a channel's place on by ms, round its programs.
static void advance(MineChan* c, double ms) {
    if (!c->n) { c->pos_item = 0; c->pos_ms = 0; return; }
    if (c->pos_item < 0 || c->pos_item >= c->n) { c->pos_item = 0; c->pos_ms = 0; }
    double total = 0;
    for (int i = 0; i < c->n; i++) total += len_of(&c->items[i]);
    c->pos_ms += ms;
    if (c->pos_ms > total * 2) c->pos_ms = fmod(c->pos_ms, total);
    while (c->pos_ms >= len_of(&c->items[c->pos_item])) {
        c->pos_ms -= len_of(&c->items[c->pos_item]);
        c->pos_item = (c->pos_item + 1) % c->n;
    }
    if (c->pos_ms < 0) c->pos_ms = 0;
}

static void clean(char* s) { for (; *s; s++) if (*s == '\t' || *s == '\n' || *s == '\r') *s = ' '; }

// mychannels.txt, version 2:  C<TAB>id<TAB>name<TAB>pos_item<TAB>pos_ms, then its programs:
//   I<TAB>title<TAB>year<TAB>archiveId<TAB>url<TAB>key<TAB>fileMs<TAB>lengthMs<TAB>moov
static void save_locked(void) {
    if (!path_[0]) return;
    char tmp[720]; snprintf(tmp, sizeof(tmp), "%s.tmp", path_);
    FILE* f = fopen(tmp, "w");
    if (!f) { log_printf("mine: couldn't save %s", path_); return; }
    fprintf(f, "v2\n");
    for (int c = 0; c < nch; c++) {
        fprintf(f, "C\t%d\t%s\t%d\t%.0f\n", ch[c].id, ch[c].name, ch[c].pos_item, ch[c].pos_ms);
        for (int i = 0; i < ch[c].n; i++) {
            const MineItem* m = &ch[c].items[i];
            fprintf(f, "I\t%s\t%s\t%s\t%s\t%s\t%.0f\t%.0f\t%.0f\n", m->title, m->year, m->archive_id, m->url, m->key, m->file_ms, m->length_ms, m->moov);
        }
    }
    fclose(f);
    remove(path_);
    rename(tmp, path_);
}
void mine_save(void) { LOCK(); save_locked(); UNLOCK(); }

static int add_chan_locked(const char* name, int id) {
    if (nch >= MINE_CHANNELS) return -1;
    MineChan* c = &ch[nch];
    memset(c, 0, sizeof(*c));
    c->items = calloc(MINE_ITEMS, sizeof(MineItem));
    if (!c->items) return -1;
    c->id = id > 0 ? id : next_id;
    if (c->id >= next_id) next_id = c->id + 1;
    snprintf(c->name, sizeof(c->name), "%s", name && name[0] ? name : "My Channel");
    clean(c->name);
    return nch++;
}

static bool parse_item(char* line, MineItem* m) {
    char* fld[9] = { 0 }; int nf = 0;
    fld[nf++] = line;
    for (char* p = line; *p && nf < 9; p++) if (*p == '\t') { *p = 0; fld[nf++] = p + 1; }
    if (nf < 9) return false;
    memset(m, 0, sizeof(*m));
    snprintf(m->title, sizeof(m->title), "%s", fld[1]); snprintf(m->year, sizeof(m->year), "%s", fld[2]);
    snprintf(m->archive_id, sizeof(m->archive_id), "%s", fld[3]); snprintf(m->url, sizeof(m->url), "%s", fld[4]);
    snprintf(m->key, sizeof(m->key), "%s", fld[5]);
    m->file_ms = atof(fld[6]); m->length_ms = atof(fld[7]); m->moov = atof(fld[8]);
    return true;
}

void mine_init(const char* path) {
    if (!lk) lk = SDL_CreateMutex();
    snprintf(path_, sizeof(path_), "%s", path);
    nch = 0;
    FILE* f = fopen(path, "r");
    int n = 0;
    if (f) {
        static const char* OLD[8] = { "My Channel", "Cartoons", "Movies", "Late Night", "Commercials", "Music", "Learning", "Holidays" };
        int old_map[8] = { -1, -1, -1, -1, -1, -1, -1, -1 };
        char line[2000];
        int cur = -1;
        while (fgets(line, sizeof(line), f)) {
            line[strcspn(line, "\r\n")] = 0;
            if (line[0] == 'C' && line[1] == '\t') {                      // a channel
                char* fld[5] = { 0 }; int nf = 0;
                fld[nf++] = line;
                for (char* p = line; *p && nf < 5; p++) if (*p == '\t') { *p = 0; fld[nf++] = p + 1; }
                if (nf < 3) { cur = -1; continue; }
                cur = add_chan_locked(fld[2], atoi(fld[1]));
                if (cur >= 0 && nf >= 5) { ch[cur].pos_item = atoi(fld[3]); ch[cur].pos_ms = atof(fld[4]); }
            } else if (line[0] == 'I' && line[1] == '\t') {               // a program in it
                MineItem m;
                if (cur >= 0 && ch[cur].n < MINE_ITEMS && parse_item(line, &m)) { ch[cur].items[ch[cur].n++] = m; n++; }
            } else if (line[0] >= '0' && line[0] <= '7' && line[1] == '\t') {   // (the first version: cat<TAB>...)
                int cat = line[0] - '0';
                if (old_map[cat] < 0) old_map[cat] = add_chan_locked(OLD[cat], 0);
                MineItem m;
                int c = old_map[cat];
                if (c >= 0 && ch[c].n < MINE_ITEMS && parse_item(line, &m)) { ch[c].items[ch[c].n++] = m; n++; }
            }
        }
        fclose(f);
    }
    if (!nch) add_chan_locked("My Channel", 0);                          // you start with one
    for (int c = 0; c < nch; c++) advance(&ch[c], 0);
    log_printf("mine: %d channel%s, %d program%s kept", nch, nch == 1 ? "" : "s", n, n == 1 ? "" : "s");
}

static void changed_locked(void) { version++; save_locked(); }

int mine_new_channel(const char* name) {
    LOCK();
    int c = add_chan_locked(name, 0);
    if (c >= 0) changed_locked();
    UNLOCK();
    if (c >= 0) log_printf("mine: new channel \"%s\"", ch[c].name);
    return c;
}
void mine_rename(int c, const char* name) {
    if (c < 0 || c >= nch || !name || !name[0]) return;
    LOCK();
    snprintf(ch[c].name, sizeof(ch[c].name), "%s", name);
    clean(ch[c].name);
    changed_locked();
    UNLOCK();
}
void mine_delete_channel(int c) {
    if (c < 0 || c >= nch) return;
    LOCK();
    if (watching == c) watching = -1; else if (watching > c) watching--;
    free(ch[c].items);
    memmove(&ch[c], &ch[c + 1], sizeof(MineChan) * (size_t)(nch - c - 1));
    nch--;
    if (!nch) add_chan_locked("My Channel", 0);
    changed_locked();
    UNLOCK();
}
void mine_move_channel(int c, int dir) {
    int d = c + dir;
    if (c < 0 || c >= nch || d < 0 || d >= nch) return;
    LOCK();
    MineChan t = ch[c]; ch[c] = ch[d]; ch[d] = t;
    if (watching == c) watching = d; else if (watching == d) watching = c;
    changed_locked();
    UNLOCK();
}

static int find_item(int c, const char* key, double file_ms) {
    for (int i = 0; i < ch[c].n; i++)
        if (!strcmp(ch[c].items[i].key, key) && fabs(ch[c].items[i].file_ms - file_ms) < 2000) return i;
    return -1;
}
bool mine_add(int c, const MineItem* it) {
    if (c < 0 || c >= nch || ch[c].n >= MINE_ITEMS || find_item(c, it->key, it->file_ms) >= 0) return false;
    if (it->length_ms < 5000 || !(it->url[0] || it->archive_id[0])) return false;
    LOCK();
    MineItem m = *it;
    clean(m.title); clean(m.year); clean(m.archive_id); clean(m.url); clean(m.key);
    ch[c].items[ch[c].n++] = m;
    changed_locked();
    UNLOCK();
    log_printf("mine: kept \"%.60s\" (%.0f s) in %s", it->title, it->length_ms / 1000, ch[c].name);
    return true;
}
void mine_remove_at(int c, int i) {
    if (c < 0 || c >= nch || i < 0 || i >= ch[c].n) return;
    LOCK();
    memmove(&ch[c].items[i], &ch[c].items[i + 1], sizeof(MineItem) * (size_t)(ch[c].n - i - 1));
    ch[c].n--;
    if (ch[c].pos_item > i) ch[c].pos_item--;
    else if (ch[c].pos_item == i) ch[c].pos_ms = 0;
    advance(&ch[c], 0);
    changed_locked();
    UNLOCK();
    log_printf("mine: removed a program from %s (%d left)", ch[c].name, ch[c].n);
}
bool mine_remove(int c, const char* key, double file_ms) {
    if (c < 0 || c >= nch) return false;
    int i = find_item(c, key, file_ms);
    if (i < 0) return false;
    mine_remove_at(c, i);
    return true;
}
void mine_move_item(int c, int i, int dir) {
    int d = i + dir;
    if (c < 0 || c >= nch || i < 0 || d < 0 || i >= ch[c].n || d >= ch[c].n) return;
    LOCK();
    MineItem t = ch[c].items[i]; ch[c].items[i] = ch[c].items[d]; ch[c].items[d] = t;
    if (ch[c].pos_item == i) ch[c].pos_item = d; else if (ch[c].pos_item == d) ch[c].pos_item = i;
    changed_locked();
    UNLOCK();
}
void mine_play_from(int c, int i) {
    if (c < 0 || c >= nch || i < 0 || i >= ch[c].n) return;
    LOCK();
    ch[c].pos_item = i; ch[c].pos_ms = 0;
    if (watching == c) watching = -1;                // (the next tune starts it there, not further on)
    changed_locked();
    UNLOCK();
}

void mine_watch(const char* id, double now) {
    LOCK();
    int was = watching;
    if (watching >= 0 && watching < nch && now > anchor_ms) advance(&ch[watching], now - anchor_ms);
    watching = mine_find(id);
    // The player joins a couple of seconds ahead and waits for "live": starting the clock that
    // much later means it picks up exactly where you left it, and the wait isn't counted.
    anchor_ms = now + MINE_JOIN_MS; saved_at_ms = now;
    if (was >= 0 || watching >= 0) changed_locked();      // (only when one of yours is involved)
    UNLOCK();
}
void mine_tick(double now) {
    if (watching < 0 || now - saved_at_ms < 30000) return;
    LOCK();
    if (watching >= 0 && watching < nch) {                  // (save the place without moving the anchor)
        MineChan keep = ch[watching];
        if (now > anchor_ms) advance(&ch[watching], now - anchor_ms);
        save_locked();
        ch[watching].pos_item = keep.pos_item; ch[watching].pos_ms = keep.pos_ms;
    }
    saved_at_ms = now;
    UNLOCK();
}

static void jstr(char** out, size_t* len, size_t* cap, const char* s) {
    for (; ; s++) {
        if (*len + 8 >= *cap) { *cap = *cap * 2 + 256; *out = realloc(*out, *cap); }
        if (!*s) break;
        unsigned char c = (unsigned char)*s;
        if (c == '"' || c == '\\') { (*out)[(*len)++] = '\\'; (*out)[(*len)++] = (char)c; }
        else if (c < 0x20) (*len) += (size_t)sprintf(*out + *len, "\\u%04x", c);
        else (*out)[(*len)++] = (char)c;
    }
}
static void jraw(char** out, size_t* len, size_t* cap, const char* s) {
    size_t n = strlen(s);
    if (*len + n + 8 >= *cap) { *cap = (*cap + n) * 2 + 256; *out = realloc(*out, *cap); }
    memcpy(*out + *len, s, n); *len += n;
}

// Each channel with something in it: its programs, and where it carries on from - startMs is
// when its current program "began": the moment it was tuned (the one on now), or now (the rest)
// less how far into the program its place is.
char* mine_json(double now) {
    size_t len = 0, cap = 4096;
    char* o = malloc(cap);
    char num[200];
    if (lk) LOCK();
    jraw(&o, &len, &cap, "[");
    bool first = true;
    for (int c = 0; c < nch; c++) {
        MineChan* m = &ch[c];
        if (!m->n) continue;
        double at = c == watching ? anchor_ms : now;
        if (!first) jraw(&o, &len, &cap, ",");
        first = false;
        snprintf(num, sizeof(num), "{\"id\":\"my-%d\",\"dial\":\"\",\"color\":\"%s\",\"startItem\":%d,\"startMs\":%.0f,\"name\":\"",
                 m->id, COLORS[c % MINE_CHANNELS], m->pos_item, at - m->pos_ms);
        jraw(&o, &len, &cap, num); jstr(&o, &len, &cap, m->name);
        snprintf(num, sizeof(num), "\",\"description\":\"Your channel: %d kept program%s in a loop.\",\"items\":[", m->n, m->n == 1 ? "" : "s");
        jraw(&o, &len, &cap, num);
        for (int i = 0; i < m->n; i++) {
            const MineItem* it = &m->items[i];
            jraw(&o, &len, &cap, i ? ",{\"title\":\"" : "{\"title\":\""); jstr(&o, &len, &cap, it->title);
            jraw(&o, &len, &cap, "\",\"year\":\""); jstr(&o, &len, &cap, it->year);
            jraw(&o, &len, &cap, "\",\"archiveId\":\""); jstr(&o, &len, &cap, it->archive_id);
            jraw(&o, &len, &cap, "\",\"url\":\""); jstr(&o, &len, &cap, it->url);
            jraw(&o, &len, &cap, "\",\"key\":\""); jstr(&o, &len, &cap, it->key);
            snprintf(num, sizeof(num), "\",\"fileMs\":%.0f,\"lengthMs\":%.0f,\"moov\":%.0f}", it->file_ms, it->length_ms, it->moov);
            jraw(&o, &len, &cap, num);
        }
        jraw(&o, &len, &cap, "]}");
    }
    jraw(&o, &len, &cap, "]");
    o[len] = 0;
    if (lk) UNLOCK();
    return o;
}
