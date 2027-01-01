# Loose file research

**Tried on January 1, 2027, and not used.** The folder `USRDIR` is set up and listed by the game at the start, and its priority can be raised in the
program's data (`0175A0EC`, from 1 to 1,000,000). Still, three packages that were put there as exact copies were never opened: the game read all three from
its archives, and the menu's from its cache `hdcache.ast`. Why is not known. Mods now replace files through the archives' lists of contents instead
([mods.md](../mods.md#how-it-works)). What follows is the research from before that test.

Researched on 2026-12-30 for v1.02. **Decision: do not unpack the game's archives.** Loose files would not make the game run better,
and mods do not need them. Nothing was built, and the game was never started with loose files. This page keeps what was found, because the
mod folder can use some of it.

## The short answer

| Question | Answer |
|---|---|
| Is it possible? | Yes, very likely. EA's own loose file mode is still in the program |
| Does it run better? | No. Frame rate does not depend on it, and loading would be the same or slower |
| Is it easier for mods? | Only the files a mod changes need to be loose, not all of them |
| Should we copy EA's folders? | Not for the whole game. The names are useful as a layout inside a mod folder |

## EA's loose file mode is still there

Read from the program's code, except where a run log is named.

- At the start the game opens its archives (`00408A1C`). Only when **none** of them opens does it set up 93 loose folders
  from a table at `01759998`. The choice is the branch at `00408C10`.
- When an archive opens, one loose folder is still set up: `USRDIR` itself, for `.ast` files only, with the lowest priority (1).
  Five run logs (`run68` to `run72`) confirm it: the game looks for `indexedassets.txt` in `USRDIR` and in each folder below it.
- Every source has a priority, and the highest one that has the file wins. The sorting was read in an older EA build of the same library,
  not step by step in this one.
- A file's key is made from its name in capitals (FNV-1a, 64 bit). A file without a known name can be called `__ASSET__` plus the 16 hex
  digits of its key; the code that reads this is at `00EC01B0`.
- `indexedassets.txt` is an optional list of a folder's files, probably so that the game need not scan the folder.

| Archive | Priority |
|---|--:|
| `qkl_patch` | 199 |
| `qkl_stream`, `qkl_cache` | 75 |
| `qkl_misc` | 20 |
| `qkl_interface` | 15 |
| `qkl_boot`, `qkl_fe2ig` | 10 |

EA's loose folders have priorities from 1 to 99, so the update archive would beat all of them. A mod folder needs more than 199.

## What unpacking would mean

Counted in the user's six archives (College Football Revamped, RPCS3-14600).

| | Files | Size |
|---|--:|--:|
| Archives today | 6 | 6.7 GB |
| Entries in them | 18,664 | 7.1 GB |
| Different keys | 12,785 | 5 to 6 GB |
| Packages opened as well, down to single textures | about 99,000 | about 14 GB |

- The last row is an estimate from 900 random entries. About half of the entries are packages, and nearly everything in a package is compressed.
- 5,642 keys are in more than one archive. The copies that lose on priority take about 1.6 GB.
- 8,189 of the 12,785 keys (64%) have a known name, from the program's text and OpenCFX Editor's name list. The others would be `__ASSET__` files.

EA's folders hold packages (`.ast`), not single textures. So even EA's layout is "one package per jersey", not "one picture per texture".

## Why it would not run better

**Reading is a small part of loading.** One stadium load makes 2,217 reads that take 3.7 to 3.8 s, while the stadium appears 103 to 105 s after
the first frame of a first start (`docs/loading-pauses.md` on branch `claude/eager-solomon-168d14`). Files are read while loading and streaming, not to draw a frame.

**Loose files are slower to open.** The same entries in the same random order, past Windows' cache, three rounds each:

| | One archive | Loose files |
|---|--:|--:|
| SSD, 600 entries, 155 MB, first round | 0.19 s | 2.38 s |
| SSD, later rounds | 0.14 and 0.14 s | 0.25 and 0.21 s |
| Hard disk, 110 entries, 27 MB | 0.90, 2.34 and 0.24 s | 4.89, 1.61 and 1.98 s |
| From memory, 600 entries | 17 ms | 40 ms |

The slow first round is probably the virus scanner checking each new file. The hard disk numbers vary a lot; only the direction counts.

**What could help a little** is storing packages without compression, so that the game need not unpack them. That works inside an archive too. How much
time the game spends on it was not measured.

## What the mod folder can use

This belongs to ASSET-3 in the 1.0 roadmap: archives stay as they are, and only changed files are loose.

1. Set up one more loose folder with a priority above 199, next to the archives. The game's own code then does the search.
2. Name files by their name or as `__ASSET__` plus key. Use EA's folder names below for order inside a mod.
3. A mod replaces a whole package. To replace one texture, our side probably has to rebuild its package from a folder; not checked.

**First test:** put an exact copy of one package in that folder and see in the log that it is the one read. Then a changed one.

**Not known:** whether the game works with no archives at all, whether files that are streamed (music, films, speech) work loose, and whether a
changed size is accepted everywhere.

## EA's folders

All 93, below `USRDIR`. A higher priority wins.

| Folder | Priority | File types |
|---|--:|---|
| `data\ps3\model` | 90 | rsf rsflist ast xml |
| `data\ps3\player` | 80 | rsf rsflist ast xml |
| `data\ps3\referee` | 80 | rsf rsflist ast xml |
| `data\ps3\primarychar\coach` | 80 | rsf rsflist ast xml |
| `data\ps3\primarychar\heroCommon` | 80 | rsf rsflist ast xml |
| `data\ps3\primarychar\herofemale` | 80 | rsf rsflist ast xml |
| `data\ps3\primarychar\heroband` | 80 | rsf rsflist ast xml |
| `data\ps3\primarychar\heromale` | 80 | rsf rsflist ast xml |
| `data\ps3\primarychar\heads\male` | 80 | rsf rsflist ast xml |
| `data\ps3\primarychar\heads\coach` | 80 | rsf rsflist ast xml |
| `data\ps3\primarychar\heads\hair` | 80 | rsf rsflist ast xml |
| `data\ps3\props` | 80 | rsf rsflist ast xml |
| `data\ps3\sets` | 80 | rsf rsflist ast xml |
| `data\ps3\primarychar\trainer` | 80 | rsf rsflist ast xml |
| `data\ps3\player\faces` | 78 | rsf rsflist ast xml |
| `data\ps3\cheerleader` | 78 | rsf rsflist ast xml |
| `data\ps3\cheerleader\faces` | 78 | rsf rsflist ast xml |
| `data\ps3\player\uniforms` | 78 | rsf rsflist ast xml |
| `data\ps3\cheerflags` | 77 | xml evt cba ast rsf rsflist |
| `data\ps3\3DUI` | 77 | rsf rsflist ast xml |
| `data\ps3\cluster` | 77 | xml evt cba ast rsf rsflist |
| `data\ps3\cluster\materials` | 77 | xml evt cba ast rsf rsflist |
| `data\common\cluster` | 77 | xml evt cba ast rsf rsflist |
| `data\common\cluster\stadiums` | 77 | xml |
| `data\common\tendencytrees` | 77 | xml |
| `data\ps3\secondary` | 77 | xml evt cba ast rsf rsflist |
| `data\ps3\audio` | 64 | ast bin csi dat ptc sbr sbs xml shst |
| `data\ps3\sound` | 65 | ast evt xml |
| `data\ps3\speech` | 64 | ast bin csi dat sbr sbs xml |
| `data\common\speech` | 64 | ast bin csi dat sbr sbs xml |
| `data\ps3\dynasty` | 65 | evt ast |
| `data\ps3\animscript` | 65 | xml evt cba ast rsf rsflist |
| `data\ps3\texture` | 60 | tga cube.dds dds p3s ddx xpr ast txt |
| `data\ps3\texture\flagTextures` | 57 | tga cube.dds dds p3s ddx xpr ast txt |
| `data\ps3\texture\dormTextures` | 57 | tga cube.dds dds p3s ddx xpr ast txt |
| `data\ps3\texture\field_common` | 61 | tga cube.dds dds p3s ddx xpr ast txt |
| `data\ps3\texture\lynx` | 61 | tga cube.dds dds p3s ddx xpr ast txt |
| `data\ps3\texture\custombowls` | 60 | tga cube.dds dds p3s ddx xpr ast txt |
| `data\ps3\texture\conferenceFieldLogos` | 60 | tga cube.dds dds p3s ddx xpr ast txt |
| `data\ps3\texture\logotext` | 60 | tga cube.dds dds p3s ddx xpr ast txt |
| `data\ps3\texture\ugc_textures` | 60 | xpr dds |
| `data\ps3\texture\bowlpatches` | 60 | tga cube.dds dds p3s ddx xpr ast txt |
| `data\ps3\shaders` | 10 | rnafx txt |
| `data\ps3\lighting\sphericalharmonics` | 45 | sha |
| `data\ps3\lighting\pus` | 45 | pus xml |
| `data\common\blending` | 45 | xml ble ast |
| `data\ps3\presentation` | 42 | evt |
| `data\common\database\playbooks` | 40 | db pdb ast |
| `data\common\database\playbooks\customplaybooks` | 40 | db pdb ast |
| `data\ps3\database\gamemodes` | 40 | db pdb ast |
| `data\common\animation\gameplay` | 40 | xml ast rsf cba |
| `data\common\animation\nis` | 40 | xml ast rsf cba |
| `data\common\adaptiveai` | 40 | xml |
| `data\common\realai` | 40 | def set |
| `data\common\tutorial` | 40 | xml |
| `data\ps3\memcard` | 40 | loc |
| `data\ps3\memcard` | 40 | png |
| `data\common` | 40 | xml |
| `data\ps3` | 40 | xml |
| `data\ps3\stadium` | 40 | xml ast |
| `data\ps3\camera` | 40 | ast |
| `data\ps3\vaults\Base` | 45 | ast |
| `data\ps3\vaults\NCAA` | 45 | ast |
| `data\ps3\vaults\Gameplay` | 45 | ast |
| `data\common\mixandmatch` | 77 | xml |
| `data\common\VignetteOverrides` | 77 | xml |
| `data\common\compositor` | 45 | xml |
| `data\common\legend\presentations` | 65 | xml |
| `data\common\legend` | 65 | xml |
| `data\common\bands` | 10 | bin |
| `data\common\vfx` | 45 | xml lnx |
| `data\ps3\interface` | 5 | ast xml |
| `data\ps3\uipreload` | 5 | pre ast |
| `data\ps3\FMV` | 4 | vp6 wmv mpv mjp flv |
| `data\ps3\FMV\tutorial` | 4 | vp6 wmv mpv mjp flv |
| `data\ps3\mascot` | 90 | rsf rsflist ast xml |
| `data\ps3\uniform` | 58 | tga cube.dds dds p3s ddx xpr ast txt |
| `data\ps3\gameplay` | 65 | evt |
| `data\ps3\characterlogic` | 65 | evt xml ast |
| `data\common\replays\standard` | 50 | rix xml |
| `data\common\replays\challenge` | 50 | rix xml |
| `data\common\replays\autophotos` | 50 | rix xml |
| `data\common\replays\montage` | 50 | rix xml |
| `data\common\replays\rtg` | 50 | rix xml |
| `data\common\replays\gamestory` | 50 | rix xml |
| `data\common\director` | 99 | ast |
| `data\common\vignettes` | 99 | ast |
| `data\common\LuaScripts` | 4 | lua xml |
| `data\common\banners` | 90 | ast xml |
| `data\common\scriptedscenes` | 99 | ast xml |
| `data\common\presentation` | 99 | ast xml |
| `data\common\gameface` | 90 | egm fim bin fg jpg xml ast |
| `data\common\gameconfig` | 1 | xml |

## A wrong name found on the way

`00ED10B8` is called `BigFileStorage::~BigFileStorage` in the names database. It really sets up a loose folder: it takes the path, the
priority and the file types. The rule that named it was a "likely" match.
