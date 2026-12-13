// Background extras: show facts, the update check / Switch self-update, PNG screenshots.
#include "extras.h"
#include "http.h"
#include "log.h"
#include "platform.h"
#include <SDL.h>
#include <ctype.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#ifndef __SWITCH__
#include <zlib.h>
#endif

static SDL_Thread* th;
static SDL_mutex* lk;
static volatile int quit;
static char s_ca[600];

// ------------------------------------------------------------------ small JSON helpers
// Finds "key": in j (from p) and copies its string value (escapes decoded) into out.
static const char* json_str(const char* j, const char* key, char* out, size_t n) {
    char pat[64]; snprintf(pat, sizeof(pat), "\"%s\"", key);
    const char* p = j ? strstr(j, pat) : NULL;
    if (!p) return NULL;
    p += strlen(pat);
    while (*p == ' ' || *p == ':' || *p == '\t' || *p == '\n' || *p == '\r') p++;
    if (*p != '"') return NULL;
    p++;
    size_t w = 0;
    while (*p && *p != '"') {
        unsigned cp = 0;
        if (*p == '\\' && p[1]) {
            p++;
            switch (*p) {
            case 'n': case 'r': case 't': cp = ' '; break;
            case 'u': { char hx[5] = { 0 }; memcpy(hx, p + 1, 4); cp = (unsigned)strtoul(hx, NULL, 16); p += 4; break; }
            default: cp = (unsigned char)*p; break;
            }
            p++;
            if (cp >= 0xD800 && cp < 0xE000) cp = '?';               // (surrogate pairs: rare in summaries)
            if (cp < 0x80) { if (w + 1 < n) out[w++] = (char)cp; }
            else if (cp < 0x800) { if (w + 2 < n) { out[w++] = (char)(0xC0 | cp >> 6); out[w++] = (char)(0x80 | (cp & 63)); } }
            else if (w + 3 < n) { out[w++] = (char)(0xE0 | cp >> 12); out[w++] = (char)(0x80 | ((cp >> 6) & 63)); out[w++] = (char)(0x80 | (cp & 63)); }
        } else { if (w + 1 < n) out[w++] = *p; p++; }
    }
    out[w] = 0;
    return p;
}
static long long json_num(const char* j, const char* key) {
    char pat[64]; snprintf(pat, sizeof(pat), "\"%s\"", key);
    const char* p = j ? strstr(j, pat) : NULL;
    if (!p) return -1;
    p += strlen(pat);
    while (*p == ' ' || *p == ':') p++;
    return atoll(p);
}
static void url_enc(const char* in, char* out, size_t n, bool wiki) {
    size_t w = 0;
    for (const unsigned char* p = (const unsigned char*)in; *p && w + 4 < n; p++) {
        if (wiki && *p == ' ') out[w++] = '_';
        else if (isalnum(*p) || strchr("-_.~()", *p)) out[w++] = (char)*p;
        else w += (size_t)snprintf(out + w, n - w, "%%%02X", *p);
    }
    out[w] = 0;
}
// Plain text from HTML-ish descriptions: tags out, entities for the common few, spaces collapsed.
static void plain(char* s, size_t cap) {
    size_t w = 0; bool tag = false, sp = false;
    for (size_t r = 0; s[r]; r++) {
        char c = s[r];
        if (c == '<') { tag = true; continue; }
        if (tag) { if (c == '>') { tag = false; if (!sp && w) { s[w++] = ' '; sp = true; } } continue; }
        if (c == '&') {
            const char* e = s + r;
            const char* rep = !strncmp(e, "&amp;", 5) ? "&" : !strncmp(e, "&quot;", 6) ? "\"" : !strncmp(e, "&#39;", 5) ? "'" : !strncmp(e, "&nbsp;", 6) ? " " : !strncmp(e, "&lt;", 4) ? "<" : !strncmp(e, "&gt;", 4) ? ">" : NULL;
            if (rep) { const char* semi = strchr(e, ';'); r = (size_t)(semi - s); c = rep[0]; }
        }
        if (c == '\n' || c == '\r' || c == '\t') c = ' ';
        if (c == ' ') { if (sp || !w) continue; sp = true; } else sp = false;
        s[w++] = c;
    }
    while (w && s[w - 1] == ' ') w--;
    s[w] = 0;
    if (w > cap - 4) { size_t k = cap - 4; while (k > 0 && s[k] != ' ') k--; strcpy(s + (k ? k : cap - 4), "..."); }
}

