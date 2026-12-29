# NCAA Football 14 PC recomp: roadmap

December 27, 2026, checked against the code, the test runs and the release. This is the one list of what to do and why. It replaces the milestones in
[road-to-good.md](road-to-good.md), the unified roadmap and phase order in [PLAN.md](../PLAN.md), and the order of
work in [optimization-plan.md](optimization-plan.md). Those pages keep the technical detail.

What comes after release 2.0, a game that feels made for PC (native menus, Exit Game, 4K), has its own page:
[pc-port-roadmap.md](pc-port-roadmap.md).

## The four groups

| Group | Test for being in it |
|---|---|
| **Needs** | Without it, nobody can rely on this to play a season. Release 1.0 waits for all of them |
| **Wants** | It makes this clearly better than the console version. Release 2.0 |
| **Nice to have** | Good, small or optional. Done when convenient, never ahead of a need |
| **Huge upside** | Uncertain, but could change what the project is. Each gets a small test first, and more only if the test works |

Size is relative effort: S, M, L, XL.

## Where we are

| Area | State |
|---|---|
| Boot, menus, exhibition plays | Working. Ten boots in a row reached the stadium on an earlier version. One start on December 26 froze while the stadium loaded; the cause is fixed but not released, see N3 |
| Speed in the stadium | A full game on the test PC (Ryzen 9 9900X, RTX 4070) at 720p on 2026-12-25: plays 59.8 FPS, slowest 1% 45; cutscenes 29.9, slowest 1% 20. The game itself asks for 60 and 30 |
| What limits speed | One graphics thread, on the first tester's PC. The test PC and a second tester's (Ryzen 9 5900X, RTX 3070) hold the game's 60 and 30 on average; there only the dips are left. It needs 44% less time per recorded frame since 2026-12-26 ([measurements](performance-baseline.md)) |
| Processor use | Down from 9.0 to 4.8 busy cores in the stadium, now at 60 FPS in plays instead of 29 |
| Full game | Four finished without a crash, two of them in one 2-hour run, all with patches up to 0077. **The published version (0079) has not played a full game yet** |
| Saves, Dynasty | Working on the test PC: settings, an edited roster and Dynasties reload after a restart; a Dynasty went through a whole season into its second year. Every save keeps older versions, and a damaged one repairs itself |
| Road to Glory | **Never verified** |
| Release | [PerfTest-Dev](https://github.com/LtCheeseburger/NCAAFootball14-PS3Recomp/releases/tag/PerfTest-Dev): setup program and performance log. Two other PCs have reported: see N10 |
| Audio | Plays through a full game without a gap on the test PC |
| Picture | Field and uniforms fixed. Crowd, exposure and night lighting still open. Rain works, though the crowd looks too bright in it; snow never checked |

## Needs

| # | Item | Why | Done when | Size | State |
|--:|---|---|---|:-:|---|
| N1 | **Save the work** | Patches 0055-0060, the idle-worker fix, the launcher and the newest documents exist only as uncommitted files on one PC | Committed, pushed, and a fresh clone builds from it | S | Done 2026-12-24: pushed, and a fresh clone lifts, builds (20 minutes with 8 jobs) and reaches live plays. On one PC only, until they pass their checks: the stutter work (W9) and the loading measurements |
| N2 | **Shorter build** | 87.6% of the generated C++ is data decoded as code. The build takes 45-60 minutes and runs out of memory with many jobs. Every other item pays this cost | The lift stops at 016D9F00, the remaining functions match the current ones, and the game still reaches gameplay | M | Done 2026-12-24: a new lift takes 54 s and a full build 24 minutes. Plays run on it |
| N3 | **A full game without a crash** | It is the minimum promise. An older build had a render-thread crash after about 10 minutes that was never explained | Three full games and one 2-hour run with no crash, freeze or lost graphics device, one of the games on original disc data. A hang writes a report | M | **Reopened 2026-12-27.** Passed with patches up to 0077, except on original disc data: three full computer-played games on 2026-12-24, two of them back to back in one 2-hour run, the last in heavy rain at night, and one on 2026-12-25. Patches 0078 and 0079 changed how the graphics thread and the card work together, and their longest run here is about 5 minutes. On 2026-12-26 a test build close to the published one froze once while the stadium loaded. **Cause found and fixed 2026-12-27, not released**: the game cleared a shader patch job's finish signal before the job had read it ([stadium-freeze.md](stadium-freeze.md); `NCAA_SLOT_WAIT=0` goes back, for one release). The stop on three cores was no freeze: the test script had closed the window. Freeze reports now name the build, processor, scene, stuck job and last finished jobs. Two boots with the fix passed. Left: ten boots, then full games on the version to be released, one on an unmodified disc copy |
| N4 | **Saves that survive** | A season is worthless without them. A save used to be written over the only copy | Save, quit, reload and delete work for settings, rosters and Dynasty | M | Done 2026-12-24, rounded off 2026-12-25: all of it checked in the game. A save replaces the old one only when it is complete (patch 0071), carries the right date (0073) and a checksum, and a damaged one gives way to its newest good version when the game starts (0074). Saves live in *Saved Games*, so a new version of the game or a deleted folder does not touch them. The game deletes without asking, but a deleted save is kept |
| N5 | **Stable 30 FPS** | It is the game's own rate in cutscenes; plays run at 60 by the game's own choice | Every scene at 30, slowest 1% at 27 or better, on the test PC | L | Close. Plays 60, cutscenes 30. The 0.8 s stutter after every cutscene is gone (2026-12-25). Scene cuts stall for less time: over a full game the slowest 1% of cutscene frames is 20 FPS, up from 13, and the worst frame 135 ms instead of 383. Since 2026-12-28 the faces of a cut are built without SPU jobs and the memory for its textures is taken ahead: slowest 1% of cutscene frames 27.0 to 27.2 FPS in three short matches, 23.5 to 24.0 without the second change ([how](cutscene-stalls.md)). What is left is the game's own code building the next scene. The stadium load stopped for up to 3 s at a time on the first start of a day, because Windows read `game.dll` piece by piece. Since 2026-12-27 it is read ahead: no stop over 0.5 s in three first starts from a hard disk ([how](loading-pauses.md)). Ten boots and a full game with these changes are open |
| N6 | **Correct game speed** | Clocks are right. Running, kicking, animation and AI timing are unproven | The [timing table](60fps-roadmap.md#does-more-fps-change-the-game) measured at 30 and compared with console footage or an emulator | M | Clocks only |
| N7 | **Dynasty** | The long-term mode, and the reason saves and stability matter | Create, play a game, simulate a full season, recruit, start year two | L | Done 2026-12-24 on the test PC: all five steps, with coach changes and saves in between. The one game played went by Super Sim after the first play |
| N8 | **Complete audio** | Commentary and crowd carry the presentation | One full game with commentary, crowd, band and music, and no gaps | M | No gap in plays on the test PC since 2026-12-25: the sound job is 3.6 times faster (patch 0076), and a late block is bridged (0075). Checked by counting blocks over a full game. Open: listening for commentary, crowd, band and music in one, and slower PCs |
| N9 | **Finish the picture** | Crowd, exposure and night games differ from the reference; weather is unknown | Day, night, rain and snow captures reviewed, each difference fixed or explained | L | Partly done |
| N10 | **Ordinary PCs** | Only one very fast PC has ever run it | Stable 30 on a real 6-core PC | M | First real one measured on 2026-12-26, a Ryzen 5 2600X with a Radeon RX 5500 XT: plays 23 FPS, cutscenes 26, limited by the graphics thread. Patches 0078 and 0079 followed from its log. By the test PC's numbers it should now hold 30 in both; its next [log](perf-test.md) will show. A second PC, a Ryzen 9 5900X with an RTX 3070, averages 59 in plays and 30 in cutscenes, with dips from first-time shaders (from a picture of its summary; the log and its version are not known). It has 12 cores, so it does not settle this item. Since 2026-12-28 the graphics thread and LoopSimulation sleep instead of polling: on four slowed cores of the test PC cutscenes went from 17 to 30 FPS and plays from 33 to about 50 ([how](cpu-threads.md)). Not released |
| N11 | **Setup that checks itself** | Wrong or outdated game files looked like renderer bugs before | A first-run check names the bad file. One other person builds it from the README alone | S | Done on this PC: the release makes the game on the player's PC, checks the files first and needs no build tools ([how](setup-program.md)). Two other people have played on their own PCs, one of them after help with an unusual update file. A setup known to come from the README alone is open |

What N5 still lacks is an end to the stalls at scene changes, mostly outside the renderer. Over a full game the graphics thread needs 9 ms
for a typical stadium frame and 13 ms for the slowest 1% (measured on 2026-12-24). Slower PCs (N10, W10) needed these steps, all done by 2026-12-26:

1. A replay benchmark: the graphics thread runs on recorded commands without the game, so a change can be judged in about a minute.
2. Cheaper draws: stop hashing the same programs, copying unchanged constants and rebuilding identical descriptors (Q2, Q3).
3. Keep meshes that did not change in video memory (M1), and stop waiting for the GPU before each batch (A1).

If a real 6-core PC then falls short of 30 in heavy shots, W1 becomes a need.

## Wants

| # | Item | What the player gets | Needs first | Size | State |
|--:|---|---|---|:-:|---|
| W1 | **Graphics on several cores** (A2, A3) | The speed for 60 FPS and for older PCs. The largest and riskiest engineering item | N5 | XL | Begun 2026-12-28, off by default (`RSX_JOBS=3`, `RSX_RECORD_THREAD=1`): helper threads check the textures and a second thread sends the drawing commands. 0.8 to 1.3 ms less of 7 to 11 ms per recorded frame, about 1 ms less in matches, same pictures ([patch 0091](upstream.md)). Next: checksums and conversion of meshes. Ten boots and a full game are open |
| W2 | **60 FPS in plays** (U2, T4) | Reached on the test PC on 2026-12-24 without changing the game, which asks for 60 itself. Left: the timing table (N6) and slower PCs (W1) | N6 | M | Partly: reached on two fast PCs |
| W3 | **Settings and window modes** (B1, R1, U1) | Borderless, any window size, VSync, frame limiter, a settings file | N1 | M | Not built, but the frame rate can be chosen since 2026-12-28 (X4). With W4 to W6 on, the picture already follows any window size; their choices are in `run\picture.txt` |
| W4 | **16x anisotropic filtering** | A sharp field into the distance. Best result for the effort | - | S | Built 2026-12-27, **not released**. Off by default: [picture options](picture-options.md) |
| W5 | **1080p to 4K rendering** (R2-R4) | The largest visible improvement. The GPU already has room | - | L | Built 2026-12-27, **not released**. Off by default. 4K costs 1.4 to 1.6 ms of GPU time on the test PC. Ten starts up to the kick-off passed. Left: full games at 1440p and 4K, a slower card |
| W6 | **Edge smoothing** | FXAA first, then SMAA, plus sharpening | - | M | Built 2026-12-27, **not released**. Off by default. About 0.1 ms or less each |
| W7 | **Mod folders** | Load College Football Revamped and other mods from a folder, without replacing original files | N3 | M | Not built |
| W8 | **Finished launcher** | Presets, safe start. Folder pickers, file check and setup are done | N11, W3 | M | Partly |
| W9 | **No first-play stutter** | Shaders and pipelines prepared in the background | N5 | M | Built 2026-12-26, **not released**. In one run each, waiting for shaders fell from 2.6 s to 0.02 s once the list of pipelines was known. Left: a slow card, a true first start, a check of the picture in the game |
| W10 | **2013-class PCs at 30** | Four-core machines from the year the game came out | N10, W1 | L | Begun 2026-12-28, **not released**. Four slowed cores of the test PC, still faster than those of an i5-4690K: cutscenes 30 FPS, plays about 50, no stop over 0.12 s ([numbers](cpu-threads.md)). A Haswell processor and a GTX 780 or R9 290X have all that the program asks for. Left: a real one |
| W11 | **Road to Glory** | Create a player, finish a season, reload | N4, N7 | M | Never verified |
| W12 | **Lower input delay** (U5) | Newest controller state on every step, short presses never lost | W3 | S | Not built |
| W13 | **Automatic save backups** | The launcher keeps the last copies of every save, so one bad save cannot end a season. **Done 2026-12-25**: the last 10 of each and one per day for 14 days, put back with **Saves** | N4 | S | Done |
| W14 | **Import RPCS3 saves** | Players bring the Dynasty they already have. **Saves** in the launcher copies them from RPCS3, or from a PS3 once they are unlocked there. A profile and rosters from RPCS3 load in the game (2026-12-25); a Dynasty from there is untested | N4 | M | Built. A Dynasty from RPCS3 is untested |
| W15 | **60 FPS cutscenes, optional** | The game asks for 30 there (`func_00F32B90` sets the interval). Tested 2026-12-24 with `NCAA_CUTSCENE_FPS=60`: 54 FPS on average, and the one shot seen at both rates has the same length and speed ([T4](60fps-roadmap.md#t4-ask-the-game-for-60)). Open: more sound gaps at 60, more shots to compare, a switch in the launcher. 30 stays the default | N6 | S | Tested. No switch in the launcher |
| W16 | **Update button in the launcher** | Testers and players stay on the newest version. Asks before it downloads anything | W8 | S | Not built |
| W17 | **Heaviest jobs as native code** | Lower processor use. The five job workers use about 1.8 cores in plays and the sound job 0.35 (2026-12-25). Rewrite one, compare its results with the generated version on the same input, measure, then decide on the next | N8 | L | Not built |
| W18 | **A game built for the player's processor** | Setup compiles on the player's PC, so it uses AVX2 and FMA where the processor has them. **Done 2026-12-25**, with the same results to the last bit in the tests | N11 | S | Done |

W3 to W6 mostly use the GPU, so they can run beside the speed work. They must not delay N3 to N5.
W4 and W5 are the first visible upgrades to do, then W7.

## Nice to have

| Item | Note | Size |
|---|---|:-:|
| Brightness, contrast, saturation | Built 2026-12-27, off by default: [picture options](picture-options.md) | S |
| Supersampling, FSR 1 upscaling | Built 2026-12-27, off by default | S |
| Sharper shadows | 2x and 4x shadow maps built 2026-12-27, off by default | M |
| Bloom, glare and depth-of-field controls | Built 2026-12-27, original by default | M |
| Ambient occlusion | Built 2026-12-27, off by default | M |
| Better grass | Turf and 3D blades built 2026-12-27, off by default: [picture options](picture-options.md#grass). Not checked in motion, rain or snow | M |
| HDR output | Built 2026-12-27, off by default. Still to be judged by eye on more than one display | L |
| In-game settings overlay | After W3 | M |
| Button icons for the connected controller | Probably a texture swap, after W7 | S |
| Local multiplayer check | Up to 4 pads are supported in code; needs a real test | S |
| Compiler tuning (PGO, LTO) | Gain unknown. After N5 so the profile is right | M |
| Sending general fixes to ps3recomp | Fewer patches for us to carry. Candidates are marked in [upstream.md](upstream.md) | M |
| Benchmark page in the launcher | Collects results from other PCs | S |
| Automatic test player | Plays a match on every new build and reports crashes, freezes and slowdowns. The scripts used for N3 are the start of it | M |
| Free camera and photo mode | Shares its first step with X4. The camera matrix [is found](camera-and-light.md); moving it is not tried | M |
| Dynasty exporter | Stats, recruits and schedules in a spreadsheet or web page. Build it with X5 | M |
| Full function documentation | [29.0% have names](function-naming.md), 11.0% say what the function does. Name what a feature needs, not everything | XL |

## Huge upside

Run the small test before planning anything larger. Ranked by payoff against cost.

| # | Bet | Why it could be big | Why it might work | Small test | Main risk |
|--:|---|---|---|---|---|
| X1 | **A modding platform** | New playbooks, AI, sliders, menus and Dynasty rules, changed in code and not only in data files | The menus are scripts that call the game through **one** function, 0056D39C. 2,699 of the functions behind it already have names | Log every menu call, then change the result of one from outside the game | Gameplay code is less mapped than menus. Better since 2026-12-25: the [player states](gameplay-states.md) are listed, from reading the code and not yet from a live play |
| X2 | **HD texture packs with live reload** | Modern uniforms, fields and helmets, seen in the game seconds after saving | Textures already pass through our decoder with a checksum. Your OpenCFX Editor knows the formats | Replace one helmet texture by its checksum while the game runs | Fields and jerseys are assembled while running, so their parts must be replaced instead |
| X3 | **Steam Deck and Linux** | A portable NCAA 14 | ps3recomp has a Vulkan backend, and its README reports a game running under Proton | Start the current build under Proton and see how far it gets | Four small cores, so it probably depends on W1 |
| X4 | **120 FPS and above** | Modern smoothness with the original game speed | Extra pictures are drawn between the game's own, so physics never changes. The same data enables DLSS and FSR | **Built 2026-12-28, not released**, off by default (`RSX_FPS`): [165 a second on a 165 Hz display, 880 uncapped at 720p, 120 at 4K with every option](in-between-pictures.md). Ten starts up to the kick-off passed. Left: full games | Text and the score bar keep the game's rate |
| X5 | **Live game data** | Stream overlays, league websites and automatic box scores for online leagues | `peek_guest.py` already reads the running game's memory | Show score, clock and down in a browser page | Addresses move, so each value needs a stable route |
| X6 | **More EA PS3 sports games** | One toolset, several games | Much of the work concerns EA's job system, audio and graphics code, which other titles may share | Run the SPU module extractor on a second game you own and count matches | The sharing is an assumption |
| X7 | **Online play and shared Dynasty** | Friends in one Dynasty again | 829 classes already have names, and most are messages to EA's servers | List what the game asks for when Dynasty goes online. Research only | Needs a complete replacement server. The hardest item here, with open legal questions |

**Recommended first bets:** X1 and X2. Both build on W7 and on tools you already have. X5 is a cheap third.

## Order of work

| Stage | Do | Beside it | Move on when |
|---|---|---|---|
| **1. Safe and solid** (N3 is open again) | N3, N4, W13 (N1 and N2 are done) | W15 test | Three full games finish and a save reloads |
| **2. Playable season** | N5, N7, N8 | N6, N9, W3, W4, W14, automatic test player | Scene changes no longer stall and a Dynasty season completes |
| **3. Release 1.0** | N10, N11 | W7, W16, W18, trial of W17, small tests for X1, X2 and X5 | Someone else builds it and plays a season on an ordinary PC |
| **4. Better than console** | W1, W5, W8, W9 | W6, W12, small test for X3 | Graphics work at most 14 ms per frame on the test PC |
| **5. Release 2.0** | W2, W10, W11 | Nice to have | 60 FPS with unchanged gameplay, or a clear answer that it cannot be done |
| **6. Release 3.0** | The [PC port](pc-port-roadmap.md) | | Its own page has the steps |
| **7. Bets that passed their test** | X1 to X7 | | Decided one at a time |

Done on 2026-12-24: saves with automatic backups (N4, W13), Dynasty (N7), the long runs of N3 except the one on original disc data, and the
60 FPS cutscene test (W15). Done on 2026-12-25: the stutter after every cutscene, the sound gaps, saves that repair themselves, and a game
built for the player's processor (W18). Done on 2026-12-26: graphics work nearly halved (patches 0078 and 0079).

**Next, in order** (the owner moved W9 and W1 forward on 2026-12-26):

1. The freeze (N3) and the loading pause (N5): both fixed, ten boots and a full game left.
2. First-play stutter (W9): the remaining checks.
3. Full games on that build, before it is released (N3).
4. Graphics on several cores (W1, W10).
5. Game speed (N6) and the open picture faults (N9).

A crash or a failed setup in a tester's log goes ahead of all of them.

## Not planned

| Item | Reason |
|---|---|
| Running the simulation uncapped | No way to prove physics and AI stay correct. X4 gives the smoothness instead |
| Ray tracing (RTX, DXR) | Owner's decision, 2026-12-27. The [small test](ray-tracing-test.md) showed it is possible; the test program stays, nothing ships |
| Vendor frame generation, hardware MSAA | High cost and poor fit, see [modern graphics](modern-graphics-roadmap.md). |
| Ultrawide | The game itself would have to change its camera, culling and scoreboard. Black bars come with W3 |
| Ultimate Team | Depends on EA's servers |
| Sharing a ready-made game or any game files | Everyone builds from their own copy |

## Rules that do not change

- Measure before and after, three runs each. No claim from one run.
- Every change has a switch back for one release, and the *Original PS3* look stays available.
- Anything that touches the game's threads gets ten boots and a full game.
- No minimum PC is published until a real one has passed.
- No game files, decrypted executables, generated code, keys or captures in git.

## Decisions for the owner

| Decision | Assumed here |
|---|---|
| Does 1.0 need Dynasty? | Yes. Without it, 1.0 could come after stage 1 plus N5, N8 and N9 |
| Does 1.0 need Road to Glory? | No, it is W11 |
| Lowest PC for 1.0 | A modern 6-core. 2013-class PCs wait for W10 |
| Which game data must work | Both the original disc and College Football Revamped. Recent results all use Revamped data, so the original disc needs its own pass in N3 |

## Where the old phases went

| Phase of December 18 | Now |
|---|---|
| 1 Rendering, synchronization, pacing | N3, N9 |
| 2 Processor polling, SPU jobs, threads | N10, W10, W17 |
| 3 Gameplay timing | N6 |
| 4 Stable 30, then 60+ | N5, W1, W2, X4 |
| 5 Graphics settings and renderer | W3-W6, nice to have |
| 6 Launcher | N11, W8 |
| 7 Function inventory | X1 |
| 8 Full documentation | Nice to have |
| Not in the phases: saves, audio, modes, build time, mods | N2, N4, N7, N8, W7, W11 |
