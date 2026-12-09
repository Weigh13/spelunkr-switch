// Channel-change sounds, ported from the 3DS (3ds/source/main.c sfx_init): a dial
// clunk, static, and a split second of a made-up station. All generated at start-up
// (22050 Hz mono), nothing recorded, nothing to license.
#include "sfx.h"
#include <math.h>
#include <stdlib.h>

static int16_t* pcm[SFX_COUNT];
static int len[SFX_COUNT];

static uint32_t rng = 0x9E3779B9;
static float frand(void) { rng ^= rng << 13; rng ^= rng >> 17; rng ^= rng << 5; return (rng & 0xFFFF) / 32768.0f - 1.0f; }

// A split second of a fake station, by kind.
static float station(int kind, float t, float* st) {
    switch (kind) {
    case 0: {   // a muffled voice: noise through two vowel formants, syllable rhythm
        float n = frand();
        st[0] += (n - st[0]) * 0.18f; st[1] += (st[0] - st[1]) * 0.18f;
        return (st[0] - st[1]) * (0.6f + 0.4f * sinf(6.2832f * 5.5f * t)) * 3.0f;
    }
    case 1: return 0.35f * (sinf(6.2832f * 261.6f * t) + sinf(6.2832f * 329.6f * t) + sinf(6.2832f * 392.0f * t)) * (0.8f + 0.2f * sinf(6.2832f * 6 * t));   // music sting
    case 2: { float p = fmodf(t * 220.0f, 1.0f); return 0.5f * (2 * p - 1) * (t < 0.03f ? t / 0.03f : 1); }      // brass hit
    case 3: { float n = frand(); st[2] += (n - st[2]) * 0.35f; return st[2] * (0.5f + 0.5f * fabsf(sinf(6.2832f * 9 * t))) * 1.6f; }   // laugh track
    case 4: return 0.6f * sinf(6.2832f * 1568.0f * t) * expf(-t * 9);                      // game-show ding
    default: return 0.6f * sinf(6.2832f * (180.0f + 900.0f * t) * t);                      // cartoon boing
    }
}

void sfx_init(void) {
    if (pcm[SFX_CLICK]) return;
    rng ^= (uint32_t)rand() * 2654435761u;
    int n = SFX_RATE * 25 / 1000;                    // click: a short plastic tick
    if ((pcm[SFX_CLICK] = malloc(n * 2))) {
        for (int i = 0; i < n; i++) {
            float t = (float)i / SFX_RATE;
            float v = (0.6f * sinf(6.2832f * 2300 * t) + 0.5f * frand()) * expf(-t * 260);
            pcm[SFX_CLICK][i] = (int16_t)(v * 12000);
        }
        len[SFX_CLICK] = n;
    }
    for (int k = 0; k < SFX_SURF_N + 1; k++) {       // dial notch: clunk + static + a flash of a station
        int id = k < SFX_SURF_N ? SFX_SURF0 + k : SFX_FLIP;
        int m = SFX_RATE * (k < SFX_SURF_N ? 230 : 420) / 1000;
        if (!(pcm[id] = malloc(m * 2))) continue;
        float st[3] = { 0, 0, 0 }, lp = 0, hp = 0;
        for (int i = 0; i < m; i++) {
            float t = (float)i / SFX_RATE, dur = (float)m / SFX_RATE;
            float clunk = (0.8f * sinf(6.2832f * 170 * t) + 0.5f * frand()) * expf(-t * 70);
            float noise = frand();
            lp += (noise - lp) * 0.5f; hp += (lp - hp) * 0.02f;
            float stat = (lp - hp) * 0.95f;                  // (louder static: Switch 956d365)
            float sta = 0;
            if (k < SFX_SURF_N && t > 0.06f && t < dur - 0.03f) sta = station(k, t - 0.06f, st);           // the station peeks through
            if (k == SFX_SURF_N && t > 0.12f && t < 0.3f) sta = station((i / 900) % 6, t, st) * 0.7f;       // flip: stations race by
            float env = t < 0.005f ? t / 0.005f : (t > dur - 0.05f ? (dur - t) / 0.05f : 1.0f);
            float v = (clunk * 0.9f + stat * (k == SFX_SURF_N ? 1.2f : 0.9f) + sta * 0.6f) * env;
            v = v / (1.0f + fabsf(v));
            pcm[id][i] = (int16_t)(v * 14000);
        }
        len[id] = m;
    }
    {   // a page turning: a soft swish of paper (noise through a sweeping band), then the page landing
        int m = SFX_RATE * 380 / 1000;
        if ((pcm[SFX_PAGE] = malloc(m * 2))) {
            float lp = 0, lp2 = 0, hp = 0;
            for (int i = 0; i < m; i++) {
                float t = (float)i / SFX_RATE, u = t / 0.38f;
                float n = frand();
                float cut = 0.08f + 0.25f * sinf(3.1416f * u);                 // brighter in the middle of the turn
                lp += (n - lp) * cut; lp2 += (lp - lp2) * cut; hp += (lp2 - hp) * 0.03f;
                float swish = (lp2 - hp) * sinf(3.1416f * fminf(u * 1.15f, 1.0f)) * (0.7f + 0.3f * sinf(6.2832f * 23 * t));
                float land = u > 0.82f ? (frand() * 0.6f) * expf(-(t - 0.31f) * 90) : 0;   // the soft flap as it lands
                float v = swish * 1.6f + land;
                pcm[SFX_PAGE][i] = (int16_t)(v / (1 + fabsf(v)) * 9000);
            }
            len[SFX_PAGE] = m;
        }
        m = SFX_RATE * 160 / 1000;                    // the listings lifted / put down: a papery thump
        if ((pcm[SFX_BOOK] = malloc(m * 2))) {
            float lp = 0;
            for (int i = 0; i < m; i++) {
                float t = (float)i / SFX_RATE;
                lp += (frand() - lp) * 0.12f;
                float v = (lp * 2.2f + 0.4f * sinf(6.2832f * 95 * t)) * expf(-t * 28) * (t < 0.004f ? t / 0.004f : 1);
                pcm[SFX_BOOK][i] = (int16_t)(v / (1 + fabsf(v)) * 9000);
            }
            len[SFX_BOOK] = m;
        }
    }
}

const int16_t* sfx_get(int id, int* n) {
    if (id < 0 || id >= SFX_COUNT || !pcm[id]) { *n = 0; return NULL; }
    *n = len[id];
    return pcm[id];
}
