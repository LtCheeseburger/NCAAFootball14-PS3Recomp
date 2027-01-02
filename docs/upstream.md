# Changes to the toolkit

Every change we made to ps3recomp: the fault, the fix, and how it was checked. "Patch 0083" is the commit that
`git log --grep "Toolkit 0083"` finds; the patch files themselves are gone since December 31, 2026. Many are candidates for the
toolkit's author.

## build_spu_workloads.py: KeyError with --merge-chunks and no --extra-funcs
`tools/build_spu_workloads.py` line ~178 prints `extra_funcs[img]` inside the `if args.merge_chunks:` block, so any image without an `--extra-funcs` entry raises `KeyError`. Fix: `extra_funcs.get(img)`, or move the print under `if img in extra_funcs`. Hit 2026-11-19 lifting `EAExpressionSPU.elf`; workaround: run without `--merge-chunks`.

## sys_semaphore: SYS_SEMAPHORE_MAX 256 is too small (patch 0001)
`runtime/syscalls/sys_semaphore.h`. NCAA Football 14 backs every engine mutex with a kernel semaphore and has ~470 live by boot (RPCS3 log: 1,130 `sys_semaphore_create` calls per session). Create #257 returned `CELL_EAGAIN`, and the EA job-manager thread (`func_005599CC`) then waited on semaphore id 0 forever. Raised to 8192 to match `SYS_MUTEX_MAX` / `SYS_COND_MAX`. Carried as `patches/ps3recomp/0001-sys_semaphore-raise-table-limit-to-8192.patch` and applied by `tools/apply_patches.py` from `tools/build_game.bat`.
Related diagnostics nit: the `[sem] create` log is capped at the first 48 creates (`PS3_LOG_FIRST(_n, 48)`), which made this look like "the create never ran". `PS3_SCTRACE=fail` is what showed the EAGAIN.

## lv2 SPU threads: spu_num is a label, not a slot (patch 0002)
`runtime/syscalls/lv2_register.c`, `sys_spu_thread_initialize`. It stored the thread at `g->thread_indices[thread_num]`, but every reader (`group_start`, `join`, `terminate`, …) walks `thread_indices[0 .. num_threads-1]`. lv2/RPCS3 store a group's threads densely in initialisation order and map the label to that slot (`threads[inited]`, `threads_map[spu_num]`, spu_num < 256). NCAA Football 14 creates five 1-thread groups whose threads are labelled 0..4, so groups 2–5 ("Render-Ant-Sim-Comp-Movie 2/5..5/5") reported `none spawned` and 4 of 5 render SPUs never ran. Fix: use the label's own slot when it is in range and free (identical for titles labelling 0..n-1), else the first free slot; EBUSY when the group is full.

## spu: name the source of a stop synthesised at an unaligned pc (patch 0003, diagnostic)
`runtime/spu/spu_channels.c`. A "synthesised stop" at a pc no code names (e.g. LS 0x53) is a bad computed branch, not an exit. Print the dispatch PC ring and r0/r3/r4/r10/r79/r90 there, as the unlifted-branch guard already does. It identified NCAA 14's bug in one run (r10 = 0x40800053, an instruction word, called from EAExpression's CRT ctor loop while the base image's stale lifted code ran over a newly loaded job).

## sceNpTrophy: PS3_TROPHY_INSTALLED opt-in (patch 0004)
`libs/network/sceNpTrophy.c`. `GetRequiredDiskSpace` always reports 1 MB; real lv2/RPCS3 report 0 once installed. Opt-in env to report installed. A proper fix would persist "registered" in the trophy JSON store and answer 0 afterwards.

