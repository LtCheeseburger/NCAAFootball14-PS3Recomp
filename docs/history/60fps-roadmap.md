# Roadmap to stable 60 FPS at 1280x720

> The order of work and the targets for older and newer PCs are in [optimization-plan.md](optimization-plan.md).
> Where the two differ, that plan wins. This page holds the detail of each item.

Plan, 2026-12-15. Every figure comes from [performance-baseline.md](../performance-baseline.md) and describes the
game before any item was built. Built since: **Q1**, **T1-T3** and the GPU half of **M0**, see [Progress](#progress). "Ceiling" is the frame rate if a cost dropped to *zero* and nothing else became the limit.
It says what an item can be worth at most. It is not a forecast.

**Correction, 2026-12-24.** The game asks for 60 FPS in plays by itself, and for 30 in cutscenes. In a
30 FPS scene it sets a word (its address is at `0x01CB0C08`) to 2 with every frame, its vblank handler counts it down, and
the graphics chip waits for 0. In plays the word stays 0. (An earlier version of this note named `0x01D08880`. That one
also changes inside plays, so it is not the switch.) With patches 0001-0067 plays run at 59.9-60.0 FPS on the
test PC in the full-size stadium, and the game clock and play clock keep real time. The older measurements below saw 30
because rendering was too slow at 15-19 FPS, or because they were taken in cutscenes. T4 needs no change to the game.
Still open: the slow frames, and the timing table for movement, kicks and animation.

## Where we stood before patches 0052-0067

| | Then | Needed |
|---|--:|--:|
| Live play, median | 54.8 ms | 16.67 ms (3.3x) |
| Stadium-wide camera, median | 73.6 ms | 16.67 ms (4.4x) |
| Graphics thread per stadium frame | 64.5 ms (counters on) | under 14 ms, to leave a margin |

Three conclusions follow:

1. **No single fix is enough.** Free vertex expansion would still leave about 40 ms: 25 FPS.
2. **The graphics thread has to be split.** Even with vertex expansion, descriptor and pipeline preparation and
   the two hash hot spots all at zero, roughly 24 ms remains on one thread.
3. **The game itself asks for 30 FPS.** Wrong for plays, see the correction above.

## Progress

| Item | State | Result |
|---|---|---|
| M0 Measurement | GPU half done (patch 0053) | Live plays use about 10 ms of GPU time per frame, with the card at part of its full clock. Guest thread time is still unmeasured, and so is the cost of the log |
| Q1 Vertex conversion | Done (patch 0052) | Indexed conversion 25-27 ms to 11-12 ms per frame. Same scene, switched back and forth: 18.2 to 24.8 FPS at the line of scrimmage, 13.6 to 18.2 in the pause menu |
| Q2 Program lookup | Done (patch 0064) | A recorded frame of 2,510 draws: 73 to 61 ms, same picture |
| M1 Vertex cache | Done (patch 0065) | The same frame: 61 to 30 ms, same picture. In the game the draw stage went from 15-17 ms to 1-2 ms per frame, and a frame is no longer split in the middle |
| T1-T3 Frame timing | Built (patch 0054, `game/main.cpp`, `run_game.bat`). Long tests still open | Vblank 59.9400 Hz over 90 s. Light stadium scenes sit at 33.4 ms per frame. No wait expired in an 11-minute run. [Figures](../performance-baseline.md#after-patch-0054-the-games-30-fps-limit) |

**The slow frames were mostly not slow work.** With Q2 and M1 in, the graphics thread idles 20-25 ms of a 33 ms frame,
yet every 150 frames or so one still took 67 ms. The game's flip had found no room at the end of a command-ring segment
and fired early, so two frames were drawn as one (patch 0066). The first 3,000 stadium frames, same route and PC:

| Build | Average FPS | Slowest 1% | Frames over 38 ms |
|---|---:|---:|---:|
| Patches 0001-0063 | 29.64 | 12.9 | 52 |
| + 0064, 0065 | 29.80 | 13.8 | 34 |
| + 0066 | 29.94 | 23.2 | 9 |

These three runs are comparable with each other but not with the figures of 18-20 December. The disc folder's
`qkl_fe2ig.ast` was changed on 20 December at 23:37 and now shows a small high-school stadium: at most 1,600-2,900 draws
per frame, against 5,400-5,700 in the longer runs before. The full-size stadium still has to be measured with these patches.

What is left is first use: scene changes that load textures and create pipelines, and one 155 ms wait for the game's own
threads.

## Order of work and dependencies

```
M0 measure: GPU timestamps, guest thread work
 |
 +--> Q1 batched vertex conversion --+
 +--> Q2 program lookup caching      +--> M1 vertex cache --> M2 GPU vertex fetch (only if M1 falls short)
 +--> Q3 descriptor reuse -----------+
 |                                                  |
 +--> T1 accurate vblank -> T2 counted ticks -> T3 honour the frame wait --> [STABLE 30]
 |                                                                             |
 +--> A1 per-frame upload memory --> A2 split walker / recorder --> A3 parallel recording
 |                                                                             |
 +--> G1 SPU idle, G2 guest locks, G3 compiler (PGO, LTO) --------> T4 60 FPS interval --> [STABLE 60]
```

| Order | Item | Kind | Class | Value |
|--:|---|---|---|---|
| 1 | M0 Measurement | Quick win | Ready to implement | Decides everything after it |
| 2 | Q1 Batched vertex conversion | Quick win | Ready to implement | High |
| 3 | Q2 Program lookup caching | Quick win | Ready to implement | Medium |
| 4 | Q3 Descriptor reuse | Quick win | Ready to implement | Medium |
| 5 | T1-T3 Frame timing | Quick win | Built, long tests open | High: needed before gameplay can exceed 30 |
| 6 | M1 Vertex cache | Medium | Requires profiling | High |
| 7 | A1 Per-frame upload memory | Medium | Ready to implement | Enables A2 |
| 8 | G3 PGO and LTO | Medium | Requires profiling | Unknown |
| 9 | G1, G2 Guest threads | Medium | Requires profiling | Unknown; may become the limit |
| 10 | A2, A3 Threaded renderer | Architectural | Requires architectural changes | Highest |
| 11 | T4 60 FPS interval | Game change | Requires reverse engineering | Required for 60 |
| - | M2 GPU vertex fetch | Architectural | Experimental research | Only if M1 falls short |

## Checks every item must pass

- **Image:** same capture, before and after: identical output unless the item says otherwise. Plus the
  regression list in [renderer-handoff.md](../renderer-handoff.md).
- **Speed:** the baseline route on the same PC, three runs, `frame_stats.py`. Report median, 1% low and worst frame.
- **Timing:** play clock and game clock against real time, as in the baseline.
- **Switch:** each item has an environment switch that restores the old path for one release.

File names below are in `external/ps3recomp/libs/video` unless a path is given. Changes there are made as
patches in `patches/ps3recomp`.

## M0. Measure what is still unknown

| | |
|---|---|
| Now | CPU stages are counted. GPU time is only bounded (wait 1.6 ms; about 19 ms of work at idle clocks). Guest threads are sampled, not timed |
| Limits | `PERF` counts batches, not frames. No per-scene GPU figure exists |
| Proposal | D3D12 timestamp queries around each render pass; GPU time added to `FRAME_LOG`; time LoopRender and LoopSimulation between flips; a "replay a captured FIFO" benchmark that runs the graphics thread without the guest |
| Depends on | Nothing |
| Files | `rsx_d3d12_backend.c` (`render_frame`, frame log), `cellGcmSys.c`, `tools/frame_stats.py` |
| Complexity / risk | Low / low |
| Expected effect | None on speed |
| Accept when | GPU ms per frame and guest ms per frame appear in the log, and turning it on costs under 1% |

## Quick wins

### Q1. Convert vertices in batches

| | |
|---|---|
| Measured | 24.6 ms per frame (38%) in indexed expansion; `rsx_fetch_attrib` alone is 40% of samples. 10.4 M conversions a second |
| Now | `read_vp_vertex` calls `rsx_fetch_attrib` once per vertex per attribute. Each call resolves the address and switches on the format again. Output is 16 `float4` per vertex |
| Limits | Output layout is fixed at 256 bytes, so bandwidth stays high |
| Proposal | Per draw and attribute: resolve the base once, find the index range, then run one loop per format (9 type and size pairs occur in game) with SSE byte swaps. Copy the results by index |
| Depends on | M0 for proof |
| Files | `rsx_d3d12_backend.c`: `read_vp_vertex`, `read_vp_vertex_cached`, `d3d12_draw_indexed_impl`; `rsx_fetch_attrib` |
| Complexity / risk | Low to medium / medium: frequency dividers, strides of 0, arrays that cross memory regions |
| Ceiling | 25 FPS average in the stadium if the whole stage were free |
| Test | Run old and new conversion side by side on captured draws and compare every byte (`VTX_CACHE_CHECK` already does this for the cache) |
| Accept when | Zero differing bytes over a full game route, and indexed upload per frame falls measurably |
| Built | Patch 0052, `rsx_fetch_plan`. It resolves the arrays once per draw but still converts vertex by vertex, because the output buffer is write-combined. `VTX_PLAN=0` restores the old path, `VTX_PLAN=check` runs both |
| Verified | 36.9 billion values compared in menus, intro, plays and pause: none differ. Unit test: 21.8 million random fetches, none differ, no read past the end of an array |
| Left | 11-12 ms per frame, for M1 |

### Q2. Stop re-hashing programs for every draw

| | |
|---|---|
| Measured | `vp_get_vs` 7%, `rsx_fp_code_hash` 4% of the graphics thread |
| Now | Each draw scans the vertex program for its end, hashes it, and searches a list in order. Fragment programs are hashed a byte at a time |
| Limits | The game rewrites fragment programs in a ring and reuses addresses within a frame, so an address is not a safe key |
| Proposal | Vertex: keep a version number, raised when microcode or the start register changes; look up by version. Fragment: hash 16 bytes at a time; hash table instead of a list. Also remove `getenv` calls that run per draw (for example `INLINE_DBG` in `rsx_commands.c`) |
| Depends on | Nothing |
| Files | `rsx_d3d12_backend.c` (`vp_get_vs`), `rsx_fp_decompiler.c` (`rsx_fp_code_hash`), `rsx_commands.c` |
| Complexity / risk | Low / low to medium: a missed version change draws with the wrong shader |
| Ceiling | 11% of the thread, about 7 ms |
| Test | Debug mode compares the cached answer with a full hash on every draw |
| Accept when | No mismatch over a full route; both functions below 1% of samples |

### Q3. Reuse descriptors and pipeline lookups

| | |
|---|---|
| Measured | About 6.6 ms per frame on texture descriptors, 2.3 ms on pipeline lookups. 3,200 texture calls and 1,100 pipeline lookups per batch. Pipelines almost never miss |
| Now | Descriptors are rewritten per draw. The pipeline key is hashed in full for each draw (36 MB hashed per second) |
| Limits | Render-target contents and views change during a frame, so a cached table needs a version |
| Proposal | Cache descriptor tables keyed by texture identity and version; skip both lookups when state equals the previous draw's; skip state calls that change nothing |
| Depends on | Nothing |
| Files | `rsx_d3d12_backend.c`: the preparation pass in `render_frame`, `vp_sampler`, `mip_chain_bind`, `rt_for_texture` |
| Complexity / risk | Medium / medium: a stale view is exactly the class of bug fixed in 0048 and 0050 |
| Ceiling | About 9 ms |
| Test | Compare captures; run the sampled-target survey again; `test_rt_lookup.py` |
| Accept when | Images identical, preparation below 3 ms |

## Frame timing

### T1. Accurate vblank; T2. Count ticks; T3. Honour the game's frame wait

| | |
|---|---|
| Measured | Tick every 16 ms from a ~15.6 ms clock. Ticks delayed by a long FIFO pass merge into one. The game's end-of-frame wait is skipped |
| Now | `game/main.cpp` `frame_clock` ticks and drains on one thread. `cellGcmSys.c` keeps pending ticks as a bit. `GCM_SEMA_ACQUIRE` defaults to 0 |
| Limits | With the wait honoured, lost ticks would cost whole frames, so T3 needs T1 and T2 first. A label that nobody writes would block for ever |
| Proposal | T1: own thread, high-resolution waitable timer, 59.94 Hz. T2: pending *count*, one handler call per tick, capped. T3: honour the wait with a time limit (`GCM_SEMA_ACQUIRE_MS` exists) and log when it expires |
| Depends on | Order T1, T2, T3 |
| Files | `game/main.cpp`; `cellGcmSys.c` (`cellGcm_request_tick`, `ppu_gcm_pump`, method 0x68) |
| Complexity / risk | Low to medium / **high**: earlier boot hangs came from this area |
| Expected effect | No speed gain. It keeps gameplay at the designed 30 FPS when rendering gets faster, with even pacing |
| Test | 10 boots; a full game; tick count against real time for 10 minutes; `test_gcm_flip_stream.c` |
| Accept when | Ticks within 0.1% of 59.94 Hz; no wait expires in a full game; a light stadium scene presents at 30, evenly spaced |
| Built | All three, on by default. `GCM_SEMA_ACQUIRE=0` removes the limit. The time limit also had a defect: it counted from the first wait on a label, not from the current one, so it would have let every wait through after 250 ms. Test: `test_gcm_vblank_wait.c` |
| Still open | The 10 boots, the full game and the 10-minute tick count have **not** been run. The final build has booted once with the limit on and once with it off |

### T4. Ask the game for 60

| | |
|---|---|
| Measured | `func_00F32B90` sets the interval (0-6). The game itself uses 1 in plays and 2 in cutscenes (2026-12-24). Clocks follow real time at 15-19 and at 60 FPS |
| Now | Plays run at 60 without any change to the game. The proposal below is not needed |
| Cutscenes at 60 | A test, `NCAA_CUTSCENE_FPS=60` (2026-12-24): 54 FPS on average instead of 30, over two full games and 2 hours without a crash. The one shot that both settings showed, the title flyover, takes 11.9 s in both, and its camera moves at the same speed within 10%. Plays do not change. Open: sound gaps were 532 at 60 against 278 at 30 in ten minutes of two different games, and only one shot was compared. Off by default |
| Limits | Whether physics, animation, AI and cut scenes are correct above 30 is **unknown**. The clocks being right proves only the clocks |
| Proposal | First map LoopSimulation: its step length and how many steps it takes per frame. Then a hook that returns interval 1 in gameplay. Off by default |
| Depends on | T3, a renderer that can hold 60, and G1/G2 so guest threads have the time |
| Files | `tools/ppu_hotfix.py`, `game/config.toml`; guest `func_00F32B90`, `func_00F30DA8`, LoopSimulation |
| Complexity / risk | Low to write, high to prove / **high** |
| Expected effect | The only item that lets gameplay exceed 30 |
| Test | The timing table below, at 30 and 60 |
| Accept when | Every row of that table passes |

### Does more FPS change the game?

| What | Evidence today | Test before allowing 60 |
|---|---|---|
| Game clock, play clock | Real time at 15-19 FPS | 5 minutes against real time, within 0.5% |
| Audio | Own real-time clock, 187.5 blocks/s | Same, no underruns |
| Player movement, physics | Unknown | Same replay or scripted play: 40-yard time, kick hang time, throw distance. 20 trials each, 30 against 60 |
| Animations | Unknown | Frames to complete a fixed animation, in ms |
| Cut scenes, menus | Menus run at ~60 by design | Length in seconds at 30 and 60 |
| Controller input | Polled by the game; host side in `game/sdl_input.cpp` | Kick meter timing, button-to-action delay |
| AI decisions | Unknown | Time from snap to pass rush and throw, distributions |

## Medium-term

### M1. Keep converted vertices between frames

| | |
|---|---|
| Measured | 23 M indices read per second but 8.7 M distinct; the stadium and players reuse meshes every frame |
| Now | The cache is emptied at every draw |
| Limits | The CPU and SPUs write vertex memory with no notice; skinned data changes every frame |
| Proposal | Cache whole converted ranges in GPU memory, keyed by address, layout and a content check; draw with real index buffers. Start with checksums; add page-level write tracking only if the checksums cost too much |
| Depends on | Q1; M0 to learn what share of vertex data is unchanged |
| Files | `rsx_d3d12_backend.c`; the guest memory allocation in `game/main.cpp` if write tracking is added |
| Complexity / risk | High / high: stale geometry |
| Ceiling | Same stage as Q1: 24.6 ms |
| Test | Checked mode re-converts and compares every hit |
| Accept when | No mismatch in three stadiums; memory growth stops |

### A1. Per-frame upload memory

| | |
|---|---|
| Measured | 1.6 ms wait now. It will grow as the CPU gets faster |
| Now | `render_frame` waits for the GPU to finish everything before each batch, because vertices, constants and textures share one buffer. 2.5 batches per frame |
| Limits | None known |
| Proposal | Ring buffers with a fence per section, and 2-3 frames in flight |
| Depends on | Nothing |
| Files | `rsx_d3d12_backend.c`: `wait_for_gpu`, `render_frame`, texture ring, guest readback |
| Complexity / risk | Medium / medium: overwriting data in use tears geometry. Readbacks must still wait |
| Ceiling | 1.6 ms today. Without it the CPU and GPU can never overlap |
| Test | D3D12 debug layer and GPU validation clean; a full game |
| Accept when | No wait at batch start in the stadium; images identical |

### G1. SPU idle loops; G2. Guest locks

| | |
|---|---|
| Measured | Six SPU threads at ~100%, mostly polling for jobs. One PPU thread at ~100%, 19-26% in `ppu_stdcx64` and the game's recursive lock (`func_005C5D90`). 9 cores used in the stadium |
| Now | Guest spin loops run as host spin loops |
| Limits | Not the bottleneck on this 12-core CPU. On 6-8 cores it would probably take time from the graphics thread; not tested |
| Proposal | G1: detect the empty-queue loop and sleep until the queue's line is written. G2: check whether the atomic path takes a host lock that a direct 64-bit compare-exchange could replace. `SPU_MFC_LOOKUP_CACHE=1` exists; it removed lock time but showed no FPS gain |
| Depends on | M0 |
| Files | `external/ps3recomp/runtime/spu/spu_channels.c`, `external/ps3recomp/runtime/ppu/ppu_loader.cpp` (`ppu_stdcx64`), `game/config.toml` |
| Complexity / risk | Medium / high: lost wake-ups hang the game |
| Expected effect | Lower CPU use. FPS effect unknown |
| Test | 10 boots, a full game, SPU tests in `tools/run_tests.py`, repeat limited to 8 threads |
| Accept when | Idle SPU threads below 20%, no hang |

Still interpreted: SPU modules the recompiler has not placed (`SPU_INTERP_UNLIFTED=1`, audio and animation
plug-ins). They did not appear among the leading samples. Measure their share in M0 before spending time there.

### G3. Compiler: PGO and LTO

| | |
|---|---|
| Now | Runtime `-O2 -msse4.1`, generated code `/O2 /Ob1`, no PGO or LTO |
| Limits | The generated code is very large; a full build is slow and LTO may need more memory than is available |
| Proposal | PGO on the runtime only, trained on the baseline route. Then an AVX2 build of the runtime. LTO on the runtime last |
| Depends on | Q1-Q3, so the profile reflects the final code |
| Files | `game/CMakeLists.txt`, `tools/build_game.bat` |
| Complexity / risk | Medium / low to medium |
| Expected effect | Unknown until measured |
| Test | Full test suite and the baseline route against a normal build |
| Accept when | Repeatable gain over run-to-run noise, build time acceptable |

## Architectural

### A2. Split the FIFO walker from the D3D12 recorder; A3. Record in parallel

| | |
|---|---|
| Measured | One thread does 64.5 ms of work per frame while the machine has idle cores |
| Now | The thread that walks the FIFO also expands vertices, looks up shaders, records and submits |
| Limits | The walker must keep the order the game sees: labels, reports and flips may only complete when hardware would complete them. Guest memory can change after a command is read, so draw inputs must be captured when the walker passes them |
| Proposal | A2: the walker writes compact draw packets (state by version, inputs by reference plus check) to a queue; a second thread prepares; a third records. A3: cut the frame at render-target changes and record passes on several threads |
| Depends on | Q1-Q3 (less to move), A1 (no shared buffers), M0 |
| Files | `cellGcmSys.c` (`gcm_rsx_process_fifo_unlocked`), `rsx_commands.c`, `rsx_d3d12_backend.c`, `game/main.cpp` |
| Complexity / risk | Very high / very high: ordering, readbacks (0048), surface copies (0046), captures |
| Ceiling | Set by the slowest stage. On today's figures the walker and state stage alone is up to 21.7 ms, so it needs to shrink as well |
| Test | Deterministic mode runs both paths and compares the packets; capture comparison; three full games |
| Accept when | Images identical, each stage below 14 ms in the stadium-wide view |

### M2. Fetch vertices on the GPU

| | |
|---|---|
| Now | `GPU_VTX=1` exists. It was slower than the CPU path and drew a black scene |
| Proposal | Return to it only if Q1 and M1 leave vertex work above ~5 ms. Upload raw guest ranges once per frame, decode in the vertex shader |
| Depends on | A1, M1's change tracking |
| Files | `rsx_d3d12_backend.c` (`vs_hlsl_gpu_fetch`) |
| Complexity / risk | High / high |
| Effect | Unknown; the first attempt was a loss |
| Test / accept | As Q1, by comparing transformed positions |

## Looked at, no work planned now

| Area | Why |
|---|---|
| Shader translation and persistent cache | Fragment and vertex shaders are already cached on disk. 121 ms of compiles in a whole warm session. Revisit for first-run stutter: compile on a second thread, and store pipelines with `ID3D12PipelineLibrary` |
| Texture upload and checksums | 3% and 2% of the graphics thread |
| Render-target allocation | No steady-state cost seen |
| Presenting | 0.2 ms |
| Draw batching | The game's draws differ in state and constants; look again after Q3 shows how many do not |
| Function dispatch, byte swapping in PPU code | Did not appear among the leading samples |

## Exit criteria

**Stable 30:** every scenario in the baseline at 30 FPS, 1% low at least 27, frame spacing within 2 ms of
33.3 for 99% of frames, on the test PC.

**Stable 60:** live play, pre-snap, tackle, replay and play selection with median at 16.7 ms, 1% low at least
54, no hitch over 50 ms outside loading, and the timing table passed.

Targets per class of PC are in [optimization-plan.md](optimization-plan.md). Requirements cannot be stated yet. The baseline uses 9 cores of a fast desktop CPU and misses
the target, so promising 60 FPS on lesser hardware would be a guess.
