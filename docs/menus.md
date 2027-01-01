# Our entries in the game's menus

The main menu has two tiles of ours: **Mods** and **Exit Game**. `NCAA_MENUS=0` leaves the menus as they are.

Seen in the running game with CFBR V21: both tiles in their places, Exit Game with its question, and the game closing after it. The
Mods tile has no screen yet. Not tried: the original game without a mod.

## How it works

The menus are Flash movies in EA's APT format. The movie with the classes that all menus share is file `F0C44154BECCA876`. CFBR V21 does
not change it, so one way fits both.

1. `game/menus/menus.as` is our script. `tools/menu_script.py` translates it to `game/menus/menus.inc`, which is compiled into the program.
   Run it after each change; `--check` says whether the result is up to date.
2. At every start `add_menus()` in `game/mods.cpp` takes that file as the player has it (a mod's, or the game's), `game/menus.cpp` puts our
   script at the end of its first picture, and the mod loader serves the result from `mods\.cache\menus-<number>.ast`. Nothing of EA's is in
   the program or in a release, and the player's files stay as they are. The game keeps its own copy of the file in its cache:
   [mods.md](mods.md) says how that copy is replaced.
3. The script changes classes of the game that are already there. The main menu's list of tiles is
   `FEMainMenuProvider._GetMainMenuDataProvider`; ours calls the old one and adds two tiles. The layout has nine places, so
   `SlotLayout._GetSlotForIndex` adds a place when a tile has none.

A file that does not look as expected is left alone, and the log says so.

## How a menu reaches the program

`recomp.Ask(what, a, b)` in the script calls `GameTelemetryEventLongString`, which the game has for its old usage statistics, with
`"recomp"` as the first text. `command()` in `game/menus.cpp` does what is asked and answers with a text of up to 1,775 characters.

The code of that call is at `0x008A2814`. A function of ours registered for that address never runs: the code in `game.dll` finds the
game's functions through a list of its own and asks the program only for an address that is not in it. So `ncaa_menus_link()` changes the
address that the game keeps for the call, at `0x01C18B30`, to one where no function begins.

Exit Game does the same as closing the window: it tells the game, and waits until saves are written.

## The script language

A small part of ActionScript: functions, `if`, `for`, `while`, objects, lists, texts and numbers. `var` only inside a function. A function
inside a function cannot see the outer one's variables, and only functions of an object or global ones can be called. For a button's
action use `recomp.OnPress(function)`.
