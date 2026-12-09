// Generated channel-change sounds (3DS parity): click, 6 "surf" notches, and the flip.
#pragma once
#include <stdint.h>

#define SFX_RATE 22050
enum { SFX_CLICK, SFX_SURF0, SFX_SURF_N = 6, SFX_FLIP = SFX_SURF0 + SFX_SURF_N, SFX_PAGE, SFX_BOOK, SFX_COUNT };   // (page: a page turning; book: lifting / putting down the listings)

void sfx_init(void);
const int16_t* sfx_get(int id, int* n);     // 22050 Hz mono
