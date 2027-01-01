# Renderer handoff, 2026-12-15

> The status and the known issues below are from December 15, patch 0054. Still current: the checks after a change, the captures and the
> limits of the RPCS3 comparison. What is open now is in the [roadmap](roadmap.md).

The canonical series is `patches/ps3recomp/0001`-`0054` on the pinned ps3recomp commit `de4f0903`.
All 54 patches apply to a clean export, and the result matches the tree that built the tested
executable. Performance is in [performance-baseline.md](performance-baseline.md).

## Status

| Defect | Cause | Fix | Evidence |
|---|---|---|---|
| Corrupt field texture | A guest readback took a stale 1280x720 menu target whose higher base address also covered the rectangle. The game then compressed the menu into the field's second mip. | 0048: same pitch, written last | `check_field_mips.py` passes on 11 gameplay captures (6 Bryant-Denny, 5 Jordan-Hare) with `RSX_BC1_RECOVER` off. Worst slice error 3.4-22.3 |
| Pink jersey shoulders | TXD ignored its gradient operands, so packed relief was read from the wrong mip | 0047: `SampleGrad` | Same frame, native vs RPCS3 replay: within 1/255 per region. Pink pixels 21.67% before, 0% after |
| Torn sleeves and bands, white shoes | ARL to A1 overwrote A0 | 0049 | `test_vp_decompiler.c`: 5/5 (old code 3/5). Shoe colours match the RPCS3 replay |
| Lavender score-bar divider | New 32x32 texture matched a stale jersey target at its address | 0050: pitch must match | 186 sampled targets in 11 captures agree in pitch; only this one differed |

What each kind of evidence shows:

- **Guest memory:** the field mips were read from guest RAM and from captures. They are correct natively.
- **Native GPU output:** RenderDoc captures of the D3D12 backend, from live games.
- **RPCS3 replay:** RPCS3 renders *our* command stream (`capture.rrc`). It checks our GPU work,
  not the memory our CPU and SPU code produced before the frame.
- **Independent RPCS3 gameplay:** not available. Nothing here claims a match with a game played in RPCS3.

Uniforms: Alabama was compared numerically with the replay. Auburn, LSU, Ole Miss and Tennessee were
checked by eye in live gameplay.

### Native against RPCS3 replay, five gameplay frames

Mean absolute RGB difference out of 255, final build:

| Frame | Difference | Note |
|---|---:|---|
| 100 | 2.57 | |
| 101 | 1.67 | |
| 102 | 21.29 | Replay lacks a shadow-mask clear from the previous frame (below) |
| 103 | 9.10 | Replay lacks crowd atlas history |
| 104 | 4.02 | Replay lacks crowd atlas and jumbotron contents |

Images, captures' CSVs and profiles are kept locally in `build/evidence-2026-12-15/` (ignored by git:
they show game assets).

## Known issues

- Crowd cards and the 1x1 exposure target (8/255 apart) differ from the replay. The replay does not
  hold the crowd atlas's earlier contents, so this is unresolved, not proven correct.
- Helmet reflections differ slightly.
- The coin toss's left panel was sometimes a solid team colour (seen with LSU and Tennessee). With
  Auburn it showed a coin, then "NO WIND". Whether the empty state is a defect is unverified.
- The vertex program decompiler runs a vector and a scalar operation of one instruction in sequence.
  If the second reads what the first wrote, the result is wrong. No program captured so far does.
- `backbuffer.bmp` from one capture (frame 104) was black although the frame was not. Use RenderDoc's output.
- Menu navigation depends on timing, and the opponent is random. Image subtraction between runs is invalid.

## RPCS3 replay limits

- The capture's fixed display buffer may not be the one the frame rendered. `rrc.py` now selects the
  right one; before, replays came out black.
