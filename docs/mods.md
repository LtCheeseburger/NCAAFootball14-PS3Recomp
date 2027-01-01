# Mods

A mod is one file that ends in `.cfbrmod`. The launcher installs it on its **Mods** page, where mods are switched on and off, put in
order and removed. The player's game files are never changed: a mod stays in its own folder, and the game takes the files from there.

Built on January 1, 2027. It replaces whole files of the disc and of the update. What it cannot do yet is at the end.

## For players

1. Launcher, **Mods**, **Install mod**, choose the `.cfbrmod` file.
2. It is switched on. Press **Back**, then **PLAY**.

If two mods bring the same file, the one lower in the list wins, and the page says so. Saves and rosters that a mod brings go to your saves;
they stay when the mod is removed.

## The folder `mods`

```
mods\
  mods.txt          one line per mod: "on cfbr" or "off cfbr". The last one in the list wins
  cfbr\
    mod.json
    disc\PS3_GAME\USRDIR\...        files that take the place of the disc's, or are added to them
    update\USRDIR\DLC\...           the same for the installed v1.02 update
    saves\BLUS31159-...\...         saves; brought in once, when the mod is installed
```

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

College Football Revamped V21 as a mod: 2,451 files, 7.8 GB, everything of `CFBR_PC_DISC_EASY_INSTALLER_V21.pkg` except its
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
- The list of shaders to prepare is read from the mod's `qkl_boot.ast` too (`game/shader_programs.cpp`).
- Crash reports and performance logs name the mods that are on.
- Off: no mod switched on, or `NCAA_MODS=0`. Then the loader is not in the way at all.

Only `ppu_fs.cpp`'s folder listing knows about mods. The game lists folders in no other way.

## Not yet

- **One file inside an archive.** Nearly everything is inside six large archives, and a mod that changes one helmet has to bring the whole archive. So
  two mods that change the same archive do not add up; the lower one wins. This is [ASSET-3](roadmap.md#asset-3).
- **Code mods** (`.dll`) and changes to single rows of data: [CODE-3](roadmap.md#code-3), [ASSET-6](roadmap.md#asset-6).
- **Settings of a mod**, needed other mods, and saves that remember their mods: [ASSET-9](roadmap.md#asset-9).
