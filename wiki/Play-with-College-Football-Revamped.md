# Play with College Football Revamped

[All pages](README.md)

## What you have at the end

College Football Revamped V21 runs in the recomp. There are two ways. The launcher sees by itself which one you have.

| Your game files | What to do |
| --- | --- |
| The original disc and EA's update | Set up with them. The launcher then asks for `cfbr-v21.cfbrmod` and installs it over its copy of your game files. |
| Revamped is in them already, as people use it in RPCS3 | Set up with them as they are. The launcher doesn't ask for the file. |

Both ways, Revamped is a fixed part of the game: it has a lock in the list of mods and is always on.

Choose both folders from the same kind. Setup stops if the disc folder is the original and the update folder is from Revamped, or the other way around.

Keep your own unchanged copy of the disc and EA's update. You need it if you want the original game back.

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

Don't install EA's update over V21, because it replaces some of V21's files.

Did you change V21 with more mods? [Go back to clean V21](Set-up-the-game.md#back-to-clean-v21) first.

## Make the file from the installer

[Set up the recomp](Set-up-the-game.md) with the original game first.

We don't offer Revamped for download. You make the file from the V21 installer, the PS3 package `CFBR_PC_DISC_EASY_INSTALLER_V21.pkg`. You need about 8 GB of free space for it, and up to 4 GB more to install it.

1. In File Explorer, open the recomp's folder, the one with `NCAA14-Launcher.exe`.
2. Click the address bar, type `cmd` and press Enter. A black window opens.
3. Copy this line into it, with the place of your own file, and press Enter:

```bat
python\python.exe -I tools\make_mod.py "D:\path\to\CFBR_PC_DISC_EASY_INSTALLER_V21.pkg" --id cfbr --name "College Football Revamped" --version V21 --texts tools\cfbr_v21_texts.json
```

It takes about 6 minutes. Then the file `cfbr-v21.cfbrmod` is in the recomp's folder.

The last part of the line brings the words that Revamped changes in the game's program, such as CFP Rankings for BCS Rankings.

## Install it

Did you change the game in the folder `game` with ASTra? [Do this first](#you-use-astra).

1. When the setup is complete, the launcher shows **Next: College Football Revamped**. Click **FIND cfbr-v21.cfbrmod** and choose the file.
2. Wait until you see "College Football Revamped V21 is in your game files now." It can take 5 minutes on a hard disk.
3. Click **PLAY**.

Did you click **Play without it** before? Then click **Add College Football Revamped…** below **PLAY**.

If you stop the install, the launcher shows **CONTINUE**. The game can't start before it is finished.

The first start with it takes a little longer. You see Revamped's main menu. Its two rosters are in your saves.

You can delete `cfbr-v21.cfbrmod` afterward, or keep it to install it again.

Is Revamped in your list of mods with a check box, from an older release? It keeps working. To make it a fixed part, click **Install mod…** on the **Mods** page and choose the file again.

## Back to the original game

Did you change the game in the folder `game` with ASTra? [Do this first](#you-use-astra).

1. In the launcher, choose your own **Disc folder** and **Update folder** again.
2. Click **Copy the game files here**. Your files are copied again, and Revamped is removed.
3. Click **Play without it**.

Files of Revamped that you had changed are in `game\set-aside`. The game doesn't use them.

## You use ASTra

ASTra needs Revamped in the recomp's game files. If you chose **Play without it**, add Revamped before you use ASTra.

Installing Revamped, and going back to the original game, replaces the files that ASTra changes. If you saved changes straight into the game files, [export them as a mod](Make-a-mod-with-ASTra.md) before you switch. They are replaced otherwise.

**Before you add Revamped:**

1. Update ASTra to 0.5.4 or newer. Your mods can stay.
2. Add Revamped in the recomp's launcher.
3. In ASTra, open **Tools > Mods…**. It notices that the files were replaced. Choose **Install again** or **Leave off**.

With ASTra 0.5.3 or older, remove your mods in **Tools > Mods…** first, and install them again afterward.

**Before you go back to the original game:** remove your mods in **Tools > Mods…** first, with every version of ASTra. ASTra doesn't open the recomp again until Revamped is back.

Don't restore an ASTra backup from before the switch. It is a whole archive of the other game.

Mods that you installed in the recomp's launcher can stay as they are.

## More mods on top

Revamped is at the bottom of the list. Smaller mods above it win: [Which mod wins](Install-and-manage-mods.md#which-mod-wins).

## If it doesn't work

| What happens | What to do |
| --- | --- |
| "This is … , not College Football Revamped." | You chose another mod. Install that one on the **Mods** page. |
| "… is damaged" | Copy the file again, or make it again from the installer. Then choose it again. |
| The menus mix 2013 and Revamped, and pictures are missing | One folder is the original and the other is from Revamped. [Set up](Set-up-the-game.md) with two that belong together. |
| The menus still say BCS | The file was made without the last part of the line. Make it again. If Revamped was in your files before the setup, your `EBOOT.ELF` is EA's. |
| The first start shows an empty window | Wait up to two minutes. Its title shows how far it is. |

## What has been tried

Seen in the game: V21 as a mod, with a full game and ten starts in a row. V21 installed over the game files by the launcher, with ten starts into a match. V21 in files from RPCS3, up to the main menu. Other versions of Revamped haven't been tried.

Next: [Make a mod with ASTra](Make-a-mod-with-ASTra.md).
