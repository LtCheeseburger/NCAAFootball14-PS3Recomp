# Replacing the PS3 underneath: the map

December 30, 2026. This covers level 2, items 5 to 7: what the game still relies on, what would replace it, and in what order.

Read from the code and documents of December 30, which are in `main` since December 31. Nothing was built or run.
Sizes (S, M, L, XL), difficulty and order are estimates.

## The short version

- **Speed is no longer the main reason.** The latest build plays 60 frames a second on about 1.5 cores. A native layer mainly buys
  control: materials, effects, mods, higher frame rates and ports.
- **Graphics and SPU jobs are tied together.** Jobs patch graphics data and some may write graphics commands. They cannot be
  replaced fully independently.
- **There is a likely place to draw from:** the engine's own material, mesh and transform calls, above the PS3 graphics library.
  Nothing shows yet that most draws pass through it. That is the first thing to measure.
- **The easy services are where a player notices the change:** dialogs, save list, setup.

## 1. Graphics

### Today

| Step | What happens | Code (lines) |
|--:|---|---|
| 1 | Game code writes PS3 graphics commands into a ring. Six small writers are already native | patch 0115 |
| 2 | The command ring is walked | `cellGcmSys.c` (5,518) |
| 3 | Commands become state | `rsx_commands.c` (1,252) |
| 4 | Draws are recorded and batched for Direct3D 12 | `rsx_d3d12_backend.c` (12,815) |
| 5 | PS3 shader programs are translated to HLSL | `rsx_vp_decompiler.c` (745), `rsx_fp_decompiler.c` (1,966) |
| 6 | PS3 vertex and texture data is decoded | `rsx_gpu_fetch.h`, `rsx_vertex_fetch.c`, `rsx_texture_layout.c`, `rsx_tiling.c` |
| 7 | A second thread submits, with in-between frames | `rsx_d3d12_recorder.h`, `rsx_d3d12_between.h` |

The library files are in `external/ps3recomp/libs/video`.

### What a replacement must handle

Indexed and array draws, inline vertices (menus), blending, stencil, depth bounds, polygon offset, point sprites, copies between
pictures, render-to-texture with mip chains, cube maps, a 16-bit float scene before tone mapping, shader constants patched
inside the program, data read back by the game, and vertex data made by SPU jobs.

### The place to draw from

| Address | What it appears to do | Callers in the code |
|---|---|--:|
| 00F2312C | Bind a shader | 81 |
| 00F247FC | Set an object's position | 78 |
| 00F22208 | Send changed state to the graphics library | 37 |
| 00F1F71C | Find a shader technique by its name | 27 |
| 00F232D0 | Bind a material | 15 |
| 00F19780 | Draw a mesh; the only caller of the indexed draw call | 1 |

The effects themselves are in `qkl_boot.ast`, each with both of its programs. Camera, sun and light values are already located
([camera and light](../camera-and-light.md)). The meanings above rest partly on name matching and have not been traced in a running game.

## 2. SPU jobs

351 modules, all recompiled into `game.dll`. Five workers run the jobs and one thread runs sound, at about 3,000 to 3,900 jobs a
second. The cost of each job has not been measured. "Ran" counts modules that ran in the RPCS3 baseline. Purposes are mostly read
from names.

| Group | Modules / ran | What it does | Native difficulty | Tied to |
|---|--:|---|---|---|
| Face blend | 1 | Blends face vertices | **Done** | |
| Decompression | 6 | LZX, zlib, RefPack, LZMA | Low | Loading |
| Run-length decode, texture compression | | Textures | Low | Textures |
| Shader patch | | Patches pixel program constants | Low to medium | Graphics |
| Skinning, hair, joints | | Player vertices and bones | Medium | Graphics |
| Crowd culling, stadium vertices, command building | | Scene preparation | Medium to high | Graphics commands |
| Sound effects and decoders | 61 / 26 | Mixer, XAS, Layer3, Speex | Medium each, many | Sound thread |
| Audio graph | 24 / 19 | Audio node plugins | Medium to high | Data layout |
| Expression program | 1 | Runs expressions; seen with video decoding | High | Video |
| Animation graph and codecs | 126 / 49 | Clips and blending | High | How play feels |
| Small maths kernels | 180 / 6 | Used by animation | Low each | Animation |
| Physics | 8 / 7 | Contacts, joints, solver | High; results must match | Gameplay |
| AI maths | 1 | Probably AI scoring | Medium to high | Gameplay |
| Job kernel | 1 | Queues and dispatch | Medium to high | Everything |

