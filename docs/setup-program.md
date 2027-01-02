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

`tools/setup_game.py` runs them all: check the files, copy them ([below](#the-folder-game)), translate (`lift_all.py`), hotfixes, compile and
link (`build_game_dll.py`), prepare the update folder, delete the working files. A stopped setup keeps
what is compiled. On a Ryzen 9 9900X (32 GB, 14 compilers at a time) the whole setup of the December 30 release took
6 minutes 41 seconds: 2.5 minutes to translate, 12 seconds for the rewritten copy, 2.4 minutes to compile, 1.5 for the
update folder. Two runs give the same `game.dll` apart from its time stamp. `game.dll.txt` records what the
library was made with; when a later release changes that (`recipe.txt`), the launcher asks for a new setup.

## The folder `game`

Setup copies the player's game files into the folder `game` beside `ncaa14.exe` (`tools/copy_game.py`), and the game reads
them from there. The player's own folders are only read, and after that they are no longer needed: the drive can be
unplugged, or RPCS3 removed.

| In `game\` | What |
|---|---|
| `disc\PS3_GAME\...` | the disc, without the console's own update (`PS3_UPDATE`) and without what lies beside the archives in `USRDIR`, such as backups |
| `dev_hdd0\game\BLUS31159\...` | the installed v1.02 update, without the list of files the game makes itself (`mcache`) |
| `EBOOT.ELF` | the decrypted program |
| `copied.json` | which files came from where |
| `dll\` | not the player's: the headers setup compiles with, part of the release |

- `run_game.bat` takes the three from here when `NCAA14_DISC`, `NCAA14_GAME` and `NCAA_ELF` are not set. The launcher's folders
  point here after the copy.
- The update in `game\` is a copy of our own, so the game runs from it directly (`PS3_HDD0_ROOT`) and writes there. The
  second working copy in `run\dev_hdd0` is made only for an update folder somewhere else. A file replaced in `game\` by hand
  therefore counts from the next start on.
- A file that is there with the same size and date is not copied again: a stopped copy continues. With another source folder
  everything is copied anew, and what came from the old one is removed. Files the player changed or added stay, unless the
  new folder has one of that name.
- Files inside the program's own folder are never copied. Mods stay in `mods`, and the copy in `game\` stays the unchanged game under them.
- Off: the tick in the launcher before SET UP, or `NCAA_COPY_GAME=0`. A copy that was set up without it, or by an older
  release, gets **Copy the game files here** in the launcher (`setup_game.py --copy-only`), without a new setup.

## The time left

The launcher shows "about N minutes left" for the whole setup from the start of the translation on, and the bar
follows the time, not the number of steps. `setup_game.py` plans each step from the times above and the cores of the
PC (`Estimate`). A short loop at the start says how fast one core is against the reference PC; after that, what the PC
needed for the work behind it scales the work ahead. The translation's parts say only when they end, so the clock moves
the bar between them. The later steps say how many processes they run, which corrects their plan (the free memory
decides that number, and it changes), and count by the pace of their own progress once a quarter is done. A setup
that continues plans only what is left.

Two whole setups on the reference PC, with another game running beside them, took 7 min 17 s and 6 min 5 s. The
first figure shown was right within a minute both times, and with the plan of a quiet PC the figure stays within about
a minute of the truth to the end (the first run, replayed). Two things move it further off. When the free memory
changes much between the start and the compile step, the figure is wrong until that step begins: up to 3.5 minutes too
high in the first run, where 7 compilers were planned and 16 ran. And the update folder took 90 seconds on a folder's first setup
but 15 on a repeat; the plan counts 88, as a time of the drive, not of the processor.

## Updates

The launcher asks GitHub once per start whether there is a newer release (`tools/update.py`) and then shows a button. Nothing is downloaded before
it is pressed.

- The newest release counts that was published after this one was made. A release folder knows its own name from `release.json`, which
  `make_release.py` writes. A folder that was built here has none, and no button.
- The ZIP is compared with the SHA-256 that GitHub shows for it, and unpacked to `update\new`. The launcher then says how many files change and
  whether setup has to run again (another `recipe.txt`), and asks.
- Only files that differ are replaced. Windows lets a running program be renamed but not overwritten, so the old file moves to `update\old` first.
  If one file cannot be moved, all of them go back. The launcher then starts anew and deletes `update`.
- Never touched, and refused in a package: `game` (except `game\dll`), `mods`, `run`, `build`, `installed`, `gamedata`, `game.dll`. Saves are in the
  user folder.
- The requests are made by Windows' own `curl.exe`. They name the repository and nothing else; GitHub sees the address they come from, as with
  any download. `NCAA_UPDATE_CHECK=0`: it asks only when **Check for updates** is pressed.
- Releases up to December 31, 2026 have no updater. Their players copy the new files over the old ones by hand once more.

## College Football Revamped

When setup is done, the launcher asks for `cfbr-v21.cfbrmod` (**FIND cfbr-v21.cfbrmod**). The file that the player picks is unpacked over the copy in
`game` at once (`setup_game.py --copy-only --cfbr <file>`, `tools/install_cfbr.py`). Revamped is then a part of the game files: a fixed row with a lock in the
launcher and in the game's list of mods. Mods on top of it work as before. We cannot ship the file (7.8 GB, and not ours), so the player brings it.

- It is not asked for when Revamped is there already: in the game files, or as a mod that is switched on. **Play without it** ends the asking
  (`without-cfbr=1` in `run\launcher.txt`); **Add College Football Revamped…** below **PLAY** stays. A package with the id `cfbr` that is opened on the **Mods**
  page goes the same way.
- Only the copy is written to, never the player's own folders. A player without the copy gets it first. The file's checksums are compared, and a game file is
  replaced only when its new version is whole.
- `game\built-in\files.txt` lists every file it put there, and `game\built-in\mod.json`, its own, is written last. Without that one the install was stopped: the
  launcher then shows **CONTINUE** instead of **PLAY**, and only the rest is unpacked.
- The texts for the game's program come from that `mod.json` (`ncaa_mods_words` in `game/mods.cpp`), so EA's `EBOOT.ELF` says CFP too. They are there with
  `NCAA_MODS=0` as well.
- Its two rosters go to `game\built-in\saves`. The launcher brings them to the saves once and deletes that folder.
- A newer version goes over the older one. What only the older one had is removed.
- It took 5 minutes on an external hard disk that held both the file and the game (January 2, 2027). It needs up to 4 GB of free space, because most of it takes the
  place of a file that is there.
- **Back to the original game:** choose the player's own disc and update folders again, then **Copy the game files here**. That copies them over it and takes out what is
  left of Revamped. Who has deleted them has no original any more: the copy was replaced.
- What goes then is known by size and date, or else by its checksum, because ASTra writes files anew. A file of Revamped that the player has changed is not
  deleted but moved to `game\set-aside\<time>`, which nothing reads. A newer version of Revamped does the same with what it no longer has.
- **Mods that ASTra installed** lie in these same files. Since 0.5.4 it notices that the launcher replaced them, and offers to install the mods again. 0.5.3 and older refuse
  every change to their mods then, so the mods have to be removed in ASTra first. That is still the advice before Revamped is taken out: nobody has tried that way with mods.
- **ASTra reads `files.txt`** (size, checksum, date, tab, name) since 0.5.4 to see that a file is as the launcher put it there. Its format and the dates of the files stay
  as they are, or ASTra has to change with them.
- Updating from an older release changes nothing for a player who has Revamped as a mod in `mods`. Installing it over the files switches that one off.

## Mods

The launcher's **Mods** page installs mods and puts them in order: [mods.md](mods.md). The release of December 31, 2026 had **Install mod** for the PS3
packages (`.pkg`) of mod installers instead, which made a whole second game folder, `installed`. That folder still works when the launcher's two
folders point to it. A `.pkg` becomes a mod with `tools\make_mod.py`.

## Which edition the files are

`check_setup.py` tells the original game from a copy with College Football Revamped (CFBR) in it, before setup copies anything and at every start of the
game (0.3 s, `--edition`). The launcher and the game's list of mods read the answer from `run\edition.txt`.

| Looked at | EA's | CFBR V21 |
|---|---|---|
| The five archives of the disc folder, by size | such as 84,098,472 bytes for `qkl_boot.ast` | 86,321,991 |
| `DLC\qkl_patch.ast.edat` of the update folder, by size | 485,321,104 | 522,919,520 |
| One text of `EBOOT.ELF` | BCS Rankings | CFP Rankings |

- **Put there by setup:** the folder `game\built-in` says so, and which version it is ([above](#college-football-revamped)). The sizes do not count then, because
  ASTra changes these files too. Only EA's five archives, put back by hand, make it the original again.
- **Original:** the launcher asks for CFBR after setup, as long as it is not installed.
- **CFBR:** it stays part of the game and stands in the list of mods with a lock. The mod is not needed. Other sizes with CFP in the program are
  another version of CFBR. With EA's program some menus keep saying BCS, and the answer says why.
- **One half each:** the disc folder from one and the update folder from the other. Setup stops before it copies anything and says which folder to
  choose. Tried in the game both ways: it starts, but the menus mix 2013 and CFBR, with pictures missing.
- **Anything else:** changed by another mod, and used as it is.

CFBR in the files cannot be switched off. Who wants the original game needs their own untouched copy of the disc and EA's update.

The patch archive: the game opens `DLC\qkl_patch.ast.edat` of the update folder (`dlc:\qkl_patch` in the program) and,
with that one there, never the disc folder's `qkl_patch.ast`, which a disc copy with CFBR need not have.
`check_setup.py` asks for either one, and only notes it when there is none.

## Made for the player's processor

The game is compiled for AVX2 and FMA when the PC's processor has them (Intel since 2013,
AMD since 2015); the arithmetic of its SPU code (sound, animation, crowds) is then about three times as fast, and a fused multiply-add
in its main code is one instruction in place of a library call, with the same results ([patches 0076 and 0077](upstream.md)).
Other processors get an SSE4.1 library from the same setup. So a `game.dll` from one PC may not run on an older one:
`game.dll.txt` ends in `avx2`, the launcher then asks for a new setup there, and `ncaa14.exe` says so instead of crashing.
`NCAA_CPU=sse41` before the setup makes a library for every processor.

## Building the launcher

Needs Rust for Windows x64 (MSVC) and the Visual Studio build tools. From the repository root:

```powershell
cargo build --locked --manifest-path launcher/Cargo.toml --target-dir build/launcher
```

Keep the launcher inside the project folder: it looks for `game.dll` beside `tools`, as in a release. Without one it offers SET UP. It keeps
the folders in `run/launcher.txt` and the output of the last start in `run/last-start.log`. Closing it leaves the game running and stops a setup.

## Making a release

```powershell
# our program without the game: configure as in tools\build_game.bat, plus -DNCAA_GAME_DLL=ON
python -I tools\make_release.py --host <that build folder> --out <new folder>
```

The script stops if it finds a game file, generated game code or a path of this PC in the package.

Build our program from scratch for it, with `cmake --build <that build folder> --clean-first`, and then test the files of the package itself. The
build tool goes by the dates of files: on January 1 a source file that was put back with its old date was not compiled again, and the package
nearly went out with a part that was only for measuring.

For development keep the one-program build: it has names for the profiler and one debugger target.
