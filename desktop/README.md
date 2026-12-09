# SPELUNKR for PC (unofficial)

The desktop version of SPELUNKR, and the test bed for the coming Switch version (same UI code).
It plays **spelunkr.tv** in sync with the site's live schedule, using the same tuner as the
3DS app: the core is compiled straight from `3ds/source/core`, so a tuner fix lands everywhere.

Not made by or affiliated with spelunkr.tv. Watch it on the web at https://spelunkr.tv.

## Controls (first light)
| Key | Does |
| --- | --- |
| Up / Down (Page Up / Down) | Channel up / down |
| 0-9 then wait (or Enter) | Go to a channel number |
| Backspace | Last channel |
| S | Spelunk (random channel) |
| I or Enter | Show / hide the info banner |
| C | CRT look on / off (on by default) |
| F or F11 | Fullscreen |
| Space | Pause (live: falls behind) |
| Left / Right, +/-, M | Volume, mute |
| [ / ] | Nudge picture vs. sound (20 ms) |
| Esc | Leave fullscreen / quit |

Settings, cache and logs live in the user's app-data folder
(Windows: `%APPDATA%\TheLogicalShaman\SPELUNKR\`, Linux: `~/.local/share/TheLogicalShaman/SPELUNKR/`).
Bug reports: send the newest file from `logs/`.

## 3DS remote
A New 3DS running SPELUNKR can work this app as a remote and second screen: on the 3DS,
**Settings > APP > TV remote (PC/Switch) > On**, on the same Wi-Fi. The first time, type the
4-digit code the TV shows. It uses UDP 41870 (finding each other) and TCP 41871 (talking);
**on Windows, allow SPELUNKR on private networks** when the firewall asks. Menu > APP > 3DS remote
turns it off or forgets paired 3DSes (`link-tokens.txt` in the settings folder). Protocol:
`3ds/source/core/spklink.h`.

## Building
Needs SDL2, SDL2_ttf, FFmpeg (libavcodec, libavutil, libswscale), libcurl and pkg-config.

```sh
cd desktop
sh scripts/fetch-deps.sh     # QuickJS, faad2, minimp3 (same versions as the 3DS build) + fonts
make                         # -> build/spelunkr(.exe) + build/assets/
```
Windows: MSYS2 UCRT64 (see `.github/workflows/desktop.yml` for the package list).

## Testing without the internet
`tests/run-e2e.sh` makes two test tapes, serves them with a fake spelunkr data host
(`tests/fake_spelunkr.py`, same file formats as data.spelunkr.tv, schedule anchored to now),
runs the app headless, changes channels with scripted keys and checks the log.
Useful flags: `--data <url>`, `--channel <id>`, `--shots <prefix> 4,8,13`, `--keys 6:Up,11:Backspace`, `--quit-after <s>`.

## How it fits
- `src/dplayer.c` runs the tuner (one thread per tune, old tunes finish in the background so
  channel changes never wait), decodes H.264 with libavcodec, and plays sound through SDL; the
  sound card is the master clock, as on the 3DS.
- `src/ui.c` draws on a fixed 1280x720 canvas (the Switch's handheld size): cached text,
  rounded glass panels, TV snow and the CRT overlay.
- `src/main.c` is the app: lineup worker, input, overlays (VCR channel number, lower third,
  station-break cards, SOUND ONLY bars, bulletins).
- Requests identify as `spelunkr-pc/1.0 (PC; unofficial; +https://spelunkr.tv)`.