// ------------------------------------------------------------------ facts
#define NFACTS 96
static struct { char key[200]; char text[520]; bool done; uint64_t used; } facts[NFACTS];
static struct { char title[160], year[8], archive[160]; bool want; } fq;     // the one being asked for

static int fact_slot(const char* key, bool make) {
    int lru = 0;
    for (int i = 0; i < NFACTS; i++) {
        if (facts[i].key[0] && !strcmp(facts[i].key, key)) return i;
        if (facts[i].used < facts[lru].used) lru = i;
    }
    if (!make) return -1;
    memset(&facts[lru], 0, sizeof(facts[lru]));
    snprintf(facts[lru].key, sizeof(facts[lru].key), "%s", key);
    return lru;
}

const char* facts_get(const char* title, const char* year, const char* archive_id) {
    if (!title || !title[0] || !lk) return NULL;
    char key[200]; snprintf(key, sizeof(key), "%s|%s", title, year ? year : "");
    const char* r = NULL;
    SDL_LockMutex(lk);
    int i = fact_slot(key, false);
    if (i >= 0) { facts[i].used = SDL_GetTicks64(); if (facts[i].done) r = facts[i].text; }
    else if (!fq.want || strcmp(fq.title, title)) {
        snprintf(fq.title, sizeof(fq.title), "%s", title);
        snprintf(fq.year, sizeof(fq.year), "%s", year ? year : "");
        snprintf(fq.archive, sizeof(fq.archive), "%s", archive_id ? archive_id : "");
        fq.want = true;
    }
    SDL_UnlockMutex(lk);
    return r;
}

static bool wiki_try(Http* h, const char* name, char* out, size_t n) {
    char enc[400], url[600], *body = NULL; size_t len = 0;
    url_enc(name, enc, sizeof(enc), true);
    snprintf(url, sizeof(url), "https://en.wikipedia.org/api/rest_v1/page/summary/%s", enc);
    int st = http_get(h, url, &body, &len, 1u << 20);
    bool ok = false;
    if (st == 200 && body) {
        char type[40] = "";
        json_str(body, "type", type, sizeof(type));
        if (strcmp(type, "disambiguation") && json_str(body, "extract", out, n) && strlen(out) > 40) ok = true;
    }
    free(body);
    return ok;
}

static void facts_lookup(Http* h, const char* title, const char* year, const char* archive, char* out, size_t n) {
    out[0] = 0;
    char t[160];
    snprintf(t, sizeof(t), "%s", title);
    char* paren = strstr(t, " (");                       // "Saturday Morning (April '93)" -> "Saturday Morning"
    if (paren && paren > t) *paren = 0;
    char tries[3][200]; int nt = 0;
    if (year && year[0]) snprintf(tries[nt++], sizeof(tries[0]), "%s (%s film)", t, year);
    snprintf(tries[nt++], sizeof(tries[0]), "%s", t);
    char* colon = strchr(t, ':');                        // a series: "Star Trek: The High Ground" -> "Star Trek"
    if (colon && colon > t) { *colon = 0; snprintf(tries[nt++], sizeof(tries[0]), "%s", t); }
    for (int i = 0; i < nt && !quit; i++) if (wiki_try(h, tries[i], out, n)) { plain(out, n); log_printf("facts: %s (Wikipedia: %s)", title, tries[i]); return; }
    if (archive && archive[0]) {
        char id[160], url[400], *body = NULL; size_t len = 0;
        snprintf(id, sizeof(id), "%s", archive);
        char* sl = strchr(id, '/'); if (sl) *sl = 0;
        snprintf(url, sizeof(url), "https://archive.org/metadata/%s/metadata/description", id);
        if (http_get(h, url, &body, &len, 1u << 20) == 200 && body) {
            const char* p = strstr(body, "\"result\"");
            if (p) {
                const char* q = strchr(p, ':');
                while (q && (*q == ':' || *q == ' ' || *q == '[')) q++;
                char tmp[1200] = "";
                if (q && *q == '"') { char fake[1300]; snprintf(fake, sizeof(fake), "{\"x\":%.1200s", q); json_str(fake, "x", tmp, sizeof(tmp)); }
                snprintf(out, n, "%s", tmp);
                plain(out, n);
                if (out[0]) log_printf("facts: %s (archive.org description)", title);
            }
        }
        free(body);
    }
    if (!out[0]) log_printf("facts: none for %s", title);
}

