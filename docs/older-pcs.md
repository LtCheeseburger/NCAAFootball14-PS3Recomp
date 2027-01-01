# Older PCs

What the game needs, what it does by itself on a slow PC, and the options for one. The goal is a PC of 2013, the year
the game came out, at the game's own 1280x720. Numbers are under [What was measured](#what-was-measured); no PC of
2013 has run this build yet, so read them as a stand-in.

## What it needs

| | Needed | Why |
|---|---|---|
| Processor | 4 threads, SSE4.1 | Setup makes its own version of the game for a processor without AVX2 and FMA (`NCAA_CPU=sse41` forces it) |
| Graphics | Direct3D 12, feature level 11_0 | GeForce 600 and later, Radeon HD 7000 and later, Intel from the 4th generation with a driver that still offers Direct3D 12 |
| Memory | 4 GB, 8 GB with other programs open | The game uses about 2.6 GB |
| Windows | 10 or 11 | |

720p is the smallest picture the game draws. Nothing renders below it.

## What the game does by itself

- Threads that have nothing to do sleep. On four cores this is what gives the cores to the threads that work
  ([cpu-threads.md](cpu-threads.md)).
- Meshes and textures that did not change are not read again ([upstream.md](upstream.md), patches 0099 to 0111).
- The pipelines a match needs are built during the intro and the menus, so the first match does not stop for them.

## The options

The launcher's **Performance** screen writes them to `run\performance.txt`, which `tools\run_game.bat` reads.
A variable that is set already wins over the file; `NCAA_PERFORMANCE=0` leaves the file alone.

