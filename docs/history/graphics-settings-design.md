# Graphics settings design

Planning document, 2026-12-15. Render scale, anti-aliasing, sharpening and anisotropy exist since 2026-12-27 as start-up options
([picture-options.md](../picture-options.md)). The rest is not implemented. The preset line-up, with a *Performance* preset below the
original quality, is in [optimization-plan.md](optimization-plan.md#presets) and replaces the preset columns below where they differ. Features are described in
[modern-graphics-roadmap.md](modern-graphics-roadmap.md),
[resolution-scaling-roadmap.md](resolution-scaling-roadmap.md),
[60fps-roadmap.md](60fps-roadmap.md) and [uncapped-fps-roadmap.md](uncapped-fps-roadmap.md).

## Rules

1. **Original PS3 is the reference.** It enables no enhancement, and it is what every comparison with
   RPCS3 runs. With this preset the renderer must produce the same image as a build without the feature.
2. Every enhancement has its own switch. A preset only fills in values; changing one makes it *Custom*.
3. A setting whose feature is missing, unsupported by the GPU, or failed to start is shown as
   unavailable with the reason. It never silently changes another setting.
4. Settings change host rendering only. Anything that changes guest behaviour (frame interval, field of
   view, draw distance) lives in a separate *Game changes* group, off in every preset.
5. Correctness fixes are not settings. The environment switches that disable them stay for debugging.

## Where settings live today

| Today | Limit |
|---|---|
| About 190 environment variables read by `rsx_d3d12_backend.c`, and defaults in `tools/run_game.bat` | No file, no validation, read once at first use, mixes debugging with user choices |
| `WINDOW_WIDTH`/`WINDOW_HEIGHT` constants in `game/main.cpp` | One size |
| `D3D12_VSYNC=0` | VSync can only be changed before launch |
| `game/config.toml` | Configures the recompiler, not the player's game. Do not reuse it |

## Architecture

```
run/settings.toml  --load, validate, clamp-->  GfxSettings (one struct, versioned)
command line / environment  --override------->       |
in-game overlay (later)  --edit, save--------->      |
                                                     v
                     snapshot taken at the start of each presented frame
                                                     |
            backend reads the snapshot only: never getenv() in a draw path
```

- **File:** `run/settings.toml` (the `run` folder is local and ignored by git). Unknown keys are kept and reported.
- **Order:** environment > command line > file > preset. Environment wins so test scripts stay deterministic.
- **Snapshot:** the graphics thread copies the settings between frames, so one frame never mixes two sets.
- **Apply class:** each setting states when it takes effect.

| Class | Meaning | Examples |
|---|---|---|
| Live | Next frame | VSync, limiter, sharpening, bloom strength |
| Rebuild | Wait for the GPU, recreate targets or pipelines | Render scale, anti-aliasing, shadow size |
| Restart | Next launch | Adapter, replacement texture folder |

### The proposal, in the roadmap's terms

| | |
|---|---|
| Current implementation | Environment variables and constants, as above |
| Technical limitations | Values are cached in function-local statics, so nothing can change at run time |
| Proposed architecture | `GfxSettings` struct, loader, per-frame snapshot |
| Dependencies | None for the file and struct. The overlay needs the UI pass separated from presentation |
| Source files | New `game/settings.cpp/.h`; `game/main.cpp` (window, load); `rsx_d3d12_backend.c` (read snapshot); `tools/run_game.bat` (defaults) |
| Complexity | Low for file and struct; medium for the overlay |
| Performance impact | None expected. Reading a snapshot replaces cached `getenv` results |
| Compatibility risk | Low. Defaults must reproduce today's behaviour |
| Testing | Unit tests for parse, clamp, unknown keys, precedence. Frame comparison of *Original PS3* against a build without the settings code |
| Acceptance | Identical captures with *Original PS3*; every key round-trips; invalid values are clamped and logged |
| Order | First item of the display work, before any enhancement ships |
| Class | Ready to implement (file and struct); Requires architectural changes (overlay) |

## Settings

Columns show the proposed preset values. A dash means the setting is not part of the preset and keeps its
own default. Values above *Original PS3* are targets for when the feature exists, not promises: what each
preset costs must be measured, and the in-game frame is limited by the CPU today
([performance-baseline.md](../performance-baseline.md)).

### Display (never changed by a preset)

| Key | Values | Default | Apply |
|---|---|---|---|
| `display.mode` | windowed, borderless, exclusive | windowed | Rebuild |
| `display.monitor` | index or name | primary | Rebuild |
| `display.output_size` | WxH, native | 1280x720 | Rebuild |
| `display.refresh` | Hz, auto | auto | Rebuild (exclusive only) |
| `display.vsync` | on, off, adaptive | on | Live |
| `display.fps_limit` | off, number | off | Live |
| `display.frame_queue` | 1-3 | 2 | Rebuild |
| `display.hdr` | off, on | off | Rebuild |
| `display.hdr_paper_white`, `display.hdr_peak` | nits | 200, auto | Live |
| `display.scaling` | fit, integer, stretch | fit | Live |

### Image

| Key | Original PS3 | Low | Medium | High | Ultra | Apply |
|---|---|---|---|---|---|---|
| `render.scale` (of 1280x720) | 100% | 100% | 150% | 200% | 300% | Rebuild |
| `render.dynamic` | off | off | off | off | off | Live |
| `aa.mode` | original | fxaa | smaa | smaa | smaa | Rebuild |
| `upscale.mode` | off | off | off | off | off | Rebuild |
| `sharpen.amount` | 0 | 0 | 0 | 0 | 0 | Live |

*Original* anti-aliasing means none: every target the game created in the captures is single-sampled.
Temporal methods stay off in all presets until motion vectors and a UI split exist.

### Textures

| Key | Original PS3 | Low | Medium | High | Ultra | Apply |
|---|---|---|---|---|---|---|
| `tex.anisotropy` | game's value | 4x | 8x | 16x | 16x | Live |
| `tex.mip_bias` | 0 | 0 | from render scale | from render scale | from render scale | Live |
| `tex.replacements` | off | - | - | - | - | Restart |

### Shadows and lighting

| Key | Original PS3 | Low | Medium | High | Ultra | Apply |
|---|---|---|---|---|---|---|
| `shadow.resolution` | 1x | 1x | 2x | 2x | 4x | Rebuild |
| `shadow.filter` | game's | game's | game's | soft | soft | Rebuild |
| `ao.mode` | off | off | off | ssao | gtao | Rebuild |
| `reflections.ssr` | off | off | off | off | off | Rebuild |

### Post-processing

| Key | Original PS3 | Low-Ultra | Apply |
|---|---|---|---|
| `post.bloom`, `post.dof` | 100% | 100% | Live |
| `post.motion_blur`, `post.grain`, `post.chromatic` | off | off | Live |
| `post.exposure`, `post.contrast`, `post.saturation`, `post.gamma` | game's | game's | Live |
| `post.tonemap` | game's | game's | Live |

These are taste, not quality, so presets leave them alone.

### Game changes (separate group, off in every preset)

| Key | Values | Why it is separate |
|---|---|---|
| `game.frame_interval` | original, 60 | Changes the game's own swap interval; gameplay timing must be proven first |
| `game.aspect` | 16:9, 16:10, 21:9, 32:9 | Needs projection, culling and HUD changes |
| `game.fov` | degrees offset | Same |
| `game.lod_distance`, `game.draw_distance`, `game.crowd_density` | scale | Needs reverse engineering of guest culling and LOD |

## Validation

- A change that alters *Original PS3* output fails review. Check with `tools/rpcs3ref/scoreboard.ps1` and
  the capture set listed in [renderer-handoff.md](../renderer-handoff.md).
- Each preset runs the baseline route once per release, summarised with `tools/frame_stats.py`.
- Change every *Rebuild* setting 50 times in one session: no device removal, no growth in VRAM.
