# The game's camera, sun and lamps

Found 2026-12-27 (PC16 of the [PC port plan](history/pc-port-roadmap.md)). They drive the [light beams](picture-options.md) and the
[ray tracing test](ray-tracing-test.md). The code that reads them is `libs/video/rsx_light.h` (patch 0087).

## Where they are

The game loads them into the vertex shader constants before it draws the scene. The places are the same in all of about 100 recorded frames and in
the live matches below. Matrices are used as *row vector times matrix*. Lengths are **yards**: the field is the plane y = 0, y points up, z runs from goal line
to goal line (-50 to 50) and x across.

| Constants | What they hold | The name in the executable that fits |
|---|---|---|
| c[160..163] | Projection. View space looks along -z | |
| c[164..167] | View: world to camera | `CameraViewMatrix` |
| c[168..171] | Camera to world. Its last row is the camera's position | |
| c[172..175], c[176..179] | Inverse projection and inverse view, both transposed | `gViewProjectionInverse` is not there as one matrix |
| c[208] | Camera position again | `gCameraPos` |
| c[156..159], c[180..183], c[184..187] | For each object: world to picture, object to world, object to camera | `WorldViewProjection` |
| c[204] | xyz: direction **to** the sun. w: how much night it is, 0 to 1 | `gXYZLightDirWenvNightScale` |
| c[205] | The sun's color. w: how much sun is left, 1 by day, 0.3 at night | |
| c[232..235] | Transform into the players' own shadow map | `gLightShadowTransform` |
| c[466].xy, c[467] | The stadium's shadow map: the lean of the light, and half the area it covers, 50 by 100 yards | `gXYZShadowVector`, probably |

A camera is accepted only if the view and its inverse cancel out and nothing in it is out of range or not a number. Otherwise the frame counts as having no camera,
and nothing that depends on it is drawn. That is what happens in menus.

**World position of a pixel:** `away = c / (k + 1 - 2 * depth)`, with k and c from the projection, then `camera + right * x + up * y - back * away`.
`positions()` in [check_light.py](../tools/check_light.py) does it in ten lines.

**The sun's strength.** Lit turf divided by the sun's height and by (1 - night) gives 1.5 to 1.7 in seven day and dusk frames. So the sun fades with the
night amount, which is about 0.8 at night, 0.5 to 0.7 at dusk, 0 to 0.3 by day and 1 in the closed arena.

## The shadow maps

Our documents gave three answers for the 640x640 surface. It holds the **players' shadows**.

| Surface | What it holds |
|---|---|
| 512x512, color, with smaller copies | **The stadium's shadow on the field, seen from above.** `u, v = ((x, z) + y * lean) / (50, 100) / 2 + 0.5`. The stands really are in it. In a match the game draws it once and keeps it |
| 640x640 | The players, flattened onto the field along the light. Above a night amount of about 0.5 the game draws them four times, from four fixed directions like lamps (`useFourWayPlayerShadow`). Afterwards the same memory is reused for the lamps' flares. It is not made from the scene's depth and does not contain the stadium |
| 1024x1024, depth | A box around a few players, for the shadows on their own bodies. No stadium, no field |

At Bryant-Denny Stadium the stands block the sun in the 512x512 map. On the high-school field it is even, because there is nothing tall enough beside
the field. In three older recordings (178, 182, 184 in the list used here) it holds garbage, because the recorder did not save it.

The dark patch on the field in some recorded fly-ins of 13 to 15 December 2026 is not a shadow. `tools/rpcs3ref/check_field_mips.py`
finds a band of the field texture's smaller copies (rows 256 to 767 of level 1 in five of the six checked, levels 2 and 3 in the sixth) that does not match the full-size
picture: the fault patch 0048 repaired on 15 December. A recording from after the repair passes, and the fly-ins of the live matches are clean.

## The lamps

There is no list of lamps in the constants, but the game draws a flare on every one of them, also when it is too faint to see. The corners of those flares
are the lamps' positions in the world. Nothing is guessed.

| | |
|---|---|
| Bryant-Denny | 328 lamps in 42 banks along the roofs |
| High-school field | 40 lamps on 4 masts |
| Closed arena | 169 lamps |
| Color | c[459] of that draw: 0.72, 0.77, 1 |
| Brightness | c[453].x of that draw, 0 (off) to 8 |

Lamps are grouped into at most 48 banks. Where a bank points is **not** in the data. It is taken to point at the field, which is what stadium lamps do.

## The game's own haze

`enableFogHazeScatter` stands for something real: c[434..458] hold haze and scattering values. In four frames (night, dusk, day) exactly one draw reads
them in its vertex program: the sky. No program of the field, the stands or the players does. So the game's haze is live, but only in the sky, and there is nothing to switch on for
the stadium without writing it into the game's shaders. Whether a pixel program uses the lookup table `enableFogHazeScatterLut` was not settled.

## How it was checked

`RSX_LIGHT_DUMP=folder[,first[,every[,count]]]` writes camera, light, depth, scene and stadium shadow map to files, from the game or the replay player.
`python tools/check_light.py folder/*.bin` checks them.

| Check | Result |
|---|---|
| Field flat, recorded frames | 14 of 15 frames with different cameras. The 15th, a close-up, shows too little of it |
| Yard lines, 5 yards apart | 4.99 to 5.04 yards in ten frames |
| Stadium shadow at dusk | The map darkens the turf that is dark in the picture, on 94.8 to 96.3% of the field in three frames |
| Players' shadows | The lean of the light matches the sun's direction exactly in two day frames |
| Live match by day, Bryant-Denny, 7 minutes | Camera found in all 48 samples, across cuts from introduction to plays. In wide shots the field is flat to 0.001 yard and tilted under 0.001 degree, lines 5.01 yards apart. Lamps and shadow map read |
| Live match by day, high-school field, 5 minutes | The same in 32 samples |
| Live match by night (8 PM), Bryant-Denny, 10 minutes | Camera, 328 lit lamps and shadow map found in all 75 samples, from the introduction through kickoff and plays. In the 20 wide shots the field is flat to 0.0004 yard and tilted under 0.0005 degree, lines 5.00 to 5.02 yards apart |

Close-ups measure worse, up to 1.2 degrees of tilt: shoes and blades of grass fill the view, and the field behind them is a narrow strip.

## Not found

- Where each bank of lamps points, and how strong single lamps are.
- One matrix for the inverse of view and projection together. It is not needed: the two parts are there.
- Last frame's matrices for objects, which upscalers need (PC20). They were not looked for.
