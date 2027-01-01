# Resolution scaling roadmap, 720p to 4K

Plan, 2026-12-15. **R3 and most of R1 and R4 were built on 2026-12-27**: see [picture-options.md](../picture-options.md) for what it does and
costs. The class of a surface is decided by its size alone (exactly 1280x720), which was enough for the menus and the stadium scenes seen so
far. R2, borderless and monitor selection are open. The text below is the plan as it was written.

## Recommendation

Keep every guest size, address and pitch exactly as the game set them. Give each host surface its own
**scale factor**, chosen by what the surface is for. Only the host texture grows; guest memory never sees
it. Start with whole multiples (2x = 1440p, 3x = 4K), which avoid fractional pixel errors, then
fractional scales.

Scaling waits for CPU work to pay off in speed, but not to be useful: the GPU has room today (it waits
for the CPU), and scaling adds almost no CPU work. What a 4K frame costs on the GPU is **not measured**.

## Surfaces in a stadium frame, and what to do with each

From captured frames. "Scale" is the proposal.

| Surface | Guest size and format | Class | Scale? |
|---|---|---|---|
| Main scene 0x022B0000 | 1280x720, FP16 | Scene | **Yes** |
| Scene depth | 1280x720 | Scene | **Yes**, same factor as its colour target |
| UI and composite 0x0E560000 | 1280x720, RGBA8 | UI over scene | **Yes**: it also holds the finished 3D image |
| Display 0x0D460000 | 1280x720 | Output | Yes |
| Shadow mask | 640x640 | Screen-space intermediate | Own setting; check the shader first |
| Shadow depth | 1024x1024, depth only | Shadow map | Own setting (1x, 2x, 4x) |
| Bloom and depth of field | 640x360, 320x180, 160x90, 80x45 | Post intermediate | Own rule: blur widths are in texels |
| Exposure | 20x11, then 1x1 | Measurement | **Never** |
| Crowd atlas | 2048x256 with 3 more mips | Generated texture | **Never** at first |
| Field texture 512x512 with 5 mips, jersey normal maps 512x1024 | Generated, some read back by the game | Procedural texture | **Never**: the game reads these bytes |
| Jumbotron | 320x180, FP16 | Scene in a texture | Optional, later |
| Colour tables, palettes | Small | Lookup | **Never** |
| Vertex, skinning and job buffers | - | Simulation data | **Never** |

### Telling them apart

No single test works. Apply these in order and log the class of each surface:

1. **Read back by the CPU or SPUs, or uploaded by them** -> never scale.
2. **Bound as depth only and later sampled with comparison** -> shadow map.
3. **Same aspect and size as the display mode** (1280x720), drawn with a projection -> scene.
4. **Exactly 1/2, 1/4, 1/8 or 1/16 of the scene, drawn with full-screen quads** -> post intermediate.
5. **Has sampled mips, or its size is a power of two unrelated to the display** -> generated texture, never scale.
6. **Otherwise** -> never scale. A wrong "no" is only blurry. A wrong "yes" corrupts.

Where the rules fail, use a per-title table with a comment and a capture that proves the entry. It should
describe the surface (size, format, use), never a fixed address, because addresses move.

## Hard-coded assumptions

| Area | Today | What must change |
|---|---|---|
| Guest framebuffer size | `WINDOW_WIDTH/HEIGHT` 1280x720 in `game/main.cpp`; `cellVideoOut` and `cellResc` report 1280x720 | Keep for the guest. Window and internal size become separate values |
| Backbuffer and depth | `s_d3d.width/height`, 38 uses in the backend | Split into guest size, internal size and output size, one use at a time |
| Render targets | `OffRT.w/h` are both guest size and resource size | Add a scale to `OffRT`; keep guest `w/h/pitch` for matching |
| Viewports, scissor | Taken from the guest, applied directly | Multiply when bound, by the bound target's scale. Scissor rounds outward |
| Pixel coordinates | `_rsx_wpos` in `rsx_fp_decompiler.c` passes host pixels | Divide by scale, so shaders see guest pixels |
| Texture coordinates | Normalised ones are safe. Unnormalised formats divide by `GetDimensions` | Must divide by *guest* size, passed as a constant |
| Screen-space offsets | Games pass 1/1280-style constants | Still valid in guest units: the pattern stays the same size on screen. Softer than native; fix per effect if needed |
| Shadow maps | Fixed size; the game's shader has its own texel offsets | Scaled map with guest offsets gives a smoother edge, not a wrong one. Verify bias |
| Depth buffers | Matched with colour by address and size; some are read as colour (`ds_convert`) | Colour and depth must always share a factor, or D3D12 rejects the pair |
| Post-processing, depth of field, bloom | Chain of half sizes | Scale the chain together, keep weights; compare blur width with 720p |
| Exposure | 20x11 to 1x1 | Not scaled. Its input is read with guest coordinates, so brightness must not change |
| HUD, scoreboard, menus, fonts | Drawn as geometry into the 1280x720 composite | They scale with it. Edges get sharper; glyph textures stay at original detail |
| Video | Decoded to 1280x720 planes; formats that must come from guest memory | Not scaled; filtered up at the end |
| RSX transfers | 0046 copies between surfaces of equal size and pitch | Scale the rectangle. If source and destination scales differ, draw instead of copying |
| Guest memory, pitch, offsets | Readback (0048) matches address and pitch | Unchanged. Readback of a scaled surface must first be resolved to guest size |
| Sampling a rendered surface | Matched by address, format and pitch (0050) | Unchanged. Filtering changes from point to linear may be needed at edges |
| Mip chains built from targets | 0039, 0044 | Guest size only |

