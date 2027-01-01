# Optimization and graphics plan: 30-60+ FPS on old and new PCs

> **The order of work is in [roadmap.md](roadmap-2026-12-27.md) since December 24, 2026.** Much of P0 to P3 is built, and frame times below are
> from December 15. Current numbers: [performance baseline](../performance-baseline.md).

Plan, 2026-12-15. It sets the targets and the gates. Details of each item stay in
the [60 FPS](60fps-roadmap.md), [resolution](resolution-scaling-roadmap.md),
[modern graphics](modern-graphics-roadmap.md), [uncapped FPS](uncapped-fps-roadmap.md) and
[settings](graphics-settings-design.md) documents. Codes such as Q2 or R3 refer to them.

**Measured** means recorded on the test PC (Ryzen 9 9900X, RTX 4070). **Estimate** means worked out from that and
unproven. Two other PCs have run it since, see N10 in the roadmap.

## The short version

1. **The CPU is the problem, twice.** One graphics thread needs 41-56 ms per heavy frame, and the game keeps about 9 cores
   busy while doing it. Most of those cores are polling for work that is not there.
2. **Idle polling comes first.** A 4-core PC from 2013 cannot give the game 9 cores. Nor can a modern 6-core comfortably.
3. **Then the graphics thread:** less work per draw, then split over several threads.
4. **60 FPS is the game's own rate in plays, 30 in cutscenes** (corrected 2026-12-24, [details](60fps-roadmap.md)). No
   change to the game's timing is needed. The timing table still has to confirm that everything runs at the right speed.
5. **Graphics settings can be built alongside.** Most cost GPU time, and current GPUs have plenty. Faster CPU code and
   prettier pictures do not compete for the same resource.

## Targets

"High-end hardware for that time" is read as a top gaming PC of 2013, when the game came out.

| Tier | Example PC | Plays | Menus | Picture |
|---|---|--:|--:|---|
| **A. 2013 high end** | Core i7-4770K (4 cores, 8 threads), GTX 780 or R9 290, 8 GB | Stable 30 | 60 | 720p, *Original PS3* or *Performance* |
| **B. Modern mid-range** | Ryzen 5 5600 or Core i5-12400 (6 cores), RTX 3060 or RX 6600 | Stable 60 | 60 | 1080p, *High* |
| **C. Modern high end** | Ryzen 7/9 or Core i7/i9, RTX 4070 or better | Stable 60, then 120 with interpolated frames | 60+ | 1440p to 4K, *Ultra* |

60 in plays on tier A is a stretch goal, not a promise. *Stable* means the median at the target rate and the 1% low at 90%
of it, on the baseline route.

### What that asks of the code

Planning assumption: one core of tier A does about 1/2.3 of the work of the test PC's, tier B about 1/1.5. These are rough
figures from general benchmarks, to be replaced by runs on real machines (P0). With 15% kept in reserve:

| Goal | Longest stage allowed, on the test PC | Today | Faster by |
|---|--:|--:|--:|
| Tier C, 30 | 28 ms | 41-56 ms | 1.4-2x |
| Tier B, 30 | 19 ms | 41-56 ms | 2.2-3x |
| Tier C, 60 | 14 ms | 41-56 ms | 3-4x |
| Tier A, 30 | 12 ms | 41-56 ms | 3.3-4.5x |
| Tier B, 60 | 9 ms | 41-56 ms | 4.3-6x |
| Tier A, 60 | 6 ms | 41-56 ms | 7-9x |

Tier A at 30 is about as hard as tier C at 60. **No PC in this table gets there by tuning alone:** every goal below
tier B at 30 needs the threaded renderer (P4).

## Where the time goes now

### Total CPU (measured)

| | Cores busy |
|---|--:|
| Menus | 7.5 |
| Stadium | 9.0 |

