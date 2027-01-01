# Ray-traced shadows: the small test

Done 2026-12-27, as planned in the [PC port plan](history/pc-port-roadmap.md#the-small-test). It is a program of its own, `tools/raytest`; nothing of it is in the game.

**Shelved by the owner the same day: it will not be built into the game or shipped.** The program stays here as a record.

**Verdict: yes.** The shadows line up with the game's own, and building the scene and tracing it takes 1.0 to 1.1 ms per frame at 1440p on the RTX 4070, against a limit of
4 ms. What stands between this and a feature is not the rays but handing the meshes over, see below.

## What it does

1. `export.py` runs the vertex program of every draw of a recorded frame and turns the result back into world positions with the [camera](camera-and-light.md).
2. `scene.py` splits them into the stadium (the same in two views) and everything that moves.
3. `raytest.exe` builds both, traces one ray per pixel from the recorded depth to the sun, and times each step on the graphics card.
4. `compare.py` lays the result over the game's picture and shadow map.

## Do the shadows line up?

| Frame | Compared with | Result |
|---|---|---|
| Dusk, Bryant-Denny (255) | The game's stadium shadow map, 1.48 million field pixels | Agree on 99.8%. The shadows overlap by 99.5% |
| Day, a play on the high-school field (264) | The players' shadows in the picture | Turf inside the traced shadows is 0.28 times as bright as beside them. Of 169 shifts tried, up to 12 pixels each way, no shift at all fits best |
| Day, Bryant-Denny (210) | By eye: goalpost, mascot | In the same places. The game draws the goalpost's shadow as broken dashes, the rays draw it whole |

What the rays add: shadows of the stands on the stands and the crowd, of players on each other, and of posts, fences and benches. At dusk the game gives every
player four faint shadows from fixed directions. The rays give one, from the sun.

## What it costs

Median of 150 frames on the RTX 4070, three runs each. The runs differ by under 0.01 ms, except the first of frame 264 (1.10 against 0.99 ms).

| Frame | Triangles, stadium + moving | Stadium, built once | Moving, every frame | Both joined | Rays, 1080p | Rays, 1440p | **Per frame, 1440p** |
|---|--:|--:|--:|--:|--:|--:|--:|
| 255, dusk | 227,103 + 181,811 | 0.84 ms | 0.53 ms | 0.03 ms | 0.29 ms | 0.51 ms | **1.06 ms** |
| 210, day | 227,103 + 202,368 | 0.85 ms | 0.57 ms | 0.03 ms | 0.21 ms | 0.37 ms | **0.96 ms** |
| 264, a play | 190,942 + 192,947 | 0.81 ms | 0.58 ms | 0.03 ms | not run | 0.39 ms | **0.99 ms** |

Adjusting last frame's structure instead of building it again takes 0.13 to 0.17 ms instead of 0.53 to 0.58. It needs the same meshes in both frames. The two structures take 23 to 26 MB.

## What it leaves out

- **Running the vertex programs a second time** for the world positions of the moving meshes, about 130,000 to 150,000 vertices in 670 to 820 draws. The test did that beforehand on the
  processor, so its cost is **not measured**.
  A limit is known: the whole original frame, every vertex and every pixel, takes the card 0.7 to 0.9 ms at 720p, so this part takes less, and the total stays under 2 ms.
  The processor has to issue those draws again, and that is the scarcer resource on ordinary PCs.
- **See-through meshes**: crowd, nets, fences drawn with holes. They need their textures in the ray tracing pass. Without that they cast no shadow, or a solid one.
- **Meshes outside the picture.** The game leaves out what the camera does not see. One frame alone misses parts of the stands that shade the field, so the stadium here is put together from
  several views. The players' shadow pass holds only the players it draws, already flattened, so it does not help. A feature has to collect the stadium over the first seconds of a match.
- **Soft edges.** One ray per pixel gives hard edges. The game's are soft. That needs more rays or a filter.
- Any card but the RTX 4070.

## If it is built (PC21)

The plan was to fill the game's 640x640 "shadow mask" with traced shadows. That surface holds [only the players, seen from above](camera-and-light.md#the-shadow-maps), so it cannot carry shadows on
the stands or on bodies. The simplest first step that leaves the game's shaders alone is to fill the two field maps, 640x640 and 512x512, with traced shadows. Shadows on the stands would need a
new pass that darkens the finished scene, and that pass has to know how much of a pixel's light comes from the sun, which the game does not store.

Order: collect the stadium, write world positions of moving meshes on the graphics card and measure that, then the two field maps.

## Running it

```powershell
tools\raytest\build.bat <folder>
```

Then set `RAYTEST_DECOMP` to `<folder>\decomp.dll` and run `export.py`, `scene.py`, `raytest.exe` and `compare.py`; each explains its arguments in its first lines. The depth comes from
`RSX_LIGHT_DUMP` with the replay player. `RAYTEST_DEBUG=1` turns the debug layer on and `RAYTEST_WARP=1` uses the software renderer. Use that first after a change: a wrong index once
hung the graphics card, and the program now refuses those.