// ------------------------------------------------------------------ updates
static struct {
    char repo[96], cur[24], asset[64];
    volatile int want_check, state;                     // state: upd_state()
    char latest[24], page[300], url[600], digest[80];
    long long size;
    volatile int want_install, istate, ipct;
    char ipath[600], imsg[160];
} up;

static int vcmp(const char* a, const char* b) {
    int x[3] = { 0 }, y[3] = { 0 };
    if (*a == 'v') a++;
    if (*b == 'v') b++;
    sscanf(a, "%d.%d.%d", &x[0], &x[1], &x[2]);
    sscanf(b, "%d.%d.%d", &y[0], &y[1], &y[2]);
    for (int i = 0; i < 3; i++) if (x[i] != y[i]) return x[i] < y[i] ? -1 : 1;
    return 0;
}

void upd_check(const char* repo, const char* current, const char* asset) {
    if (!lk) return;
    SDL_LockMutex(lk);
    snprintf(up.repo, sizeof(up.repo), "%s", repo);
    snprintf(up.cur, sizeof(up.cur), "%s", current);
    snprintf(up.asset, sizeof(up.asset), "%s", asset ? asset : "");
    up.state = 0; up.want_check = 1;
    SDL_UnlockMutex(lk);
}
int upd_state(char* ver, size_t n) {
    if (ver && n) { SDL_LockMutex(lk); snprintf(ver, n, "%s", up.latest); SDL_UnlockMutex(lk); }
    return up.state;
}
const char* upd_page_url(void) { return up.page[0] ? up.page : NULL; }
void upd_install(const char* path) {
    if (!lk || up.state != 2) return;
    SDL_LockMutex(lk);
    snprintf(up.ipath, sizeof(up.ipath), "%s", path);
    up.istate = 1; up.ipct = 0; up.imsg[0] = 0; up.want_install = 1;
    SDL_UnlockMutex(lk);
}
int upd_install_state(int* pct, char* msg, size_t n) {
    if (pct) *pct = up.ipct;
    if (msg && n) { SDL_LockMutex(lk); snprintf(msg, n, "%s", up.imsg); SDL_UnlockMutex(lk); }
    return up.istate;
}

static void do_check(Http* h) {
    char url[300], *body = NULL; size_t len = 0;
    snprintf(url, sizeof(url), "https://api.github.com/repos/%s/releases/latest", up.repo);
    int st = http_get(h, url, &body, &len, 4u << 20);
    if (st != 200 || !body) { log_printf("update: check failed (HTTP %d %s)", st, http_error(h)); up.state = -1; free(body); return; }
    char tag[24] = "", page[300] = "";
    json_str(body, "tag_name", tag, sizeof(tag));
    json_str(body, "html_url", page, sizeof(page));
    char durl[600] = "", dig[80] = ""; long long size = -1;
    if (up.asset[0]) {                                   // the asset: its download address, size and digest
        char pat[110]; snprintf(pat, sizeof(pat), "\"name\":\"%s\"", up.asset);   // (the API's JSON is compact)
        const char* a = strstr(body, pat);
        if (!a) { snprintf(pat, sizeof(pat), "\"%s\"", up.asset); a = strstr(body, pat); }
        if (a) {
            char win[4096]; snprintf(win, sizeof(win), "%.4000s", a);
            json_str(win, "browser_download_url", durl, sizeof(durl));
            json_str(win, "digest", dig, sizeof(dig));
            size = json_num(win, "size");
        }
    }
    SDL_LockMutex(lk);
    snprintf(up.latest, sizeof(up.latest), "%s", tag[0] == 'v' ? tag + 1 : tag);
    snprintf(up.page, sizeof(up.page), "%s", page);
    snprintf(up.url, sizeof(up.url), "%s", durl);
    snprintf(up.digest, sizeof(up.digest), "%s", dig);
    up.size = size;
    up.state = tag[0] && vcmp(up.cur, tag) < 0 ? 2 : 1;
    SDL_UnlockMutex(lk);
    log_printf("update: newest release %s (this is %s)%s", tag, up.cur, up.state == 2 ? " - newer" : "");
    free(body);
}

