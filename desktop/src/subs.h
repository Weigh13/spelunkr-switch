// Captions for the tape on screen (archive.org subtitle files; core/captions.h).
#pragma once
#include <stdbool.h>
#include <stddef.h>

void subs_start(const char* ca_path);
void subs_stop(void);
void subs_set_tape(const char* tape_url);     // "" = none (a break, or captions off)
// The caption tape_ms into the tape (lines split by '\n'); false if none now.
// st (optional): "Looking for captions...", "No captions for this tape" or "".
bool subs_line(double tape_ms, char* out, size_t n, char* st, size_t stn);
