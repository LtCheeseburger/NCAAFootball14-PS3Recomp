# Mods

A mod is one file that ends in `.cfbrmod`. The launcher installs it on its **Mods** page, where mods are switched on and off, put in
order and removed. The player's game files are never changed: a mod stays in its own folder, and the game takes the files from there.

Built on January 1, 2027. A mod replaces whole files of the disc and of the update, or single files out of the game's archives, such
as one jersey. What it cannot do yet is at the end.

## For players

1. Launcher, **Mods**, **Install mod**, choose the `.cfbrmod` file.
2. It is switched on. Press **Back**, then **PLAY**.

If two mods change the same thing, the one lower in the list wins, and the page names the file. So put a jersey of your own below College
Football Revamped. Saves and rosters that a mod brings go to your saves;
they stay when the mod is removed.

## The folder `mods`

```
mods\
  mods.txt          one line per mod: "on cfbr" or "off cfbr". The last one in the list wins
  cfbr\
    mod.json
    assets\...                      single files out of the game's archives, by their names
    disc\PS3_GAME\USRDIR\...        files that take the place of the disc's, or are added to them
    update\USRDIR\DLC\...           the same for the installed v1.02 update
    saves\BLUS31159-...\...         saves; brought in once, when the mod is installed
```

### Single files: `assets`

The game finds each file in its archives by a number made from the file's name. The same number means the same file, whichever archive it is in.
So the name of a mod's file says what it replaces:

- `OREGON_JERSEY_2016_ANTHR_big.ast`: the file with this name. Capitals do not matter, and neither do folders inside `assets`.
- `__ASSET__EE63A75DD625FE64.ast`: the file with this number, for the many files whose names nobody knows.

It holds for the disc's archives, the update's archive, and uniforms that lie on their own in a folder of `USRDIR\DLC`, as most of Revamped's do.
The file is the whole package, as OpenCFX Editor saves it, and may be larger than the original. `tools\make_mod.py ... --game <folder game>`
says for each file which archive it replaces one in, or that the game has no file of that name.

**Who wins.** The mod lowest in the list that changes the file. A mod that brings whole archives, as Revamped does, counts for the
files that are different from the game's own in there, and not for the thousands that it only copied.

A folder that you put there yourself shows up in the launcher, switched off. So a mod can be worked on as a plain folder: change a
file, start the game again.

## `mod.json`

```json
{
  "format": 1,
  "game": "BLUS31159 01.02",
  "id": "cfbr",
  "name": "College Football Revamped",
  "version": "V21",
  "author": "College Football Revamped team"
}
```

`format`, `game`, `id` and `name` are needed. `id` is the folder's name: small letters, digits, `-` and dots. A package with a higher
`format` is refused with "needs a newer version", so new fields that change how a mod loads raise that number.

## Making one

`python -I tools\make_mod.py <folder or .pkg> --id ... --name ... --version ...` ([tools/make_mod.py](../tools/make_mod.py)) packs a folder
like the one above, or turns the PS3 package (`.pkg`) of a mod installer into a mod. The file is a plain ZIP, so any ZIP tool can make or open one; files
are stored without compression, because the game's archives are compressed already. Programs (`EBOOT.BIN`, `.self`, `.sprx`, `.elf`, `.dll`) are left out by
the tool and by the launcher: setup makes the PC program from the player's own `EBOOT.ELF`.

College Football Revamped V21 as a mod: 2,420 files, 7.8 GB, everything of `CFBR_PC_DISC_EASY_INSTALLER_V21.pkg` except its
`EBOOT.BIN`. That program differs from EA's in ten texts ([inputs.md](inputs.md#pinned-binary)). The three about the ranking are changed by our program for everybody
(`playoff_labels` in `game/main.cpp`, off with `NCAA_CFP_LABELS=0`); the other seven (AP, NY6 Bowl, QTR, AVG ATTENDANCE) are EA's words again.

## How it works

`game/mods.cpp` reads `mods.txt` and the folders once, before the game opens its first file. The toolkit has three places that turn
a name on the PS3 into a path on the PC (`sys_fs.c`, `cellFs.c`, `ppu_fs.cpp`); each asks the loader last (`ps3emu/vfs_layer.h`, [upstream.md](upstream.md)).

- A file that a mod has is opened from the mod's folder. Everything else is the game's own.
- A folder that a mod adds to is listed as one, in the order of the names, as Windows lists it. The game finds added content such as
  `DLC\UNIF016` this way.
- `DLC\qkl_patch.ast.edat` of a mod gets its decrypted copy (`.dec`) beside it, in the mod's folder. So switching a mod on or off does not
  make the game decrypt again.
- What the game writes to a file that a mod brings is written in the mod's folder.
- A single file: when the game reads an archive's list of contents, the loader gives it a list in which that entry points behind the end of the
  archive, and serves the mod's file there. The archive on the disk stays as it is. The log says `qkl_boot.ast: 3 files come from mods`.
- **The game's cache.** The game copies 64 common files, the main menu's scripts among them, into `USRDIR\hdcache\hdcache.ast` and then reads them
  only from there. The cache is a copy of one package in `qkl_interface.ast` (number `5E565F6AAF17EB99`). Copies would outlive their mod, so each list
  of mods has a cache of its own in `mods\.cache`. Revamped brings a finished one, which is used as it is. When a mod replaces a file that belongs in
  the cache, the loader puts that file into a copy of it at the first start with that list, and gives the game the same package in `qkl_interface.ast` at
  every start. Both are needed: with a changed cache alone, the game made it again from the archive and the mod's file was gone.
- The update archive of a mod is unpacked when the game first opens it, because the key for it comes from the game. At that first start the loader does
  not know yet what the archive changes, so a single file of an earlier mod may still win over it. The log says so, and the next start is right.
- The list of shaders to prepare is read from the mod's `qkl_boot.ast` too (`game/shader_programs.cpp`).
- Crash reports and performance logs name the mods that are on.
- Off: no mod switched on, or `NCAA_MODS=0`. Then the loader is not in the way at all.

Seen in the running game on January 1, 2027: a menu package with moved tiles, on the original game and with Revamped. A script added to the
main menu, which the game reads from its cache, with Revamped, on the first start and on later ones. Tested on made-up files only: a
uniform in a DLC folder, and a mod below Revamped.

Only `ppu_fs.cpp`'s folder listing knows about mods. The game lists folders in no other way.

## Not yet

- **One picture inside a package.** A mod replaces a whole package, such as a jersey with all its textures: [ASSET-5](roadmap.md#asset-5).
- **New files.** A file whose name the game does not have is never asked for. New uniforms go into a folder of their own under `update\USRDIR\DLC`.
- **Changing mods while the game runs.** The list is read at the start.
- **Code mods** (`.dll`) and changes to single rows of data: [CODE-3](roadmap.md#code-3), [ASSET-6](roadmap.md#asset-6).
- **Settings of a mod**, needed other mods, and saves that remember their mods: [ASSET-9](roadmap.md#asset-9).
