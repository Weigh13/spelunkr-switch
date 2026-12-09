#include "profiles.h"
#include <stdlib.h>
#include <string.h>

static Profile prof[PROF_MAX];
static int nprof, cur;
static char pin[8];

void prof_defaults(void) {
    memset(prof, 0, sizeof(prof));
    nprof = 1; cur = 0;
    snprintf(prof[0].name, sizeof(prof[0].name), "Main");
    snprintf(prof[0].list, sizeof(prof[0].list), ",");
    snprintf(prof[0].favch, sizeof(prof[0].favch), ",");
    pin[0] = 0;
}

static void field(char** p, char* out, size_t n) {   // next '|'-separated field
    char* bar = strchr(*p, '|');
    size_t k = bar ? (size_t)(bar - *p) : strlen(*p);
    if (k >= n) k = n - 1;
    memcpy(out, *p, k); out[k] = 0;
    *p = bar ? bar + 1 : *p + strlen(*p);
}

static void norm_list(char* s, size_t n) {           // make it ",a,b," (or ",")
    char t[3100];
    snprintf(t, sizeof(t), ",%s,", s);
    char o[3100]; size_t k = 0;                      // (repeated commas collapse)
    for (size_t i = 0; t[i] && k + 1 < sizeof(o); i++) { if (t[i] == ',' && k && o[k - 1] == ',') continue; o[k++] = t[i]; }
    o[k] = 0;
    snprintf(s, n, "%s", o);
}

bool prof_load_line(const char* k, const char* v) {
    if (!strcmp(k, "profile")) { cur = atoi(v); return true; }
    if (!strcmp(k, "kidpin")) { snprintf(pin, sizeof(pin), "%.4s", v); return true; }
    if (strncmp(k, "prof.", 5)) return false;
    int i = atoi(k + 5);
    if (i < 0 || i >= PROF_MAX) return true;
    char buf[5000], tmp[16];
    snprintf(buf, sizeof(buf), "%s", v);
    char* p = buf;
    Profile* q = &prof[i];
    memset(q, 0, sizeof(*q));
    field(&p, tmp, sizeof(tmp)); q->id = atoi(tmp);
    field(&p, tmp, sizeof(tmp)); q->kid = atoi(tmp) != 0;
    field(&p, q->name, sizeof(q->name));
    field(&p, q->list, sizeof(q->list)); norm_list(q->list, sizeof(q->list));
    field(&p, q->favch, sizeof(q->favch)); norm_list(q->favch, sizeof(q->favch));
    if (!q->name[0]) snprintf(q->name, sizeof(q->name), "Profile %d", i + 1);
    if (i + 1 > nprof) nprof = i + 1;
    return true;
}

void prof_save(FILE* f) {
    fprintf(f, "profile=%d\nkidpin=%s\n", cur, pin);
    for (int i = 0; i < nprof; i++)
        fprintf(f, "prof.%d=%d|%d|%s|%s|%s\n", i, prof[i].id, prof[i].kid ? 1 : 0, prof[i].name, prof[i].list, prof[i].favch);
}

int prof_count(void) { return nprof; }
int prof_cur(void) { return cur >= 0 && cur < nprof ? cur : 0; }
Profile* prof_at(int i) { return i >= 0 && i < nprof ? &prof[i] : NULL; }
Profile* prof_me(void) { return &prof[prof_cur()]; }
void prof_select(int i) { if (i >= 0 && i < nprof) cur = i; }

int prof_add(const char* name) {
    if (nprof >= PROF_MAX) return -1;
    int id = 1;
    for (bool used = true; used; ) {                 // a fresh id (favorites files never get mixed up)
        used = false;
        for (int i = 0; i < nprof; i++) if (prof[i].id == id) { used = true; id++; }
    }
    Profile* q = &prof[nprof];
    memset(q, 0, sizeof(*q));
    q->id = id;
    snprintf(q->name, sizeof(q->name), "%s", name && name[0] ? name : "New profile");
    for (char* c = q->name; *c; c++) if (*c == '|' || *c == '\n' || *c == '\r') *c = ' ';
    snprintf(q->list, sizeof(q->list), ",");
    snprintf(q->favch, sizeof(q->favch), ",");
    return nprof++;
}

void prof_delete(int i) {
    if (nprof <= 1 || i < 0 || i >= nprof) return;
    memmove(&prof[i], &prof[i + 1], sizeof(Profile) * (size_t)(nprof - i - 1));
    nprof--;
    if (cur == i) cur = 0;
    else if (cur > i) cur--;
}

void prof_set_kid(int i, bool kid, const char* const* visible_ids, int n) {
    Profile* q = prof_at(i);
    if (!q || q->kid == kid) return;
    q->kid = kid;
    snprintf(q->list, sizeof(q->list), ",");
    if (kid)                                        // allowed: what this profile could see until now
        for (int k = 0; k < n; k++) prof_set_shown(q, visible_ids[k], true);
}

static bool in_list(const char* list, const char* id) {
    char key[80]; snprintf(key, sizeof(key), ",%s,", id);
    return strstr(list, key) != NULL;
}
static void list_set(char* list, size_t n, const char* id, bool on) {
    char key[80]; snprintf(key, sizeof(key), ",%s,", id);
    char* at = strstr(list, key);
    if (on && !at) { size_t k = strlen(list); if (k + strlen(id) + 2 < n) snprintf(list + k, n - k, "%s,", id); }
    else if (!on && at) memmove(at, at + strlen(key) - 1, strlen(at + strlen(key) - 1) + 1);
}

bool prof_shows(const Profile* p, const char* id) { return p->kid ? in_list(p->list, id) : !in_list(p->list, id); }
void prof_set_shown(Profile* p, const char* id, bool show) { list_set(p->list, sizeof(p->list), id, p->kid ? show : !show); }
bool prof_chan_fav(const char* id) { return in_list(prof_me()->favch, id); }
bool prof_toggle_chan_fav(const char* id) {
    Profile* p = prof_me();
    bool on = !in_list(p->favch, id);
    list_set(p->favch, sizeof(p->favch), id, on);
    return on;
}

const char* prof_pin(void) { return pin; }
void prof_set_pin(const char* p) { snprintf(pin, sizeof(pin), "%.4s", p ? p : ""); }

void prof_fav_file(char* out, size_t n, const char* dir) {
    int id = prof_me()->id;
    if (id == 0) snprintf(out, n, "%sfavorites.txt", dir);
    else snprintf(out, n, "%sfavorites-%d.txt", dir, id);
}
