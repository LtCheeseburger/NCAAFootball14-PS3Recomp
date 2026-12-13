# NCAA Football 14 — PS3 static recompilation

A static recompilation of **NCAA Football 14 (PS3, BLUS31159, v1.02)** to native Windows x64,
built on [ps3recomp](https://github.com/sp00nznet/ps3recomp) with a D3D12 backend.

> **No game content is included.** This repository contains only tooling, runtime patches,
> and host-side code. You must supply your own legally obtained copy of the game and its
> official v1.02 update. Do not open issues or PRs containing game files, decrypted
> executables, generated code, keys, or captures.

## Status

**December 13, 2026 · Experimental Windows build · Patch 0040**

The official v1.02 executable reaches exhibition play with CFBR data. The test route
has reached the coin toss, kickoff and play selection. **A complete game, reliable
saves and stable performance remain unverified.** Expect stalls, crashes and audio gaps.

![Rendering progress. Menus pass the earlier reference checks. Player shading improved. Stadium lighting and full-game stability remain open.](docs/rendering-status.svg)

| Area | Latest evidence |
|---|---|
| Boot and menus | Official v1.02 gets past the intro. Main menu and team select passed the 0037 reference checks. |
| Players and uniforms | Patch 0040 restored two missing components of packed lighting vectors. Faces, arms and fabric now show smoother shading in the coin-toss close-up. |
| Kickoff | Patch 0037 corrected a split triangle list that stretched gray bands across the field. The original camera still needs a repeat check. |
| Stadium | Bright glare, haze and a large dark area on the field remain visible in the flyover. |
| Gameplay | Kickoff and play calls reached. Full-game stability, other modes, audio and saves still need work. |

The chart tracks individual checks. The last six-scene run used 0037. The 0039
recheck still missed the reference target on S3 and S5. **0040 has been checked
visually and with captured vertex data. A full rescore is pending.**

[Rendering evidence](docs/rendering-2026-12-13.md) · [Roadmap](docs/road-to-good.md) · [Progress log](docs/progress.md)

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
git clone --recursive https://github.com/LtCheeseburger/NCAAFootball14-PS3Recomp.git
```

1. Decrypt the v1.02 EBOOT to `inputs\EBOOT.ELF` (steps and expected SHA-256 in [docs/inputs.md](docs/inputs.md)).
2. Point the tools at your game folders (read-only):
   ```powershell
   $env:NCAA14_DISC = "D:\path\to\BLUS31159"          # disc folder (contains PS3_GAME)
   $env:NCAA14_GAME = "D:\path\to\dev_hdd0\game\BLUS31159"  # installed v1.02 update
   ```
3. Lift the PPU/SPU code into `build\gen\`: `tools\lift_all.bat` (needs only `inputs\EBOOT.ELF`; the PPU lift is long and RAM-heavy). Details: [docs/ps3recomp-notes.md](docs/ps3recomp-notes.md), [docs/spu-modules.md](docs/spu-modules.md).
4. Set `$env:NCAA_JOBS = "3"` to limit LLVM memory use, then build with `tools\build_game.bat` (applies `patches/ps3recomp/*` to the submodule, applies hotfixes to the generated code, builds `ncaa14.exe`).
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
