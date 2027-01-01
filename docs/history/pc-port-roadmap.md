# NCAA Football 14 as a native PC game: roadmap

Plan, December 27, 2026. Nothing here is built unless it says so.

[roadmap.md](roadmap-2026-12-27.md) makes the recompiled game work, then makes it better than the console. This page covers the step after
that: a game that looks and behaves as if it had been released on PC. Items that already have a number there (W3, W5 ...) keep it
and are only placed in order here. New items are numbered PC1 to PC25. Sizes are S, M, L, XL, as there.

## The goal

Someone who has never heard of recompilation starts the game and notices nothing unusual:

- It opens borderless at the monitor's own resolution, with a sharp picture.
- **Settings** in the game's own menu holds resolution, VSync, frame limit, graphics quality and controls.
- **Exit Game** is on the main menu, and **Quit to Desktop** in the pause menu.
- Button pictures match the controller in their hands. No text mentions a PS3.
- A strong graphics card buys a visibly better picture, such as sharper shadows and light beams.

*Original PS3* stays available as a preset and stays the reference for every comparison.

## What already helps

Checked on December 27 in the executable, the function database and the OpenCFX Editor's research. These findings make several items
smaller than the older plans assumed.

| Finding | Why it matters |
|---|---|
| The menus are APT movies with scripts, and every call from them into the game goes through **one** function, 0056D39C | One hook can add functions of our own that the menus call, such as "set resolution" |
| The settings screens ask the game what to show: `SettingsAdapterClass` has `GetListSettingsCategories`, `GetListSettings`, `GetToggleDetails`, `GetSliderDetails`, and matching adjust and save calls | We may be able to add a *Graphics* category by answering those calls, **without drawing a new screen** |
| The game already has a *Visual Settings* screen (279), *System Settings* (148) and a settings menu under pause (258) | Natural places for our options |
| An exit function and its popup are still in the game: `MiscAdapterClass::GameExitDemo` and `FRONTENDPOPUP_EXITDEMO` (404) | A ready-made "are you sure?" for Exit Game. The function only posts a message; what receives it is unknown |
| Our runtime can already quit cleanly: `ps3_host_quit` tells the game and waits for a save in progress | Exit Game only has to call it |
| OpenCFX Editor runs the main menu's own script and rebuilds its ten tiles | Menu changes can be previewed without starting the game |
| The game's engine sets shader values **by name**: `WorldViewProjection`, `gViewProjectionInverse`, `CameraViewMatrix`, `gCameraPos`, `gXYZLightDirWenvNightScale`, `gLightShadowTransform` | The camera and the light were the main unknowns for ambient occlusion, HDR, upscaling and ray tracing. We now have named places to look |
| It also names **last frame's** matrices: `gBlurPrevLtwViewProjMatrix`, `gBlurPrevViewMatrix`, `gSkinningPrevLast` | Possible source of motion vectors, which DLSS and FSR need. They were rated "very high" difficulty |

A name in the executable proves that code refers to it, not that it is used during a match. PC16 checked it: the camera, sun and shadow values
are live in a match, see [camera and light](../camera-and-light.md).

## Stage 1. Behaves like a PC program

No knowledge of the game's insides needed. Everything later builds on the settings file.

| # | Item | What the player gets | Needs | Size |
|--:|---|---|---|:-:|
| W3 | **Settings file, window modes, VSync, frame limiter** | Borderless, any window size, any monitor. [Design](graphics-settings-design.md) | - | M |
| PC1 | **Good neighbour** | Alt-tab works, sound mutes in the background if wanted, the mouse pointer hides, sharp on scaled displays, survives sleep and an unplugged monitor | W3 | S |
| PC2 | **Clean window** | A game title and icon. The FPS figure leaves the title bar for an optional overlay | W3 | S |
| PC3 | **Safe display changes** | "Keep these settings?" with a 15-second return to the old ones | W3 | S |
| W12 | **Lower input delay** | Newest controller state on every step | W3 | S |
| PC4 | **Keyboard play** | Every action can be assigned to a key, saved in the settings file | W3 | M |

**Move on when:** the window mode can be changed 50 times without a lost graphics device, and settings survive a restart.

