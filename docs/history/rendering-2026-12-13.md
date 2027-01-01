# Exhibition rendering checks, December 13, 2026

All measurements below used the same inputs through `tools/run_game.bat`.

| Input | Path |
|---|---|
| Official v1.02 guest | `E:\Recomp Source\NCAAFB14\inputs\EBOOT.ELF` |
| CFBR disc | `F:\Games\Emulators\RPCS3-14600\dev_hdd0\disc\BLUS31159-[NCAA Football 14]` |
| CFBR update | `F:\Games\Emulators\RPCS3-14600\dev_hdd0\game\BLUS31159` |
| Local mirror | `E:\Recomp Source\NCAAFB14\run\dev_hdd0\game\BLUS31159` |
| Native runner | `E:\Recomp Source\NCAAFB14_fresh\build\game\ncaa14.exe` |

Guest SHA-256 was `7E91BA62D99F61E5DA2AA05C3CD8879AD85CEAF5D464E3C42CF082FC238CA2EC`.
All 2,405 source paths matched the mirror by file identity or byte comparison.
The five extra paths were mcache.edat and four decoded files.
The builds used the game route in `tools/rpcs3ref/scenes.json`, flip timing and SDL disabled.
Local evidence paths below are relative to `build`. Captures stay local.

| Runner SHA-256 prefix | Toolkit | Evidence |
|---|---|---|
| B754FE1ED87D84FA | Rejected float-clear experiment | ab37x/on and ab37x/off |
| 5C9A6806AA657959 | 0036 | scoreboard/2026-12-13_1312 |
| 89C4F4BFEE8F7779 | 0037 triangle fix | scoreboard/2026-12-13_1331 |
| 3A6D7B16BD899340 | 0039 | scoreboard/2026-12-13_1359 |
| 2C631AF046CA3483 | 0040 | ab37x/normals |

## Float clears

The default run produced 35 screenshots against Mississippi State. The control
with RSX_FLOAT_CLEAR=1 produced 34 against Tennessee. Both showed stadium
haze and patchy skin. Different opponents and camera timing preclude a paired
pixel score. The default run logged zero skipped clears. Use
`python tools/rpcs3ref/rrc_draws.py capture.rrc --clears` to distinguish the
stored colour from a write. At flips 20300 and 21200 the FP16 masks were
0x03 on the first route, 0x01 and 0x03 on the second. Neither mask writes
colour. The experiment was reverted and its number reused.

## Kickoff geometry

In the 1312 run, frame_111/ours_frame22473.rdc, pass 15, events 43228 and
53015 split a triangle list at 59,152 and 50,720 indices. Only those two
indexed draws had counts indivisible by three. At (640,415) the latter
overwrote the field with primitives 1212, 1238 and 1270. Reassembling
the captured post-VS stream reproduced exactly those hits. Prepending the
one trailing index from event 43228 put all 16,907 triangles outside the
view. Patch 0037 fetches the trailing indices again after a capacity flush
only for a contiguous indexed triangle run in the same BEGIN epoch.
The 1331 run logged two-index carries. Its kickoff samples landed during
play selection, so they do not reproduce the identical camera.

## Shadow sampling

The 1312 S5 selection was frame_108 (845 recorded operations). RPCS3 1x
needed a longer replay window. The retry used triggers at 40 and 65 seconds
and selected frame 145. The 640x640 colour pass error was 0.00 and 320x180
was 25.48. The first 12 draws of scene pass 10 were compared separately.
Draw zero (15600 vs 1416) differed by 46.8 on touched pixels. Both had
4,326 indices, 829 vertices inside, FP16 colour, mask F and blending off.
The guest bound 0x01FE0000, format 0xB3, 1024x1024 with comparison 6.
RPCS3 used a depth view. D3D12 retained a 2048x256 colour image.

At (755,155), event 16990 (scene draw 136, RPCS3 3285) wrote face colour
before tone mapping. It sampled a stale 128x32 BC1 image four times in
place of the same depth map. Patch 0039 binds the matching GPU depth
surface through its normalized SRV and uses the shared comparison helper.
This covers the observed render-target path, not arbitrary CPU uploads of
floating-point depth textures.