- The writer records a target's memory only if it was not rendered earlier in the frame, so contents
  from previous frames are missing: the 640x640 surface with the [players' shadows](camera-and-light.md#the-shadow-maps), cleared at the end of the last frame
  (bright, inverted shadows in frame 102), the 2048x256 crowd atlas and the jumbotron.

## Checks to rerun after a renderer change

1. `python -I tools/run_tests.py`
2. In a VS prompt: `tools/rpcs3ref/test_rt_lookup.py`, and `test_vp_decompiler.c` and
   `test_fp_decompiler.c` under `external/ps3recomp/libs/video/tests`
3. `tools/rpcs3ref/check_field_mips.py` on captures from a stadium, with `RSX_BC1_RECOVER` unset
4. `tools/rpcs3ref/check_blits.py` (see below)
5. `tools/frame_stats.py` against the baseline

## Captures on demand

`RSX_CAP_FILE=<path>` captures the next frame when that file appears, so a scene can be chosen by eye.
`FRAME_LOG=<csv>` logs every presented frame. `PAD_FILE=<path>` takes `mask count` lines
(`0x4000 8` is Cross).

## Reproduce the capture route

Use the Windows v1.02 lift, tools/build_game.bat, and the game route in
tools/rpcs3ref/scenes.json. For a baseline, build through 0045. Patch 0046
can also be disabled at runtime with RT_BLIT=0 for a transfer-only comparison.
Use a separate NCAA_BUILD per binary. Preserve run/dev_hdd0 between attempts.
These tests rebuilt the runtime and linked it to the existing fresh v1.02
guest, launcher and SDL objects. The generated objects were reused.

The initial menu is timing sensitive. Fixed presses reached credits on one
attempt and two attempts stopped advancing before gameplay. Set PAD_FILE to
a writable local text file before launch to drive the menu manually. Keep the
timed START presses through flip 3000 and the four relative Cross events
from scenes.json. If prompted, accept the favorite team. From Play Now press
Cross, Right, Cross to enter Exhibition. Advance team selection, controller
settings and Start Game with Cross at each screen. Write one mask and hold
count at a time, for example 0x4000 6 for Cross or 0x20 6 for Right.
Wait for admission and check the screen before the next press.

With PAD_CLOCK and RSX_CAP_KEY_CLOCK both set to flips, the first displayed
frame with at least 1200 draws starts the relative schedule. F12 writes
15 captures at +750 through +7700. The last three can show play selection.
Check the actual screens. A capture count alone cannot certify a scene.

## Surface transfer

The capture and native dispatcher agreed. Two local DMA endpoints use
FEED0000, NV3089 format 3, NV3062 format 10, operation 3 and unity scaling.
The first trial46b stadium source was 0E560000 and destination 03154000.
The second transfer advanced both by 4096 bytes at pitch 5120. The menu
instead issued genuine self-copies. Logging only early calls caused the
misleading destination-address diagnosis.

RSX_LIVE_DRAW=1 enables the callback but does not establish GPU ownership.
It returned zero for both stadium transfers. The old experimental guard
excluded the backend that owned the surfaces. The native backend is D3D12.
Only the RPCS3 reference used Vulkan.

0046 queues the clipped rectangles at their draw boundaries. After target
allocation the D3D12 command list transitions both resources, copies the
rectangle, restores tracked states and updates destination freshness.
The supported path is local, unscaled RGBA8 with tight surface pitch.
It skips same-slot copies, mismatched pitch and missing surfaces. It does
not implement an overlapping in-place move or arbitrary format conversion.
RT_BLIT_DBG=1 enables bounded diagnostics. The old experimental patch is
superseded and must never be stacked with the canonical patch.

## Evidence and regression checks

Local evidence lives under build/scoreboard/base45d and trial46b. The latter
used manual menu recovery, then all four scheduled presses. All 15 frames
passed the following test. The first 1024 columns matched the source and the
last 256 matched the untouched destination. The second copy produced exact
equality across the surface. The first downstream pixel shader with that
destination bound saw the same bytes. Between 802969 and 3393120 bytes
changed per frame.

Run tools/rpcs3ref/test_rt_lookup.py in a VS developer prompt. For each
native RenderDoc frame set RDREF_RDC to the .rdc and RDREF_OUT to a numbered
directory such as validation/100. Run qrenderdoc.exe --python
tools/rpcs3ref/verify_blits.py. RDREF_SUMMARY_ONLY=1 skips raw files.
Run python tools/rpcs3ref/check_blits.py validation to check the reports.
The validator expects exactly one changed two-copy pair with a subsequent
reader per native frame. Other copies, including presentation, are listed.

On trial46b frame 101 the two D3D12 events were 33883 and 33888. Event
33904 sampled the destination in pass 27. The RPCS3 accuracy replay used
events 7803 and 7808 and reader 7851. After accounting for BGRA order,
mean absolute RGB error against that reader was 21.31 before the copy,
13.94 after the first region and 12.26 after both. This comparison uses
one frame's intermediate surfaces. The final presented pass differed by
8.54/255. The Vulkan replay returned the completed image even at the first
copy event, so it did not independently verify the intermediate boundary.

The separate build/rpcs3ref/rpcs3_accuracy configuration has Read Color
Buffers enabled. The original rpcs3_1x remains disabled. In pass 3 the
fraction of atlas pixels with a channel above 8 was 24.91% native and
12.79% reference. The capture had no memory blocks covering the two
2048x256 atlas bases 04D10000 and 03FA0000. The writer marks a target
rendered on its first draw, then suppresses later memory snapshots of that
range. This loses prior contents for partial updates. Treat the crowd and
the 1x1 exposure difference (8/255) as unresolved. The two routes drew
different opponents, so direct image subtraction between runs is invalid.

## Baseline gameplay

The base45d anchor fired at flip 6409 with 2801 draws. The trial46b anchor
fired at flip 9029 with 2821 draws. Both used all four scheduled relative
Cross events. The baseline also used manual Cross presses after +5600.
It reached kickoff, a delay penalty, a huddle and a live offensive snap
at 4:55 against Mississippi State. See base45d/snap.png. The experimental
opponent was LSU. Its last frames showed play selection, so the controller
schedule does not yet guarantee a live snap on every run.

The builds emitted many clang warnings, mostly unsafe-buffer diagnostics in
legacy code, signed HRESULT format warnings and conditional initialization
warnings in SPU helpers. The filtered warnings did not identify a new
uninitialized value or overflow in the three changed renderer/input units.
This review does not establish that all existing warnings are benign.
