# ps3recomp notes (as relevant to NCAA 14)

`external/ps3recomp` started as https://github.com/sp00nznet/ps3recomp at `de4f090328ea08bef6b2f15caec0b85e343a7ece` (2026-11-06, MIT). Since December 31, 2026 it is an ordinary
folder of this repository: first that version unchanged, then our 127 changes, one commit each. To see all of them together:
`git diff $(git log --grep "^Toolkit: ps3recomp as it was" --format=%h) HEAD -- external/ps3recomp`. Take a newer version only on purpose.

## Build (verified 2026-11-19)

- Windows needs **clang-cl** + VS 2022 headers/libs. Plain `cl` builds the runtime only; lifted game code needs clang-cl.
- On this machine, several `cmake.exe`s are on PATH (devkitPro msys2, msys64, Program Files). Always build from a clean `cmd`/PowerShell with `vcvars64.bat`, and put VS's bundled CMake/Ninja first. **Don't build from Git Bash**: MSYS path mangling breaks `-S`/`-B`.
- Command (what passed):
  `cmake -S external/ps3recomp -B build/ps3recomp-rt -G Ninja -DCMAKE_BUILD_TYPE=RelWithDebInfo -DCMAKE_C_COMPILER=clang-cl -DCMAKE_CXX_COMPILER=clang-cl -DPS3RECOMP_BUILD_TESTS=ON`
- Options: `PS3RECOMP_FFMPEG_RUNTIME=ON` loads FFmpeg at run time for cellVdec (H.264/MPEG-2) and cellAtrac. We'll want it later for FMV and commentary.

## Pipeline (docs/PPU_RECOMP.md, GAME_PORTING_GUIDE.md)

1. `tools/ppu_loader.py EBOOT.elf` → image manifest, **OPD function table** (authoritative function list from `.opd`; section names are stripped, so it's found as the section holding `e_entry`), TOC, imports from `proc_prx_param` (PT `0x60000002`).
2. `ppu_lifter.py --functions … --hle-stubs imports.json` → `ppu_recomp.{c,h}`. Without `--hle-stubs` the first import call crashes.
3. Build from `templates/project` and link the runtime + generated NID table.
4. Runtime env knobs used by real ports: `PS3_VFS_ROOT=<disc tree>`, `PS3_MAIN_STACK_LV2=1`, `PAD_SCRIPT` for headless input. See docs/DIAGNOSTICS.md and CELLFS_VFS_ROOT.md.
5. Retail EBOOTs are `ET_EXEC` (fixed address, no relocs). Our ELF entry/OPD at `0x1BD0E48` fits that.

## Module status relevant to us (docs/MODULE_STATUS.md)

| Area | Status | Impact on NCAA 14 |
|---|---|---|
| cellFs / sys_fs | Complete (host path mapping) | Asset `.ast` reads should work; we need an override layer for "originals-only" and later mods |
| cellGcmSys / RSX | Complete API; D3D12 is the working Windows backend | First-frame work is per-title shader/format bugs |
| **cellSpurs** | **Partial**: workloads, tasks, tasksets, event flags; tasks/job chains run **lifted SPU code** | EA engine's top risk. Baseline log: 5 SPURS inits, 52 SPU thread groups |
| cellSpursJq | Complete | — |
| cellVdec / cellAdec / cellDmux | Partial (real decode only via run-time FFmpeg) | Skip FMV at first |
| cellAtrac | Partial (ATRAC3plus only, all-in-memory, no streaming, no plain ATRAC3) | Commentary/crowd audio risk |
| cellSaveData | Complete (simplified PARAM.SFO) | Dynasty/RTG saves should be OK |
| sceNp*, cellHttp, sys_net | Complete / offline stubs | Online can stay "offline" |

## SPU / SPURS strategy

- **SPU_FALLBACK.md**: the original approach is a per-game PPU-side C function that reproduces each SPU job's output, keyed on the image entry point. Manual work.
- **SPU_LIFTER.md**: `tools/spu_lifter.py` lifts SPU images to C. `lift_jobmods.py --merge-chunks` handles job modules, `build_spu_workloads.py` makes the registration table, and `spu_workload_register_img()` matches images by content fingerprint. An SPU interpreter covers unlifted regions (`SPU_INTERP_STATS=<s>` reports how much SPU code runs interpreted).
- **SPURS_SCHEDULING.md**: a bounded coordinator plus `nSpus` persistent policy workers per instance. No priority ordering or preemption. A blocked workload needs a free physical slot for its producer. This could matter for EA job queues that block on each other.
- **FIRMWARE_LLE.md**: alternative to HLE SPURS: lift the real `libsre.prx` from **your own** decrypted firmware (`lift_prx.py`). The doc says HLE SPURS "has been a source of endless problems" on SPURS titles. That makes it a strong option for us, but it needs a decrypted `dev_flash` PRX that you supply (RPCS3 already has an installed firmware in `dev_flash`).

## Sample ports

The Windows ports (Tornado Outbreak BLUS30371, Simpsons Arcade NPUB30563) are separate repos. They ship **no game code**, and building one requires lifting **that game's own decrypted EBOOT**, so neither can run here without owning those titles. Tornado's README also points to a key-based `decrypt_self.py` that we will not use. RPCS3's decrypt is our path.
