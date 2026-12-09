#!/usr/bin/env python3
"""Turns a room loop (a video made from a still, camera locked, TV screen solid green)
into a SPELUNKR scene: desktop/assets/scenes/<name>/

    python3 make_scene.py <loop.mp4> <out dir> [--min-std 14] [--exclude x,y,w,h ...]

  bg.jpg      the room, still (median of all frames: drops passing noise)
  front.png   the TV's bezel around the screen, with the screen cut out (alpha from the green)
  pN.h264     short loops of what moves (raw H.264 baseline, crossfaded so they loop)
  scene.txt   quad (screen corners TL TR BR BL), front placement, glow, patches

Needs: numpy, opencv-python, ffmpeg (libx264).
"""
import argparse, os, subprocess, numpy as np, cv2

ap = argparse.ArgumentParser()
ap.add_argument('video'); ap.add_argument('out')
ap.add_argument('--min-std', type=float, default=14)
ap.add_argument('--min-area', type=int, default=900)
ap.add_argument('--fade', type=int, default=20)
ap.add_argument('--exclude', nargs='*', default=[])     # x,y,w,h regions never animated
ap.add_argument('--include', nargs='*', default=[])     # x,y,w,h regions always animated
ap.add_argument('--crf', type=int, default=22)
a = ap.parse_args()
os.makedirs(a.out, exist_ok=True)

cap = cv2.VideoCapture(a.video)
fps = cap.get(cv2.CAP_PROP_FPS) or 24
frames = []
while True:
    ok, f = cap.read()
    if not ok: break
    frames.append(f)
F = np.array(frames)                      # N,H,W,3 BGR
N, H, W = F.shape[:3]
med = np.median(F, axis=0).astype(np.uint8)

# ---- the screen: the biggest solid green area
b, g, r = [med[:, :, i].astype(np.int32) for i in range(3)]
key = g - np.maximum(r, b)
matte = np.clip((key - 25) / 55.0, 0, 1)                 # 1 = screen
mask = (matte > 0.5).astype(np.uint8)
n, lab, stats, _ = cv2.connectedComponentsWithStats(mask)
big = 1 + int(np.argmax(stats[1:, cv2.CC_STAT_AREA]))
scr = (lab == big).astype(np.uint8)
scr = cv2.morphologyEx(scr, cv2.MORPH_CLOSE, np.ones((5, 5), np.uint8))
cnt = max(cv2.findContours(scr, cv2.RETR_EXTERNAL, cv2.CHAIN_APPROX_NONE)[0], key=cv2.contourArea)
pts = cnt[:, 0, :].astype(np.float32)
cx, cy = pts.mean(0)
x0, y0, w0, h0 = cv2.boundingRect(cnt)

# Each side: a line fitted through the middle of that side (skipping the rounded corners),
# the corners are where the lines meet, so the quad encloses all of the green.
def side(sel):
    p = pts[sel]
    vx, vy, px, py = cv2.fitLine(p, cv2.DIST_HUBER, 0, 0.01, 0.01).flatten()
    return (px, py, vx, vy)
mx, my = w0 * 0.22, h0 * 0.22
top = side((pts[:, 1] < cy) & (np.abs(pts[:, 0] - cx) < w0 / 2 - mx))
bot = side((pts[:, 1] > cy) & (np.abs(pts[:, 0] - cx) < w0 / 2 - mx))
lef = side((pts[:, 0] < cx) & (np.abs(pts[:, 1] - cy) < h0 / 2 - my))
rig = side((pts[:, 0] > cx) & (np.abs(pts[:, 1] - cy) < h0 / 2 - my))
def meet(l1, l2):
    (x1, y1, dx1, dy1), (x2, y2, dx2, dy2) = l1, l2
    A = np.array([[dx1, -dx2], [dy1, -dy2]]); B = np.array([x2 - x1, y2 - y1])
    t = np.linalg.solve(A, B)[0]
    return x1 + dx1 * t, y1 + dy1 * t
quad = [meet(top, lef), meet(top, rig), meet(bot, rig), meet(bot, lef)]

# ---- the bezel cut-out: the TV around the screen, the screen see-through (soft edge, no green spill)
pad = 10
fx, fy = max(0, x0 - pad), max(0, y0 - pad)
fw, fh = min(W, x0 + w0 + pad) - fx, min(H, y0 + h0 + pad) - fy
crop = med[fy:fy + fh, fx:fx + fw].astype(np.float32)
m = matte[fy:fy + fh, fx:fx + fw]
m = cv2.GaussianBlur(m, (3, 3), 0)
m = np.maximum(m, cv2.dilate(scr[fy:fy + fh, fx:fx + fw].astype(np.float32), np.ones((3, 3))) * 0)   # (inside: matte)
inside = cv2.erode(scr[fy:fy + fh, fx:fx + fw], np.ones((3, 3), np.uint8)).astype(np.float32)
m = np.maximum(m, inside)
cb, cg, cr = crop[:, :, 0], crop[:, :, 1], crop[:, :, 2]
cg = np.minimum(cg, np.maximum(cr, cb) * 1.02)            # despill
rgba = np.dstack([cb, cg, cr, (1 - m) * 255]).clip(0, 255).astype(np.uint8)
cv2.imwrite(os.path.join(a.out, 'front.png'), rgba)

