# If something goes wrong

[All pages](README.md)

## Find the right page

| What doesn't work | Where to look |
| --- | --- |
| The setup, or the launcher says a file is wrong | [Set up the game](Set-up-the-game.md#if-it-doesnt-work) |
| Saves and rosters | [Bring in your saves](Bring-in-your-saves.md#if-it-doesnt-work) |
| Speed and picture | [Change the picture and the frame rate](Change-the-picture-and-the-frame-rate.md#if-it-doesnt-work) |
| A mod | [Install and manage mods](Install-and-manage-mods.md#if-it-doesnt-work) |
| A change from ASTra | [Make a mod with ASTra](Make-a-mod-with-ASTra.md#if-it-doesnt-work) |

## The game crashes or freezes

1. Switch off all mods and try again. Does it work now? Then switch them on one by one.
2. Check in the launcher whether there is a newer version: **Check for updates**.
3. Does it still happen? In the launcher, click **Crash reports** and take the newest text file. Then [open an issue](https://github.com/LtCheeseburger/NCAAFootball14-PS3Recomp/issues/new) with it.

### It stands still on a loading screen

Wait half a minute: the game then writes a report by itself, named `freeze-…`. Close the game, start it again and load your last save. Please send us the report. Stops like this are rare, and it says which part of the game stood still.

## The game is slow

Play at least one quarter, click **Performance logs** in the launcher and [send the newest file](https://github.com/LtCheeseburger/NCAAFootball14-PS3Recomp/issues/new?template=performance-log.yml). [What is in it](../docs/perf-test.md#what-is-in-the-log)

## What to send

| Problem | File |
| --- | --- |
| The setup stops | `build\setup.log`. It has the paths of your folders, so read it first. |
| A crash or a freeze | The text file from **Crash reports** |
| Slow or uneven | The newest file from **Performance logs** |

Also say which teams and which mode you played, which mods were on, and what you did just before.

**Don't send** `game.dll`, `EBOOT.ELF`, `.dmp` files or files of the game. They contain the game or parts of its memory.

A problem in ASTra itself goes to [ASTra's page](https://github.com/LtCheeseburger/ASTra-Releases/issues).
