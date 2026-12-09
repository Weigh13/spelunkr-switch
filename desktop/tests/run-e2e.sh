#!/bin/sh
# End-to-end test: makes two test tapes and a bump song, serves them with a fake
# spelunkr data host, runs the app headless (Xvfb, no sound card), changes
# channels with scripted keys, and checks the log. Screenshots go to test-out/.
set -e
cd "$(dirname "$0")/.."
OUT=$PWD/test-out; T=$OUT/tapes
mkdir -p "$T"
FONT=$(fc-match -f '%{file}' 'DejaVu Sans:bold' 2>/dev/null || true)
DT=""; [ -n "$FONT" ] && DT=",drawtext=fontfile=$FONT:text='%{pts\:hms}':fontsize=40:fontcolor=white:box=1:boxcolor=black@0.6:x=20:y=400"
[ -f "$T/tapeA.mp4" ] || ffmpeg -hide_banner -loglevel error -y -f lavfi -i "testsrc2=size=640x480:rate=30000/1001$DT" \
  -f lavfi -i "sine=frequency=880:beep_factor=4:sample_rate=44100" -t 150 -c:v libx264 -preset veryfast -bf 2 -g 60 \
  -pix_fmt yuv420p -c:a aac -b:a 96k -ac 2 -movflags +faststart "$T/tapeA.mp4"
[ -f "$T/tapeB.mp4" ] || ffmpeg -hide_banner -loglevel error -y -f lavfi -i "smptehdbars=size=854x480:rate=24$DT" \
  -f lavfi -i "sine=frequency=440:beep_factor=2:sample_rate=48000" -t 150 -c:v libx264 -preset veryfast -bf 3 -g 48 \
  -pix_fmt yuv420p -c:a aac -b:a 96k -ac 2 -movflags +faststart "$T/tapeB.mp4"
[ -f "$T/bump.mp3" ] || ffmpeg -hide_banner -loglevel error -y -f lavfi -i "sine=frequency=330:sample_rate=44100" -t 60 -c:a libmp3lame "$T/bump.mp3"
python3 tests/fake_spelunkr.py "$T" 8765 > "$OUT/server.log" 2>&1 &
SRV=$!
trap 'kill $SRV 2>/dev/null' EXIT
sleep 1
rm -rf "$OUT/home"; export HOME="$OUT/home"; export XDG_DATA_HOME="$OUT/home/.local/share"; mkdir -p "$XDG_DATA_HOME"
SDL_AUDIODRIVER=dummy xvfb-run -a -s "-screen 0 1280x720x24" build/spelunkr --data http://127.0.0.1:8765/ --fallback "" \
  --channel test-a --shots "$OUT/shot" 5,7,9,13,20,22,23,27,29 --keys "6:Up,11:Backspace,15:S,17:g,18:Down,19:Right,19.5:Left,20.2:Escape,20.6:Escape,21:Tab,21.3:Right,22.3:Tab,22.6:Down,23.3:Escape,23.6:Space,27.5:L,28.2:B,28.4:Down,28.6:Return" --quit-after 30
LOG=$(ls -t "$XDG_DATA_HOME"/TheLogicalShaman/SPELUNKR/logs/*.txt | head -1)
cp "$LOG" "$OUT/app-log.txt"
cat "$LOG"
fail() { echo "E2E FAIL: $1"; exit 1; }
[ "$(grep -c 'tune: playing after' "$LOG")" -ge 4 ] || fail "expected 4 tunes to start playing"
grep -q 'test: t=5.0 s state=3' "$LOG" || fail "not playing at 5 s"
grep 'test: t=' "$LOG" | grep -q 'video=0 .*break=0' && fail "a screenshot had no picture (outside a station break)"
[ "$(grep -c 'finished' "$LOG")" -ge 3 ] || fail "old tunes didn't finish"
grep -Eq 'guide: 2 channels, [1-9][0-9]* programmes' "$LOG" || fail "the guide didn't load"
grep -q 'menu: volume changed' "$LOG" || fail "the menu didn't change the volume"
grep -q 'live: .* behind, skipped ahead in the buffer' "$LOG" || fail "GO LIVE didn't catch up from the buffer"
grep 'test: t=29' "$LOG" | grep -q 'state=3' || fail "not playing after GO LIVE"
grep -q 'favorites: added' "$LOG" || fail "starring the show didn't add a favorite"
echo "E2E OK"
