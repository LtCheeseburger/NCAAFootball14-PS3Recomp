# Where the CPU time goes, and idle threads

CPU phase, started 2026-12-20. Test PC: Ryzen 9 9900X (12 cores). Related: [optimization plan](history/optimization-plan.md),
[profile atlas](profile-atlas.md), [frame pacing](frame-pacing.md).

## Result so far

Same scripted route, stadium, two 10-second samples in each run. One run per build.

| | Before (`cpu59a`) | Idle workers sleep (`idle60a`) |
|---|--:|--:|
| Cores busy | 9.0, 9.0 | 5.5, 5.5 |
| Each of the five job workers | 0.97-1.0 core | 0.36-0.40 core |
| Stadium frames per second | 29.3 | 29.1 |
| Frames of 2,500-3,500 draws, median | 51.8 ms | 50.3 ms |
| The same, slowest 5% | 62.3 ms | 57.2 ms |
| Frames of 1,200-1,600 draws, slowest 5% | 42.6 ms | 48.5 ms |

The frame rate did not change beyond what differs between two runs. On a 12-core PC spare cores were already free.
The gain is meant for PCs with 4 to 8 cores, which has **not** been tested.

## What the workers were doing

EA's SPU job kernel is the image `job_util_job_memcpy`. Five host threads run it. One lap of its main loop:

| LS address | Step |
|---|---|
| 3F01C | Copy the stop word from main memory. Set: leave through 3F130 |
| 3F02C | Copy the "jobs changed" word. Set: scan the job table (3F8F0 to 3F958) |
| 3F048 | Copy the heads of the two queues. Not empty: try to take an entry (3F9D0) |
| 3F088 | A job was found: run it, then look again |
| 3F120 | Nothing found: back to 3F01C at once, unless another SPU program wants this SPU (r90) |

There is no wait anywhere in that loop. A console SPU has nothing else to do. On a PC it is a core at full load per worker, and
each lap also takes shared locks.

## The change

`game/spu_idle.c`, hooked into the lifted kernel by `tools/spu_hotfix.py` at 3F120, 3F088 and 3F130.

- One idle worker is the **lookout**. It keeps polling, with a short pause per lap, so new jobs are seen at once.
- The other idle workers **sleep** after 32 empty laps.
- Whoever takes a job while nobody is on lookout wakes one sleeper, which looks for the next job.
- A sleep ends after about 2 ms in any case. Nothing depends on a wake-up arriving.
- Each job queue has its own lookout (since 2026-12-25). The sound runs the same kernel on a sixth thread, with a queue of its
  own. All six used to share one lookout, so while the sound's thread had the post nobody watched the game's queue, and a job
  waited for a sleep to end. The build of players' heads at a cut starts dozens of small jobs and waits for each: up to 0.2 s.
- A worker that is alone on its queue, which is the sound's, polls for 0.2 ms after a job and then looks every half millisecond.
  As a permanent lookout it took a whole core for a job every 5.3 ms.

`NCAA_SPU_IDLE=0` restores the polling. `NCAA_SPU_IDLE_LOG=1` prints counts every 10 seconds. In the stadium: about 30,000 jobs and
21,000 sleeps per 10 s, half of which ended by the time limit.

**Stress test**, `tools/test_spu_idle.c`, 4,000 jobs in bursts, two runs each. Every job ran exactly once.

| | Polling | Sleeping |
|---|--:|--:|
| Cores busy, of 5 | 4.9-5.0 | 1.0-1.1 |
| Job start delay, median | 0.4 us | 13-15 us |
| Job start delay, slowest 1% | 28 us | 53-55 us |

With a sixth thread on a queue of its own, as in the game: slowest 1% 1,750-2,000 us with the shared lookout, 51-57 us
with one each. The sixth thread takes about 0.1 core and starts at most 1.1 ms late.

## What is still busy

| Thread | Load | What it does |
|---|--:|---|
| Graphics | 1.0 | Real work, and the limit in heavy scenes |
| Two PPU threads | About 1.0 each | Short sleeps. One is the render thread, below. One polls through 005C5D90 |
| One more thread | 0.6, was about 1.0 | Not identified yet |
| Five job workers | 0.36-0.40 each | Jobs, the lookout, and waking up |

## Short sleeps: 3 ms, then for real

`sys_timer_usleep` keeps the core busy for any sleep under 1 ms, because Windows timers round up to about 0.5 ms. A guest
loop that polls with 50 us sleeps therefore holds a whole core.

