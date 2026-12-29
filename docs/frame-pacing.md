# Frame pacing and graphics waits

How the game decides when a frame is shown, what our runtime got wrong, and how each point was checked.
Phase work from 2026-12-18 to 2026-12-20. Related: [performance baseline](performance-baseline.md),
[renderer handoff](renderer-handoff.md), [upstream notes](upstream.md).

## Three clocks hold a frame back

| Clock | Where | Menus | Gameplay |
|---|---|---|---|
| The game's loop limiters | `RateLimiter.SetRate` (005C5268) | 65 for rendering, 60 for two other loops | 32.5 and 30 by the code; not read live |
| The GPU label wait | The vblank handler 00F3361C counts a label down | Not used | Two vblanks: 30 FPS |
| The display | A VSYNC flip waits for the refresh | 59.94 Hz | Never the limit at 30 |

### The loop limiters

Each limiter object holds a rate at `+34` and its period in nanoseconds at `+40`, worked out as `1e9 / rate + 1`.
Three global pointers lead to them:

| Pointer | Set for 60 | Set for 30 | Used by |
|---|--:|--:|---|
| 01C851C0 | 65.0 | 32.5 | Render states (`FSGameRenderFE`, `FSGameRenderIG`, ...) |
| 01C82AA4 | 60.0 | 30.0 | Simulation states (`FSGameSimulationFE`, ...) |
| 01C82AB0 | 60.0 | 30.0 | Not identified |

001FADD8 switches all three to the 30 set and back. The menu values were also read from the running game's memory:
65.0 (15.385 ms), 60.0 and 60.0 (16.667 ms). The render limit is 8% above the target, presumably so that the display, not
this timer, sets the pace.

## Finding 1: menus ran at 65 FPS

The game asks for VSYNC flips (`cellGcmSetFlipMode(2)`). The console's graphics chip stops at such a flip until the
previous frame has been shown. Our runtime executed flips at once, so the only limit left was the game's own 65.
The simulation loop stayed at 60, so this did not speed the menus' logic up.

**Fix:** `GCM_FLIP_VSYNC=1` (patch 0058, on in `run_game.bat`).

| Main menu, flips 3,000 to 5,000 | Before (`park57a`) | After (`ring59a`) |
|---|--:|--:|
| Frames per second | 64.67 | 59.73 |
| Median frame | 15.47 ms | 16.66 ms |
| Slowest 5% | 17.2 ms | 17.6 ms |

After the fix about 98% of frames arrive exactly one vblank after the last.

## Finding 2: the freeze came from rewinding the ring

**What happens.** The game writes graphics commands into several segments of one ring and moves its context
(`begin`, `end`, `current`) from one to the next. The runtime has a rescue for other games whose buffer-full callback
does nothing: when `current` is past `end`, it rewinds the ring. It reads the three values from another thread, so it can
see the old `end` beside the new `current`. That looks like an overrun. It then rewinds `put` and the read position, and
commands are lost. The reader ends on a *park* (a jump to itself that the game normally patches) which nobody will patch.

**Evidence**

- All five logs that contain "recycled the title's own ring" show an abandoned park right after it.
- `test_gcm_title_recycle.c` builds the half-switched context, and the default code rewinds it.
- A longer `GCM_PARK_GRACE_MS` cannot help: the park is stale, not late.

| Run | Wait limit | Rewind | Result |
|---|--:|---|---|
| `pacing57` | 1,000 ms | Happened 8+ times | Froze at flip 8,224 |
| `flip58a` | 1,000 ms | Happened once | Froze at flip 3,268, in the menus |
| `park57a` | 5,000 ms | Allowed, did not happen | Played until its window was closed, flip 13,143 |
| `ring59a` | 1,000 ms | Switched off | Played the full 330 s, flip 14,906, no wait over 50 ms |

**Fix:** `GCM_TITLE_RECYCLE=0` (patch 0059, on in `run_game.bat`).

