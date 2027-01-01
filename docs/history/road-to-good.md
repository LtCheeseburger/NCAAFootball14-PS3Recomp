# NCAA Football 14 recomp: road to "good"

This plan takes the recomp from "boots and reaches gameplay with visible errors" to a build
someone could play a full game on without noticing it isn't the console. It defines "good" in
measurable terms, orders the work, and ends with a goal prompt for an agent session.

> **Replaced by [roadmap.md](roadmap-2026-12-27.md) on December 24, 2026.** The state and the numbers below are from December 13.

`PLAN.md` keeps the historical phases and the per-fix status notes. This document was the forward
plan until then; record results in `PLAN.md`'s
status notes and `docs/progress.md` as before.

---

## 1. What "good" means

A build is **good** when every line below holds on a fresh clone of this repo, built with
`lift_all.bat` + `build_game.bat`, against the pinned executable (section 3).

| Area | Bar | How it is measured |
|---|---|---|
| Rendering | Each reference scene (section 4) matches RPCS3's replay of the same frame: backbuffer mean diff **≤ 2.0**, and **no draw** adds error > 20 over > 500 px | `cycle.ps1`-style run: our `.rrc` replayed in RPCS3 at 1x, `diff_passes.py` + `diff_draws.py` |
| Rendering, by eye | No posterized skin/helmets, correct team colours (crimson is crimson), no stadium haze, no blocky crowd, no grey bars, no missing glyphs, readable menus | Side-by-side screenshots of each scene vs RPCS3 replay, checked into the scoreboard (not the repo) |
| Performance | Presented frame rate locked at the game's native rate in gameplay (measure the flip interval first; the console target is 30), **1% low ≥ 95% of target**, no hitch > 100 ms after the first play | Presented-FPS counter (not batches/s), 10-minute gameplay sample |
| Startup | Title screen in ≤ 30 s on a warm PSO cache; first gameplay load ≤ 60 s | Timestamps in the log |
| Stability | A full exhibition (4 quarters, default length) plus a 2-hour soak with no crash, hang, device removal or SPU fault | Scripted pad run + watchdog log |
| Audio | Commentary, crowd, band and menu music present; no dropouts; no silence in gameplay windows | `audio*.f32` capture: silence %, underruns, clipping |
| Input | XInput/DualSense/keyboard via SDL3; menus and play-calling fully usable | Manual + `test_pad_host_provider.py` |
| Modes | Exhibition, Dynasty (create, sim a week, save, reload), Road to Glory create and first game; saves round-trip | Manual checklist, saves in `saves/` |
| Build | Fresh clone to exe with documented steps; incremental rebuild of the runtime ≤ 5 min | `NCAAFB14_fresh` clone |
| Hygiene | All runtime changes live in `patches/ps3recomp/*.patch`; no game data, decrypted code, captures or keys in git | `git ls-files` review before each push |

"Good" does **not** require: online, trophies, 60 FPS gameplay, resolution scaling or other
enhancements. Those come after (milestone M7).

---

## 2. Where it stands (2026-12-13)

Working:
- Reproducible build; boots through FMV, menus, coin toss, kickoff and gameplay (see section 3
  for which executable).
- SDL3 input, sRGB output, PSO cache that no longer thrashes or removes the device.
- A reference pipeline that actually finds bugs: F12 writes an RPCS3 `.rrc` of the frame and a
  RenderDoc `.rdc` of our own rendering of it; RPCS3 replays the `.rrc` at 1x; tools rank draws by
  error and dump any draw's state, textures, shader and pixel history.

Fixed with that pipeline (drill frame, backbuffer diff 18.7 → ~3.4):
face culling (0028), sampler LOD range (0029), null texture units (0030).

Known open, in order of visibility:
1. **Players posterized / flat white**: the lighting shaders bind our cached GPU copy of a
   512x512 render target (0x0A022000) that has gone white; guest memory holds the right data.
   The title renders that target only occasionally. Suspect eviction/recreation of the RT slot.
   Same texture feeds many lit draws.
2. **Overexposure / haze**: auto-exposure (fp 0x0CF8AB41) sits at its 0.5 ceiling in ours,
   ~0.34 in RPCS3. Value carries across frames; needs per-frame logging during play.
3. One 1280x720 full-screen pass exists only in ours.
4. Team palette (crimson → pink), main-menu tiles dark, crowd blocks, missing glyphs,
   pink/black stadium sections: unverified against the replay since the recent fixes; some may
   already be gone.
5. Performance: ~33-45 FPS in sampled gameplay (older measurement, batches vs presented was
   corrected later); CPU vertex fetch and SPU registry locking are the top native costs.