## Architecture

```
guest state (1280x720, address, pitch)        <- never changes, used for all matching
        |
   classify surface --> scale s  (1, 1.25, 1.5, 2, 2.5, 3, n/8)
        |
   host texture = ceil(guest size * s)
        |
   bind: viewport * s, scissor * s, constants carry s and 1/guest size
        |
   copy / sample / read back: go through one function that knows both scales
        |
composite at internal size --> output filter --> window at any size
```

The one rule: **no code outside that function may compare or copy host sizes.** Patches 0046, 0048 and 0050
each fixed a surface matched or copied wrongly; a second set of sizes makes that mistake easier.

## Work items

Shared tests for all of them: scale 1 must give byte-identical captures; `test_rt_lookup.py`,
`check_field_mips.py` and `check_blits.py` must pass at **every** scale, since guest data may not change.
Files are in `external/ps3recomp/libs/video` unless noted.

### R1. Window and output separate from internal size

| | |
|---|---|
| Now | One size for everything; no resize handling |
| Limits | The present pass copies 1:1 |
| Proposal | Present through a scaling draw (fit, integer, stretch). Handle resize, monitor and DPI changes |
| Depends on | Settings file |
| Files | `game/main.cpp`, `rsx_d3d12_backend.c` (`composite_present`, swap chain) |
| Complexity / risk | Low to medium / low |
| Performance | One full-screen pass |
| Test / accept | 720p in every listed output size; at 1280x720 output the image is identical to now |
| Class / order | Ready to implement / 1 |

### R2. Surface classes, logged only

| | |
|---|---|
| Now | None |
| Limits | Rules come from stadium frames. Menus, dynasty, weather and other stadiums are unseen |
| Proposal | Implement the rules above and print the class of each surface. Change nothing |
| Depends on | Nothing |
| Files | `rsx_d3d12_backend.c` (`off_rt_get`, depth surfaces, `rt_holding`) |
| Complexity / risk | Low / none |
| Performance | Negligible |
| Test / accept | Survey over menus, three stadiums, day, night, rain, replay: no scene surface missed, nothing read back marked scalable |
| Class / order | Ready to implement / 2 |

### R3. Whole-number internal scale: 1440p and 4K

| | |
|---|---|
| Now | Not possible |
| Limits | The table above |
| Proposal | Scale scene colour, depth and composite by 2 or 3. Shadow and post chains stay at 1x in the first version |
| Depends on | R1, R2 |
| Files | `rsx_d3d12_backend.c`, `rsx_fp_decompiler.c` (window position, unnormalised reads), shader cache version |
| Complexity / risk | High / high |
| Performance | 4x pixels at 1440p, 9x at 4K. GPU cost must be measured: the 720p GPU time itself is not known yet |
| Memory | FP16 scene plus depth: about 11 MB at 720p, 100 MB at 4K, before copies (12 bytes per pixel) |
| Test | Downsample the scaled image to 720p and compare with native: same content, smoother edges |
| Accept when | Full game at 2x and 3x with no new defect; field, crowd, score bar and shadows match 720p in position and brightness |
| Class / order | Requires architectural changes / 3 |

### R4. Fractional scales and render-scale percentage: 900p, 1080p, 1800p

