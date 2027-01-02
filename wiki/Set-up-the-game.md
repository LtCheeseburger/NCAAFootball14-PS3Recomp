# Set up the game

[All pages](README.md)

## What you have at the end

NCAA Football 14 runs as a Windows program. You do this once. It takes 7 minutes on a fast PC and up to an hour on a slow one.

## Before you start

You need:

- Windows 10 or 11, 64-bit, and a graphics card with Direct3D 12.
- 8 GB of memory. 16 GB is better.
- 5 GB of free space for the setup, and 7 to 10 GB more for a copy of your game files.
- The files of your own disc (BLUS31159, the US version), as a folder. It contains another folder called `PS3_GAME`.
- EA's official update v1.02. The disc alone has v1.00, which doesn't work. Part 1 shows where to get the update.
- RPCS3, to install the update and to decrypt one file.

Which copy do you have?

| Your copy | What to do |
| --- | --- |
| The original game, with or without the update | Follow this page. |
| College Football Revamped V21, as it runs in RPCS3 | Skip part 1, and don't install the update over it. The folders are in [V21 already runs in your RPCS3](Play-with-College-Football-Revamped.md#v21-already-runs-in-your-rpcs3). |
| A copy with other mods in it | Go back to clean files first: [If your copy has other mods in it](#if-your-copy-has-other-mods-in-it). |

## 1. Get the update

Is there a file `EBOOT.BIN` in `dev_hdd0\game\BLUS31159\USRDIR` in your RPCS3 folder? Then the update is installed, and you can go on with part 2.

1. Download [the update from Sony](http://b0.ww.np.dl.playstation.net/tppkg/np/BLUS31159/BLUS31159_T26/46d7aad2dfe4b588/UP0006-BLUS31159_00-NCAAFOOTBALL1400-A0102-V0100-PE.pkg). It is 520 MB, and its name ends in `A0102-V0100-PE.pkg`. Does your browser warn you, because the address starts with `http`? Keep the file.
2. In RPCS3, choose **File > Install Packages/Raps/Edats** and pick the file.

RPCS3 installs it to `dev_hdd0\game\BLUS31159`.

## 2. Decrypt the program

1. In File Explorer, open `dev_hdd0\game\BLUS31159\USRDIR` in your RPCS3 folder.
2. Copy `EBOOT.BIN` to another folder, such as `D:\NCAA work`. RPCS3 writes its result next to the file, so don't do this in the original folder.
3. In RPCS3, choose **Utilities > Decrypt PS3 Binaries** and pick your copy.

You see a new file, `EBOOT.elf`, beside it.

## 3. Get the recomp

1. Open the [releases](https://github.com/LtCheeseburger/NCAAFootball14-PS3Recomp/releases) and download the ZIP of the newest one. Its name starts with `NCAA14-`.
2. Extract all of it to a folder of your own, such as `D:\NCAA14`. Don't use `C:\Program Files`, because Windows protects that folder.
3. Double-click `NCAA14-Launcher.exe`. Windows may warn you, because the program isn't signed. Click **More info**, then **Run anyway**.

## 4. Set up

1. Next to **Disc folder**, click **Choose…** and choose the folder that contains `PS3_GAME`.
2. Next to **Update folder**, choose `dev_hdd0\game\BLUS31159` in your RPCS3 folder.
3. Next to **EBOOT.ELF**, choose `EBOOT.elf` from part 2.
4. Leave **Copy the game files into the folder game beside this program** checked. The recomp then has files of its own, and you can change them with ASTra without touching your originals.
5. Click **SET UP**.

The launcher shows about how long is left. You can use the PC meanwhile. If you stop, it continues later where it was.

You see "Setup is complete." The launcher then asks for College Football Revamped:

- To play Revamped V21, click **FIND cfbr-v21.cfbrmod** and choose the file. It is installed at once. [Where the file comes from](Play-with-College-Football-Revamped.md#make-the-file-from-the-installer)
- For the original game, click **Play without it**. You can add Revamped later.

## 5. Play

Click **PLAY**.

The first start takes a minute or two longer. The window stays empty and its title shows how far it is. Leave it open.

Xbox, PlayStation and Switch controllers work, and so does the keyboard:

| Keyboard | Button |
| --- | --- |
| Arrow keys | D-pad |
| Z, X, A, S | Cross, Circle, Square, Triangle |
| Q, W | L1, R1 |
| 1, 2 | L2, R2 |
| Enter, Tab | START, SELECT |

If a controller runs flat or comes unplugged during a match, the game pauses and says which one. Plug it in again, or press a key to go on with the keyboard.

To quit, choose **Quit** in the main menu or close the window.

## If it doesn't work

| What happens | What to do |
| --- | --- |
| "this is still the encrypted EBOOT.BIN" | Do part 2 and choose the new file, `EBOOT.elf`. |
| "not the v1.02 program" | The file is from the disc, which has v1.00, or a mod changed it. Do parts 1 and 2 again. For a changed copy, see [below](#if-your-copy-has-other-mods-in-it). |
| "this is … , not BLUS31159" | Only the US disc version works. |
| "The disc folder is the original, the update folder is from College Football Revamped", or the other way around | One folder is from each. Choose both from the original game, or both from Revamped. |
| The launcher stops with another message | Below it is a line that starts with "Fix:". Do what it says. |
| The launcher doesn't find its files | Extract the whole ZIP first, and leave the launcher in its folder. |

More is on [If something goes wrong](If-something-goes-wrong.md).

## If your copy has other mods in it

Go back to the original game or to clean V21 before you set up. Setup refuses an `EBOOT.ELF` that a mod changed. It does take other changed files, but nobody can tell then whether a fault comes from them or from the recomp.

Your saves stay: RPCS3 keeps them in another folder, `dev_hdd0\home`.

### Back to the original game

This is the better way, because the launcher can add Revamped afterward.

1. Close RPCS3. In `dev_hdd0\game`, rename the folder `BLUS31159` to `BLUS31159 old`.
2. Install the update again, as in [part 1](#1-get-the-update).
3. For the disc folder, use your original files. If a mod changed them, copy them from your disc again.
4. Go on with part 2. For Revamped, [make its file](Play-with-College-Football-Revamped.md#make-the-file-from-the-installer) and give it to the launcher after the setup.

### Back to clean V21

1. Close RPCS3. In `dev_hdd0\game`, rename the folder `BLUS31159` to `BLUS31159 old`.
2. In `dev_hdd0\disc`, rename the folder `BLUS31159-[NCAA Football 14]` too. Put your original disc files there, in a new folder with the original name. The V21 installer doesn't bring all files of the disc.
3. In RPCS3, choose **File > Install Packages/Raps/Edats** and pick the V21 installer.
4. Go on with [V21 already runs in your RPCS3](Play-with-College-Football-Revamped.md#v21-already-runs-in-your-rpcs3).

Delete the old folders when everything works. Add your small mods again as `.cfbrmod` files: [Install and manage mods](Install-and-manage-mods.md).

Never give `game.dll` or `EBOOT.ELF` to anyone. They contain the game.

## What has been tried

- The whole setup from the ZIP, with the original disc files and EA's update, and with files that have College Football Revamped in them.
- Full games and a Dynasty season on our PC.
- Road to Glory: one game, saved and loaded again. Every other mode was opened. **Online** and **Ultimate Team** say that the connection failed and go back to the menu.
- Not yet: a whole Road to Glory season, long games by hand, and going back from a modded copy from start to end.

Next: [Bring in your saves](Bring-in-your-saves.md).