The 1312 S3 and S4 scores of 13.20 and 19.08 ended at partial scene passes.
S3 had 2,902 RenderDoc draws and only 1,180 in replay. Patch 0038 ties
capture start and end to Present. Check the replay's last pass before
calling any last-aligned-pass error a backbuffer score.

## Packed normals and tangents

At scene draw 136, both vertex formats 0x1778 and 0x177C held 0x1016.
Each attribute stores three signed components in one 32-bit word. After
decoding them, the scalar expansion path reset Y and Z to zero. Adjacent
face pixels had almost opposite normals, around ±(0.798, -0.043, -0.600).
The bands were visible in the FP16 scene before tone mapping.

0040 preserves all three components. A standalone test passed 2,048 packed
vectors. On 3,550 captured vectors from the same face, mean length rose from
0.423434 to 1.000012. The number outside 1 ± 0.005 fell from 3,459 to zero.
The Auburn–Alabama coin toss showed smoother skin and jersey shading.
The flyover still showed intense glare and a large dark patch across the turf.
The test stopped at the coin toss. The screenshot helper oversampled this run,
so it should not be used for performance comparisons.

## Scoreboard and remaining checks

| Scene | 0037 | 0039 |
|---|---|---|
| S1 main menu | 0.04 pass | — |
| S2 team select | 0.23 pass | — |
| S3 pre-snap route | window closed before capture | 14.44 fail |
| S4 flyover | 13.87 fail | — |
| S5 coin toss route | 49.48 partial comparison | 14.50 fail |
| S6 drill | 3.67 fail, baseline 3.13 | — |

These are last-aligned-pass errors on a 0–255 scale. Route names denote
scheduled samples. Camera timing varied, and some samples landed in play
selection. The 0037 S5 comparison only aligned pass zero. With 0038 applied,
the 0039 S3 replay reached 30 of 31 passes and S5 reached 28 of 29. The
0039 check limited draw extraction to the first 12 draws of the worst pass.
Rescore all six scenes on 0040 before making a numerical improvement claim.

The refreshed exhibition runs exercised 0032–0036 together. The pool reached
160 entries, stale-alias logging reported retained targets, and no polygon
offset diagnostic fired. The 0036 face shader included the dynamic alpha
test. These checks do not isolate the visual effects of LRU, alias rejection,
pool size or alpha testing. Keep those independent comparisons open.

All 40 patches applied in order to a clean de4f0903 checkout. All 1,040 files
matched the two local toolkit trees after CRLF normalization.

## Stadium investigation checkpoint

The new 0040 runs used the guest and CFBR paths above with the saved runner
`E:\Recomp Source\NCAAFB14_fresh\build\exe0040\ncaa14.exe`, SHA-256
`2C631AF046CA348396A7180935412D58265850A41A0F4C469B4B5ABA6A388343`.
Both used the exhibition script with the additional Cross at flip 10200.
Local folders are `ab37x/stadium40` (Auburn) and `ab37x/stadium40early`
(Mississippi State). Screenshot 64 of the latter shows the dark field and
glare. Flip 18150, frame_114, shows kickoff play selection over the stadium.

Native frame 18231 and private RPCS3 replay frame 64 both reached the
kickoff overlay. Final RGB MAD was 28.69/255. The replay has largely
empty stands (2,200 Vulkan draws versus 2,927 D3D12 draws). Treat this as
a diagnostic comparison only. The 1280×720 FP16 scene already differs
before tone mapping, with RGB means (0.117, 0.094, 0.075) versus
(0.078, 0.071, 0.055). Check crowd inputs and history before attributing
that difference to exposure. Local comparison is in frame_114/last.jpg.

