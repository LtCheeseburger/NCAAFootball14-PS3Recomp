# NCAA Football 14 (PS3, BLUS31159) — Static Recompilation Plan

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

**Rule:** the recomp is built against **one pinned executable**. Mods are data and must load on top of that executable, never be baked into it.

---

## Roadmap to a full recomp (current, 2026-12)

Phases 0–4 below are done: the build boots through intro, menus, coin toss and live gameplay
with continuous audio. Remaining work, in order:

| Phase | Goal | Exit criteria |
|---|---|---|
| **A. Reproducible build** | Fresh clone builds and runs from the README alone | Patches apply to a clean submodule; no step depends on files outside the repo + user inputs; one script runs all tests |
| **B. Correct rendering** | Match RPCS3 output | Turf, stadium, jerseys (team palette LUT), glyphs correct; reference frames match RPCS3 captures per draw |
| **C. SPU correctness** | No interpreter fallback in normal play | Patch 0017 rejoin stall fixed; every module RPCS3 runs in gameplay runs lifted; lift-vs-interp differential test per module |
| **D. HLE coverage** | No MISSING imports | SaveData (incl. FixedDelete), OSK, cellSpurs, offline sceNp, Celp no-op; saves round-trip; controller input |
| **E. Performance** | 60 presented FPS in gameplay | FIFO walker split from D3D12 recording; vertex fetch cost cut; outside-render_frame time profiled and fixed |
| **F. Stability** | Full playthrough | 2-hour soak without crash; every mode (Play Now, Dynasty, RTG, UT offline, Practice, Mini-games) reachable; audio matches RPCS3 by ear |
| **G. Release** | Phase 6/7 below | Mod loading, enhancements, "unplayable" banner removed |

"Done" = all of A–F exit criteria met on the pinned v1.02 EBOOT.

---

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

Order: native resolution/widescreen → 60 fps (check sim timing) → FSR1 → motion vectors + depth → DLSS / FSR3 / XeSS → modern AO/shadows/HDR → texture pack pipeline → optional DXR ray-traced shadows/reflections. Each item goes behind a config toggle, and the default stays faithful to the original.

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
