// Profiles (3DS parity): up to 4 ("Main" first). A normal profile keeps a list of
// hidden channels; a kid profile keeps a list of allowed ones and needs the 4-digit
// PIN to switch away, edit profiles or open the APP page. Hidden channels are
// skipped everywhere (up/down, the guide, the dial, Spelunk). Favorite shows and
// favorite channels are kept per profile. Stored in settings.txt:
//   profile=<current index>   prof.<i>=<id>|<kid 0/1>|<name>|<channel list>|<favorite channels>
//   kidpin=<4 digits>
#pragma once
#include <stdbool.h>
#include <stdio.h>

#define PROF_MAX 4
#define PROF_NAME 18

typedef struct {
    int  id;                  // stable (its favorites file: id 0 = favorites.txt, else favorites-<id>.txt)
    bool kid;
    char name[PROF_NAME];
    char list[3000];          // ",a,b,": hidden channels (normal) / allowed channels (kid)
    char favch[1600];         // ",a,b,": favorite channels
} Profile;

void     prof_defaults(void);                        // just "Main" (before loading settings)
bool     prof_load_line(const char* k, const char* v);   // true if it was a profile key
void     prof_save(FILE* f);
int      prof_count(void);
int      prof_cur(void);
Profile* prof_at(int i);
Profile* prof_me(void);
void     prof_select(int i);
int      prof_add(const char* name);                 // -1 if full
void     prof_delete(int i);                          // (never the last one)
void     prof_set_kid(int i, bool kid, const char* const* visible_ids, int n);   // kid on: allowed = what's visible now
bool     prof_shows(const Profile* p, const char* chan_id);
void     prof_set_shown(Profile* p, const char* chan_id, bool show);
bool     prof_chan_fav(const char* chan_id);
bool     prof_toggle_chan_fav(const char* chan_id);   // the new state
const char* prof_pin(void);                           // "" = none set yet
void     prof_set_pin(const char* pin);
void     prof_fav_file(char* out, size_t n, const char* dir);   // favorite shows file of the current profile
