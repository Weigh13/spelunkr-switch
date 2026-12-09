// Chat and reactions (3DS parity): a background worker that reads the tuned
// channel's Discord room (WidgetBot's public API, read-only), the current
// tape's reactions file, and sends our own reactions the way spelunkr.tv does
// (anonymous, rate-limited by the site). All parsing is in romfs/glue.js.
#pragma once
#include <stdbool.h>
#include <stdint.h>

#define SOCIAL_MAX_CHAT 60
#define SOCIAL_REACTIONS 7

typedef struct { char user[48]; char text[400]; char when[24]; } ChatMsg;
typedef struct { float t; int8_t which; bool own; } Reaction;   // t = seconds into the tape

typedef struct {
    const char* glue_js;
    const char* chat_rooms_json;   // romfs chat-rooms.json (the built-in room list)
    const char* data_base, *fallback, *cache_dir, *ca_path;
} SocialConfig;

void social_start(const SocialConfig* cfg);
void social_stop(void);

void social_set_channel(const char* channel_id);   // the tuned channel (its chat room)
void social_set_chat_open(bool open);              // chat is only fetched while it's shown
void social_set_tape(const char* video_key);       // the tape on screen (its reactions), "" = none

// Copies the chat for the tuned channel (oldest first). Returns the count;
// *version changes whenever the list does.
int  social_chat(ChatMsg* out, int max, char* status, int status_n, uint32_t* version);

// Reactions for key (the tape on screen). Call with the lock held.
void social_lock(void);
void social_unlock(void);
int  social_reactions(const char* key, const Reaction** out);   // count (0 if key isn't the loaded tape)

// Our own reaction: shown at once, sent in the background (spaced for the site's limit).
void social_send(const char* video_key, double t_s, int which);

extern const char* const SOCIAL_REACT_IDS[SOCIAL_REACTIONS];   // laugh, skull, shocked, fire, question, sad, heart
