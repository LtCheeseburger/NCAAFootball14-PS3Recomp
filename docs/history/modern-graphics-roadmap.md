# Modern graphics roadmap

Plan, 2026-12-15. What has been built since is in [picture options](../picture-options.md): render scale, FXAA and SMAA, sharpening, anisotropic
filtering, FSR 1, shadow size, bloom, glare and depth-of-field strength, ambient occlusion, HDR and colour. The rest is not built. All of it is optional and off in the *Original PS3* preset
([graphics-settings-design.md](graphics-settings-design.md)). The order is correctness, then speed
([60fps-roadmap.md](60fps-roadmap.md)), then resolution
([resolution-scaling-roadmap.md](resolution-scaling-roadmap.md)), then this.

## What each kind of feature needs

| Kind | Who does the work | Examples |
|---|---|---|
| **Host** | Our renderer alone | Anisotropic filtering, FXAA, SMAA, sharpening, VSync, shadow map size, film grain |
| **Host + identify** | Our renderer, once we know which draw, surface or constant is which | Ambient occlusion, bloom strength, HUD split, HDR |
| **RE** | The game's code or data must be understood first | Motion vectors, field of view, draw distance |
| **Game change** | The game must behave differently | Crowd density, LOD, wider aspect ratios |
| **Assets** | Files supplied by the user | Replacement textures |

We see GPU commands, not a scene. The renderer receives draws, shaders, 468 vertex constants and textures. It is not told "this
is a player", where the light is, or what the camera matrix is. That is the real cost of most items below.

