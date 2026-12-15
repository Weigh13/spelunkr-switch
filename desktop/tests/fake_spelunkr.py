#!/usr/bin/env python3
"""A stand-in for spelunkr.tv's data host and archive.org, for testing the app
end to end without the internet.

    python3 fake_spelunkr.py <tapes dir> [port]

Serves lineup.json, timetable.json and day files in spelunkr's published format,
with a schedule anchored to the current time, plus the tape files with HTTP range
requests (single and multipart, like archive.org). Expects tapeA.mp4, tapeB.mp4
and bump.mp3 in the tapes dir. Run the app with --data http://127.0.0.1:<port>/
"""
import json, os, sys, time, datetime, threading, uuid
from http.server import ThreadingHTTPServer, BaseHTTPRequestHandler

TAPES = os.path.abspath(sys.argv[1] if len(sys.argv) > 1 else '.')
PORT = int(sys.argv[2]) if len(sys.argv) > 2 else 8765
# Optional: replay a real schedule captured from data.spelunkr.tv (tests/real_sample.json):
# real channels, titles, timing, break cards and music offsets, shifted so the first break
# starts BREAK_IN seconds from now. Tapes and music come from the tapes dir (long.mp4, bump.mp3).
REAL = sys.argv[3] if len(sys.argv) > 3 else None
BREAK_IN = float(os.environ.get('BREAK_IN', '15'))
LONG = os.environ.get('LONG_SHOW') == '1'   # test-b opens with a 288-minute show that began 170 min ago
DELAY = float(os.environ.get('FAKE_DELAY_MS', '0')) / 1000   # per tape request: archive.org-like round trips
HD = os.environ.get('HD_TAPE') == '1'      # test-b plays tapeH.mp4 (1280x720) from an archive.org-style item with smaller copies
BASE = f'http://127.0.0.1:{PORT}'
FAIL_B = float(os.environ.get('FAIL_B_SECS', '0')); START = time.time()
T0 = (int(time.time() * 1000) // 60000) * 60000 - 30 * 60000      # schedule starts 30 min ago
if os.environ.get('BREAK_A_IN'):   # tests: test-a's station break starts this many seconds from now
    T0 = int(time.time() * 1000 + float(os.environ['BREAK_A_IN']) * 1000 - 120000 - 7 * 270000)

LINEUP = {"engine": 5, "channels": [
    {"id": "test-a", "dial": 5, "name": "Happy Trees", "color": "#3aa37a", "description": "Test channel A"},
    {"id": "test-b", "dial": 6, "name": "Computer Chronicles", "color": "#2f6fd6", "description": "Test channel B"},
]}
# EXTRA_CH=n adds n more channels playing test-b's schedule (a fuller guide / book)
for _i in range(int(os.environ.get('EXTRA_CH', '0'))):
    LINEUP["channels"].append({"id": f"test-x{_i}", "dial": 7 + _i, "name": f"Extra Channel {_i + 1}", "color": "#a05a2c", "description": "Extra test channel"})

def tape(key, file, title, year, start, length):
    return {"key": key, "startMs": start, "lengthMs": length, "type": "tape",
            "tape": {"title": title, "year": year, "url": f"{BASE}/tapes/{file}", "key": key, "id": key, "fileStartMs": 0}}

def rows_for(ch):
    rows, t, n = [], T0, 0
    while t < T0 + 6 * 3600000:
        if ch.startswith('test-x'): ch = 'test-b'
        if ch == 'test-a':
            rows.append(tape('tapeA', 'tapeA.mp4', 'Painting a Quiet Mountain Lake', '1987', t, 120000)); t += 120000
            rows.append({"key": f"brk{n}", "startMs": t, "lengthMs": 20000, "type": "break",
                         "slides": [{"text": "SPELUNKR\nTEST CHANNEL", "startMs": 0, "endMs": 10000},
                                    {"text": "UP NEXT\nHome Modems", "startMs": 10000, "endMs": 20000}],
                         "music": [{"url": f"{BASE}/tapes/bump.mp3", "fromMs": 0, "toMs": 20000, "trackOffsetMs": 5000}]}); t += 20000
            rows.append(tape('tapeB', 'tapeB.mp4', 'Home Modems', '1986', t, 120000)); t += 120000
            rows.append({"key": f"un{n}", "startMs": t, "lengthMs": 10000, "type": "upnext",
                         "next": {"title": "Painting a Quiet Mountain Lake"}}); t += 10000
        elif ch == 'test-b' and LONG and n == 0:
            # A marathon that began almost 3 hours ago (like a 288-minute Gundam ZZ block).
            t = T0 + 30 * 60000 - 170 * 60000
            rows.append(tape('tapeB', 'tapeB.mp4', 'Mobile Suit Gundam ZZ, Part One', '1986', t, 288 * 60000)); t += 288 * 60000
        elif HD:
            r = tape('tapeH', 'tapeH.mp4', 'Big Picture', '1999', t, 120000)
            r["tape"]["url"] = f"{BASE}/download/hd/tapeH.mp4"
            rows.append(r); t += 120000
        else:
            rows.append(tape('tapeB', 'tapeB.mp4', 'Home Modems', '1986', t, 120000)); t += 120000
            rows.append(tape('tapeA', 'tapeA.mp4', 'Painting a Quiet Mountain Lake', '1987', t, 120000)); t += 120000
        n += 1
    return rows

def day(ms):
    return datetime.datetime.fromtimestamp(ms / 1000, datetime.timezone.utc).strftime('%Y-%m-%d')

def build_real():
    d = json.load(open(REAL))
    first_break = min(r['s'] for rows in d['days'].values() for r in rows if r['t'] == 'break')
    shift = time.time() * 1000 + BREAK_IN * 1000 - first_break
    lineup = {"engine": 5, "channels": [{"id": c[0], "dial": c[1], "name": c[2], "color": c[3]} for c in d['lu']]}
    tt = {"format": 1, "engine": 5, "channels": {}, "guide": {}}
    # Guide: the captured listings (tests/guide_sample.json, times relative to the capture), and the
    # replayed channels' own rows so their guide matches what plays.
    gs_path = os.path.join(os.path.dirname(os.path.abspath(REAL)), 'guide_sample.json')
    now0 = time.time() * 1000
    guide = {}
    if os.path.exists(gs_path):
        for ch, items in json.load(open(gs_path)).items():
            guide[ch] = [{"key": f"{ch}:{i}", "startMs": now0 + a * 1000, "lengthMs": l * 1000, "title": t, "year": y,
                          "tapeId": "", "show": None, "airMs": l * 1000, "sitting": False, "blockStartMs": None, "blockEndMs": None}
                         for i, (a, l, t, y) in enumerate(items)]
    for ch, rows in d['days'].items():
        out = []
        for r in rows:
            o = {"key": r['k'], "startMs": r['s'] + shift, "lengthMs": r['l'], "type": r['t']}
            if r['t'] == 'tape':
                o["tape"] = {"title": r['tp'][0], "year": r['tp'][1] or "", "url": f"{BASE}/tapes/long.mp4", "key": r['k'], "id": r['k'], "fileStartMs": r['tp'][2]}
            if 'sl' in r: o["slides"] = [{"text": t, "startMs": a, "endMs": b} for t, a, b in r['sl']]
            if 'm' in r: o["music"] = [{"url": f"{BASE}/tapes/bump.mp3", "fromMs": a, "toMs": b, "trackOffsetMs": min(off, 50000)} for a, b, off in r['m']]
            out.append(o)
        path = f"timetable/{ch}/real.json"
        guide[ch] = guide_from_rows(out)
        FILES['/' + path] = json.dumps({"format": 1, "engine": 5, "channel": ch, "rows": out}).encode()
        now = time.time() * 1000
        tt["channels"][ch] = {"days": {day(now - 86400000): path, day(now): path, day(now + 86400000): path}}
    add_guide(tt, guide)
    FILES['/timetable.json'] = json.dumps(tt).encode()
    FILES['/lineup.json'] = json.dumps(lineup).encode()

def add_guide(tt, entries):
    """spelunkr's guide file: every channel's programmes (timetable/guide/<day>.json)."""
    path = "timetable/guide/all.json"
    FILES['/' + path] = json.dumps({"format": 1, "engine": 5, "day": day(time.time() * 1000), "channels": entries}).encode()
    now = time.time() * 1000
    tt["guide"] = {day(now - 86400000): path, day(now): path, day(now + 86400000): path}

def guide_from_rows(rows):
    return [{"key": r["key"], "startMs": r["startMs"], "lengthMs": r["lengthMs"], "title": r["tape"]["title"],
             "year": r["tape"]["year"], "tapeId": r["key"], "show": None, "airMs": r["lengthMs"], "sitting": False,
             "blockStartMs": None, "blockEndMs": None} for r in rows if r["type"] == "tape"]

FILES = {}

# Reactions (data.spelunkr.tv/reactions/<sha256(key)[:32]>.json): every test tape gets a few
# per second, cycling through spelunkr's seven, so the overlay has something to show.
import hashlib
def add_reactions():
    kinds = ["laugh", "skull", "shocked", "fire", "question", "sad", "heart"]
    for key in ("tapeA", "tapeB"):
        rows = [[i, round(t * 0.5, 1), kinds[i % 7]] for i, t in enumerate(range(0, 300))]
        FILES['/reactions/' + hashlib.sha256(key.encode()).hexdigest()[:32] + '.json'] = json.dumps(
            {"video_id": key, "reactions": rows}).encode()
add_reactions()
def build():
    tt = {"format": 1, "engine": 5, "channels": {}, "guide": {}}
    guide = {}
    for c in LINEUP["channels"]:
        path = f"timetable/{c['id']}/all.json"
        rows = rows_for(c['id'])
        guide[c['id']] = guide_from_rows(rows)
        FILES['/' + path] = json.dumps({"engine": 5, "channel": c['id'], "rows": rows}).encode()
        now = time.time() * 1000
        tt["channels"][c['id']] = {"days": {day(now - 86400000): path, day(now): path, day(now + 86400000): path}}
    add_guide(tt, guide)
    FILES['/timetable.json'] = json.dumps(tt).encode()
    FILES['/lineup.json'] = json.dumps(LINEUP).encode()
build_real() if REAL else build()
# Viewers right now (spelunkr.tv's live.json): a few on every channel, so the guide shows counts.
_lu = json.loads(FILES['/lineup.json'])
FILES['/live.json'] = json.dumps({"byChannel": {c['id']: 3 + 7 * i for i, c in enumerate(_lu.get('channels', []))}}).encode()

class H(BaseHTTPRequestHandler):
    protocol_version = 'HTTP/1.1'
    def log_message(self, fmt, *a):
        if os.environ.get('FAKE_LOG'): sys.stderr.write('fake: ' + (fmt % a) + '\n')
    def send_body(self, code, body, ctype, extra=None):
        self.send_response(code)
        self.send_header('Content-Type', ctype)
        self.send_header('Content-Length', str(len(body)))
        self.send_header('Accept-Ranges', 'bytes')
        for k, v in (extra or {}).items(): self.send_header(k, v)
        self.end_headers()
        if self.command != 'HEAD': self.wfile.write(body)
    def do_HEAD(self): self.do_GET()
    def do_POST(self):
        # Stand-in for WidgetBot's GraphQL (SPK_CHAT_URL=http://127.0.0.1:<port>/graphql):
        # the Discord channel list, then a few messages for whichever room is asked for.
        n = int(self.headers.get('Content-Length', '0'))
        q = json.loads(self.rfile.read(n) or b'{}')
        if 'Channels' in q.get('query', ''):
            body = {"data": {"guild": {"channels": [
                {"__typename": "TextChannel", "name": "005-test-a", "id": "900005"},
                {"__typename": "TextChannel", "name": "006-test-b", "id": "900006"}]}}}
        else:
            now = int(time.time() * 1000)
            msgs = [{"id": str(i), "createdAt": now - (40 - i) * 60000, "author": {"name": u},
                     "content": t, "attachments": []} for i, (u, t) in enumerate([
                ("happytrees_fan", "this is the most relaxing channel on the whole lineup"),
                ("VHSkid", "anyone else remember taping this off PBS? <:vhs:12345>"),
                ("bob", "beat the devil out of it"),
                ("modem_noise", "a much longer message to check that wrapping works across a few lines in the panel without running off the side"),
                ("night_owl", "😊 watching from the Switch"),
            ] + [("viewer%d" % k, "older message number %d, here so the panel has something to scroll" % k) for k in range(20)])]
            body = {"data": {"channel": {"id": "x", "messageBunch": {"messages": msgs}}}}
        return self.send_body(200, json.dumps(body).encode(), 'application/json')
    def do_GET(self):
        ua = self.headers.get('User-Agent', '')
        if 'spelunkr' not in ua:                       # spelunkr's data host turns away unnamed requests
            return self.send_body(403, b'name yourself', 'text/plain')
        p = self.path.split('?')[0]
        if FAIL_B and '/test-b/' in p and time.time() < START + FAIL_B:   # tests: test-b's timetable fails for a while (Wi-Fi back after a sleep)
            return self.send_body(503, b'down', 'text/plain')
        if p in FILES: return self.send_body(200, FILES[p], 'application/json')
        if p == '/metadata/test/files':                 # captions (SPK_CAPS_URL): tapeA has archive.org-style ASR captions
            files = [{"name": "tapeA.mp4"}, {"name": "tapeA.asr.srt"}, {"name": "tapeB.mp4"}]
            return self.send_body(200, json.dumps({"result": files}).encode(), 'application/json')
        if p == '/metadata/hd/files':                   # smaller copies of tapeH (archive.org derivatives)
            files = [{"name": "tapeH.mp4", "source": "original", "format": "MPEG4", "length": "150.00", "width": "1280", "height": "720"},
                     {"name": "tapeH.ia.mp4", "source": "derivative", "format": "h.264 IA", "original": "tapeH.mp4", "length": "150.02", "width": "640", "height": "360"},
                     {"name": "tapeH_512kb.mp4", "source": "derivative", "format": "512Kb MPEG4", "original": "tapeH.mp4", "length": "150.0"},
                     {"name": "tapeH.thumbs/x.jpg", "source": "derivative", "format": "Thumbnail", "original": "tapeH.mp4"}]
            return self.send_body(200, json.dumps({"result": files}).encode(), 'application/json')
        if p.startswith('/download/hd/'): p = '/tapes/' + p[len('/download/hd/'):]
        if p == '/download/test/tapeA.asr.srt':
            cues = []
            for i in range(50):
                a, b = i * 3, i * 3 + 2.5
                ts = lambda t: '%02d:%02d:%02d,%03d' % (t // 3600, t % 3600 // 60, int(t % 60), int(t * 1000) % 1000)
                cues.append('%d\n%s --> %s\nCaption line %d at %d seconds\n<i>with a second line</i>\n' % (i + 1, ts(a), ts(b), i + 1, a))
            return self.send_body(200, '\n'.join(cues).encode(), 'text/plain')
        if p.startswith('/tapes/'):
            if DELAY: time.sleep(DELAY)
            fp = os.path.join(TAPES, os.path.basename(p))
            if not os.path.exists(fp): return self.send_body(404, b'gone', 'text/plain')
            size = os.path.getsize(fp)
            ctype = 'audio/mpeg' if fp.endswith('.mp3') else 'video/mp4'
            rng = self.headers.get('Range')
            with open(fp, 'rb') as f:
                if not rng:
                    return self.send_body(200, f.read(), ctype)
                parts = []
                for spec in rng.replace('bytes=', '').split(','):
                    a, b = spec.strip().split('-')
                    a = int(a) if a else size - int(b)
                    b = int(b) if b and spec.strip()[0] != '-' else size - 1
                    b = min(b, size - 1)
                    f.seek(a); parts.append((a, b, f.read(b - a + 1)))
                if len(parts) == 1:
                    a, b, data = parts[0]
                    return self.send_body(206, data, ctype, {'Content-Range': f'bytes {a}-{b}/{size}'})
                bnd = uuid.uuid4().hex
                out = b''
                for a, b, data in parts:
                    out += f'--{bnd}\r\nContent-Type: {ctype}\r\nContent-Range: bytes {a}-{b}/{size}\r\n\r\n'.encode() + data + b'\r\n'
                out += f'--{bnd}--\r\n'.encode()
                return self.send_body(206, out, f'multipart/byteranges; boundary={bnd}')
        self.send_body(404, b'not found', 'text/plain')

print(f'fake spelunkr on {BASE} (schedule from {datetime.datetime.fromtimestamp(T0/1000, datetime.timezone.utc)} UTC)', flush=True)
ThreadingHTTPServer(('127.0.0.1', PORT), H).serve_forever()
