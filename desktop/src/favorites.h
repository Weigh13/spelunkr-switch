// Favorite shows. Starring a programme stars its show: "Star Trek: The Next
// Generation: The High Ground" stars "Star Trek: The Next Generation", so every
// episode on any channel counts. Kept in favorites.txt next to settings.txt.
#pragma once
#include <stdbool.h>

#define FAV_MAX 64

void        fav_init(const char* path);
const char* fav_show_of(const char* title, char* out, int n);   // the show a programme belongs to
bool        fav_is(const char* title);                           // is this programme's show a favorite?
int         fav_index(const char* title);                        // which favorite it belongs to (-1 = none)
bool        fav_toggle(const char* title);                       // returns the new state
int         fav_count(void);
const char* fav_get(int i);
void        fav_remove(int i);
