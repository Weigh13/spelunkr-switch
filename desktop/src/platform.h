#pragma once
// Platform hooks. Only the Switch needs any so far (platform_switch.c).
#ifdef __SWITCH__
void plat_init(void);
#include <stdbool.h>
#include <stddef.h>
// The system keyboard (swkbd): true if the user entered something.
bool plat_text_input(const char* guide, const char* initial, char* out, size_t n);
// Handheld (the console's own small screen) rather than docked on a TV.
bool plat_handheld(void);
#else
static inline void plat_init(void) {}
static inline bool plat_handheld(void) { return false; }
#endif
