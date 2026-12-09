#include "favorites.h"
#include <stdio.h>
#include <string.h>
#include <ctype.h>

static char favs[FAV_MAX][120];
static int nfav;
static char file[800];

static void save(void) {
    FILE* f = fopen(file, "w");
    if (!f) return;
    for (int i = 0; i < nfav; i++) fprintf(f, "%s\n", favs[i]);
    fclose(f);
}

void fav_init(const char* path) {
    snprintf(file, sizeof(file), "%s", path);
    nfav = 0;
    FILE* f = fopen(file, "r");
    if (!f) return;
    char line[200];
    while (nfav < FAV_MAX && fgets(line, sizeof(line), f)) {
        line[strcspn(line, "\r\n")] = 0;
        if (line[0]) snprintf(favs[nfav++], sizeof(favs[0]), "%s", line);
    }
    fclose(f);
}

// Show name: everything before the last ": " (episode titles come after it), else the whole title.
// "MST3K: The Giant Spider Invasion" -> "MST3K"; "Serenity" -> "Serenity".
const char* fav_show_of(const char* title, char* out, int n) {
    snprintf(out, (size_t)n, "%s", title ? title : "");
    char* c = NULL;
    for (char* p = out; (p = strstr(p, ": ")); p += 2) c = p;
    if (c && c > out) *c = 0;
    return out;
}

static bool same(const char* a, const char* b) {
    for (; *a && *b; a++, b++) if (tolower((unsigned char)*a) != tolower((unsigned char)*b)) return false;
    return !*a && !*b;
}

static int find(const char* title) {
    char show[120]; fav_show_of(title, show, sizeof(show));
    if (!show[0]) return -1;
    for (int i = 0; i < nfav; i++) {
        if (same(favs[i], show)) return i;
        // A starred show also matches longer titles that start with it ("Star Trek: The Next
        // Generation" matches "Star Trek: The Next Generation: Encounter at Farpoint: Part 1").
        size_t k = strlen(favs[i]);
        if (k && !strncasecmp(title, favs[i], k) && title[k] == ':') return i;
    }
    return -1;
}

int fav_index(const char* title) { return title && title[0] ? find(title) : -1; }
bool fav_is(const char* title) { return title && title[0] && find(title) >= 0; }

bool fav_toggle(const char* title) {
    int i = find(title);
    if (i >= 0) { fav_remove(i); return false; }
    if (nfav >= FAV_MAX || !title || !title[0]) return false;
    fav_show_of(title, favs[nfav], sizeof(favs[0]));
    nfav++;
    save();
    return true;
}

int fav_count(void) { return nfav; }
const char* fav_get(int i) { return i >= 0 && i < nfav ? favs[i] : ""; }
void fav_remove(int i) {
    if (i < 0 || i >= nfav) return;
    memmove(favs[i], favs[i + 1], (size_t)(nfav - i - 1) * sizeof(favs[0]));
    nfav--;
    save();
}