The fresh clone already contained two changes beyond 0040. They are now
recorded separately as 0041 (assemble mip levels rendered into separate
surfaces) and 0042 (capture prior GPU textures for RRC replay). The runner
at the original build/game path has SHA-256
`1FF6F3B38B44C67A8C1526A6352C576C5F4E2D6CD1123C411F260EA97D0C0A2A`.
The incremental VS build reported no work. A clean de4f0903 replay of all
42 patches matched 1,040 files in each tree after newline normalization.
The initial verification covered source consistency. Runtime checks follow below.

### Reanalysis of 0039 S3

These measurements use existing captures under `scoreboard/2026-12-13_1359`,
native frame 24906 and RPCS3 frame 71. The new `RDREF_RAW=1` extraction
records colour and depth at the last draw of each attachment run.
`RDREF_SAVETEX=all` in inspect_draw.py exports the bound mip levels.

* The 390-draw 1024×1024 shadow pass used D24S8 on D3D12 and D32 on
  Vulkan. The background differed (1.0 versus 0.96875). Only 91 pixels
  differed by more than 0.1. Sampling and border behaviour remain open.
* The 320×180 FP16 pass cleared depth only (mask 0x01). The 42,552 pixels
  with clear depth on both sides had mean absolute RGB error 0.15014 in
  linear buffer units. RPCS3 had zero colour there. The other 15,048
  pixels had error 0.01930. The private reference has Read Color Buffers
  disabled. Capturing previous textures alone may leave this attachment
  history unresolved.
* Turf draws 16984 and 1178 used matching index counts and viewport.
  D3D12 exposed one mip for the guest's five-level 512×512 texture.
  Vulkan exposed five. Base-level mean alpha was 158.4 versus 141.5 on
  a 0–255 scale. The 1×1 output differed too (RGBA bytes 02 7f 00 00
  versus 03 00 00 00 after channel ordering). These measurements do
  not establish the source of the glare.

## Alpha 1 runtime checks

All new runs used the same official guest and CFBR folders listed above.
The native path was the fresh clone's build/game/ncaa14.exe. Local evidence
is under build/ab37x. No game files or captures ship with this release.

* stages42 used the 0042 hash above and the exhibition script with the
  additional Cross at 10200. In frame_101, the 512×512 texture exposed
  five levels. The recorder read all five from GPU surfaces and preserved
  the 1×1 feedback input (guest bytes 00 02 7f 00). The native output RGB
  was 02 7f 00 and replay RGB was 03 00 00. The replay still lacked much
  of the crowd. Capturing these inputs did not resolve the discrepancy.
* clip43 and native43 used SHA-256
  `F7619885DB8459C5E4039B3FE3489A76BA77CE95415D5C7877E238859B1191FC`
  and an extra Cross at 12500. Patch 0043 tracks SET_ZMIN_MAX_CONTROL,
  including the reset value 1, in the D3D12 pipeline key. RenderDoc
  confirmed depth clipping on draw 24179 of native frame 13317.
  Set RSX_DEPTH_CLIP=0 to compare the old behaviour.
* In the LSU flyover, RPCS3 frame 59 stopped after seven passes. Frame 51
  reached the same lower-third graphic as native. Native pass 28 versus
  reference pass 27 gave final RGB MAD 23.78/255. Both images have glare
  and a broad shadow. The reference crowd is incomplete. The scoreboard
  now retries earlier captures when the last target is HDR and requires
  both terminal passes to align. Confirm the final scene visually too.
* Native43 ran without RenderDoc. The median was 20.85 presented FPS over
  50 one-second title samples between the 13050 and 14300 captures,
  excluding five seconds after the first capture and two before the next.
  The camera moved through multiple scenes. A nearby 54.1-second interval
  recorded 2,283 render batches, 1,154 mid-frame flushes and 0.90 seconds
  of combined start and next-frame waits. This does not isolate a bottleneck.
* Separate mip-off and history-off controls were stopped or deferred for
  publication. No isolated visual improvement or speedup is claimed.

All 43 patches applied to de4f0903 in order. Both working trees matched
all 1,040 files after CRLF normalization. A full six-scene rerun is pending.
