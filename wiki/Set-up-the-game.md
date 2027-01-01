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
- EA's official update v1.02, installed in RPCS3. It is the folder `dev_hdd0\game\BLUS31159` in RPCS3.
- RPCS3, to decrypt one file.

The original game is enough. Do you have College Football Revamped in your files already? That works too: [Play with College Football Revamped](Play-with-College-Football-Revamped.md).

## 1. Decrypt the program

1. In File Explorer, open `dev_hdd0\game\BLUS31159\USRDIR` in your RPCS3 folder.
2. Copy `EBOOT.BIN` to another folder, such as `D:\NCAA work`. RPCS3 writes its result next to the file, so don't do this in the original folder.
3. In RPCS3, choose **Utilities > Decrypt PS3 Binaries** and pick your copy.

You see a new file, `EBOOT.elf`, beside it.

## 2. Get the recomp

1. Open the [releases](https://github.com/LtCheeseburger/NCAAFootball14-PS3Recomp/releases) and download the ZIP of the newest one. Its name starts with `NCAA14-`.
2. Extract all of it to a folder of your own, such as `D:\NCAA14`. Don't use `C:\Program Files`, because Windows protects that folder.
3. Double-click `NCAA14-Launcher.exe`. Windows may warn you, because the program isn't signed. Click **More info**, then **Run anyway**.

## 3. Set up

1. Next to **Disc folder**, click **Choose…** and choose the folder that contains `PS3_GAME`.
2. Next to **Update folder**, choose `dev_hdd0\game\BLUS31159` in your RPCS3 folder.
3. Next to **EBOOT.ELF**, choose the file from part 1.
4. Leave **Copy the game files into the folder game beside this program** checked. The recomp then has files of its own, and you can change them with ASTra without touching your originals.
5. Click **SET UP**.

The launcher shows about how long is left. You can use the PC meanwhile. If you stop, it continues later where it was.

You see "Setup is complete."

## 4. Play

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

To quit, choose **Exit Game** in the main menu or close the window.

## If it doesn't work

| What happens | What to do |
| --- | --- |
| "this is still the encrypted EBOOT.BIN" | Do part 1 and choose the new file, `EBOOT.elf`. |
| "not the v1.02 program" | The file is from the disc, which has v1.00, or a mod changed it. Install the v1.02 update in RPCS3 again and repeat part 1. |
| "this is … , not BLUS31159" | Only the US disc version works. |
| "The disc folder is the original, the update folder is from College Football Revamped", or the other way around | One folder is from each. Choose both from the original game, or both from Revamped. |
| The launcher stops with another message | Below it is a line that starts with "Fix:". Do what it says. |
| The launcher doesn't find its files | Extract the whole ZIP first, and leave the launcher in its folder. |

More is on [If something goes wrong](If-something-goes-wrong.md).

Never give `game.dll` or `EBOOT.ELF` to anyone. They contain the game.

## What has been tried

- The whole setup from the ZIP, with the original disc files and EA's update, and with files that have College Football Revamped in them.
- Full games and a Dynasty season on our PC.
- Not yet: Road to Glory, and long games by hand.

Next: [Bring in your saves](Bring-in-your-saves.md).
