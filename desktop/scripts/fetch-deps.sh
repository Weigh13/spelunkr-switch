#!/bin/sh
# Fetches the third-party sources the shared core needs into desktop/third_party/
# (same pinned versions as the 3DS build - see 3ds/scripts/fetch-deps.sh):
#   QuickJS-ng (MIT)  - runs romfs/glue.js
#   faad2 (GPL-2)     - AAC audio from archive.org tapes
#   minimp3 (CC0)     - MP3 station-break music
# Fonts (SIL Open Font License) for the UI: VT323, Share Tech Mono, Inter.
set -e
cd "$(dirname "$0")/.."
TP=third_party
mkdir -p "$TP" assets/fonts
QJS_SHA=${QJS_SHA:-dce8c0bb3b5ddbfbae05c4cd5c1345b05719c0df}
FAAD_REF=${FAAD_REF:-2.11.4}
MP3_SHA=${MP3_SHA:-142823796ab8efa55e1bf11406028f3be77ecceb}
if [ ! -d "$TP/quickjs" ]; then
  git init -q "$TP/quickjs" && git -C "$TP/quickjs" fetch -q --depth 1 https://github.com/quickjs-ng/quickjs.git "$QJS_SHA" && git -C "$TP/quickjs" checkout -q FETCH_HEAD
fi
[ -d "$TP/faad2" ] || git clone -q --depth 1 --branch "$FAAD_REF" https://github.com/knik0/faad2.git "$TP/faad2"
[ -f "$TP/minimp3.h" ] || curl -fsSL -o "$TP/minimp3.h" "https://raw.githubusercontent.com/lieff/minimp3/$MP3_SHA/minimp3.h"
GF=https://raw.githubusercontent.com/google/fonts/main/ofl
[ -f assets/fonts/VT323-Regular.ttf ] || curl -fsSL -o assets/fonts/VT323-Regular.ttf "$GF/vt323/VT323-Regular.ttf"
[ -f assets/fonts/ShareTechMono-Regular.ttf ] || curl -fsSL -o assets/fonts/ShareTechMono-Regular.ttf "$GF/sharetechmono/ShareTechMono-Regular.ttf"
[ -f assets/fonts/Inter.ttf ] || curl -fsSL -o assets/fonts/Inter.ttf "$GF/inter/Inter%5Bopsz%2Cwght%5D.ttf"
echo "deps ready"
