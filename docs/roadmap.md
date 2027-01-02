# Roadmap to 1.0

December 29, 2026, updated December 31. A plan for a complete PC version of NCAA Football 14 that other people can build on.

This is the one plan. The older ones are in [history/](history/README.md) and no longer count. How things work is in the pages listed in [README.md](README.md). Performance is left out on purpose: the speed work is finished for now and in the main version. [Where the old items went](#where-the-old-items-went) shows that nothing got lost.

## In short

1.0 is three things: the whole game works, it behaves like a PC program, and it can be modded in two ways.

- **Asset mods** change files: textures, menus, uniforms, team data. They sit in a folder on top of the original, which is never written to.
- **Code mods** are DLLs that change what the game does. They use an interface we write and keep stable, and a searchable map of the game that answers "what do I edit?".

There are 59 items in six areas. Five of them can wait for 1.1 without breaking a promise. Sizes are relative effort (S, M, L, XL), not dates.

**The speed work is in the main version since December 31**, and every loose piece is committed ([GAME-10](#game-10)). The test release of January 1, 2027 is made from it. What is left of the cleanup waits until after that release: [GAME-11](#game-11), [GAME-12](#game-12) and [GAME-13](#game-13).

**Mods that replace whole files load since January 1, 2027** ([mods.md](mods.md)). Files inside an archive and code mods are still to come. Two parts of the second have been seen working: our program replaces game functions, and it has loaded a DLL beside a live match. Three small tests come right after the cleanup:

| Test | Question | Why first |
|---|---|---|
| [CODE-1](#code-1) | Can we hook any function? | Replacing one works. Open are the cost of keeping all of them separate, and calling the original afterwards. |
| [ASSET-3](#asset-3) | Does the game take a file from a loose folder? | Answered on January 1, 2027: no. The archives' lists of contents do it instead, and that works. |
| [MENU-1](#menu-1) | What do the menus ask for? | One evening. Gives the first page of the public map and shows how settings work inside. |

## What changed on December 31

The merge, a cleanup step, and your first four decisions.

- **The speed work is in the main version.** A fresh copy takes all 127 patches and ends up with exactly the tested toolkit. The loose pieces are committed, each on a branch of its own. ([GAME-10](#game-10))
- **Cleaning up is a step of its own.** It comes right after the merge. Our own code turned out small, about 19,000 lines. The weight was in the 127 toolkit patches and nine overlapping plans, and still is in 224 switches. ([GAME-11](#game-11))
- **All PC menus are part of 1.0.** You want mouse, sharp letters and PC wording in the first full release. That is three more items, and 1.0 comes later because of them. ([MENU-8](#menu-8))
- **Mods get a format of their own.** You chose a new format over extending .cfxmod. ASTra has the export for it since January 1. ([ASSET-2](#asset-2))
- **Road to Glory no longer holds up 1.0.** One evening shows what works, and a label says so. ([GAME-7](#game-7))
- **One more setup run is coming.** The December 30 release already asked for one. The build that accepts hooks needs another, so every other change of that kind waits for it. ([CODE-2](#code-2))

## The starting line

Works today:

- Plays hold 60 frames a second on the test PC and use less than two processor cores. This speed work passed ten starts and a full game and is in the main version since December 31. The plan does not repeat it.
- Setup checks the player's own game files and builds the game on their PC.
- Menus, exhibition games and a Dynasty season into year two work on the test PC.
- Saves replace the old one only when complete, repair themselves and keep backups.
- Field, uniforms and score bar are right. A set of modern picture options, up to 8K and ultrawide, is built and switched off.
- Our own code can replace a game function, and every one of the 96,812 functions has a name.

Not there yet:

- The function name tools, the web broadcast, the online login and the helmet test are on branches of their own, not in the main version.
- Mods replace whole files only, and there is no loader for other people's DLLs. Everything about the rest below is design, backed by what we found in the code.
- Road to Glory, snow and more than one player were never tested.
- Settings are spread over two text files, and the game's own questions are not shown.

## What 1.0 means

Each line can be checked by somebody who did not build it. 1.0 is out when all of them are ticked.

- [ ] It starts, plays and quits on the original disc and on College Football Revamped. ([GAME-2](#game-2), [ASSET-7](#asset-7))
- [ ] Ten starts, three full games and one two-hour run finish without a crash or a freeze. ([GAME-2](#game-2), [SHIP-3](#ship-3))
- [ ] A Dynasty goes through a season into its second year, and its saves survive. ([SHIP-3](#ship-3))
- [x] Road to Glory was tried, and its label says what does not work. ([GAME-7](#game-7))
- [ ] Running, kicking, animation and AI timing match the console. ([GAME-4](#game-4))
- [ ] Day, night, rain and snow were each compared with the reference. ([GAME-6](#game-6))
- [ ] Every setting can be changed in the launcher and in the game, and none of them can lock a player out. ([APP-1](#app-1), [MENU-4](#menu-4))
- [ ] A mod folder changes the game's look and data without writing to an original file. Removing it restores the game exactly. ([ASSET-3](#asset-3), [ASSET-6](#asset-6))
- [ ] A DLL built only from the public kit changes behaviour in a live play. ([CODE-8](#code-8))
- [ ] Two people outside the project each built a working mod from the guides alone. ([SHIP-1](#ship-1))
- [ ] A broken mod is named, and the next start works. ([CODE-9](#code-9), [ASSET-8](#asset-8))
- [ ] Someone who had only the README set the game up. ([SHIP-4](#ship-4))
- [ ] Every question the game asks appears on screen, and the player answers it. ([APP-8](#app-8), [GAME-8](#game-8))

## Order of work

The areas run side by side. The steps say what has to be finished together. Version numbers are suggestions.

| Step | Version | Result | Items |
|---|---|---|---|
| 1. Merge | none | One version with everything in it. Finished on December 31. | [GAME-10](#game-10) |
| 2. Clean up | none | Remove dead weight before anything new is built on it. The game must look and run exactly as before. | [GAME-11](#game-11), [GAME-12](#game-12), [GAME-13](#game-13) |
| 3. First tests | none | Small tests that decide the design of the rest, plus the first tests listed under ASSET-3 and MENU-5. | [GAME-1](#game-1), [APP-1](#app-1), [ASSET-1](#asset-1), [CODE-1](#code-1), [MENU-1](#menu-1) |
| 4. Steady base | 0.7 | A version people can simply play. Everybody has to run setup again once, and it happens here. | [GAME-2](#game-2), [GAME-3](#game-3), [GAME-4](#game-4), [GAME-5](#game-5), [GAME-9](#game-9), [APP-2](#app-2), [APP-3](#app-3), [APP-6](#app-6), [APP-7](#app-7), [APP-8](#app-8), [ASSET-2](#asset-2), [CODE-2](#code-2) |
| 5. Asset mods | 0.8 | The first release with a mod folder, for people who want to try it. | [GAME-7](#game-7), [GAME-8](#game-8), [APP-4](#app-4), [APP-5](#app-5), [ASSET-3](#asset-3), [ASSET-4](#asset-4), [ASSET-5](#asset-5), [ASSET-6](#asset-6), [ASSET-8](#asset-8), [CODE-3](#code-3) |
| 6. Code mods and menus | 0.9 | The kit, the map and our own menus, for testers. The interface may still change. | [GAME-6](#game-6), [ASSET-7](#asset-7), [ASSET-9](#asset-9), [ASSET-10](#asset-10), [ASSET-11](#asset-11), [CODE-4](#code-4), [CODE-5](#code-5), [CODE-6](#code-6), [CODE-7](#code-7), [CODE-8](#code-8), [CODE-9](#code-9), [MENU-2](#menu-2), [MENU-3](#menu-3), [MENU-4](#menu-4), [MENU-5](#menu-5), [MENU-8](#menu-8), [MENU-9](#menu-9), [MENU-10](#menu-10) |
| 7. Freeze | 0.9.x | Outsiders build with it, we fix what stopped them, then the interface is final. | [CODE-10](#code-10), [MENU-6](#menu-6), [MENU-7](#menu-7), [SHIP-1](#ship-1), [SHIP-2](#ship-2) |
| 8. Release | 1.0 | Test the exact files, on other people's PCs, and publish. | [SHIP-3](#ship-3), [SHIP-4](#ship-4), [SHIP-5](#ship-5), [SHIP-6](#ship-6), [SHIP-7](#ship-7) |

The longest chain is GAME-10, CODE-1, CODE-2, CODE-3, CODE-4, then the game interface, the kit and the freeze. If 1.0 should come sooner, this is where time counts.

## The items

*Can wait* marks what may move to 1.1.

### A game you can trust

Everything the disc offers works, on the original disc and on College Football Revamped, and one command can prove it again after every change.

**Finished when:** Both discs pass the automatic run, every mode has a written verdict, and the timing table is filled in.

<a id="game-10"></a>

#### GAME-10: One version with everything in it

Size M; step 1; needs nothing; done; before: Step 0 of the PC port plan.

Finished work that exists in one uncommitted folder can be lost in a minute. And every item below would otherwise be built on a version nobody else has.

**Changed on December 31:** Finished. The speed work is merged, the loose pieces are committed, and the documents and this plan are in the main version.

**Today:** The main version holds the speed work (14 commits with 37 more toolkit changes), ultrawide, sizes up to 8K, the time display in setup, the mod package install, the research on loose files, snow and native parts, and this plan. Four pieces stay on branches of their own, on the owner's PC:

| Branch | What | Before it can be merged |
|---|---|---|
| `online-server-testing` | Two test games log in to a community server | Its toolkit change is still a patch file (0100) and has to become a commit |
| `function-names` | A name for every function | The decision about EA's own names, and two files that quote a few |
| `web-broadcast` | A match on a website, with its own cameras | A game built with `broadcast/tap/webcast-host.patch` |
| `helmet-pop-off` | Helmets that come off | [CODE-10](#code-10), once mods can be loaded |

- Done: merge the speed work, commit every loose piece, bring the documents and this plan in
- Done: a fresh copy builds, its `game.dll` is the tested one, and all tests pass
- Done: the version with the toolkit as a folder passed ten starts in a row and a full game of 64 minutes on December 31, with Revamped's files, without a freeze or a crash report. The longest pause was 197 ms

**Done when:** A fresh copy of the main version builds and passes ten starts and a full game, and no finished work exists in only one place.

<a id="game-11"></a>

#### GAME-11: The toolkit as a folder instead of 127 patches

Size M; step 2; needs [GAME-10](#game-10); partly built.

This was most of the weight. Whoever wanted to change the picture had to find out which of 61 patches touched a line, and the mod and menu work would have added more.

**Changed on December 31:** The toolkit is in this repository, not in one of its own. One copy then holds everything, and there is nothing to fetch or to patch.

**Today:** `external/ps3recomp` is an ordinary folder. Its history starts with the original toolkit, followed by our 127 changes as one commit each, so every line says which change it came from. The renderer is still one file of almost 13,000 lines.

- Done: the 127 patches are commits, and the result is the tested toolkit, file by file
- Move our features, such as the picture options and the pictures in between, out of the large renderer file into files of their own
- Offer the general fixes to the toolkit's author, on your word

**Done when:** After the split, recorded frames look identical, all tests pass, and ten starts and a full game are clean.

**Risk:** Updates from the toolkit's author have to be merged by hand, as before. Some toolkit folders belong to the setup recipe. A change there makes every player run setup again, so it waits for CODE-2.

<a id="game-12"></a>

#### GAME-12: Old switches and dead code out

Size M; step 2; needs [GAME-11](#game-11); not started.

Every switch is a second version of the program that nobody tests.

**Changed on December 31:** New. It comes from your wish to clean up before building on.

**Today:** Our own code is small: about 19,000 lines, with almost nothing copied. The toolkit patches add 224 switches, though. 75 are used by our own code, 108 appear only in documents, and 41 are mentioned nowhere else. Many keep an older way of doing something alive. Whether there are functions nobody calls was not checked.

- Start with the 41 switches nobody mentions
- Remove the old code behind a switch together with the switch
- Keep what the launcher, the tests and the measuring tools use
- Keep the off switches of the December 30 release until 0.7 is out
- Let the compilers list functions nobody calls, and remove ours

**Done when:** Every switch that is left stands in one list with its purpose. Recorded frames look identical, all tests pass, and speed has not dropped.

**Risk:** Some old code is a fallback for a PC we do not own. Anything that depends on the graphics card stays until it was tried on AMD and Intel.

<a id="game-13"></a>

#### GAME-13: One plan and a tidy workshop

Size S; step 2; needs [GAME-10](#game-10); partly built.

Nobody could tell which plan counted, and old copies hid the few that still held unsaved work.

**Changed on December 31:** The documents are sorted.

**Today:** This is the only plan. Eleven older plans and two dated measurements moved to `docs/history/`. [AGENTS.md](../AGENTS.md) is the page to start with, [README.md](README.md) lists every document and [tools/README.md](../tools/README.md) every script. Of the 29 extra working copies on the test PC, most have nothing in them that the main version does not have.

- Done: one plan, one starting page, one list each for documents and scripts
- Left: remove the finished branches and working copies from the test PC. You said yes on December 31

**Done when:** The repository has one plan, and every working copy that is left has open work in it.

<a id="game-1"></a>

#### GAME-1: A test run that plays itself

Size M; step 3; needs [GAME-10](#game-10); partly built; before: Automatic test player.

Every later step changes how files load, how the game is built or how menus work. Each of those needs ten starts and a full game again, and nobody will keep doing that by hand.

**Changed on December 30:** Most of the scripts exist now.

**Today:** Scripts start the game ten times, play a full game, or do a first start with nothing prepared, all without a person. They sit in a private build folder, and somebody still has to look at the pictures.

- Move the scripts into the project
- One command starts the game, picks two teams and lets the computer play
- It reports crashes, freezes, a lost graphics device, missing sound and failed memory requests
- It runs on the original disc, on Revamped, and later with a chosen set of mods
- It notes which game files it used. The test folder was changed by mods before, which made results impossible to compare

**Done when:** One command does ten starts and one full game unattended, and a build broken on purpose is reported as failed.

**First test:** Run the existing scripts on the merged version and list every step that still needs a person.

<a id="game-2"></a>

#### GAME-2: No crash and no freeze, on both discs

Size M; step 4; needs [GAME-1](#game-1); built, needs checking; before: N3.

It is the minimum promise. A mod author also has to know that a crash is theirs and not ours.

**Changed on December 30:** A full game with overtime was clean on December 29.

**Today:** The stadium-loading freeze is fixed. The build of December 29 passed ten starts and a full game with overtime, 50 minutes, with Revamped's files. The build of December 30 passed ten starts and a full game of 61 minutes. The program of January 1 passed ten starts and a full game with Revamped and five more mods, 42 minutes, without a pause over a quarter second.

- Fixed on January 1, 2027, released on January 2: a tester's Dynasty game stood still while loading, because one worker's messages went to no one ([stadium-freeze.md](stadium-freeze.md))
- Done on January 1, 2027, with programs of that evening, side by side on one PC: ten starts of the original game and ten of Revamped, three full games (one original, two Revamped), and one run of 2 hours with two
  games of the original. No crash, no freeze, no report
- A game between two computers can wait for ever at the extra point when nobody touches a controller ([screens.md](screens.md#known-faults))
- Done on January 2, 2027, with the program of ModTest-Alpha-2: ten starts into a match, with Revamped installed over the game files. No crash, no freeze, no report
- One full game with the program of ModTest-Alpha-2: the lost controller, the changed textures, the new tiles and the new way of closing came after the full games above

**Done when:** All of it without a crash, a freeze or a lost graphics device, and a hang writes a report.

<a id="game-3"></a>

#### GAME-3: Know how much memory is left

Size M; step 4; needs [GAME-1](#game-1); built, needs checking; before: Spiky hands fault.

The game still lives inside a PlayStation 3's memory plan. Mods will ask for more than the original did, so this fault gets more likely, not less.

**Today:** Found and fixed on January 1, 2027: two threads wanted the same pool right after the intro, and a start that lost this race loaded for ever. A request now waits for
room, and if none comes, the game ends with a message and a report ([memory.md](memory.md)). In December one start failed to get 7,480 bytes, and the players' hands were broken for that whole
match. That may have been the same race. Every failed request is in the log, with its size and its pool.

- Measured on January 1, 2027 over three full games, both versions: [the table](memory.md#how-much-is-left-the-budget-for-mods). On top of Revamped there are about 12 MB for textures and models, and under 1 MB for animations
- `tools/memory_pools.py` measures it in a running game, so a mod can be checked too
- Try whether the game accepts a larger block, when a mod needs one

**Done when:** The cause is known and fixed, and a table shows the free memory per pool on both discs. That table becomes the budget we give mod authors.

**Risk:** It may turn out to be a real limit of the original. Then the answer is a larger pool, which the game may or may not accept.

<a id="game-4"></a>

#### GAME-4: Prove the game speed

Size M; step 4; needs [GAME-10](#game-10); partly built; before: N6.

A football game that runs 3% fast is a different game. It also has to be settled before anyone mods sliders on top of it.

**Today:** A short comparison with RPCS3 found no difference: clocks, the steps of the simulation, a kick's fall, running and a player's fall ([game-speed.md](game-speed.md)). The game counts in fixed steps of 1/30 s,
and their number per second is right, so mods can build on its timing.

- Throws, and the time from the snap to the throw and to the pass rush
- Kick meter and button-to-action delay
- Length of cutscenes

**Done when:** Every row of the timing table is measured and compared with console footage or an emulator, and each difference is fixed or explained.

<a id="game-5"></a>

#### GAME-5: Listen to a whole game

Size S; step 4; needs [GAME-10](#game-10); built, needs checking; before: N8.

A counter cannot tell that a commentator names the wrong player or that the band never plays.

**Today:** A counter found no gaps in a full game on the test PC. Nobody has listened to one from start to finish for this.

- One full game with headphones
- Note commentary, crowd, band, stadium speaker and menu music

**Done when:** All five are heard, and each wrong or missing sound is written down with its time in the game.

<a id="game-6"></a>

#### GAME-6: Day, night, rain and snow

Size L; step 6; needs [GAME-10](#game-10); partly built; before: N9.

Texture mods are judged against the picture. If our picture is off, every modder corrects for our fault, and their work breaks when we fix it.

**Today:** Field and uniforms are right. A logo on the field that was sometimes noise is fixed since January 1, 2027, and released on January 2 ([field-logo.md](field-logo.md)). Open: crowd cards, a small exposure difference, night lighting, helmet reflections, a crowd that is too bright in rain. Snow was never checked.

- Record the same moment in each weather, by day and by night
- Compare each with the reference
- Fix it, or write down why it stays

**Done when:** Each combination was reviewed, with no unexplained difference left.

<a id="game-7"></a>

#### GAME-7: Road to Glory

Size S; step 5; needs [GAME-2](#game-2); done; before: W11.

1.0 does not wait for this mode, but players have to know what to expect before they start a career.

**Changed on December 31:** You decided that 1.0 does not wait for this mode. It gets a warning label.

**Today:** Tried on January 1, 2027, on the original game: a player was created, one game played, saved, the mode left and loaded again in the second week. Nothing was wrong. With Revamped only the start page was
opened. A whole season was never played, and the launcher, the README and the wiki say so.

**Done when:** What works and what does not is written down, and the label says so before a player starts a career.

**First test:** Create a player and play one game. It takes an evening.

<a id="game-8"></a>

#### GAME-8: Walk through every menu

Size M; step 5; needs [GAME-2](#game-2); done; before: Name entry, missing system calls.

One button that hangs the game is enough to lose somebody's Dynasty.

**Today:** Of the 360 system functions the game can call, 91 are missing and 29 are stand-ins. Most of the missing ones belong to online, shopping and voice chat.

Every tile of the main menu and every mode was opened on January 1, 2027, on both versions: [the list](screens.md). Nothing hung. The online tiles say no and return. Typing a name works. On the way an old
picture was found that stayed behind a new page, and fixed ([upstream.md](upstream.md#a-picture-without-transparency-that-took-the-place-of-another)).

**Done when:** A list of every screen with working, not available or broken, and nothing on it hangs.

<a id="game-9"></a>

#### GAME-9: Two to four players on one PC

Size S; step 4; needs [APP-3](#app-3); built, needs checking; before: Local multiplayer check.

Friends on one sofa is how this game was played.

**Today:** Two controllers against each other work: each picks its own plays, kicks, returns and runs (January 1, 2027, seen in the running game with controllers made up by a script). Pulling one out pauses the match and names it, and it plays on when it is back. The first controller did not do that before. Four have never been tried.

- A full game with two people
- Four controllers, two per side

**Done when:** A full game with two people, and a quarter with four.

### A proper PC program

It behaves like any PC game: windows, monitors, keys, settings that stick, and a useful report when something breaks.

**Finished when:** A new player can set it up, change every setting and come back tomorrow without opening a text file.

<a id="app-1"></a>

#### APP-1: One settings file

Size M; step 3; needs [GAME-10](#game-10); partly built; before: W3.

The launcher, the game's menu and the mods all need one place to read and write settings. Everything in this area waits for it.

**Today:** Designed. Today there are two text files, one for the picture and one for performance, each with its own screen in the launcher.

- One readable file for display, picture, sound, controls and mods
- Each setting is marked: applies now, after a reload, or after a restart
- A wrong value falls back to the default and is reported

**Done when:** Settings survive a restart, a damaged file cannot stop the game from starting, and the old picture file is read once and carried over.

<a id="app-2"></a>

#### APP-2: Windows and monitors

Size M; step 4; needs [APP-1](#app-1); partly built; before: W3, PC1, PC3.

Without it, the first five minutes feel like an emulator.

**Changed on December 30:** Borderless full screen is built.

**Today:** Borderless full screen works, with Alt+Enter while you play, and the picture follows when the window is resized. Choosing a monitor, going back after a bad setting and a lost display are open.

- Window, borderless and a choice of monitor, at any size
- Alt-tab, sleep and an unplugged monitor
- "Keep these settings?" with a return after 15 seconds
- Optional mute in the background

**Done when:** The window mode is changed 50 times without a lost graphics device.

<a id="app-3"></a>

#### APP-3: Keys and controllers

Size M; step 4; needs [APP-1](#app-1); partly built; before: PC4.

Not everybody owns a controller, and those who do want their own layout.

**Today:** Controllers and a fixed set of keys work.

- Every action can be put on any key or button
- Choose which controller belongs to which player

**Done when:** A full game on the keyboard alone, with a changed layout that survives a restart.

<a id="app-4"></a>

#### APP-4: Finish the picture options

Size M; step 5; needs [APP-1](#app-1), [GAME-2](#game-2); built, needs checking; before: W4, W5, W6, R8, PC17, PC18, PC19, PC24, PC25.

They are written. What is missing is proof, and a choice of which ones players see.

**Changed on December 30:** Ultrawide and sizes up to 8K are built.

**Today:** All built and off by default: sizes up to 8K, ultrawide, sharper distant textures, edge smoothing, shadows, contact shadows, HDR, light beams, better grass. Checked in short runs, on one graphics card. Ultrawide has had one match, at 21:9.

- One full game per preset at 1440p and 4K
- Grass in motion, rain and snow
- Ultrawide in menus, replays and other shapes. The title photo has a fix that waits for someone to look at it
- One AMD and one Intel card
- HDR judged by eye on two displays

**Done when:** Each option is offered, marked experimental, or hidden, with the test that decided it. The original PS3 look stays one click away.

<a id="app-5"></a>

#### APP-5: Look like a game, not a tool

Size S; step 5; needs [APP-1](#app-1); not started; **can wait**; before: PC2, release polish.

Small things that decide how finished it feels.

- Game title and icon, no frame counter in the title bar
- A shortcut that starts the game without the launcher
- Skip the intro videos
- Trophies as a small message

**Done when:** Double-click to main menu, with nothing on screen that belongs to a developer.

<a id="app-6"></a>

#### APP-6: Bring your saves

Size S; step 4; needs nothing; done; before: W14.

People have ten-year Dynasties. They will not start over.

**Today:** A Dynasty made in RPCS3 was brought in on January 1, 2027, with the launcher's own code. Its season was started, a week played by super sim and saved, and it loaded again after a new start. A profile and
rosters work too. Not tried: a Dynasty that is years old.

**Done when:** An imported Dynasty plays a week and reloads. RPCS3's own folder is only read.

<a id="app-7"></a>

#### APP-7: One file for a problem report

Size S; step 4; needs [APP-1](#app-1); partly built; before: Crash reports.

Once mods exist, most reports will be about mods. The first question is always which ones, and the file should answer it.

**Today:** Crash reports and a performance log exist, in separate files.

- One button packs the crash report, log, settings, versions and file check
- Later it lists the active mods and their order
- Personal folder names are removed

**Done when:** From the file alone, we can tell which version, which disc and which mods.

<a id="app-8"></a>

#### APP-8: Show the game's questions

Size M; step 4; needs [APP-1](#app-1); built, needs checking; before: Levels 1 and 2 of the PC port plan.

A player should see a question before it is answered. This matters most when it is about a save.

**Changed on December 30:** New. The study of the PS3 parts turned this up.

**Today:** Built on January 1, 2027, and released on January 2. Messages and lists of saves appear over the game and wait for the player, with controller, keys or mouse. Seen in the running game with test questions.
Read from its code, NCAA 14 itself asks for only three messages, none with yes and no, and it picks saves in its own lists, so our code never chose a save for anybody
([dialogs.md](dialogs.md)).

- See one of the game's own three messages in the running game

**Done when:** Each message and each save list the game asks for appears on screen, and the player answers it.

### Asset mods

A folder of files changes the game's look and data. The original files are never written to, and removing the folder brings the original game back.

**Finished when:** Three mods that touch the same uniforms, menus and team data load together, in an order the player chose, on both discs.

<a id="asset-1"></a>

#### ASSET-1: One door for every file

Size M; step 3; needs nothing; partly built; before: W7.

A mod folder that only works for some files is worse than none. All file requests have to pass one spot first.

**Changed on December 30:** The game's own search order is known now.

**Today:** Since January 1, 2027 the three places in our code that turn a name into a path all ask the mod loader last, and it lists folders too ([mods.md](mods.md)). Left is the game's own search: it keeps a list of places to look for a file, each with a priority, and the highest one that has the file wins.

- Put one lookup in front of every route
- Write a log of which file was asked for and which place answered
- With no mods, results stay exactly the same

**Done when:** A test file in the mod folder is found through every route, and with no mods the automatic run gives the same result as before.

**First test:** Log every file request from start to kickoff and check that all of them pass the places we know.

<a id="asset-2"></a>

#### ASSET-2: One mod format

Size L; step 4; needs nothing; partly built; before: W7, .cfxmod.

Every mod depends on it, so it has to be right before the first one is published.

**Changed on December 31:** You chose a new format over extending .cfxmod. That added the design and an export for the editor, so the item grew from medium to large.

**Today:** The format is called `.cfbrmod`: a ZIP with `mod.json` and the files below `disc`, `update` and `saves` ([mods.md](mods.md)). It works for whole files and for single files out of the archives, which are addressed by name or key, and a mod can name the mods that it needs. ASTra 0.5.2 exports and installs it, and a mod that ASTra wrote was seen in the game on January 1, 2027. Settings and a DLL are not in it yet. The .cfxmod packages of the older OpenCFX Editor also have checksums and declared conflicts. Those ideas are worth keeping. Names are known for 8,189 of the 12,785 different files in the game's archives. The rest can be addressed by their key.

- Point at an archive entry by its name key, not its position. Revamped's archives can hold the same entry in another place
- Hold the game version, API version, what the mod affects (picture, data, gameplay), its settings and its DLL
- Read it as a plain folder while someone is working on it, and as one file for sharing
- Done: an export in ASTra, so that authors do not have to learn two formats
- Let ASTra write `needs` for a mod that was made from Revamped's files

**Done when:** A package exported from ASTra loads in the game. One made for the original disc works on Revamped, or says exactly which file does not match.

**Risk:** Two formats can split a small community. The export is what prevents that.

<a id="asset-3"></a>

#### ASSET-3: Replace one file inside an archive

Size L; step 5; needs [ASSET-1](#asset-1), [ASSET-2](#asset-2); partly built; before: W7.

Almost everything lives inside six archives, 6.7 GB in Revamped's version. Revamped ships its own copies, so replacing whole archives would let only one mod win.

**Today:** Built on January 1, 2027 ([mods.md](mods.md)). EA's loose folder mode does not serve these files, so the loader changes an archive's list of contents
while the game reads it. A changed menu package was seen in the game, on the original and with Revamped, also one that grew.

- See a replaced uniform and a replaced helmet in a match
- Find out whether music, films and speech can be replaced this way too

**Done when:** A helmet and a menu picture are replaced and seen in the game, on both discs, and the checksums of all original files are unchanged.

**Risk:** Most files are packages, such as one jersey with all its textures. A mod replaces the whole package, and a single texture goes through ASSET-5.

<a id="asset-4"></a>

#### ASSET-4: Load order and conflicts

Size M; step 5; needs [ASSET-3](#asset-3); partly built; before: W7.

Two uniform packs for the same team are normal. The player needs to see it and decide.

**Today:** The later mod wins, file by file, also against a mod that brings whole archives. The launcher names both mods and the file. It does not see yet when a single file clashes with one inside another mod's archive; the game's log does. The older OpenCFX Editor already resolves order, dependencies and declared conflicts for packages.

- Show clashes with files inside another mod's archive in the launcher too
- Check dependencies before the game starts

**Done when:** Two mods that change the same jersey are reported before the start, swapping them swaps the result, and the log says who won.

<a id="asset-5"></a>

#### ASSET-5: Textures as ordinary pictures

Size L; step 5; needs [ASSET-1](#asset-1); not started; before: X2.

Most people who mod this game are artists. They should be able to work in a paint program without knowing what an archive is.

**Changed on December 30:** Copying textures out of a match works in the web broadcast test.

**Today:** Every texture already passes through our decoder, which computes a checksum. The web broadcast test already copies textures out of a running match.

- A capture mode saves the textures of the current scene as pictures, with their names where known
- A picture with that name in the mod folder replaces the texture
- Fields and jerseys are assembled while the game runs, so their parts are replaced, never the result

**Done when:** Save a helmet texture, paint on it, put it back, see it in the game. At the original size for 1.0; larger ones come right after.

**First test:** Replace one helmet texture by its checksum.

<a id="asset-6"></a>

#### ASSET-6: Data changes, row by row

Size L; step 5; needs [ASSET-2](#asset-2); not started; before: X1.

If each mod ships the whole database, only one data mod can ever be active.

**Today:** The database's tables are decoded and 673 columns have readable names. Team data exists twice: in the game's files and in every roster save.

- A mod says which table, which row, which column and which value
- Several mods merge as long as they do not set the same value
- Decide and document what a roster save overrides

**Done when:** Two mods that change different values of the same team both work, and the same value set twice is reported as a clash.

**First test:** Give Georgia Southern a mascot. By the research it takes two values. It has not been tried.

<a id="asset-7"></a>

#### ASSET-7: Revamped as a layer

Size L; step 6; needs [ASSET-3](#asset-3), [ASSET-4](#asset-4); partly built; before: W7.

Revamped can be updated and combined with smaller mods.

**Today:** The launcher asks for Revamped V21 (`cfbr-v21.cfbrmod`) after setup and puts it over the copy of the game files. It is then a fixed part that is always
on, by the owner's decision of January 2, 2027 ([setup-program.md](setup-program.md#college-football-revamped)). A newer version goes over the older one.
A copy that has Revamped in its files already is recognised and keeps it.
A smaller mod on top still has to bring whole archives. Open: where players get the mod file (7.8 GB, and not ours to hand out without the Revamped team).

- Accept a full set of replacement archives as one mod below all others
- Smaller mods sit on top of it, and of the original game

**Done when:** A uniform mod works on Revamped and on the original game, and V22 goes over V21.

**Risk:** Total conversions that also change the game's program cannot bring that part along, because our program is compiled in advance. Those features have to become a code mod.

<a id="asset-8"></a>

#### ASSET-8: A Mods page in the launcher

Size M; step 5; needs [ASSET-4](#asset-4), [APP-1](#app-1); partly built; before: W8.

Folders and text files are fine for authors, not for players.

**Today:** The page installs, switches, orders and removes mods and shows clashes and what the game said about each at its last start. After two
failed starts in a row the game itself switches the new mods off ([mods.md](mods.md#the-safe-start)). Settings per mod are missing.

- Turn mods on and off, change their order, see clashes
- Settings per mod, taken from its manifest
- Start without mods, once

**Done when:** A player installs three mods, orders them and solves a clash without opening a folder. A mod that crashes on start cannot lock them out.

<a id="asset-9"></a>

#### ASSET-9: Saves remember their mods

Size S; step 6; needs [ASSET-2](#asset-2), [ASSET-8](#asset-8); not started; before: W13.

A Dynasty started with a gameplay mod and continued without it can break in ways nobody will ever explain.

**Today:** Every save already keeps older versions.

- Note the active data and gameplay mods next to each save
- Warn when they differ, and make a backup first

**Done when:** Loading a Dynasty with a different set of mods shows what changed and leaves a backup.

<a id="asset-10"></a>

#### ASSET-10: Right button pictures, our first asset mod

Size M; step 6; needs [ASSET-3](#asset-3); not started; **can wait**; before: PC12.

Players with an Xbox controller want it, and it is a real job for the asset system before outsiders use it.

- Xbox, PlayStation and keyboard symbols, drawn by us
- Chosen from the connected controller, or by hand

**Done when:** Every button hint in the menus and in play matches the device.

<a id="asset-11"></a>

#### ASSET-11: Guide for asset authors

Size S; step 6; needs [ASSET-3](#asset-3), [ASSET-5](#asset-5), [ASSET-6](#asset-6), [GAME-3](#game-3); not started.

An undocumented mod system has one user.

- Three worked examples: a helmet, a team's data, a menu picture
- The memory budget from GAME-3
- What a package may not contain: the game's own files

**Done when:** Somebody outside the project follows it and gets a helmet into the game.

### Code mods

A DLL changes what the game does, through an interface we write, document and keep stable, with a searchable map of the game to show people what to edit.

**Finished when:** Someone who has never seen our source builds a DLL from the kit, and it changes behaviour in a live play.

<a id="code-1"></a>

#### CODE-1: Prove that a hook works

Size S; step 3; needs [GAME-10](#game-10); partly built; before: X1.

Everything in this area depends on one question: can we step in front of any game function without slowing the game down?

**Changed on December 30:** Replacing a function works in matches. The cost of keeping all of them separate is still unknown.

**Today:** Half answered. The speed work already replaces up to 13 game functions with our own code when the game starts, by writing a jump over their first bytes. Every call then lands in our code, direct or through a table, and a build that does this passed ten starts and a full game. But those 13 were kept separate one by one, and the original can no longer be called. In today's build, 1,828 of 1,838 very small functions were merged into at least one of their callers.

- Build once with every function kept separate, on top of the rewritten game code
- Keep the original callable, and let several hooks share one function
- Hook three functions: a large one, a tiny one, and one that is called through a table
- Measure the cost of the new build with no hooks, with the replay benchmark and in a match

**Done when:** All three hooks run on every call, the original still runs when asked, and the build without hooks costs less than 2% (a proposed limit, not a measured one).

**First test:** This item is the first test. Do it right after the merge, before anything else in this area is designed in detail.

**Risk:** Keeping every function separate may cost speed. Then only the functions on the public list stay hookable, and the list grows on request.

<a id="code-2"></a>

#### CODE-2: A game build that accepts hooks

Size M; step 4; needs [CODE-1](#code-1); partly built; before: X1.

The game is compiled on each player's PC, so this change goes into the setup recipe.

**Changed on December 31:** The speed work was released on December 30 and already asked for a new setup. This build asks a second time, so all other recipe changes wait for it.

**Today:** The build already keeps a list of the 13 functions our program replaces, and it stops when that list is out of date. Another 18 game functions carry small fixes of ours.

- Put the result of CODE-1 into the recipe and raise its version number
- Collect every other change to the recipe for the same release, the cleanup included, so that players run setup once more and not several times
- When a mod hooks one of the 13, switch our replacement off
- Refuse hooks on the three do-nothing functions that unrelated code shares

**Done when:** Setup makes the new build on a PC without developer tools, and the automatic run gives the same result as before.

**Risk:** Every player has to run setup again.

<a id="code-3"></a>

#### CODE-3: The DLL loader

Size M; step 5; needs [CODE-2](#code-2), [ASSET-2](#asset-2); partly built; before: X1.

Loading before the game starts means that no hook is ever placed while another thread is running the function.

**Changed on December 30:** A first DLL has run beside a live match.

**Today:** The web broadcast test already works this way. The program loads a DLL by name and hands it a table with a version number, and it ran during a live match. That DLL only reads. The right moment to load mods is known too: after the game's functions are registered and before its first instruction.

- Load only DLLs that an enabled mod names in its manifest
- Check the API version, then call the mod's start function
- If it refuses or fails, skip that mod, say why, and start the game anyway

**Done when:** A good DLL loads, and a broken one, one for a newer API and one that is missing are each skipped with a clear reason.

<a id="code-4"></a>

#### CODE-4: The core interface

Size L; step 6; needs [CODE-3](#code-3); not started; before: X1.

These are the parts every code mod needs, whatever it does. A plain C interface works from C, C++, Rust, C# and others.

- Read and write game memory, with the byte order handled
- Hooks: before, after, or instead of a function
- Call a game function
- Log, settings, mod folder, version

**Done when:** A sample built with a different compiler than ours does all four in a live play.

**Risk:** The renderer now skips memory that nobody wrote to. It notices ordinary writes by itself, but not Windows writing there, for example a file read straight into game memory. The interface has to cover that case.

<a id="code-5"></a>

#### CODE-5: The game interface

Size XL; step 6; needs [CODE-4](#code-4); partly built; before: X1, X5.

Nobody should need to know that a player's state sits 370 bytes into some structure. They should ask for it by name.

**Changed on December 30:** Tackles, big hits and player positions were read in live matches.

**Today:** Seen in live matches: the camera and lights, where players and their models are, and the messages for a tackle and a big hit. Only read from the code: the one function behind all menu calls, the database's query function, 103 player states, and the message for a hit stick.

- Events: start, frame, match loaded, play started, tackle, big hit, play over
- Database: read and change a value
- Players: list, position, state, ratings
- Menus, camera and light, controllers, drawing on top of the picture
- Each function is marked confirmed or experimental

**Done when:** For 1.0: events, database, player list and state, menus and reading the camera are confirmed in live play. Everything else may stay experimental.

**First test:** Log the player states during one play and compare them with the video.

**Risk:** The largest item here. If it runs late, 1.0 ships with fewer confirmed groups, not with unconfirmed ones passed off as stable.

<a id="code-6"></a>

#### CODE-6: The map of the game

Size L; step 6; needs nothing; partly built; before: Function documentation.

This is the answer to "what do I edit?". An interface without a map only helps people who already know the game's insides.

**Changed on December 30:** From 28,053 names to all 96,812, and from 10,693 useful ones to 16,758.

**Today:** All 96,812 functions have a name, but only 16,758 of the names (17%) say what the function does. 5,894 are EA's own, matched from an older EA football game that was released with its debug information. That game also describes the layout of its classes. The search tool works for us, not for the public.

- A searchable page: name, what it does, how sure we are, who calls it, its arguments where known, and whether it can be hooked
- Field names for the classes the interface uses, starting with the player, from the older game's debug information
- The same for database tables, player states and menu functions
- People can send in names, and each keeps its evidence

**Done when:** Someone outside the project finds the function behind a given behaviour, and its arguments, with the map alone.

**First test:** Export the current names into one page and let one modder search it.

**Risk:** EA's own names stay out of the project until you decide about them. The map has to work without them.

<a id="code-7"></a>

#### CODE-7: A mod inspector in the game

Size L; step 6; needs [CODE-4](#code-4); not started; **can wait**; before: X1.

The map shows what we know. The inspector finds what nobody knows yet.

**Today:** A tracing build once recorded which functions the menus call, 25,386 different calls in two minutes.

- Record two moments and show which functions ran only in the second
- Watch a memory value and change it
- Live list of menu calls, database queries, and files as they load
- The name of the texture you are looking at

**Done when:** A modder starts from something visible, such as a juke, and ends at the function behind it without reading generated code.

<a id="code-8"></a>

#### CODE-8: The mod kit

Size M; step 6; needs [CODE-4](#code-4), [CODE-6](#code-6); not started; before: X1.

One download that takes a modder from nothing to a loaded DLL.

- Header, project template, build script, the map, the guide
- Four samples: helmets off, a play-by-play logger, one changed rating, one replaced function
- A licence that leaves modders free to choose their own

**Done when:** On a PC that has never seen our source, the template builds and loads.

**First test:** Helmets off: one value in memory. By the research it exists. It has not been tried.

<a id="code-10"></a>

#### CODE-10: Helmets that come off, the first gameplay mod

Size M; step 7; needs [CODE-4](#code-4); partly built; **can wait**.

It is a real feature people want, and it uses hooks, events, players and settings at once. If it can be rebuilt with the public interface alone, the interface is good enough.

**Changed on December 30:** New. The test build is from December 30.

**Today:** A test build does it in live matches: on a tackle the right player's helmet comes off, tumbles and comes to rest. In one run it worked on four of five tackles. The code is compiled into an older version of the game, not loaded as a mod.

- Find the cause of the jitter, and the tackle that found no player
- Then switch from every tackle to big hits and hit sticks
- The helmet stays off until the next play, and replays show it
- Rebuild it as a DLL that uses only the public interface

**Done when:** Switched on in the launcher, it runs through a full game, and nothing in it uses an interface that others do not have.

**First test:** Measure the jitter while nothing else runs on the PC. Part of it came from stalls in the old version it was built on.

<a id="code-9"></a>

#### CODE-9: Safe by default

Size M; step 6; needs [CODE-3](#code-3), [ASSET-8](#asset-8); not started; before: Crash reports.

A DLL can do anything on the player's PC that the player can. We cannot prevent that, so we have to be honest about it and make recovery easy.

- Ask once per DLL, and again when the file changed
- Say plainly that it has full access to the PC
- A crash report names the active mods and the hook that was running
- After two failed starts, offer a start without mods

**Done when:** A sample that crashes on purpose is named in the report, and the next start works.

### Our own menus

Quit, PC settings, mouse, sharp letters and PC wording inside the game's own menus, built with the same mod system everyone else gets. If it is good enough for us, it is good enough for them.

**Finished when:** With only a controller, a player changes the resolution, keeps it, and exits to the desktop.

<a id="menu-1"></a>

#### MENU-1: Log what the menus ask for

Size S; step 3; needs nothing; not started; before: PC5.

It shows what a list, a toggle and a slider look like in memory, before we build our own.

**Today:** All menu scripts call the game through one function, and 2,699 functions behind it have names.

- Write class, function and arguments of every call
- Open Settings, move a slider, save

**Done when:** A readable log of one visit to the settings menu.

**First test:** Small and useful on its own, so it can start today.

<a id="menu-2"></a>

#### MENU-2: Menu functions of our own

Size M; step 6; needs [MENU-1](#menu-1), [CODE-4](#code-4); started; before: PC6.

A menu script asks for a function by name. If we answer for a new name, menus can reach our code. Mods get the same ability.

**Today:** Our menu script reaches the program through a call that the game no longer needs. It can quit the game, start it again, and read and
change mods and settings ([menus.md](menus.md)). The same for mods is open.

- Answer calls to our own class: quit, read a setting, change a setting, apply
- Pass everything else through unchanged

**Done when:** A menu script calls our function and shows its answer.

<a id="menu-3"></a>

#### MENU-3: Quit

Size M; step 6; needs [MENU-2](#menu-2), [MENU-5](#menu-5); started; before: PC7.

The clearest sign that this is a PC game.

**Today:** The main menu has a Quit tile that asks and then closes the game properly, seen on the original game and with CFBR V21
([menus.md](menus.md)).

- Quit to Desktop in the pause menu, with a warning

**Done when:** Exit works from the main menu and from pause, on both discs, and never during a save.

<a id="menu-4"></a>

#### MENU-4: PC settings inside the game

Size L; step 6; needs [MENU-2](#menu-2), [APP-2](#app-2); started; before: PC8, PC9.

Players look for the resolution in the game's settings, not in a launcher.

**Today:** The Settings menu has PC Settings, with the launcher's display, graphics, picture and performance options and the same files. Most picture
options show at once, the others after a restart that the screen offers. Seen on the original game and with CFBR V21 ([menus.md](menus.md#pc-settings)).

- Controls
- The same page under pause, where a restart must not cost the match

**Done when:** Display, graphics, picture and controls can be changed with a controller, and launcher and game always show the same values.

<a id="menu-5"></a>

#### MENU-5: A tool that edits menu files

Size L; step 6; needs [ASSET-3](#asset-3); not started; before: PC10.

Needed for every new button or screen, ours and everyone else's.

**Today:** ASTra's Menu Editor moves, scales and turns the objects of a menu and changes depth, masks and colors. The older OpenCFX Editor also changes texts and can swap Play and Stop. `tools/menu_script.py` and `game/menus.cpp` add
a script of ours to a menu file on the player's own PC, and the game takes a file that grew ([menus.md](menus.md)). It is for our own
script so far, and cannot add layout.

- Add script and layout to a menu in the player's own copy
- Apply the change to whatever version is installed, original or Revamped

**Done when:** One new button on one screen, on both discs.

**First test:** Change one text so that the file grows, and open that menu.

**Risk:** If the game rejects menu files that grew, new screens are out for 1.0. Quit then uses the existing exit question.

<a id="menu-6"></a>

#### MENU-6: Mod settings inside the game

Size M; step 7; needs [MENU-4](#menu-4), [MENU-5](#menu-5), [CODE-4](#code-4); not started; **can wait**.

A mod with three options should not need its own window.

- A Mods page that lists the settings from each manifest
- The mod is told when a value changes

**Done when:** The setting of a sample mod is changed in the pause menu and takes effect.

<a id="menu-7"></a>

#### MENU-7: Ship it as the first official mod

Size S; step 7; needs [MENU-3](#menu-3), [MENU-4](#menu-4), [MENU-8](#menu-8), [MENU-9](#menu-9), [MENU-10](#menu-10), [ASSET-8](#asset-8); not started; before: PC11.

It proves that a large mod can live in the system, and gives authors a real example to read.

- Pack the menus as an ordinary mod, on by default
- One switch turns it off
- If it fails to load, the original menus appear

**Done when:** With the mod off, the menus are the original ones. With it on, nothing in it uses an interface that others do not have.

<a id="menu-8"></a>

#### MENU-8: Mouse in the menus

Size L; step 6; needs [MENU-2](#menu-2); not started; before: PC14.

On a PC, people reach for the mouse first.

**Changed on December 31:** Moved here from the list for after 1.0, because you want all of the PC menus in 1.0.

- Point, click and scroll in the game's menus
- Show the pointer when the mouse moves, and hide it when a controller is used

**Done when:** A player gets from the main menu into a game, through the settings and out again with the mouse alone.

**First test:** Move the selection of one menu with the mouse. That shows whether a menu can be told which entry is under the pointer.

<a id="menu-9"></a>

#### MENU-9: Sharp letters and logos

Size M; step 6; needs [ASSET-5](#asset-5); not started; before: PC15.

At 1440p and 4K, soft letters are the first thing people see.

**Changed on December 31:** Moved here from the list for after 1.0, because you want all of the PC menus in 1.0.

**Today:** Shapes in the menus and the score bar sharpen with the picture size. Letters and logos stay at 720p detail.

- Larger font and logo textures, loaded like any other texture mod

**Done when:** Menus and score bar look sharp at 1440p and 4K, on both discs.

**Risk:** Larger versions of EA's own pictures cannot be shipped. They have to be made on the player's PC or drawn new.

<a id="menu-10"></a>

#### MENU-10: PC wording

Size S; step 6; needs [MENU-5](#menu-5); not started; before: PC13.

A PC game should not talk about the hard disk drive of a PS3.

**Changed on December 31:** Moved here from the list for after 1.0, because you want all of the PC menus in 1.0.

- Replace texts about the PS3, its hard disk drive and PlayStation Network

**Done when:** No menu and no message mentions the PS3, on both discs.

### Release 1.0

Freeze the interface, prove the whole thing on other people's PCs, and publish it.

**Finished when:** Every line of the 1.0 checklist is ticked, and you say go.

<a id="ship-1"></a>

#### SHIP-1: Two outsiders build a mod

Size M; step 7; needs [CODE-8](#code-8), [ASSET-11](#asset-11); not started.

This has to happen before the freeze. Afterwards every awkward function stays forever.

- One person builds an asset mod, another a code mod
- They get the guides and the kit, and no help from us
- Fix what stopped them

**Done when:** Both mods work, and every question they had to ask is answered in the guides.

<a id="ship-2"></a>

#### SHIP-2: Freeze the interface

Size S; step 7; needs [SHIP-1](#ship-1), [CODE-5](#code-5), [CODE-9](#code-9), [MENU-7](#menu-7); not started.

The promise that makes modding worthwhile: a mod made for 1.0 works in every 1.x.

- API version 1 and package version 1 are final
- New functions may be added, none changed or removed
- A test loads the sample mods on every new build

**Done when:** The rule is written down, and the test fails when someone breaks it.

<a id="ship-3"></a>

#### SHIP-3: Test the release candidate

Size M; step 8; needs [SHIP-2](#ship-2), [APP-6](#app-6), [APP-8](#app-8), [GAME-4](#game-4), [GAME-5](#game-5), [GAME-6](#game-6), [GAME-8](#game-8), [GAME-9](#game-9), [APP-4](#app-4), [ASSET-7](#asset-7), [ASSET-9](#asset-9); not started; before: N3, N7.

Everything tested earlier was tested on another version.

- No mods, sample mods, and Revamped: ten starts and a full game each
- A two-hour run
- A Dynasty season into year two, with a save from before

**Done when:** All of it passes on the exact files that will be published.

<a id="ship-4"></a>

#### SHIP-4: Other people's PCs

Size M; step 8; needs [SHIP-3](#ship-3); partly built; before: N10, N11.

Our own test PC is far faster than most.

**Today:** Two other people have played. A third report, from a four-core PC with integrated graphics, says a steady 30 FPS, but probably with another contributor's version. Nobody has set it up with only the README, and a full setup from the December 30 package was timed on our own PC only. A tester played the December 31 release for 24 minutes on a laptop with a GTX 1650 without a crash, most of it at a steady 30 FPS.

- At least five PCs, with NVIDIA, AMD and Intel graphics among them (a proposed number)
- One four-core PC
- One person who gets nothing but the README

**Done when:** All of them set it up, play a full game and load one mod.

<a id="ship-5"></a>

#### SHIP-5: Update button

Size S; step 8; needs [APP-7](#app-7); built, needs checking; before: W16.

Without it, half the reports will be about versions that are already fixed.

**Today:** Built on January 1, 2027 ([how](setup-program.md#updates)). It was tested with made-up releases. The first real update can only happen with the release after the one that brings it.

- Shows what is new and asks before it downloads
- Keeps settings, saves and mods
- Says so when setup has to run again

**Done when:** An update from the previous version keeps everything.

<a id="ship-6"></a>

#### SHIP-6: Guides, licences and known faults

Size S; step 8; needs [SHIP-1](#ship-1); not started.

People forgive a listed fault, not a hidden one.

- README, player guide, both modding guides, the map
- Licences of everything we ship, and credit and terms for the speed work another contributor gave us
- A list of known faults, with what to do about each

**Done when:** Each open fault we know of is on the list.

<a id="ship-7"></a>

#### SHIP-7: Publish 1.0

Size S; step 8; needs [SHIP-4](#ship-4), [SHIP-5](#ship-5), [SHIP-6](#ship-6); not started.

The line on the field.

- Go through the checklist one last time
- Publish on your word

**Done when:** It is out, and the checklist is complete.

## How the mod system works

This is a design. Names and details can change until [SHIP-2](#ship-2).

### A mod is one folder

While you work on it, it is a folder. To share it, pack it into one file. Both hold a `manifest.json`:

```json
{
  "schemaVersion": 2,
  "id": "example.helmets-off",
  "name": "Helmets off",
  "version": "1.0.0",
  "author": "You",
  "game": "BLUS31159-1.02",
  "api": 1,
  "affects": ["picture"],
  "dependencies": [],
  "conflicts": [],
  "code": "helmets_off.dll",
  "settings": [
    { "key": "sideline", "type": "toggle", "label": "On the sideline too", "default": false }
  ],
  "files": []
}
```

This is a draft of the full format. What works today is the smaller `mod.json` in [mods.md](mods.md) ([ASSET-2](#asset-2)). It keeps what the .cfxmod packages of OpenCFX Editor do well: checksums, dependencies and declared conflicts. Archive entries will be addressed by name key instead of position, because Revamped's archives can hold the same entry in a different place.

### What happens at the start

1. The launcher reads the enabled mods, checks versions and dependencies, and shows clashes.
2. The program starts, sets up the game's memory and registers the game's functions.
3. The file layer opens the mod folders. The last mod in the list wins, entry by entry. Data changes are merged row by row.
4. The loader opens the DLLs named in the manifests and calls each one's start function. That is where hooks are placed.
5. The game's first instruction runs. From here on, hooks and replaced files are simply there.
6. If the game fails to start twice in a row, the launcher offers a start without mods.

### Why hooks need a new game build

Our program can already replace a game function. When the game starts, it writes a jump to our own code over the function's first bytes. Calls from inside the game arrive there, and calls through tables do too. Up to 13 functions are replaced this way today, and a build that does this passed ten starts and a full game. Two things are missing for mods: the original can no longer be called, and a function must exist as a piece of its own.

The second one is the hard part, because the compiler merges small functions into their callers. Counted on December 30 in the newest build, over all 64 compiled files:

| Function size (machine instructions) | Called by a function in the same file | Merged into at least one caller | Merged into all of them |
|---|--:|--:|--:|
| up to 30 | 1,838 | 1,828 | 1,818 |
| 31 to 100 | 1,937 | 621 | 537 |
| more than 100 | 22,341 | 637 | 37 |

A hook on a merged function misses those calls without any warning. So the build has to keep functions separate, as it already does for our 13, and [CODE-1](#code-1) measures what that costs. Hooks belong at the start of a function only: 69,236 instructions of the original appear in more than one compiled function, so a spot in the middle is not one place.

### The interface

A C interface, handed to the mod as one table of functions. "How sure" describes our knowledge of the game, not finished code: none of this is written.

| Group | What it is for | How sure | Based on |
|---|---|---|---|
| Start and settings | Called once before the game starts. Check the version, read your settings, write to the log. | Our own code, no unknowns | Our own code. Nothing about the game has to be known. |
| Memory | Read and change values by name. The byte order is handled, and the renderer is told about each write. | Our own code, no unknowns | Our own code. The helmet value in the sample comes from research and was never tried in the game. |
| Hooks | Run your code before, after or instead of a game function. | Waits for a first test | Replacing a function works today inside our own program, for up to 13 functions. Calling the original afterwards and hooking small functions wait for CODE-1. |
| Events | Be told when something happens, without knowing which function does it. | Partly confirmed in a live match | The messages for a tackle and a big hit were seen in live matches, the one for a hit stick not yet. The functions behind the match and play events still have to be picked. |
| Teams, rosters, ratings | Read and change a value in the game's database by table, row and column. | Read from the code, not confirmed | The query function is found, and 7,546 of 7,614 built-in queries can be read. Changing values from outside was not tried. |
| Players on the field | List the players, see where they are and what they are doing. | Partly confirmed in a live match | Positions, and moving a bone such as the helmet, worked in live matches. The 103 player states were read from the code and never compared with a live play. |
| Menus | Answer a menu script's call, watch the game's own calls, or add functions of your own. | Read from the code, not confirmed | One function handles all menu calls, and 2,699 functions behind it have names. No answer of ours has gone through it yet. |
| Camera and light | Where the camera is, where it looks, and where sun and stadium lamps are. | Confirmed in a live match | Reading was confirmed in live matches. Moving the game's camera was never tried. |
| Controllers | Read what each player presses, or press it for them. | Our own code, no unknowns | Our own code reads the controllers. The scripted test runs already press buttons this way. |
| Drawing on top | Text, boxes and pictures over the finished picture. | Our own code, no unknowns | Our own renderer. Has to be written. |
| Files and textures | Supply a file or texture from code, for example one that you generate. | Waits for a first test | Waits for ASSET-3 and ASSET-5. |

A complete small mod could look like this:

```c
#include <ncaa_mod.h>

NCAA_MOD_EXPORT int ncaa_mod_load(const ncaa_api *api, ncaa_mod *self)
{
    if (api->version < 1) return NCAA_MOD_SKIP;
    api->log(self, "loaded from %s", api->mod_dir(self));

    /* 6 should mean "no helmets". Found by research, not tried in the game. */
    api->write_u32(self, api->symbol("helmet_force_mode"), 6);
    return NCAA_MOD_OK;
}
```

### Who can break what

- A DLL has full access to the player's PC. We say so, ask once per DLL, and ask again when the file changes. There is no sandbox.
- A mod's manifest says whether it affects the picture, data or gameplay. Saves remember the last two.
- A crash report names the active mods and the hook that was running.

## Already decided

- Mods get a new format, and ASTra exports it. (December 31, built in ASTra 0.5.2 on January 1)
- 1.0 does not wait for Road to Glory. The mode gets a warning label. (December 31)
- All of the PC menus belong in 1.0: Exit Game, settings, mouse, sharp letters and PC wording. (December 31)
- An unknown DLL is asked about once, and again when it changes. (December 31)
- The game program is the official v1.02. EA's own file, not the copy with Revamped's texts that we took for it until January 1, 2027.
- The game's archives stay packed. A mod brings only the files it changes.
- The picture is never drawn below 720p, and strong PCs can go up to 8K.
- The frame rate has no limit by default, and the launcher offers one.
- Ray tracing is shelved: the test is kept, nothing ships.
- Online play never uses PSN logins or Sony tickets.

## Decisions for you

The plan follows your answers, and the recommended one where you have not answered yet.

| Decision | Your answer | Recommended | Other options | Why |
|---|---|---|---|---|
| Which mod format? | **A new format** | **Extend .cfxmod.** One format for your Editor and the game. Needs name keys instead of positions, and a few new fields. | A new format: Free design, but the Editor needs an export and authors have two formats to learn. | The Editor's format already has checksums, dependencies and conflicts. |
| Does 1.0 wait for Road to Glory? | **No, Dynasty is enough** | **Yes, unless it turns out deeply broken.** Test it early. If it needs more than a large item, release with a clear warning. | No, Dynasty is enough: Closer to the older plan. The mode gets a warning label. | One evening of testing will show how much is really missing. |
| Do our own menus belong in 1.0? | **All of it** | **Exit Game and settings only.** The rest of the PC menu plan comes later: mouse, sharper fonts, new wording. | All of it: The nicer release, and a much later one. None: The fastest route. Then nobody has tested the menu part of the interface before it is frozen. | They are the best test the interface can get before the freeze. |
| How do we treat unknown DLLs? | **Ask once per DLL, again when it changes** | **Ask once per DLL, again when it changes.** Honest and still usable. | Only DLLs we approved: Safer for players, but makes us the gatekeeper for every mod. Load everything in the folder: Easiest, and the first bad mod will hurt us. | We cannot make a DLL safe. We can make sure nobody runs one without knowing. |
| Do modded games share saves with normal ones? | Open | **Same saves, marked and backed up.** Nothing gets lost, and the player is warned. | Separate saves per set of mods: Cleaner, but people will think their Dynasty is gone. | Save backups already exist, so this is mostly a label. |
| Under which terms do modders use the kit? | Open | **MIT, like the project.** Mods can be open or closed, free or not. | Require open source: More code to learn from, fewer mods. | The project is MIT already. |
| Where does the map of the game live? | Open | **A public page from this repository.** Anyone can search it and send in names. | Only inside the mod kit: Less work, but nobody finds it before downloading. | People decide whether to start by looking something up first. |
| What if 1.0 runs late? | Open | **Drop the five items marked "can wait".** Polish, button pictures, the inspector, the helmet mod and mod settings in the game move to 1.1. | Keep everything: The full plan, whatever it takes. | None of the five is needed for a line on the checklist. |
| May the public map show EA's own function names? | Open | **No, only our own descriptions.** The map says in our words what a function does. EA's names stay in a local file. | Yes, publish them: 5,894 more exact names for everyone. They come from the debug information of an older EA game. | The names are EA's, and nobody has checked whether we may publish them. Adding them later is easy, and taking them back is not. |
| Does the first setup still need RPCS3? | Open | **Yes, as today.** Players use RPCS3 once to decrypt the update's program. The guide shows every step. | No, our setup does it: Easier for players, but our program would have to handle Sony's keys, which we have kept out on purpose. | It is one extra step, done once. |

## What could make this fail

| Risk | What we do |
|---|---|
| Finished work gets lost, or its branches drift apart | The speed work is merged, and the loose pieces of GAME-10 come next. After that, each new piece goes into the main version before the next one starts. |
| The cleanup breaks something that worked | Nothing is removed without a comparison: recorded frames, all tests, then ten starts and a full game. Each removal is a commit of its own, so it can be taken back. |
| All PC menus together make 1.0 late | Mouse, sharp letters and wording do not hold up anything else. You can move them back to 1.1 at any time. |
| Keeping functions hookable costs too much speed | CODE-1 measures it first. Fallback: only functions on the public list are hookable, the way our own 13 are today. |
| The game rejects archive entries or menu files that grew | Tested first in ASSET-3 and MENU-5. Fallback: same-size replacements, and menus that only answer existing calls. |
| Mods run the game out of memory | GAME-3 gives a budget. The launcher warns before a set of mods goes over it. |
| A function has two versions, the original and a faster one from the performance work | The build keeps the list, 13 today. A hook on one of them switches ours off. |
| A mod writes to memory behind our back and the picture goes stale | Ordinary writes are noticed by themselves now. Files read straight into game memory are not, so the interface does that job for mods. |
| A harmful DLL | No technical cure. Ask before loading, name it in reports, start without mods at any time. |
| Mod packages with the game's own files in them | Our tools build packages from changes, and the guide says what may not be shared. We host none that contain EA's files. |
| Mods for the console version that changed the game's program | They cannot load as they are. Data parts carry over, and program changes have to be rewritten as code mods. |

## Rules

- No game files, decrypted programs, generated code, keys or captures in the repository or in a release.
- Original game files are never written to. A mod is a layer on top.
- The game program stays the official v1.02. Because it never changes, an address in the map stays right for good.
- Everything new can be switched off for at least one release.
- No menu, setting or mod may lock a player out of the game.
- "Confirmed" means seen in a live play. Read from code is "experimental".
- Our own mods use only what every other mod can use.
- Publishing happens only on your word.

## After 1.0

| Idea | Note | Builds on | Before |
|---|---|---|---|
| Larger textures, updated while you play | Paint, save, and see it in the running game a second later. | [ASSET-5](#asset-5) | X2 |
| Sound and video in common formats | Drop in a WAV or MP4 and have it converted. Until then, authors replace the original format. | [ASSET-3](#asset-3) | New |
| Small script mods | The game contains its own Lua. A script needs no compiler and is easier to trust than a DLL. | [CODE-5](#code-5) | New |
| Mods for physics, animation and AI jobs | These run in 351 separate small programs from the PS3's helper processors and need their own kind of hook. | [CODE-4](#code-4) | New |
| Free camera and photo mode | The camera is found. Moving it has not been tried. The web broadcast test does draw a match from its own cameras, outside the game. | [CODE-5](#code-5) | PC16 |
| Live game data | Score, clock and box scores for stream overlays and online leagues. Then a Dynasty export. | [CODE-5](#code-5) | X5 |
| A mod browser | Find and install mods from the launcher. Needs hosting, moderation and rules. | [ASSET-8](#asset-8) | New |
| A match as a web page | Works from a recorded match, with its own TV cameras and sound. Open: replays, a fresh live test, and a stream far smaller than today's 175 to 275 Mbit/s. A public page would hand out EA's models and school logos, so settle that first. | [CODE-3](#code-3) | New |
| Online play | Two test games logged in to a community server and stayed connected for 11 minutes, on one PC. Rooms, matches, a second PC and the sign-in in the launcher are open. Community accounts only. | [CODE-5](#code-5) | X7 |
| Online Dynasty | Another community project already answers many Dynasty commands on its own server. It has no licence file, so ask before using its code. | [SHIP-7](#ship-7) | X7 |
| Replace the PS3 parts underneath | Graphics, 351 small programs, timing and system services were mapped on December 30. It buys control over the picture and higher real frame rates, not much speed. It starts with measurements. | [GAME-10](#game-10) | Level 2 |
| Readable source code | The names and class layouts of an older EA game give a start. Rewrite only what a feature or a mod needs, and check each function against the original. | [CODE-6](#code-6) | Level 3 |
| Newer player models | Research only. Put newer meshes on this game's own skeleton, first a helmet that fits the original's space. Players would have to own the other game, and its publisher's terms may forbid it. | [ASSET-3](#asset-3) | New |
| Linux and Steam Deck | First try the Windows version through Proton. | [SHIP-7](#ship-7) | X3 |
| Mac | Possible through the toolkit's Metal graphics. Our Windows picture fixes would have to be made again. | [SHIP-7](#ship-7) | New |
| DLSS, FSR 2 and later, XeSS | Needs to know how every object moved since the last frame. | [APP-4](#app-4) | PC20 |
| Other EA games from the same years | Only if the shared parts turn out to be the same. | [SHIP-7](#ship-7) | X6 |

Ray tracing stays shelved: the test is kept, nothing ships. Also not planned: gameplay that runs faster with the frame rate, graphics card makers' frame generation, unpacking the whole game into loose files, and Ultimate Team.

## Where the old items went

| Before | Now | Note |
|---|---|---|
| N1, N2, N4, N7, W13, W18, PC16 | Done | The starting line |
| N3 Full game without a crash | GAME-2, SHIP-3 |  |
| N6 Correct game speed | GAME-4 |  |
| N8 Complete audio | GAME-5 |  |
| N9 Finish the picture | GAME-6 |  |
| N11 Setup that checks itself | SHIP-4 |  |
| W11 Road to Glory | GAME-7 |  |
| W3 Settings and window modes | APP-1, APP-2 | VSync and the frame limiter count as performance work |
| W4, W5, W6, PC17, PC18, PC19, PC24, PC25 Picture options | APP-4 |  |
| W7 Mod folders | ASSET-1 to ASSET-7 |  |
| W8 Finished launcher | ASSET-8, SHIP-5 |  |
| W14 Import RPCS3 saves | APP-6 |  |
| W16 Update button | SHIP-5 |  |
| PC1, PC3 Good neighbour, safe display changes | APP-2 |  |
| PC2 Clean window, release polish | APP-5 |  |
| PC4 Keyboard play | APP-3 |  |
| PC5 to PC9, PC11 Native menus | MENU-1 to MENU-4, MENU-7 |  |
| PC10 APT patches | MENU-5 |  |
| PC12 Button pictures | ASSET-10 |  |
| PC13, PC14, PC15 Wording, mouse, sharp fonts | MENU-10, MENU-8, MENU-9 | In 1.0 since December 31 |
| X1 Modding platform | CODE-1 to CODE-9 |  |
| X2 HD textures | ASSET-5, then after 1.0 |  |
| X3, X5, X6, X7 Linux, live data, other games, online | After 1.0 |  |
| PC20 Upscalers | After 1.0 |  |
| Automatic test player, local multiplayer, function documentation | GAME-1, GAME-9, CODE-6 |  |
| Sending fixes to ps3recomp | Any time | Good for us, not needed for 1.0 |
| N5, N10, W1, W2, W9, W10, W12, W15, W17, X4 | Performance work | Left out here. GAME-10 brings it in, and SHIP-4 checks it on real PCs |
| R8 Ultrawide | APP-4 | Built since, one match so far |
| PC port plan, step 0 and level 1 | GAME-10, APP-1 to APP-8, MENU-3, MENU-4, SHIP-4 |  |
| PC port plan, level 2: replace the PS3 parts | ASSET and CODE items, APP-8. The rest after 1.0 |  |
| PC port plan, level 3: real source code | After 1.0 | CODE-6 lays the ground |
| PC21, PC22, PC23 Ray tracing | Shelved |  |