| | |
|---|---|
| Limits | 1.25x and 1.5x give pixel edges that do not line up with guest edges; full-screen passes can show seams |
| Proposal | Factor in eighths. Round target sizes up, viewports exactly, scissor outward. Check passes that cover exactly part of a surface |
| Depends on | R3 |
| Files | As R3 |
| Complexity / risk | Medium / medium |
| Performance | 1.56x pixels at 900p, 2.25x at 1080p, 6.25x at 1800p |
| Test / accept | Edge and seam check on captures at each factor; then as R3 |
| Class / order | Requires architectural changes / 4 |

### R5. Supersampling

| | |
|---|---|
| Proposal | Internal above output, with a good down filter (Lanczos or area) in R1's present pass |
| Now / limits | None / cost grows with pixels |
| Depends on | R1, R3 |
| Files | `rsx_d3d12_backend.c` (`composite_present`) |
| Complexity / risk | Low / low |
| Performance | As the internal size, plus the filter |
| Test / accept | 1440p internal to 720p output shows smoother edges and unchanged colours |
| Class / order | Ready to implement once R3 exists / 5 |

### R6. Scaled shadow and post chains

| | |
|---|---|
| Limits | Blur and filter widths are written in guest texels |
| Proposal | One setting each; scale whole chains, never single levels |
| Depends on | R3 |
| Files | `rsx_d3d12_backend.c` |
| Complexity / risk | Medium / medium: acne, changed blur width, brightness |
| Performance | Shadow maps 4x or 16x pixels; unmeasured |
| Test / accept | Shadow position unchanged, no acne in day and night; bloom width within a pixel of 720p |
| Class / order | Requires profiling / 6 |

### R7. Dynamic resolution

| | |
|---|---|
| Now | The CPU is the limit, so it would do nothing |
| Proposal | Allocate at the largest size; vary only the viewport from measured GPU time |
| Depends on | R4, M0 GPU timestamps, 60 FPS plan finished |
| Files | `rsx_d3d12_backend.c` |
| Complexity / risk | High / high: every read of the scene needs the used size |
| Test / accept | Forced size steps every frame without visible jumps in HUD or exposure |
| Class / order | Requires profiling / last |

### R8. Other aspect ratios: 16:10, 21:9, 32:9

| | |
|---|---|
| Now | 16:9 only. R1 can show 16:9 with bars on any monitor |
| Limits | A wider picture needs the **game** to change: projection, culling (or players vanish at the sides), camera framing, HUD placement, full-screen effects and cut scenes composed for 16:9 |
| Proposal | Bars first. Then find the projection set-up and the culling frustum. 16:10 before 21:9; 32:9 last |
| Depends on | U2 and camera constants (U3) in the [uncapped plan](uncapped-fps-roadmap.md), R3 |
| Files | `game/config.toml`, `tools/ppu_hotfix.py`, renderer for the HUD |
| Complexity / risk | Very high / high |
| Performance | More draws, on the CPU, which is already the limit |
| Test / accept | Circles stay round, HUD complete, no pop-in at the sides over a full game |
| Class / order | Requires reverse engineering; 32:9 is experimental research / after R4 |

## Dependencies

```
settings --> R1 output --> R3 whole scale --> R4 fractional --> R7 dynamic
             R2 classes -^        |----> R5 supersampling
                                  |----> R6 shadows, post
                                  +----> temporal upscaling (modern graphics)
camera constants (RE) ----------------> R8 aspect ratios
```

## Test matrix

Scenes for each cell: menu, team select, coin toss, pre-snap, live play, replay, stadium-wide camera, night game.
**A** = all scenes plus a full game. **B** = all scenes. **C** = pre-snap and stadium-wide camera only.
Rates above 30 in gameplay wait for the 60 FPS and uncapped plans.

| Internal | Scale | Pixels vs 720p | 30 | 60 | 75 | 90 | 120 | 144 | 165 | 240 | Uncapped |
|---|--:|--:|:-:|:-:|:-:|:-:|:-:|:-:|:-:|:-:|:-:|
| 1280x720 | 1 | 1 | A | A | B | B | A | C | C | C | B |
| 1600x900 | 1.25 | 1.56 | B | B | C | C | C | C | C | - | C |
| 1920x1080 | 1.5 | 2.25 | A | A | B | C | B | C | C | C | B |
| 2560x1440 | 2 | 4 | A | A | C | C | B | C | C | - | C |
| 3200x1800 | 2.5 | 6.25 | B | B | C | - | C | - | - | - | C |
| 3840x2160 | 3 | 9 | A | A | C | C | C | - | - | - | C |

Run the 1080p and 4K rows also with output sizes different from internal (720p output from 4K, 4K output
from 1080p). Record GPU time, VRAM, median and 1% low in every cell.
