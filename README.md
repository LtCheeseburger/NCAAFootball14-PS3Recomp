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

**December 31, 2026 · [PerfTest-Dev](https://github.com/LtCheeseburger/NCAAFootball14-PS3Recomp/releases/tag/PerfTest-Dev-2026-12-31) · Windows x64 · Patch 0127**

> **Have a different PC? [Send a performance log](docs/perf-test.md).** The game writes one small text
> file per run. It shows us what holds the frame rate back on your processor and graphics card.

**Full games and a Dynasty season work on the test PC.** Four computer-controlled games finished
without a crash, two of them in one 2-hour run, with the official v1.02 executable and CFBR data. A
Dynasty went through a whole season into its second year, and settings, rosters and Dynasties reload
after a restart. Those games ran on
versions up to December 25. The version of December 30 started ten times in a row and played one full game of 61 minutes
without a fault, on the same PC. The release of December 31 has the same game program with fixes to the setup and
the launcher. Nobody has played it by hand for long yet. Expect crashes and freezes. Road to Glory and the other
modes need testing.

The [release](https://github.com/LtCheeseburger/NCAAFootball14-PS3Recomp/releases/tag/PerfTest-Dev-2026-12-31) is a ZIP with a
setup program. `ncaa14.exe` holds only our own code. The recompiled game, `game.dll`, is made on your PC
from your own copy: [how that works](docs/setup-program.md).

| Area | Latest evidence |
|---|---|
| Boot and menus | Official v1.02 gets past the intro. Menus run at 60 FPS. |
| Performance | One full game on a Ryzen 9 9900X and RTX 4070 at 1280x720 on December 30: plays average 59.9 FPS (slowest 1%: 56), cutscenes 30.0 (slowest 1%: 27, six frames over 0.1 s at scene cuts). Plays keep about 1.7 processor cores busy, and hold 60 on three cores that are shared with another program: [measurements](docs/performance-baseline.md). One other PC has been measured, a Ryzen 5 2600X with a Radeon RX 5500 XT: plays 23 FPS and cutscenes 26 before patches 0078 and 0079, which nearly halve the graphics work. **Not measured there since.** A Ryzen 9 5900X with an RTX 3070 averages 59 in plays and 30 in cutscenes, with dips while new shaders are prepared. |
| Saves | The last 10 versions of each save are kept. **Saves** in the launcher puts one back, deleted ones included. |
| Picture options | 1080p to 8K, FSR 1, FXAA or SMAA, sharpening, a 16x turf filter, sharper shadows, contact shadows, light beams, better grass, HDR, color, less glow, flares or blur, and more than 60 pictures a second [at the same game speed](docs/in-between-pictures.md). **Picture** in the launcher. A new copy gets its first settings from the graphics card, the display and the processor, never below 720p; the steps for other cards are estimates from one RTX 4070: [how they are chosen](docs/performance-launcher.md), [what the options do and cost](docs/picture-options.md). |
| Older PCs | **Performance** in the launcher shows what limits this PC and offers a steady 30 FPS in plays for a processor that cannot hold 60, at the game's own speed. [How it works](docs/older-pcs.md). No PC of 2013 has been measured. |
| Gameplay | The game and play clocks keep real time. Kicks, movement and animation speed are not compared with a console yet. |
| Sound | No gaps in a full game on the test PC, once it has loaded. Slower PCs are not measured. |
| Field, players, score bar | Patches 0047 to 0050 fixed the turf, pink shoulders, torn sleeves and the score bar. |
| Stadium | Glare, haze and night lighting still need comparison against an independent reference. Crowd and exposure differ slightly from the RPCS3 replay. |
| Crashes and freezes | The rare freeze while the stadium loads and the stops of 2.5 s on PCs with few cores are fixed in this release. Each writes a report to `run\reports`. Its `.dmp` file holds game memory: do not post it. |

RPCS3 comparisons replay frames recorded from this build. They check our graphics
work, not the game memory behind it. No independent RPCS3 gameplay was available.

The game sets its own frame rate: 60 FPS in plays, 30 in cutscenes. This release keeps that speed and, unless
a limit is chosen, shows pictures in between: as many as the PC manages. v0.1.0-alpha.2 is much slower. `GCM_SEMA_ACQUIRE=0` removes the game's own limit, for tests.

[Renderer status and known issues](docs/renderer-handoff.md) · [Performance](docs/performance-baseline.md) · [Performance test](docs/perf-test.md) · [Roadmap](docs/roadmap.md) · [PC port roadmap](docs/pc-port-roadmap.md) · [Technical plan](PLAN.md) · [Optimization and graphics plan](docs/optimization-plan.md) · [60 FPS plan](docs/60fps-roadmap.md) · [Progress log](docs/progress.md)

## Play it (no build tools needed)

You need Windows 10 or 11 x64, a Direct3D 12 graphics card, 8 GB of memory (16 is better), 5 GB of free space for the
setup, your own disc dump (BLUS31159), the official v1.02 update, and RPCS3 to decrypt the update's program once.

1. Decrypt `USRDIR\EBOOT.BIN` of the v1.02 update with RPCS3: [steps](docs/inputs.md#decrypting-it-yourself).
2. Download the ZIP from the [release page](https://github.com/LtCheeseburger/NCAAFootball14-PS3Recomp/releases/tag/PerfTest-Dev-2026-12-31)
   and extract all of it to a folder of your own.
3. Start `NCAA14-Launcher.exe`, choose the disc folder, the update folder and the decrypted `EBOOT.ELF`, and press **SET UP**.
   It runs once and shows about how long is left: 7 minutes on a Ryzen 9 9900X, longer on smaller PCs.
   You can use the PC meanwhile, and it continues where it was if you stop it.
4. Press **PLAY**. Then please [send the performance log](docs/perf-test.md).

**Install mod** in the launcher installs a mod package (`.pkg`), such as the College Football Revamped installer, without
RPCS3: [how](docs/setup-program.md#mod-packages). Your own disc folder is not changed.

Never pass on `game.dll` or `EBOOT.ELF`: they contain the game.

## Build it yourself: requirements

- Windows 10/11 x64, a D3D12 GPU
- Visual Studio 2022 (clang-cl), CMake, Ninja (bundled with VS)
- Python 3.10+
- Git and network access on the first configure: CMake fetches SDL3 (pinned `release-3.4.22`) into the build tree and links it statically. To use an installed SDL3 instead, configure with `-DNCAA_SYSTEM_SDL3=ON` (and `-DSDL3_DIR=...`); an MSYS2/MinGW SDL3 does not build with clang-cl.
- MSYS2 ucrt64 gcc (`C:\msys64\ucrt64\bin\gcc.exe`, or set `CC`), only for the unit tests
- RPCS3, only to decrypt your own EBOOT
- Your own NCAA Football 14 disc dump (BLUS31159, **unmodified**) + the official v1.02 update

## Build it yourself: setup

```powershell
git clone --recursive --branch PerfTest-Dev-2026-12-31 https://github.com/LtCheeseburger/NCAAFootball14-PS3Recomp.git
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
3. Lift the PPU/SPU code into `build\gen\`: `tools\lift_all.bat` (needs only `inputs\EBOOT.ELF`; it takes about 3 minutes and writes 0.6 GB of C++). Details: [docs/ps3recomp-notes.md](docs/ps3recomp-notes.md), [docs/spu-modules.md](docs/spu-modules.md).
4. Build with `tools\build_game.bat`. A full build takes 20 to 25 minutes with 8 or 5 jobs on a Ryzen 9 9900X. A job takes about 1 GB of memory, up to 4 for a short time: `check_setup.py` suggests how many to use (`$env:NCAA_JOBS = "3"`). The script applies `patches/ps3recomp/*` to the submodule and the hotfixes to the generated code, then builds `ncaa14.exe`.
5. Test (no game files needed): `python -I tools\run_tests.py`
6. Run: `tools\run_game.bat`. The first start of a folder decrypts the update for a minute or two behind an empty window; its title shows the percentage. Saves go to `Saved Games\NCAA Football 14 Recompiled` in your user folder, so a new version or a deleted build keeps them (saves in an older `gamedata\` are copied over once). Every save keeps its last 10 versions and one per day for 14 days, and a damaged one is replaced by its newest good version when the game starts. **Saves** in the launcher shows them, puts an older version back, and brings saves in from RPCS3 (or from a PS3, once unlocked there). Other writable state goes to `run\`. Each run leaves a performance log in `run\perf`: [please send it](docs/perf-test.md).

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
The launcher shows the College Football Revamped logo, which belongs to the College Football Revamped team.
