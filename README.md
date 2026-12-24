# NCAA Football 14 — PS3 static recompilation

See the [Rust launcher prototype and performance test plan](docs/performance-launcher.md) for local build instructions, frame-time reporting and proposed hardware targets.

The [function atlas](docs/function-atlas.md) maps PPU and SPU entry points, firmware names, callers and callees, with notes on the frame submission path.

A static recompilation of **NCAA Football 14 (PS3, BLUS31159, v1.02)** to native Windows x64,
built on [ps3recomp](https://github.com/sp00nznet/ps3recomp) with a D3D12 backend.

> **No game content is included.** This repository contains only tooling, runtime patches,
> and host-side code. You must supply your own legally obtained copy of the game and its
> official v1.02 update. Do not open issues or PRs containing game files, decrypted
> executables, generated code, keys, or captures.

## Status

**December 15, 2026 · [v0.1.0-alpha.2](https://github.com/LtCheeseburger/NCAAFootball14-PS3Recomp/releases/tag/v0.1.0-alpha.2) · Windows x64 · Patch 0053**

**Exhibition play is running.** With the official v1.02 executable and CFBR data,
the Windows build reaches team selection, stadium introductions, the coin toss,
kickoff, play calling and live plays. **A full game and reliable saves remain unverified.**
Expect slowdowns, stalls, crashes and audio gaps. Other modes need testing.

This experimental source release includes the host code, build tools and 53
runtime patches. You build `ncaa14.exe` locally from your own game files.

![Rendering progress. Menus run at 65 FPS and live plays at about 25. The field texture and uniforms are fixed. Stadium lighting and full-game stability remain open.](docs/rendering-status.svg)

| Area | Latest evidence |
|---|---|
| Boot and menus | Official v1.02 gets past the intro. Menus run at about 65 FPS. |
| Field | Patch 0048 fixed the corrupt turf. All 11 gameplay captures checked, from two stadiums, hold a clean field texture. |
| Players and uniforms | Patch 0047 removed the pink shoulders: the same frame is within 1/255 of RPCS3. Patch 0049 fixed torn sleeves and white shoes. |
| Score bar | Patch 0050 removed a stale jersey texture from the divider. |
| Stadium | Glare, haze and night lighting still need comparison against an independent reference. Crowd and exposure differ slightly from the RPCS3 replay. |
| Performance | Live plays average about 25 FPS. Patch 0052 took the same pre-snap scene from 18.2 to 24.8 FPS (Ryzen 9 9900X, RTX 4070, 1280x720). One CPU thread is the limit. |
| Gameplay | Plays run and the play clock keeps real time. Full-game stability, other modes, audio and saves still need work. |

RPCS3 comparisons replay frames recorded from this build. They check our graphics
work, not the game memory behind it. No independent RPCS3 gameplay was available.

The game is designed to run plays at 30 FPS. The current source holds it to that;
v0.1.0-alpha.2 does not, so some of its frames arrive faster. Set `GCM_SEMA_ACQUIRE=0`
to remove the limit. A full game with the limit has not been tested yet.

[Renderer status and known issues](docs/renderer-handoff.md) · [Performance](docs/performance-baseline.md) · [Roadmap](PLAN.md) · [Optimization and graphics plan](docs/optimization-plan.md) · [60 FPS plan](docs/60fps-roadmap.md) · [Progress log](docs/progress.md)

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
git clone --recursive --branch v0.1.0-alpha.2 https://github.com/LtCheeseburger/NCAAFootball14-PS3Recomp.git
cd NCAAFootball14-PS3Recomp
```

If you downloaded the source ZIP instead, open PowerShell in the extracted
project folder and fetch the pinned toolkit before proceeding.

```powershell
git clone https://github.com/sp00nznet/ps3recomp external/ps3recomp
git -C external/ps3recomp checkout --detach de4f090328ea08bef6b2f15caec0b85e343a7ece
```

0. At any point, `python -I tools\check_setup.py` lists what is still missing or wrong, names the file, and says how to fix it.
1. Decrypt the v1.02 EBOOT to `inputs\EBOOT.ELF` (steps and expected SHA-256 in [docs/inputs.md](docs/inputs.md)).
2. Point the tools at your game folders (read-only):
   ```powershell
   $env:NCAA14_DISC = "D:\path\to\BLUS31159"          # disc folder (contains PS3_GAME)
   $env:NCAA14_GAME = "D:\path\to\dev_hdd0\game\BLUS31159"  # installed v1.02 update
   ```
3. Lift the PPU/SPU code into `build\gen\`: `tools\lift_all.bat` (needs only `inputs\EBOOT.ELF`; the PPU lift takes about a minute and writes 0.6 GB of C++). Details: [docs/ps3recomp-notes.md](docs/ps3recomp-notes.md), [docs/spu-modules.md](docs/spu-modules.md).
4. Build with `tools\build_game.bat`. A full build takes 24 minutes with 5 jobs on a Ryzen 9 9900X. A job takes about 1 GB of memory, up to 4 for a short time: `check_setup.py` suggests how many to use (`$env:NCAA_JOBS = "3"`). The script applies `patches/ps3recomp/*` to the submodule and the hotfixes to the generated code, then builds `ncaa14.exe`.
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