static void fail_install(const char* m) {
    SDL_LockMutex(lk); snprintf(up.imsg, sizeof(up.imsg), "%s", m); up.istate = -1; SDL_UnlockMutex(lk);
    log_printf("update: install failed: %s", m);
}

static void do_install(Http* h) {
    if (!up.url[0]) { fail_install("No download for this release"); return; }
    char* body = NULL; size_t len = 0;
    log_printf("update: downloading %s (%lld bytes)", up.url, up.size);
    // (progress: watched from the worker loop through http_total_bytes; see upd_progress below)
    up.ipct = 1;
    int st = http_get(h, up.url, &body, &len, 128u << 20);
    if (st != 200 || !body || !len) { free(body); fail_install("The download didn't finish"); return; }
    if (up.size > 0 && (long long)len != up.size) { free(body); fail_install("The download was the wrong size"); return; }
    char hex[65];
    sha256_hex(body, len, hex);
    const char* want = strncmp(up.digest, "sha256:", 7) ? NULL : up.digest + 7;
    if (!want || strcmp(hex, want)) { free(body); fail_install(want ? "The download didn't match GitHub's fingerprint" : "GitHub gave no fingerprint to check"); return; }
    log_printf("update: SHA-256 matches (%s)", hex);
    char tmp[620], bak[620];
    snprintf(tmp, sizeof(tmp), "%s.new", up.ipath);
    snprintf(bak, sizeof(bak), "%s.bak", up.ipath);
    FILE* f = fopen(tmp, "wb");
    if (!f) { free(body); fail_install("Couldn't write to the SD card"); return; }
    size_t wr = fwrite(body, 1, len, f);
    bool ok = fclose(f) == 0 && wr == len;
    free(body);
    if (!ok) { remove(tmp); fail_install("Couldn't write the new version (SD card full?)"); return; }
#ifdef __SWITCH__
    // The running .nro stays in use until the app closes (its RomFS is read from it): the new one
    // goes in on the way out (platform_switch.c), then the Homebrew Menu starts it.
    plat_replace_on_exit(tmp, up.ipath);
    (void)bak;
    SDL_LockMutex(lk); up.istate = 2; up.ipct = 100; SDL_UnlockMutex(lk);
    log_printf("update: v%s ready at %s - it replaces %s when SPELUNKR closes", up.latest, tmp, up.ipath);
    return;
#endif
    remove(bak);
    if (rename(up.ipath, bak) != 0) log_printf("update: no old copy to keep at %s", up.ipath);
    if (rename(tmp, up.ipath) != 0) { rename(bak, up.ipath); remove(tmp); fail_install("Couldn't replace the app file"); return; }
    remove(bak);
    SDL_LockMutex(lk); up.istate = 2; up.ipct = 100; SDL_UnlockMutex(lk);
    log_printf("update: v%s installed at %s", up.latest, up.ipath);
}

