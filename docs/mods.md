# Mods

This page is for people who make mods or work on the loader. The steps for players are in the wiki: [install and manage mods](../wiki/Install-and-manage-mods.md),
[make a mod with ASTra](../wiki/Make-a-mod-with-ASTra.md).

A mod is one file that ends in `.cfbrmod`. The launcher installs it on its **Mods** page, where mods are switched on and off, put in
order and removed. The player's game files are never changed: a mod stays in its own folder, and the game takes the files from there.

Built on January 1, 2027. A mod replaces whole files of the disc and of the update, or single files out of the game's archives, such
as one jersey. What it cannot do yet is at the end.

## For players

1. Launcher, **Mods**, **Install mod**, choose the `.cfbrmod` file.
2. It is switched on. Press **Back**, then **PLAY**.

If two mods change the same thing, the one higher in the list wins, and the page names the file. So put a jersey of your own above College
Football Revamped. A new mod goes to the top by itself, and one that brings whole archives, as Revamped does, to the bottom. The game has the same
list: **Mods** on the main menu. Saves and rosters that a mod brings go to your saves; they stay when the mod is removed.

If something is wrong with a mod, the launcher says so under **PLAY**, and the **Mods** page and the Mods screen say what. The game leaves out the files that
it could not use and runs with the rest. If it does not get to its main menu twice in a row, the next start switches off the mods that are new since it last
did, or all of them if none is new ([the safe start](#the-safe-start)).

## The folder `mods`

```
mods\
  mods.txt          one line per mod: "on cfbr" or "off cfbr". The last one wins; the lists on screen show it on top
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
The file is the whole package, as [ASTra](https://github.com/LtCheeseburger/ASTra-Releases) writes it into a mod, and may be larger than the original. `tools\make_mod.py ... --game <folder game>`
says for each file which archive it replaces one in, or that it is new.

**New files.** A file whose name the game has nowhere is added to the game's files. It is used once something asks for it by that name: a list of uniform
parts such as `MONTAN_MixAndMatch.xml`, or a jersey that a changed list names. It can be a package (it begins with `BGFA`) or XML (it begins with `<?xml`).
Anything else is left out ([what is left out](#what-is-left-out)).

**Who wins.** The mod highest in the list that changes the file. A mod that brings whole archives, as Revamped does, counts for the
files that are different from the game's own in there, and not for the thousands that it only copied. Lists of uniform parts are the exception: they are
[put together](#a-new-uniform-with-a-preset-of-its-own).

A folder that you put there yourself shows up in the launcher, switched off. So a mod can be worked on as a plain folder: change a
file, start the game again.

## A new uniform with a preset of its own

Each team has a list of its uniform parts, `<TEAM>_MixAndMatch`, such as `ALBAMA_MixAndMatch.xml`. It names the presets (`officialType`), and for each
part its file (`bigfile`), the 3D model in that file (`scene`) and the presets that wear it (`official`). A mod with a new uniform brings the files of the
new parts, and the preset in one of two ways:

```
night-uniform\
  mod.json
  assets\
    ALBAMA_JERSEY_2027_NIGHT_big.ast        the new parts, each under a name that the game does not have yet
    ALBAMA_HELMET_2027_NIGHT_big.ast
    ALBAMA_MixAndMatch.xml                  way 1: the team's whole list, with the preset and its parts added
    ALBAMA_Pack_Night_MixAndMatch.xml       way 2: a list of its own, with only the new preset and the parts that it wears
```

Way 2 is the better one: it is short, and it fits the original game and Revamped alike. Any name between `_Pack` and `_MixAndMatch` will do.

```xml
<?xml version="1.0" ?><root>
  <partType name="jersey"/>
  <partType name="helmet"/>
  <officialType name="Night"/>
  <part name="Night" shade="dark" type="jersey">
    <bigfile name="ALBAMA_JERSEY_2027_NIGHT_big"/>
    <scene name="ALBAMA_JERSEY_2027_NIGHT"/>
    <!-- the other lines of a jersey, as the team's own list has them -->
    <official name="Night"/>
  </part>
  <part name="Crimson" type="helmet">
    <!-- a part that the team has already, worn by the new preset too -->
    <bigfile name="ALBAMA_helmet_2007_red_big"/>
    <scene name="ALBAMA_HELMET_2007_RED"/>
    <official name="Night"/>
  </part>
</root>
```

- **Several mods for one team work together.** The loader works out what each mod changed in the list and puts that into the list that the game would read
  without it: the game's own, or Revamped's. All presets are there, whatever the order of the mods. If two change the same preset, the higher one wins. A list
  of its own that names a preset of the team, such as `Home`, changes only the kinds of parts that it has.
- **`scene` has to be the name of the 3D model inside the file.** Somebody who copies a jersey of another team under a new name has to write that model's name
  there. The game waits for ever for a model that is not in the file: the player on the screen does not change any more (seen in the running game). The
  loader leaves such a part out and says so.
- The team's first preset stays the first. Change Uniform opens with its name, over the home uniform.
- The game itself reads extra lists only as `_Pack0_` to `_Pack9_`, and only when it found a folder of uniforms in `USRDIR\DLC` (`0x00057DB0`). The original game
  has none. So the loader puts every extra list into the team's own one. The result lies in `mods\.cache\lists`, for a look.
- `NCAA_MOD_MERGE=0` turns this off: then the highest mod's list is used as it is.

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

A mod that goes on top of another one says so with `"needs": ["cfbr"]`, the ids of those mods. If one is not switched on, the launcher says it before the
install, and the Mods page after the next start. The mod is used all the same.

`format`, `game`, `id` and `name` are needed. `id` is the folder's name: small letters, digits, `-` and dots. A package with a higher
`format` is refused with "needs a newer version", so new fields that change how a mod loads raise that number.

## Making one

There are two ways, and both write the same kind of file.

**With ASTra**, the editor for the game's files (0.5.2 or newer): change the game in it, then **Tools > Mods…**, **My mod project**, **Export mod…**. The steps are in the
[wiki](../wiki/Make-a-mod-with-ASTra.md). What is in such a file:

- `assets` only, whole files: for one changed texture of a jersey, the whole jersey. A file whose name ASTra does not know is called `__ASSET__<number>.ast`.
- New parts and presets as an extra list, `<TEAM>_Pack_<project>_MixAndMatch.xml` ([way 2](#a-new-uniform-with-a-preset-of-its-own)). For teams whose whole list lies in a
  DLC folder, as Revamped's BYU, it brings that list, `<TEAM>_Pack0_MixAndMatch.XML`.
- No `needs`: the maker has to say in the description that a mod was made from Revamped's files. Parts that the player's game does not have are [left out](#what-is-left-out).

ASTra also installs `.cfbrmod` files, by changing the game files, for RPCS3 and the PS3. It takes single files only: no whole archives, `texts` or saves. Two mods that change
different textures of one jersey are combined there. Here the higher one counts. Its older `.astramod` files are not for this loader: export the project again.

**With our tool**, from a folder or a PS3 package: `python -I tools\make_mod.py <folder or .pkg> --id ... --name ... --version ...` ([tools/make_mod.py](../tools/make_mod.py)) packs a folder
like the one above, or turns the PS3 package (`.pkg`) of a mod installer into a mod. The file is a plain ZIP, so any ZIP tool can make or open one; files
are stored without compression, because the game's archives are compressed already. Programs (`EBOOT.BIN`, `.self`, `.sprx`, `.elf`, `.dll`) are left out by
the tool and by the launcher: setup makes the PC program from the player's own `EBOOT.ELF`.

The tool does the same checks as the game, and packs nothing when there is a file that the game would leave out. `--game <folder game>` lets it look each
file up, and the files that a list names. For a mod on top of another one: `--game game --game mods\cfbr --needs cfbr`.

College Football Revamped V21 as a mod: 2,420 files, 7.8 GB, everything of `CFBR_PC_DISC_EASY_INSTALLER_V21.pkg` except its
`EBOOT.BIN`. A player who has that installer makes the mod from it in about 6 minutes. That program differs from EA's in ten texts ([inputs.md](inputs.md#pinned-binary)): CFP Rankings for BCS Rankings, NY6 Bowl, AP and others. The mod
brings them as [words](#words-in-the-program) (`--texts tools\cfbr_v21_texts.json`), so they are there with the mod and gone without it.
The launcher puts it over the copy of the game files and not into `mods`: it is then always on ([how](setup-program.md#college-football-revamped)). In the
folder `mods`, where releases up to January 1, 2027 put it, it keeps working as a mod that can be switched off.

## Words in the program

Some texts are not in a file but in the game's program. A mod lists those it changes in `mod.json`. No DLL is needed for that.

```json
"texts": [ { "at": "0x01760F44", "from": "BCS Rankings", "to": "CFP Rankings" } ]
```

`at` is the address in the v1.02 program, `from` the whole text there, and `to` may not be longer. An entry that does not fit is left out, and the log says how many
were changed. The later mod wins here too.

## What is left out

The game trusts its files. One that is cut off can crash it, and one without the right 3D model lets it wait for ever. So the loader looks at every mod before the
game does:

| What | Then |
|---|---|
| A whole archive (`qkl_*.ast`) is cut off or damaged | the mod is not used at all: half of it would be worse than none |
| A single file is empty, cut off, encrypted with another key, or of another kind (package, text, tables) than the one it replaces | the game's own file is used |
| A single file is without a 3D model that the replaced one has, and no mod's list names one that it has | the game's own file is used |
| A new file is neither a package nor XML | it is left out |
| A list names a file that is nowhere, or a 3D model that is not in the file | that part is left out, and then a preset without a jersey |

`mods\.cache\report.txt` has the reasons, one line each: the id, `ok`, `info` or `bad`, and the text. The launcher and the Mods screen read it. EA's and Revamped's
own archives and lists pass these checks, apart from Revamped's two lists without an end tag, which the loader mends. `NCAA_MOD_CHECK=0` turns the checks off.

## The safe start

Each start with mods writes their ids to `mods\.cache\start.txt`, and the main menu takes that file away again. If it is still there after two starts in a row, the
next one switches off the mods that are not in `good.txt`, the list of the last start that worked. If all of them are in it, it switches all off. Closing the
window in the first three minutes does not count, unless the picture stood still. Only `mods.txt` changes, so the mod can be switched on again.
`NCAA_SAFE_START=0`: never.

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
- A new file: the update archive, which the game asks first, gets one more entry for it. The longer list has no room at its place, so it lies behind the
  end too, and the archive's head names that place. The entry has the type that EA's archives give such a file: `E5D2C257` for a package, `D9B6E58F` for
  XML. All five archives of the disc are read for this, because a file counts as new only if none of them has it. The log says `19 of them are new to the game`.
- **The game's cache is off.** On the PS3 the game copies 64 common files, the main menu's scripts among them, from the slow disc to the hard
  disk (`USRDIR\hdcache\hdcache.ast`) and then reads them only from there. Here both are the same disk, and the copies would outlive the mod that
  they came from. The game has a switch of its own: this function (`0x00406AC8`) does nothing when byte `0x13E` of the cache's object is set, as
  EA's function at `0x004179C0` does. `no_disk_cache` in `game/main.cpp` sets it while the first videos play. The start takes as long as before (29 seconds to
  the main menu). `NCAA_HDCACHE=1` brings the cache back; then a mod's single files that belong in it do not show.
- The update archive of a mod is unpacked at the first start with it. The key is the one that the game gives the system for such files. The loader needs it
  earlier and reads it where the game has it, in the player's own program (`0x01C80259`). Revamped's 522 MB take 6 seconds.
- Mods' files lie behind the end of an archive. Revamped's largest one has 3.6 GB, and the places in it are numbers of 4 bytes. If the files of mods go beyond
  4 GB, the loader writes that list with 5 bytes for each place, which the game reads as well (`0x00EAD050`).
- Folders can have names in any language: `game/ncaa14.manifest` makes the program use UTF-8 (Windows 10 from 1903 on).
- The list of shaders to prepare is read from the mod's `qkl_boot.ast` too (`game/shader_programs.cpp`).
- Crash reports and performance logs name the mods that are on, and the last eight files of mods that the game read.
- Off: no mod switched on, or `NCAA_MODS=0`. Then the loader is not in the way at all.

Seen in the running game on January 1, 2027: a menu package with moved tiles, on the original game and with Revamped. The same program and the same game folder
as the plain original game and, after a restart from the Mods screen, as Revamped, and back. A mod with three single
files on top of Revamped, without the game's cache. New files: Revamped brings 19 lists of uniform parts that the original game does not have, such as
`MONTAN_MixAndMatch`, for FCS teams that somebody puts into the game by changing its team table. As single files they work like in Revamped's own archive: with Alabama's
short name changed to `MONTAN` in a test mod, Change Uniform shows Montana's uniforms. In a DLC folder the game does not find such a list, neither as
`.xml.edat` nor as `.ast.edat`. Tested on made-up files only: a
uniform in a DLC folder, and a mod below Revamped.

Later that day, in the running game:

- A whole match with the full Revamped mod, played by the computer: Mississippi State at Alabama, two-minute quarters and overtime. 81,000 pictures, no fault, one
  pause over a quarter second after the loading.
- Three mods with a new preset for Alabama each, two with the whole list and one with a list of its own, together with two broken mods, on Revamped and on
  the original game: all three presets with their jerseys, and nothing of the broken ones.
- A mod of 1 GB, which puts Alabama's home jersey behind 4 GB.
- Two starts cut off before the main menu: the third switched the new mod off and said so.
- A full game in a uniform that a mod added: Tennessee at Alabama, with Alabama in a yellow jersey and a preset of its own, on top of the full Revamped mod and four more
  mods. The numbers on the jerseys are right, and the game went back to the main menu afterwards.

All of it from folders with German and Japanese letters in their names.

- A mod that ASTra 0.5.2's own code wrote in its tests, with a new helmet and a new preset for four teams, on top of Revamped: Buffalo, BYU and California have the preset
  `Mod Test` with the new helmet, and their other presets are still there. Chattanooga is not in the team list, so it was not looked at.
  The same mod on the original game: Buffalo's preset shows the new helmet, and the parts that only Revamped has were left out, each with a reason.

Only `ppu_fs.cpp`'s folder listing knows about mods. The game lists folders in no other way.

## Not yet

- **One picture inside a package.** A mod replaces a whole package, such as a jersey with all its textures: [ASSET-5](roadmap.md#asset-5).
- **ASTra and the folder `mods`.** ASTra needs Revamped in the game files (the owner's decision of January 2, 2027). It opens `game\disc` and `game\dev_hdd0`. It does not show what the mods bring, so Revamped's own files cannot be changed there while
  Revamped is a mod. A copy of an RPCS3 folder with Revamped in it can.
- **Changing mods while the game runs.** The list is read at the start. The [Mods screen](menus.md#the-mods-screen) starts the game again by itself.
- **Code mods** (`.dll`) and changes to single rows of data: [CODE-3](roadmap.md#code-3), [ASSET-6](roadmap.md#asset-6).
- **Settings of a mod**, and saves that remember their mods: [ASSET-9](roadmap.md#asset-9).