| Busy thread | Load | What it does |
|---|--:|---|
| Graphics | ~95% | Real work |
| 5 SPU threads | ~94% each | Scan an empty job queue. About 30% of their samples are in one shared lock |
| 1 SPU thread | ~94% | Audio effects, plus the same lock |
| PPU thread A | ~94% | 19-26% in atomic stores, plus the game's own lock |
| PPU thread B | ~90% | A third to a half of its samples are very short sleeps |

So roughly 5 of the 9 cores do little or nothing. How much is recoverable is not known until it is tried.

### The graphics thread

Scenes of 2,500-3,000 draws, build 0054, median 48 ms per frame. The parts are medians and may overlap a little.

| Part | ms | Attack |
|---|--:|---|
| Converting vertices | 11 | Keep converted meshes between frames (M1) |
| Rest of the draw calls: program hashing, constants, state copies | 12 | Q2, smaller per-draw data |
| `render_frame`: descriptors, pipelines, recording | 15 | Q3, then record on other threads (A3) |
| Walking the command stream and the rest | 10 | Split from the rest (A2) |

### The GPU

- **Measured:** 7-9 ms per heavy frame at 720p, with the card at roughly 60% of its full clock.
- That is a lot for a 2006-class workload on an RTX 4070. A GTX 780 has about 1/7 of its raw compute, so tier A could
  **also** be limited by the GPU (estimate). The cause has to be found, not assumed.
- **First suspect:** all vertices sit in system memory and the GPU reads them over PCIe on every use. Each takes a
  256-byte slot although a draw uses 3.7 attributes on average. At about 0.7 million vertices per frame the slots
  span 185 MB, of which 43 MB is data that is used. PCIe on 2013 boards has half the speed of the test PC's or less.

### Memory, disk, system

| | Today | Tier A |
|---|---|---|
| RAM | 2.6 GB working set | Fine with 8 GB |
| VRAM | 0.37 GB | Fine with 3 GB, also at 1080p |
| Instruction set | SSE4.1 | Fine. AVX2 may only be an option chosen at start-up: Ivy Bridge and FX processors lack it |
| Graphics API | D3D12 feature level 11_0, shader model 5.0 | Supported on paper by GTX 600/700 and Radeon HD 7000/R9. Old drivers are **untested** |
| Windows | 10 or 11. The accurate timer needs 10 version 1803; older ones fall back to a coarser wait | Fine |
| Logging | Verbose and unbuffered by default. Writing it showed up as 5-11% of two busy threads in one profile | Must be quiet by default |

## The plan

```
P0 measure, protect --> P1 idle CPU --> P2 cheaper draws --> P3 vertex memory --> P4 threaded renderer --> P5 60 in plays --> P6 above 60
        |                                                                              [A: 30]               [B, C: 60]
        +--> G1 settings, window, filters --> G2 internal resolution --> G3 better image --> G4 depth effects --> G5 temporal
```

The P and G tracks run side by side. P decides who can play; G decides how it looks.

### P0. Measure on weak hardware, and protect what works

| Task | Why |
|---|---|
| Finish the long tests of the 30 FPS limit: ten boots, a full game | Everything after this builds on it |
| Replay benchmark: run the graphics thread on recorded command streams, without the game | Repeatable numbers in a minute, no game window, can run on borrowed PCs |
| Time each render pass on the GPU | Finds why 720p costs 7-9 ms |
| Limited runs: 8 threads on 4 cores, then 6 cores, processor clock capped | A stand-in for tiers A and B. It imitates core count, not an old processor's slower memory |
| One real PC per tier | The only proof. Needs volunteers or borrowed machines |

**Gate:** frame time, graphics-thread time, GPU time and busy cores known for all three tiers.

### P1. Stop burning idle cores

