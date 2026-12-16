# SPELUNKR for Switch (unofficial)

[![Downloads](https://img.shields.io/github/downloads/Weigh13/spelunkr-switch/total?label=downloads)](https://github.com/Weigh13/spelunkr-switch/releases) [![Latest release](https://img.shields.io/github/v/release/Weigh13/spelunkr-switch)](https://github.com/Weigh13/spelunkr-switch/releases/latest) [![YouTube](https://img.shields.io/badge/YouTube-The%20Logical%20Shaman-red?logo=youtube)](https://www.youtube.com/@thelogicalshaman) [![X](https://img.shields.io/badge/X-@LogicalShaman-black?logo=x)](https://x.com/LogicalShaman) [![Ko-fi](https://img.shields.io/badge/Ko--fi-Support-ff5e5b?logo=kofi&logoColor=white)](https://ko-fi.com/thelogicalshaman)

**[spelunkr.tv](https://spelunkr.tv)** is free 24/7 cable TV built from the Internet Archive: themed channels of old broadcasts, Saturday-morning cartoons, commercials, game shows and B-movies, playing on a "live" schedule so everyone tuned in sees the same thing at the same time. It has an old-school TV guide, plus live chat and reactions.

**SPELUNKR for Switch** is a free, fan-made, unofficial homebrew app that puts spelunkr.tv on your Switch, and adds retro TV sets, cozy rooms and a 3DS remote.

**Not made by or affiliated with spelunkr.tv.** All channels and programming belong to spelunkr.tv. Watch it on the web at **https://spelunkr.tv**.

**Also on:** [SPELUNKR for PC](https://github.com/Weigh13/spelunkr-pc) (Windows and Linux) and [SPELUNKR for 3DS](https://github.com/Weigh13/spelunkr-3ds), which doubles as a remote for this app (see below).

<p align="center"><a href="https://www.youtube.com/@thelogicalshaman"><img src="docs/youtube-thumbnail.png" alt="SPELUNKR for Switch: cable TV on your Switch" width="640"></a></p>

<p align="center"><img src="docs/feature-tour.jpg" alt="spelunkr.tv: live channels, an old-school TV guide, live chat and reactions. SPELUNKR for Switch adds retro TV sets, cozy rooms and your 3DS as the remote" width="100%"></p>

<p align="center"><img src="docs/whats-new.jpg" alt="New in v1.1: picture-in-picture, a mini guide in the corner, show facts and more" width="100%"></p>

## Features
**From spelunkr.tv**
- "Live" TV channels streamed from the Internet Archive, in sync with the website
- Old-school TV guide: what's on now and next, and how many people are watching
- Live chat (from Discord) and reactions that float over the picture

**Added for the Switch**
- Retro TV sets (50s to 90s) and cozy rooms to watch them in, or plain full screen
- Your New 3DS as the remote and second screen
- **Picture-in-picture** (new in v1.1): a second channel or a mini guide in the corner, in three sizes. Flip its channel with the right stick and swap it onto the big screen with **B**
- **Hardware video decoding** (new in v1.1): the Switch's own video chip plays the picture, so HD tapes run smoothly. When a tape is too big anyway, the app finds a smaller copy of it on archive.org
- Bulletins that crawl along the bottom when a new channel starts or a favorite show comes on
- Show facts on the info banner (from Wikipedia and the Internet Archive), auto volume to even out loud and quiet tapes, and a Stats page
- Captions, favorites, profiles, a sleep timer, a TV-guide book and a lock for the controls (handy with little kids)
- **Updates itself** from this page (new in v1.1): Menu > APP > Updates

## Install
You need a Switch that runs homebrew (Atmosphère and the Homebrew Menu).

1. Download `spelunkr.nro` from the [latest release](../../releases/latest).
2. Copy it to the `switch` folder on your SD card (`/switch/spelunkr.nro`).
3. Open the Homebrew Menu and start **SPELUNKR (unofficial)**. For the most memory, start the Homebrew Menu from a game (hold **R** while launching one) rather than from the Album.

Settings, the channel cache and logs are kept in `/switch/spelunkr/` on the SD card.

**Updating:** from v1.1 on, SPELUNKR checks this page for new versions. Open **Menu > APP > Updates** and press **A**: it downloads the new `spelunkr.nro`, checks it against GitHub, and swaps it in when SPELUNKR closes. Then start it again. (Coming from v1.0.x? Copy the new `spelunkr.nro` over the old one this once.)

## Controls
| Button | Does |
| --- | --- |
| D-pad up / down | Channel up / down |
| D-pad left / right | Volume |
| **A** | TV listings |
| **B** | Last channel |
| **X** | What's on (info banner) |
| **Y** | Spelunk (random channel) |
| **ZR** | Chat and reactions |
| **ZL** | TV sets and rooms |
| **R-stick left / right** | Picture-in-picture: off, second channel, mini guide |
| **R-stick up / down** | Picture-in-picture channel (or scroll the mini guide) |
| **B** with a picture-in-picture | Swap it onto the big screen (or watch the channel picked in the mini guide) |
| **R-stick press** | Favorite / hide menu |
| **L-stick press** | Back to live |
| **+** | Pause |
| **−** | Menu (settings) |

The screen dimmer and the picture-in-picture size are in the Menu. **Menu > CHANNELS > Lock controls** locks the buttons; hold **L + R** and press **Y** to unlock.

## 3DS remote
<p align="center"><img src="docs/3ds-remote.jpg" alt="Your 3DS is the remote: SPELUNKR for 3DS showing what is on and changing channels on SPELUNKR for Switch" width="100%"></p>

With **[SPELUNKR for 3DS](https://github.com/Weigh13/spelunkr-3ds)** v1.2 or newer on a New 3DS, on the same Wi-Fi:

1. On the 3DS: **Settings > APP > TV remote > On**.
2. The Switch shows a 4-digit code the first time; type it on the 3DS.
3. Change channels, volume, captions and zoom, send reactions and see what's on, all from the 3DS.

**Menu > APP > 3DS remote** on the Switch turns it off or forgets paired 3DSes.

## Support
SPELUNKR is free. If you enjoy it, you can support development on **[Ko-fi](https://ko-fi.com/thelogicalshaman)**, and follow along on **[YouTube](https://www.youtube.com/@thelogicalshaman)** and **[X](https://x.com/LogicalShaman)**.

### Bitcoin
Prefer Bitcoin? Scan the code with any Bitcoin wallet, or copy the address:

<p><img src="docs/btc-qr.png" alt="Bitcoin donation QR code" width="180"></p>

```
bc1q9sn79g47dqwhwcr5sq68gps5d0hxyudelnv6g3
```

Every show on spelunkr.tv comes from the **[Internet Archive](https://archive.org)**, a non-profit library that keeps these tapes online for everyone. Please consider **[donating to them](https://archive.org/donate)** too.

## Reporting problems
Open an Issue with the newest file from `/switch/spelunkr/logs/` on your SD card, the channel number, and what you saw.

## How it works
- The schedule comes from spelunkr.tv's published timetable (`data.spelunkr.tv/timetable.json` and its per-channel day files), so the app always matches the site.
- Videos stream directly from the Internet Archive. FFmpeg decodes them on the Switch's hardware video decoder (NVDEC), and SPELUNKR runs its own sound thread; the sound card is the clock, so picture and sound stay together, and sound that stalls recovers by itself.
- It shares its tuner with SPELUNKR for 3DS and PC, so a fix to one helps all three.
- Requests identify themselves as `spelunkr-switch/<version>` and back off when something fails.

## Building
devkitPro (devkitA64 + libnx) with the portlibs `switch-sdl2 switch-sdl2_ttf switch-ffmpeg switch-curl switch-pkg-config`, then in `desktop/`: `sh scripts/fetch-deps.sh && make -f Makefile.switch` (output: `build-switch/spelunkr.nro`). GitHub Actions builds it on every push (`.github/workflows/build.yml`).

## License
GPL-3.0 (see `LICENSE`). Third-party components and fonts are listed in `THIRD_PARTY.md`.
