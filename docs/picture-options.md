# Picture options: resolution, edge smoothing, distant turf

Built 2026-12-27 (W4, W5 and W6 of the [roadmap](roadmap.md)), patch 0083. They are off by default: without them the game draws the
original PS3 picture, byte for byte as before.

## Using them

In the launcher: **Picture**, choose, press **PLAY**. **Original PS3 picture** turns everything off again. Then drag or maximize the
game's window: the picture follows it, with black bars where the shape differs.

The launcher writes `run\picture.txt`, which `tools\run_game.bat` reads. Without the launcher, set the variables yourself. A variable
wins over the file, and `NCAA_PICTURE=0` ignores the file (the measuring scripts do that).

| Option | Variable | Values |
|---|---|---|
| Resolution | `RSX_SCALE` | `720p` (the original), `900p`, `1080p`, `1440p`, `1800p`, `2160p`, or a factor: 1, 1.25, 1.5, 2, 2.5, 3 |
| Edge smoothing | `RSX_AA` | `off`, `fxaa`, `smaa` |
| Distant turf | `RSX_ANISO` | 1 (the game's own filter), 2, 4, 8, 16 |
| Sharpening | `RSX_SHARPEN` | 0 to 100 |
| Fixed output size, for tests | `RSX_OUTPUT` | for example `3840x2160`. Without it the picture has the window's size |

A value that is not understood leaves its option off and is named in the log (`[ENHANCE]`). The performance log lists the options, so a
tester's report shows them.

They take effect when the game starts. Changing them while it runs, borderless full screen, VSync and a frame limit belong to
W3 (settings and window modes), which these options do not need.

## What is drawn larger

Only surfaces of exactly the display's size, 1280x720, and the depth surfaces drawn with them: the 3D scene, the finished picture and the
HUD. Shadow maps, blur, exposure and atlases keep their size, so light, blur and shadows look as they did. The letters and logos on the
score bar get smoother edges, but no more detail than the game's own images have.

The game never learns of it. All sizes and addresses it sees stay as they were, and what it reads back from the graphics card, or
draws from an enlarged surface into a small one, comes from a copy reduced to 1280x720.

Smoothing and sharpening run on the 3D picture before the HUD is drawn over it, so they do not soften the score bar.
The SMAA here follows the published method, but it works out the shapes of edges in the shader instead of reading its tables, and it leaves
out the diagonal and corner shapes of the highest settings.

## Cost

GPU time per frame on the RTX 4070, from recorded frames in the replay player. Median of 220 frames, two runs each.

| | Coin toss (capture 100) | Before the snap (102) |
|---|--:|--:|
| Original, 720p | 0.92 ms | 1.5 ms |
| 16x turf filter | +0.02 | under 0.05 |
| Sharpening | +0.04 | +0.05 |
| FXAA | +0.05 | +0.07 |
| SMAA | +0.08 | +0.1 |
| 1080p | 1.2 ms | 1.75 ms |
| 1440p | 1.55 ms | 2.1 to 2.3 ms |
| 4K | 2.5 ms | 2.9 ms |
| 4K with everything on | 3.0 ms | 3.5 ms |

A frame at 60 FPS has 16.7 ms. The processor's share did not change: 4.1 to 4.9 ms and 6.1 to 7.1 ms per frame in every setting.
4K has 9 times the pixels but costs 2 to 3 times the time, because shadows and small surfaces cost the same as before. A slower card has
**not** been measured.

## What was checked

| Check | Result |
|---|---|
| Everything off, and every option set to its "original" value | Six recorded frames, two pictures each: byte-identical to the build without the options |
| 1080p and 4K on six recorded frames, 1440p on three | Reduced to 720p they show the same picture; the differences are on edges. Brightness within 0.7 of 255 levels, measured on three |
| 16x filter | Hash marks, end zone letters and the midfield logo stay separate at the far end of the field |
| FXAA, SMAA, sharpening | Player outlines and yard lines are smoother in still and mid-play frames. FXAA also softens thin yard lines, SMAA hardly does |
| Direct3D debug layer, 900p to 4K | No errors, and the same two warnings as the build without the options |
| Window dragged, maximized, minimized, restored | The picture follows. Checked in a menu |
| Field texture read back by the game at 4K (`check_field_mips.py`) | Passes: the game's own memory is not affected |
| Real game, 1440p, SMAA, 16x, 285 s | Intro, kickoff and the first plays look right. No crash reports. |
| Real game, 4K, SMAA, sharpening, 16x, 285 s | The same |
| Video memory, highest seen | 884 MB at the original settings, 1129 MB at 1440p, 1428 MB at 4K |

**Fixed: the drops to 15 FPS at 4K.** At the start of many plays, 4K fell to about 15 FPS for 20 frames (over a second). For those frames the game
leaves its scene picture set as a texture on about 490 draws whose shaders never read it. The renderer copied the whole picture before each of
those draws, so the cost grew with the resolution. It now copies only for a shader that reads it (patch 0084). The original settings had the
same waste, so this helps every setting:

| GPU time of a recorded frame from such a stretch | Before | After |
|---|--:|--:|
| Original, 720p | 7.9 ms | 0.6 ms |
| 4K | 51 ms | 1.9 ms |

The pictures are byte-identical to those before the fix, in eight recorded frames at the original settings and one at 4K with everything on.
In the live game at 4K with everything on, frames slower than 25 FPS after the stadium loads added up to 9.5 s in a run before the fix and 1.1 s in
one after it, and none of the 20-frame stretches was left. The longest single frame after it was 265 ms.

**Not checked:** a full game at any of these sizes, night, rain, Dynasty and Road to Glory screens, and any graphics card but the RTX 4070.