**Limits.** The race is random: `park57a` never hit it. One clean run with the fix does not prove the freezes are gone.
Six logs from older builds have abandoned parks with no rewind, so another cause existed then. Still to do: a full
game. The longest wait the game itself ended was 171 ms (`park57a`, stadium load), so the 1,000 ms limit has room.

**Ten boots, 2026-12-20** (`boot60_01` to `boot60_10`, full build of patches 0001-0060). All ten reached the stadium and ran on for 900
to 1,660 flips until the test closed them. No freeze, no abandoned park, no resync and no wait given up. The longest park was 157 ms.
Each boot covers about 9,000 flips, past the points where `flip58a` (3,268) and `pacing57` (8,224) froze. Three longer runs, to flip
12,724 at most, were clean too. Six more on December 21 were clean too, to flip 13,573 at most. None of these is a full game.

## Gameplay in the same run

The first 4,068 stadium frames averaged 29.8 FPS (mean 1,125 draws), but the slowest 5% took 48.5 ms or more. The
112 heavier frames after that averaged 24.0 FPS at 1,838 draws. Pacing is right when the work fits in 33.4 ms. Heavy scenes do not fit yet; that is the work of
the next phases.

## Finding 3: one test run was invalid

`measure_exhibition.ps1` clears settings by setting them to null. On .NET 9 and later that leaves an *empty* variable.
An empty `RSX_CAP_ANCHOR_FLIP` reads as flip 0, so button presses meant for the stadium fired during boot. Run
`pacing58` is therefore invalid. Its apparent proof that a longer wait limit cures the freeze does not count.
The script now removes the variables and the report flags such runs.

## Finding 4: people moved unevenly at a steady 60 FPS (2026-12-28)

The pictures were 16.7 ms apart, but what they showed was not. LoopRender moves the camera and every player by the time since its last round, and it
starts a round when it can: 12, 21, 17, 12 ms. So a player who runs at a steady speed went a little too far in one picture and not far enough in the next.

`game/frame_timer.c` rounds each step of that thread to whole ticks of the display (59.94 a second). What rounding adds or leaves out goes to the next
steps, and 5% of the rest is let through at once, so that a slow drift is followed.

| Step between two pictures in plays | Shortest | Longest |
|---|--:|--:|
| Measured by the game | 12 ms | 21 ms |
| Even steps | 16.6 ms | 16.9 ms |

- No time is lost or gained: over 100,000 steps of a test the sum stays within one tick. The simulation, whose steps are fixed at 33.3 ms, is not touched.
- `tools/test_frame_timer.c` checks this for plays, cutscenes, a slow PC and a display that runs 0.1% slower.
- `NCAA_EVEN_STEPS=0` goes back to the measured steps.

The game has three such timers (`func_005C5EC8` asks one whether its next round is due, `func_005C5B70` sets the step). `tools/ppu_hotfix.py` puts the
change into the generated code on every build.

## Settings

| Variable | `run_game.bat` | Meaning |
|---|---|---|
| `GCM_FLIP_VSYNC` | 1 | Hold VSYNC flips to the vblank |
| `GCM_TITLE_RECYCLE` | 0 | Let the runtime rewind the title's ring |
| `GCM_SEMA_ACQUIRE`, `_MS` | 1, 250 | Honour the GPU label wait, for 250 ms at most |
| `GCM_PARK_GRACE_MS` | 1000 | How long a park may stand before it is abandoned |
| `GCM_PARK_LOG` | off | Print parks longer than this many ms |
| `NCAA_EVEN_STEPS` | on | Whole display ticks for the drawing thread's steps |
| `NCAA_LOOP_REST` | on | LoopSimulation sleeps until its next round is due |

## Checks

`libs/video/tests`: `test_gcm_flip_vsync.c` and `test_gcm_title_recycle.c` (new, each in both modes) and ten existing
FIFO tests pass. A clean checkout plus the patch series reproduces the tested source.
`test_gcm_user_command.c` fails and `test_gcm_legacy_state_filter.c` does not compile on Windows; both did so before
these patches.
