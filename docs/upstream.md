# Candidate upstream ps3recomp fixes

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
