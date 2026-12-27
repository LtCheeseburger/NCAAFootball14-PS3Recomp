# NCAA Football 14 (PS3, BLUS31159) — Static Recompilation Plan

> **What is done and what comes next is in [docs/roadmap.md](docs/roadmap.md).** This page keeps the technical history. Its
> roadmaps, frame rates and "next tasks" describe the dates they carry, not today.

Base tool: **ps3recomp** (https://github.com/sp00nznet/ps3recomp, MIT).
Host target: **Windows 11 x64, D3D12** (ps3recomp's only backend that runs retail games today).
Reference emulator: **RPCS3**.

---

## 0. Source inputs (read-only — never modify these folders)

| Role | Env var |
|---|---|
| Disc (base game, unmodified) | `NCAA14_DISC` |
| Installed official v1.02 update | `NCAA14_GAME` |

- Disc `PS3_GAME\USRDIR\EBOOT.BIN`: base v1.00 executable (encrypted SELF).
- Disc `USRDIR\qkl_*.ast`: EA BIG-style asset archives.
- Update `USRDIR\EBOOT.BIN`: official v1.02 executable (NPDRM SELF). This is the pinned binary.

**Pinned executable decision (2026-12-13, road-to-good.md section 3): option A, official v1.02.**
The 14F build was a stopgap. The official v1.02 ELF reaches the main menu, coin toss,
kickoff and play selection with the refreshed CFBR mirror. Record the executable and both asset
folders for every measurement. Check the local mirror against the installed update
before diagnosing unexpected menu content as a rendering regression.

See [the December 13 rendering checks](docs/rendering-2026-12-13.md) for the
kickoff index split, shadow texture bindings and limits of single-frame replays.

**Rule:** the recomp is built against **one pinned executable**. Mods are data and must load on top of that executable, never be baked into it.

---

> **Current roadmap:** [docs/roadmap.md](docs/roadmap.md) sorts all open work into needs, wants, nice to haves and huge
> upside, and says when each need is done. The plans below stay as detail and history.
>
> **Forward plan:** [docs/road-to-good.md](docs/road-to-good.md) defines "good", orders the
> remaining work (M0-M7) and has a goal prompt for an agent session. It supersedes the roadmap below.

## Roadmap to a full recomp (2026-12-11, replaced by docs/roadmap.md)

Done: reproducible build (fresh clone -> `lift_all.bat` -> `build_game.bat` -> tests), official v1.02
EBOOT boots through FMV, menus, coin toss and kickoff with CFBR data; SDL3 controller input.

**Phase 1 — Reference captures (~1 week).** Six scenes: main menu, team select, jersey close-up,
stadium flyover, coin toss, kickoff. Capture each in RPCS3 (RenderDoc) and here (`RSX_CAP`).
Per-draw diff tool: match draws by order/shader/texture addresses, report the first diverging draw
and which state differs. Exit: one command compares a scene and names the first wrong draw.

**Phase 2 — Rendering correctness (3–6 weeks), by visibility:**

The 0043 flyover reached the final composite with a 23.78 RGB error and
missing reference crowd. Restore the reference crowd before tuning lighting.
Finish testing 0041 and 0042 separately. Hold the replay history
setting fixed while comparing `RT_MIPCHAIN=0` and `1`. Then compare
`RSX_RRC_RT=0` and `1` with mip sampling fixed. Verify the five levels of
the 512×512 mask, the 1×1 exposure input and the final composite. Check
the 320×180 surface separately because a depth-only clear retains colour.
See [December 13 measurements](docs/rendering-2026-12-13.md).

1. Mirrored jersey numbers/decals (texture address mode or coordinate flip).
2. Check remaining skin and helmet shading after the packed normal fix in 0040.
3. Team palette: crimson renders pink (tone-map palette LUT, see OpenCFX `RsfMaterialModel.cs`).
4. Recheck menu tiles after asset changes. The refreshed mirror passed S1 and S2 on 0037.
5. Crowd blocks and distant turf/sideline sparkle (mip selection/filtering; 16x anisotropic).
6. Stadium overexposure (bloom/auto-exposure).
7. Older items: missing glyphs, pink/black stadium sections.
Exit: the six scenes match RPCS3 per draw; regression check re-runs them before each commit.

**Phase 3 — Performance, steady 60 presented FPS in game (4–8 weeks).**
FIFO walker split from D3D12 recording; GPU vertex fetch (`GPU_VTX`) or cheaper CPU fetch;
replace guest spin/usleep polling with real waits; pre-warmed, background PSO compilation.
Measure presented FPS only.

**Phase 4 — Enhancements.** Internal resolution scaling, SMAA/FXAA, anisotropic filtering,
options in `config.toml`, investigate a 60 FPS gameplay unlock.

**Phase 5 — Stability and modes (ongoing).** Full game, Dynasty week, RTG, saves round-trip,
2-hour soak, MISSING imports as modes need them; remove the interpreter fallback (patch 0017 stall).

---


### Status notes (2026-12-11)

- Fixed: near-black menus (patch 0025, SET_SHADER_PACKER sRGB output);
  PSO thrash and GPU TDRs it caused (patch 0026).
- Tooling: F12 whole-frame capture; `RSX_CAP_KEY_AT` / `RSX_CAP_KEY_EVERY`
  for unattended captures; a scripted PAD_SCRIPT route (START x6 from 32 s,
  then CROSS every 10 s from 105 s) reaches the Nike Skills Trainer drill.
- Built: RPCS3 reference diff (`tools/rpcs3ref`). `rpcs3ref.ps1 capture` boots the
  CFBR disc in RPCS3 under RenderDoc (100% resolution config, keyboard profile
  NcaaRef) and triggers captures on a timer; `extract` replays a capture into
  per-pass PNGs + passes.json; `diff` aligns its passes/draws with an rsxcap
  frame and ranks image differences. Validated on the CFBR credits screen:
  2 passes / 7 draws on both sides, pixel-identical. RPCS3 boots slower than
  ours (credits at ~100 s vs ~30 s), and key presses take window focus, so
  in-game references should come from an RPCS3 savestate (`-Savestate`).
- Built: RPCS3 replay of our own frames (patch 0027, `tools/rpcs3ref/rrc.py`).
  RPCS3 0.0.43 crashes on loading into a game (game heap corruption in
  `free`, 0xf668a0; same with a fresh user and every accuracy option), so
  references can't come from RPCS3 playing the game. Instead, with
  `RSX_CAP_RRC=1` the F12 capture also writes `frame_N/capture.rrc`: an
  RPCS3 RSX capture (format v6) of the same frame, holding every command
  plus the memory each draw reads. `rrc.py fill` makes it replayable (the
  registers the title never set take RPCS3's reset values; null texture
  units become valid 1x1 textures), and RPCS3 `--rsx-capture` replays it
  under RenderDoc. Same commands, same memory, so any difference is ours.
  Drill frame: 16/16 passes, 395 vs 389 draws; RPCS3 shows correct jersey
  numbers, crimson, unclipped stadium lights, the LED ribbon board, and a
  clean turf sideline. Credits: 1.5 mean diff.
- Fixed: face culling (patch 0028). NCAA 14 never writes SET_FRONT_FACE, so
  the reset value decides which side BACK culling removes. We seeded CW; the
  RSX resets to CCW (0x0901, RPCS3 rsx_state::init). Every culled draw (218 of
  246 in the drill's main pass) dropped its front faces and showed back faces:
  jersey numbers read point-reflected (the decal seen from behind), the LED
  ribbon board and other one-sided geometry vanished. Found with the replay
  diff: draw 203 painted 82k pixels in RPCS3 and none in ours; same post-VS
  positions, RenderDoc pixel history said backface-culled. Drill frame vs
  RPCS3: backbuffer mean diff 18.7 -> 9.7, main pass 23.6 -> 10.4.
- Per-draw diff: run the game with NCAA_LAUNCHER="<renderdoccmd.exe> capture"
  and RSX_CAP_RRC=1; F12 then writes capture.rrc and ours_frameN.rdc of the
  same frame. Replay the .rrc in RPCS3 under RenderDoc, extract both with
  RDREF_DRAWS=<pass>, and `diff_draws.py` ranks that pass's draws by the
  error each one adds. `inspect_draw.py` dumps a draw's state, post-VS
  positions, and RenderDoc pixel history (RDREF_PIXEL=x,y); `rrc_draws.py`
  lists register values per draw from the .rrc.
- Fixed: turf and line-marking speckle (patch 0029). The sampler cache key
  masked TEXTURE_CONTROL0 to its anisotropy bits, so rsx_sampler_desc saw a
  0..0 LOD range and every mipmapped sampler was clamped to mip 0. Found by
  ranking the main pass: draw 0 (turf) erred over ~800k pixels; RenderDoc
  showed MaxLOD 0 on all its samplers. Drill vs RPCS3: backbuffer mean diff
  9.7 -> 4.4, main pass 10.4 -> 7.1.
- Not a bug: the 640x640 target (0x04372000) is the player shadow map
  (matches RPCS3, 0.91). Its second pass matched exactly; the 255 came from
  diff_passes pairing our end-of-frame readback (after the title clears the
  map to white for the next frame) with RPCS3's image at the pass's last
  draw. Our 15 draws vs 5 are the same indices (246+384+384 per 1014).
  diff_passes now compares two RenderDoc extractions at the same draw and
  aligns on shape and total indices.
- Replay at 1x: RPCS3 ignores --config for --rsx-capture and applies its
  global config.yml (the user's is 200%). The replay uses a private copy of
  the program files (exe, DLLs, qt6/) in build/rpcs3ref/rpcs3_1x with its own
  config/config.yml at Resolution Scale 100; the user's install is untouched.
  At 2x the reference is supersampled, which made our small targets look
  wrong: the 160x90 -> 80x45 -> 20x11 bloom/exposure chain read 8.5-11.7 at
  2x and 3.9-4.5 at 1x, the residue of the main pass it downsamples (filters,
  blend and draws match). Drill at 1x: backbuffer 3.37, main pass 6.04,
  shadow map 0.26.
- Fixed: yellow band over the LED ribbon (patch 0030). The title leaves
  texture units enabled as null textures (offset 0xFFFFFFFF, format byte 0,
  0x0); d3d12_bind_texture returned early on 0x0 and the unit kept the
  previous draw's texture, which the ribbon's shader sampled. The unit is now
  unset and gets the null SRV (samples zero, as RPCS3). Ribbon draw error
  167 -> 8.
- Open, exposure: the final image is ~20% brighter than RPCS3's. The 1x1
  auto-exposure value (fp 0x0CF8AB41: 22-column scan of the 20x11 luminance
  map, E *= 1 + 0.5*(0.4 - L), clamp [0.1, 0.5], packed 256R+G+B/256) sits
  at the 0.5 ceiling in ours, ~0.337 in RPCS3. A single replayed frame can't
  settle it: the value carries across frames, the game patches the shader's
  constants each frame, and the captured frame is a paused tutorial (RPCS3
  returns E unchanged). Next: log E per frame in ours during play, and
  compare L for the same input against RPCS3's shader with live constants.
- Earlier texture-alias hypothesis, before the 0040 packed normal fix. The per-player mesh
  (n=1731, the legs/pants; drill4 ours eid 21708 / RPCS3 4867) outputs ~4.2x
  RPCS3's value at the same primitive and depth (2.31 vs 0.548, HDR target),
  so tone mapping clips it flat white. Three of its four textures match
  byte-for-byte; the fourth, a 512x512 A8R8G8B8 texture at 0x0A022000
  (5 mips, linear), is solid white in ours and real data in RPCS3 (mean
  147/64/76/133), which RPCS3 reads from guest memory. We bind our cached
  GPU render target for that offset (manifest gpu_rt=6), but nothing renders
  to it this frame: it was produced earlier and our GPU copy has gone white
  while guest memory holds the right data. Next: find when slot 6 is
  created/cleared/evicted (a RT_SEQDBG=1 RT_EVICT_DBG=1 log run to the drill
  is in build/rtlog.err of the fresh clone: the title renders 0x0A022000,
  512x512, only occasionally -- RTSEQ #57068, #74829, #82071 -- and slot 6
  was taken for it by evicting 0x6AC0C00 128x128; suspect the evict/recreate
  or an eviction of 0x0A022000 itself between its renders), then keep that RT's
  content or prefer guest memory when the RT was not rendered since it was
  written back. Same texture is t3 on many draws (fp 0x0CF60601, ...), so
  this likely affects most lit geometry.
- Open: one 1280x720 full-screen pass is ours only.
- Open: `RSX_CAP=start:count:stride` capture lost the device once at the
  menu (before the 0026 fix; recheck).

## Phase 0 — Inventory and pin the executable (≈1 week)

1. Hash (SHA-256) every EBOOT/BIN, `.ast`, and `.og` file → `docs/inputs.md`.
2. Identify each EBOOT:
   - SELF vs ELF (magic `SCE\0` vs `\x7FELF`), app version from `PARAM.SFO` (disc vs game folder).
   - Is the 30.7 MB game-folder EBOOT a plain decrypted ELF of the update, or patched code? Compare it to an RPCS3 decrypt of `EBOOT.BIN.bak-14600`.
3. Choose the **pinned binary**: the newest **official** update EBOOT, decrypted with RPCS3 (*Utilities → Decrypt PS3 Binaries*) using the user's own firmware/RAP. Save it to `inputs/EBOOT.ELF` (git-ignored).
4. Record which `.ast` files are original vs modded. The recomp must boot with **originals only** first.
5. Confirm the game is playable in RPCS3 and capture a baseline log (`RPCS3.log`) with module/import listings, SPU thread/SPURS usage, and RSX info.

**Exit:** `docs/inputs.md` lists hashes, versions, the pinned ELF, and the original-vs-mod asset map.

## Phase 1 — Toolchain + known-good port (a few days)

1. Install VS 2022 (clang-cl), CMake ≥3.20, Ninja, Python ≥3.10, Git.
2. Clone ps3recomp as a submodule at `external/ps3recomp`. Pin the commit.
3. Build one of its existing ports (Tornado Outbreak or Simpsons Arcade) and run it. This proves the toolchain before any NCAA work.
4. Read the docs in `external/ps3recomp/docs/` (BUILDING, MODULE_STATUS, SPU/SPURS strategy, FIRMWARE_LLE). Summarize the relevant constraints in `docs/ps3recomp-notes.md`.

**Exit:** a sample port runs, and the notes doc is written.

## Phase 2 — Static analysis of the NCAA executable (2–4 weeks)

1. Run `tools/ppu_loader.py inputs/EBOOT.ELF -o build/analysis/`.
2. Produce:
   - Import table: every module and NID the game uses. Cross-reference with ps3recomp module status → `docs/import-coverage.md` (complete / partial / missing).
   - Function list, jump-table candidates, and problem spots (indirect calls, computed branches).
   - Embedded SPU ELFs and SPURS job/task images (EA uses SPURS heavily), extracted to `build/analysis/spu/`.
3. Compare against the RPCS3 log so the list contains only what is *actually* called at runtime.

**Exit:** a coverage report, plus a ranked list of missing or partial HLE work.

## Phase 3 — Lift + project scaffold (2–4 weeks)

1. Create the game project from `templates/project` → `game/` with `config.toml` (title ID BLUS31159, paths, function overrides).
2. Run `ppu_lifter.py` with `--functions` / `--hle-stubs`, then `gen_hle_nids.py`. Generated C goes to `build/gen/` (git-ignored, reproducible).
3. Lift the SPU images with the SPU lifter.
4. Get the whole thing to **compile and link**. Iterate on function boundaries and jump tables in config, never by hand-editing generated code.

**Exit:** `ncaa14.exe` builds from a clean checkout plus the pinned ELF.

## Phase 4 — Boot to first frame (1–3 months)

Fix things in this order. Each step is a milestone with a log checkpoint:

1. Process start, TLS, and memory map. The game's `main` is reached.
2. File system: map `/dev_bdvd/PS3_GAME/` → disc path and `/dev_hdd0/game/BLUS31159/` → game path (read-only, configured in `config.toml`). Reading `qkl_*.ast` must work.
3. Threads, mutexes, cond vars, event queues.
4. SPU threads + **SPURS** (biggest risk). Bring up EA's job queues. Compare against RPCS3 behaviour.
5. Stub online pieces as "offline / success": PSN, NP, trophies, network, cellHttp.
6. Get cellGcm → D3D12 RSX to show the first frame (EA logo / legal screen).
7. Skip intro FMV (cellVdec/cellDmux partial) through a config flag until media decode works.

**Exit:** the main menu renders and accepts pad input.

## Phase 5 — In-game (months)

1. Load into an exhibition game. Fix render-target, shader, and texture-format bugs.
2. Audio: cellAudio + SPU mixer, ATRAC3/MP3 for commentary and crowd.
3. Saves: cellSaveData → `saves/` folder. Dynasty and Road to Glory create, save, and reload.
4. Stability: play a full game, then a full Dynasty season sim, with no crash.

**Exit:** a full exhibition game is playable at ≥30 fps, and Dynasty saves round-trip.

## Phase 6 — Mod support (after Phase 5)

1. Asset override layer: file opens check `mods/<name>/USRDIR/...` before the original paths.
2. Validate with community mod content loaded as **mods**, not as replaced originals.
3. Document a mod-folder format in `docs/modding.md`.

## Phase 7 — Enhancements (after stable)

Superseded by the unified roadmap at the end of this file.

Original order: native resolution/widescreen → 60 fps (check sim timing) → FSR1 → motion vectors + depth → DLSS / FSR3 / XeSS → modern AO/shadows/HDR → texture pack pipeline → optional DXR ray-traced shadows/reflections. Each item goes behind a config toggle, and the default stays faithful to the original.

---

## Repo layout (target)

```
NCAAFB14/
  PLAN.md  README.md  .gitignore
  external/ps3recomp/        (submodule, pinned)
  game/                      (config.toml, overrides/, hooks/, CMakeLists.txt)
  tools/                     (our helper scripts only)
  docs/                      (inputs.md, import-coverage.md, ps3recomp-notes.md, progress.md)
  inputs/                    (git-ignored: decrypted ELF, never committed)
  build/                     (git-ignored: analysis + generated C + binaries)
```

## Ground rules

- Never commit or redistribute EA/Sony binaries, assets, keys, firmware, or decrypted ELFs. `.gitignore` covers `inputs/`, `build/`, `*.ELF`, `*.BIN`, `*.ast`, `*.edat`.
- Never write into the RPCS3 folders. Treat them as read-only.
- Generated code is disposable. All fixes live in config, overrides, hooks, or upstream ps3recomp patches.
- Fixes that belong in ps3recomp go in `docs/upstream.md` as candidate PRs.
- Track every milestone in `docs/progress.md` (date, what works, the next blocker).

## Top risks

1. **SPURS / EA job system** is still "Partial" in ps3recomp. Expect most of the debugging time here.
2. **Modded inputs**: a patched EBOOT or `.ast` could hide bugs or create fake ones. Pin originals first.
3. **Media decode** (cellVdec/Adec/Dmux partial). Skip FMV and fall back on audio.
4. **Frame-timing assumptions** block 60 fps later.
5. ps3recomp is moving fast. Pin a commit and update it on purpose.

## Renderer development, December 15, 2026

- 0044 replaces unused mip-chain slots after menus fill the 32-entry cache. Both
  2048x256 stadium targets bound four levels in the 0045 baseline and 0046 trial.
- 0045 anchors relative controller events and captures to the first presented
  frame reaching the draw threshold. The baseline anchored at flip 6409 and
  the experimental run at 9029. Initial menu navigation still needs recovery
  if a prompt changes. The same offsets can show different camera cuts.
- 0046 records 1:1 local RGBA8 copies on the D3D12 draw queue when the live
  callback declines them. The destination register is intact. The missed
  dispatch came from selecting by an enable flag instead of the copy result.
  All 15 experimental frames passed first-region, full-image and reader checks.
  The full series applied on a clean export of de4f0903. All 26 changed
  runtime files matched the applied toolkit after line-ending normalization.
- See [renderer handoff](docs/renderer-handoff.md) for evidence, commands,
  capture limitations, and comparison results. Outstanding work includes
  persistent crowd history, exposure, reproducible night lighting and menu
  startup stability. Keep experimental patches separate from the automatic
  series until validated.
- 0047 and 0048 fix the pink shoulders and the corrupt field texture. 0049 fixes
  torn sleeves and white shoes, 0050 the score bar's divider. 0051 adds captures on
  demand and a frame log. All were checked in gameplay. The full series of 51 was
  verified on the pinned commit.

## Unified roadmap (2026-12-15, replaced by docs/roadmap.md)

**Current order of work and hardware targets: [optimization plan](docs/optimization-plan.md).** It moves idle CPU use to
the front, because the game keeps 9 cores busy and older or 6-core PCs do not have them. The table below stays as the overview.

Order: correctness, speed, scalability, then enhancements. This replaces the Phase 7 order above.
On that day only stage 1 was built and stadium frames ran at 13-24 FPS. On 2026-12-25 plays ran at 60 and cutscenes at 30 on the test PC.

| Stage | Goal | Plan | Done when |
|--:|---|---|---|
| 1 | Field texture and uniforms correct | [Renderer handoff](docs/renderer-handoff.md) | **Done.** Crowd history, exposure and night lighting stay open |
| 2 | Know where the time goes | [Performance baseline](docs/performance-baseline.md) | **Done**, except GPU time per pass and guest thread time (item M0) |
| 3 | Stable 30 FPS, the game's own gameplay rate | [60 FPS roadmap](docs/60fps-roadmap.md), M0 to T3 | Every scenario at 30, 1% low at least 27 |
| 4 | Stable 60 FPS | [60 FPS roadmap](docs/60fps-roadmap.md), A1 to T4 | 16.7 ms in play, and gameplay timing proven unchanged |
| 5 | Settings, window modes, first enhancements | [Settings design](docs/graphics-settings-design.md), [modern graphics](docs/modern-graphics-roadmap.md) wave 1 | *Original PS3* preset identical to no settings at all |
| 6 | Internal resolution to 4K | [Resolution scaling](docs/resolution-scaling-roadmap.md) | Full game at 2x and 3x with no new defect |
| 7 | Above 60 FPS | [Uncapped FPS](docs/uncapped-fps-roadmap.md) | Extra frames drawn between fixed simulation steps |
| 8 | Depth, UI split, temporal features | [Modern graphics](docs/modern-graphics-roadmap.md) waves 2-4 | Per feature |

```
1 correct --> 2 measured --> 3 stable 30 --> 4 stable 60 --> 7 above 60 --+
                  |                                                       |
                  +--> 5 settings --> 6 resolution ------------------> 8 temporal upscaling
```

Stages 5 and 6 do not need stage 4: the GPU has spare time today. They must not delay stage 3.

**Done:** Q1 vertex conversion (patch 0052: 18.2 to 24.8 FPS at the line of scrimmage, same bytes) and
GPU timing from M0 (patch 0053). T1-T3 vblank and frame wait (patch 0054): gameplay is held to the game's own
30 FPS. Ten boots passed (2026-12-20). A full game with it is still to be tested.

**Next tasks:** the long tests of T1-T3 and a replay benchmark; quiet logging and idle SPU threads; settings file
and anisotropic filtering; then Q2 and Q3. Heavy stadium shots still take 41-56 ms.

### Phase order (2026-12-18)

Set by the project owner. It decides what to work on next; the stages above keep the detail of each item.

| Order | Phase | State |
|--:|---|---|
| 1 | Rendering pipeline, synchronization and frame pacing | Pacing and freeze fixes in, see [frame pacing](docs/frame-pacing.md). Ten boots passed on a full build. A full game still to test |
| 2 | CPU polling, SPU jobs and threading | **In progress**: 9.0 to 5.5 busy cores, 4.6 with the optional sleep switch, see [CPU threads](docs/cpu-threads.md) |
| 3 | Physics, animation, AI and gameplay timing | |
| 4 | Stable 30 FPS, then validated 60+ FPS | |
| 5 | Modern graphics settings and renderer improvements | |
| 6 | Rust launcher, hardware detection and benchmarking | Prototype in `launcher/` |
| 7 | Function inventory and searchable knowledge base | First pass done, below |
| 8 | Full subsystem and function documentation | |

### Function map (2026-12-18)

[Naming the game's functions](docs/function-naming.md) covers 28,053 of 96,812 real PPU functions (2026-12-25). 10,693 of those names
say what the function is or does. Next: follow the named menu functions into the engine code they call.

**Build finding:** 87.6% of the generated C++ (5.80 of 6.62 GB) is read-only data decoded as code. Stopping the lift at
016D9F00 shortens the build. Done on 2026-12-24 (N2 in the roadmap): a full build takes 24 minutes, and the game reaches live plays.
