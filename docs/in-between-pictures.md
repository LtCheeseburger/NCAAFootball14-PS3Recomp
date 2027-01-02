# More than 60 pictures a second

Card X4 of the [roadmap](history/roadmap-2026-12-27.md), built 2026-12-28. Off in the game itself; since 2026-12-29 the launcher starts a new copy without a limit (`max`), except on a slow processor. The game runs exactly as before; the renderer draws extra pictures
between the game's own, with every player and the camera moved to where they are at that moment.

## Using it

In the launcher: **Picture**, **Frame rate**. Without the launcher, set the variable:

| `RSX_FPS` | What is shown |
|---|---|
| `0`, or not set | The game's own pictures: 60 a second in plays and menus, 30 in cutscenes |
| `display` | One picture for each refresh of the display, or fewer, evenly spaced, if the card cannot draw that many: see [A busy card](#a-busy-card) |
| a number, 30 or more | That many a second |
| `max` | As many as the card makes in 85% of its time. The picture can tear, as in any game without VSync |

`display` never tears; `max` is what the launcher starts a new copy with, and **Frame rate** on its Picture screen sets a limit (120, 144, 165, 240, the display's rate) or none. Menus stay at 60: nothing in them moves in 3D.

## Why the game's speed cannot change

The game is not run faster. Its three loops, its physics, its sound and its clocks do not know that this exists: no value goes back into the
game's memory. The plan of 2026-12-15 ([uncapped-fps-roadmap.md](history/uncapped-fps-roadmap.md)) asked for this, because the simulation runs in fixed
steps of 1/30 s.

**Measured**, `tools/scene_times.py`. The show before the match is the same every time. Seconds from its start to three of its camera cuts:

| Run | Cut 1 | Cut 2 | Cut 3 |
|---|--:|--:|--:|
| Off | 1.66 | 23.34 | 33.62 |
| 165 a second, three runs | 1.63 to 1.66 | 23.31 to 23.34 | 33.55 to 33.59 |
| `max`, 500 to 800 a second | 1.66 | 23.31 | 33.48 |
| 4 slowed cores, off, three runs | 1.77 to 1.79 | 23.36 to 23.50 | 33.60 to 33.67 |
| 4 slowed cores, 60 a second | 1.73 | 23.39 | 33.67 |

The sound keeps real time in all of them: 187.5 blocks a second, no gap in the match.

## How it works

1. The graphics card draws the game's picture N from a list of commands. The list stays as it is and is run again for each extra picture.
2. Before that, the matrices and bones are rewritten: `C(N) + t * (C(N) - C(N-1))`. At `t = -1` everything is where it was in picture N-1, at 0
   where it is in N. Each draw of N is matched with the same draw of N-1 by its shader, meshes, textures and place. One without a match (2 to 4%)
   follows the camera.
3. `t` comes from the game's own time of each picture, which `game/frame_timer.c` hands to the renderer.
4. A thread of its own ("RSX display") writes the constants, starts the extra pictures and shows all pictures, the game's too.

**What moment is shown.** In plays, half a picture (8 ms) behind the newest one. An extra picture is then at most half a picture ahead of what the
game has computed. Waiting a whole picture would need no looking ahead, but would make the controls 8 ms slower. In 30 FPS scenes nobody plays, so
they are shown a whole picture behind and nothing in them is a guess.

<a id="a-busy-card"></a>**A busy card.** The game's next picture has to wait until the card has finished the extra picture it is drawing. At 720p that is 1.5 ms and does not
matter. At 4K with every option it is 6 ms, and in the first version it made the game's own pictures late. So when an extra picture and one of the
game's do not fit between two refreshes, the renderer changes to a second schedule:

- As many pictures for each of the game's as fit into 80 to 90% of its time, evenly spaced. In plays that is one extra picture for each of the
  game's (120 a second), in cutscenes two or three (90 to 120).
- An extra picture is begun only if it will be done before the game's next one comes. If one is late all the same, the game goes on, and waits for it only
  when it has something new to draw.
- It is drawn ahead, and shown at its exact moment. That needs a display with variable refresh (G-Sync, FreeSync). The renderer finds out by itself,
  from when the display takes the pictures.
- On a display with a fixed rate every picture stands for 2, 3 or 4 refreshes instead. If that is still too much (`RSX_FPS_ROOM`, 93% of the card's time),
  only the game's own pictures are shown.

**When the game's own picture stands.** At a camera cut, when more than a third of the draws have no match, and when nothing moves.

**What must not change.** The game's next picture has to begin with what its last one left, not with what an extra picture left.

- Some surfaces use their old contents: exposure, the crowd's pictures, glow. An extra picture starts from a copy of them as they were before N.
- Before the renderer sends anything else to the card, every surface that is not about to be drawn anew is put back from a copy as N left it. If there
  is no copy yet, N is drawn once more exactly as it was, and from then on there is one.
- The same happens before the game reads a picture back from the card.

## Checks

| Check | Result |
|---|---|
| Recorded frames, the program of 2026-12-27 against this one with `RSX_FPS` off, and with `max`: the same bytes? | 21 of 21, on each of 4 recordings |
| Recorded frames with extra pictures that are wrong on purpose (`RSX_FPS_TEST=1`): are the game's own pictures the same bytes as without? | 21 of 21, on each of 4 recordings |
| The same with 1440p, SMAA, 4x shadows, contact shadows, light beams and 3D grass on | 21 of 21, on 2 recordings |
| The same with 4K, SMAA, 4x shadows, contact shadows, light beams, 3D grass and HDR on | 21 of 21, on each of 4 recordings |
| The same with nothing put back (`RSX_FPS_TEST=2`), to see that the check can fail | It fails: 3 of 21 on `grass5` |
| Picture N drawn again at its own moment, in a match | The same bytes, each time |
| Picture N moved back to the moment of N-1, against the game's N-1, in cutscenes | 0 to 4% of the pixels differ visibly; N itself differs in up to 35% |
| Direct3D's debug layer | No error, no new warning |

`RSX_FPS_LOG=1` writes a line every five seconds. `RSX_FPS_SHOTS=<folder>:<every>` saves extra pictures beside the game's own.

## Measured

Test PC: Ryzen 9 9900X, RTX 4070, 720p, 165 Hz display. The same exhibition, played by the computer.

| | Off | `display` (two runs) | `max` |
|---|--:|--:|--:|
| Shown a second, plays | 60 | 165.0, 165.0 | 680 |
| Shown a second, cutscenes | 30 | 163.2, 162.9 | 656 |
| The game's own pictures, plays: a second, slowest 1% | 60.0, 52.5 | 60.0, 52.6 to 52.8 | 60.0, 52.7 |
| The same, cutscenes | 30.0, 27.0 to 27.2 | 29.9 to 30.0, 25.1 to 26.5 | 30.0, 25.4 |
| Time between pictures against the display's beat | | 0.04 ms off on average | |
| One extra picture: processor, graphics card | | 0.02 to 0.2 ms, 1.3 to 1.6 ms | the same |
| Graphics card busy (it lowers its clock when it can) | 25% | 29 to 31% | 50% |
| "RSX display" thread | | 8 to 9% of a core | 18% of a core |

The refreshes that are missing in cutscenes are camera cuts: the first picture after one has nothing to be compared with, and stands until the
next. The graphics card holds about 1.1 GB for the game with it on, 1.0 GB without.

At 4K with SMAA, 4x shadows, contact shadows, light beams, 3D grass and HDR on the same display, where one picture takes the card 5.5 to 8 ms:

| | Off (two runs) | `display`, first version | `display` now (two runs) |
|---|--:|--:|--:|
| Shown a second, plays | 60 | 69 to 99, uneven | 114 to 120 |
| Shown a second, cutscenes | 30 | | 88 to 114 |
| The game's own pictures, plays: slowest 1% | 51.4, 44.8 | 39.5 | 52.6, 53.3 |
| The same, cutscenes | 26.9, 26.4 | 22.3 | 25.4, 25.2 |
| Graphics card busy | 34% | 90% | 75% |
| Graphics memory | 1.8 GB | | 2.6 GB |

On [four slowed cores](cpu-threads.md#four-slow-cores-2026-12-28) with `RSX_FPS=60`, where the game itself makes about 50 pictures a second in plays:

| | 720p | 4K |
|---|--:|--:|
| Shown a second, plays | 56.7 (before the last change) | 58.5 |
| Shown a second, cutscenes | 59.9 | 59.6 |

The game used 2.6 GB of main memory in the 4K run.

"4 slowed cores" is four of the test PC's cores with a second program keeping each half busy. An i5-4690K is slower still.

All matches of the day, old and new build, also with less processor, memory and graphics memory: [benchmark](history/benchmark-2026-12-28.md).

## Limits

- Text, the score bar and menus change at the game's own rate.
- Shadows that the game updates now and then, and particles without a match, move at the game's rate too. So does most of the crowd:
  see [The crowd](#the-crowd).
- `RSX_RECORD_THREAD=1` and `GPU_OVERLAP=0` do not go together with it: `RSX_FPS` then stays off and says so in the log.
- 165 a second needs a card that draws a picture in about 2.7 ms or less. The RTX 4070 does that at 720p, not at 4K with every option.
- Not tried yet: a real PC of 2013, and a complete game.

## Changes of 2026-12-30

Patch 0119 ([upstream.md](upstream.md#in-between-pictures-with-a-fresh-price-patch-0119)): the price of an extra picture no longer stands
still while none is shown (at 4K with every option that had switched them off for 41% of the play time), extra pictures give way when the game is
behind its rate, none are shown under 25 a second, and none with two processors or fewer (`RSX_FPS_FORCE=1`). Measured: 118 pictures a second in
plays at 4K against 98.

## The crowd

The fans in the stands are flat pictures. The game draws them into one surface of 2048x256 with 16 cells, one pose in each, and every fan has a cell. It does
not draw all cells anew for each picture: 4 of them in plays, 8 in 30 FPS scenes, cells 0 to 7 in one picture and 8 to 15 in the next.

**The fault, until January 1, 2027.** All cells use the same few meshes. The matching did not look at where in the surface a draw goes, so cell 8 of picture N
found its match in cell 0 of N-1, and the extra pictures moved a fan from one pose into another's. In a scene after a touchdown the whole stand threw its arms
up and down in turns, as if cheering at high speed. It only happened with more than 60 pictures a second, which is what the launcher starts with. Found in a
player's video.

**Now** a draw into a part of its surface is matched inside the same part only. A cell that N-1 did not draw stays as the game drew it. `RSX_FPS_CELLS=0` is the
old way.

| Check, January 1, 2027 | Old way | Now |
|---|--:|--:|
| Start of an exhibition with CFBR, `max`: N moved back to the moment of N-1, against the game's N-1 | 188 pairs | 138 pairs |
| More than 1% of the upper half of the picture, where the stands are, visibly different | 21 | 1 |
| The worst | 16.9% | 1.4% |
| Recorded frames: the game's own pictures, the same bytes as with `RSX_FPS` off | 7 of 7 | 7 of 7, also with `RSX_FPS_TEST=1` |

The two matches had other opponents and so not the same scenes. The one pair that is left shows fans a small step further in their pose: the game's own rate.
Not tried: the scene after a touchdown from the video itself.