## build_spu_workloads: auto-functions seeds functions in the zero gap between PT_LOADs
An SPU ELF whose PT_LOADs are far apart (EA's job kernel: 0x80-0x230 and 0x3EF80-0x40000) is lifted over the whole span, and branch targets into the gap (where run-time-loaded jobs live) become lifted `stop 0x0` functions that shadow the real job code. Candidate fix: keep only seeds inside file-backed executable segments (see tools/lift_spu_elf_segments.py here), and/or don't register base-image entries for ranges a job overlay can replace.

## D3D12: upload and expose texture mip chains (patch 0010)
The backend allocated one mip and uploaded level 0 even when the guest bound seven levels. Upload every 2D/cube level with GetCopyableFootprints, use face*mip_count+level subresource indices, expose the full chain in SRVs, and apply CONTROL0 min/max LOD. Cache keys include mip count, and each level/face contributes to the checksum. Non-mip minification modes keep level 0. Volume uploads still use their existing single-level slice path.

## Texture layout: linear mip pitch and compressed row padding (patch 0016)
Linear mip chains retain the pitch register across levels (reference: local RPCS3 Common/TextureUtils.cpp constant-pitch layout). The shared helper previously applied it only at level 0 and ignored compressed pitch entirely. Preserve the source stride for each level, and copy only dst_row_bytes from compressed source rows so guest padding cannot overrun the smaller host row. Regression coverage: tools/rsxcap/test_mip_layout.c, plus the upstream texture-layout suite.

## SPU high-LS interpreter handoff (patch 0017)
The non-policy high-LS runtime-code fallback returned to its host caller whenever the interpreter reached any lifted entry. Queue a live lifted continuation through the trampoline and preserve the owning drain return boundary, as the SMC adapter already does. The real-runtime Windows regression runner in tools/test_spu_runtime_handoff.py passes normal and high-LS top/nested transitions; the pre-fix source fails the high-LS top case. Also includes an opt-in per-SPU DMA-context snapshot to diagnose the zero input to EA's texture encoder.

## D3D12 NV3089 readback to guest memory (patches 0007/0010)
NCAA copies GPU-rendered texture staging surfaces into main RAM for SPU DXT encoding. The legacy D3D12 backend only held those pixels on the host GPU; the CPU copy read zeros, so the SPUs encoded black textures. Flush pending source draws and read matching RGBA8 surface rectangles to guest ARGB bytes before local-to-main blits publish completion. This path is distinct from the newer rsx_draw_engine guest_read callback, which was already wired into NV3089.

## SPU residency capacity (patch 0005, extended to 64 slots)
The Sound SPU exhausts 16 simultaneously resident plugin mappings. After image 328 (yshiftssb) was evicted, calls to its already-lifted canonical entries 0x1890/0x1958 fell through to interpretation and the Sound SPU eventually faulted. Allow 64 mappings; the real-runtime regression now verifies that 52 disjoint plugin placements retain their lifted entries and correct relocation deltas. The patch filename retains its original `slots-16` name.

## Presented-frame FPS accounting (patch 0010)
render_frame runs for both presents and unpresented mid-frame flushes. Counting all calls as FPS overstates gameplay performance. PERF now reports batches/s; the titlebar and `[FPS]` report successful swap-chain presents per wall-clock interval. Use this metric for the gameplay/menu target.

## PIC SPU call-return placement (patch 0018)
Generated relocatable BRSL/BISL calls saved the caller's relocation delta, but computed their drain return boundary from the live delta after the callee ran. A cross-plugin call can change that delta, making the drain wait for an address in the callee's placement. Use saved `_rd` for the return boundary. tools/test_spu_pic_return.py executes two freshly lifted modules at different LS placements against the real runtime; the pre-fix lifter fails its observed return-boundary assertion and the corrected lifter passes. Existing PIC output must be regenerated for this fix to take effect.

## cellSearch offline media completion (patch 0019)
Implements Initialize, Finalize, StartContentSearch, and End for an empty offline XMB user-media library. Completion events 1/2/5 are queued from the sysutil poll with the PS3 callback ABI; content result parameters use the existing thread-safe guest heap and big-endian stores. The current implementation permits one retained search handle at a time. The NCAA initialization wait previously received success from an unresolved-import stub but never received event 1. CPU lifecycle/deferred-ABI regression: `tools/test_cell_search.py`. Two minimized runtime runs verify initialization/search/finalization callbacks and progression into active gameplay. This does not establish perceptually correct game audio.

## D3D12 texture gamma and expansion inputs (patch 0010)
The legacy backend passed zero color masks to the shared fragment decompiler. NCAA gameplay capture 62 requests RGB gamma decoding on many textures (ADDRESS 70710101/70710303; derived mask 7). Derive per-unit masks using rsx_texture_gamma_mask/expand_mask, restrict them to shader-referenced fetches, pass them through the buffered volume-capable decompiler, and key/hash/compare/store both arrays with the PSO. RSX_TEXTURE_COLOR=0 provides an A/B diagnostic. This corrects missing semantics; it does not repair all remaining model/UI defects. Run 63's actual compiled HLSL dumps include gamma helpers, with no observed compiler failure/device loss.

## Render-target substitution checks the texture format (patch 0022)
A sampler bound to an offscreen render target (exact offset match) or, for display-sized samplers, to the frame copy (`SCREEN_AS_TEX`) read that GPU surface even when the texture format could not alias it. NCAA 14's FMV player decodes a 1280x720 B8 Y plane; the display-size rule bound the frame being rendered to it, so every movie fed back into itself (blown out, mirrored), while the 640x360 chroma planes read guest memory correctly. B8, G8B8 and DXT samplers now always read guest memory (`rt_tex_compatible`); `RT_FMT_STRICT=0` restores the old binding. Verified: intro FMV renders correctly on the official v1.02 EBOOT.

## cellPad host provider (patch 0023)
`cellPad_set_host_provider(poll, rumble)` lets a port supply its own pad state per host port (here: SDL3 gamepads from `game/sdl_input.cpp`). The provider overrides the built-in XInput/SDL2 backend only on the ports it reports connected; the keyboard fallback and PAD_FILE/PAD_SCRIPT are unchanged, and `cellPadSetActDirect` on a provider port goes to its rumble callback. Upstream candidate: it would let ports move to SDL3 without the runtime itself depending on SDL3. Test: `tools/test_pad_host_provider.py`.

## D3D12 backend honours SET_SHADER_PACKER sRGB output (patch 0025)

`NV4097_SET_SHADER_PACKER` (0x1FEC) asks for sRGB-encoded colour writes to an
integer surface. The draw engine already handled it; the D3D12 backend ignored
the register. NCAA 14 composites its UI render target with a gamma-decoding
texture fetch and relies on the packer to re-encode, so every menu reached the
screen at roughly in^2.2 (tiles near black). The decoder now records the
register, `rec_fp_ctrl` folds "sRGB out" into the pipeline key, and the
compiled HLSL gets `rsx_fp_apply_srgb_output`. `RSX_NO_SRGB_OUT=1` disables it.
Upstream candidate: yes, generic RSX behaviour.

## PSO cache: sRGB key fix, deferred release on eviction (patch 0026)

Patch 0025 stripped the sRGB-output bit from `ctrl` before the pipeline was
stored, so every sRGB draw missed the cache and compiled a new PSO (240,000
misses in four minutes of NCAA 14). The 65,536-entry cache then evicted, and
eviction released pipelines still bound by recorded or in-flight command
lists: GPU "Shader Program Header Error" TDRs (nvlddmkm 13/153). The key now
keeps the bit, and evicted pipelines wait for a fence before release
(`pso_retire` / `pso_grave_collect`). Also adds `RSX_CAP_KEY_EVERY=<n>` to
repeat the scripted F12 capture. Upstream candidate: yes (deferred release).

## RPCS3 RSX capture writer (patch 0027)
`libs/video/rsx_rrc.c`, hooks in `cellGcmSys.c` (FIFO walker) and the F12 block of
`rsx_d3d12_backend.c`. With `RSX_CAP_RRC=1` an F12 capture also writes
`capture.rrc`: RPCS3's RSX capture format (v6, `rsx_capture.cpp`). The FIFO is
recorded the way RPCS3's FIFO recorder records it, and each draw, blit and copy gets the
memory it reads (fragment program, textures, vertex and index ranges; deduplicated, and skipping
memory rendered earlier in the frame). The vertex program and 468 vertex constants are
uploaded as a preamble. `capture.rrc.written` marks which registers the title set.
RPCS3 `--rsx-capture` replays it, giving a reference render of exactly our frame.
Upstream candidate: yes, as a debugging aid.

## RSX front-face / cull-face reset values (patch 0028)
`libs/video/rsx_commands.c`. `rsx_state` seeded FRONT_FACE as CW (and CULL_FACE as a bare 1).
The RSX resets FRONT_FACE to CCW 0x0901 and CULL_FACE to BACK 0x0405 (RPCS3 `rsx_state::init`).
A title that enables culling without writing FRONT_FACE (NCAA 14) lost every front face.
Also in `rsx_d3d12_backend.c`: F12 is edge-detected on the key-down bit (RenderDoc's hotkey polling
consumes the "pressed since last call" bit), and under RenderDoc F12 also triggers an in-app
RenderDoc capture of the same frame. Upstream candidate: yes (the reset values).

## Sampler LOD range reaches the sampler (patch 0029)
`libs/video/rsx_d3d12_backend.c`, `vp_sampler`. The sampler cache key kept only CONTROL0's anisotropy
bits (`& 0x70`), so the min/max LOD that `rsx_sampler_desc` decodes from CONTROL0 [30:19]/[18:7]
were always 0 and mipmapped textures sampled mip 0 only (minification aliasing). The key now keeps
`& 0x7FFFFFF0`. Upstream candidate: yes.

## Null texture unbinds the unit (patch 0030)
`libs/video/rsx_d3d12_backend.c`, `d3d12_bind_texture`. A unit set to a 0x0 image or offset
0xFFFFFFFF returned early, leaving the previous draw's texture bound; a shader that samples the unit
read that texture instead of zero. The unit is now marked unset and takes the null SRV.
Upstream candidate: yes.

## Render-target mip chain slots (patch 0044)
`rsx_d3d12_backend.c`, `mip_chain_bind`. Full tables reuse the chain bound longest ago (never one bound
this flip) instead of failing. Upstream candidate: yes, with the mip chain patch (0039).

## Scene-anchored capture and input (patch 0045)
`RSX_CAP_KEY_AFTER=<draws>:<flips,...>` and `+N` entries in `PAD_SCRIPT` count from the first presented
frame with at least `<draws>` draws. Debugging aid.

## Surface copies in draw order (patch 0046)
1:1 local RGBA8 NV3062/NV3089 copies between cached targets are recorded at their draw boundary.
`RT_BLIT=0` disables. Upstream candidate: yes.

## TXD uses the program's gradients (patch 0047)
`rsx_fp_decompiler.c`. TXD sampled with `Sample` and ignored its two gradient operands, so a computed
coordinate picked its mip level from screen derivatives. NCAA 14 fetches the jersey's packed relief that
way: shoulders came out pink. Now `SampleGrad`. Covered by `test_fp_decompiler.c`. Upstream candidate: yes.

## The readback takes the surface that owns the memory (patch 0048)
`rsx_d3d12_backend.c`, `rt_holding`. Several cached targets can contain the rectangle a guest readback
asks for. The highest base address used to win; now the target must have the same pitch, and the one
written last owns it. NCAA 14 compresses its field texture from such a readback, and the middle of the
second mip came back as the pre-game menu. `tools/rpcs3ref/test_rt_lookup.py`. Upstream candidate: yes.

## ARL writes the register its destination names (patch 0049)
`rsx_vp_decompiler.c`. ARL's target is `D0.dst_tmp` (A0 or A1). The decompiler used `D0.addr_reg_sel`,
which selects the register a *source* is indexed with, so a load of A1 overwrote A0. In NCAA 14 that
replaced the fourth bone index of skinned sleeves and arm bands (spikes) and the colour row of distant
shoes (white instead of the team's). `libs/video/tests/test_vp_decompiler.c` runs on the game's own
instruction words. Upstream candidate: yes.

## A sampled texture must have the target's pitch (patch 0050)
`rsx_d3d12_backend.c`, `rt_for_texture`. A linear texture at a cached target's address with another pitch
is a new texture in reused memory. NCAA 14's score bar showed a jersey normal map. Over eleven captured
frames 186 sampled targets agree in size and pitch; only this one does not. Upstream candidate: yes.

## On-demand capture and frame log (patch 0051)
`RSX_CAP_FILE=<path>` starts a capture when that file appears. `FRAME_LOG=<csv>` writes one line per
presented frame (time, draws, batches, render time, waits, shader compiles); `tools/frame_stats.py`
summarises it. Debugging aids.

## Vertex arrays are resolved once per draw (patch 0052)
`rsx_vertex_fetch.c`, `rsx_fetch_plan`. `rsx_fetch_attrib` looked up the address, divider and format again
for every attribute of every vertex. A plan does it once per draw and converts with SSE4.1; other targets
use the old function. Same bytes: `libs/video/tests/test_vertex_fetch_batch.c`, and `VTX_PLAN=check` in a
running game. `VTX_PLAN=0` turns it off. In NCAA 14's stadium this is +34% FPS. Upstream candidate: yes.

## GPU and vertex time in the frame log (patch 0053)
`rsx_d3d12_backend.c`. `FRAME_LOG` gains `gpu` (two timestamps around each batch), `draw` (time in the draw
callbacks) and `vtx` (converting indexed vertices). Nothing runs when the log is off. Debugging aid.

## Vblanks are counted, and each acquire has its own time limit (patch 0054)
`cellGcmSys.c`. Two defects broke a frame limit built on a semaphore and a vblank handler:
- Pending vblanks were one bit, so ticks that arrived between two pumps reached the handler as one. They are
  counted now, one call each, at most 8 after a stall.
- `GCM_SEMA_ACQUIRE_MS` was measured from the first wait on a label and value. A title that waits on the same
  label every frame lost every wait once it had run that long. The limit now starts with each wait.

`FRAME_LOG` gains `hold`, the time spent in such waits. Test: `libs/video/tests/test_gcm_vblank_wait.c` fails
5 of 6 checks on the old code. NCAA 14 turns the wait on in `run_game.bat`. Upstream candidate: yes.

## Long FIFO parks are logged (patch 0057)
`cellGcmSys.c`. `GCM_PARK_LOG=<ms>` prints each park that stood at least that long, and whether the title
released it or the grace ran out. Off by default. Debugging aid.

## VSYNC flips wait for the vblank (patch 0058)
`cellGcmSys.c`, `GCM_FLIP_VSYNC=1`. The RSX holds a VSYNC flip until the previous one has been shown. The walker
executed flips at once, so a title whose own limiter sits above the display rate ran at the limiter's rate: NCAA 14's
menus ran at 65 FPS. A flip now waits until a vblank has passed since the last one, for 100 ms at most. HSYNC flips
never wait. The time is counted in `hold`. Off by default, on in `run_game.bat`. Test: `test_gcm_flip_vsync.c`.
Upstream candidate: yes, as an option.

## Recycling a title's own ring can be turned off (patch 0059)
`cellGcmSys.c`, `GCM_TITLE_RECYCLE=0`. The drain rewinds a title's command buffer when `current` is past `end`,
for titles whose buffer-full callback does nothing (Virtua Fighter 5). It reads `begin`, `end` and `current` while the
guest rewrites them. For a title that switches segments itself, the old `end` beside the new `current` looks like an
overrun, and the rewind drops commands. Test: `test_gcm_title_recycle.c` shows both behaviours. Turned off in
`run_game.bat`. Upstream candidate: the switch, or better a check that the overrun persists.

## Long polls with short sleeps can really sleep (patch 0060)
`sys_timer.c`, `PS3_USLEEP_SPIN_US=<n>`. Sleeps under 1 ms are timed by spinning. With this set, a thread that has been in
back-to-back short sleeps for n microseconds uses a high-resolution timer instead, about 0.5 ms each. Off by default. NCAA 14 in the stadium
with 200: 0.9 core less, frame times unchanged. Test: `test_usleep_long_poll.c`. Windows only. Upstream candidate: yes, as an option.

## Fixed-name saves can be deleted (patch 0061)
`cellSaveData.c`. `cellSaveDataFixedDelete` was missing, so its import went to a stub that reported success and kept the
save. It now asks the title's callback which save, as the console does. A deleted save is moved to
`<save root>_deleted/<name>.<time>-<n>`, not erased. Test: `test_savedata_fixed_delete.c`. Upstream candidate: yes; the
move instead of an erase is our choice.

## Save lists carry their details (patch 0062)
`cellSaveData.c`. The list callbacks got directory names without the title, sizes and times a title sorts and shows, and
`OK_LAST` was treated like `OK_NEXT`. Lists are filled from each save's PARAM.SFO and sorted as asked. Test:
`test_savedata_list_details.c`. Upstream candidate: yes.

## The host can hear about a lost graphics device (patch 0063)
`rsx_d3d12_backend.c`. When Windows removes the device every call fails, the picture stops and the title runs on.
`g_rsx_device_lost_hook` is called once with the place and the reason. `game/crash_report.cpp` uses it. Upstream
candidate: yes.

## Shader programs are looked up once, not hashed for every draw (patch 0064)
`rsx_d3d12_backend.c`, `rsx_commands.c`. Every draw hashed its vertex program byte by byte and scanned its fragment
program five times. The vertex program is now looked up only when a word of it changed (`vp_dirty`), and a fragment
program's scans are kept and checked with one compare. Two debug settings were read from the environment on every draw.
A recorded stadium frame of 2,510 draws went from 73 to 61 ms, with identical pictures. Upstream candidate: yes.

## Unchanged meshes stay in video memory (patch 0065)
`rsx_d3d12_backend.c`, `rsx_vertex_fetch.c/.h`, `rsx_commands.c`. Every draw converted its vertices again. Between two
captures ten seconds apart, 1,229 of 1,241 indexed meshes had the same bytes. A mesh whose guest bytes were unchanged on
its second draw is copied to a buffer in video memory, and later draws only hash those bytes. The comment above
`mesh_on` describes the rules. Quads share their corners, and the 256-index words of one draw reach the backend as one
call. `MESH_CACHE=0` turns it off, `check` converts every reused mesh again and counts differences, `MESH_CACHE_MB` sets
the size (512), `MESH_STATS=1` prints counts. The recorded frame went from 61 to 30 ms and no longer stops halfway to
empty the vertex buffer. That stop also changed the picture slightly, depending on where it fell. Upstream candidate: yes.

## A flip with no room waits for its place (patch 0066)
`cellGcmSys.c`. `_cellGcmSetFlipCommand` writes a marker into the command buffer, but not into the last 4 KB, which are
the title's reserve. There it fell back to flipping at call time, before the frame was drawn: that frame then had no flip
of its own and was drawn together with the next one. NCAA 14 ends a ring segment on a flip about every 150 frames, and
each time one frame stayed up for 67 ms. The flip's place in the stream is now kept and it fires when the walker gets
there. `GCM_FLIP_AT=0` restores the old behaviour. Test: cases 9 to 11 of `test_gcm_flip_stream.c`. Upstream candidate: yes.

## Shaders are read before they are needed (patch 0067)

`<RSX_FP_CACHE_DIR>/used.txt` lists the compiled shaders earlier runs used, at most 8,192. A low-priority thread reads those files
once at the start, so their first use does not wait for the disk in the middle of a frame. Files that are gone are skipped.
`SHADER_READ_AHEAD=0` turns it off. The effect on slow frames has not been measured yet.

## The mixer waits for late sound (patch 0068)

`cellAudio.c`. NCAA 14 keeps only 3 blocks (16 ms) of sound ready. WASAPI takes 10 ms at a time, so our mixer pulled two
blocks at once, met the title's empty blocks and played a 27 ms gap. While more than a third of the device buffer is still
full, a block is now taken only when it and the next one hold sound, at most one every 4 ms. `AUDIO_HOLD=0` turns it off.
In the second to sixth minute of two different games: 810 gaps without it, 252 with it. The rest is open. Upstream candidate: yes,
after a test with a second title.

## Frame figures for the host (patch 0069)

`rsx_frame_stats.h`, `rsx_d3d12_backend.c`, `cellAudio.c`. A host can set `g_rsx_frame_hook` and gets the times of each
presented frame, which the renderer takes anyway, plus the GPU's time for one batch in 16. `cellAudio_counters` returns the
sound gaps and the times the device ran dry. `game/perf_log.cpp` uses both, see [perf-test.md](perf-test.md). Upstream candidate: yes.

## Lifted code in a library of its own (patch 0070)

`spu_context.h`, `spu_dispatch_mt.c`, `spu_lifter.py`. A title can compile its lifted code into a DLL beside a program that
holds the runtime, so that the program can be passed on without game code ([setup-program.md](setup-program.md)). The lifted
SPU files can now be compiled with `SPU_HOST_FN` set to the import keyword and with their own `SPU_THREAD_LOCAL`. Without
those two names nothing changes. Upstream candidate: yes.

## Saves are staged and backed up (patch 0071)

`cellSaveData.c`. A save was written over the old one in place, so a crash or a power cut halfway lost both. It is now
written to `<save root>_new/<name>` and takes the old one's place when it is complete; an error the title reports halfway
leaves the old save alone. The save it replaces moves to `<save root>_backup/<name>.<time>-<n>`, and
`PS3_SAVEDATA_BACKUPS=<count>` says how many of those stay (unset: none). `tools/run_game.bat` sets 10, and the launcher's
The launcher's **Saves** screen puts one back. Test: `test_savedata_staged.c`. Upstream candidate: yes.

## Copies back to memory are read ahead (patch 0072)

`rsx_d3d12_backend.c`. A title that copies a rendered surface to main memory level by level made us wait for the graphics
card once per level. The first copy now fetches the surface's whole mip chain in one wait, and the later levels are
served from it unless something was drawn over them. `RSX_GUEST_READ_AHEAD=0` turns it off, `RSX_GUEST_READ_DBG=1` logs
every copy. Four of five waits are gone, but NCAA 14's reflection rebuild did not get shorter from this alone. Upstream
candidate: yes.

## The clock tells the real time (patch 0073)

`sys_timer.c`. `sys_time_get_current_time` counted from the start of the program, so every save was dated 1970. It now
returns the PC's UTC time. Upstream candidate: yes.

## Damaged saves repair themselves (patch 0074)

`cellSaveData.c`. Every finished save gets a checksum per file. When the title loads a save that no longer matches, the
newest version that does takes its place, and the damaged one moves to `<save root>_deleted` instead of being lost.
`PS3_SAVEDATA_DAYS=<days>` also keeps the last version of each day, beside the count of patch 0071. The free space the title sees
is the drive's real one, and a save whose `PARAM.SFO` cannot be written now fails instead of looking complete. Saves
without checksums (RPCS3's, or older ones) load as before. Test: `test_savedata_repair.c`. Upstream candidate: yes.

## Late sound is bridged (patch 0075)

`cellAudio.c`. Patch 0068 waits for late sound as long as the device has some left. When the title is later than that, the
mixer used to play its empty blocks: a click, a gap, a click. It now stays where it is for up to 150 ms and repeats the
last 10 ms back and forth, fading out over 40 ms, and blends into the real sound when it comes. The title still gets its
events, so it does not stall. `AUDIO_RATE=1` shows how often. Test: `test_audio_late.c`. Upstream candidate: yes, after a
test with a second title.

## Native SPU maths on x86 (patch 0076)

`spu_helpers.h`, `spu_channels.c`, `spu_context.h`. An SPU single-precision result is always cut toward zero, and small
numbers count as zero. The x86 forms got there through double precision, in about 40 instructions per operation. With the
processor itself rounding toward zero (MXCSR), one AVX2 or FMA instruction and one check give the same bits. This is the
x86 twin of the toolkit's `SPU_FLOAT_RZ` for ARM. The lifted code chooses it when compiled (`SPU_FLOAT_NATIVE`), and the
program must then call `spu_float_native(1)` before the first SPU run; `spu_run_with_halt` sets and restores the mode.

Also: the masks for storing a byte, halfword or word come from a table (building them in memory stalled the processor on
every byte stored), and `SPU_LS_NO_DIAG` compiles lifted code without the check for local-store diagnostics.

Tests: `test_spu_float_exact.c` (447 million results against the integer reference, none different) and
`test_spu_float_est.c`, both also with `-mavx2 -mfma -DSPU_FLOAT_NATIVE -frounding-math`. On 112 recorded inputs of the
eight busiest sound functions: 3,008 us before, 840 us after, the same registers, memory and channel calls.
Upstream candidate: yes.

## Vector float operations four lanes at once (patch 0077)

`ppu_vmx.h`. `vaddfp`, `vsubfp`, `vmaddfp` and `vnmsubfp` took their four lanes one by one, with a byte swap, a flush and NaN
checks for each. They now do all four together: with FMA one instruction, with SSE4.1 alone two double-precision halves that
fall back to the old form when a lane may round differently. The old forms stay as `*_lanes`, for other hosts and the test.
Per operation, chained: `vmaddfp` 11.7 ns before (15.4 without FMA), 3.1 to 6.2 after; `vaddfp` 12.3 before, 3.9 to 6.8 after.

Also: `vnmsubfp` negates its result as bits. GCC with `-mfma` turned `-fmaf(x, z, -y)` into one `fnmadd`, whose zero has the
other sign. Test: `tests/test_vmx_vector.c`, 20 million vectors, none different, clang and GCC, with and without FMA.
Upstream candidate: yes.

## The next batch is built while the GPU draws (patch 0078)

`rsx_d3d12_backend.c`. `render_frame` began by waiting for everything the GPU had been given, so processor and graphics card
took turns. What the processor writes per batch was in two halves already; now descriptors, the command allocator, timestamps
and texture uploads are too, and a batch waits only for the one before the last. Textures and pipelines are released when the
batch that used them is done. `GPU_OVERLAP=0` restores the wait. A slow card gains the most: 21.2 ms per recorded frame before,
14.2 after, on the graphics chip of a Ryzen 9 9900X.

`CELLMARK_DUMP_LATE=1` saves pictures only after the next batch was built and submitted, so that data overwritten too early shows:
without any wait at all 2 of the pictures broke, with this patch none. `GPU_PASSES=1` prints the GPU's time per render target.
Also fixed: capturing a frame crashed when its meshes came from the mesh cache. Upstream candidate: yes.

## Cheaper draws (patch 0079)

`rsx_d3d12_backend.c`, `rsx_commands.c`. What a draw repeated although nothing had changed:

- **Views:** 16 were written per draw, most of them empty. One that is in its place already is left alone (`SRV_KEEP=0`: write all).
- **Fragment programs:** kept by content instead of address, as NCAA 14 writes them into a ring, and compared without their inline
  constants. A draw's pipeline is looked up once instead of twice.
- **Texture checks:** small levels and text atlases use the 64-bit hash of patch 0065. Of large levels of compressed and swizzled
  textures a check takes every fourth sample, and the next check the ones beside them. A replaced texture is noticed at once, a
  change of a few texels up to three batches later. Linear textures are sampled in full each time (`TEX_CSUM_ALL=1`: all of them).
- **Render targets:** one bit per hash of an address answers "is this a render target?" for nearly every texture.
- **Commands:** runs of vertex constants are copied at once, and microcode that is there already is only compared.

Results in [performance-baseline.md](performance-baseline.md). Pictures of six recorded frames, played in turns on two graphics
chips, are identical to those before. Tests: `test_rsx_vp_run.c` and `tools/test_dynamic_texture_checksum.py`. Upstream candidate: yes.

## Pipelines built ahead of time and on several threads (patch 0080)

`rsx_d3d12_pipelines.c`, `rsx_d3d12_pipelines.h`, `rsx_d3d12_backend.c`. The graphics thread translated, compiled and created each new
pipeline by itself, one after another, which stopped the picture when a scene was shown for the first time. Worker threads do it now:

- **On demand:** a batch first asks for everything it misses, then waits, and builds along while it waits.
- **Ahead of time:** from lists of keys, the ones earlier runs needed (`<shader cache>/pipelines.txt`) and lists the host adds with
  `rsx_pipe_load`. A list holds numbers only. The programs come from the shader cache or from the host (`rsx_pipe_add_program`).

`RSX_PIPE_THREADS=<n>` sets the number of workers, 0 builds in the caller. `RSX_PIPE_AHEAD=0` leaves the lists alone. Here the list is
`tools/pipelines.txt`, and `game/shader_programs.cpp` reads the programs from the player's disc. Upstream candidate: yes.

## An inline transfer writes only its size (patch 0081)

`cellGcmSys.c`. `cellGcmSetInlineTransfer` sends an even number of words, so a transfer of one word has a zero behind it that the chip
drops. It was written, and cleared the word after the destination. Pixels past `SIZE_OUT` are now left out.
Test: `test_nv3089_engine_read.c`. Upstream candidate: yes.

## What a host's reports and statistics need (patch 0082)

- `spu_channels.c`: `spu_visit_contexts` calls a function for each SPU context with its position and local store, and
  `spu_report_contexts` prints them. `game/crash_report.cpp` names the job each worker is in with it, see [stadium-freeze.md](stadium-freeze.md).
- `ppu_loader.cpp`: the listing of guest threads shows who called each one.
- `ppu_fs.cpp`: counts the title's file reads and the time they waited. `FS_SLOW_MS=<n>` prints the slow ones, `FS_TRACE=<file>` all.
- `cellGcmSys.c`: counts the waits for a fence (`cellGcmFinish`) and how long they took.

Upstream candidate: yes.

## Picture options: render size, edge smoothing, anisotropic filtering (patch 0083)

New: `rsx_enhance.h` (settings and shaders) and `rsx_d3d12_enhance.h` (the passes), used by `rsx_d3d12_backend.c`. What they do for a player is
in [picture-options.md](picture-options.md). With no variable set, the renderer takes the paths it took before.

- `RSX_SCALE`: a surface of exactly the display's size gets a host texture 1.25 to 3 times as large (`OffRT.s4`, `OffDS.s4`, in quarters). Every
  recorded size stays the title's; viewports, scissors, clears and copies are multiplied where they are bound. A pass that is not enlarged
  samples a reduced copy (`rt_low`), and so do readbacks by the title. A depth surface that enlarged and other passes share by address has one
  host surface for each. A pixel program that reads its position gets it in the title's pixels.
- The display target is then a texture, filtered into a swap chain that follows the window: averaged when smaller, Catmull-Rom when larger.
- `RSX_AA`, `RSX_SHARPEN`: run on the surface the display is composed from, after the last full-screen triangle that reads another target and
  before the first draw behind the clear that follows. **That rule is NCAA 14's frame.** Another title may need its own.
- `RSX_ANISO`: raises the filter only of samplers that are linear between mip levels.

Limits: point sampling between surfaces of different scale is averaged first; depth read as colour is not. Shadow comparison against an enlarged depth
surface with unnormalised coordinates would divide by the host size; NCAA 14 has none.
Test: `test_enhance.c` (settings and window fit). Upstream candidate: yes, apart from the rule above.

## A target set as a texture but not read (patch 0084)

A draw that samples the surface it renders to gets a copy of it (`rt_feedback_copy`). The copy was made whenever a texture unit held the surface,
also when the pixel program does not sample that unit. NCAA 14 leaves its 1280x720 scene set on about 490 draws for the first 20 frames of a play:
490 copies of the whole surface, 7 ms of GPU time at 720p and 50 to 70 ms at 2160p. `dr_sampled_units` gives the units the program samples (already
known from `fp_scan`). Other units get an empty view and no copy, and no reduced copy either (`rt_low`). Upstream candidate: yes.

## Colour, FSR 1, shadow size, effect strength, ambient occlusion and HDR (patch 0085)

More picture options in the files of 0083. What they do for a player is in [picture-options.md](picture-options.md). With no variable set, the
renderer takes the paths it took before.

- `RSX_BRIGHTNESS`, `RSX_CONTRAST`, `RSX_SATURATION`, `RSX_UPSCALE=fsr`: in the pass that filters the picture into the swap chain. FSR 1 is written
  after AMD's `ffx_fsr1.h` (MIT, [licence](licenses/FSR1.txt)).
- `RSX_SHADOWS`: a host texture 2 or 4 times as large for a shadow map. That is a square of 512 to 2048 that only depth is drawn into, or one of
  colour whose side is not a power of two (NCAA 14 draws the players' shadows on the field into 640x640).
- `RSX_GLARE`, `RSX_AO`: just before the pass that applies the tone curve. It is known by its shape: three vertices into an RGBA8 surface of the
  display's size, sampling a 16-bit float surface of that size. Its other inputs are the depth, one texel of exposure and the flares.
- `RSX_BLOOM`: after a full-screen pass between two surfaces of an eighth of the display's size. `RSX_DOF`: after one that samples the picture at
  its full size, a half and a quarter; the full one is mixed back in.
- `RSX_AO`: the projection is searched for in the vertex constants of the scene's first draws (`rsx_enhance_projection`), as four columns.
  14 samples a pixel and two blur passes that stop at depth edges. It is multiplied onto the scene's colours only: the title keeps a mask in alpha.
- `RSX_HDR`: a 16-bit float swap chain (scRGB) when the window's display is in HDR, checked again when DXGI says that something changed or the
  window is on another display. The scene is asked how much brighter each pixel would be without the tone curve's shoulder and without the
  cut-off at white under flares and glow. That is kept beside the picture. The HUD's draws add up their cover in the surface's alpha, so at the end
  the extra light stays under the HUD, which is shown at `RSX_HDR_WHITE` nits.

**The rules above are NCAA 14's frame.** Another title may need its own. The tone curve in `film()` is that of NCAA 14's shader.
Tools: `RSX_HDR=force` (HDR output on any display), `RSX_HDR_DUMP=1` (saved pictures hold the HDR range, the peak at 255).
Test: `test_enhance.c`. Upstream candidate: the output passes and shadow sizes; the rest with rules per title.

## Depth read right after the pass that wrote it (patch 0086)

A draw that samples a depth surface as colour reads a colour copy of it (`ds_convert`), made again when the depth has changed. It was not made
again when the previous pass had the same surface bound, because most draws only have it left on a unit. NCAA 14's focus blur runs right after the
scene, on the same depth surface: it read a copy made after an earlier clear, took everything for far away and blurred the player in focus too.
The copy is now made for a draw that does sample it (`dr_sampled_units`). Seen in a cutscene before the kickoff at the original settings.
Of 68 recorded frames, 46 stay byte-identical, one gets its focus back and in 21 single edge pixels change. GPU cost: 0.01 ms.
Upstream candidate: yes.

## Camera, sun and lamps, and light beams (patch 0087)

`libs/video/rsx_light.h` reads the camera, the sun, the stadium's shadow map and the lamps out of NCAA 14's vertex constants and draws. Which constants, and how that was
checked, is in [camera-and-light.md](camera-and-light.md). A camera counts only if the view and its inverse cancel out.

- `RSX_VOLUMETRIC` (0 to 100): light in the air, in the files of 0083, just before the tone curve pass like `RSX_AO`. At about 640x360 whatever the size of the scene, so the cost hardly grows with it: 32 steps through the shadow map for
  the sun, and for each of up to 48 banks of lamps the stretch of the ray inside its beam, with six samples spaced evenly by angle. Two blur passes and the enlarging stop at depth edges. It is
  added to the scene's colours only.
- The stadium's shadow map is drawn once, as a chain of smaller copies, and kept. In a live match it is therefore a drawn surface, in a recorded frame often a texture in memory.
  Both are looked up.
- `RSX_LIGHT_DUMP=folder[,first[,every[,count]]]` writes what was read, with depth, scene and shadow map, for `tools/check_light.py` and the [ray tracing test](ray-tracing-test.md).

With neither variable set nothing is read, and the frame takes the path it took before.
Test: `test_enhance.c`. Upstream candidate: no, the constants are this game's.

## Better grass (patch 0088)

`libs/video/rsx_grass.h` replaces the color of two of NCAA 14's fragment programs, known by what they read: the flat turf and the strips of 3D grass. A program that is not
recognized is not touched. `RSX_GRASS` is `off`, `turf` or `on` (turf and blades).

- The camera's height and the direction to the sun go into parts of b1 that are otherwise zero.
- Blades fade out between 4 and 5 yards of camera height. Higher up the strips show as rows.
- The game draws the strips in cutscenes only. `match_grass` in `tools/ppu_hotfix.py` (func_0061AF98) asks for them in a match too, with `RSX_GRASS=on` only.

Without the variable the shaders are the ones from before: eight recorded frames are byte-identical. Upstream candidate: no, the programs are this game's.

## Switched-off textures read nothing (patch 0089)

Bit 31 of TEXTURE_CONTROL0 switches a texture unit on. `d3d12_bind_texture` ignored it, so a program that read a switched-off unit got the texture of an earlier draw. The unit is
now bound as empty, like one without a size. NCAA 14 showed it as colored rings over the whole field (func_0064DE68 draws that sheet). Of 20 recorded frames 18 are
byte-identical, and the two with rings are repaired. Upstream candidate: yes.

## A decrypted file counts only when it is whole (patch 0090)

`edat_resolve` decrypts an EDAT once, to `<name>.dec`, and opened that whenever it was newer than its source. NCAA 14's update has one of 522 MB. The first start of a folder
decrypts it with an empty window, which looks like a freeze. Whoever closed the window then left a cut-off file behind, and every later start read zeros past the cut: the game
waited for an archive header for good (`func_00EAD050`, `draws: 0`).

- The file is written as `<name>.dec.part` and renamed when it is whole.
- A `.dec` must have the size that the source's header gives, so folders that were already broken repair themselves.
- One decryption at a time. A second thread that opened the file meanwhile got the part that was there: 34 of 2,400 opens in a test with eight threads, now none.
- `edat_progress()` gives the percentage. The window's title shows it, and the freeze report does not count that time.

Test: `tools/test_edat_guest_klicensee.py` in the toolkit; four of its new checks fail without the patch. Upstream candidate: yes.

## Texture memory in blocks, texture checks on helper threads, a recorder thread (patch 0091)

Three parts for a graphics thread that did everything itself. Each has its own file and its own switch.

- `rsx_d3d12_texmem.h`, on by default, `RSX_TEX_BLOCKS=0` turns it off: guest textures are placed in blocks of 64 MB, which a thread takes from
  Windows one ahead of need. `CreateCommittedResource` cost 0.2 ms a texture, 20 ms in the frame of a scene cut. The place of a retired texture is
  free again when `grave_collect` releases it. `RSX_TEX_TIMES=1` logs count and time.
- `rsx_d3d12_jobs.h`, off by default, `RSX_JOBS=<1-3>`: helper threads for independent pieces. The first use is the check whether the textures of
  the last batch have changed (`tex_checks_start`). It starts with `render_frame`; a draw that binds a texture takes the answer, or does pieces
  itself until it is there. A piece only reads guest memory and works on a copy of the slot. Test: `test_rsx_jobs.c`.
- `rsx_d3d12_recorder.h`, off by default, `RSX_RECORD_THREAD=1`: `s_d3d.cmd_list` is a stand-in that copies each call into a ring, and one thread
  makes the same calls on the real list, submits it, signals the fence and presents. `rec_sync()` comes before anything the recorder may still read:
  a target or depth descriptor that is written again, or a list submitted from elsewhere. A list call the file does not know stops the program with
  a message. Whoever adds one to the renderer adds it there too.

Mesh checksums stay on the graphics thread: the title may overwrite the vertices as soon as the draw is taken.
Upstream candidate: the texture blocks, yes; the threads after more games have run with them.

## Pictures in between the title's own, and a FIFO thread that sleeps (patch 0092)

**Pictures in between**, `rsx_d3d12_between.h`, `RSX_FPS`, off by default. What it does and how it was checked: [in-between-pictures.md](in-between-pictures.md).

- Each half has its own command list (`s_bt.list`), so the list of picture N can run again while N+1 is recorded. The constants are rewritten in N's half
  of `vp_cb`; `s_part_fence` and `s_bt.settled` keep the backend out of that half until the last extra picture is done.
  The wait for them is not at the end of `render_frame` but in `half_ready()`, which every callback that writes to the half calls first. A new one has to
  call it too.
- `ResourceBarrier` on the title's list is a macro that calls `bt_note`: first and last state of every texture in the batch.
- `BT_USE(surface, how)` marks each use of a render target, depth buffer, mip chain, screen copy and reduced copy. Whoever adds a surface that
  lives from one picture to the next adds it to `bt_surface` too.
- With it on, the picture goes to an own texture (`s_out.bb`), and "RSX display" copies that into a swap chain of three buffers. `frame_index` is
  then the renderer's own count.
- `wait_for_gpu` stops the extra pictures and puts every surface back first. So does a read by the guest.
- `cellGcm_frame_time(ns)`: a host tells the title's own time of the frame that is built now. It travels with the flip (`cellGcm_flip_frame_time`).
- `bt_moves` lists the vertex constants that hold positions. That list, and only that, is this game's.

**The FIFO thread sleeps**, `cellGcm_rest(spin_us, max_ms)` in `cellGcmSys.c`: the thread that drains the FIFO looks for something to do for `spin_us`, then
sleeps until the title writes to `put`, to the label an ACQUIRE waits for or to a park word, or until a vblank; for `max_ms` at most, so nothing depends on the
wake-up. The coherence layer reports these writes. `spu_coh_watch_remove_unmark` (`spu_coherency.c`) also unmarks the line of a park word afterwards, as every
store to a marked line takes a lock. `GCM_REST_LOG=1` counts how often and how long it slept.

Upstream candidate: the sleeping thread, yes. The pictures in between once another title has given its own `bt_moves`.

## Less traffic between threads: reservations, indirect calls, SPU copies (patches 0093 to 0096)

From another contributor's speed package (their numbers 0082, 0083, 0092 and 0114), without the hook that belongs to their measuring tool.

**A reservation on its own cache line (0093).** Every `stwcx.` read the `reserve_addr` of every thread, which lay beside `cr`, `lr` and `ctr`: each commit took the
line with a thread's busiest registers away from it. 64 bytes on both sides keep the fields apart.

**Reservation versions (0094).** A commit no longer visits every thread. 4,096 slots, one cache line each, hold a lock and a version for the 128-byte lines that fall on
them. `lwarx`/`ldarx` note the version before they load the value, and a commit or an SPU's store raises it, so an older reservation fails. Two lines on one slot cost a
repeat, never a wrong result. A reservation now covers the whole line, as on the console; before, it was the one word.
`NCAA_RESV_SCAN=1` also does the old scan.

- Both sides need it: the program (`ppu_context.h`) and `game.dll` (`ppu_recomp.h`) share the layout of `ppu_context`, so `NCAA_GAME_ABI` is 3 and an older `game.dll` is refused.
- The lifter writes the new text. `reservation_versions` in `tools/ppu_hotfix.py` brings a tree that was lifted before to the same (6,478 places) and stops if one is left:
  a reservation without a version would fail for good.
- Test: `tools/test_reservation.py`, eight threads on the real loader: counters, a stack whose nodes come back, and each way to lose a reservation. With a plain
  compare-and-swap (`PPU_RESV_OFF=1`) it fails, as it should.

**A short path for indirect calls (0095).** `ps3_indirect_call` asked some twenty diagnostic switches on every call. With none of them set, a call to a known function does the
lookup and the bookkeeping, nothing else. A NULL or unknown target, an explicit target and the recursion cap take the full path. `PPU_ICALL_FAST=0` turns it off.

**A short path for plain SPU copies (0096).** A GET or PUT that needs nothing special skips the diagnostics of `mfc_submit` and `mfc_do_transfer`. A repeat of the last transfer,
a malformed one, a page not seen before, a stalled list on the tag or a PUT to a reserved line take the full path. A map of 1 KB blocks tells whether a copy lands on loaded
code; before, 64 slots were read for each. `SPU_DMA_FAST=0` turns the path off. `SPU_MFC_LOOKUP_CACHE` is now on unless `0` (`run_game.bat` set it already).
Test: `tools/test_spu_copy.py` sends 300,000 random transfers through both paths and compares memory, local store, tags, lost reservations and the list of loaded code.

Measured on December 28 (docs/performance-baseline.md): 13 to 23% more pictures with the frame limit raised, 5 to 8% on four slowed cores, 2 to 6% less processor use at 60 FPS.

Upstream candidate: yes, all four.

## Shader memory: room for a frame, and a program read when it is set (patches 0097 and 0098)

From the same package (its numbers 0108 and 0109). Of its 0105 only `ncaa_native_replace` came along, and of its 0105 and 0106 the few helpers that the replacement needs.
Only the program changes; `game.dll` stays as it is.

**Room for a frame of pixel programs (0097).** SPU jobs copy the pixel programs that draws use into a ring of two segments of 256 KB, one for each frame. A frame of a match
needs up to 2.2 MB, so it went round the ring several times, and a draw could read a program that a later one had already written over. The ring moves to 0xCF900000, above
the video memory the game knows of, with two segments of 3,072 KB. The last megabyte of the window, from 0xCFF00000, stays free. `func_00F0D524`, the release at a
segment's end, is replaced by host code, which moves the ring the first time it runs; `cellGcmAddressToOffset` accepts the addresses above the game's own memory.
`FP_RING=0` keeps the game's ring. `FP_RING_STATS=1` writes every 5 s how much one frame took at most and how many frames did not fit; with `FP_RING=0` it counts for the game's ring.

**A pixel program is read when it is set (0098).** The program is copied at the first draw after each SET_SHADER_PROGRAM, and the later draws of that set use the copy, as the
RSX does. Before, every draw read guest memory again. `FP_LATCH=0` turns it off. The part of their change that builds on their 0086, which is not in this series, is left out.

Measured on December 29 (docs/performance-baseline.md): no frame outgrows the ring any more; the speed is the same.

Upstream candidate: 0098 yes. 0097 belongs to this game.

## Loading, first contents of a target, and player parts (patches 0099 to 0101)

From the same package: its numbers 0098, 0112 and 0115. Its 0121 went into `tools/native_vmx.py` instead of the toolkit, see below.

**First contents of a target in blocks (0099).** A new render target or depth buffer gets its first contents from guest memory, with each value's bytes turned round. That now goes
16 bytes at a time. `RT_FILL_SIMD=0` turns it off. Checked against a plain byte-by-byte version: 5,600 rows in the four formats, no difference.

**Shorter sleeps while loading (0100).** On a loading screen the game's threads ask each other "done yet?" and sleep 1, 10 or 16 ms in between. At seven places these sleeps are cut to
between 0.25 and 1 ms. They are real sleeps on a Windows timer; `sys_timer_usleep` would spin, which costs a small processor the cores it loads with. All other sleeps keep their length,
and in the stadium none of the seven came to 60 ms in any 2 seconds. `LOAD_SLEEP=0` gives the game's own lengths, `LOAD_SLEEP_STATS=1` writes who slept where. Cutting one more place (005D3E74) gained nothing.

**A work buffer for each player part (0101).** All parts of a player share one buffer, so the game waits for every job before it starts the next part. When a job is still out, a part now gets
a piece of a ring of 1 MB at 0xCFF00000, and the game waits only when the ring starts over. `PART_RING=0` turns it off, `PART_RING_STATS=1` counts. It matters only on a processor without
AVX2 or with `NCAA_FACES=0`: otherwise there are no such jobs. Their longer spinning before a wait (30 ms) is left out.

**The job's loop on this thread (their 0121).** Their patch replaces the SPU job behind the player parts with host code. The job is BodyBlendsHelper; the name ShaderPatchSPU comes from the
folder names, which are one off (docs/spu-modules.md). With our faces (docs/cutscene-stalls.md) that job never starts, so the patch would have done nothing here. Its loop now does the work inside
`game.dll`, in place of the version that rounded a little differently: `BODY_BLEND` in `tools/native_vmx.py`.

Upstream candidate: 0099 yes. 0100 and 0101 belong to this game.

## Faster reading of the command list (patches 0102 and 0103)

From the same package, its numbers 0089 and 0117. The game sends about 67,000 command headers a frame (their count), and our reader asked each of them some thirty questions about flips, jumps,
labels, reports and diagnostics.

**Inline vertex words in one copy (0102).** The menus and overlays send their vertices inside the command list. A run of them is now one copy, and ten methods without a handler, sent very often, end
at once. `INLINE_RUN=0` turns the copy off. Their counter of methods (0088) is left out.

**Ordinary commands in one walk (0103).** `rsx_fifo_fast` goes from header to header and takes only what is certain to be ordinary. At a zero word, a jump, a call, a reference, a semaphore, a report, a label
write, a flip or a run that is not whole it stops, and the reader takes that word as it always did. `FIFO_FAST=0` turns it off; it is also off with the diagnostics that look at every word.

- Changed from theirs: one walk covers 16 KB at most. `cellGcm_fifo_recycle` and `gcm_fifo_next_segment` wait for the read position to move and give up when it stands still too long; in theirs it
  moved only at the end of up to 1 MB.
- The graphics thread's sleep (0092) is decided after the walk, from the same facts as before.
- Test: `test_rsx_fifo_fast.c` sends 30,000 random lists, 488,051 commands, through both ways and compares the state at each of 152,110 draws and clears, and every write. Five faults put in on purpose were
  all noticed. The reader's own tests (`test_gcm_*.c`) pass with it on and off, 13 of 16; two do not build on Windows and `test_gcm_walker_prof.c` fails either way.

Upstream candidate: yes, both.

## Cheaper drawing (patches 0104 to 0109)

From the same package: its numbers 0084, 0085, 0086, 0116, 0118, 0120 and 0122. Nearly all of them change `rsx_d3d12_backend.c`, where most of our own patches are, so they were merged by hand
into six patches. Left out: the prefetch of 0116 (it is already in 0103), a second search for the constants a vertex program reads (we have one), and their counters.
`DRAW_COST_STATS=1` writes every 600 batches how much work was left out.

**Vertex constants written once (0104).** Each draw had its own copy of all 512 vertex constants, 8 KB. A draw whose constants did not change since the draw before now uses that draw's copy, and a new copy gets
only the rows that the program reads. `VC_DEDUP=0` and `VC_ROWS=0` turn the two off. With in-between pictures (`RSX_FPS`) on, every draw keeps a copy of its own, because those pictures move the constants of single draws.

**Texture views kept (0105).** A view that was made before is copied from a list of 16,384 instead of made again. `SRV_VCACHE=0` turns it off.

**Pixel program and mesh of an earlier draw (0106).** While the copy of the pixel program (0098) stays the same, the next draw takes its scan, snapshot and constants over. A mesh that an earlier draw of the batch
hashed keeps its hashes. `FP_REUSE=0` and `MESH_MEMO=0` turn them off; `MESH_MEMO=check` counts meshes that changed within a batch.

**Only the texture units in use (0107).** A draw has 16 texture units and uses three or four. The others are no longer copied, searched or bound. Changed from theirs: an unused unit's surface numbers are set to
"none", where theirs hold what an older draw left. The searches for samplers and targets begin where the last one ended. No switch.

**Textures of an earlier draw (0108).** Draws with the same textures and targets share one window of views. A draw that reads a surface it writes shares with nobody. `TEX_SAME=0` turns it off.

**Vertices in blocks (0109).** Vertices in a row are converted an attribute at a time, 16 vertices together, also those inside the command list and those reached through a dense index list. `VTX_RUN=0`,
`VTX_BLOCK=0` and `INLINE_PLAN=0` turn the parts off. `VTX_PLAN=check` compares every value with the plain function.

Checks on four recordings of frames:

| Check | Result |
|---|---|
| Pictures after each of the six patches against the build before 0104 | 21 of 21 identical, on each recording |
| `RSX_FPS_TEST=1` after each patch | 21 of 21 identical, 347 to 689 extra pictures drawn |
| `RSX_FPS_TEST=2` after each patch, which has to fail | It fails: 3 of 21 on three recordings. `burst5` cannot show it, before 0104 either |
| 720p, 1440p and 4K with SMAA, 4x shadows, contact shadows, light beams and 3D grass; each switch off by itself; all off | 21 of 21 identical |
| `RSX_FPS_TEST=1` at 1440p with those options | 21 of 21 identical |
| `VTX_PLAN=check` | Over 4 billion values, 0 differ |
| `MESH_MEMO=check` | 200,000 meshes seen again on each of two recordings, 0 changed |
| `test_rsx_vertex_run.c`: 20,000 random draws, 8.5 million values | 0 differ; five faults put in on purpose were all noticed |

The in-between test needs a gap between saved pictures (`CELLMARK_DUMP_EVERY=3`): no extra picture is drawn for one that is saved, so with every picture saved it passes without testing anything.

Upstream candidate: yes, all six.

## No second look at what was not written (patches 0110 and 0111)

From the same package: its numbers 0103 and 0104. The renderer keeps the converted form of meshes and textures, and compared their bytes in game memory in every batch to see whether they had changed: about 2,300 MB
in 200 batches for the meshes of one recorded frame, nearly always for nothing.

**Pages that were written (0110).** `runtime/memory/vm_watch.c` makes pages of game memory read-only. The first write to one faults; a handler counts it, makes the page writable and lets the write go on. A page
written three times in 20 seconds is left alone for two minutes, then for twice as long each time.

**The renderer's use of it (0111).** A mesh that stayed the same for 60 batches, or a texture for 30, has its pages watched. It is compared once more under that protection and is then used without reading it until one
of its pages is written. `MESH_WATCH=0` and `TEX_WATCH=0` turn it off; with both, the handler is not installed. `=check` goes on comparing and reports every change the watch missed. `WATCH_STATS=1` prints what it does.

**The rule for new code.** Windows does not fault on a read-only page, it fails the call: `fread`, `ReadFile` or `recv` straight into game memory comes back short. Such a call stands between `vm_host_write_begin` and
`vm_host_write_end`, and so does anything that changes the protection of game memory. `tools/test_host_writes.py` fails when a new call does not.

Changed from theirs:
- Network data (`recv`, `recvfrom`, HTTP), `cellFsUtilReadFile`, random numbers, `vm_protect` and the SPU's commit are announced too.
- An announcement has an end. Theirs only had a start, so a page could be closed again while a slow disk was still filling it, and the read would have failed.
- New memory is committed by the watch itself, under its lock. Theirs left that to the next handler, and a page closed in between would have stayed writable unseen.
- The error number of a failed network call survives.

Checks on recordings, before the game had run with them. Since then both have been in every build that passed ten starts and a full game (December 29, 30 and 31).

| Check | Result |
|---|---|
| `test_vm_watch.c`: three threads write, one has files read, one opens new memory, for 4 seconds | 659,000 watches started, 139,000 writes caught, 246,000 file reads: 0 missed, 0 short; eight faults put in on purpose were all noticed |
| 40 pictures out of 400 against the build before, on each of four recordings | 40 of 40 identical |
| Three recordings that use the same memory, switched every 1, 65 or 90 pictures, on against off | 40 of 40 identical |
| `=check` on the four recordings and while switching | 7.4 million uses, 0 changes missed. A watch broken on purpose: 3,566 missed |
| In-between pictures, at 720p and at 1440p with all options | 21 of 21 identical; `RSX_FPS_TEST=2`, which has to fail, 0 of 21 |
| 1440p and 4K with all options; each switch off | 21 of 21 identical |

Time per frame on the recordings, after the watch has begun (four runs each):

| Recording | Before (0109) | With 0110 and 0111 | Slowest 1% |
|---|--:|--:|---|
| `grass4` | 7.41 ms | 5.30 ms | 8.71 to 6.09 ms |
| `grass5` | 7.03 ms | 5.22 ms | 9.54 to 6.70 ms |
| `grass8` | 6.45 ms | 4.76 ms | 8.68 to 5.94 ms |
| `burst5` | 5.09 ms | 3.31 ms | 5.81 to 3.77 ms |

A recording plays the same frame again and again, the best case for this. In a match more memory changes, and the gain will be smaller.

Upstream candidate: yes, both.

## Render sizes up to 8K (patch 0112)

`RSX_SCALE` took 1 to 3 times the title's size. It now also takes 4, 5 and 6 times: `2880p` (`5k`), `3600p` and `4320p` (`8k`) for a 1280x720 title.
Nothing else changed: the renderer already sized every surface from the one factor. Below the title's own size nothing is offered, on purpose.

| Check | Result |
|---|---|
| `test_enhance.c` | The new values are taken; 0.5, 0.75, 540p, 7 and 8 are refused |
| One recorded stadium frame at 4K, 5K and 8K (RTX 4070, 12 GB) | A whole picture at each size, averaged down to the window. 8K: about 10 ms a frame for this recording, against 8 ms at 4K |

One match at 8K with the original picture otherwise (RTX 4070, December 29): it plays, with 2.6 GB of graphics memory in use. Plays ran at 47 FPS: four frames in five took 16.7 ms and one in five 50 ms, although the card needed only 6 to 11 ms a frame. Why those frames take three refreshes is not known.

Not checked: a match at 5K, the picture options at those sizes in a match, and a card with less than 12 GB.

Upstream candidate: yes.

## A picture wider than 16:9 (patch 0113)

Another contributor's "true 21:9" work (their 0126 and 0127), carried over by hand onto our render size system: their patches do not apply here.
`RSX_ASPECT=21:9`, `32:9`, `W:H`, `WxH` or `auto` (the main display's shape); `RSX_FULLSCREEN=1` starts in a borderless window over the display and
Alt+Enter switches at any time. The height still comes from `RSX_SCALE`; the width is height times the shape.

- **The camera.** The title's `SetCamera` (`005A8730`) is replaced: a 16:9 perspective projection gets its x scaled by 16:9 over the picture's shape, and
  the culling angle widens with it. The game's own matrix is put back afterwards, so what it works out for labels stays in 16:9 terms.
- **The 2D.** Menus and HUD are drawn with four vertex programs, known by their hash. Each draw is squeezed back to its 16:9 shape around the middle;
  bars that ran from edge to edge still do, full-screen photos fill the width, strips that touch an edge stay pinned to it, and score bar pieces parked
  outside the screen are cut. Three scenes with a camera of their own have rules of their own (the conference logo wipe, the menu wall, the player in Edit Player).
- **Surfaces.** A display-sized surface has a horizontal factor of its own (`gx_len_x`, the flag `GX_WIDE` in its scale). With `RSX_ASPECT` unset every
  expression is the old one.

| Check | Result |
|---|---|
| `test_enhance.c` | The shapes are read; narrower than 16:9 and wider than 32:9 are refused |
| Recorded frames at 16:9 against the build before | Pictures identical; times the same within the noise of a busy PC |
| One match at `21:9` (1680x720), computer against computer, 199 pictures looked at as sheets and three at full size | The camera is widened in every view; players and field are not stretched; the score bar keeps its shape in the middle and its strip reaches both edges; the menus sit in the middle exactly where they are at 16:9, and tiles that 16:9 cuts off at the right edge show whole. 60 FPS in plays, as at 16:9 |

Not checked: other shapes than 21:9, `auto`, full screen, Dynasty and the other modes, the picture options (ambient occlusion, light beams, grass, HDR)
on a wide picture, in-between pictures on a wide picture, the three special scenes, a user playing. The contributor's own list of flaws applies: the
menu wall and the strip under the menus are wider than drawn, and full-screen photos lose about 13% at the top and at the bottom.

Upstream candidate: the surface part yes; the camera and the 2D rules are this title's.

## A flip can stand for two refreshes (patch 0114)

`GCM_FLIP_VSYNC` holds a VSYNC flip until a vblank has passed since the one before. `g_gcm_flip_refreshes` makes that two or more: a host sets it,
on the thread that drains the FIFO, to hold a title that flips at every refresh to every second one. 1, the start value, is the code as it was.
NCAA 14 uses it for `NCAA_PLAY_FPS` ([older-pcs.md](older-pcs.md)): plays at an even 30 on a PC that cannot hold 60.

Two other places were tried first and do not work for this title: its own count of refreshes per frame (it sets the count again with every frame),
and the word its vblank handler counts down (used in cutscenes only; in plays the flip is what paces the game).

| Check | Result |
|---|---|
| A match on four slowed cores, `NCAA_PLAY_FPS=30` | 98.7% of the match's frames between 30 and 37 ms, none under 20; menus at 60 |
| The same without it | 55% under 20 ms, 18% between 20 and 30, 25% between 30 and 37 |

Upstream candidate: yes.

## Six command writers in native code (patch 0115)

Another contributor's patch 0106. Six small functions of the title write two or four command words each (texture address, filter, control, border
colour, image rectangle, vertex array format and offset), and LoopRender calls them thousands of times a frame. The lifted versions spend most of their time
saving registers. `ncaa_native_replace` puts native ones in their place: `01230584`, `01230628`, `01230D0C`, `012311E4`, `012312C8`, `01231F94`.
`NATIVE_GCM=0` keeps the lifted ones. They use the reserve helper that patch 0097 brought.

| Check | Result |
|---|---|
| `tools/test_native_gcm.py`: lifted and native on the same random arguments, 200,000 times each, the buffer full in a third of them, the callback refusing now and then | Same words, same context, same calls of the callback. A shift changed on purpose is caught at the first try |
| First match with it and the rewritten library | No fault seen in 198 pictures; see [game-code-rewrites.md](game-code-rewrites.md) |

A function replaced this way must be in `NATIVE_REPLACED` of `tools/ppu_rewrite.py`, which stops when the two lists differ.

Upstream candidate: no, it is this title's code.

## A long wait for a pipeline is logged (patch 0116)

When the graphics thread waits more than half a second for a pipeline, `rsx_pipe_get` now says which one (hashes of both programs), how long, and how
often its loop went round. One match on December 29 stood for 25.8 s on a single new pixel program of 2.6 KB, with a changed score bar file that is no
longer used; the log could not say why. The line is there for the next time. No change in behaviour.

Upstream candidate: yes.

## Vertices decoded on the graphics card, and model files (patch 0117)

Another contributor's patches 0123 and 0124. Until now the processor turned every vertex of a draw into a fixed form before the card saw it. Now the
card's vertex shader reads the PS3's own vertex bytes and decodes them: each vertex program gets a second form (its hash XORed with `0x6A09E667`), the
bytes go into a ring of 2 x 96 MB (`GVF_RING_MB`, 16 to 256), and a mesh that stays the same is kept as its raw bytes, about a ninth of the converted
form. Neighbouring draws with the same state are joined.

`GPU_VTX=0` is the old path, `GPU_VTX=check` runs both and compares every value; `MESH_RAW=0` keeps only changing vertices on the new path;
`GVF_MERGE=0` joins no draws; `GVF_STATS=1` prints counts. `MESH_DUMP=<folder>` writes each kept mesh to a file once and `MESH_PACK=<folder>` loads such
files in place of the game's meshes: the first step towards replacing models. The old `GPU_VTX=1` experiment of the toolkit is gone.

Ours differs from theirs: the shader text and its CPU model are in a header of their own (`rsx_gpu_fetch.h`) with a test; the pipelines built ahead of
time are built in the form that will be used, so the first match does not stop for the second form; a draw falls back to the processor when its fetch
shader does not compile, when the ring is full, or when the buffers cannot be made at all. The fetch form needs shader model 5.0 and one raw buffer,
which Direct3D feature level 11_0 has.

| Check | Result |
|---|---|
| `test_rsx_gpu_fetch.c`: the shader's decode, modelled on the processor, against the converter | 29 million values of 17,244 random draws: the same bits, except half floats too small for a normal number, which the card keeps and the converter turns to 0 |
| `test_rsx_pipelines.c` | Four runs on one cache folder, with the path on and off |
| Three recordings, switched off, against the build before | Pictures identical, time the same |
| One recording, switched on | 7 pixels of 921,600 differ, by 2 of 255 at most (the small half floats) |
| A match with `GPU_VTX=check`, `MESH_WATCH=check`, `TEX_WATCH=check` | Two values reported, both the small half float; 0 missed writes in 16 reports |
| A match of 200 s looked at as sheets, one at 21:9, one with in-between pictures | No fault seen |

Ten starts and a full game of 50 minutes passed with it on. Not checked: a card of 2013, a card with 2 GB, `MESH_PACK` with a changed model.

Upstream candidate: yes.

## The recorder hands over whole batches (patch 0118)

Another contributor's patch 0125 puts the driver's work on a second thread. Our recorder of patch 0091 (`RSX_RECORD_THREAD`) already was that thread,
but handed calls over 2 KB at a time and was off by default. It now keeps a batch until it is submitted, as theirs does, and is on by default
(`GFX_THREAD=0`: off; `GFX_THREAD_STATS=1` prints the driver's time per batch and the graphics thread's waits). Their recorder ended the program at a
call it did not know. Ours records the 27 calls the renderer makes; any other one waits for the thread to catch up, is made on the real list, and is
named once in the log.

It turns itself off, with a line in the log, when in-between pictures are on (`RSX_FPS` shows pictures on a thread of its own), with `GPU_OVERLAP=0`
and under RenderDoc. `RSX_RECORD_THREAD=1` still selects the old streaming.

| Check | Result |
|---|---|
| `test_rsx_recorder.c` | 4,001 batches against a list that runs them directly, in both modes: identical; a batch larger than the ring; every one of the 60 methods has a handler |
| Recordings, on against off | Pictures identical |
| Recordings with both patches on, against stage 6 | 17 to 21% less time per frame (5.6 to 6.0 ms against 6.9 to 7.2) |
| A match of 200 s | Graphics thread 0.9 ms per play frame against 1.6 to 1.9; 0.27 to 0.45 ms of driver calls a batch on the second thread; the graphics thread waited for it 0.05 to 0.3 ms at a time |

Ten starts and a full game of 50 minutes passed with it on, the same evening.

Upstream candidate: yes.

## In-between pictures with a fresh price (patch 0119)

`rsx_d3d12_between.h`. Four changes to the schedule of `RSX_FPS`:

- **The price of an extra picture.** It was measured on extra pictures only, so with none running it stood still. After one heavy moment the
  schedule refused every extra picture for as long as the title made 60 a second: 41% of the play time of a 4K match. With none for half a second
  the title's own picture stands in (`bt_each_ms`); a new measure after a pause counts whole; a rise counts at once by half, a fall by a tenth.
- **The title is behind.** Pictures that come late are counted (a step over 20 ms that is not a scene held at 30, or over 40 ms). Late in two
  looks of half a second running: no more extra pictures than the display shows. In four more: none. Four good looks: back a step.
- **Under 25 a second** no extra pictures: they would be guesses 40 ms and more ahead.
- **Two processors or fewer:** none; the thread that shows them would stand in the title's way. `RSX_FPS_FORCE=1` shows them all the same.

| Check | Result |
|---|---|
| A match of 330 s at 4K with every picture option, `RSX_FPS=max`, against the build before | 118 pictures shown a second in plays against 98; play time without a picture in between 0% against 25%; the title's own 60 unchanged (slowest 1% 56.1 both) |
| 720p `max` | Not run again after the change |

Not checked: `RSX_FPS=display` and a number, a display without variable refresh, the backing off in a match (no match of the day was behind with
pictures in between on), recorded frames with `RSX_FPS_TEST=1`.

Upstream candidate: yes.

## The overlay search, and the lock's long wait (patch 0120)

`runtime/spu/spu_channels.c`: `spu_overlay_note_get` compared the first 16 bytes of every DMA GET of 512 bytes or more with every registered code
signature (up to 512), 3 to 5% of a job worker's time. A bit for each signature (4,096 bits, set before the count that publishes the entry) lets
a GET of data leave before the search. What can match is unchanged.

`runtime/spu/spu_coherency.c`: the waiter that gives up spinning for the line lock after about a millisecond sleeps on the lock word and is woken
when the lock is given up, where it slept a blind millisecond (`SPU_LOCKLINE_SLEEP=1`: as before). A lock that sleeps after a few pauses was tried
and taken back: see [performance-baseline.md](performance-baseline.md#two-things-that-were-tried-and-taken-back).

| Check | Result |
|---|---|
| `tools/test_spu_lockline.py` | Eight threads on two processors, 1,200,000 additions under the lock: the sum is exact in all three modes |
| `tools/run_tests.py` | Passes (the SPU overlay tests among them) |
| Matches on the whole PC and on three slowed cores | See the performance document; no fault |

Upstream candidate: yes.

## A label write wakes its sleepers (patch 0121)

`libs/video/rsx_commands.c`: after the back-end label write (`0x1D70`) the renderer calls `g_rsx_label_written` with the word's guest address,
if a host has set it. A host that would rather sleep on a label word than let the title poll it between short sleeps sets the hook and wakes
its sleeper there; without a hook nothing changes. Our use: `ncaa_label_wait` (`game/frame_timer.c`), called from the title's wait at `00F23B4C` by a hotfix.

| Check | Result |
|---|---|
| A match with `NCAA_LABEL_LOG=1` | 470 to 960 waits in 10 s ended by the renderer's write, the others by their millisecond (the wait spans the frame limit) |
| The title's render loop | 13% of a core against 31% |

Upstream candidate: yes; the hotfix is ours.

## From the contributor's package of 2026-12-30 (patches 0122 to 0125)

The package (`recomp-optimization-ultrawide-handoff-2026-12-30`, their patches 0081 to 0132 on the old `PerfTest-Dev` tag) is the two earlier
ones again, byte for byte, plus 0128 to 0132, a correction and a cloth step. What we lacked and could prove was ported by hand, each piece
with a switch. Not taken: their frame thread (`RF_ASYNC`: it needs the second graphics thread, which is off with in-between pictures), the
command ring size (broken by their own note), their 0132 (our depth surfaces are keyed by address and scale already), the joined full-screen
passes, picture swaps and additive sums (they would meet our picture options), `GFX_SAME` and `DRAW_AHEAD` (made for their threads), and the
cloth step (below).

### Threads start in non-Java mode (patch 0122)

`runtime/ppu/ppu_context.h`, `ppu_loader.cpp`, `libs/spurs/cellFiber.c`: a new thread's VSCR has the NJ bit set, so the vector helpers count
numbers under about 1.2e-38 as zero, as RPCS3 does (`bool nj = true` in its thread). Before, VSCR stayed 0 and nothing ever wrote it. The
rewritten library passes the same bit as a constant ([game-code-rewrites.md](game-code-rewrites.md)). The contributor's own correction flushes
less than the toolkit's helpers do and flushes the compares' inputs, which they do not; ours follows the helpers, so lift and rewrite stay equal.

Not checked: a real console. Seen in a match: no difference in processor use beyond what two matches differ.

### A table of methods, and texture words that change nothing (patch 0123)

`libs/video/rsx_commands.c`: `METHOD_TABLE` stores the 132 plain state methods by a table in the fast walker (`=check` compares every entry with
its handler at start: 0 differ), and the five draw-time methods are reached directly. `TEX_SAME_WORD`: a texture word that writes what the
unit holds does not mark the unit changed. Both on; `=0` off. New test `test_rsx_method_table.c`: 30,000 random lists, on against off, the same
state at every draw.

### Three more routines in native code, and texture-off commands left out (patch 0124)

`runtime/ppu/ppu_loader.cpp`:

- `008DEDC0`, the constant block writer (the top lifted function of the render loop), with the six writers of patch 0115 (`NATIVE_GCM=0`).
- `013E98CC` (memcpy) and `0069D6E4` (strcmp), `NATIVE_MEM=0|1|check`. Without the contributor's AVX2. The original is a memcpy, not a
  memmove: theirs treats every overlap as a memmove and so differs from the game's; ours keeps the original's direction. Copies that overlap
  nearer than 48 bytes against that direction can still differ and are named in the log; a match had none in 11 million copies.
- `TEX_OFF`: the writer `01230628` resends "texture off" for units 7 to 15 on every call. A word is left out when the same word was the last
  one for that unit in the same run of calls, by thread, context and buffer (stricter than theirs). `=check` proves each one in a live run.

| Check | Result |
|---|---|
| `tools/test_native_gcm.py` | Seven writers: 200,000 random calls each against the lifted code, the same words, context and callbacks; with `TEX_OFF` 175,165 words left out of 2,000,000 calls and the reader's units equal after every call |
| `tools/test_native_mem.py` | 240,125 copies apart and 159,647 overlapping ones identical; 383,204 compares identical; the 228 "unsure" overlapping ones differ in 135, as documented |
| A match with `TEX_OFF=check NATIVE_MEM=check METHOD_TABLE=check` | 20 million repeated switches compared, 0 differ; 11 million copies, 0 overlapping; 132 methods, 0 differ |

### Pixel program scans, long lists, quads, a photo in quarters (patch 0125)

`libs/video/rsx_d3d12_backend.c`:

- `FP_SCAN_SIMD`: pixel programs compared 32 bytes a turn through a mask (SSE2) and their constants four at a time (SSSE3 where the build has
  it). `FP_KNOWN`: a known program is copied by its known size.
- `MESH_CHUNKS`, `MESH_QUADS`: the second piece of a list too long for one draw, and lists of quads, are kept in the mesh cache. Copied
  vertices a frame fell from 59,500 to 18,200 in a grass close-up recording and from 14,100 to 6,100 in a play recording. `GVF_WHO=1` names
  what is still copied every frame.
- `MSG_POLL_MS` (2): window messages are read every 2 ms, not at every call.
- `RSX_ASPECT_QUARTERS=1` (off): a full-screen photo drawn as four quarters fills a wide picture (CFBR's title screen). Off until the title
  screen has been looked at with it.

| Check | Result |
|---|---|
| Nine recordings (plays, the coin toss, grass close-ups), against the build before | Pictures identical byte for byte with everything on, with everything off, and with each switch off singly |
| The same with `RSX_FPS=max` and `RSX_FPS_TEST=1`, and at `RSX_ASPECT=21:9` | Identical |
| Time on recordings, least of five runs in turn | 3.68 ms to 3.23 ms a frame (12.3% less): the scans 5.1%, the method table 4.8%, the known size 3.5%, the long lists 1.2% |

Not checked: a recording of a front-end menu (none exists), the title screen at 21:9, `MESH_MAIN` (meshes in main memory: the replay tool
refuses such recordings, and none of ours has one).

### The cloth step, not taken

Their step 6 runs the cloth solver "2.6 times faster". Measured outside the game on the real lifted functions: the gain comes from running bare
vector instructions with denormals flushed by the processor, which is not exact (a sum that rounds up to the smallest normal number, the sign of
infinity minus infinity), not from flattening: an exact flattening was slower than the original (1,030 to 1,060 ns a call against 900 to 960).
Their helper threads spin while they wait, and their towel limit changes what the game computes. None of it is in.

Upstream candidates: 0122, 0123, 0125 yes; 0124 is this title's.

## The store-conditional's locks in one order, and a slot lock that gives way (patch 0126)

`runtime/ppu/ppu_loader.cpp`, `ppu_stwcx32` and `ppu_stdcx64`. With two or three processors the title stopped for 2.4 to 3.1 s at a time, several
times a match on two, about every second match on three. A sampler outside the program showed the same picture in every stop:

1. A thread of normal priority did a store-conditional on a line of EA's job queue. It took the slot lock, then, because an SPU had the line
   reserved, waited for the lock-line lock, and after 4,096 pauses gave up its processor (`SwitchToThread`) with the slot lock still held.
2. A thread above normal priority (the title's audio and job-manager threads: guest priority under 256) came to the same slot and spun in
   `resv_lock`, which was `while (*L) YieldProcessor()`: no yield, no sleep. It kept its processor for good.
3. The other processor was held by a thread that never blocks either (an SPU job's poll loop, or the second of the two raised threads).
4. The holder needed microseconds and got none, until Windows raised the starved threads. The title's watchdog was starved with them.

Two changes:

- **One order.** The lock-line lock is taken before the slot lock and never while holding it. A first look at the reservation without a lock
  spares both when it is lost already; the look that counts comes under both. Whether an SPU has the line reserved is looked at again with
  the slot lock held, right before the swap: a first version that looked only before the locks froze a loading screen, because a swap that
  lands outside the lock-line lock while an SPU pops the same line orphans a node of the job queue.
- **A slot lock that gives way.** After 1,024 pauses a waiter sleeps on the lock word (0 free, 1 held, 2 held and somebody may sleep) and is
  woken when the lock is given up, so a holder of any priority gets to run. `PPU_RESV_SPIN=1`: the bare spin.

| Check | Result |
|---|---|
| Two slowed processors, matches of 117 to 186 s: stops of 1.5 s and more | 5 before (worst 2,788 ms); 0 and 0 after (worst 547 and 629 ms). Frames a second in the match: 17.6 before, 25.5 and 21.8 after |
| Three slowed processors | Before: a stop of 2,388 to 2,566 ms in two matches of three. After: none in two matches (worst frame 77 ms), plays 59.9 FPS |
| Without a build, before the fix | The raised threads set to normal priority from outside: 0 stops. Store-conditionals without the locks (`PPU_RESV_OFF=1`): 0 stops, then a freeze |
| `tools/run_tests.py` | Passes |

Not checked: a real PC with two or three cores (the stand-in limits a 24-processor PC to two or three, and Windows may queue threads
differently there); a full game. Left: gaps of 0.3 to 0.7 s about once a second on two slowed processors, where SPU workers sit in poll loops.

Upstream candidate: yes, for any title on few processors.

## Where the walker stands, for a stall listing (patch 0127)

`libs/video/cellGcmSys.c`: `cellGcm_stall_note()` prints what the walker's last rest waited for, where it stands, the word there, `put`, and the
vblank and flip counters. Our listing (`NCAA_STALL_MS`, `game/crash_report.cpp`) calls it, and now lists the renderer's threads, the render loop
and the main thread with their stacks even when they sleep. Two things learned with it: the long listings at the end of a test run are the
runner closing the window, not a stop; and in a real stop of the kind above nothing is listed at all until it is over, because the listing's
own thread is starved.

Upstream candidate: yes.

## The write counter rises before the pages open

`runtime/memory/vm_watch.c`, `release()`. After a write to watched pages the handler counted them, made them writable, and only then raised the
counter for all pages together (`s_epoch`), which is the renderer's first and quickest look. Between the last two, another thread could write to
the same pages without a fault while the renderer still saw the old counter and took its mesh or texture for unchanged. It was noticed at the
next look, so at worst a picture used data that was one look old. The counter now rises before the pages open.

Found on December 31, 2026, by `tests/test_vm_watch.c` under load: 1 missed write in 458,536, and rarely enough that most runs pass. The test now
forces the order with two threads: the old code fails every time, the new one passes. With the released version the fault is there
(releases of December 30 and 31; the one of January 1 has the fix). No fault in a picture was ever traced to it.

Open: on January 1, 2027, with this fix in, one run beside other tests missed 1 write in 456,563 again, and the next run passed. Reading the order of the steps
once more showed no further gap. Not looked into: whether a store that another processor made just before the pages were closed can become visible after the copy.

Upstream candidate: yes, with patch 0110.

## A title's own files over the game's

`include/ps3emu/vfs_layer.h`, `runtime/syscalls/sys_fs.c`, `libs/filesystem/cellFs.c`, `runtime/ppu/ppu_fs.cpp`. One pointer, `ps3_vfs_over`. The three
path translators hand their finished host path to it, so a mod loader can put another file in its place, and `cellFsReaddir` and
`cellFsGetDirectoryEntries` list a folder from it when it adds something there. Without a layer the pointer is NULL and nothing changes.
Our loader is `game/mods.cpp` ([mods.md](mods.md)). `sys_fs_readdir` and the toolkit's own `cellFsReaddir` in `libs/filesystem` do not ask it: this game lists its
folders through `ppu_fs.cpp`.

The same pointer can change what is inside a file, without writing to it: `file()` is asked when `cellFsOpen` opens one to read, and
`read()` then sees every read of it, blocking or not, and may put other bytes over the disk's or add some behind the end. Seek from the end and `cellFsFstat` use its
size. Only `ppu_fs.cpp` does this. We use it to replace single files inside the game's archives.

Upstream candidate: yes, for any port with mods.

## A file that is not there has no licence, and a file can be renamed

`libs/network/sceNp.c`, `runtime/ppu/ppu_fs.cpp`. The licence check (`sceNpDrmIsAvailable`) said yes to every name. NCAA 14 asks about `<name>.edat`
before it opens `<name>`, and on a yes it uses the longer name from then on, also for a file that it is about to write. And `cellFsRename` was the toolkit's general
one, which looked in another folder than this game's files and failed. Together: on a copy of the game without a finished `hdcache.ast`, the game built its
cache as `hdcache.ast.copying.edat`, could not rename it, and started again for good. The player saw LOADING for ever. People with an RPCS3 folder that
had been played never met it, because their cache was there.

The check now answers ENOENT for a file that is not there, asked through `ps3_guest_file_there`, and `ppu_fs.cpp` has its own `cellFsRename`, which replaces an
existing file as the PS3 does. Seen in the running game: the cache is built once, renamed, opened, and the main menu comes up.

Upstream candidate: yes, both.

## An exit code for the host's own quit

`libs/system/cellSysutil.c`, `libs/system/sysPrxForUser.c`. A program that calls `ps3_host_quit` can set `ps3_host_exit_code` first, and the process ends with that code,
whether the title ends itself on request or has to be ended. We use 75 for "start the game again" ([menus.md](menus.md)). Unset, nothing changes.

Upstream candidate: yes.

## Picture options that change while the title runs

`libs/video/rsx_d3d12_backend.h`, `rsx_d3d12_backend.c`, `rsx_d3d12_enhance.h`. The picture options were read once, at the start. `rsx_d3d12_backend_option(name, value)`
takes one from any thread and says whether it shows from the next frame on. Those that are a number for a pass of ours (brightness, sharpening, edge smoothing and the
like) wait in one word each, and the graphics thread takes them between two frames; a pass's program is compiled at its first use, as before. Full screen goes to the
window's own thread. The others are built into textures, pipelines or the swap chain: the answer is 0, and nothing changes. A host that never calls it runs as before.

Seen in the running game: brightness, contrast and color while the slider moves, and full screen on and off. Edge smoothing and sharpening were taken, but not looked at in a
match. Two recordings come out byte for byte as before.

Upstream candidate: yes, for any port with a settings screen.

## Encrypted files in seconds

`libs/filesystem/edat.c`. `edat_resolve` unpacked an EDAT with AES in plain C and went back to the table of blocks for each block. College Football Revamped's update
archive of 522 MB took about three minutes. Now it uses the processor's AES instructions if `cpuid` names them, and the plain code if not, reads the table in one go and
the data from front to back. The same file takes 5.8 seconds and comes out byte for byte as before. Places behind 2 GB no longer go through a `long`.

Test: `test_edat_guest_klicensee.c` compares both ways for all lengths, and unpacks without the instructions too. Upstream candidate: yes.

## In-between pictures and sheets of small pictures

`libs/video/rsx_d3d12_between.h`. A title can draw many small pictures into one surface, a cell for each, and only some of the cells in each frame. NCAA 14 does that
with the poses of its crowd. Draws of two frames were matched without a look at the viewport, so a draw found its match in another cell, and the extra pictures
went from one pose to another and back. Now a draw whose viewport covers only a part of its surface is matched inside the same part, and if the frame before did not draw
that part, the draw stays as the title made it. `RSX_FPS_CELLS=0` is the old way. `RSX_FPS_SHOTS` takes the "last" picture first, the one that tells most, because
the title often wants the card back before the second.

What was seen: [in-between-pictures.md](in-between-pictures.md#the-crowd). Upstream candidate: together with the in-between pictures.

## What a system call writes is a store like any other

`runtime/syscalls/lv2_guest_store.h` (new), and the system calls that answer through a pointer: `lv2_register.c`, `sys_ppu_thread.c`, `sys_event.c`, `sys_mutex.c`, `sys_cond.c`,
`sys_rwlock.c`, `sys_semaphore.c`, `sys_timer.c`, `sys_memory.c`, `sys_vm.c`, `sys_fs.c`. They wrote their results straight into guest memory. A PUTLLC of an SPU compares a line and then
copies all 128 bytes, and a result that landed between the two was overwritten with the old bytes. The title's own stores have taken the lock-line lock on a reserved line for
a long time (`VM_WRITE_COH`). Now these results do too, and the SPU loses its reservation as on the console. A line that no SPU has reserved costs one test, as before.

NCAA 14 keeps the ids of its SPU threads in the line in which the threads count themselves, and lost one in about 500 starts
([stadium-freeze.md](stadium-freeze.md)). `LV2_STORE_COH=0` is the old way. Any title that stores a result of a system call beside something an SPU updates can have this.

Also new: a user event of an SPU thread on a port that was never connected is counted (`g_spu_unheard_events`) and named in the log. From outside it looks like any other hang.

Test: `tools/test_syscall_store.py`. Upstream candidate: yes.

## Questions that a person answers

`libs/system/host_ui.h` (new), `libs/system/cellMsgDialog.c`, `cellSaveData.c`, `cellGame.c`, `libs/input/cellPad.c/.h`, `libs/video/rsx_d3d12_backend.c`. Messages were answered and lists of saves decided without showing
anything. A host program can now register two functions, one that asks and one that takes the question away, and then:

- `cellMsgDialogOpen2` shows its message and reports the button that was pressed. Close and Abort take the window down, and an answer that comes after that reaches nobody.
- `cellSaveDataListLoad2` and `ListSave2` show the list as the title set it up: its order, its first row, its "new save". Saving over a save asks.
- `cellSaveDataFixedLoad2`, `FixedSave2` and `FixedDelete` ask unless the title says not to. `cellSaveDataDelete2` shows all saves and deletes the one that was chosen.
- What a callback says about a failure (no space, damaged, its own text) is shown where the title asked for it.

Progress bars and every host that registers nothing stay as they were. `cellPad_hold_from_title` keeps the controllers still for the title meanwhile, and the D3D12 window leaves Esc to the question.

What it looks like in NCAA 14: [dialogs.md](dialogs.md). Tests: `test_dialog_host.c`, `test_savedata_host.c`. Upstream candidate: yes.

## Textures are read at their draw

`libs/video/rsx_d3d12_texearly.h` (new), `libs/video/rsx_d3d12_backend.c`. Labels are written when the FIFO gets to them, but a batch of draws read its textures only when it was drawn. A title that
waits for the label and then uses the memory of a texture again got the new bytes painted in place of the old ones. Now the bytes of a texture that is new, or that changed within the last four batches, are copied
when the draw is recorded, as its vertices always were. Linear textures are left out, because titles write into them during a frame.

NCAA 14 painted noise on its field in place of a logo, now and then ([field-logo.md](field-logo.md)). `RSX_TEX_EARLY=0` is the old way. Upstream candidate: yes, for every title that streams.

## The first controller can get lost too

`libs/input/cellPad.c`. Port 0 is always a pad, because the keyboard plays it when no controller is there. So a title was never told that the first player's controller had run flat or was pulled out, and the
match went on without them; on every other port it paused and said which one. Now port 0 reads empty once a controller that was there has gone, until one is back or a key is pressed. With no controller from
the start nothing changes. `PAD_LOST=0` is the old way.

Seen in NCAA 14: pulled out during a kick-off and before a snap, one controller and both. When both are gone, the first one back is the first player. Test: `tools/test_pad_host_provider.py`. Upstream candidate: yes.

## A picture without transparency that took the place of another

`libs/video/rsx_d3d12_backend.c`, `vp_tex_chain_csum`. The renderer keeps a texture until its bytes change, and it compares samples of them. A sample was the first 4 bytes of a block. In DXT2 to DXT5 those
hold the transparency, which is the same in every picture that has none. So when a title loaded one such picture where another had been, with the same size and format, the old one stayed on screen. A sample is
now 16 bytes, the whole block.

Seen in NCAA 14, in the original game and in Revamped: behind a new coach and behind the coach's contract, the page "What's New" that had been there before, a black background, or a chart without its panel. Going
through those pages again and again, 7 of 11 rounds went wrong with the old comparison, and none of 9 with the new one. With every texture read anew each time (`TEX_NOCACHE=1`) none of 3 went wrong, which showed
that the comparison was at fault.

`TEX_CSUM_WORD=1` is the old way. On four recorded frames the pictures are the same byte for byte, and so is the time per frame. Test: `tools/test_dynamic_texture_checksum.py`. Upstream candidate: yes.

## Closing the program cannot hang

`libs/system/cellSysutil.c/.h` (`ps3_host_end`, new), `sysPrxForUser.c`. The process ended with `exit()`. On Windows that can wait for ever: the title's threads still run while the handlers and destructors take
things apart, and then Windows stops those threads wherever they are, perhaps inside a driver or the heap, whose own clean-up waits for them. The window is gone, and the program stays in memory. Now the
handlers run and the files are written out, for two seconds at most, and then Windows ends the process without asking its parts. Saves are finished before any of this, as they were.

NCAA 14 stayed in memory after one of about thirty closings, in Revamped, after a match. Where it hung was not seen, so this is the cure for the whole kind and not for a known cause. Test: `test_host_end.c`,
where a hang of both kinds ends in time and `exit()` stays for ever. `PS3_QUIT_PLAIN=1` is the old way. Upstream candidate: yes.

## A program in a deep folder

`libs/system/cellGame.c`. Paths on the host were kept in buffers of 128 characters, which is what a guest's buffer holds. With the title's data 128 characters deep or more, the path was cut off,
`cellGameDataCheck` found nothing, and the title took every start for its first. NCAA 14 then showed its note about the light of the hard disk at each start, and made its data folder under the cut-off
name. Now a host path has 1,024 characters. Seen on January 2, 2027 with a test copy of the game in such a folder. Test: `test_game_paths.c`, which now builds on Windows too. Upstream candidate: yes.
