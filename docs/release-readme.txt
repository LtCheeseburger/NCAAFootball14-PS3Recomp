NCAA Football 14 for Windows: test release "PerfTest-Dev", January 1
====================================================================

This package holds NO game code and NO game data. It turns YOUR OWN copy of
NCAA Football 14 (PS3, BLUS31159) into a PC version, on your PC, once.

New on January 1
  - In rare moments a shape or texture could be drawn from data that was
    just out of date. That gap is closed.
  - Setup copies your game files into the folder "game" beside the program,
    and the game reads them there. Your own folders are no longer needed
    after that. Already set up? Press "Copy the game files here".
  If you have the release of December 30 or 31: copy everything in this
  ZIP's folder into your old folder and let Windows replace the files.
  Your setup, settings and saves stay. No new setup is needed.

New on December 31
  - Setup no longer stops on a disc folder without qkl_patch.ast when the
    update folder has DLC\qkl_patch.ast.edat, as a disc copy with CFBR has.
  - Setup says about how long is left.
  - "Install mod" installs a mod package such as CFBR's without RPCS3.

You need
  - Windows 10 or 11, 64-bit, and a graphics card that supports Direct3D 12
  - 8 GB of memory (16 is better) and 5 GB of free space for the setup, and
    7 to 10 GB more for the copy of your game files
  - your disc's files: the folder that contains PS3_GAME
  - the official v1.02 update, as RPCS3 installs it: dev_hdd0\game\BLUS31159
  - EBOOT.ELF: the update's program, decrypted with RPCS3 (next section)

Decrypt the program
  1. Copy EBOOT.BIN from dev_hdd0\game\BLUS31159\USRDIR to another folder.
  2. In RPCS3 choose Utilities > Decrypt PS3 Binaries and pick that copy.
  3. RPCS3 writes EBOOT.elf beside it.
  If RPCS3 cannot decrypt it, or setup says it is not the v1.02 program, a mod
  has changed your EBOOT.BIN. Install the v1.02 update again and repeat this.
  An update that was only signed again for modified consoles is fine.

Set up and play
  1. Extract the whole ZIP to a folder of your own, not Program Files.
  2. Start NCAA14-Launcher.exe. It is not signed, so Windows may warn you:
     "More info", then "Run anyway".
  3. Choose the disc folder, the update folder and EBOOT.ELF.
  4. Press SET UP. It takes 7 to 60 minutes, once, and the window says
     about how long is left. You can use the PC meanwhile. If you stop it,
     it continues later where it was.
  5. Press PLAY. The keyboard works, and so do Xbox, PlayStation and Switch
     controllers. The first start takes a minute or two longer: the window
     stays empty and its title shows how far it is. Leave it open. If you
     close it, the next start does that part again.

Your own game folders are only read, never changed. Setup copies what the
game needs into the folder "game" beside the program, and the game reads it
there. Take out the tick above SET UP if you do not want the copy: the game
then reads your own folders, and they have to stay where they are.

Mods
  "Install mod" in the launcher asks for a mod package (.pkg), such as the
  College Football Revamped installer, wherever you keep it, and installs
  it without RPCS3. Choose your disc folder first. The mod's files go to
  the folder "installed" beside the launcher (8 GB for CFBR V21, and 1 to
  2 GB more for the disc files the mod does not bring, which are copied
  from your disc folder). The launcher's disc folder and update folder
  then point there, and the rosters in the package are brought into your
  saves. No new setup is needed. It took 7 minutes on our hard drive. You
  can also drop the package on NCAA14-Launcher.exe.
  The disc folder needs no qkl_patch.ast when the update folder has
  DLC\qkl_patch.ast.edat: that is the one the game opens.

Send a performance log: this is what the release is for
  1. Play a few downs of a Play Now game and quit. The first match prepares
     its shaders and stops for seconds at a time. Later matches do not.
  2. Play again, at least one quarter.
  3. Press "Performance logs" in the launcher and send the newest file here:
     https://github.com/LtCheeseburger/NCAAFootball14-PS3Recomp/issues/new?template=performance-log.yml
  The log is plain text. It names your processor, graphics card and Windows
  version, and no person or folder. Nothing is sent by itself.

If something goes wrong
  - Setup failed: send build\setup.log. It contains your folder paths; read
    it first.
  - A crash or freeze: "Crash reports" in the launcher. Send the text file,
    never the .dmp file: that one holds game memory.
  - Do not send anyone game.dll or EBOOT.ELF. They contain the game.

The launcher chooses the first picture settings for your PC: from the graphics
card's memory, the display and the processor. It never goes below the
original 720p. "Picture" in the launcher changes them: 720p to 8K, smoother
edges, a sharper picture, turf, shadows and grass, light beams, colors, glow
and blur. HDR needs a display with HDR switched on in Windows. If the game
slows down, choose a lower resolution. The choice for other graphics cards is
an estimate from the one card we have: tell us if it was wrong for yours.

Frame rate: the game runs plays at 60 and cutscenes at 30, as on the console.
"Uncapped" draws pictures in between and shows as many as your PC manages, at
the same game speed. "Frame rate" on the Picture screen sets a limit or the
original rate.

"Performance" in the launcher shows what limits this PC after a game, and
"Best for this PC" sets the options to match. A processor that cannot hold 60
in plays can run them at a steady 30, at the game's own speed.

Saves are in your user folder, under
Saved Games\NCAA Football 14 Recompiled. A new release, or a deleted one,
keeps them. "Saves" in the launcher puts an older version back, deleted ones
included, and brings saves in from RPCS3.

If you have a PerfTest-Dev release from before December 30:
  Extract this ZIP to a new folder and set up again, once: the game is made
  differently now. Then delete the old folder. If you installed a mod there,
  move its "installed" folder to the new one first, or install it again.
  - From December 25 or later: your saves are in your user folder and stay.
  - From December 24: your saves are in the old release's gamedata folder.
    Press "Saves" and bring them in from there, before you delete it.

Expect crashes on hardware we have not seen. Full games and a Dynasty season
work on our PC. Road to Glory is untested.

This project is not affiliated with EA, the NCAA or Sony. The logo in the
launcher belongs to the College Football Revamped team. The source code is at
https://github.com/LtCheeseburger/NCAAFootball14-PS3Recomp (MIT licence).
The licences of the other software in this package are in the licenses folder.
