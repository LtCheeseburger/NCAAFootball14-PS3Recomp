# Roadmap above 60 FPS

Plan, 2026-12-15. It starts after [60fps-roadmap.md](60fps-roadmap.md): the game presented about 18 FPS in
play on that day, and holds 60 there on fast PCs since 2026-12-24. Nothing here is built.

**2026-12-28: built, in a simpler form.** Work items U1, U3 and U4 are done by the renderer alone: [in-between-pictures.md](../in-between-pictures.md). It draws the
game's own command list again with every matrix and bone moved, so the game's objects never had to be found in its memory (U2). The recommendation
below was followed: the simulation keeps its fixed rate. U6, a faster simulation, was not touched.

## Recommendation

**Run the simulation at a fixed rate and render more frames between its steps.** Do not run the game's
own loop uncapped.

- The game sets its own frame interval: two vblanks in gameplay, one in menus. It was built for 30 and 60,
  and nothing shows that its physics, animation or AI accept other step lengths.
- Its clocks keep real time at 15-19 FPS, so the simulation is not one fixed step per drawn frame. How it
  divides time is still unknown. That has to be read from its code before any other rate is allowed.
- An uncapped guest loop also needs the game's own threads to run 2-8 times as often. One is already near 100%
  of a core at 18 FPS.

Removing a limiter is therefore not the plan. Our runtime used to skip the game's frame wait. That was
a defect, fixed by T3 (patch 0054), not a feature.

## Can each rate be separated?

| Rate | Today | Can it be separated? | Class |
|---|---|---|---|
| Guest simulation | Own thread (LoopSimulation); clocks follow real time | Keep fixed. Find its step | Requires reverse engineering |
| Physics | Unknown; assumed inside the simulation | Keep with the simulation | Requires reverse engineering |
| Animation | Unknown. Poses reach us as vertex constants and skinned data | Only by interpolating results | Requires architectural changes |
| Guest rendering | LoopRender, one frame per interval | Limited to what the game supports: 30, perhaps 60 | Requires reverse engineering |
| Host rendering | Bound to guest frames | Yes, if draws can be replayed with other matrices | Requires architectural changes |
| Presentation | On the graphics thread, VSync on or off | Yes, host only | Ready to implement |
| Input polling | When the game asks for pad data | Host can sample faster; the game reads once per step | Ready to implement |
| Audio | Own real-time clock | Already separate | Nothing to do |

## Frame-dependent logic

| Logic | Known | How to preserve it |
|---|---|---|
| Frame limiter: label, interval, vblank handler | Confirmed in code and memory | Keep feeding it 59.94 Hz ticks whatever the monitor does |
| Vblank count and flip callbacks | Confirmed: the runtime delivers them | Same. Never tie them to host presents |
| Game clock, play clock | Follow real time at 15-19 FPS | Fixed simulation rate |
| Play-call screen's slower play clock | Confirmed, ~1.5 s per tick, not caused by FPS | Leave alone |
| Crowd atlas, exposure, shadow mask and other history between frames | Confirmed: they reuse the previous frame's surfaces | Update once per *guest* frame only. Extra host frames must not advance them |
| Animated textures, jumbotron, movies | Unknown; movies decode on the guest | Advance with guest frames |
| Physics, tackling, kicking meter, AI, cut scenes | **Unknown** | Assume frame-dependent until the tests in the 60 FPS plan pass |

## Architecture

```
 guest simulation (fixed) --> guest frame N --> draw packets N --+
                                                                 |   pose and camera pairs (N-1, N)
 59.94 Hz tick source ----------------------------------------   v
                                                          host frame builder --> render --> limiter --> present
 pad sampling (1 kHz max) --> newest state to the guest          ^
                                                        host clock: time between N-1 and N
```

An extra frame redraws the packets of guest frame N with matrices blended between N-1 and N. Simulation,
audio and input stay on the game's schedule. The price is latency: blending needs both ends, so the picture is
up to one guest frame late (16.7 ms at 60, 33.3 ms at 30).

## Work items

### U1. Presentation: limiter, VSync modes, VRR, queue depth

| | |
|---|---|
| Now | Flip-model swap chain, 2 buffers, `Present(1,0)`. `D3D12_VSYNC=0` presents without sync and allows tearing. No limiter, no latency control |
| Limits | Presenting sits on the FIFO thread. On the 74 Hz test monitor, 60 FPS with VSync on will judder |
| Proposal | Limiter using a high-resolution waitable timer plus a short spin; waitable swap chain with a maximum latency setting of 1-3; VSync on, off, adaptive; VRR by presenting with tearing allowed under a limit just below the refresh rate |
| Depends on | T1 (timer), settings file |
| Files | `rsx_d3d12_backend.c` (swap chain, present), `game/main.cpp` |
| Complexity / risk | Low to medium / low |
| Performance | None to FPS; lower latency and steadier spacing expected, to be measured with PresentMon |
| Test | 30, 60, 75, 120, 144 Hz modes, with and without VRR; minimised and covered windows |
| Accept when | Frame spacing within 0.5 ms of target for 99% of frames when the renderer has headroom |
| Class / order | Ready to implement / 1 |

### U2. Map the simulation