*2026-12-27: the executable refers to camera, light and previous-frame matrices by name, so B6 and B7 may be easier than rated here, and
ray tracing got a [small test](../ray-tracing-test.md) and was then shelved. Not yet checked in a running match. See the [PC port roadmap](pc-port-roadmap.md#what-already-helps).*

## Shared building blocks

Most features wait on one of these. Build them in this order.

| # | Block | What it gives | How | Complexity | Class |
|--:|---|---|---|---|---|
| B1 | Settings file | Switches | See the settings design | Low | Ready to implement |
| B2 | GPU timestamps | Cost of every pass | M0 in the 60 FPS plan | Low | Ready to implement |
| B3 | Pass map | Names for passes: shadow, scene, post, UI, display | Surface classes (R2) plus program signatures | Medium | Ready to implement |
| B4 | UI split | Scene without HUD | Find the first UI draw after tone mapping. The HUD and the scene share surface 0x0E560000 | Medium | Requires reverse engineering |
| B5 | Linear depth | Distance per pixel | Scene depth exists. Needs near and far planes, from constants or depth range | Medium | Requires reverse engineering |
| B6 | Camera matrices | View, projection | Find their constants per program. Some may be pre-multiplied | High | Requires reverse engineering |
| B7 | Motion vectors | Per-pixel movement | Camera from B6; objects from draw matching (U4 in the uncapped plan) | Very high | Experimental research |

```
B1 settings --+--> display options, post adjustments, anisotropy, replacements
B2 timing ----+--> anything with a GPU cost
B3 pass map --+--> FXAA/SMAA, shadow size, bloom/DOF controls
              +--> B4 UI split --> HDR, scene-only AA, sharpening, grain
              +--> B5 depth ----> SSAO/GTAO, contact shadows, fog
                    +--> B6 camera --> SSR, FOV, camera motion blur
                          +--> B7 motion --> TAA --> DLSS / FSR / XeSS --> frame generation
R3 internal scale ------------------------------^
```

## Conventions

- **Files:** unless a row says otherwise, `external/ps3recomp/libs/video/rsx_d3d12_backend.c`, changed through
  `patches/ps3recomp`. Display items add `game/main.cpp`.
- **Performance:** stadium frames are limited by the CPU and the GPU waits. GPU-only features may therefore cost no FPS
  *today* and will cost some once the CPU work is fixed. No cost is known. Each feature must be measured with B2
  on the test PC and one slower GPU before a preset includes it.
- **Testing, all features:** off = captures identical to a build without the feature; on = capture set of menu, pre-snap, play, replay, night,
  rain, stadium-wide; a full game without errors from the D3D12 debug layer.
- **Acceptance, all features:** the tests above, its cost written into the settings help, and no change to HUD legibility unless
  intended. Extra conditions are in each section.
- **C / R** = complexity / compatibility risk: L low, M medium, H high, VH very high.
- **Order:** 1 first wave, 2 after the pass map, 3 after depth and camera, 4 research.

## Display

Accept when: switching 50 times leaves no device removal or leak, and alt-tab, sleep and monitor unplug recover.

| Feature | Today and limits | Proposal | Needs | C / R | Kind | Class | Order |
|---|---|---|---|---|---|---|--:|
| Windowed, borderless | Fixed 1280x720 window, Alt+Enter disabled | Window styles, resize handling (R1) | B1 | L / L | Host | Ready to implement | 1 |
| Exclusive fullscreen | None. Flip-model borderless normally gives the same latency on Windows 11 | Only if measurements show a gain | R1 | M / M | Host | Requires profiling | 4 |
| Resolution, monitor, refresh rate | Default adapter output | List outputs and modes through DXGI | R1 | L / L | Host | Ready to implement | 1 |
| VSync, limiter | `D3D12_VSYNC` only | U1 in the uncapped plan | B1 | L / L | Host | Ready to implement | 1 |
| Render scale | None | R3, R4 | R1-R3 | H / H | Host + identify | Requires architectural changes | 2 |
| Aspect ratio | 16:9 | Bars now; wider needs R8 | R8 | VH / H | Game change | Requires reverse engineering | 4 |
| Field of view | Set by the game's camera | Change the projection and the culling frustum together | B6 | H / H | Game change | Requires reverse engineering | 4 |
| HDR output | The scene is FP16 until tone mapping, then RGBA8 | Replace the tone mapper for HDR; keep UI at a fixed white level | B4 | H / M | Host + identify | Requires reverse engineering | 3 |

## Anti-aliasing and upscaling

Every target seen in captures is single-sampled, so *original* anti-aliasing means none.

Accept when, also: no smeared HUD, no trails behind the ball, players or yard lines, stable crowd.

| Technique | Motion vectors | Camera, projection | Jitter | Depth | Reactive mask | Exposure | UI split | History |
|---|:-:|:-:|:-:|:-:|:-:|:-:|:-:|:-:|
| FXAA | - | - | - | - | - | - | Better with | - |
| SMAA 1x | - | - | - | - | - | - | Better with | - |
| MSAA | - | - | - | Multisampled | - | - | - | - |
| Spatial upscaling (FSR 1), sharpening | - | - | - | - | - | - | Yes | - |
| TAA, temporal supersampling | Yes | Yes | Yes | Yes | Useful | Useful | Yes | Yes |
| DLSS Super Resolution | Yes | Jitter values | Yes | Yes | Optional | Optional | Yes | Kept by the library |
| FSR 2 and later | Yes | Near, far, vertical FOV | Yes | Yes | Recommended | Optional | Yes | Kept by the library |
| XeSS | Yes | Jitter values | Yes | Yes | Optional | Optional | Yes | Kept by the library |
| Frame generation | Yes | Yes | With the upscaler | Yes | - | - | Yes | Yes |

Check this table against each vendor's current SDK guide before starting; requirements change between versions.
"Depth reconstruction" is B5.

| Feature | Today and limits | Proposal | Needs | C / R | Kind | Class | Order |
|---|---|---|---|---|---|---|--:|
| FXAA | None | One pass before the HUD; before presenting until B4 exists (softens text) | B1, B3 | L / L | Host | Ready to implement | 1 |
| SMAA 1x | None | Three passes, same place | B3 | M / L | Host | Ready to implement | 2 |
| MSAA | All targets and pipelines single-sampled; scene is later sampled as a texture; alpha-tested crowd and nets gain nothing | Resolve before every read | B3 | H / H | Host + identify | Not currently practical; prefer supersampling | - |
| Supersampling | None | R5 | R3 | L / L | Host | Ready to implement after R3 | 2 |
| Spatial upscaling | None | FSR 1 in R1's output pass | R1, B4 | L / L | Host | Ready to implement | 2 |
| Sharpening | None | Contrast-adaptive, strength setting | B1 | L / L | Host | Ready to implement | 1 |
| TAA | No motion or history | Jitter the projection; reproject; clip history | B4-B7 | VH / H | RE | Experimental research | 4 |
| DLSS, FSR, XeSS | None | One interface for all, after TAA works | TAA, R4 | H / H | RE | Experimental research | 4 |
| Dynamic resolution | None | R7 | R4, B2 | H / M | Host | Requires profiling | 4 |
| Frame generation | None. It adds latency and does not speed up the game | Only once native 60 is stable | All above | VH / H | RE | Not currently practical | - |

Camera-only motion vectors are not a shortcut here: the players and the ball are what move, and they would ghost.
DLSS needs an RTX card and its library may not be redistributable with this project; check the licence first.

## Textures and materials

Accept when, also: field logos, numbers and yard lines stay in place, and `check_field_mips.py` still passes.

| Feature | Today and limits | Proposal | Needs | C / R | Kind | Class | Order |
|---|---|---|---|---|---|---|--:|
| Anisotropic filtering, up to 16x | Mostly trilinear; about 20 of 5,600 sampler uses ask for more | Raise it in `vp_sampler` for mipped 2D textures with linear filtering. Leave point-sampled, shadow and table textures | B1 | L / L | Host | Ready to implement | 1 |
| Mip bias | The game's LOD range is honoured | Offset for render scale; small user range | B1 | L / L | Host | Ready to implement | 1 |
| Distant field detail | 512x512 generated field texture, 5 mips | Anisotropy first. More detail needs assets | - | L / L | Host | Ready to implement | 1 |
| Texture quality setting | The game has one quality | Skip. Lowering quality would save little: 366 MB of VRAM in use | - | - | - | Not currently practical | - |
| Replacement textures | Textures are decoded from guest memory and hashed by checksum | Folder of DDS files named by content hash; loaded on a worker thread; hash dump tool for the user's own copy | B1 | M / M | Assets | Ready to implement | 2 |
| Replacing generated textures (field, jerseys) | Built at run time from parts, some read back | Replace the source parts, never the result | Replacements | H / H | Assets | Requires reverse engineering | 3 |
| Texture streaming | The game streams from disc itself | Asynchronous upload for replacements only | Replacements | M / M | Host | Requires profiling | 3 |
| Material quality, normal maps, uniforms, helmets | Game shaders decoded from its own programs | Replace chosen fragment programs by signature with hand-written versions | B3, signatures | H / H | Host + identify | Experimental research | 4 |
| Turf and grass | Flat field with detail texture | Better detail texture (assets) first; parallax or shell grass later | B5, B6 | H / H | RE + assets | Experimental research | 4 |

Never ship game textures or files made from them. Replacements come from the user.

## Lighting and shadows

Accept when, also: day, dusk and night scenes keep their brightness, and shadows keep their position.

| Feature | Today and limits | Proposal | Needs | C / R | Kind | Class | Order |
|---|---|---|---|---|---|---|--:|
| Shadow resolution, quality presets | 1024x1024 depth map for the players' bodies, 640x640 with their shadows on the field, 512x512 for the stadium's ([what each holds](../camera-and-light.md#the-shadow-maps)) | R6, 1x-4x | B3, R3 | M / M | Host + identify | Requires profiling | 2 |
| Shadow filtering | The game's shader | Replace the mask shader with a wider filter | B3 | M / M | Host + identify | Requires reverse engineering | 3 |
| Player and environment shadows | Which objects cast shadows is the game's choice | Only the two rows above, without game changes | - | - | Game change | Requires reverse engineering | 4 |
| Contact shadows | None | Short screen-space ray toward the sun | B5, B6, light direction | H / M | RE | Experimental research | 4 |
| SSAO, GTAO | None confirmed in the game | Half-resolution AO from depth, applied before lighting if possible, else to ambient only | B3, B5 | M / M | Host + identify | Requires reverse engineering | 3 |
| Stadium and night lighting | Comes from game shaders and constants. Crowd and exposure still differ from the replay | First finish the comparison with RPCS3. Enhancing a possible defect would hide it | Known issues closed | H / H | RE | Requires reverse engineering | 4 |
| Reflection quality | Helmet reflections still differ slightly from the replay | Fix first, then filtering and size | - | M / M | Host | Requires reverse engineering | 3 |
| Screen-space reflections | None | Only useful on wet ground and helmets | B5, B6, normals | VH / H | RE | Experimental research | 4 |
| Hardware ray tracing | No scene description: no object list, no off-screen geometry | Long-term research. Geometry would need capturing and identifying per frame | B6, B7 | VH / VH | RE | Not currently practical | - |

## Post-processing

Accept when, also: every slider at its default gives the original image exactly.

| Feature | Today and limits | Proposal | Needs | C / R | Kind | Class | Order |
|---|---|---|---|---|---|---|--:|
| Contrast, saturation, gamma | Game output shown as it is | Adjustments in the output pass | B1, R1 | L / L | Host | Ready to implement | 1 |
| Film grain, chromatic aberration | None | Output pass, off by default | B4 for a clean HUD | L / L | Host | Ready to implement | 2 |
| Bloom strength | Game's chain, 640x360 to 80x45 | Scale the weight in the final combine | B3 | M / L | Host + identify | Requires reverse engineering | 2 |
| Depth-of-field quality | Game's chain | Larger chain (R6); better blur later | B3, R6 | M / M | Host + identify | Requires reverse engineering | 3 |
| Exposure, tone mapping, colour grading | Exposure from a 1x1 target (8/255 from the replay), then the final composite | Multiply exposure; alternative curves; user colour table | B3, B4 | M / M | Host + identify | Requires reverse engineering | 3 |
| HDR calibration | None | With HDR output | HDR | M / L | Host | Requires reverse engineering | 3 |
| Glare, lens flare | Stadium light glow is drawn by the game | Strength control if its draws can be named | B3 | M / M | Host + identify | Requires reverse engineering | 3 |
| Motion blur | None identified in the game | Camera blur from B6; object blur from B7 | B6, B7 | H / M | RE | Experimental research | 4 |

## Environmental detail

These are decided by the game before it draws anything. The renderer cannot add what was never sent.

Accept when, also: no change in gameplay timing, and the CPU cost fits the frame budget.

| Feature | Today and limits | Proposal | Needs | C / R | Kind | Class | Order |
|---|---|---|---|---|---|---|--:|
| Crowd quality | Cards from a 2048x256 atlas. Its history is an open issue | Fix first; larger atlas later | Known issue closed | H / H | Host + identify | Requires reverse engineering | 3 |
| Crowd density | Set by the game | Find its limit. More draws land on the CPU | Map of crowd code | VH / H | Game change | Requires reverse engineering | 4 |
| LOD and draw distance | Set by the game | Scale its distance tests | Find LOD code | H / H | Game change | Requires reverse engineering | 4 |
| Stadium and sideline detail | The game's models | New models would need the asset formats | Asset tools | VH / H | Assets + game change | Not currently practical | - |
| Grass detail | See turf | - | - | - | - | - | - |
| Rain, snow, weather | Present in the game; **not yet checked** in our renderer | Compare with RPCS3 first, then higher particle filtering | Captures in bad weather | M / M | Host + identify | Requires profiling | 2 |
| Fog, atmosphere | Game fog in its shaders | Depth fog after the scene | B5 | M / M | Host + identify | Experimental research | 4 |

## Recommended order

1. **First wave, small and independent:** settings file, window modes, VSync and limiter, anisotropic filtering, mip bias,
   output adjustments, sharpening, FXAA.
2. **After the pass map and internal scaling:** render scale and supersampling, SMAA, FSR 1, shadow size, replacement textures,
   bloom strength, weather checks.
3. **After UI split and depth:** ambient occlusion, HDR, exposure and tone mapping, better depth of field, shadow filtering.
4. **Research:** camera, motion vectors, TAA, then vendor upscalers.

Best value for the effort: **anisotropic filtering** (the field is seen at a shallow angle in almost every shot, and it is a
change to one function), then **internal resolution**.

Frame generation, ray tracing, MSAA and new stadium models are not worth starting now.

Hardware requirements are open. The only figures so far are from an RTX 4070 at 720p, limited by the CPU.
