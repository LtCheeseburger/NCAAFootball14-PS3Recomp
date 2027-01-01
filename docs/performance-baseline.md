# Performance baseline, 2026-12-15

Native 1280x720, patches 0001-0051, no RenderDoc and no captures. In the stadium the game presents
**13-24 FPS (median 17.4)**. The limit is one CPU thread, the one that turns the game's GPU commands
into D3D12 work. The graphics card is mostly idle.

> **Newest results:** [a full game on December 25](#a-full-game-2026-12-25) at 60 FPS in plays, and
> [the first other PC and cheaper graphics work](#the-first-other-pc-and-cheaper-graphics-work-2026-12-26).
>
> **Update, same day.** Patches 0052 and 0053 are measured under
> [After patch 0052](#after-patch-0052). The rest of this page is the state before them.

## Test system and build

| | |
|---|---|
| CPU | Ryzen 9 9900X, 12 cores, 24 threads |
| GPU | GeForce RTX 4070, 12 GB, driver 32.0.16.1088 |
| OS | Windows 11 Home 10.0.26300, *Balanced* power plan |
| Display | 1920x1080 at 74 Hz |
| Build | Runtime `-O2 -msse4.1`; generated PPU code `/O2 /Ob1`; `/OPT:REF /OPT:ICF`; no LTO, no PGO |
| Game | BLUS31159 v1.02, exhibition, Tennessee at Alabama |
| Run | `PS3_VERBOSE=0`, `PS3_STDIO_UNBUFFERED=0`, VSync on, warm shader cache, `FRAME_LOG` on |

## Results by scenario

Frame times come from `FRAME_LOG`, one line per presented frame. *Render* is the time in `render_frame`
(recording and submitting D3D12 work), which is part of the frame. CPU is in cores. GPU and clock
figures are one-second samples.

| Scenario | Sec | Avg FPS | Median FPS | 1% low | p50 ms | p95 ms | p99 ms | Max ms | Render ms | Draws | CPU cores | GPU 3D % | GPU MHz |
|---|--:|--:|--:|--:|--:|--:|--:|--:|--:|--:|--:|--:|--:|
| Main menu | 20 | 65.0 | 64.7 | 49.0 | 15.5 | 17.2 | 18.0 | 34 | 2.9 | 514 | 7.6 | 18 | 446 |
| Team selection | 40 | 64.7 | 65.2 | 38.2 | 15.3 | 17.8 | 18.9 | 33 | 3.5 | 278 | 7.3 | 18 | 284 |
| Pre-game cut scenes | 26 | 22.1 | 23.1 | 8.7 | 43.3 | 58.7 | 89.1 | 124 | 8.0 | 1245 | 9.0 | 33 | 1891 |
| Stadium flyover | 10 | 15.5 | 14.5 | 13.0 | 69.0 | 73.2 | 75.9 | 77 | 14.0 | 2564 | 9.0 | 36 | 2072 |
| Coin toss | 6 | 24.0 | 24.3 | 11.7 | 41.2 | 44.4 | 47.3 | 86 | 7.1 | 1024 | 9.1 | 35 | 1950 |
| Kickoff return | 7 | 15.5 | 18.0 | 5.1 | 55.4 | 100.6 | 110.2 | 198 | 14.5 | 2355 | 9.0 | 31 | 1603 |
| Play selection, stadium-wide camera | 21 | 13.6 | 13.6 | 10.9 | 73.6 | 80.3 | 87.9 | 94 | 16.8 | 3215 | 9.0 | 35 | 1774 |
| Pre-snap | 16 | 18.2 | 18.4 | 11.7 | 54.4 | 60.0 | 63.5 | 106 | 12.8 | 2215 | 9.1 | 34 | 1700 |
| Live play | 9 | 18.1 | 18.3 | 15.7 | 54.8 | 59.7 | 63.3 | 64 | 13.1 | 2266 | 9.1 | 29 | 1286 |
| Tackle | 3 | 17.5 | 18.0 | 8.4 | 55.4 | 64.3 | 119.1 | 119 | 13.4 | 2315 | 9.1 | 29 | 785 |
| After the play | 6 | 18.1 | 18.3 | 12.4 | 54.6 | 67.0 | 79.7 | 80 | 11.2 | 1880 | 9.1 | 35 | 855 |
| Pause menu in the stadium | 22 | 13.3 | 13.2 | 7.6 | 75.8 | 84.9 | 97.7 | 148 | 17.0 | 3325 | 9.0 | 34 | 1177 |
| Instant replay | 20 | 16.7 | 17.1 | 9.6 | 58.3 | 67.5 | 83.5 | 116 | 13.2 | 2196 | 9.0 | 36 | 1566 |

The short scenarios hold few frames (the tackle about 50), so their 1% lows are one or two frames. A 0.1%
low needs at least 1,000 frames: main menu 29.4, team selection 30.1, all stadium frames together 6.0.

**All 3,467 frames from the flyover on:** average 16.9, median 17.4, 1% low 9.0, 0.1% low 6.0.

| Frame time | Frames | Share |
|---|--:|--:|
| Under 33.4 ms | 2 | 0.1% |
| 33.4-50 ms | 696 | 20.1% |
| 50-66.7 ms | 1,684 | 48.6% |
| 66.7-100 ms | 1,060 | 30.6% |
| Over 100 ms | 25 | 0.7% |

No stadium frame meets the 16.67 ms target. A live play needs to be 3.3 times faster, and the
stadium-wide camera 4.4 times.

### Memory, power and stalls

- Peak working set 2,616 MB, private memory 1,582 MB, process VRAM 366 MB. About 45 threads.
- About 25 W GPU board power in the stadium.
- **Shader compiles:** 40 frames compiled something, 188 compiles and 121 ms in all with a warm cache. The
  worst two frames spent 48 and 42 ms compiling. An earlier run had one frame with 407 ms. A cold cache was not measured.
- **Loading:** 15-20 s from *Start Game* to the team ratings screen. The worst hitches are there: 411 ms in
  this run, up to 1,305 ms with verbose logging.
- **Logging:** `PS3_VERBOSE=0` barely changes the median, but the worst hitches shrink. Verbose runs write
  about 3,000 lines a second.

## Where a stadium frame goes

A separate run with the built-in counters on (`PERF`, `VTX_STATS`, `GCM_PASS_STATS`, `WAIT_STATS`,
`D3D12_VSYNC=0`) averaged 15.5 FPS, 64.5 ms per frame, over 5,728 stadium frames. The counters cost a
little, so read these as proportions.

| Graphics thread, per frame | ms | Share |
|---|--:|--:|
| Expanding and copying indexed vertices (`d3d12_draw_indexed`) | 24.6 | 38% |
| `render_frame` (recording, submitting, 1.6 ms waiting for the GPU) | 14.6 | 23% |
| Other FIFO work: methods, state, shader and texture lookup, non-indexed draws | 21.7 | 34% |
| Outside the FIFO (ticks, presenting, message pump) | 3.6 | 5% |
| **Total** | **64.5** | |

The thread is inside the FIFO processor 94% of the time. Each second it reads 23 million indices and
converts 10-11 million vertices, about 0.7 million per frame, into slots of 256 bytes. (An earlier version of this page
said 23 million vertices were written. That counter counts indices for indexed draws.) About 9 ms of
`render_frame` prepares the draws: 6.6 ms for texture descriptors and 2.3 ms for pipeline lookups.
Presenting costs 0.2 ms.

Frame time follows the number of draws: about 26 ms + 15 us per draw (r = 0.84).

### Sampled functions

`tools/sample_native.py`, during play:

| Thread | Load | Where |
|---|---|---|
| Graphics / FIFO | ~100% of a core | `rsx_fetch_attrib` 40%, `d3d12_draw_indexed` 11%, `vp_get_vs` 7%, `gcm_rsx_process_fifo_unlocked` 5%, `rsx_fp_code_hash` 4%, `strchr` 4%, `rsx_process_method` 3%, `render_frame` 3%, `vp_tex_chain_csum` 2% |
| Six SPU threads | ~100% of a core each | Mostly polling for work: `job_util_job_memcpy_spu_func_0003F920/F958`, slim reader/writer locks |
| PPU thread A | ~100% of a core | `ppu_stdcx64` 19-26%, `func_005C5D90` |
| PPU thread B | Spinning | Short sleeps (`ZwDelayExecution`) |

Nothing calls `strchr` per draw in the renderer's source, so that name may be a neighbouring C-library
routine. Find its caller before acting on it.

### GPU

The GPU's own frame time was not measured directly. Two facts bound it: the CPU waits for it 1.6 ms per
frame, and 34% load over a 55 ms frame is roughly 19 ms *at reduced clocks* (the card idles between 600 and
2,100 MHz because it has little to do). It is not the limit today. Whether it fits in 16.67 ms at full clock
needs timestamp queries, which is the first task in [60fps-roadmap.md](history/60fps-roadmap.md).

## Timing and simulation

What the game does, read from its code and its memory while it ran:

- Each frame ends with two GPU commands: wait until a label reaches 0, then set it to the *swap
  interval*. The game's vblank handler (`func_00F3361C`) counts that label down.
- The interval is set by `func_00F32B90` and stored at `+0x13AC` in the renderer's device object. In the stadium it is
  2 on every frame. *Correction, 2026-12-24: that holds for cutscenes. In plays the game sets 1, so it is designed to
  play at 60 FPS ([details](history/60fps-roadmap.md)).* The menus run at about 60.
- **Our runtime skipped the wait** (until [patch 0054](#after-patch-0054-the-games-30-fps-limit)). `GCM_SEMA_ACQUIRE` is off by default in `cellGcmSys.c`. Forcing the interval to
  1 or to 8 in memory changed nothing at 18 FPS. Nothing will hold gameplay to 30 once rendering is faster.
- The vblank tick is every 16 ms (62.5 Hz), not 59.94 Hz, from a clock with ~15.6 ms resolution. Menus ran
  at 64.7-65.2; that was the game's own 65 FPS limiter, see [frame pacing](frame-pacing.md).
- Vblank ticks and FIFO work share a thread, and pending ticks are one bit. If a pass takes 70 ms, the
  ticks it delayed reach the game as one.

Does the simulation follow the frame rate? The on-screen clocks were timed against real time:

| State | FPS during the test | Real seconds per tick |
|---|--:|--:|
| Waiting for the snap | 15.2-18.9 | 0.91-1.12 by test, about 1.00 overall |
| Play-call screen | 12.5-18.4 | 1.43-1.56 |

At 18 FPS a simulation that advanced one 1/30 s step per frame would run at 0.6 speed. It does not. The
slower play-call clock shows at the same FPS as a correct one, so it belongs to that screen, probably by design.
So the clocks follow real time below 30 FPS.

Not tested: anything above 30 FPS, and player movement, physics, animation, AI or cut scenes separately.
Audio has its own real-time clock (187.5 blocks per second) and the guest timebase comes from the
host's performance counter, so neither depends on frames.

## Reproducing this

1. Build with `tools/build_game.bat`.
2. Set `PS3_VERBOSE=0`, `PS3_STDIO_UNBUFFERED=0`, `FRAME_LOG=<csv>` and `PAD_FILE=<file>`, then `tools/run_game.bat`.
3. Note `time,name` at the start of each scene in a marks file (QPC milliseconds, as in the log).
4. `python tools/frame_stats.py <csv> --marks <marks>`; `python tools/sample_native.py` for functions.

Raw CSVs, profiles, scenario script and clock tests: `build/evidence-2026-12-15/perf/` (local only).

## Limits of this baseline

- One PC, one stadium, one matchup, one session per table. Differences under about 10% are not meaningful.
- A frame includes the counters' own cost in the second run.
- An early run once dropped to 6-47 FPS in the menus. It did not recur in later runs; the cause is unknown.
- Not measured: cold shader cache, full games, other stadiums, weather, night games, dynasty mode.

## After patch 0052

Patch 0052 resolves a draw's vertex arrays once instead of once per attribute of every vertex.

**Same scene, old and new path switched in the running game** (three turns each). This is the comparison to
trust, because nothing else changes:

| Scene | Old FPS | New FPS | Old ms | New ms | Indexed conversion, old | New |
|---|--:|--:|--:|--:|--:|--:|
| Line of scrimmage | 18.2 | 24.8 | 54.9 | 40.3 | 24.8 ms | 11.0 ms |
| Pause menu, stadium-wide camera | 13.6 | 18.2 | 73.7 | 55.0 | 27.2 ms | 12.3 ms |

**Baseline route again** (Tennessee at Alabama, one run each, the new one with a large file copy running):

| | Before | After |
|---|--:|--:|
| Menus | 65 FPS | 65 FPS |
| Two drives, average | 16.9 FPS | 25.1 FPS |
| Frames of 1,200 draws or more: average | 16.0 FPS | 22.2 FPS |
| Same frames: median | 17.1 FPS | 23.6 FPS |
| Same frames: 1% low | 8.7 FPS | 10.0 FPS |
| Same frames: 0.1% low | 5.7 FPS | 5.7 FPS |
| Live-play frames faster than 30 FPS | 0% | 19% |

The plays differ between runs, so this route overstates the gain of the patch: the switched test gives
+34% to +36%. The worst hitches did not improve.

- **GPU time**, now measured with timestamps: 10 ms per frame in live plays and 3.5 ms in menus. The card was
  below full clock, so these are upper bounds.
- **Game speed:** the play clock counted 15 seconds in 15.7 seconds of real time at 23 FPS.
- Evidence: `build/evidence-2026-12-15/perf/perf5-*` and `poke.py` (git-ignored).

## After patch 0054: the game's 30 FPS limit

Build `game-0054`, one 11-minute run with the limit on (Ole Miss at Alabama). The figures under
[Timing and simulation](#timing-and-simulation) describe the runtime before this patch.

| Check | Result |
|---|---|
| Vblank rate | 5,396 ticks in 90.023 s: 59.9400 Hz |
| Tick spacing | median 16.5 ms, 98% between 16.3 and 17.1 ms |
| Frames of 700-1,200 draws after kickoff | median 33.4 ms, 98% between 27.0 and 40.2 ms |
| Game speed, waiting for the snap | 13 play-clock seconds in 12.985 s |
| Waits that expired | 0 |

How often a stadium frame arrives in under 30 ms, by weight of the scene. The plays differ between runs:

| Draws in the frame | Limit on | Limit off, same build | Before (0053) |
|---|--:|--:|--:|
| 1,200-1,600 | 4.0% | 26.4% | 41.7% |
| 1,600-2,000 | 0.3% | 0.0% | 13.6% |
| 2,000 or more | 0.0% | 0.0% | 0.0% |

- **Heavy scenes are not faster or slower.** They take 41-56 ms, so they almost never reach the wait (0.05 ms per frame or less).
- The team ratings screen ran at about 50 FPS and spent no time in the wait, so it is not held to 30.
- The play clock still runs at about 1.5 s per tick after a play and while choosing one, as it did before.
- **The run with the limit off is short** (1,286 stadium frames): the game window was closed during it.
- **One unexplained stall.** An early test on build 0053, with only the old wait switched on, stopped for 20 and
  then 37 seconds while loading the stadium. It did not happen on the new build, where the worst gap was 0.6 s. A
  run without any wait had also shown a 16.7 s gap, so the wait is not the proven cause.
- Not tested: ten boots, a full game, and more than 90 s of tick counting.
- Evidence: `build/evidence-2026-12-15/perf/lim1-*`, `lim2-*`, `lim3-*` (git-ignored).

## A full game, 2026-12-24

Patches 0001-0067, 1280x720, computer against computer, LSU at Alabama, a whole game from the opening scenes to the final
whistle: 38.1 minutes and 106,573 frames, no crash. The disc's graphics archive is the one of December 18.

| | Frames | Average | Slowest 1% | Over 38 ms | Over 100 ms | Worst |
|---|--:|--:|--:|--:|--:|--:|
| 60 FPS scenes (plays) | 77,413 | 59.8 FPS | 42.2 FPS | 5 | 2 | 596 ms |
| 30 FPS scenes (cutscenes) | 29,160 | 29.4 FPS | 13.0 FPS | 1,453 | 52 | 383 ms |

The two kinds are told apart by the median of the 31 frames around each one. The most draws in a frame were 2,931.

## A full game, 2026-12-25

Patches 0001-0077, 1280x720, computer against computer, Tennessee at Alabama, from the opening scenes to the final
whistle: 46.4 minutes and 138,610 frames, no crash. The program is the one of the release,
with a `game.dll` that the release's own setup made. Same counting as above, but other teams and another course of the game.

| | Frames | Average | Slowest 1% | Over 38 ms | Over 100 ms | Worst |
|---|--:|--:|--:|--:|--:|--:|
| 60 FPS scenes (plays) | 110,769 | 59.8 FPS | 45.1 FPS | 14 | 1 | 115 ms |
| 30 FPS scenes (cutscenes) | 27,841 | 29.9 FPS | 19.6 FPS | 300 | 9 | 135 ms |

Another game the same day, stopped after 43 minutes of play, gave 46.6 and 19.5 FPS for the slowest 1%.

- **Sound:** no block came late after loading.
- **Processor:** 4.8 cores busy on average, against 5.9 the day before.

### What changed

Computer against computer, 440 to 480 s each, frames after flip 6,000. One run each unless noted, so small differences mean nothing.

| Build | Over 50 ms | Over 100 ms | Worst | Slowest 1% |
|---|--:|--:|--:|--:|
| No reflection rebuilds after cutscenes, native SPU maths | 28 | 13 | 321 ms | 19.8 FPS |
| and one lookout per job queue, vector maths with FMA (three runs) | 23, 31, 9 | 4, 6, 1 | 141, 202, 108 ms | 23.4, 22.0, 25.7 FPS |
| and waiting threads give their core back after 3 ms (three runs) | 8, 13, 5 | 1, 1, 1 | 103, 132, 102 ms | 26.3, 25.2, 26.9 FPS |

A profile of the stalls that are left shows no single cause. About a quarter of the time is threads waiting for each other, the rest is ordinary
game code.

## The first other PC, and cheaper graphics work, 2026-12-26

A tester's log of ten minutes with the December 25 release: Ryzen 5 2600X (6 cores), Radeon RX 5500 XT, 48 GB, game on a hard disk,
Windows 10. Average ms per frame.

| | Frames | Average | Graphics thread drawing | of it waiting for the card | Graphics card |
|---|--:|--:|--:|--:|--:|
| Plays | 8,513 | 22.7 FPS | 28.1 | 2.9 | 12.7 |
| Cutscenes | 4,244 | 25.6 FPS | 20.2 | 0.1 | 9.5 |

The graphics thread was busy 98% of the time; nothing else was near its limit. Every dozen seconds or so the card's time per frame
also rose from about 7 to 20-30 ms for a few seconds. On the test PC the same happens when the card saves power at light load: a
frame of 1,700 to 1,900 draws takes 6 to 8 ms with the card's memory at 405-810 MHz and 1.7 ms at 10,501 MHz. Whether that is the
cause on the tester's PC is open. The log records the clocks since then (`clock` lines).

### What changed

Patch 0078 builds the next batch while the card draws the last one. Patch 0079 stops repeating work for draws that did not change.
Four recorded frames of the stadium, played in turns, old and new alternating, three runs each, the median of each run in ms per frame.
Other programs were using the processor, so both sides are slower than on a quiet PC.

| Graphics chip | Before | After | |
|---|--:|--:|--:|
| RTX 4070 | 19.9, 20.9, 21.5 | 11.9, 11.8, 10.0 | 44% less |
| Built into the Ryzen 9 9900X (2 compute units) | 24.0, 27.8, 24.9 | 13.0, 12.9, 13.8 | 48% less |

Of the time on the RTX 4070, drawing went from 11.9 to 4.9 ms and reading the game's commands from 7.0 to 6.3.

The same scripted start of a game on the test PC, from 130 s on, with other programs running. One run of the release and two of the
new version, so this is a check, not a measurement:

| | Release: draws | drawing | New: draws | drawing | New, second run: draws | drawing |
|---|--:|--:|--:|--:|--:|--:|
| Cutscenes | 1,718 | 10.3 ms | 1,698 | 3.6 ms | 1,728 | 4.4 ms |
| Plays | 1,788 | 12.9 ms | 1,354 | 3.0 ms | 1,791 | 3.9 ms |

One more run of the new version stopped for 6 and 12 s while the stadium loaded, with the graphics thread idle, seconds after another
program had started. The run after it did not. The cause is not proven; older versions have stopped for 3 to 6 s there too.

The built-in graphics chip, about as slow as they come, played ten minutes without a crash: plays 54 FPS, cutscenes 30.

**Estimate for the tester's PC:** with the same savings, 26 to 27 ms per frame in plays instead of 44, so more than 30 FPS. Not measured.

## The speed package, stage 1, 2026-12-28

Patches 0093 to 0096 and the 1 ms sleep of LoopRender (docs/upstream.md), against the build before them (commit 8f5f9e0), Ryzen 9 9900X and RTX 4070, 720p.
Computer against computer, 165 s from the start, old and new in turns, three pairs in each mode. FPS, the median of three matches; in brackets the change of each pair.

| | Before | Stage 1 | Each pair |
|---|--:|--:|---|
| Normal: plays | 60.0 | 59.9 | (-0.1%, -0.2%, -0.1%) |
| Normal: cutscenes | 29.9 | 30.0 | (-0.1%, +0.2%, +0.1%) |
| Normal: cores busy | 2.24 | 2.13 | (-5%, -6%, -2%) |
| Frame limit raised: match | 95.3 | 111.6 | (+13%, +23%, +16%) |
| Frame limit raised: the show before the kick-off | 86.9 | 106.2 | (+14%, +19%, +24%) |
| Frame limit raised: cores busy | 3.19 | 3.43 | (+8%, +9%, +8%) |
| Four slowed cores: plays | 53.1 | 56.3 | (+6%, +5%, +8%) |
| Four slowed cores: cutscenes | 30.0 | 29.8 | (-0.9%, -0.5%, +0.2%) |
| Four slowed cores: cores busy | 2.70 | 2.57 | (-4%, -5%, -3%) |

- The slowest 1% of the plays in normal mode reads worse in every pair (50.8 to 45.5 FPS). It is one picture per match: the first of a new play, about 2,000 draws,
  43 to 64 ms in the old build and 45 to 62 ms in the new one. The split into plays and cutscenes counted it as a play in two new matches and as a cutscene in the old ones.
  Median, 95th and 99th percentile of the plays are the same to 0.2 ms.
- Four recorded frames: 40 of 40 pictures identical, about 7 to 10 ms a frame, the same in both builds. The recorder does not run the game, so it shows none of the gain.
- No crash or freeze in 12 starts of the new build, nine of them the matches above. `test_spu_idle.c`, which had failed once beside two builds, passed five times on the quiet PC.
- Left out and played again: matches that never reached the field. The files lay on a USB hard disk, a start or a loading screen took up to 80 s, and the buttons, pressed at
  fixed times, missed. Both builds had them. Later pairs ran from an internal drive.
- One PC only. "Slowed cores" is this PC held to four cores with other work on them, not a real four-core PC.

## The speed package, stage 2, 2026-12-29

Patches 0097 and 0098 (docs/upstream.md) against stage 1, same PC, same method: three pairs in each mode, the median of three matches, in brackets the change of each pair.

| | Stage 1 | Stage 2 | Each pair |
|---|--:|--:|---|
| Normal: plays | 60.0 | 59.9 | (-0.3%, -0.3%, -0.1%) |
| Normal: cutscenes | 29.9 | 30.0 | (+0.3%, +0.2%, +0.2%) |
| Normal: cores busy | 2.08 | 2.07 | (-2%, 0%, +1%) |
| Frame limit raised: match | 111.9 | 113.0 | (+2.6%, -2.7%, +1.7%) |
| Frame limit raised: the show before the kick-off | 101.6 | 104.1 | (-2.4%, +5.3%, +2.5%) |
| Four slowed cores: plays | 55.9 | 55.4 | (+5%, -7%, +1%) |
| Four slowed cores: plays, slowest 1% | 23.1 | 25.0 | (+23%, +3%, +8%) |
| Four slowed cores: cutscenes, slowest 1% | 14.9 | 16.4 | (+46%, +7%, +10%) |

- Stage 2 is a repair, not a gain in speed: the average does not move in any mode. Only the slowest 1% on four slowed cores (show, plays and cutscenes) is better in all
  three pairs, and that figure hangs on a handful of pictures in each match.
- The game's own shader memory, counted in one match of the same build with both changes off: no overflow in the menus; from the stadium's loading screen on nearly every frame
  needs more than the 256 KB of a segment, up to 2,206 KB. With the new size of 3,072 KB no frame in nine matches outgrew it; the most was 2,272 KB.
- Expected and not seen: long pauses from compiling damaged shaders. The match with the changes off added no file to the shader cache, which
  already held 442,975 from earlier runs. A new player's empty cache was not tried.
- The slowest 1% of the plays in normal mode reads 53.1 to 45.9 FPS (-16%, -16%, +2%): again the one picture at the start of a play, 37 to 54 ms, against 45 to 52 ms before.
- Four recorded frames: 40 of 40 pictures identical to stage 1, and the same times.
- No crash, freeze or missed match in the 18 matches.

### Ten starts and a full game with stage 2

**Ten starts** to the kick-off and about 40 s of play, 1280x720: all ten reached the field and ran on until the test closed them. No freeze, abandoned park, resync or crash
report. The longest pause after the kick-off was 67 ms.

**A full game**, computer against computer, Ole Miss at Alabama (9 to 21), from the opening scenes to the final whistle: 46.6 minutes and 137,927 frames, no crash and no
freeze. Counted as for the games of December 24 and 25, but with other teams and another course of the game.

| | Frames | Average | Slowest 1% | Over 38 ms | Over 100 ms | Worst |
|---|--:|--:|--:|--:|--:|--:|
| 60 FPS scenes (plays) | 108,176 | 59.9 FPS | 49.3 FPS | 15 | 0 | 71 ms |
| 30 FPS scenes (cutscenes) | 29,751 | 30.0 FPS | 27.1 FPS | 35 | 0 | 68 ms |

- After the whistle, on the way to the end menu, four pauses of 121 to 135 ms.
- Shader memory: the most in one frame was 2,631 KB, more than in any of the short matches; no frame outgrew the 3,072 KB.
- 2.60 cores busy on average, against 4.8 in the game of December 25. Most of that comes from commit 8f5f9e0, not from the two stages. No sound block came late.
- A picture of the window every minute showed no fault. That is 50 pictures of 137,927.

## The rest of the speed package, older PCs, 2026-12-29

The build of stage 2 against the final one of December 29: stages 3 to 6, the rewritten game code (stage 7,
[game-code-rewrites.md](game-code-rewrites.md)), six native command writers, vertices decoded on the graphics card and the second graphics thread
(stage 8), patches 0099 to 0118 in [upstream.md](upstream.md). Same PC (Ryzen 9 9900X, RTX 4070), 720p, the original picture, computer against
computer, 165 s from the start, old and new in turns. The middle of the pairs; in brackets the change of each pair.

**Other programs kept one to six threads of this PC busy all evening**, so both sides ran at Windows' "above normal" priority, and a match was not
thrown away for a busy PC. Read every figure with that in mind.

"Slowed cores" is this PC held to three or four of its cores, each sharing its core with a second program that keeps the other half busy. One such
core does about 0.58 of a whole one. By the work they can do, four of them are a little more than an i7 of 2013 and three of them about an i5 of 2013
(four cores at roughly 1/2.3 to 1/2.5 of one of this PC's). They keep this PC's large cache and fast memory. **No PC of 2013 has run this build.**

| | Stage 2 | Final | Each pair |
|---|--:|--:|---|
| Three slowed cores: plays, FPS | 33.7 | 59.2 | (+85%, +66%, +73%) |
| Three slowed cores: plays, slowest 1% | 4.9 | 21.5 | (1.4 to 21.5, 10.2 to 29.4, 4.9 to 13.8) |
| Three slowed cores: cutscenes, FPS | 28.6 | 29.9 | (+1%, +6%, +5%) |
| Three slowed cores: cutscenes, slowest 1% | 9.2 | 23.2 | (+158%, +252%, +124%) |
| Three slowed cores: cores busy | 2.48 | 1.79 | (-33%, -28%, -25%) |
| Four slowed cores: plays, FPS | 55.6 | 60.0 | (+7%, +8%, +10%) |
| Four slowed cores: plays, slowest 1% | 12.9 | 56.5 | (15.9 to 56.8, 12.9 to 56.5, 12.4 to 55.7) |
| Four slowed cores: cutscenes, slowest 1% | 18.4 | 25.5 | (+73%, +49%, +18%) |
| Four slowed cores: cores busy | 2.62 | 1.77 | (-32%, -34%, -30%) |
| Whole PC: plays, FPS (two pairs) | 60.0 | 60.0 | (-0.1%, 0.0%) |
| Whole PC: plays, slowest 1% | 54.9 | 53.0 | (-9%, +2%) |
| Whole PC: cores busy | 2.12 | 1.52 | (-28%, -28%) |
| Frame limit raised, match (one pair) | 104 FPS | 301 FPS | median frame 9.0 to 2.8 ms |

- The stage 2 figures on slowed cores are worse than on December 28 (53 to 56 FPS on four): then the PC was quiet, and that day's slowed cores were not
  held at a higher priority.
- The second pair with the limit raised is missing: the old build did not reach the match and was closed by the test. The new build's match in that
  pair ran at 194 FPS over a shorter stretch.
- With the limit raised the new build's slowest 1% is 29 FPS against 41: at 300 pictures a second the hundredth part is the scene cuts, which take
  as long as before.

### Steady 30 and the other settings for older PCs

One match each, 190 s, the final library, three slowed cores unless said ([older-pcs.md](older-pcs.md)):

| Setting | Match | Slowest 1% | Frames over 50 ms | Worst |
|---|--:|--:|--:|--:|
| Plays at 60, the game's own (four matches) | 54 to 58 FPS in plays | 6 to 15 | 13 to 22 in plays | 144 to 449 ms |
| `NCAA_PLAY_FPS=30` | 30.0 FPS | 25.6 | 1 | 79 ms |
| `NCAA_PLAY_FPS=30`, stage 6 library | 29.4 FPS | 13.6 | 32 | 103 ms |
| Plays at 60, stage 6 library (two matches) | 29 to 42 FPS in plays | 2 to 9 | 41 to 50 in plays | 153 to 451 ms |
| Four slowed cores, plays at 60 | 59.9 FPS in plays | 55.1 | 0 in plays | 23 ms |
| Four slowed cores, `NCAA_PLAY_FPS=30`, stage 6 library | 29.9 FPS, 98.7% of frames at 30 to 37 ms | 24.3 | 2 | 68 ms |

- **The stops at 60 on three slowed cores are not explained.** They last 0.1 to 0.45 s and come a few times a minute. In a trace of two of them every
  thread of the game was waiting, none working. A shorter spin for waiting threads (`PS3_USLEEP_SPIN_US=200`) gave 13 frames over 50 ms and a worst of
  110 ms in one match, against 22 and 417 ms in the one before: too little to tell. At 30 they are gone.
- `NCAA_PRIORITY=high` with other programs busy (5.5 to 5.9 threads): 47 frames over 50 ms and a stop of 3 s without it, 3 frames and 101 ms with it,
  one match each on four slowed cores.
- A first start with an empty shader cache (stages 3 to 6): the match began on time; 43 pipelines were not ready when a frame needed them, 0.37 s of
  waiting in all, the longest frame 0.36 s.
- All checks at once in a match (`MESH_WATCH`, `TEX_WATCH`, `VTX_PLAN`, `MESH_MEMO` on `check`): about 10 billion vertex values compared, none
  different; no missed write in 14 reports. With the stage 8 code and `GPU_VTX=check`: two values reported, both a half float too small for a normal
  number; no missed write in 16 reports.

### Ten starts and a full game with the final build

**Ten starts** to the kick-off and about 40 s of play, 1280x720, everything at its default (the rewritten library, vertices decoded on the card, the
second graphics thread): all ten reached the field and ran on until the test closed them. No freeze, abandoned park, resync or crash report; no frame
outgrew the shader memory (2,239 KB at most). The longest pause after the kick-off was 35 to 88 ms.

**A full game**, computer against computer, Tennessee at Alabama (19 to 22 after overtime), from the opening scenes to the end menu: 50.4 minutes and
147,286 frames, no crash, no freeze, no crash report. Counted as the full games before it.

| | Frames | Average | Slowest 1% | Over 38 ms | Over 100 ms | Worst |
|---|--:|--:|--:|--:|--:|--:|
| 60 FPS scenes (plays) | 113,283 | 59.9 FPS | 55.8 FPS | 2 | 0 | 41 ms |
| 30 FPS scenes (cutscenes) | 34,003 | 30.0 FPS | 26.9 FPS | 14 | 5 | 560 ms |

- The stage 2 game of the same day had 49.3 FPS for the slowest 1% of the plays and a worst frame of 71 ms.
- The 560 ms came once, 34 minutes in: a pipeline that had not been built yet (the new log line of patch 0116 names it: vertex program
  `B677F18A`, pixel program `87DDE4EA`). It is in the shader cache from then on. The test's cache was new that evening.
- After the whistle, on the way to the end menu, four pauses of 112 to 118 ms, as in the game before.
- 1.79 cores busy on average, against 2.60 in the stage 2 game. Two sound gaps in the whole run. Shader memory: 2,646 KB at most, no frame outgrew it.
- A picture of the window every minute (51 pictures) showed no fault in the three looked at: the second quarter, the last minute and the end menu.

### Pictures in between, on a strong card

`RSX_FPS`, final build, RTX 4070, a 165 Hz display with variable refresh, HDR on. Pictures shown a second as the renderer counts them
(`RSX_FPS_LOG=1`), over the 5 s stretches of a match of 330 s in which the game made 60 a second (plays) or 30 (cutscenes). One match each.

| Picture | Plays, shown a second | Cutscenes | One picture on the card |
|---|--:|--:|--:|
| 4K, SMAA, 16x, 4x shadows, 3D grass, HDR, sharpening 50, contact shadows 20, light beams 20 | 116 where pictures in between were shown; 90 over all play time (see the correction below) | 111 | 5.7 ms |
| The same with turf only (`RSX_GRASS=turf`) | 108 | 99 | 6.0 ms |
| The same without contact shadows (`RSX_AO=0`) | 116 | 102 | 5.1 ms |
| The same at 1440p, enlarged with FSR | 124 (106 to 165) | 147 | 2.5 ms |
| 720p, the original picture, `RSX_FPS=max` (165 s) | 984 | 746 | 0.6 ms |

- **Correction, 2026-12-30.** The play figures of this table count only the stretches in which pictures in between were shown. In the 4K match
  none was shown for 41% of the play time (plain 60), so the average over all play time was 90 a second, not 116. The cause was a fault of
  ours, not the card: see [Where the time went, 2026-12-30](#where-the-time-went-and-six-fixes-2026-12-30).
- **The card is the limit here, not the processor.** The game makes a picture every 16.7 ms. At 5.7 ms each, two fit into that (120 a second) and a
  third does not, so 4K with everything stays at 120. A third fits from about 4.7 ms on.
- The old build (stage 2) gave 111 to 120 in plays at the 4K settings and 954 at 720p with `max`: the same within what two runs differ. The day's
  processor savings do not show in these numbers.
- Turf in place of 3D blades saved nothing in the play camera. Blades cost most in close-ups ([picture-options.md](picture-options.md)).
- At 1440p a picture is cheap enough for 165, but the renderer was on its 120 schedule half of the time (6 of 12 changes): a picture of the game's
  and an extra one together take 5 ms, close to the 6.06 ms between two refreshes at 165 Hz.
- Every extra picture is drawn whole, shadow maps and contact shadows included. Taking those from the game's own picture would make an extra one
  cheaper without changing any option. Not built.
- 8K with the original picture otherwise, without pictures in between: 47 FPS in plays; see [upstream.md](upstream.md#render-sizes-up-to-8k-patch-0112).

### The score bar

The CFBR score bar is drawn four extra times into the stencil mask, as recordings showed on December 28. A
community note gives a 30-byte change to the "GameClock" movie in `qkl_patch.ast`. `tools/scorebug_fix.py` makes that change in the game's own packed
copy and takes it back, byte for byte. **It does not remove the extra draws here:** a captured play frame has 400 of 476 score bar draws that only write the
mask with it, and 428 of 509 without (two frames each; the difference is the scene). The picture of the score bar was the same. The change is not
used, and the tool is kept only for whoever tries another one.

## Where the time went, and six fixes, 2026-12-30

A profile of a live match (a sampler of our own that reads each thread's stack; game code named from the object files), three reviews of the
code, and one of the recorded command stream. Numbers of this section: 720p, the original picture, the game's own rate unless a line says
otherwise, one match of 200 s each (330 s at 4K), other programs busy with about half a thread. "Cores busy" is the game's processor time in
whole seconds that held only plays, or only cutscenes.

### What the profile showed (plays, whole PC, build of December 29)

| Thread | Of one core | Of which not work |
|---|--:|---|
| `ppu LoopRender` | 41% | 21%: spinning in `sys_timer_usleep` while it waits for the renderer's label |
| `ppu LoopSimulation` | 29% | 9.5%: the same spin, in the game's wait for jobs |
| `spu Sound` | 29% | none: mixer, MP3 decoder, resampler, all lifted code |
| Five SPU job workers | 89% (18% each) | about 20%: the job kernel circling its table before a sleep, and wake-ups that find nothing |
| `graphics` | 21% | 3%: a pause loop before each sleep |
| `RSX recorder` | 4% | |

The game's own code is flat: no lifted function is over 3% of its thread.

### The fixes

| Fix | Where | What it does |
|---|---|---|
| The score bar is drawn once | `tools/ppu_hotfix.py`, `mask_followers`, function `0082444C` | EA's Flash player (Apt), drawing a mask, goes on drawing every later item of the clip into the mask while the item lies above the mask's range. CFBR's score bar has five masks with nothing in their range, so everything after them was drawn into the mask, drawn again to clear it, and a third time to show it. The loop is left out; the mask's own set and clear stay. `NCAA_MASK_LOOP=1`: as the game does |
| The render loop sleeps until the renderer is done | `label_wait` on `00F23B4C`, `ncaa_label_wait` in `game/frame_timer.c`, patch 0121 | The game writes a label command and polls the label word between sleeps of 50 and 250 us, which were timed by spinning. The thread now sleeps on the word and the renderer wakes it when it writes the label. `NCAA_LABEL_WAIT=0`: as before |
| Workers are woken for work only | `game/spu_idle.c` | The third watched word counts the table's entries that can be claimed, and stays above 0 while the entries left are ones these workers do not take. Every write and every job taken woke a worker that found nothing: 6,500 sleeps a second for 3,900 jobs. The value a worker found nothing with is not work, for as long as the word keeps it. Before a sleep a worker watches the pool's counter for 3 to 12 us in place of 4 to 32 laps over the table. `NCAA_SPU_WAKE=old`: as before |
| Pictures in between: a price that is not stale | patch 0119 | The cost of an extra picture was measured on extra pictures only. After one heavy moment none ran, the figure stood still, and the schedule went on saying "no room" for as long as the game made 60 a second. With none for half a second the game's own picture stands in. Also: a rise counts faster than a fall; no extra pictures under 25 a second; when the game is behind its rate, no more than the display shows, then none; with two processors or fewer, none (`RSX_FPS_FORCE=1`) |
| The overlay search | patch 0120 | A DMA GET of 512 bytes or more was compared with every registered code signature. A bit for each signature skips the search for data |
| The lock's long wait | patch 0120 | A waiter that gives up spinning after about a millisecond sleeps on the lock word and is woken, where it slept a blind millisecond |

### What they bought

| | Build of December 29 | With the fixes |
|---|--:|--:|
| Whole PC, plays: cores busy | 2.11 to 2.29 | 1.65 (two matches) |
| Whole PC, cutscenes: cores busy | 1.24 to 1.58 | 1.04 to 1.12 |
| Whole PC, plays: FPS, slowest 1%, slowest 0.1% | 60.0, 56.6, 54.0 | 60.0, 57.2, 56.6 |
| Draws in a play frame (the log's average over plays) | about 1,010 to 1,040 | about 770 to 870 |
| `ppu LoopRender`, of one core | 31% | 13% |
| Three slowed cores, plays: FPS | 55.9 to 59.6 | 59.9 (two matches) |
| Three slowed cores, plays: slowest 1% | 14.3 to 30.1 | 46.7 and 48.3 |
| Three slowed cores, plays: frames over 50 ms in about 40 s | 3 to 39 | 0 |
| Three slowed cores, plays: cores busy | 2.35 to 2.45 | 1.93 to 1.98 |
| 4K with every option, `RSX_FPS=max`, plays: pictures shown a second | 98 (90 the day before) | 118 |
| The same: play time with no picture in between | 25% (41% the day before) | 0% |
| The same: cores busy in plays | 2.20 | 1.82 |

- On three slowed cores each fix alone was tried off: with the old wake-up rule 55.7 FPS and 24 frames over 50 ms, without the label wait 46.7 FPS
  and 99 frames. Both are needed there.
- Screenshots of a match every 4.5 s (40 pictures) were looked at as a sheet: score bar, the banner above it and the coin toss menu are complete.
  On four recorded frames the draws that the mask fix removes were cut from a copy of the recording, and every picture was identical byte for byte.

### Two things that were tried and taken back

- **A lock that puts its waiters to sleep at once** (the toolkit's lock for shared memory lines). On the whole PC nothing changed; on three slowed
  cores plays fell from 59 to 48 FPS with 84 frames over 50 ms: a queue of sleepers behind a lock that is held for under a microsecond. The spin
  stays; only the wait after a millisecond changed.
- **A shorter spin for all short sleeps** (`PS3_USLEEP_SPIN_US=300`). 0.2 cores less, but cutscenes got a frame of 55 to 59 ms now and then
  (two matches of two). The label wait takes the largest part of that spin away without it; the default stays 3000.
- A first version of the wake-up rule read the idle value without the lock and could take a count that had just been raised for the idle one.
  On three slowed cores that left jobs waiting for a 5 ms sleep to end (65 to 75 times in 10 s). The value is now read under the lock.

### Not done, not checked

- Ten starts in a row and a full game with these fixes. The longest run so far is 330 s.
- The play-call screen, a replay and the pause menu with the mask fix: only a computer against computer match was looked at.
- Four slowed cores, two cores, a real PC of 2013, a card other than the RTX 4070.
- What is left in plays on the whole PC: sound 23% of a core (all work), the simulation loop's wait for jobs (about 10% spin), the SPU runtime
  under job programs (DMA copies, call returns, branch lookups: about 27%), the workers' own work.
- The baseline ladder of the same day (`build/bench/ladder.ps1`: every processor step and picture size, at the original rate and Uncapped,
  results as CSV) was stopped after four matches on the user's word; the runner is kept.

### The contributor's package of the same day, and the closing matches

What the package had and we lacked was ported the same afternoon (patches 0122 to 0125, [upstream.md](upstream.md#from-the-contributors-package-of-2026-12-30-patches-0122-to-0125)):
threads start in non-Java mode, a table of methods in the command reader, three more routines in native code, "texture off" commands that
repeat are left out, faster pixel program scans, long lists and quads in the mesh cache. On nine recordings the graphics thread's frame took
3.23 ms where it took 3.68 (12.3% less), pictures identical.

Closing matches of the build with everything (`build/bench/final4`) against the build of December 29 (`final`), nothing else running, one
match each unless noted:

| | Build of December 29 | Everything of December 30 |
|---|--:|--:|
| Whole PC, plays: FPS, slowest 1% | 60.0, 56.4 | 60.1, 56.8 |
| Whole PC, of one core: render loop | 34% | 15% |
| Whole PC: simulation loop | 27% | 20% |
| Whole PC: each of the five job workers | 16 to 17% | 12% |
| Whole PC: graphics thread | 18% | 13% |
| Whole PC: sound | 26% | 28% |
| Three slowed cores, plays: FPS, slowest 1%, frames over 50 ms | 59.5, 28.7, 5 | 59.9, 50.4, 0 (second match: 56.4, 7.9, 1) |
| Three slowed cores, plays: cores busy | 2.43 | 1.93 to 2.00 |
| 4K with every option, `RSX_FPS=max`, plays: shown a second | 98 | 112 to 114 (two matches) |
| The same: play time with no picture in between | 25% | 0% |

- **A stop of 2.5 s** came once in the second match on three slowed cores (one frame of 2,566 ms; nothing in the log). The build of December 29
  had the same kind of stop on slowed cores (2,431 ms on three, 2.5 to 3 s several times on two), so it is not new, and it is the worst thing left
  for small processors. `NCAA_STALL_MS=400` lists what every thread does during such a stop; no match with it has caught one yet.
- Screenshots of a match with the final build, every 4.5 s (40 pictures): main menu, team choice, coin toss, score bar with its banners all complete.
- Not run with the final build: ten starts in a row, a full game, four slowed cores, a person playing (play-call screen, replays, pause menu).

### The 2.5 s stop on few processors, found and fixed

The stop named above was a priority inversion in the toolkit's locks for store-conditionals, not a lack of processor time: a thread of
normal priority gave up its processor while it held a slot lock, and one of the title's raised threads then spun on that lock without giving
way, until Windows raised the starved threads after 2.4 to 3.1 s. Patch 0126
([upstream.md](upstream.md#the-store-conditionals-locks-in-one-order-and-a-slot-lock-that-gives-way-patch-0126)) takes the two locks in one
order and lets the slot lock's waiter sleep.

| | Before | With patch 0126 |
|---|--:|--:|
| Two slowed cores, a match: stops of 1.5 s and more | 5 | 0 (two matches) |
| Two slowed cores: worst gap between two frames | 2,788 ms | 547 and 629 ms |
| Two slowed cores: frames a second over the match | 17.6 | 25.5 and 21.8 |
| Three slowed cores: matches with a stop of over 2 s | 2 of 3 | 0 of 2 |
| Three slowed cores, plays: FPS, slowest 1%, worst frame | 56.4 to 59.9, 7.9 to 50.4, 2,566 ms | 59.9, 46.8, 77 ms |

Two slowed cores are still too few for this game (22 to 26 FPS, with gaps of 0.3 to 0.7 s about once a second, where SPU workers sit in poll
loops). Three now hold 60 in plays without stops in the matches played.