| Option | Variable | Values |
|---|---|---|
| Plays | `NCAA_PLAY_FPS` | `60`: the game's own. `auto`: 60 until this PC keeps missing it, then a steady 30 until the game is closed. `30`: a steady 30 from the first play |
| Priority | `NCAA_PRIORITY` | `normal`, or `high`: ahead of the other programs on the PC (Windows' "above normal") |

A new copy starts with `auto` and `normal`. Without the file, as in a test run, the game is left alone.

### Why 30 can be the better choice

In plays the game asks for a new picture at every refresh of the display, 60 a second. A PC that needs longer than
one refresh for some pictures shows those for two and the others for one. That mix of 17 and 33 ms judders, and it
reads as 40 to 55 FPS. Two refreshes for every picture are an even 30, which is what the game itself does in cutscenes.

- **How.** In plays the game is paced by its flips: each waits for the next refresh of the display. While a play is on
  screen, that wait is made two refreshes (`g_gcm_flip_refreshes`, toolkit patch 0114; set by `game/perf_log.cpp`). Nothing
  in the game's memory is changed. A cutscene, where the game asks for two refreshes itself, is not touched. A scene counts
  as a play when it has 620 draws or more: stadium scenes had 647 and more in the test matches, the heaviest menu screens
  512 to 585, so the menus keep their 60.
- **The game's speed does not change.** Its clocks, its physics and its sound run by time, not by pictures: they kept
  real time at 15 to 19 FPS and at 60 ([performance-baseline.md](performance-baseline.md#timing-and-simulation)).
- **`auto`** looks at 240 pictures of plays at a time, 4 to 8 seconds. A look is a bad one when 15% of its pictures took
  more than 20 ms, or when one of them stood for more than 100 ms; two bad looks in a row switch to 30. A loading pause
  alone does not. `NCAA_PLAY_AUTO=<percent>` changes the 15. It never goes back to 60 by itself, since at 30 nothing says
  whether 60 would hold. The performance log notes the switch (`event play_fps=30`), and the Performance screen says so.
- **Smooth motion at 30.** With **Frame rate** on the Picture screen at *Display's rate*, the renderer draws the pictures
  in between ([in-between-pictures.md](in-between-pictures.md)), and the display still gets a new one at every refresh.
  That costs graphics card time and a little processor time (a fifth of a millisecond per extra picture), which is why a new copy on a slow processor starts with the game's own rate while every other PC starts without a limit. A scene at 30 is shown one picture (33 ms) behind, so that nothing in
  it is a guess; in a play that is 33 ms more between the stick and the screen. It is not switched on for you.

### The Performance screen

- **This PC:** processor, cores, memory and graphics card as Windows reports them, and how fast one core is: the
  launcher runs a small loop for a tenth of a second and compares it with the PC the game is developed on (a Ryzen 9 9900X = 100%).
- **The last game:** read from the newest performance log in `run\perf` that holds half a minute of a match: frame rate
  of plays and cutscenes, their slowest moments, and whether the processor or the graphics card was the limit.
- **Best for this PC** sets the options from that. From a measured game where there is one; from the processor where
  there is none, and then it says that it is a guess. It never goes below 720p. For a card that is the limit it sets the
  picture options that cost card time back to the original; for a processor that is the limit it leaves the picture alone.

## What was measured

On December 29, 2026, on the development PC only (Ryzen 9 9900X, RTX 4070), held to three or four of its cores with a second program
keeping the other half of each busy. By the work they can do, four such cores are a little more than an i7 of 2013 and three of them
about an i5 of 2013. They keep this PC's cache, memory and graphics card, so they say nothing about a card of 2013.
All figures and what they do not show: [performance-baseline.md](performance-baseline.md#the-rest-of-the-speed-package-older-pcs-2026-12-29).

| Stand-in | Plays | Slowest moments | Cutscenes |
|---|---|---|---|
| Four slowed cores (about an i7 of 2013) | 60 FPS | 55 to 57 FPS, no stop | 30, slowest moments 22 to 28 |
| Three slowed cores (about an i5 of 2013), plays at 60 | 54 to 59 FPS | 6 to 29 FPS, a few stops of 0.1 to 0.45 s a minute | 30, slowest moments 18 to 24 |
| Three slowed cores, plays at a steady 30 | 30 FPS | 26 FPS, worst frame 79 ms | 30 |

Before this work the same stand-ins gave 56 FPS in plays with the slowest moments at 13 (four cores) and 34 FPS with the slowest
moments at 5 (three cores).

**Not measured:** any PC of 2013, a graphics card of 2013, a card with 2 GB or less, a hard disk, a processor without AVX2.

## For strong PCs

Render size goes up to 8K (`RSX_SCALE=2880p` and `4320p`, or 4, 5 and 6 times; **5K** and **8K** on the Picture screen).
A picture larger than the window is averaged down to it. 8K draws 36 times the pixels of 720p.

## Changes of 2026-12-30

Three fixes that matter most on few cores ([performance-baseline.md](performance-baseline.md#where-the-time-went-and-six-fixes-2026-12-30)):
the score bar is drawn once in place of three times, the render loop sleeps until the renderer is done in place of spinning, and job workers
are woken for work only. On three slowed cores plays went from 55.9 to 59.6 FPS with the slowest 1% at 14 to 30, to 59.9 FPS with the slowest
1% at 47 to 48 and no frame over 50 ms (two matches). Four slowed cores and a real PC were not run. A trial on two slowed cores the same day
(old build): about 11 FPS in plays, so two such cores stay too few.

## The first settings come from the hardware (2026-12-30)

A copy without `run\picture.txt` is a new one, and the launcher chooses its picture from the PC before the first start
(`perf::first_picture` in `launcher/src/perf.rs`; the Performance screen's "Best for this PC" gives the same until a game has been played):

| The card's own memory | Resolution, at most | Options |
|---|---|---|
| Under 3 GB, or a chip built into the processor | 720p (original) | the original picture |
| 3 to 5.5 GB | 1080p | FXAA, 16x distant turf |
| 5.5 to 7.5 GB | 1080p | SMAA, 16x, 2x shadows, better turf |
| 7.5 to 11 GB | 1440p | the same with FSR, contact shadows 20 and light beams 20 |
| 11 GB and more | 4K | FSR, SMAA, 16x, 4x shadows, turf and 3D blades, sharpening 50, contact shadows 20, light beams 20 |

- Never above the display's own height (a 1080p display gets 1080p at most), never below 720p. HDR stays off: it needs HDR switched on in Windows.
- **Frame rate:** Uncapped, or the original rate on a slow processor (four threads or fewer, or a core under 60% of a Ryzen 9 9900X): the pictures
  in between take processor time. A slow processor changes nothing else; the other options cost the card time.
- **Performance options:** plays on Automatic (60, and a steady 30 by itself where 60 does not hold); a higher priority on four threads or fewer.
- The steps are set from one measured card (an RTX 4070 with 12 GB: 5.7 ms for a 4K picture with every option, 2.5 ms at 1440p, 0.7 ms for the
  original) with room for a card a third as fast. **No other card has been tried.** Memory says little about how fast a card is, so after the
  first game the Performance screen goes by what was measured, and says so when the card was the limit.
- On the PC the game is developed on (RTX 4070, a 1440p display) it chooses 1440p with FSR, SMAA, 16x, 4x shadows, grass, sharpening 50, contact
  shadows 20, light beams 20, Uncapped.
