# NCAA Football 14 — PS3 static recompilation

A static recompilation of **NCAA Football 14 (PS3, BLUS31159, v1.02)** to native Windows x64,
built on [ps3recomp](https://github.com/sp00nznet/ps3recomp) with a D3D12 backend.

> **No game content is included.** This repository contains only tooling, runtime patches,
> and host-side code. You must supply your own legally obtained copy of the game and its
> official v1.02 update. Do not open issues or PRs containing game files, decrypted
> executables, generated code, keys, or captures.

**New here? The [wiki](wiki/README.md) shows each step:** [set up the game](wiki/Set-up-the-game.md), [bring in your saves](wiki/Bring-in-your-saves.md),
[install mods](wiki/Install-and-manage-mods.md), [play with College Football Revamped](wiki/Play-with-College-Football-Revamped.md) and [make a mod with ASTra](wiki/Make-a-mod-with-ASTra.md).

## Status

**January 2, 2027 · [ModTest-Alpha-2](https://github.com/LtCheeseburger/NCAAFootball14-PS3Recomp/releases/tag/ModTest-Alpha-2) · Windows x64**

> **Have a different PC? [Send a performance log](docs/perf-test.md).** The game writes one small text
> file per run. It shows us what holds the frame rate back on your processor and graphics card.

**Full games and a Dynasty season work on the test PC.** Four computer-controlled games finished
without a crash, two of them in one 2-hour run, with the official v1.02 executable and CFBR data. A
Dynasty went through a whole season into its second year, and settings, rosters and Dynasties reload
after a restart. Those games ran on
versions up to December 25. On January 1, versions with the same match code started twenty times in a row, ten of them with
Revamped, and played three full games with 5-minute quarters without a fault, on the same PC. The program of this release was
started ten times into a running match, with Revamped installed over the game files. Nobody has played it by hand for long yet. Expect crashes and freezes. Every mode opens, but a
Road to Glory career was only played for one game. Online play and Ultimate Team are not available: [every screen](docs/screens.md).

The [release](https://github.com/LtCheeseburger/NCAAFootball14-PS3Recomp/releases/tag/ModTest-Alpha-2) is a ZIP with a
setup program. `ncaa14.exe` holds only our own code. The recompiled game, `game.dll`, is made on your PC
from your own copy: [how that works](docs/setup-program.md).

| Area | Latest evidence |
|---|---|
| Boot and menus | Official v1.02 gets past the intro. Menus run at 60 FPS. |
| Performance | One full game on a Ryzen 9 9900X and RTX 4070 at 1280x720 on December 30: plays average 59.9 FPS (slowest 1%: 56), cutscenes 30.0 (slowest 1%: 27, six frames over 0.1 s at scene cuts). Plays keep about 1.7 processor cores busy, and hold 60 on three cores that are shared with another program: [measurements](docs/performance-baseline.md). One other PC has been measured, a Ryzen 5 2600X with a Radeon RX 5500 XT: plays 23 FPS and cutscenes 26 before patches 0078 and 0079, which nearly halve the graphics work. **Not measured there since.** A Ryzen 9 5900X with an RTX 3070 averages 59 in plays and 30 in cutscenes, with dips while new shaders are prepared. |
| Saves | The last 10 versions of each save are kept. **Saves** in the launcher puts one back, deleted ones included, and [brings saves in](wiki/Bring-in-your-saves.md) from RPCS3 or a PS3. |
| Mods and menus | Mods are `.cfbrmod` files that replace or add files without changing yours: whole archives, single files, new uniforms with their own presets. Several work together, and broken files are left out with a reason. [ASTra](https://github.com/LtCheeseburger/ASTra-Releases), the editor for the game's files, makes them. The game's main menu has **Mods** and **Quit**, its Settings menu **PC Settings**: [steps](wiki/Install-and-manage-mods.md), [mods](docs/mods.md), [menus](docs/menus.md). |
| Picture options | 1080p to 8K, FSR 1, FXAA or SMAA, sharpening, a 16x turf filter, sharper shadows, contact shadows, light beams, better grass, HDR, color, less glow, flares or blur, and more than 60 pictures a second [at the same game speed](docs/in-between-pictures.md). **Picture** in the launcher. A new copy gets its first settings from the graphics card, the display and the processor, never below 720p; the steps for other cards are estimates from one RTX 4070: [how they are chosen](docs/history/performance-launcher.md), [what the options do and cost](docs/picture-options.md). |
| Older PCs | **Performance** in the launcher shows what limits this PC and offers a steady 30 FPS in plays for a processor that cannot hold 60, at the game's own speed. [How it works](docs/older-pcs.md). No PC of 2013 has been measured. |
| Gameplay | The game and play clocks keep real time. Kicks, movement and animation speed are not compared with a console yet. |
| Sound | No gaps in a full game on the test PC, once it has loaded. Slower PCs are not measured. |
| Field, players, score bar | Patches 0047 to 0050 fixed the turf, pink shoulders, torn sleeves and the score bar. |
| Stadium | Glare, haze and night lighting still need comparison against an independent reference. Crowd and exposure differ slightly from the RPCS3 replay. |
| Crashes and freezes | The rare freeze while the stadium loads and the stops of 2.5 s on PCs with few cores are fixed since December 30, and a start that loaded for ever after the intro since January 1 ([why](docs/memory.md)). Each crash or freeze writes a report to `run\reports`. Its `.dmp` file holds game memory: do not post it. |

RPCS3 comparisons replay frames recorded from this build. They check our graphics
work, not the game memory behind it. No independent RPCS3 gameplay was available.

The game sets its own frame rate: 60 FPS in plays, 30 in cutscenes. This release keeps that speed and, unless
a limit is chosen, shows pictures in between: as many as the PC manages. v0.1.0-alpha.2 is much slower. `GCM_SEMA_ACQUIRE=0` removes the game's own limit, for tests.

[What comes next](docs/roadmap.md) · [All documents](docs/README.md) · [Measurements](docs/performance-baseline.md) · [Send a performance log](docs/perf-test.md) · [Working on the code](AGENTS.md)

## Play it (no build tools needed)

This is the short form. [The same with every click](wiki/Set-up-the-game.md), and [what to do if something goes wrong](wiki/If-something-goes-wrong.md), are in the wiki.

You need Windows 10 or 11 x64, a Direct3D 12 graphics card, 8 GB of memory (16 is better), 5 GB of free space for the
setup, your own disc dump (BLUS31159), the official v1.02 update, and RPCS3 to decrypt the update's program once.

1. Install the v1.02 update in RPCS3 ([where to get it](wiki/Set-up-the-game.md#1-get-the-update)) and decrypt its `USRDIR\EBOOT.BIN`: [steps](wiki/Set-up-the-game.md#2-decrypt-the-program).
2. Download the ZIP from the [release page](https://github.com/LtCheeseburger/NCAAFootball14-PS3Recomp/releases/tag/ModTest-Alpha-2)
   and extract all of it to a folder of your own.
3. Start `NCAA14-Launcher.exe`, choose the disc folder, the update folder and the decrypted `EBOOT.ELF`, and press **SET UP**.
   It runs once and shows about how long is left: 7 minutes on a Ryzen 9 9900X, longer on smaller PCs.
   You can use the PC meanwhile, and it continues where it was if you stop it. Setup copies your game files into the folder
   `game` beside the program (7 to 10 GB), and the game reads them there: [how](docs/setup-program.md#the-folder-game).
4. The launcher asks for College Football Revamped (`cfbr-v21.cfbrmod`). Find the file, and it is installed over that copy. Or press **Play without it**.
5. Press **PLAY**. Then please [send the performance log](docs/perf-test.md).

Your own dump of the original game is all it needs: the disc and EA's official v1.02 update. College Football Revamped then goes over
the copy and is always on: [how to get the file](wiki/Play-with-College-Football-Revamped.md). A copy that has it installed already, as people use it in RPCS3, works too: setup sees that and does not
ask. [How setup tells](docs/setup-program.md#which-edition-the-files-are). If your copy has other mods in it, [go back to clean files](wiki/Set-up-the-game.md#if-your-copy-has-other-mods-in-it) first.

**Mods** in the launcher installs mods (`.cfbrmod`) and switches them on and off. Your game files are not changed: [how](wiki/Install-and-manage-mods.md).
To make your own, use [ASTra](https://github.com/LtCheeseburger/ASTra-Releases) 0.5.2 or newer, with Revamped in your game files: [how](wiki/Make-a-mod-with-ASTra.md).
The launcher also says when there is a newer release and installs it if you want.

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
git clone https://github.com/LtCheeseburger/NCAAFootball14-PS3Recomp.git
cd NCAAFootball14-PS3Recomp
```

The source ZIP from GitHub works as well. For exactly the release, add `--branch ModTest-Alpha-2` and follow the README inside.

0. At any point, `python -I tools\check_setup.py` lists what is still missing or wrong, names the file, and says how to fix it.
1. Decrypt the v1.02 EBOOT to `inputs\EBOOT.ELF` (steps and expected SHA-256 in [docs/inputs.md](docs/inputs.md)).
2. Point the tools at your game folders (read-only):
   ```powershell
   $env:NCAA14_DISC = "D:\path\to\BLUS31159"          # disc folder (contains PS3_GAME)
   $env:NCAA14_GAME = "D:\path\to\dev_hdd0\game\BLUS31159"  # installed v1.02 update
   ```
3. Lift the PPU/SPU code into `build\gen\`: `tools\lift_all.bat` (needs only `inputs\EBOOT.ELF`; it takes about 3 minutes and writes 0.6 GB of C++). Details: [docs/ps3recomp-notes.md](docs/ps3recomp-notes.md), [docs/spu-modules.md](docs/spu-modules.md).
4. Build with `tools\build_game.bat`. A full build takes 20 to 25 minutes with 8 or 5 jobs on a Ryzen 9 9900X. A job takes about 1 GB of memory, up to 4 for a short time: `check_setup.py` suggests how many to use (`$env:NCAA_JOBS = "3"`). The script applies the hotfixes to the generated code, then builds `ncaa14.exe`.
5. Test (no game files needed): `python -I tools\run_tests.py`
6. Run: `tools\run_game.bat`. The first start of a folder decrypts the update for a minute or two behind an empty window; its title shows the percentage. Saves go to `Saved Games\NCAA Football 14 Recompiled` in your user folder, so a new version or a deleted build keeps them (saves in an older `gamedata\` are copied over once). Every save keeps its last 10 versions and one per day for 14 days, and a damaged one is replaced by its newest good version when the game starts. **Saves** in the launcher shows them, puts an older version back, and brings saves in from RPCS3 (or from a PS3, once unlocked there). Other writable state goes to `run\`. Each run leaves a performance log in `run\perf`: [please send it](docs/perf-test.md).

## Controls

Controllers come in through SDL3 (`game/sdl_input.cpp`): Xbox, DualShock 4, DualSense, Switch Pro and other pads SDL knows, with hotplug, up to 4 (pad ports 0-3 in connect order). Buttons map by position: bottom = Cross, right = Circle, left = Square, top = Triangle; View/Share = SELECT, Menu/Options = START. The log shows `[sdl3] gamepad connected: ... -> pad port N`.

A port SDL has no pad on falls back to the runtime's XInput backend, and port 0 then to the keyboard (arrows = d-pad, Z/X/A/S = Cross/Circle/Square/Triangle, Q/W = L1/R1, 1/2 = L2/R2, Enter = START, Tab = SELECT). `PAD_FILE` / `PAD_SCRIPT` scripted input overrides all of these. `NCAA_NO_SDL=1` turns SDL off; `PAD_NO_KEYBOARD=1` turns the keyboard off.

A controller that runs flat or is pulled out during a match pauses it, and the game says which one. Plug it in again, or go on with the keyboard.

`NCAA_PAD_TEST=<file>` is for tests: it makes up to four controllers that a script plugs in, presses and pulls out (`test_pads()` in `game/sdl_input.cpp`).

## Layout

[AGENTS.md](AGENTS.md) shows where everything is, the commands, and what to know before changing something. It is written for
people and for AI assistants. [wiki/README.md](wiki/README.md) has the pages for players, [docs/README.md](docs/README.md) lists every document, [tools/README.md](tools/README.md) every script.

## License

MIT, see [LICENSE](LICENSE). Covers this repository's code only.

## Legal

NCAA Football 14 is a trademark of its respective owners. This project is not affiliated with
or endorsed by EA, the NCAA, or Sony. It distributes no copyrighted game code or assets.
The launcher shows the College Football Revamped logo, which belongs to the College Football Revamped team.