| Task | Detail | Risk |
|---|---|---|
| Quiet, buffered logging by default | `PS3_VERBOSE=0` and `PS3_STDIO_UNBUFFERED=0` in `run_game.bat`; a `--debug` switch restores today's | Low |
| Remove the shared lock | **Done 2026-12-25**: `run_game.bat` sets `SPU_MFC_LOOKUP_CACHE=1`. No FPS gain on 12 cores, which says nothing about 4 | Low to medium |
| Let empty SPU queues sleep (G1) | Recognise the empty scan of the job kernel; wait until the queue's memory is written, with a short time limit so a missed wake-up costs a millisecond instead of a hang | **High**: earlier hangs came from lost wake-ups |
| Guest locks (G2) | Spin briefly, then wait. Cheaper atomic path when nobody else holds the line | High |
| Thread priorities | Graphics and game threads above SPU workers; helper threads sized to the PC's cores | Medium |

**Gate:** at most 4 busy cores in the stadium on the test PC; no hang in ten boots and a full game; tier A stand-in no
longer limited by core count.

### P2. Make each draw cheaper

| Task | Detail | Attacks |
|---|---|---|
| Version numbers instead of hashes (Q2) | Hash a program once, when it changes. **Done 2026-12-26** (patches 0064 and 0079): programs are looked up by content, inline constants left out | 12 ms part |
| Upload only what changed | Each draw copies all 468 vertex constants, 7.5 KB, changed or not: 19 MB for 2,500 draws. Share one copy between draws with equal constants | 12 ms part, PCIe |
| Skip repeated descriptors, pipelines and state (Q3) | Reuse tables when textures did not change. **Done 2026-12-26** for descriptors and pipelines (patch 0079). State calls are still repeated | 15 ms part |
| Compile shaders and pipelines on another thread | Plus a pipeline library on disk, and a one-time warm-up on first start | Hitches |

**Gate:** longest frame stage below 28 ms in the replay benchmark with identical images. That is tier C at 30. If P2 alone
falls short, P3 has to close the gap.

### P3. Put vertices where the GPU wants them

| Task | Detail |
|---|---|
| Compact vertices | Store only the attributes a draw uses, in half floats or bytes where the game does. 256-byte slots become 16-64 bytes |
| Keep meshes in video memory (M1) | Stadium, helmets and bodies that did not change are not converted or sent again. Checksums first, page protection only if needed |
| Upload rings with fences (A1) | The processor no longer waits for the GPU before each batch. **Done 2026-12-26** (patch 0078): the next batch is built while the GPU draws the last one |

**Gate:** vertex conversion below 4 ms; no mismatch in the checking mode over three stadiums; GPU time per frame lower than
today.

### P4. Use the other cores for graphics

Split one thread into three: read commands, prepare draws, record them (A2). Then record passes in parallel (A3). The
thread that reads commands must stay in the order the game expects, because the game waits on its results.

This is the largest and riskiest item, and the one tier A depends on. P2 and P3 come first because they shrink what has
to be moved. Profile-guided builds of the runtime (G3) come right after it, so the profile matches the final code.

**Gate:** longest stage at most 12 ms on the test PC, which is **tier A at 30**; identical images; three full games. Then
9 ms for tier B at 60.

### P5. 60 FPS in plays

*2026-12-24: reached on the test PC without a switch or a change to the game. Only step 3 is left.*

