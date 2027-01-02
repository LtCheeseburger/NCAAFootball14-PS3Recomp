# Our entries in the game's menus

The main menu has two tiles of ours, **Mods** and **Quit**, and the Settings menu has **PC Settings**. `NCAA_MENUS=0` leaves the menus as they are.

Seen in the running game on January 1, 2027, on the original game and with CFBR V21: the tiles in their places, Quit (then called Exit Game) with its question (Cancel, asked again,
and the game closing after it), the Mods screen with a restart from it, and PC Settings with changes that show at once, its reset, and a restart into 1080p.
Ten starts in a row with CFBR V21 all reached the main menu and the Mods screen.
Not tried: a dynasty's own recruiting board after the Mods screen was open, and a match after a change in PC Settings.

## The pictures on the tiles

A tile shows a picture by its number (`CustomArtData.value`), and its offset counts from the middle of the tile. EA's pictures are one file, number `0x7C5020A4516D2CA3`, in `qkl_interface.ast` and
`qkl_fe2ig.ast`: an archive with 116 DXT5 pictures of mostly 256 by 256. The number of a picture is the lower half of its file's number there. The names are in `MenuImageEnums`, the highest is 1305.

- **Quit** has EA's own arrow from the pause menu (604) on a red tile.
- **Mods** has a picture of ours, `game/menus/mods.png`. `tools/menu_picture.py` makes `game/menus/picture.inc` from it, which is compiled into the program. At every start the loader (`add_picture` in
  `game/mods.cpp`) puts it into a copy of EA's file, or of a mod's, as number 2000. When that fails, the tile has EA's two gears.
- **The set that the game uses is the one in the update archive,** `qkl_patch.ast.edat`, which it asks first: EA's update has a newer one than the disc, and
  Revamped has its own there. The archive is encrypted, and unpacking it takes up to a minute on a slow disk, before there is a window. So `from_update` puts
  our picture into that set when the game has just opened the archive, and does the same for the menus' classes if a mod has them there. Until January 2, 2027
  the tiles had the disc's pictures, with Revamped too.

Seen on January 1, 2027, on the original game and with CFBR V21. EA's script language has no `Number()`: a text with digits from `recomp.Ask` stays a text.

## The Mods screen

It is EA's recruiting board with our mods as its rows: the order on the left, a box with a check mark for on, and the text of the selected mod on the right, or what
is wrong with it ([what is left out](mods.md#what-is-left-out)). The one higher up wins. Cross switches, R2 and then up and down moves, Circle leaves. After a change it asks whether to start the game again; that takes about half a minute
with CFBR. "Later" keeps the change for the next start.

- The board's picture asks for its script when it starts (`MakeLogicModifier`). `recomp.ShowMods` opens the board with a mark, and the changed
  `BaseScreen.BaseInit` gives a board with that mark our script (`recomp.MakeBoard`). A dynasty's board has no mark and keeps its own.
- The last row is **Native Options** with a lock: our own entries in the menus. It is not a mod on the disk but part of `ncaa14.exe`, so setup has nothing to
  install, it always fits the program, and nobody can remove it. It cannot be switched or moved. The launcher shows the same row.
- Above it stands College Football Revamped with a lock when it is part of the game files
  ([setup-program.md](setup-program.md#college-football-revamped)). Seen in the game on January 2, 2027, after an install from the launcher.
- The list is the program's (`ncaa_mods_list`). The script asks: `mods`, `mods-on`, `mod` (name, on, version, about), `mod-switch`, `mod-move`, `mods-done`, `restart`.
- To restart, the program ends with exit code 75, and `tools/run_game.bat` starts itself again.

## PC Settings

EA's System Settings screen with four pages of ours: Display, Graphics, Picture and Performance. They have the launcher's options, and both use the same two files,
`run\picture.txt` and `run\performance.txt` (`NCAA_OPTIONS` names another folder). The list is `game/menus/options.inc`; a test of the launcher fails when its
own list says something else. What a file does not name is the original, as in the program.

- At once: brightness, contrast, color, HDR white and upscaling (when the picture goes through our output pass, which it does with more than 60 pictures a second,
  a higher resolution or a full screen start), edge smoothing, sharpening, glow, light flares, background blur, contact shadows, full screen.
  `rsx_d3d12_backend_option` takes them ([upstream.md](upstream.md#picture-options-that-change-while-the-title-runs)).
- After a new start: all others. Circle saves, and asks for the start only when one of these changed and is not what the game runs with.
- Square resets the page to the original PS3 picture, after EA's own question.
- A variable that is set by hand wins over the file, so the screen can then show another value than the running one.

How the screen gets them: `recomp.MakeSettings` makes EA's own script for the screen and replaces the function that fills in its pages. A page is EA's list of
settings (`FRONTENDPANEL_USERSETTINGS`), which takes its rows, their choices and what to do after a change from functions in `SettingsInitParams`; ours ask the
program (`settings`, `settings-page`, `setting`, `setting-choice`, `setting-set`, `settings-done`). EA's slider draws nothing above 100, so `recomp.LongBar`
changes its bar.

## How it works

The menus are Flash movies in EA's APT format. The movie with the classes that all menus share is file `F0C44154BECCA876`. CFBR V21 does
not change it, so one way fits both.

1. `game/menus/menus.as` is our script. `tools/menu_script.py` translates it to `game/menus/menus.inc`, which is compiled into the program.
   Run it after each change; `--check` says whether the result is up to date.
2. At every start `add_menus()` in `game/mods.cpp` takes that file as the player has it (a mod's, or the game's), `game/menus.cpp` puts our
   script at the end of its first picture, and the mod loader serves the result from `mods\.cache\menus-<number>.ast`. Nothing of EA's is in
   the program or in a release, and the player's files stay as they are. The game's own copies of such files are switched off:
   [mods.md](mods.md#how-it-works).
3. The script changes classes of the game that are already there. The main menu's list of tiles is
   `FEMainMenuProvider._GetMainMenuDataProvider`; ours calls the old one and adds two tiles. The layout has nine places, so
   `SlotLayout._GetSlotForIndex` adds a place when a tile has none. The Settings menu is the same with `_GetSettingsDataProvider` and thirteen places.

A file that does not look as expected is left alone, and the log says so.

## How a menu reaches the program

`recomp.Ask(what, a, b)` in the script calls `GameTelemetryEventLongString`, which the game has for its old usage statistics, with
`"recomp"` as the first text. `command()` in `game/menus.cpp` does what is asked and answers with a text of up to 1,775 characters.

The code of that call is at `0x008A2814`. A function of ours registered for that address never runs: the code in `game.dll` finds the
game's functions through a list of its own and asks the program only for an address that is not in it. So `ncaa_menus_link()` changes the
address that the game keeps for the call, at `0x01C18B30`, to one where no function begins.

Quit does the same as closing the window: it tells the game, and waits until saves are written. Then Windows ends the program, whatever its parts still wait for
([upstream.md](upstream.md#closing-the-program-cannot-hang)).

## The script language

A small part of ActionScript: functions, `if`, `for`, `while`, objects, lists, texts and numbers. `var` only inside a function. A function
inside a function cannot see the outer one's variables, and only functions of an object or global ones can be called. For a button's
action use `recomp.OnPress(function)`. The game does not tell capitals from small letters in a name: `recomp.popup = ...` also replaces
`recomp.Popup`. The translator refuses two such names.
Our script may be in a file only once: two of them call each other without end, and the game crashes. A mod made from a file in `mods\.cache` already has one, so
`add()` in `game/menus.cpp` leaves that one out. `tools/test_menus.py` checks it, and a mod made that way was seen working.
