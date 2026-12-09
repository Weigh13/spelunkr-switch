// My channels: programs you keep (from "What you're watching"), in channels of your own that
// you name, add, delete and put in order (Menu > APP > My channels). A channel plays its
// programs in a loop, only while you watch it: change away and back and it carries on where you
// left it. They live in mychannels.txt next to the settings and are handed to the schedule
// script (mychannels.js), which turns them into timetable rows - the tuner plays them like any
// other channel. In the guide they come after spelunkr's channels, by name (no number).
#pragma once
#include <stdbool.h>
#include <stdint.h>

#define MINE_CHANNELS 12
#define MINE_ITEMS 200
#define MINE_NAME 40

typedef struct {
    char title[200], year[16], archive_id[200], url[600], key[220];
    double file_ms, length_ms, moov;           // where the program starts in its file, how long it runs
} MineItem;

void mine_init(const char* path);              // loads the file (or starts with one empty "My Channel")
void mine_save(void);

int  mine_count_channels(void);
const char* mine_name(int c);
const char* mine_channel_id(int c);            // "my-<n>": stays the same when renamed or moved
int  mine_find(const char* channel_id);        // its index, -1 if id isn't one of them
int  mine_count(int c);                        // programs kept in it
const MineItem* mine_item(int c, int i);

int  mine_new_channel(const char* name);       // its index, -1 if there are too many
void mine_rename(int c, const char* name);
void mine_delete_channel(int c);
void mine_move_channel(int c, int dir);        // -1 up / +1 down
bool mine_add(int c, const MineItem* it);      // false if it's already there (or full)
bool mine_remove(int c, const char* key, double file_ms);
void mine_remove_at(int c, int i);
void mine_move_item(int c, int i, int dir);
void mine_play_from(int c, int i);             // next time it's tuned, it starts at program i

// Watching: tell it which channel is on (any id; NULL / not mine = none) at server time now_ms.
// The channel's place advances only while it's on.
void mine_watch(const char* channel_id, double now_ms);
void mine_tick(double now_ms);                 // saves the place now and then (call every frame)

char* mine_json(double now_ms);                // for the script's setMine() (free it)
uint32_t mine_version(void);                   // bumps on every change
