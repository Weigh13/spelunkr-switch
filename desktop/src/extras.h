// Background extras for the PC/Switch app: show facts (Wikipedia / archive.org), the
// update check (and on the Switch, installing the new .nro), and PNG screenshots.
#pragma once
#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

void extras_start(const char* ca_path, const char* cache_dir);
void extras_stop(void);

// Facts about a programme: a short summary from Wikipedia ("<title> (<year> film)", the
// title, then the series before a colon), else the archive.org item's description when
// archive_id is given. Asks in the background; returns the text once known, "" if there
// is none, or NULL while still looking.
const char* facts_get(const char* title, const char* year, const char* archive_id);

// Updates: checks GitHub's latest release of `repo` ("Weigh13/spelunkr-switch") once.
void upd_check(const char* repo, const char* current_version, const char* asset_name);
// 0 not checked / checking, 1 up to date, 2 newer available (*ver filled), -1 check failed
int  upd_state(char* ver, size_t n);
const char* upd_page_url(void);                       // the release page (for "download it" links)
// Switch: download the asset, check its SHA-256 against GitHub's, and swap it in at
// install_path (the old file is kept as .bak until the new one is in place).
void upd_install(const char* install_path);
// 0 idle, 1 downloading (*pct 0-100), 2 installed (restart to use), -1 failed (msg)
int  upd_install_state(int* pct, char* msg, size_t n);

// Saves an RGBA8888 picture as a PNG (no external libraries). True on success.
bool png_write_rgba(const char* path, const uint8_t* rgba, int w, int h, int pitch);

// SHA-256 of a buffer as 64 lowercase hex digits (+ NUL).
void sha256_hex(const void* data, size_t len, char out[65]);
