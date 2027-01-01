# Play with College Football Revamped

[All pages](README.md)

## What you have at the end

College Football Revamped V21 runs in the recomp. There are two ways. The launcher sees by itself which one you have.

| Your game files | What to do |
| --- | --- |
| The original disc and EA's update | Set up with them, then install Revamped as a mod. You can switch it off again. |
| Revamped is in them already, as people use it in RPCS3 | Set up with them as they are. Revamped is a fixed part of your game, and you don't need the mod. |

Choose both folders from the same kind. Setup stops if the disc folder is the original and the update folder is from Revamped, or the other way around.

Do you want to switch Revamped off sometimes, but it is in your files? Then you need your own unchanged copy of the disc and EA's update.

## V21 already runs in your RPCS3

1. In File Explorer, open `dev_hdd0\game\BLUS31159\USRDIR` in your RPCS3 folder and copy `EBOOT.BIN` to another folder.
2. In RPCS3, choose **Utilities > Decrypt PS3 Binaries** and pick your copy. You see `EBOOT.elf` beside it. V21's own one works, and it brings words such as CFP Rankings.
3. In the recomp's launcher, choose:

| | |
| --- | --- |
| **Disc folder** | `dev_hdd0\disc\BLUS31159-[NCAA Football 14]` in your RPCS3 folder |
| **Update folder** | `dev_hdd0\game\BLUS31159` in your RPCS3 folder |
| **EBOOT.ELF** | `EBOOT.elf` from step 2 |

4. Click **SET UP**, then **PLAY**.

Don't install EA's update over V21, because it replaces some of V21's files. Don't add V21 as a mod either.

Did you change V21 with more mods? [Go back to clean V21](Set-up-the-game.md#back-to-clean-v21) first.

## Make the mod from the installer

[Set up the recomp](Set-up-the-game.md) with the original game first.

We don't offer Revamped for download. You make the mod from the V21 installer, the PS3 package `CFBR_PC_DISC_EASY_INSTALLER_V21.pkg`. You need about 8 GB of free space, and as much again to install it.

1. In File Explorer, open the recomp's folder, the one with `NCAA14-Launcher.exe`.
2. Click the address bar, type `cmd` and press Enter. A black window opens.
3. Copy this line into it, with the place of your own file, and press Enter:

```bat
python\python.exe -I tools\make_mod.py "D:\path\to\CFBR_PC_DISC_EASY_INSTALLER_V21.pkg" --id cfbr --name "College Football Revamped" --version V21 --texts tools\cfbr_v21_texts.json
```

It takes about 6 minutes. Then the file `cfbr-v21.cfbrmod` is in the recomp's folder.

The last part of the line brings the words that Revamped changes in the game's program, such as CFP Rankings for BCS Rankings.

## Install it

1. In the launcher, click **Mods**, then **Install mod…**, and choose `cfbr-v21.cfbrmod`.
2. Click **INSTALL**.
3. Click **Back**, then **PLAY**.

The first start with it takes a little longer. You see Revamped's main menu.

You can delete `cfbr-v21.cfbrmod` afterward, or keep it to install it again.

## More mods on top

Revamped belongs at the bottom of the list, and the launcher puts it there. Smaller mods above it win: [Which mod wins](Install-and-manage-mods.md#which-mod-wins).

## If it doesn't work

| What happens | What to do |
| --- | --- |
| "Your game files have College Football Revamped V21 in them already." | You don't need the mod. |
| The menus mix 2013 and Revamped, and pictures are missing | One folder is the original and the other is from Revamped. [Set up](Set-up-the-game.md) with two that belong together. |
| The menus still say BCS | The mod was made without the last part of the line. Make it again. If Revamped is in your files, your `EBOOT.ELF` is EA's. |
| The first start shows an empty window | Wait up to two minutes. Its title shows how far it is. |

## What has been tried

Seen in the game: V21 as a mod, with a full game and ten starts in a row, and V21 in files from RPCS3, up to the main menu. Other versions of Revamped haven't been tried.

Next: [Make a mod with ASTra](Make-a-mod-with-ASTra.md).