## Stage 2. Native menus

The heart of this roadmap. It needs mods to load from a folder at the end, not at the start.

| # | Item | How | Needs | Size |
|--:|---|---|---|:-:|
| PC5 | **Menu call log** | Hook 0056D39C and write class, method and arguments. Open Settings, change a slider, save. This shows what a list, toggle and slider look like in memory | - | S |
| PC6 | **Our own menu functions** | Requests for a class named `PcAdapterClass` go to our code: `Quit`, `GetSetting`, `SetSetting`, `Apply`. Everything else passes through | PC5 | M |
| PC7 | **Exit Game** | See the steps below | PC6 | M |
| PC8 | **Graphics settings in the game's menu** | First try: add a category by answering the `SettingsAdapterClass` calls. If the game refuses, use an APT screen from PC10 | PC5, W3 | L |
| PC9 | **The same settings under pause** | Changes that need new graphics resources apply on closing the menu | PC8 | M |
| PC10 | **APT patches** | A tool that changes a menu's script and layout in the player's **own** files. Needs insertion into scripts, which OpenCFX Editor cannot do yet: today it only swaps Play and Stop, copies placements and edits text, colours and positions | PC5 | L |
| W7 | **Mod folders** | Must replace a single entry *inside* an `.ast` archive. College Football Revamped brings its own archives, so replacing whole files would let only one of the two win | - | M |
| PC11 | **PC menus as a mod** | PC7 to PC10 packed as the first official mod, on by default, one switch to turn off | W7, PC10 | M |
| PC12 | **Right button pictures** | Xbox, PlayStation or keyboard symbols, switching with the last device used | W7 | M |
| PC13 | **PC wording** | Replace texts about the PS3, the hard disk drive and PlayStation Network | PC10 | S |
| PC14 | **Mouse in menus** | Point, click, scroll | PC6 | L |

### Exit Game, step by step

1. **Quit from the window** works today: closing it calls `ps3_host_quit`.
2. **Circle on the main menu** opens the exit popup, and *Yes* quits. This may need no layout change, so it is the first test in the game.
3. **A real tile.** The main menu's layout has exactly ten places and ten tiles. Either an eleventh place is added (PC10), or a tile that
   cannot work without EA's servers gives up its place. Ultimate Team is the candidate.
4. **Quit to Desktop** in the pause menu, with a warning that the game in progress is lost.

`ps3_host_quit` gives the game up to 3 seconds to stop by itself. From the menu that wait should be cut, so that Exit feels instant.

### The settings menu

Same keys as the settings file, so the launcher, the file and the game never disagree.

| Page | Options |
|---|---|
| **Display** | Window mode, monitor, resolution, VSync, frame limit, HDR |
| **Graphics** | Preset, render scale, anti-aliasing, texture filtering, shadows, ambient occlusion |
| **Picture** | Brightness, contrast, saturation, sharpening, bloom, depth of field |
| **Controls** | Buttons, keyboard, vibration, button pictures |
| **PC** | Mute in background, FPS display, skip intro videos |

Rules: only options that work are shown, anything the card cannot do is grey with the reason, and each graphics option says in one
line what it costs.

**Move on when:** a player who only has a controller can change the resolution, keep it, and exit to the desktop. It must work with
the original game and with College Football Revamped.

## Stage 3. Sharp from 1080p to 4K

| # | Item | Notes | Size |
|--:|---|---|:-:|
| W4 | **16x anisotropic filtering** | Built 2026-12-27, off by default: [picture options](../picture-options.md) | S |
| W5 | **1080p, 1440p and 4K rendering** | Built 2026-12-27, off by default. Full games at 1440p and 4K are still to be played | L |
| W6 | **Edge smoothing** | FXAA, SMAA and sharpening built 2026-12-27, off by default | M |
| PC15 | **Sharp menus and score bar** | Shapes sharpen with W5, but letters and logos stay at 720p detail. Larger font and logo textures come through W7 | M |
| X2 | **HD texture packs** | Made by the community, loaded through W7 | M |

**What it costs**, measured on the test PC's RTX 4070 with a recorded frame before the snap (1,765 draws, 1.5 ms at 720p). The estimate made
before it was built multiplied the time by the pixels and came out far too high: shadows and small surfaces do not grow.

