# Picture options

Built 2026-12-27: resolution, edge smoothing and distant turf (W4, W5 and W6 of the [roadmap](history/roadmap-2026-12-27.md), patch 0083), then color, FSR 1,
shadows, effect strength, contact shadows and HDR (patch 0085), then light beams (patch 0087) and grass (patch 0088). They are off by default: without them the game draws the original PS3 picture,
byte for byte as before (one fault in the original picture was fixed on the way: see the end of this page).

## Using them

In the launcher: **Picture**, choose, press **PLAY**. **Original PS3 picture** turns everything off again. Then drag or maximize the
game's window: the picture follows it, with black bars where the shape differs.

The launcher writes `run\picture.txt`, which `tools\run_game.bat` reads. Without the launcher, set the variables yourself. A variable
wins over the file, and `NCAA_PICTURE=0` ignores the file (the measuring scripts do that).

| Option | Variable | Values |
|---|---|---|
| Frame rate | `RSX_FPS` | `0` (the original: 60 in plays, 30 in cutscenes), a number from 30 up as a limit (the launcher offers 120, 144, 165 and 240), `display` (as many as the display shows), `max` (no limit). The game's speed stays the same: [more](in-between-pictures.md). **A new copy starts at `max`**, unless the launcher finds a processor on the slow side (four threads or fewer, or a core under 60% of the development PC's), where it starts at `0`: the pictures in between take processor time. Without the launcher's file the game itself still starts at `0` |
| Resolution | `RSX_SCALE` | `720p` (the original and the smallest), `900p`, `1080p`, `1440p`, `1800p`, `2160p`, `2880p` (5K), `3600p`, `4320p` (8K), or a factor: 1, 1.25, 1.5, 2, 2.5, 3, 4, 5, 6. 5K and 8K are for the strongest cards: 8K is 36 times the pixels of 720p. In a match an RTX 4070 played 8K with the original picture otherwise at 47 FPS in plays; with every option on, a recorded frame took it about 45 ms |
| Shape | `RSX_ASPECT` | `16:9` (the original), `21:9`, `32:9`, `auto` (as the display), or any `W:H`. Wider shows more of the field at both sides; nothing is stretched, and menus and the score bar keep their shape in the middle. First run in the game on December 29: [what was checked](upstream.md#a-picture-wider-than-169-patch-0113) |
| Window | `RSX_FULLSCREEN` | `0` (a window), `1` (full screen, borderless). Alt+Enter switches while you play |
| Edge smoothing | `RSX_AA` | `off`, `fxaa`, `smaa` |
| Distant turf | `RSX_ANISO` | 1 (the game's own filter), 2, 4, 8, 16 |
| Upscaling, when the window is larger than the picture | `RSX_UPSCALE` | `cubic` (standard), `fsr` (FSR 1: crisper lines and text) |
| Sharpening | `RSX_SHARPEN` | 0 to 100 |
| Shadows | `RSX_SHADOWS` | 1 (the original), 2, 4 times the shadow maps' width and height |
| Contact shadows (ambient occlusion) | `RSX_AO` | 0 (off, the original) to 100 |
| Light beams from the lamps and the sun | `RSX_VOLUMETRIC` | 0 (off, the original) to 100. 50 is meant as the normal strength |
| Grass | `RSX_GRASS` | `off` (the original), `turf` (better turf), `on` (better turf, and 3D blades when the camera is low) |
| Glow around stadium lights | `RSX_BLOOM` | 100 (the original) to 0 (off) |
| Light flares, the stars on the lamps | `RSX_GLARE` | 100 (the original) to 0 (off) |
| Background blur in cutscenes and close-ups | `RSX_DOF` | 100 (the original) to 0 (off) |
| Brightness, contrast, color | `RSX_BRIGHTNESS`, `RSX_CONTRAST`, `RSX_SATURATION` | 50 to 150, 100 is the original |
| HDR | `RSX_HDR` | `off` (the original), `on` |
| HDR white: the score bar and menus, in nits | `RSX_HDR_WHITE` | 80 to 500, normally 200 |
| HDR peak, in nits | `RSX_HDR_PEAK` | 400 to 10000. Without it, what the display reports |
| Fixed output size, for tests | `RSX_OUTPUT` | for example `3840x2160`. Without it the picture has the window's size |

**Supersampling** is a resolution larger than the window, for example 4K on a 1440p display: every pixel shown is the average of several.

A value that is not understood leaves its option off and is named in the log (`[ENHANCE]`). The performance log lists the options, so a
tester's report shows them.

They take effect when the game starts. Changing them while it runs, borderless full screen, VSync and a frame limit belong to
W3 (settings and window modes), which these options do not need.

## Light beams

Air that catches light. It uses the game's own [camera, sun and lamps](camera-and-light.md); if a frame has no camera, as in menus, nothing is drawn.

- **Night:** a soft beam from each bank of lamps, at the places where the game draws their flares, as bright as the game says they are. The game does not say where a
  bank points, so each is aimed at the field.
- **Day:** sun shafts, cut by the game's own shadow map of the stadium. They show where the stands throw a shadow across the field, so mostly in the late afternoon. The map holds the
  stands but no players, and it covers the field and a strip around it. **A stadium that throws no shadow on the field gets no shafts**, and neither does a game at noon. That is
  how the light falls, not a fault.

Beams stop at whatever is in front of them, and they are added to the scene before the score bar and menus are drawn.

## Grass

- **Better turf** (`turf`): the flat field gets depth between the blades, light through them, mowing bands and slow changes of color. It is a shader on the game's own field,
  so lines, logos, wear and shadows stay where they are. Far away it fades into the original.
- **3D blades** (`on`): the game has strips of 3D grass, but draws them only in cutscenes. This also asks for them in a match (`match_grass` in `tools/ppu_hotfix.py`) and
  draws separate blades on them. They fade out between 4 and 5 yards of camera height: from higher up the strips show as horizontal rows. So huddles, close-ups
  and cutscenes have blades, and the normal play camera has the better turf only.

The blades need a `game.dll` built with that hotfix. With an older one they appear in cutscenes only.

## HDR

Switch HDR on for the display in Windows (Settings > System > Display), then `HDR: On` in the launcher. On a display that is not in HDR the game
shows the ordinary picture and says so in the log. That is checked again when the window moves to another display or Windows changes.

The PS3 picture ends at white. The scene behind it holds more: sunlit uniforms, painted lines, the big screens, the lamps with their flares and
glow. HDR shows that difference above white, up to the display's peak. Everything up to white, the score bar, menus and text stay as they are, at
`HDR white`. A picture saved while HDR is on is the ordinary one.

## What is drawn larger

Only surfaces of exactly the display's size, 1280x720, and the depth surfaces drawn with them: the 3D scene, the finished picture and the
HUD. Blur, exposure and atlases keep their size, so light and blur look as they did. Shadow maps have their own option. The letters and logos on the
score bar get smoother edges, but no more detail than the game's own images have.

The game never learns of it. All sizes and addresses it sees stay as they were, and what it reads back from the graphics card, or
draws from an enlarged surface into a small one, comes from a copy reduced to 1280x720.

Smoothing, sharpening and the contact shadows run on the 3D picture before the HUD is drawn over it, so they do not soften the score bar.
The SMAA here follows the published method, but it works out the shapes of edges in the shader instead of reading its tables, and it leaves
out the diagonal and corner shapes of the highest settings.

## Cost

GPU time per frame on the RTX 4070, from recorded frames in the replay player. Median of 180 frames, two runs each. The first group was measured
before patch 0084, when the original took 0.9 and 1.5 ms; what each option adds still holds.

| | Coin toss (capture 100) | Before the snap (102) |
|---|--:|--:|
| 16x turf filter | +0.02 ms | under +0.05 ms |
| Sharpening | +0.04 | +0.05 |
| FXAA | +0.05 | +0.07 |
| SMAA | +0.08 | +0.1 |

| | Coin toss (100) | Before the snap (102) |
|---|--:|--:|
| Original, 720p | 0.7 ms | 0.8 ms |
| 1440p | 1.3 ms | 1.3 to 1.45 ms |
| 4K | 2.3 ms | 2.1 ms |
| Brightness, contrast, color | +0.01 | +0.02 |
| Glow, flares and blur off | +0.01 | +0.01 |
| Shadows 2x, 4x | +0.02, +0.05 | +0.03, +0.1 |
| Contact shadows at 720p, 1440p, 4K | +0.25, +0.5, +0.9 | +0.2, +0.35, +1.0 |
| HDR at 720p, 1440p, 4K | +0.06, +0.2, +0.5 | +0.06, +0.2, +0.6 |
| Light beams at 720p, 1440p, 4K (three frames, below) | +0.2 to 0.3, +0.3 to 0.6, +0.5 to 0.6 | |
| 1080p shown at 4K: standard, FSR 1 | 1.15, 1.4 ms | 1.15, 1.4 ms |
| 4K shown at 1440p (supersampling) | 2.3 ms | 2.05 ms |
| 4K with everything on, HDR too | 4.25 ms | 4.4 ms |

Light beams at 100, timed by themselves (`GPU_PASSES=1`), three runs each. The work is the same at every strength:

| | 720p | 1440p | 4K |
|---|--:|--:|--:|
| Night, kickoff show, 42 banks | 0.26, 0.26, 0.48 ms | 0.42, 0.47, 0.54 ms | 0.62, 0.62, 0.83 ms |
| Dusk, stadium shadow on the field | 0.17, 0.21, 0.26 ms | 0.28, 0.32, 0.32 ms | 0.48, 0.48, 0.48 ms |
| Day | 0.31, 0.32, 0.33 ms | 0.49, 0.59, 0.62 ms | 0.54, 0.58, 0.58 ms |

Grass, whole frame, three runs each. Both frames were recorded with the blades switched on in the game:

| | Off | `turf` | `on` |
|---|--:|--:|--:|
| Huddle, 1440p | 2.52, 2.45, 2.18 ms | 2.56, 2.43, 2.43 ms | 3.56, 3.49, 3.70 ms |
| Huddle, 4K | 3.53, 3.94, 4.21 ms | 3.51, 3.54, 4.26 ms | 5.31, 5.33, 5.28 ms |
| Play camera, 1440p | 1.67, 1.53, 1.75 ms | 1.65, 1.92, 1.70 ms | 1.82, 1.67, 2.18 ms |
| Play camera, 4K | 2.78, 2.37, 2.87 ms | 2.92, 3.65, 2.91 ms | 3.39, 2.94, 3.26 ms |

The runs differ by up to 0.8 ms, so the cost of `turf` is too small to tell from this. What the extra strips cost the processor in a match was **not** measured.
The new shaders take 0.2 to 0.3 s to compile, once; after that they are read from disk.

A frame at 60 FPS has 16.7 ms. The processor's share did not change: about 4.1 ms and 6.3 ms per frame in every setting.
4K has 9 times the pixels but costs 2 to 3 times the time, because shadows and small surfaces cost the same as before. A slower card has
**not** been measured.

## What was checked

| Check | Result |
|---|---|
| Everything off, and every option set to its "original" value | Eight recorded frames, two pictures each: byte-identical to the build without the options (before patch 0086, below) |
| 1080p and 4K on six recorded frames, 1440p on three | Reduced to 720p they show the same picture; the differences are on edges. Brightness within 0.7 of 255 levels, measured on three |
| 16x filter | Hash marks, end zone letters and the midfield logo stay separate at the far end of the field |
| FXAA, SMAA, sharpening | Player outlines and yard lines are smoother in still and mid-play frames. FXAA also softens thin yard lines, SMAA hardly does |
| Brightness, contrast, color | A dark evening stadium and a bright afternoon one, each at 70 and 130 (color 50 and 140) |
| FSR 1, supersampling | At the same window size, FSR 1 gives crisper sidelines, small text and logos than the standard filter. A true 1440p picture is sharper still. A larger picture reduced to the window has smoother edges than 720p |
| Shadows 2x, 4x | Only the outlines of shadows change, on the field and in cutscenes |
| Glow, flares, background blur | Each goes without changing the others, the menus or the score bar. Flares are rare: 4 of 87 recorded frames show them |
| Contact shadows | At feet, arms, folds and cap brims, at 720p, 1440p and 4K. Turf, sky and score bar stay as they are |
| HDR, measured on recorded frames (peak 1000, white 200) | Lamps reach 650 to 670 nits, big screen, sunlit uniforms and painted logos 215 to 540. The score bar never goes above white. Up to white the picture is the ordinary one |
| Light beams at 0 | Eight recorded frames at the original settings, two at 1440p and two at 4K with other options on: byte-identical to the build before patch 0087 |
| Light beams at 50 and 100 | Looked at in night, dusk, day, arena and cutscene frames. At 50 the beams show under the lamps and the stands stay clear. Score bar, menus and the black bars of cutscenes are untouched |
| Light beams in motion | Night fly-in at 1440p, strength 50, seven sets of three saved scenes, 4 frames apart, camera moving 0.7 to 0.9 yard between them. In the upper stands, where the beams are strongest, the average of a 16x16 block leaves the middle of its neighbors in time by 0.04 to 0.7% (median). In the lower stands crowd detail gives 3 to 4%. Not compared with the same shot without beams |
| Light beams, live | Strength 50. Final build: a night match at 1440p with SMAA, contact shadows and the turf filter, 10 minutes with the menus, through the fly-in, coin toss, kickoff and several plays. A day match of 7 minutes and a night match of 10 at the original size, with the lamps 57% stronger than in the final build. No crash report in any of them |
| Light beams, debug layer | At 720p, 1440p and 4K, the last two with HDR, SMAA, contact shadows and shadows 2x: no errors, and the same two warnings as without the beams |
| Grass off | Eight recorded frames, option unset and `off`: byte-identical to the build before patch 0088 |
| Grass, pictures | Huddle, cutscene and play cameras at 4K, and cameras 3 to 5 yards high: no horizontal rows |
| Turf, detail finer than a pixel | Four frames, each compared with a nine times larger picture: as far from it as the original turf in two, 11 and 23% further near the camera in the two low ones. This is measured on still frames |
| Grass, live, 1440p, `on` | Final build: one match of 7 minutes through the menus, coin toss, kickoff, huddles and two plays, in dry weather. The field, hands and score bar look right. One report of 30 s without a new frame: that is the time the test recorder took to save a frame, with four other tests running |
| Direct3D debug layer, 900p to 4K, all options, with and without HDR | No errors, and no warning that the original settings do not give too |
| Window dragged, maximized, minimized, restored | The picture follows. Checked in a menu |
| Field texture read back by the game at 4K (`check_field_mips.py`) | Passes: the game's own memory is not affected |
| Real game, 1440p, SMAA, 16x, 285 s | Intro, kickoff and the first plays look right. No crash reports. |
| Real game, 4K, SMAA, sharpening, 16x, 285 s | The same |
| Real game, 1440p, SMAA, 16x, shadows 4x, contact shadows 80, HDR, 240 s | Menus and introduction look right. Moving the window to a monitor without HDR and back switched HDR off and on, in a menu and in the stadium |
| Real game, 1080p with FSR 1, SMAA, 16x, shadows 2x, contact shadows 100, HDR, 290 s | Introduction, kickoff, play calling and two plays look right. No crash reports in either run |
| Real game, original settings, with patch 0086, 290 s | Introduction, kickoff and play calling look right, the player in front is in focus. No crash reports |
| Video memory, recorded frames at 720p | Shadows 2x add about 20 MB, 4x about 105 MB, HDR about 30 MB, contact shadows nothing that shows |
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

**Fixed: a cutscene all out of focus.** In a recorded cutscene before the kickoff the player in front was as blurred as the background, at the original
settings only.
The game's focus blur read a stale copy of the scene's depth (patch 0086). This does change the original picture: of 68 recorded frames one gets
its focus back, single edge pixels change in 21, and 46 stay as they were.

**Fixed: colored rings on the field.** In one live match the field was covered with cyan rings and the end zones were purple. The game laid a sheet over the whole field whose
shader reads a texture that is switched off. On a PS3 that reads as nothing, so the sheet is invisible; the renderer used the texture of the draw before it (patch 0089). Of 20
recorded frames, 18 are byte-identical before and after and the two with rings are repaired. Why the game drew the sheet in that match and not in others is not known.

**Not checked with the grass options:** shimmer while the camera moves, rain and snow, live daylight, the Direct3D debug layer.

**Known fault, not fixed: spikes on hands.** In one live match gloves and hands were stretched into long spikes. While the game started, one block of memory (7480 bytes)
could not be reserved, so the shape of the hand was never loaded. It happened before any stadium was loaded, so the grass is not the cause. Seen in one match. The cause may be the race that [memory.md](memory.md) describes, fixed on January 1, 2027.

**Not checked:** a full game with any of these options, rain, Dynasty and Road to Glory screens, any graphics card but the RTX 4070, and
HDR by eye on more than one display.