| | |
|---|---|
| Now | Threads known by name: LoopSimulation, LoopRender, LoopCore |
| Limits | No symbols; EA's engine |
| Proposal | Trace reads of the timebase and the interval inside LoopSimulation; log step length and steps per frame at several frame rates; write up which subsystems take a time step |
| Depends on | Nothing. Useful for T4 as well |
| Files | `tools/ppu_hotfix.py` (probes), `game/ncaa_debug.c`, `tools/peek_guest.py` |
| Complexity / risk | Medium to high / none to the player |
| Performance | None |
| Test / accept | A documented step length, confirmed by a probe in play, cut scene and menu |
| Class / order | Requires reverse engineering / 2 |

### U3. Camera interpolation

| | |
|---|---|
| Now | The camera reaches the renderer only inside vertex constants (468 per draw) |
| Limits | Which constants hold the view and projection must be found for every program; some programs may receive a combined matrix |
| Proposal | Identify the camera matrices. Redraw frame N's packets with a blended camera, leaving objects where they are |
| Depends on | A2 (draw packets), U2, and GPU headroom |
| Files | `rsx_vp_decompiler.c`, `rsx_d3d12_backend.c`, a new table of program signatures |
| Complexity / risk | High / high: HUD, sky, shadows and reflections each need their own rule. Cuts must not be blended |
| Performance | Each extra frame costs a full GPU pass plus recording. Unmeasured |
| Test | Camera pans compared with a true 60 FPS guest; cut detection on replays |
| Accept when | No wrong geometry over a full game; cuts show no blended frame |
| Class / order | Requires reverse engineering, requires architectural changes / 3 |

### U4. Animation and object interpolation

| | |
|---|---|
| Now | Skinning palettes are vertex constants or textures; some geometry is skinned before it reaches us |
| Limits | Draws have no identity between frames. The list changes as objects appear, change LOD or are culled |
| Proposal | Match draws by program, vertex range, textures and order; blend matrices where both frames match; otherwise show frame N unchanged |
| Depends on | U3. It also yields motion vectors for [temporal upscaling](modern-graphics-roadmap.md) |
| Files | As U3 |
| Complexity / risk | Very high / very high: a wrong match makes players jump or stretch |
| Performance | Unmeasured |
| Test | Match rate per frame; visual review of tackles, ball flight, crowd |
| Accept when | Over 99% of on-field draws matched in play; unmatched draws never flicker |
| Class / order | Experimental research / 4 |

### U5. Input and latency

| | |
|---|---|
| Now | `game/sdl_input.cpp` supplies pad state to the game's pad calls |
| Limits | The game reads input once per step, so latency cannot go below its own step |
| Proposal | Sample the pad at up to 1 kHz and hand the game the newest state, keeping short presses until read. Measure button-to-photon time before and after |
| Depends on | U1 |
| Files | `game/sdl_input.cpp` |
| Complexity / risk | Low / low: never drop or repeat a press |
| Performance | None to FPS |
| Test | `tools/test_pad_host_provider.py`, extended with presses shorter than one frame |
| Accept when | Every scripted press arrives exactly once |
| Class / order | Ready to implement / with U1 |

### U6. Genuinely uncapped simulation

Not recommended. It would need every time-dependent system in the game to accept any step, with no source and
no way to prove it. Class: **not currently practical**. Revisit only if U2 shows that all of them take a
measured time step.

## Targets

With a 60 FPS guest, the extra frames come from U3 and U4. The budget is for the whole frame, on every
pipeline stage.

| Target | Budget ms | Guest steps | Frames per guest frame (60 / 30) | Notes |
|--:|--:|---|---|---|
| 75 | 13.3 | 60 | 1.25 / 2.5 | Uneven ratio: needs interpolation or VRR at 60 |
| 90 | 11.1 | 60 | 1.5 / 3 | Uneven at 60 |
| 120 | 8.3 | 60 | 2 / 4 | Even. First target |
| 144 | 6.9 | 60 | 2.4 / 4.8 | Uneven |
| 165 | 6.1 | 60 | 2.75 / 5.5 | Uneven |
| 240 | 4.2 | 60 | 4 / 8 | Even, but every stage must fit in 4.2 ms |
| Uncapped | - | 60 | varies | Limiter just under the refresh rate with VRR |

Whether any of these is reachable is unknown: stadium frames take about 55-75 ms now. 120 comes first
because it is a clean multiple and the common high-refresh mode.

Without U3 and U4, a high-refresh monitor still helps: VRR removes judder at 30 and 60. That is U1 and needs
no interpolation.

## Dependencies

```
60 FPS plan: T1-T3 ----> U1 presentation, U5 input
60 FPS plan: A2 -------+
U2 simulation map -----+--> U3 camera --> U4 objects --> motion vectors (modern graphics)
60 FPS plan: T4 (guest at 60) -- lowers interpolation latency, recommended before U3 ships
```

## Gameplay checks at every target

The timing table in [60fps-roadmap.md](60fps-roadmap.md#does-more-fps-change-the-game), run with the host at
30, 60, 120 and the highest supported rate. Host rate must not move any result beyond the spread of repeated runs
at 30. Any failure blocks the release of that mode.