6. Stability: interpreter-rejoin path (patch 0017) stalls loading when enabled; long-run crashes
   reported; no full-game or soak run on record.
7. Audio: works in gameplay windows; not checked over a full game.

---

## 3. Decision first: which executable

The working build lifts `EBOOT_14F.ELF` (the "14 Forever" CFBR add-on, 2.1 MB larger than
official). A clean build of the **official v1.02** EBOOT reaches ~40 FPS but loops a broken intro
movie and never reaches the title. `PLAN.md` requires one pinned official executable with mods
as data.

Pick one before M1 and write it at the top of `PLAN.md`:
- **A. Official v1.02 (recommended for the project's stated rules).** Cost: fix the intro loop
  first (likely FMV/cellVdec or a file the mod supplies). Every result after that is valid for
  anyone with the official game.
- **B. 14F as the pinned target.** Faster to "good" for the user's own setup, but results may not
  carry to official v1.02, and the repo would be built around a modded executable.

Everything below assumes one pinned executable; every measurement records which one.

**Decided 2026-12-13: A, official v1.02** (`inputs/EBOOT.ELF`, sha1 cd09c327). The intro-loop
note above is stale: the fresh-clone v1.02 build (`build/gen/ppu_v102`) reaches the Nike drill
frame, and the drill captures behind patches 0028-0030 came from it. Run measurements with
`NCAA_ELF` pointing at that ELF and `NCAA_BUILD` at a build configured against its lift.

---

## 4. Reference scenes

Six scenes, each reachable by a deterministic `PAD_SCRIPT` route, each captured with
`RSX_CAP_RRC=1` under `NCAA_LAUNCHER=renderdoccmd capture`:

| # | Scene | Exercises |
|---|---|---|
| S1 | Main menu | UI, tiles, glyphs, sRGB |
| S2 | Team select | team logos, palette, 3D helmet |
| S3 | Jersey/player close-up (pre-snap) | skin, helmet, jersey numbers, lighting RT |
| S4 | Stadium flyover | stadium, crowd, sky, exposure |
| S5 | Coin toss | players close, crowd, field |
| S6 | Gameplay mid-play (drill and exhibition) | full main pass, bloom, exposure, HUD |

The drill frame (Nike Skills Trainer) is S6's first instance and already scripted.

---

## 5. Milestones

Each milestone has an exit check. Don't start the next rendering item until the scoreboard has
been re-run on the previous fix; a fix that moves one scene must not regress another.

### M0. Regression harness and scoreboard (≈3-5 days)
1. Promote the scratch scripts (`nav.ps1`, `replay.ps1`, `cycle.ps1`) into
   `tools/rpcs3ref/` with no user-specific paths (read paths from env vars).
2. Script routes for S1-S6. One command, `tools/rpcs3ref/scoreboard.ps1`, builds (optional),
   captures all six, replays them in the private 1x RPCS3 copy, diffs, and writes
   `build/scoreboard/<date>/summary.md`: per scene, backbuffer diff, worst 5 draws, thumbnails.
3. Keep the last good summary as the baseline; the script prints regressions against it.
Exit: one command produces the table for all six scenes in under an hour, unattended.

### M1. Rendering correctness (≈3-6 weeks)
Work the scoreboard's worst draw each time: inspect → diagnose → fix → patch → re-run.
Known queue:
1. **Stale render targets bound as textures** (players). Log slot lifetime for 0x0A022000
   (`RT_SEQDBG`, `RT_EVICT_DBG`, add a log on recreate/clear). Fix by not evicting an RT that is
   still referenced as a texture, or by falling back to guest memory when the cached RT was not
   rendered since its last write-back. Expect a large drop across S3, S5, S6.
2. **Auto-exposure**: log the 1x1 exposure RT (0x0C207B00) value per frame during play; compare
   the luminance input L against RPCS3's shader on the same 20x11 input and the frame's live
   constants. Fix whatever drives L high (most likely upstream brightness, i.e. item 1).
3. **Ours-only full-screen pass**: identify what records it and remove it or prove it neutral.
4. Re-check the older list against the replay: palette LUT (crimson), menu tiles, crowd
   (mip/filter/aniso), missing glyphs, pink/black stadium sections. Close the ones already fixed.
5. Shader translation: for any draw where state and inputs match but output differs, diff our
   HLSL against RPCS3's SPIR-V for that shader (`RDREF_DISASM=1`) and add a decompiler unit test.
Exit: all six scenes meet the rendering bar in section 1.

### M2. Performance (≈3-6 weeks, can start in parallel with M1 after M0)
1. Measure first: presented FPS and frame-time percentiles in S6 over 10 minutes; native sampler
   (`tools/sample_native.py`) for the top functions.
2. Move vertex fetch off the CPU path (GPU vertex fetch) or make the CPU path cheap
   (`rsx_fetch_attrib`/`read_vp_vertex` are the top render-thread cost).
3. Split the FIFO walker from D3D12 recording (two threads).
4. Replace guest spin/`usleep` polling with real waits; cut SPU registry SRW-lock contention.
5. PSO pre-warm from the disk cache at startup; background compile; no compile on the
   render thread after the first play.
Exit: performance and startup bars in section 1.

### M3. Stability (≈2-4 weeks, continuous)
1. Scripted full exhibition run and a 2-hour soak, both unattended, logging crashes, hangs,
   device removal, SPU faults.
2. Fix in order of frequency. Resolve the patch 0017 rejoin stall so the interpreter fallback is
   either correct or unnecessary (lift the missing SPU code instead).
3. Watchdog that dumps guest thread states on a hang.
Exit: stability bar in section 1, three runs in a row.

### M4. Audio (≈1 week)
Full-game audio capture: silence %, underruns, clipping, per-stream presence (commentary, crowd,
band). Fix gaps found.

### M5. Modes and saves (≈2-3 weeks)
Dynasty create/sim/save/reload, Road to Glory create + first game, settings save. Implement the
MISSING imports these hit (`docs/import-coverage.md`). Saves under `saves/`.

### M6. Usability and release hygiene (≈1 week)
README with honest status and the exact steps; `config.toml` options documented; build time and
RAM requirements stated; a first-run check that validates input folders and hashes.

### M7. Enhancements (after "good")
Resolution scaling, AA, 16x anisotropic, then the 60 FPS investigation. Each behind a
`config.toml` toggle; defaults stay faithful.

---

## 6. Working method

- **One fix per patch**, generated with the worktree procedure (apply 0001..N, copy changed
  files, `git diff --cached --binary`, `git apply --check`, `tools/apply_patches.py`, verify the
  result equals the tested sources).
- **Measure before and after** every fix on the scoreboard; put the numbers in the commit message
  and in `PLAN.md`'s status notes.
- **Find bugs with the replay, not by guessing**: `diff_draws.py` → `inspect_draw.py`
  (`RDREF_PIXEL`, `RDREF_SAVETEX`, `RDREF_DISASM`) → `rrc_draws.py` for registers → backend code.
- Compare at **1x** only (private RPCS3 copy in `build/rpcs3ref/rpcs3_1x`).
- A single replayed frame cannot validate state carried across frames (exposure, RT contents
  produced earlier). For those, log per frame in our build.
- Record which executable and asset folders every result used.

## 7. Guardrails

- Never commit game files, decrypted executables, generated code, keys or captures.
- Game input folders and the user's RPCS3 installs/configs are read-only; use private copies
  under `build/rpcs3ref`.
- Change `external/ps3recomp` only through `patches/ps3recomp/*.patch`.
- Push only when asked. Stop only processes you started.

---

## 8. Goal prompt

Paste this into a new Claude Code session in this repo to drive the work. Fill in the
executable decision first (section 3).

```text
Goal: get the NCAA Football 14 PS3 static recomp in this repo to "good", as defined in
docs/road-to-good.md section 1, on the pinned executable: <official v1.02 | EBOOT_14F>.

Read docs/road-to-good.md, PLAN.md (status notes), docs/upstream.md and the tools in
tools/rpcs3ref/ before changing anything. Work the milestones in order (M0, then M1 with M2
alongside once M0 exists, then M3-M6). For each step:

1. Measure first with the scoreboard (or the relevant bar's measurement) and write down the
   number.
2. Find the cause with evidence: rank draws against RPCS3's replay of our own .rrc capture at 1x,
   inspect the worst draw's state, textures, shader and pixel history, and trace it to the
   backend code. Don't fix by guessing; state the cause before writing the fix.
3. Make the smallest fix that addresses the cause, as a new numbered patch in
   patches/ps3recomp/ (worktree procedure in road-to-good.md section 6).
4. Rebuild, re-run the scoreboard on all scenes, and confirm the fix helped and nothing
   regressed. If it didn't help, revert it and say so.
5. Record the before/after numbers in PLAN.md's status notes and commit (do not push unless I
   ask).

Rules: never commit game files, decrypted executables, generated code, keys or captures; treat
game folders and my RPCS3 installs as read-only; change external/ps3recomp only via patches;
stop only processes you started; record which executable and asset folders each result used.

Stop and report when a milestone's exit check passes, when a decision is mine (executable
choice, anything outward-facing), or when you've spent a full investigation without finding the
cause, with what you ruled out. Start with: the executable decision check, then M0.
```