1. Find the simulation's step (U2): does it use measured time or a fixed 1/30 s?
2. Test an interval of 1 behind a switch (T4).
3. Run the [timing table](60fps-roadmap.md#does-more-fps-change-the-game): run speed, kick hang time, throw distance, animation length, AI timing.

| Outcome | Then |
|---|---|
| Everything matches | *60 FPS* becomes a supported option, off by default at first |
| Something changes speed | Leave the game at 30 and draw the frames in between ourselves (U3, U4). Smooth, with up to 33 ms more delay |

The game's own threads must also deliver twice the frames. Nobody has measured whether they can, not even on the test PC.

**Gate:** tier B and C at 60 with the timing table passed.

### P6. Above 60

Limiter, VRR and VSync modes (U1) first; they help at every rate and can be built any time. Interpolated frames for
120 after P5 (U3, U4). Uncapped simulation is not planned.

## Graphics track

| Stage | Contents | Needs | Cost |
|---|---|---|---|
| **G1. Foundation** | Settings file; window, borderless, any output size; VSync, limiter; 16x anisotropic filtering; FXAA; sharpening; brightness, contrast, saturation | Nothing | Small, GPU only |
| **G2. Resolution** | Internal 75%, 100%, 150%, 200%, 300%; supersampling; spatial upscaling | G1, surface classes (R2) | GPU, grows with pixels |
| **G3. Better image** | SMAA; shadow maps 2x and 4x; bloom and blur at higher resolution; replacement textures supplied by the user; in-game menu | G2, pass map (B3) | GPU |
| **G4. Depth effects** | Ambient occlusion, softer shadows, HDR, HUD kept separate from effects | Interface split (B4), linear depth (B5) | GPU |
| **G5. Temporal** | Motion vectors, TAA, then DLSS, FSR and XeSS | Camera and object matching (B6, B7) | Research |

Not planned: ray tracing, hardware MSAA, vendor frame generation. The reasons are in the
[modern graphics roadmap](modern-graphics-roadmap.md).

**Best value first:** anisotropic filtering, since the field is always seen at a flat angle, then internal resolution.

### Presets

| | Performance | Original PS3 | Medium | High | Ultra |
|---|---|---|---|---|---|
| For | Tier A if its GPU is the limit | Reference; tier A | Between A and B | Tier B | Tier C |
| Internal resolution | 75% (960x540), upscaled | 720p | 1080p | 1440p | 4K |
| Anti-aliasing | FXAA | None, as the game | SMAA | SMAA | SMAA |
| Anisotropic filtering | 2x | Game's | 8x | 16x | 16x |
| Shadow maps | 1x | 1x | 2x | 2x | 4x |
| Ambient occlusion | Off | Off | Off | SSAO | GTAO |

*High* renders at 1440p and scales down to a 1080p screen, which is cleaner than native 1080p. If tier B cannot hold 60
with that, *High* becomes 1080p internal. The first start should pick a preset from a short GPU test, never from the
card's name. A preset never changes frame rate rules, field of view or anything else in the game.

Lowering quality will **not** help a PC limited by its processor, which today is every PC. *Performance* only becomes
useful after P4.

## Order of work

| # | Do | Why now |
|--:|---|---|
| 1 | P0: replay benchmark, limited-core runs, long tests | No claim about other hardware is possible without it |
| 2 | P1: quiet logging, lock cache, then sleeping queues | Largest obstacle for tiers A and B |
| 3 | G1: settings file, window modes, anisotropic filtering | Visible result, independent of everything else |
| 4 | P2 | Quick wins on the graphics thread |
| 5 | P3 | Helps processor, PCIe and GPU together |
| 6 | G2 | The GPU has room for it on tiers B and C |
| 7 | P4 | Unlocks A at 30 and B at 60 |
| 8 | P5, G3 | 60 FPS decision; better image |
| 9 | G4, P6, G5 | Enhancements on a fast base |

## Rules for every step

- Same capture before and after: identical image with the *Original PS3* preset.
- Three runs before and after, same route or same replay. No claim from one run.
- Every change has a switch back to the old path for one release.
- Anything touching guest threads: ten boots and a full game.
- No minimum specification is published until a real PC of that tier has passed.

## What could make this fail

| Risk | What we would do |
|---|---|
| The game's own threads are too slow on tier A | Optimise the generated code for its hot functions; if that is not enough, tier A stays below 30 in the heaviest shots, and the specification says so |
| Sleeping SPU queues cause hangs | Keep polling with a pause and a lower priority: uses more power, still frees the graphics thread |
| Old drivers refuse or break our shaders | Find it early in P0. If a card family fails, name it as unsupported |
| Physics depend on 30 FPS | Interpolated frames instead of a faster game (P5) |
| The threaded renderer brings back fixed image bugs | Deterministic mode that runs both paths and compares |