`PS3_USLEEP_SPIN_US=200` (patch 0060): short waits stay exact. Once a thread has been in back-to-back short sleeps for 200 us, it
sleeps for real and looks again about every 0.5 ms. The price is noticing the end of a long wait up to that much later.
`run_game.bat` sets 3000 since 2026-12-25; 0 keeps every wait exact.

| Computer against computer, 440 s each, three runs of each, 2026-12-25 | Never | After 3 ms |
|---|--:|--:|
| Slowest 1% of all frames after the opening | 22.0, 23.4, 25.7 FPS | 25.2, 26.3, 26.9 FPS |
| Frames over 50 ms | 31, 23, 9 | 13, 8, 5 |
| Cores busy in the stadium (two runs with the final sound worker) | 5.1, 5.0 | 4.8, 4.8 |
| Cores busy in the menus (the same two) | 3.3, 3.3 | 2.8, 2.7 |

The older measurement below used 200 us, which gives back more of the core. It was made before the renderer and job fixes.
Test: `runtime/syscalls/tests/test_usleep_long_poll.c`.

Who sleeps, from `PS3_POLLTOP=30` in the stadium, switch off, calls in 30 s. The address is the link register, which can belong to an earlier call.

| Thread | Calls | Length of each | Link register |
|--:|--:|--:|---|
| 21, `FGGameRender` | 456,913 | 30 us | 00ED7124 |
| 21, `FGGameRender` | 66,804 | 50 us | 00558FB8 |
| 21, `FGGameRender` | 19,547 | About 245 us | 00F23D0C |
| 14 | 21,125 | 1,000 us | 00A4E02C |
| 19 | 21,125 | 1,000 us | 0040AF14 |
| 1, main | 5,571 | 5,000 us | 004162BC |

So nearly all the spinning was the render thread waiting.

| Stadium | Off: `idle60a`, `sleep61off` | On: `sleep61on2`, `sleep61on3` | On, other matchup: `sleep61on` |
|---|--:|--:|--:|
| Cores busy | 5.5, 5.6 | 4.7, 4.6 | 4.6 |
| Average FPS | 29.1, 25.2 | 28.8, 30.1 | 21.8 |
| 700-1,200 draws, slowest 5% | 34.9, 34.2 ms | 34.2, 33.7 ms | 35.5 ms |
| 1,200-1,600 draws, slowest 5% | 48.5, 56.1 ms | 46.2, 35.8 ms | 54.3 ms |
| 2,500-3,500 draws, median | 50.3, 53.5 ms | 52.2, 47.4 ms | 51.9 ms |
| 2,500-3,500 draws, slowest 5% | 57.2, 62.4 ms | 62.6, 54.9 ms | 61.7 ms |

About 0.9 core less, and no slowdown larger than the spread between runs. Average FPS depends on which scenes a run shows, so compare the rows by draw count.
No run froze or gave up on a graphics wait.

**Test route warning.** In `sleep61on` the button press at flip 3,000 was accepted by a menu that ignored it in every other run. It
started another game (Alabama and Florida uniforms) at flip 3,906 instead of about 10,680. The scripted press sits on a timing
edge. Check `anchor_flip` before comparing runs.

**Fixed 2026-12-20.** The main menu is up from about flip 1,780, so the START presses at 3,000, 3,600 and 4,200 had no use. They are
gone from `measure_exhibition.ps1` and `tools/rpcs3ref/scenes.json`. The changed `scenes.json` routes have not been run.
`-MenuShift 2700` skips the idle wait in the menu, `-StadiumFlips` stops a run early and `-Threads` limits the processors.
All 13 runs on the short route that day reached the stadium between flips 7,950 and 7,983.

**A second timing edge, fixed 2026-12-21.** The last scripted X press (flip 7,500 on the short route) comes while the game loads. All 13 runs
took it on December 20. On December 21 twelve runs in a row ignored it; the cause of the change is unknown. The first six waited at
"Press X to continue" until they were closed and are **invalid**: `cores60_t12_b`, `t8sleep_a`, `all_b`, `t8_b`, `t12_c`, `t8sleep_b`.
The harness now presses X again through `PAD_FILE` if the log shows no stadium by flip 8,300 (11,000 on the long route), and records `continue_retries`. All six repeats
needed one retry and reached the stadium between flips 8,920 and 8,991.

## Full build and fewer cores (2026-12-20 and 21)

