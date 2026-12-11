# ⚠️ UNTESTED · UNFINISHED · STILL HAS ISSUES ⚠️

> # **THIS PROJECT IS NOT PLAYABLE.**
> ## **UNTESTED. UNFINISHED. EXPECT CRASHES, HANGS, BLACK SCREENS AND BROKEN GRAPHICS.**
> **This is an early, in-progress research project. Nothing here is guaranteed to build or run
> on your machine. Do not expect a working game.**

# NCAA Football 14 — PS3 static recompilation

A static recompilation of **NCAA Football 14 (PS3, BLUS31159, v1.02)** to native Windows x64,
built on [ps3recomp](https://github.com/sp00nznet/ps3recomp) with a D3D12 backend.

> **No game content is included.** This repository contains only tooling, runtime patches,
> and host-side code. You must supply your own legally obtained copy of the game and its
> official v1.02 update. Do not open issues or PRs containing game files, decrypted
> executables, generated code, keys, or captures.

## Status

**🚧 WORK IN PROGRESS — UNTESTED ON THE v1.02 BASE 🚧**

- **The current build and run scripts have NOT been verified end to end on the official v1.02 EBOOT.**
- Development builds have reached the intro, title screen, menus and parts of the in-game
  3D view, but **with many known issues**: stalls, missing or wrong rendering, audio gaps and
  crashes after extended play.
- **A full build takes ~1 hour and needs ~32 GB RAM** (the generated sources are ~6 GB of C++).
- Gameplay, saves and modes are **not** working reliably.

See [docs/progress.md](docs/progress.md) for the detailed log.

## Requirements

- Windows 10/11 x64, a D3D12 GPU
- Visual Studio 2022 (clang-cl), CMake, Ninja (bundled with VS)
- Python 3.10+
- Git and network access on the first configure: CMake fetches SDL3 (pinned `release-3.4.22`) into the build tree and links it statically. To use an installed SDL3 instead, configure with `-DNCAA_SYSTEM_SDL3=ON` (and `-DSDL3_DIR=...`); an MSYS2/MinGW SDL3 does not build with clang-cl.
- MSYS2 ucrt64 gcc (`C:\msys64\ucrt64\bin\gcc.exe`, or set `CC`), only for the unit tests
- RPCS3, only to decrypt your own EBOOT
- Your own NCAA Football 14 disc dump (BLUS31159, **unmodified**) + the official v1.02 update

## Setup

```powershell
git clone --recursive <this repo>
```

1. Decrypt the v1.02 EBOOT to `inputs\EBOOT.ELF` (steps and expected SHA-256 in [docs/inputs.md](docs/inputs.md)).
2. Point the tools at your game folders (read-only):
   ```powershell
   $env:NCAA14_DISC = "D:\path\to\BLUS31159"          # disc folder (contains PS3_GAME)
   $env:NCAA14_GAME = "D:\path\to\dev_hdd0\game\BLUS31159"  # installed v1.02 update
   ```
3. Lift the PPU/SPU code into `build\gen\`: `tools\lift_all.bat` (needs only `inputs\EBOOT.ELF`; the PPU lift is long and RAM-heavy). Details: [docs/ps3recomp-notes.md](docs/ps3recomp-notes.md), [docs/spu-modules.md](docs/spu-modules.md).
4. Build: `tools\build_game.bat` (applies `patches/ps3recomp/*` to the submodule, applies hotfixes to the generated code, builds `ncaa14.exe`).
5. Test (no game files needed): `python -I tools\run_tests.py`
6. Run: `tools\run_game.bat`. Writable state (saves, cache) goes to the git-ignored `run\`.

## Controls

Controllers come in through SDL3 (`game/sdl_input.cpp`): Xbox, DualShock 4, DualSense, Switch Pro and other pads SDL knows, with hotplug, up to 4 (pad ports 0-3 in connect order). Buttons map by position: bottom = Cross, right = Circle, left = Square, top = Triangle; View/Share = SELECT, Menu/Options = START. The log shows `[sdl3] gamepad connected: ... -> pad port N`.

A port SDL has no pad on falls back to the runtime's XInput backend, and port 0 then to the keyboard (arrows = d-pad, Z/X/A/S = Cross/Circle/Square/Triangle, Q/W = L1/R1, 1/2 = L2/R2, Enter = START, Tab = SELECT). `PAD_FILE` / `PAD_SCRIPT` scripted input overrides all of these. `NCAA_NO_SDL=1` turns SDL off; `PAD_NO_KEYBOARD=1` turns the keyboard off.

## Layout

| Path | What |
|---|---|
| `game/` | Host project: entry point, config, stubs, debug hooks |
| `patches/ps3recomp/` | Patches applied on top of the pinned ps3recomp submodule |
| `tools/` | Lifting, hotfix, build/run, and diagnostic scripts |
| `docs/` | Inputs, analysis, progress log |
| `external/ps3recomp` | Submodule |

## License

MIT, see [LICENSE](LICENSE). Covers this repository's code only.

## Legal

NCAA Football 14 is a trademark of its respective owners. This project is not affiliated with
or endorsed by EA, the NCAA, or Sony. It distributes no copyrighted game code or assets.
