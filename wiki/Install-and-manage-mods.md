# Install and manage mods

[All pages](README.md)

## What you have at the end

Mods are installed, and you switch them on and off as you like. Your game files aren't changed: each mod stays in a folder of its own, and the game takes the files from there.

## Install a mod

A mod is one file that ends in `.cfbrmod`.

1. Close the game.
2. In the launcher, click **Mods**, then **Install mod…**, and choose the file.
3. Read what the launcher says about it, then click **INSTALL**.
4. Click **Back**, then **PLAY**.

The mod is switched on right away. You don't need a new setup. You can also drop the file on `NCAA14-Launcher.exe` in File Explorer.

Saves that a mod brings, such as rosters, go to your saves. They stay there when you remove the mod.

## Switch mods on and off

**In the launcher:** click **Mods** and use the check boxes.

**In the game:** choose **Mods** in the main menu. Cross switches a mod on or off. Hold R2 and press up or down to move it. Circle leaves, and the game asks whether to start again. Your changes count from the next start.

To delete a mod, click **Remove** in the launcher, then **Delete it?**.

## Which mod wins

When two mods change the same file, the higher one in the list wins. The **Mods** page names the file. Use **Up** and **Down** to change the order.

- Put your own small mods above large ones such as College Football Revamped. A new mod goes there by itself.
- Uniform lists are combined. Two mods can both add a uniform to the same team.
- A file comes from one mod only. If two mods change different textures of the same jersey, you see only the higher one.

**Native Options** with a lock is always in the list. It is the recomp's own part of the menus: Mods, PC Settings and Exit Game.

## The launcher or ASTra?

[ASTra](https://github.com/LtCheeseburger/ASTra-Releases) opens the same `.cfbrmod` files. Use only one of the two for a mod:

| | In the launcher | In ASTra, **Tools > Mods…** |
| --- | --- | --- |
| For | The recomp | RPCS3 and a PS3 |
| Your game files | Stay as they are | Are changed. ASTra keeps the originals and can put them back |
| Whole game mods, such as Revamped | Yes | No |
| Two mods for the same jersey | The higher one counts | ASTra combines them if they change different textures |

Is a mod installed in ASTra for the recomp's files already? Remove it there first, then install the file in the launcher.

## If it doesn't work

| What happens | What to do |
| --- | --- |
| "Something is wrong with a mod. Mods says what." | Click **Mods**. The reason is in red below the mod. The game leaves out the files that it can't use and runs with the rest. |
| "This file is not a mod package (.cfbrmod)." | Is it a `.pkg`? [Turn it into a mod](Play-with-College-Football-Revamped.md#make-the-mod-from-the-installer) first. Is it an `.astramod`? Open its project in ASTra 0.5.2 or newer and export it again. |
| "The mod package is damaged. Download or copy it again." | Do that. |
| "This mod needs a newer version of this program." | [Update the recomp](Update-the-recomp.md). |
| "It is made for …, which is not switched on." | The mod builds on another one. Install that one and switch it on. |
| A mod was switched off by itself | The game didn't get to its main menu twice in a row, so the recomp switched the newest mods off. Ask the maker, or switch it on and try again. |
| A new uniform doesn't show | In Change Uniform, go through all presets. A new one is at the end of the list, or right after the first one. |

## What has been tried

Seen in the game: College Football Revamped with five more mods, a full game in a uniform that a mod added, three mods for the same team, new helmets from a mod that ASTra made, and broken mods that were left out.

Next: [Play with College Football Revamped](Play-with-College-Football-Revamped.md), or [make a mod with ASTra](Make-a-mod-with-ASTra.md).

For mod makers, the whole format: [Mods](../docs/mods.md).
