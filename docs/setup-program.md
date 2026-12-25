# The setup program and `game.dll`

A normal build of this project is one program that contains the recompiled game: 480 MB, nearly
all of it EA's code in another form. Nobody may pass that file on. The release therefore splits it:

| File | Holds | Made by |
|---|---|---|
| `ncaa14.exe`, 5.5 MB | Graphics, sound, input, files, saves, performance log: only code written for this project and ps3recomp | us, in the release |
| `game.dll`, 443 MB | The recompiled game | the setup program, on each player's PC, from their own `EBOOT.ELF` |
| `NCAA14-Launcher.exe`, 6 MB | The window with SET UP and PLAY | us, in the release |

The player needs no Visual Studio, Windows SDK, Python or Git. The release brings `clang`, `lld-link`
and Python. `game.dll` is compiled against the small headers in `game/dll/include` and takes its C
functions from `ucrtbase.dll`, which is part of Windows.

## How the halves meet

- `game.dll` imports 34 functions from the program (`game/dll/host.def`).
- Settings that every lifted load and store reads are copied into the library once
  (`game_start` in `game/dll/game_dll.c`), so an access costs what it did before.
- Windows cannot import a thread-local by name. The two per-thread slots for pending branches are
  reached through the program's thread-local block, at offsets the program passes in.
- `spu_indirect_branch` is compared by address, so the library must import its real address. Patch
  0070 lets a build mark the runtime's functions as imports (`SPU_HOST_FN`).
- `PS3_NULL_SWEEP` and `SPU_ATOM_EA`, two diagnostics, only work in the one-program build.

## Steps

`tools/setup_game.py` runs them all: check the files, translate (`lift_all.py`), hotfixes, compile and
link (`build_game_dll.py`), prepare the update folder, delete the working files. A stopped setup keeps
what is compiled. On a Ryzen 9 9900X (16 jobs, 32 GB) the whole setup takes 10 minutes: 3 to translate, 5 to compile,
under 2 for the update folder. Two runs give the same `game.dll` apart from its time stamp. `game.dll.txt` records what the
library was made with; when a later release changes that (`recipe.txt`), the launcher asks for a new setup.

## Made for the player's processor

The game is compiled for AVX2 and FMA when the PC's processor has them (Intel since 2013,
AMD since 2015); the arithmetic of its SPU code (sound, animation, crowds) is then about three times as fast, and a fused multiply-add
in its main code is one instruction in place of a library call, with the same results ([patches 0076 and 0077](upstream.md)).
Other processors get an SSE4.1 library from the same setup. So a `game.dll` from one PC may not run on an older one:
`game.dll.txt` ends in `avx2`, the launcher then asks for a new setup there, and `ncaa14.exe` says so instead of crashing.
`NCAA_CPU=sse41` before the setup makes a library for every processor.

## Making a release

```powershell
# our program without the game: configure as in tools\build_game.bat, plus -DNCAA_GAME_DLL=ON
python -I tools\make_release.py --host <that build folder> --out <new folder>
```

The script stops if it finds a game file, generated game code or a path of this PC in the package.

For development keep the one-program build: it has names for the profiler and one debugger target.