Build `build/game-0060`: made from scratch by `build_game.bat` with patches 0001-0060, 45 minutes with 4 jobs. First 4,000 stadium flips
of each run. Each cell gives the runs in the order of the header; times are median / slowest 5% in ms.

| | 12 cores: `all_a`, `all_c` | 6 cores: `t12_d`, `t12_e` | 4 cores: `t8_a`, `t8_c` | 4 cores, sleep switch: `t8sleep_c`, `t8sleep_d` |
|---|--:|--:|--:|--:|
| Cores busy | 5.5, 5.4 | 5.2, 5.2 | 5.2, 5.2 | 4.7, 4.7 |
| Average FPS | 29.0, 29.4 | 29.2, 28.9 | 26.9, 27.7 | 28.0, 27.8 |
| 700-1,200 draws | 33.2 / 40.0, 33.5 / 34.3 | 33.4 / 38.2, 33.4 / 38.2 | 34.4 / 40.8, 34.6 / 40.6 | 33.9 / 39.8, 34.1 / 40.2 |
| 1,200-1,600 draws | 33.6 / 51.7, 37.0 / 47.9 | 36.8 / 44.3, 42.7 / 49.6 | 40.7 / 66.8, 43.9 / 63.6 | 46.4 / 64.8, 46.5 / 59.3 |

Heaviest scenes, 2,500-3,500 draws: only the runs of December 20 showed enough of them, one per setup. Median 51 ms on 12 cores,
60 ms on 6 (`t12_a`, cut short) and 65 ms on 4.

- Light scenes run at or near 30 FPS on 4 cores. Heavier ones slow down as cores are taken away.
- The sleep switch saves about 0.5 core on 4 cores. The average FPS is the same, but the median at 1,200-1,600 draws was higher in both runs
  (46 ms against 41-44). That is too little data to call a slowdown, and enough to leave the switch off by default.
- No run froze, abandoned a park or gave up a graphics wait.
- The limit is a processor affinity on the 9900X. Its cores are much faster than an i7-4770K's and it keeps its large cache, so this shows
  the effect of the core count only. It is not a result for an old PC.
- The opponent differs between runs, always at Alabama. Uniforms, crowd and shots differ with it. Do not trust a difference of a few percent.

## Four slow cores (2026-12-28)

Two more threads were polling, and on four cores they took what the others needed.

- **Graphics.** Between two passes over the command ring it looked for work without a pause: a whole core at a high priority. It now looks for 50 us
  (10 us with 8 logical processors or fewer) and then sleeps until the game writes a command or the label it waits for, or the display refreshes.
  2 ms at most. `NCAA_DRAIN_REST=<us>`, 0 polls as before.
- **LoopSimulation.** It asked "is the next round due?" over and over. It now sleeps until 1 ms before that. `NCAA_LOOP_REST=0` turns it off.

Test: four cores of the 9900X, each slowed by a second program on its other half (`hog.exe`). The same exhibition, 720p, runs of 200 s.

| | Before (`c4_base1`) | Now, four runs |
|---|--:|--:|
| Cutscenes, FPS | 17.1 | 30.2 to 30.5 |
| Cutscenes, slowest 1% | 0.5 | 15 to 19 |
| Longest stop | 2.9 s | 0.09 to 0.12 s |
| Plays, FPS | 33, from only 44 frames | 48.5 to 51 |
| Plays, slowest 1% | 10 | 17.5 to 22 |
| Cores busy, of 4 | 3.9 | 3.2 to 3.45 |
| Graphics thread | 96% of a core | 41 to 45% |

- The runs with today's changes are up to 4 FPS apart, so smaller differences mean nothing.
- `PS3_USLEEP_SPIN_US=200` instead of 3000 (the section on short sleeps) and `RSX_JOBS=1` made no difference beyond that. The defaults stay.
- What is left in plays is real work: LoopRender and LoopSimulation at 60% of a core each, graphics 45 to 55%, five job workers at 20 to 25% each and
  the sound at 35%.
- With `RSX_FPS=60` the display still gets a new picture at every refresh: the renderer fills the gaps ([in-between pictures](in-between-pictures.md)).
- An i5-4690K or i7-4770K is slower per core than this stand-in. Nobody has run the game on one yet.

## Still to do before this counts as finished

- One more run of the old polling build on its own; the worker fix now has two runs without the sleep switch and three with it.
- A full game. The ten boots passed, see [frame pacing](frame-pacing.md).
- The heaviest scenes again on 6 and 4 cores, ideally as a replay of the same frames.
- A run on a real 4-core or 6-core PC.
