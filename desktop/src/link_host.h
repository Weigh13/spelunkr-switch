// The 3DS as a remote and second screen (SPELUNKR link, protocol v1 in core/spklink.h): this is the
// host side. A background thread answers the 3DS on the Wi-Fi (UDP 41870 to be found, TCP 41871
// to talk), pairs it once with a 4-digit code on the TV, takes its commands and sends it the TV's
// state. The UI thread reads the commands with link_host_poll and tells it the state.
#pragma once
#include <stdbool.h>

typedef enum {
    LINK_TUNE = 1,      // text: channel id
    LINK_VOL,           // num: +1 / -1
    LINK_MUTE,          // num: 1 / 0
    LINK_PAUSE,         // num: 1 / 0
    LINK_LIVE,
    LINK_PAIRING,       // num: the code to show on the TV (text: the 3DS's name)
    LINK_LINKED,        // text: the 3DS's name
    LINK_UNLINKED,      // text: the 3DS's name
    // (protocol v1 additions, 2026-12-04 - see claude/SPELUNKR-link-v1b-handoff-2026-12-04.md)
    LINK_CC,            // num: captions 1 / 0
    LINK_ZOOM,          // num: +1 / -1 (the tape's zoom, or in a room the room's)
    LINK_REACT,         // num: reaction 0..6 (the same order as the reactions bar)
    LINK_VIEW,          // num: which TV set / room, an index into the VIEWS line
} LinkKind;

typedef struct { LinkKind kind; int num; char text[64]; } LinkCmd;

void link_host_start(const char* tokens_path, const char* host_name, const char* kind);   // kind: "pc" / "switch"
void link_host_stop(void);
void link_host_enable(bool on);        // off: stops answering and drops every 3DS
bool link_host_enabled(void);
void link_host_forget(void);           // forgets every paired 3DS (they need the code again)
int  link_host_count(void);            // 3DSes linked now
bool link_host_poll(LinkCmd* out);     // the next command or event for the UI thread
// The TV's state (sent to every linked 3DS when it changes): channel id, volume 0-100, muted, paused.
void link_host_publish(const char* channel, int volume, bool muted, bool paused);
// More of the TV's state, as whole lines sent when they change (and to a 3DS when it links):
// slot 0 "VIEWS ...", 1 "NOW ...", 2 "OPTS ..." (fields already made safe with spk_link_field).
#define LINK_INFO_SLOTS 3
void link_host_info(int slot, const char* line);
bool link_host_pairing(int* code, char* name, int nn);   // a 3DS is waiting for the code shown on the TV
