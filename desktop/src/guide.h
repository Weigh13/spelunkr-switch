// The programme guide: a background worker that keeps the lineup and spelunkr's
// guide files (timetable/guide/<day>.json, the same files the 3DS guide reads)
// loaded, and hands the UI a snapshot of every channel's programmes.
#pragma once
#include <stdbool.h>
#include <stdint.h>
#include "spelunkr.h"           // (SpkTune)

#define GUIDE_MAX_CHANNELS 64
#define GUIDE_MAX_ENTRIES  6000

typedef struct {
    double start_ms, len_ms;    // spelunkr (server) time
    char   title[120];
    char   year[8];
} GuideEntry;

typedef struct {
    char id[48], dial[8], name[64], color[12], desc[300];
    int  first, count;          // its programmes: entries[first .. first+count), sorted by start
    int  watching;              // viewers on spelunkr.tv right now (live.json; 0 = none / unknown)
} GuideChannel;

typedef struct {
    int          nch;
    GuideChannel ch[GUIDE_MAX_CHANNELS];
    int          nent;
    GuideEntry   ent[GUIDE_MAX_ENTRIES];
    double       from_ms, to_ms;    // the time span covered
    uint32_t     version;           // bumps on every refresh
} GuideData;

typedef struct {
    const char* glue_js;
    const char* guide_js;           // desktop/assets/guide.js
    const char* data_base, *fallback, *cache_dir, *ca_path;
} GuideConfig;

void guide_start(const GuideConfig* cfg);
void guide_stop(void);
void guide_refresh(void);
// Look up what plays on channel id at at_ms (spelunkr time) as a full tune, in the background.
// guide_tune_result: 1 found (*out filled), 0 failed, -1 still looking, -2 nothing asked.
void guide_request_tune(const char* id, double at_ms);
int  guide_tune_result(SpkTune* out);                 // refresh now (e.g. the guide was opened)

// Copies the latest snapshot into *out if it's newer than out->version. Returns true if copied.
bool guide_snapshot(GuideData* out);
double guide_now_ms(void);                // spelunkr time (local clock + measured offset)
const char* guide_status(void);           // "" when fine, else what's wrong
// Network as the guide sees it (live.json every 60 s, every 10 s while it fails):
// 1 online, 0 offline (two failed tries in a row), -1 not known yet.
int guide_online(void);
// Things to announce (one per call, oldest first): "NEW CHANNEL: CH 5 NAME has joined the
// lineup". False when there's nothing. channels_seen: file of channel ids already known
// (the first run only records them).
bool guide_take_event(char* out, size_t n);
void guide_set_seen_file(const char* path);

// Helpers on a snapshot
int  guide_find_channel(const GuideData* g, const char* id);
const GuideEntry* guide_entry_at(const GuideData* g, int ch, double t_ms);       // on at t, or NULL
const GuideEntry* guide_next_after(const GuideData* g, int ch, double t_ms);     // first starting after t
const GuideEntry* guide_prev_before(const GuideData* g, int ch, double t_ms);    // last starting before t