// ------------------------------------------------------------------ worker
static int worker(void* arg) {
    (void)arg;
    Http* h = http_new(s_ca[0] ? s_ca : NULL);
    if (!h) return 0;
    http_set_cancel(h, &quit);
    while (!quit) {
        if (up.want_check) { up.want_check = 0; do_check(h); continue; }
        if (up.want_install) { up.want_install = 0; do_install(h); continue; }
        char title[160] = "", year[8] = "", archive[160] = "";
        SDL_LockMutex(lk);
        if (fq.want) { snprintf(title, sizeof(title), "%s", fq.title); snprintf(year, sizeof(year), "%s", fq.year); snprintf(archive, sizeof(archive), "%s", fq.archive); fq.want = false; }
        SDL_UnlockMutex(lk);
        if (title[0]) {
            char key[200]; snprintf(key, sizeof(key), "%s|%s", title, year);
            SDL_LockMutex(lk); bool have = fact_slot(key, false) >= 0; SDL_UnlockMutex(lk);
            if (!have) {
                static char text[2048];
                facts_lookup(h, title, year, archive, text, 512);
                SDL_LockMutex(lk);
                int i = fact_slot(key, true);
                snprintf(facts[i].text, sizeof(facts[i].text), "%s", text);
                facts[i].done = true; facts[i].used = SDL_GetTicks64();
                SDL_UnlockMutex(lk);
            }
            continue;
        }
        SDL_Delay(120);
    }
    http_free(h);
    return 0;
}

void extras_start(const char* ca_path, const char* cache_dir) {
    (void)cache_dir;
    snprintf(s_ca, sizeof(s_ca), "%s", ca_path ? ca_path : "");
    lk = SDL_CreateMutex();
    th = SDL_CreateThread(worker, "extras", NULL);
}
void extras_stop(void) {
    quit = 1;
    if (th) SDL_WaitThread(th, NULL);
    th = NULL;
}

// ------------------------------------------------------------------ SHA-256 (FIPS 180-4)
static const uint32_t K256[64] = {
    0x428a2f98,0x71374491,0xb5c0fbcf,0xe9b5dba5,0x3956c25b,0x59f111f1,0x923f82a4,0xab1c5ed5,0xd807aa98,0x12835b01,0x243185be,0x550c7dc3,0x72be5d74,0x80deb1fe,0x9bdc06a7,0xc19bf174,
    0xe49b69c1,0xefbe4786,0x0fc19dc6,0x240ca1cc,0x2de92c6f,0x4a7484aa,0x5cb0a9dc,0x76f988da,0x983e5152,0xa831c66d,0xb00327c8,0xbf597fc7,0xc6e00bf3,0xd5a79147,0x06ca6351,0x14292967,
    0x27b70a85,0x2e1b2138,0x4d2c6dfc,0x53380d13,0x650a7354,0x766a0abb,0x81c2c92e,0x92722c85,0xa2bfe8a1,0xa81a664b,0xc24b8b70,0xc76c51a3,0xd192e819,0xd6990624,0xf40e3585,0x106aa070,
    0x19a4c116,0x1e376c08,0x2748774c,0x34b0bcb5,0x391c0cb3,0x4ed8aa4a,0x5b9cca4f,0x682e6ff3,0x748f82ee,0x78a5636f,0x84c87814,0x8cc70208,0x90befffa,0xa4506ceb,0xbef9a3f7,0xc67178f2 };
#define ROR(x, n) (((x) >> (n)) | ((x) << (32 - (n))))
static void sha_block(uint32_t st[8], const uint8_t* b) {
    uint32_t w[64];
    for (int i = 0; i < 16; i++) w[i] = (uint32_t)b[i * 4] << 24 | (uint32_t)b[i * 4 + 1] << 16 | (uint32_t)b[i * 4 + 2] << 8 | b[i * 4 + 3];
    for (int i = 16; i < 64; i++) {
        uint32_t s0 = ROR(w[i - 15], 7) ^ ROR(w[i - 15], 18) ^ (w[i - 15] >> 3), s1 = ROR(w[i - 2], 17) ^ ROR(w[i - 2], 19) ^ (w[i - 2] >> 10);
        w[i] = w[i - 16] + s0 + w[i - 7] + s1;
    }
    uint32_t a = st[0], b2 = st[1], c = st[2], d = st[3], e = st[4], f = st[5], g = st[6], hh = st[7];
    for (int i = 0; i < 64; i++) {
        uint32_t S1 = ROR(e, 6) ^ ROR(e, 11) ^ ROR(e, 25), ch = (e & f) ^ (~e & g), t1 = hh + S1 + ch + K256[i] + w[i];
        uint32_t S0 = ROR(a, 2) ^ ROR(a, 13) ^ ROR(a, 22), mj = (a & b2) ^ (a & c) ^ (b2 & c), t2 = S0 + mj;
        hh = g; g = f; f = e; e = d + t1; d = c; c = b2; b2 = a; a = t1 + t2;
    }
    st[0] += a; st[1] += b2; st[2] += c; st[3] += d; st[4] += e; st[5] += f; st[6] += g; st[7] += hh;
}
void sha256_hex(const void* data, size_t len, char out[65]) {
    uint32_t st[8] = { 0x6a09e667, 0xbb67ae85, 0x3c6ef372, 0xa54ff53a, 0x510e527f, 0x9b05688c, 0x1f83d9ab, 0x5be0cd19 };
    const uint8_t* p = data;
    size_t i = 0;
    for (; i + 64 <= len; i += 64) sha_block(st, p + i);
    uint8_t tail[128] = { 0 };
    size_t r = len - i;
    memcpy(tail, p + i, r);
    tail[r] = 0x80;
    size_t tl = r + 1 + 8 <= 64 ? 64 : 128;
    uint64_t bits = (uint64_t)len * 8;
    for (int k = 0; k < 8; k++) tail[tl - 1 - k] = (uint8_t)(bits >> (8 * k));
    sha_block(st, tail);
    if (tl == 128) sha_block(st, tail + 64);
    for (int k = 0; k < 8; k++) snprintf(out + k * 8, 9, "%08x", st[k]);
}

