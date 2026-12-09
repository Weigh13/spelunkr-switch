# Make your own SPELUNKR room

Rooms are plain folders, not code. The app reads two places:

- its own rooms in `assets/scenes/`
- **your** rooms in the `scenes` folder next to your settings (Menu > PICTURE > *Open rooms folder* opens it on PC; on Switch it's `sdmc:/switch/spelunkr/scenes`). The app makes this folder, with a README, the first time it runs.

Drop a folder in there, restart, and it shows up under Menu > PICTURE > Room (or swipe sideways). A folder with the same name as a built-in room replaces it.

```
my-room/
  scene.txt   what goes where (below)
  bg.jpg      the room, 1280x720
  front.png   the TV's bezel around its screen, the screen itself transparent
  p0.h264     short loops of what moves (raw H.264, baseline profile) - optional
  p0.png      a mask for a loop: white = the loop shows, black = the still room shows - optional
```

## scene.txt

One thing per line, `#` starts a comment, every number in 1280x720 pixels.

| Line | Meaning |
|---|---|
| `name My living room` | shown in the menu |
| `era 70s` | on-screen number style: `50s`, `70s`, `90s` or `vcr` |
| `order 10` | where it sits in the list (smaller first) |
| `quad x1 y1 x2 y2 x3 y3 x4 y4` | the TV screen's corners: top-left, top-right, bottom-right, bottom-left |
| `front x y w h` | where `front.png` goes |
| `glow x y w h` | the TV's light spilling into the room (optional) |
| `glass 0.5` | glass reflection strength, 0 to 1 |
| `patch x y w h fps file [mask]` | a moving loop; without a mask its edges fade into the room |
| `starfield x1 y1 ... x4 y4` | a computer screen running a looping starfield screensaver |

## Making one from a video

`scripts/make_scene.py loop.mp4 out-dir` turns a locked-camera video of a room whose TV screen is solid green into all of the files above. Loops are crossfaded so they repeat without a jump. Hand-tune `scene.txt` afterwards, and paint a mask PNG for any loop that should only show through part of its box (snow only behind window glass, steam that fades out upward).
