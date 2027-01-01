# Start here

NCAA Football 14 (PS3, BLUS31159, official v1.02) as a native Windows x64 program. The game's PowerPC and SPU code is translated to
C++ once, on the player's own PC, and runs on our code and a Direct3D 12 toolkit. People who want to play read the [README](README.md).

**What to do next** is in [docs/roadmap.md](docs/roadmap.md) and nowhere else. **How things work** is in [docs/README.md](docs/README.md), one
line per page. Pages in `docs/history/` are old plans and measurements: never take a task, a number or a status from them.

## Rules

1. No game files, decrypted programs, translated code, keys, captures or saves in the repository or a release. `inputs/`, `build/`, `run/` and
   `gamedata/` are ignored by Git for that reason.
2. The player's original game files are never written to.
3. EA's own function names stay in the local database. Write what a function does in our own words, with its address.
4. Publishing (a release, a push to `main`) happens only on the owner's word.
5. A new behaviour gets a switch to turn it off, and the old way is removed once a release has shipped with it.
6. "Works" means seen in the running game. Say so when something was only read from code or tested on recorded frames.

## Where things are

| Path | What |
|---|---|
| `game/` | Our program: start, crash reports, performance log, controllers, hooks. `game/dll/` is what `game.dll` needs around the translated code |
| `external/ps3recomp` | The toolkit: a PS3's system calls, graphics (`libs/video`), sound and SPU (`runtime/spu`). Somebody else's project with our changes in it: [docs/upstream.md](docs/upstream.md) explains each one |
| `launcher/` | The Rust launcher: setup, settings, saves, mod packages |
| `tools/` | Translate, build, test, measure and release. [tools/README.md](tools/README.md) groups them |
| `wiki/` | Step-by-step pages for players and mod makers, in the layout of [ASTra's wiki](https://github.com/LtCheeseburger/ASTra-Releases/blob/main/wiki/README.md) |
| `docs/` | Reference pages, `research/` for later work, `history/` for old plans |

How a build comes together: `EBOOT.ELF` → `lift_all.py` translates it → `ppu_hotfix.py` and `spu_hotfix.py` put our changes into the game's own
code → `ppu_rewrite.py` makes it faster → `build_game_dll.py` compiles it to `game.dll`. `ncaa14.exe` is built from `game/` and the toolkit and
holds no game code. [docs/setup-program.md](docs/setup-program.md) has the details.

## Commands

Run them in PowerShell from the repository root. Builds do not work from Git Bash.

| To | Run |
|---|---|
| See what is missing on this PC | `python -I tools\check_setup.py` |
| Translate the game (3 minutes) | `tools\lift_all.bat` |
| Build | `tools\build_game.bat` |
| Test, no game files needed | `python -I tools\run_tests.py` |
| Test the toolkit | `python -I tools\run_toolkit_tests.py` |
| Play | `tools\run_game.bat`, with `NCAA14_DISC` and `NCAA14_GAME` set |
| Time the renderer on recorded frames | `python -I tools\replay_bench.py` |
| Find a game function | `python -I tools\function_map.py search <word>` |

`test_reservation` needs the translated game. Every other test runs on a fresh copy.

## Before you change something

- **Files that make every player run setup again:** the scripts listed in `recipe()` in `tools/setup_game.py`, the toolkit's `tools/`,
  `runtime/spu` and `runtime/ppu`, and `game/dll/`. Even a changed comment counts. Collect such changes for one release
  ([CODE-2](docs/roadmap.md#code-2)).
- **The toolkit:** `external/ps3recomp` is an ordinary folder. Change it and commit, with a message that starts with `Toolkit:`, and add a section
  to [docs/upstream.md](docs/upstream.md). The first 127 changes were patch files: "patch 0083" in a page or a comment is the commit
  `git log --grep "Toolkit 0083"` finds.
- **The game's own code** is changed in `tools/ppu_hotfix.py`, never in the generated files: the next translation would undo it.
- **Graphics changes** are checked on recorded frames first: the original picture must come out the same, byte for byte.
- **Anything that can freeze or crash** needs ten starts in a row and one full game before a release.

## How work is kept

- One branch for one piece of work, started from `main` and named after the work: `mod-loader`, not a random name.
- Merge it when it is done and tested, then delete the branch and its working copy.
- Commit before you stop. Work that exists only in a folder gets lost.
- A button, a message or a step that changes is changed in `wiki/` too, in the same commit. Names there are the ones on the screen, in bold.
- The mod format is shared with ASTra, the owner's editor (`LtCheeseburger/ASTra-Releases`). A change to it, to the folder `game` or to `run\launcher.txt` needs ASTra's
  pages and code checked as well.
- A new finding goes into the page about that subject. A new page gets a line in [docs/README.md](docs/README.md).
- When a roadmap item is done, change it there in the same commit.