// ------------------------------------------------------------------ PNG
#ifndef __SWITCH__
static void be32(uint8_t* p, uint32_t v) { p[0] = (uint8_t)(v >> 24); p[1] = (uint8_t)(v >> 16); p[2] = (uint8_t)(v >> 8); p[3] = (uint8_t)v; }
static bool chunk(FILE* f, const char* type, const uint8_t* data, uint32_t n) {
    uint8_t hdr[8]; be32(hdr, n); memcpy(hdr + 4, type, 4);
    uLong crc = crc32(0, (const Bytef*)type, 4);
    if (n) crc = crc32(crc, data, n);
    uint8_t c[4]; be32(c, (uint32_t)crc);
    return fwrite(hdr, 1, 8, f) == 8 && (!n || fwrite(data, 1, n, f) == n) && fwrite(c, 1, 4, f) == 4;
}
bool png_write_rgba(const char* path, const uint8_t* rgba, int w, int h, int pitch) {
    size_t raw_n = (size_t)h * ((size_t)w * 3 + 1);
    uint8_t* raw = malloc(raw_n);
    if (!raw) return false;
    for (int y = 0; y < h; y++) {                      // RGB rows, filter 0 (alpha dropped: screenshots are opaque)
        uint8_t* d = raw + (size_t)y * ((size_t)w * 3 + 1);
        const uint8_t* s = rgba + (size_t)y * (size_t)pitch;
        *d++ = 0;
        for (int x = 0; x < w; x++) { d[0] = s[0]; d[1] = s[1]; d[2] = s[2]; d += 3; s += 4; }
    }
    uLongf zn = compressBound((uLong)raw_n);
    uint8_t* z = malloc(zn);
    bool ok = z && compress2(z, &zn, raw, (uLong)raw_n, 6) == Z_OK;
    free(raw);
    FILE* f = ok ? fopen(path, "wb") : NULL;
    if (f) {
        static const uint8_t sig[8] = { 137, 80, 78, 71, 13, 10, 26, 10 };
        uint8_t ihdr[13]; be32(ihdr, (uint32_t)w); be32(ihdr + 4, (uint32_t)h);
        ihdr[8] = 8; ihdr[9] = 2; ihdr[10] = ihdr[11] = ihdr[12] = 0;
        ok = fwrite(sig, 1, 8, f) == 8 && chunk(f, "IHDR", ihdr, 13) && chunk(f, "IDAT", z, (uint32_t)zn) && chunk(f, "IEND", NULL, 0);
        ok = (fclose(f) == 0) && ok;
    } else ok = false;
    free(z);
    return ok;
}
#else
bool png_write_rgba(const char* path, const uint8_t* rgba, int w, int h, int pitch) { (void)path; (void)rgba; (void)w; (void)h; (void)pitch; return false; }
#endif