| Rendering | Pixels | Estimate | Measured | Left of 16.7 ms (60 FPS) |
|---|--:|--:|--:|--:|
| 1080p | 2.25x | 4 ms | 1.75 ms | 14.9 ms |
| 1440p | 4x | 7 ms | 2.1 to 2.3 ms | 14.4 ms |
| 4K | 9x | 15 ms | 2.9 ms | 13.8 ms |
| 4K, SMAA, sharpening, 16x turf | 9x | | 3.5 ms | 13.2 ms |

So 4K at 60 leaves room for new effects on that card. Slower cards are not measured.

**Move on when:** a full game at 1440p and one at 4K show no new defect. The frame costs above are measured.

## Stage 4. Modern lighting

| # | Item | What the player gets | Needs | Size |
|--:|---|---|---|:-:|
| PC16 | **Find camera and light** | Done 2026-12-27: camera, sun, stadium shadow map and lamp positions, in recorded frames and live matches. [How and what is missing](../camera-and-light.md) | - | M |
| PC17 | **Sharper, softer shadows** | 2x and 4x shadow maps are built (2026-12-27, [picture options](../picture-options.md)). A wider, softer filter is not | W5 | M |
| PC18 | **Ambient occlusion** | Built 2026-12-27, off by default. It reads the projection from the vertex constants, so it did not need PC16 | - | M |
| PC19 | **HDR** | Built 2026-12-27, off by default: highlights from the sun, floodlights and white uniforms | - | L |
| PC24 | **Light beams** | Built 2026-12-27, off by default: beams from the stadium lamps at night, sun shafts where the stands block the sun ([picture options](../picture-options.md#light-beams)) | PC16 | M |
| PC25 | **Better grass** | Built 2026-12-27, off by default: better turf in every view, 3D blades in huddles, close-ups and cutscenes ([picture options](../picture-options.md#grass)). Motion, rain and snow are not checked | PC16 | M |
| PC20 | **DLSS, FSR and XeSS** | 4K quality at a fraction of the cost. Needs motion vectors: try the game's own previous-frame matrices first | PC16, W5 | XL |

B4 (score bar separate from the scene) and B5 (readable depth) are in [modern graphics](modern-graphics-roadmap.md#shared-building-blocks).
The open picture faults in N9 come first: better lighting on top of a wrong exposure only hides the fault.

## Stage 5. Ray tracing

**Shelved by the owner, 2026-12-27. PC21, PC22 and PC23 will not be built or shipped.** The test program and its results stay in the repository, outside the game
and outside releases. The rest of this section is kept as a record.

DXR is the Windows interface; RTX is NVIDIA's name for its hardware. Building on DXR covers NVIDIA RTX, Radeon RX 6000 and later, and
Intel Arc. It is always optional and off by default.

The older plan ruled ray tracing out, because the renderer receives drawing commands and no description of the scene. That is still
the main difficulty. Two things changed the verdict to "worth a small test": the camera and light have names, and there is a good
place to insert the result.

| # | Item | Why this order | Size |
|--:|---|---|:-:|
| PC21 | **Ray-traced sun and stadium shadows** | The most visible effect in this game: the stadium's shadow across the field and every player's shadow under them. The [small test](../ray-tracing-test.md) says yes. The 640x640 surface is not the shadow mask this plan took it for: it holds the players' shadows on the field. So traced shadows would first fill the two field maps, players and stadium | L |
| PC22 | **Ray-traced ambient occlusion** | Reuses the scene built for PC21 and replaces PC18's result | M |
| PC23 | **Ray-traced reflections** on helmets and wet fields | Last and uncertain. A reflection shows things outside the picture, with their materials, and the game does not send us those | XL |

Fully ray-traced lighting is not planned: it would replace every material in the game.

### The small test

**Result, 2026-12-27: yes.** The shadows line up, and building and tracing cost 1.0 to 1.1 ms per frame at 1440p on the RTX 4070. Turning the players' meshes into world
positions inside the game was not measured. [Numbers and limits](../ray-tracing-test.md). The plan was:

One recorded stadium frame, outside the game, before any promise is made:

1. Take each mesh of the frame after its vertex program has run and turn it back into world positions with the camera from PC16.
2. Build the ray tracing scene. Meshes that did not change are already recognised (patch 0065), so the stadium is built once and only
   players are rebuilt.
3. Trace one ray per pixel towards the sun, write the shadow mask, and compare it with the game's own.

| Result | Then |
|---|---|
| Shadows line up and the whole pass costs under 4 ms at 1440p on the RTX 4070 | Build PC21 |
| Things outside the picture cast no shadow | Add the meshes of the game's own shadow pass, which must include them |
| The camera cannot be recovered for every mesh, or rebuilding players is too slow | Stop. PC17 and PC18 remain the best lighting |

Our shaders are compiled for shader model 5.0 and ray tracing needs 6.5. Only our new passes need the newer compiler, and they can be
compiled before release. The game's own shaders stay as they are.

## Stage 6. Release polish

| Item | Note | Size |
|---|---|:-:|
| Start without the launcher | A shortcut goes straight into the game; the launcher stays for setup, mods and saves | S |
| Skip intro videos | A setting on the PC page | S |
| First-start choice of preset | From a short test of the card, never from its name | M |
| W9, no first-play stutter | A native game does not hitch the first time a stadium loads | M |
| Trophies as PC notifications | Small popup and a list in the launcher | M |
| Ultrawide | Bars with W3. A true wide picture needs PC16 and changes to the game's own camera and culling | XL |
| Photo mode and free camera | Also starts from PC16 | M |

## Order of work

| Step | Do | Result |
|--:|---|---|
| 1 | W3, W4 | Borderless window and a visibly sharper field |
| 2 | PC5, PC6, then Circle to exit | First native menu action |
| 3 | PC16, beside step 2 | Done: [camera and light](../camera-and-light.md) found, stage 4 is realistic |
| 4 | PC8, PC9 | Settings inside the game |
| 5 | W5, W6 | 1440p and 4K |
| 6 | W7, PC10, PC11, PC12 | Exit Game tile and menus as a mod |
| 7 | Ray tracing small test | Done: [possible](../ray-tracing-test.md), then shelved |
| 8 | PC17 to PC20 | Modern picture |
| 9 | Stage 6 | Release 3.0 |

Steps 1 to 3 are small and can start now. Nothing here goes ahead of an open **need** in [roadmap.md](roadmap-2026-12-27.md): a crash, a lost save
or a failed setup always comes first.

## Rules

- **No EA files in a release.** A changed APT movie still contains EA's work. We ship the *change*, and setup or the launcher applies it
  to the player's own copy. Pictures and texts that we made ourselves can be shipped.
- **Menus must never lock anyone out.** If the PC menus fail to load, the original menus appear and the settings file still works.
- **Settings change the picture, not the football.** Anything that touches timing, camera or gameplay is a separate group and off.
- **Each new effect shows its cost** on the test PC and on one slower card before a preset includes it.
- The rules in [roadmap.md](roadmap-2026-12-27.md#rules-that-do-not-change) apply as well.

## Decisions for the owner

| Decision | Assumed here |
|---|---|
| Where does Exit Game go? | In place of Ultimate Team at first, its own tile once PC10 can add one |
| Which look is the default? | The enhanced picture at the monitor's resolution, with *Original PS3* one click away |
| Does the launcher stay? | Yes, for setup, mods, saves and updates. Playing should not need it |
| Is ray tracing part of 3.0? | No, it is shelved (2026-12-27). 3.0 is stages 1 to 3, the parts of stage 4 that worked, and polish |

## What could make this fail

| Risk | What we would do |
|---|---|
| The game rejects menu files that grew. This has never been tested in the game | Test one changed text early in PC10. If it fails, use PC8's route, which changes no files |
| The settings screen does not accept a new category | Reuse *Visual Settings*, whose place in the menu already exists |
| College Football Revamped changes the same menu scripts | Apply our change to whatever script is installed, and check for it at start. Test both versions every release |
| The named camera values are not used in matches | Find the matrices by comparing shader constants between frames, as the [older plan](uncapped-fps-roadmap.md) describes. Slower, same goal |
