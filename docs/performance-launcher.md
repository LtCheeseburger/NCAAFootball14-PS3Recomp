# Performance and Rust launcher rollout

The launcher is now the setup program of the release: see [setup-program.md](setup-program.md). The section below is about building it.

## Running this prototype

Build from the repository root with Windows x64 Rust MSVC and Visual Studio build tools.

```
cargo build --locked --manifest-path launcher/Cargo.toml --target-dir build/launcher
build\launcher\debug\ncaa14-launcher.exe
```

Keep the launcher under the project directory. It looks for `game.dll` beside `tools`, as in a release package; without one it offers SET UP. Paths are kept in run/launcher.txt, the output of the last start in run/last-start.log. Closing the launcher leaves the game running and stops a setup.

## Measuring progress

Patch 0055 specializes vertex loads by format and width. The SSE4.1 code still reads only the requested bytes. On the development machine the eight-attribute skinned mesh test moved from 14.2 to 12.7 ns per vertex (median of five runs each, clang -O2 -msse4.1). The randomized test matched 21,767,104 attributes with no writes to unselected slots. This only measures vertex conversion.

Use the same stadium, teams, camera, plays and warm shader cache for three alternating runs of each build. Mark menu, intro, pre-snap, live plays, replays and play selection separately. Keep cold starts separate. Run without other builds or captures. Compare against the [baseline](performance-baseline.md).

```
python tools/frame_stats.py build/launcher-frames.csv --draw-bands --json build/report.json
```

Add --marks build/marks.csv --group for timestamped scenarios. Draw bands describe load and cannot identify gameplay. hit30_pct and hit60_pct count intervals at or below 33.333… and 16.666… ms. Small pacing jitter can cause strict misses. Inspect p95, p99, 1% low and hold_ms together. GPU, draw and vertex measurements overlap.

## Release gates

| Test PC | Proposed first target | Next target |
|---|---|---|
| 2013 class, i7-4770K with GTX 780 or R9 290 | Verify D3D12 device creation, shader support and memory use first | 720p Performance at 30 |
| Modern integrated GPU or entry discrete GPU | 720p Original at 30 | 1080p at 30 |
| Ryzen 5 5600 with RX 6600 or RTX 3060 | 1080p at 30 | 1080p at 60 |
| Modern high end | 1440p at 60 | 4K or higher refresh |

These are test targets. Record driver, CPU, GPU, memory and unsupported device errors. Require a complete game with correct clocks, physics, audio and input. Proposed steady-play thresholds are at least 99% of target average and p95 within 5% of budget. Report stutters separately.

1. On four and six cores, measure idle SPU scans and lock contention. Test bounded waits with a queue recheck, timeout and polling fallback. Reject missed wakeups or slower play clocks.
2. On the render thread, profile repeated vertex conversion and draw submission. Test per-draw reuse for repeated indices, invalidated at draw boundaries. Compare output against scalar fetch and validate stadium, uniforms and HUD before enabling. Preserve RSX ordering across surface writes.
3. Keep original semaphore pacing. After stable 30, use the [timing tests](60fps-roadmap.md) to compare play clock, routes, tackles, replay duration and controller response. Expose 60 only after parity. Label interpolated frames separately above 60 and measure latency.

## Graphics and launcher milestones

- **First run** — Add folder pickers, v1.02 verification, adapter diagnostics and a safe launch option. Keep the Rust eframe shell offline. The backdrop and the logo are bundled at compile time. Keep labels and focus indicators native, add keyboard and gamepad navigation, test 100–200% DPI and high contrast.
- **Display** — Have the runtime report supported settings and limits. Store a versioned per-user profile. Start with monitor, window mode, VSync, output resolution and aspect-preserving scaling. Revert unconfirmed display changes after 15 seconds. Keep native 720p render targets and HUD placement as the reference.
- **Quality** — Implement [internal scaling](resolution-scaling-roadmap.md) separately from output size. Test render-to-texture reads and UI alignment at each scale. Then add anisotropic filtering, FXAA, optional sharpening and GPU-bound dynamic resolution. Gate shadows, crowd detail and lighting on verified pass identification. Follow the [preset table](optimization-plan.md) for Performance, Original PS3, Medium, High and Ultra.
- **Profiles** — Enable only implemented controls, show restart requirements and measured CPU/GPU costs, and restore last-known-good settings after a failed launch. Keep developer switches off the main screen. Add a benchmark page with frame-time plots, hardware details and local report export.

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
