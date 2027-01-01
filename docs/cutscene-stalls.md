# Short stalls when the game cuts to a new scene

Work on card N5b of the [roadmap](history/roadmap-2026-12-27.md), 2026-12-27 and 28, on the test PC (Ryzen 9 9900X, RTX 4070, 720p). Goal: cutscenes at 30 FPS with the
slowest 1% at 27 FPS or better, which is 37 ms.

## What filled the slow frames

A cut to a new scene does in one frame what other frames do not do at all. `NCAA_SLOW_FRAMES=<file>` records what every thread does in such a
frame, and `tools/slow_frames.py` reads it. Three causes were found, in this order of size:

| Cause | Thread | Before | After |
|---|---|--:|--:|
| Faces of the people on the sideline: every face is blended from many shapes, one SPU job after another, and the thread waits for each | LoopRender | 3.6 ms a face, 10 to 21 faces in a cut | 1.2 ms a face |
| Video memory for new textures: a call into the Windows kernel for each | graphics | 0.2 ms a texture, up to 22 ms in a frame | 0.02 ms, up to 0.8 ms in a frame |
| Everything else the game builds for the scene, spread over dozens of its functions | LoopRender, LoopSimulation | | not changed |

What remains is the third. In the slowest frames left, the graphics thread waits for the game.

## Faces

`func_005C1C70` blends the shape of a face and `func_005CA9C0` starts an SPU job, "BodyBlendsHelper", for its vertices. Each job is short, but the
handing over and the waiting are not. The game also has a version of the job for its own processor, which it uses for large faces.

`tools/native_vmx.py` translates the blend from the lifted code into the PC's own vector instructions, statement by statement. It stops at any
statement it does not know. For the vertices it holds the loop of the SPU job itself as host code (`BODY_BLEND`, since December 29, from another
contributor's package). `tools/ppu_hotfix.py` puts both into the generated game code on every build. There is no job and no wait.

- The blend gives the same bytes in 187 of 187 recorded steps.
- The vertices are those of the SPU job to the bit: 2,047 jobs with 423,273 vertices compared in a running match, no byte different.
- Until December 29 the vertices came from the game's own second version, which rounds differently: 6.9% of the bytes were beside the job's in 2,893
  recorded jobs. The new loop needs 40 processor cycles for a vertex, that version 195.
- `tools/test_native_vmx.py` runs the loop on fixed made-up vertices and compares the sum of the result, so a change to it is noticed.
- `tools/test_native_vmx.py` compares every vector operation with the exact one, 200,000 random values each.
- `NCAA_FACES=0` goes back to the SPU jobs.

Tried without success: waking the job threads earlier, leaving out repeated faces, building faces ahead, and finishing them after the cut.

## Video memory for textures

A thread takes blocks of 64 MB from Windows ahead of need, and new textures are placed in them (`rsx_d3d12_texmem.h`, patch 0091). The place of an
old texture is used again when the graphics card is done with it. Without a free block, and for textures over 16 MB, it works as before.
`RSX_TEX_BLOCKS=0` switches it off, `RSX_TEX_TIMES=1` writes a line for each frame with new textures.

On two recorded frames, 150 to 200 new textures took 27 to 42 ms before and 1 to 2 ms after, in three runs each.

## Measuring

The recorder itself stretched some frames at first: it stops a thread for a moment to read its registers, and a thread that is reading from the disk
stops only when the read is done, up to 335 ms later. Threads that do this are now left out after the first time. The picture times in `frames.csv`
are the ones to trust.

Every match below is the same exhibition, played by the computer, about 90 seconds of cutscenes and plays after the first cut. No two matches play alike.

| Match | Graphics changes of patch 0091 | Cutscenes, slowest 1% | Frames over 37 ms | Longest | Drawing work per frame |
|---|---|--:|--:|--:|--:|
| 1 | off | 23.5 FPS | 11 | 74 ms | 5.6 ms |
| 2 | off | 24.0 FPS | 10 | 58 ms | 5.2 ms |
| 3 | off | 23.6 FPS | 12 | 62 ms | 4.9 ms |
| 4 | on, texture blocks off | 23.9 FPS | 8 | 60 ms | 4.1 ms |
| 5 | on | 27.2 FPS | 4 | 50 ms | 4.5 ms |
| 6 | on | 27.0 FPS | 4 | 48 ms | 4.0 ms |
| 7 | on | 27.1 FPS | 3 | 44 ms | 4.1 ms |

The faces are fast in all seven. Match 4 shows that the texture blocks remove the stalls, not the threads. Averages are 30 FPS in cutscenes and
60 in plays in every match; the slowest 1% in plays lies between 49 and 53 FPS with and without the changes. In match 1 the recorder was on.

**The goal is reached in these matches, only just, and with nothing to spare. Open:** a complete game at 720p, and ten boots.