Jobs can be swapped one at a time through `ncaa_native_replace`. The face blend did this and matched byte for byte over 2,047 jobs.

**To check:** the research found that module names in [spu-modules.md](../spu-modules.md) and the build folders are one module off. Not
re-checked. Confirm it before trusting any per-module figure.

## 3. Threads and timing

A match has 56 threads. The main ones build frames, run game logic, load, read files, decode video and hand out jobs. Most of the
rest are unidentified.

| What sets the pace | Rate today |
|---|---|
| Game limiter for drawing | 65, or 32.5 |
| Game limiter for simulation, in fixed 33.3 ms steps | 60, or 30 |
| A third game limiter | Unidentified |
| Wait on the graphics chip, counted by the display refresh | Every refresh in plays, every second one in cutscenes |
| Sound | 187.5 blocks a second |

Uncapped FPS today draws extra pictures between the game's own, so the game does not speed up. More than 60 real game frames would
mean changing the limiters and proving the game logic accepts it.

Emulated synchronisation: memory reservations on both processor types, watches that wake idle workers, memory transfers, system
mutexes, semaphores and queues, graphics labels, and the engine's own job dependencies. A timing race here caused the
[stadium freeze](../stadium-freeze.md).

## 4. Everything else

The game imports 360 functions: 240 are provided, 29 are stand-ins and 91 are missing. These statuses come from reading the source,
not from running it. Direct system calls are on top of this.

| Service | Today | Replacement | Size | Player notices |
|---|---|---|:-:|---|
| Message dialogs | **No window; answered automatically, default Yes** | A real dialog | S to M | **Yes** |
| Saves | Works, with backups. **No list to pick from; the code chooses** | PC save picker | M | **Yes** |
| First-start setup | Needs RPCS3 to decrypt | Setup from the player's own disc. Needs key handling, avoided so far | M to L | **Yes** |
| Input | Controller works; keyboard acts as a controller | Direct input and rebinding | S to M | Yes |
| Files | PS3 folder layout mapped onto PC folders | One file layer with override folders | M | Yes, for mods |
| Audio output | Works, stereo only | Surround and device choice | S to M | Yes |
| Online | Off by default; sockets work, store mostly missing | Own login and server; remove the store | L | Only if online is wanted |
| On-screen keyboard | Partial | Physical typing | S | A little |
| Video playback | Decoder is inside the game | PC decoder | M | Little |
| Trophies, language, content checks, images, music search | Work, or harmless stand-ins | Settings file | S | Little |
| Voice chat | Mostly missing | Leave out | L | No |
| Threads, memory, time | Mapped onto Windows | Keep. Guest memory only goes away with real source code | L | No |

## 5. Order

| Phase | Work | Why here | Needs a match |
|--:|---|---|:-:|
| A | **Measure** (table below) | Decides whether the graphics seam works and which jobs matter | Mostly |
| B | Dialogs, save picker, input, file layer, audio output | Independent of everything else; overlaps level 1 | To test |
| C | Jobs: shader patch, decompression, textures | Small, and they prove the swap method | To test |
| D | Scene jobs: skinning, hair, crowd, stadium, command building | The renderer needs their output in its own form | Yes |
| E | Renderer at the engine seam, one kind of object at a time, with the old path still there to compare | The largest piece (XL) | Yes |
| F | Sound jobs | Many, but independent; can run beside D and E | To test |
| G | Animation and physics | Highest risk to how the game plays, least gain | Yes |
| H | Real frame rates above 60 | Needs the limiters understood; in-between pictures covers it meanwhile | Yes |

## 6. Phase A: what to measure

| Question | How | Needs a match |
|---|---|:-:|
| How many draws pass through the engine seam? | Count at 01232C84, 012327FC and 01232948, against the renderer's own count | Yes |
| Are those functions live, and which techniques do they use? | Call trace (patch 0056), log technique names | Yes |
| Which jobs write graphics commands? | Trace job memory writes into the command ring | Yes |
| What does each job cost, and how much is still interpreted? | `NCAA_SPU_JOBS`, `SPU_INTERP_STATS`, `tools/spu_jobs.py` | Yes |
| What does the game read back from the graphics chip? | Log readbacks and label waits | Yes |
| How many shaders are there? | List effects in `qkl_boot.ast` and match them to a recorded frame | **No** |
| Which graphics features really run? | Tally commands and formats over existing recordings | **No** |
| What are the module names really? | Compare the lift manifest with the executable | **No** |

One recorded match with all the logs on would answer most of the first five.
