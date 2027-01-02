# Make a mod with ASTra

[All pages](README.md)

[ASTra](https://github.com/LtCheeseburger/ASTra-Releases) is the editor for the game's files. This page shows how your change gets from ASTra into the recomp. What you can change, and how, is in [ASTra's wiki](https://github.com/LtCheeseburger/ASTra-Releases/blob/main/wiki/README.md).

You need ASTra 0.5.2 or newer, ModTest-Alpha-2 or newer, and College Football Revamped in the recomp's game files.

## What you have at the end

Your change is in one `.cfbrmod` file. It works in the recomp, you can share it, and your game files are the original ones again.

## Before you start

- The recomp is set up, and its game files are in its own folder `game`. If the launcher shows the button **Copy the game files here**, click it first. Otherwise ASTra changes your originals, or the files that RPCS3 uses.
- College Football Revamped is [installed over these game files](Play-with-College-Football-Revamped.md#install-it). If you chose **Play without it**, add Revamped before you use ASTra.
- Do [Your first change in the PS3 recomp](https://github.com/LtCheeseburger/ASTra-Releases/blob/main/wiki/Your-first-change-in-the-PS3-recomp.md) once. It shows how to open the recomp in ASTra, change a jersey, save and undo.

### Which files does ASTra show?

ASTra opens the recomp's folder `game`. It doesn't look into the folder `mods`.

| You play | Use ASTra? |
| --- | --- |
| Revamped, installed when the launcher asked for it | Yes. ASTra shows Revamped's files |
| Revamped as a mod in the folder `mods`, from an older release | First install `cfbr-v21.cfbrmod` again on the launcher's **Mods** page. It then goes over the game files |
| The original game | First [add Revamped](Play-with-College-Football-Revamped.md#install-it) |

## 1. Make the change

1. Close the game.
2. In ASTra, open the recomp and choose **Tools > Mods…**, then **My mod project**.
3. Click **New project…**, enter a name and your name, and click **Create**.
4. Close the window and change the game, for example [a texture](https://github.com/LtCheeseburger/ASTra-Releases/blob/main/wiki/Change-a-texture.md) or [a new uniform](https://github.com/LtCheeseburger/ASTra-Releases/blob/main/wiki/Make-a-new-uniform.md). Then save.

You can look at it in the game right away: click **PLAY**. Switch off mods that change the same file first, because a mod comes before the game's own files.

## 2. Export the mod

1. Choose **Tools > Mods…** again. The list shows what your mod replaces and adds.
2. Did you make new uniform parts? Click **Add changes…**, check the list and click **Add**.
3. Fill in the version and a description. Say there whether the mod needs Revamped, because the file doesn't say it by itself.
4. Click **Export mod…** and choose a place.

## 3. Put the game files back

Your change is now in the mod and in the folder `game`. Take it out of `game`, so that you can switch it off and see that the mod works on its own.

- A changed archive: click it in ASTra's list, then **File > Restore Latest Backup…**. This takes back one save.
- New uniform parts: [Undo it](https://github.com/LtCheeseburger/ASTra-Releases/blob/main/wiki/Add-a-uniform-part-to-the-PS3-recomp.md#undo-it) in ASTra's wiki.

Your project keeps the change, so you can go on with it later.

## 4. Play with it

1. In the launcher, click **Mods**, then **Install mod…**, and choose your file.
2. Click **INSTALL**, **Back** and **PLAY**.

For a uniform, choose **Exhibition** and your team, then press Triangle for **Change Uniform**. A new preset is at the end of the list, or right after the first one.

Changed it again? Export it again and install the new file. It takes the place of the old one.

## Good to know

- **A mod holds whole files.** If you change one texture of a jersey, the mod has the whole jersey. If another mod changes the same jersey, only the higher one counts.
- **Uniform lists are combined,** also with Revamped's.
- **A mod that was made from Revamped's files** can name parts that the original game doesn't have. The recomp leaves those parts out and says so on the **Mods** page.
- **Without ASTra:** you can also put the files in a folder and pack it with `tools\make_mod.py`. [How that works](../docs/mods.md#making-one).

## If it doesn't work

| What happens | What to do |
| --- | --- |
| ASTra doesn't show a uniform that you see in the game | It comes from a mod. See [Which files does ASTra show?](#which-files-does-astra-show) |
| The game shows your change even with the mod off | It is still in the folder `game`. Do part 3. |
| The game doesn't show your change | Another mod higher in the list has the same file. Move yours up. |
| The **Mods** page has a red line below your mod | It says which file was left out and why. [What the recomp leaves out](../docs/mods.md#what-is-left-out) |

## What has been tried

- Seen in the game on January 1, 2027: a mod that a test program made with ASTra's own code, with new helmets and presets. On top of Revamped it was checked for Buffalo, BYU and California, and on the original game for Buffalo.
- Not seen yet: a mod with a changed texture from ASTra, and the steps of this page done by hand from start to end. If you do them, please [tell us](https://github.com/LtCheeseburger/NCAAFootball14-PS3Recomp/issues) what you saw.

Next: [If something goes wrong](If-something-goes-wrong.md).
