# The documents

The step-by-step pages for players and mod makers are in the [wiki](../wiki/README.md). The pages here explain how something works, or keep what was found.
[roadmap.md](roadmap.md) is the one plan.

## Playing and setting up

| Page | What is in it |
|---|---|
| [inputs.md](inputs.md) | The game files you need, their checksums, and how to decrypt the program |
| [setup-program.md](setup-program.md) | The setup, `game.dll`, the folder `game`, updates, building the launcher, making a release |
| [mods.md](mods.md) | Mods: the `.cfbrmod` format, the folder `mods`, how the loader works |
| [memory.md](memory.md) | The game's own memory: why some starts loaded for ever, and what happens when there is no room, and how much a mod can add |
| [menus.md](menus.md) | Our entries in the game's own menus: how they get there and how they reach the program |
| [screens.md](screens.md) | Every screen of the game: works, not available, or not tried |
| [dialogs.md](dialogs.md) | The messages and save lists a PS3 shows outside the game |
| [picture-options.md](picture-options.md) | Every picture option and what it costs |
| [in-between-pictures.md](in-between-pictures.md) | More than 60 pictures a second at the same game speed |
| [older-pcs.md](older-pcs.md) | What the game needs, steady 30, and the settings a new copy starts with |
| [perf-test.md](perf-test.md) | How a player sends a performance log, and how to read one |
| [release-readme.txt](release-readme.txt) | The README inside the release ZIP |

## The toolkit and the game program

| Page | What is in it |
|---|---|
| [upstream.md](upstream.md) | **Every change to the toolkit**, by patch number: the fault, the fix, the checks. Search it, do not read it through |
| [ps3recomp-notes.md](ps3recomp-notes.md) | The toolkit: how it translates, and what it can do |
| [game-code-rewrites.md](game-code-rewrites.md) | How the translated code is made faster |
| [phase2-analysis.md](phase2-analysis.md) | What the game's program file contains |
| [import-coverage.md](import-coverage.md) | The PS3 system functions the game uses (generated) |
| [spu-modules.md](spu-modules.md) | EA's SPU programs (generated, and read the warning at its top) |

## Graphics

| Page | What is in it |
|---|---|
| [renderer-handoff.md](renderer-handoff.md) | Checks after a renderer change, captures, and the comparison with RPCS3 |
| [camera-and-light.md](camera-and-light.md) | Where the game keeps its camera, sun and lamps |
| [field-logo.md](field-logo.md) | The logo on the field that was sometimes noise, and its fix |
| [ray-tracing-test.md](ray-tracing-test.md) | The ray tracing test. Shelved by the owner, not to be built in |

## Speed and timing

| Page | What is in it |
|---|---|
| [performance-baseline.md](performance-baseline.md) | The measurements. The newest results are linked at its top |
| [cpu-threads.md](cpu-threads.md) | Which thread does what, and how idle threads rest |
| [frame-pacing.md](frame-pacing.md) | When a picture is shown, and which clock decides |
| [stadium-freeze.md](stadium-freeze.md) | The freeze while a stadium loads, and its fix |
| [loading-pauses.md](loading-pauses.md) | The pauses while a stadium loads |
| [cutscene-stalls.md](cutscene-stalls.md) | The short stalls when a scene changes |

## The map of the game's functions

| Page | What is in it |
|---|---|
| [function-atlas.md](function-atlas.md) | The local database of functions, and how to ask it |
| [function-naming.md](function-naming.md) | Where the names come from, and how sure each kind is |
| [game-speed.md](game-speed.md) | Does the game run at the right speed: measured against RPCS3, and where its numbers are |
| [gameplay-states.md](gameplay-states.md) | What each player on the field is doing, and where to change it |
| [address-references.md](address-references.md) | From an address to the code that uses it |
| [dispatch-trace.md](dispatch-trace.md) | Calls through tables, and the objects behind what is drawn |
| [profile-atlas.md](profile-atlas.md) | From a processor profile to the functions in it |

## Research for later

Nothing here is built.

| Page | What is in it |
|---|---|
| [research/loose-files.md](research/loose-files.md) | How the game opens files, for the mod folder (ASSET-1, ASSET-3) |
| [research/snow-and-weather.md](research/snow-and-weather.md) | The game's own snow and weather (GAME-6) |
| [research/native-map.md](research/native-map.md) | Which PS3 parts native code could replace, after 1.0 |

## History

[progress.md](progress.md) is the log of the first weeks. `history/` holds the plans that [roadmap.md](roadmap.md) replaced and dated
measurements. They show why something was done. Their tasks, numbers and "next steps" no longer count.
