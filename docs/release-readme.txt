NCAA Football 14 for Windows: test release "ModTest-Alpha-2", January 2
=======================================================================

This package holds NO game code and NO game data. It turns YOUR OWN copy of
NCAA Football 14 (PS3, BLUS31159) into a PC version, on your PC, once.

New on January 2
  - After setup the launcher asks for College Football Revamped. Choose
    cfbr-v21.cfbrmod, and it is installed over the copy of your game files:
    always on, with a lock in the list of mods. It does not ask when you have
    it already. Keep your own folders: only they bring the original game back.
    Did you install mods with ASTra? Update ASTra to 0.5.4 first. Your mods
    can stay, and ASTra offers to install them again. With an older ASTra,
    remove them there first. Before you go back to the original game, always
    remove them first.
  - A Dynasty could stop for ever while it loaded. The cause is found and
    fixed.
  - A logo on the field could be noise for a whole match. That is fixed.
  - The crowd no longer flickers through its poses with a frame rate above 60.
  - Questions the PS3 itself used to ask, such as about a damaged save, are
    shown now, and you answer them.
  - A controller that runs flat or comes unplugged in a match pauses the game.
  - "Exit Game" is called "Quit" and has the game's red button, "Mods" has a
    picture of its own, and the game always closes completely.
  From ModTest-Alpha: press the gold update button in the launcher. By hand,
  copy everything in this ZIP's folder into your old folder. No new setup is
  needed, and Revamped in your list of mods keeps working.

New on January 1
  - In rare moments a shape or texture could be drawn from data that was
    just out of date. That gap is closed.
  - It works with the original game: your own disc and EA's official v1.02
    update. Before, setup only took a program changed by College Football
    Revamped and refused the real one.
  - "Mods" in the launcher installs mods (.cfbrmod), switches them on and off
    and removes them. Your game files are not changed. This replaces "Install
    mod" for .pkg files. Mods can replace or add single files, such as a new
    uniform with its own preset, and several mods work together.
  - The game's own main menu has "Mods" and "Quit", and its Settings
    menu has "PC Settings": resolution, picture options and frame rate.
  - After the intro, a start could load for ever on a busy PC. The fault is
    in the original game. It is fixed.
  - A broken mod file is left out, and the launcher says why. If the game does
    not get to its menu twice in a row, the newest mods are switched off.
  - Setup copies your game files into the folder "game" beside the program,
    and the game reads them there. Your own folders are no longer needed
    after that. Already set up? Press "Copy the game files here".
  - The launcher says when there is a newer release, and installs it if you
    want. From now on you need not copy files yourself.
  - With College Football Revamped, the ranking is called CFP.
  If you have the release of December 30 or 31: copy everything in this
  ZIP's folder into your old folder and let Windows replace the files.
  Your setup, settings and saves stay. No new setup is needed.

New on December 31
  - Setup no longer stops on a disc folder without qkl_patch.ast when the
    update folder has DLC\qkl_patch.ast.edat, as a disc copy with CFBR has.
  - Setup says about how long is left.
  - "Install mod" installs a mod package such as CFBR's without RPCS3.

Every step with more detail, and what to do if one does not work:
  https://github.com/LtCheeseburger/NCAAFootball14-PS3Recomp/blob/main/wiki/README.md

You need
  - Windows 10 or 11, 64-bit, and a graphics card that supports Direct3D 12
  - 8 GB of memory (16 is better) and 5 GB of free space for the setup, and
    7 to 10 GB more for the copy of your game files
  - your disc's files: the folder that contains PS3_GAME
  - the official v1.02 update, as RPCS3 installs it: dev_hdd0\game\BLUS31159
    The disc alone is not enough: its program is v1.00.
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
  5. The launcher asks for College Football Revamped. To play it, press
     "FIND cfbr-v21.cfbrmod" and choose the file: it is installed over the
     copy of your game files and is then always on. Or press "Play without
     it". Where the file comes from: below, under Mods.
  6. Press PLAY. The keyboard works, and so do Xbox, PlayStation and Switch
     controllers. The first start takes a minute or two longer: the window
     stays empty and its title shows how far it is. Leave it open. If you
     close it, the next start does that part again.

The launcher asks GitHub for a newer release when it starts. It sends nothing
about you or your PC, and downloads nothing until you press the button.

Your own game folders are only read, never changed. Setup copies what the
game needs into the folder "game" beside the program, and the game reads it
there. Take out the tick above SET UP if you do not want the copy: the game
then reads your own folders, and they have to stay where they are.

Mods
  Press "Mods" in the launcher, then "Install mod", and choose the .cfbrmod
  file. You can also drop it on NCAA14-Launcher.exe. The mod goes to its own
  folder in "mods" and your game files stay as they are. Switch it off there
  and the next start is the original game again. If two mods bring the same
  file, the higher one in the list wins. No new setup is needed.
  You have a mod as a PS3 package (.pkg), such as the College Football
  Revamped V21 installer? Open a command window in this folder and turn it
  into a .cfbrmod file, here in one line:
    python\python.exe -I tools\make_mod.py "D:\path\to\the.pkg" --id cfbr
      --name "College Football Revamped" --version V21
      --texts tools\cfbr_v21_texts.json
  The last part brings the words that V21 changes, such as CFP for BCS.
  Make your own mods with ASTra 0.5.2 or newer, the editor for the game's
  files. It needs College Football Revamped in this folder's game files, opens
  the folder by itself and writes .cfbrmod files:
  https://github.com/LtCheeseburger/ASTra-Releases
  Did you use "Install mod" in the release of December 31? The mod in the
  folder "installed" keeps working as it is.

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
included, and brings saves in from RPCS3: "Bring saves in...", then choose
the folder with rpcs3.exe. Then load your roster in the game.

If you have a PerfTest-Dev release from before December 30:
  Extract this ZIP to a new folder and set up again, once: the game is made
  differently now. Then delete the old folder.
  - From December 25 or later: your saves are in your user folder and stay.
  - From December 24: your saves are in the old release's gamedata folder.
    Press "Saves" and bring them in from there, before you delete it.

Expect crashes on hardware we have not seen. Full games and a Dynasty season
work on our PC. Road to Glory is untested.

This project is not affiliated with EA, the NCAA or Sony. The logo in the
launcher belongs to the College Football Revamped team. The source code is at
https://github.com/LtCheeseburger/NCAAFootball14-PS3Recomp (MIT licence).
The licences of the other software in this package are in the licenses folder.