# ---- what moves: per-pixel spread over the loop, away from the screen
gray = np.array([cv2.cvtColor(f, cv2.COLOR_BGR2GRAY) for f in F]).astype(np.float32)
sd = cv2.GaussianBlur(gray.std(0), (0, 0), 4)
move = (sd > a.min_std).astype(np.uint8)
tvbox = np.zeros_like(move); tvbox[fy:fy + fh, fx:fx + fw] = 1
move[tvbox > 0] = 0
for e in a.exclude:
    x, y, w, h = map(int, e.split(',')); move[y:y + h, x:x + w] = 0
for e in a.include:
    x, y, w, h = map(int, e.split(',')); move[y:y + h, x:x + w] = 1
move = cv2.dilate(move, np.ones((25, 25), np.uint8))
n, lab, stats, _ = cv2.connectedComponentsWithStats(move)
boxes = []
for i in range(1, n):
    x, y, w, h, ar = stats[i]
    if ar >= a.min_area: boxes.append([x, y, x + w, y + h])
def merge(bs):                                             # overlapping / close boxes become one
    changed = True
    while changed:
        changed = False
        for i in range(len(bs)):
            for j in range(i + 1, len(bs)):
                p, q = bs[i], bs[j]
                if p[0] - 12 < q[2] and q[0] - 12 < p[2] and p[1] - 12 < q[3] and q[1] - 12 < p[3]:
                    bs[i] = [min(p[0], q[0]), min(p[1], q[1]), max(p[2], q[2]), max(p[3], q[3])]
                    del bs[j]; changed = True; break
            if changed: break
    return bs
boxes = merge(boxes)
# keep patches clear of the TV (it's drawn over them) and even-sized for H.264
patches = []
K = max(1, min(a.fade, N // 3))
L = N - K
for i, (x1, y1, x2, y2) in enumerate(sorted(boxes, key=lambda bb: (bb[1], bb[0]))[:8]):
    x1 -= x1 % 2; y1 -= y1 % 2
    w, h = x2 - x1, y2 - y1
    w -= w % 2; h -= h % 2
    if w < 16 or h < 16: continue
    clip = F[:, y1:y1 + h, x1:x1 + w].astype(np.float32)
    out = clip[:L].copy()
    for k in range(K):                                     # crossfade the end into the start: a seamless loop
        t = k / K
        out[k] = clip[L + k] * (1 - t) + clip[k] * t
    name = f'p{len(patches)}.h264'
    p = subprocess.Popen(['ffmpeg', '-v', 'error', '-y', '-f', 'rawvideo', '-pix_fmt', 'bgr24', '-s', f'{w}x{h}', '-r', str(fps),
                          '-i', '-', '-c:v', 'libx264', '-profile:v', 'baseline', '-bf', '0', '-g', str(L), '-crf', str(a.crf),
                          '-pix_fmt', 'yuv420p', '-tune', 'zerolatency', '-f', 'h264', os.path.join(a.out, name)], stdin=subprocess.PIPE)
    p.stdin.write(out.clip(0, 255).astype(np.uint8).tobytes()); p.stdin.close(); p.wait()
    patches.append((x1, y1, w, h, name))

cv2.imwrite(os.path.join(a.out, 'bg.jpg'), med, [cv2.IMWRITE_JPEG_QUALITY, 92])
sw = max(q[0] for q in quad) - min(q[0] for q in quad); sh = max(q[1] for q in quad) - min(q[1] for q in quad)
gcx, gcy = sum(q[0] for q in quad) / 4, sum(q[1] for q in quad) / 4
with open(os.path.join(a.out, 'scene.txt'), 'w') as f:
    f.write('# made by scripts/make_scene.py from %s (%dx%d, %d frames)\n' % (os.path.basename(a.video), W, H, N))
    f.write('quad ' + ' '.join('%.1f %.1f' % q for q in quad) + '\n')
    f.write('front %d %d %d %d\n' % (fx, fy, fw, fh))
    f.write('glow %.0f %.0f %.0f %.0f\n' % (gcx - sw * 1.3, gcy - sh * 1.1, sw * 2.6, sh * 2.6))
    for (x, y, w, h, name) in patches: f.write('patch %d %d %d %d %g %s\n' % (x, y, w, h, fps, name))
print(os.path.basename(a.out), 'quad', [tuple(round(v) for v in q) for q in quad], 'patches', [(x, y, w, h) for x, y, w, h, _ in patches])
