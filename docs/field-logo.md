# The logo on the field that was noise

**What it looked like:** in a match of the original game on January 1, 2027 (Auburn at Alabama), the conference logo at both 25-yard lines was colored noise, for the whole match. In the next match at the
same stadium (LSU at Alabama) it was right. So it came and went by chance.

**The cause:** while a match loads, the game paints its field once. It draws the logos into a picture of 1024 x 2048 in one batch of 28 draws, reads that picture back and compresses it on the SPUs. On a PS3
the label behind a draw is written when the draw is finished. Then the game knows that it no longer needs the logo and loads something else into the same memory. Our renderer wrote the label as soon as it read
the command, but it read the logo's bytes only when the whole batch was drawn. What came in between was painted on the field as a logo. The vertices of a draw were always copied at the
draw; textures were not.

**The change:** `external/ps3recomp/libs/video/rsx_d3d12_texearly.h`. The bytes of a texture that is new, or that changed a moment ago, are copied when its draw is recorded. One that has stayed as it is for four
batches is only compared, as before. This is done for pictures only (block-compressed or swizzled): into the plain ones the game writes text and numbers during a frame, and those must be read late.

| Switch | What |
|---|---|
| `RSX_TEX_EARLY=0` | The old way |
| `RSX_TEX_EARLY_LOG=1` | Says when a copy was needed, and how many were made |
| `RSX_TEX_EARLY_TEST=<ms>` | Waits that long before the field is painted, which makes the fault happen at every match |

**Checked in the running game:** with `RSX_TEX_EARLY_TEST=300` and the old way, the same noise is in the same two places. With the change and the same wait, both logos are right, and the log says
`the title has replaced texture 0xCCA19800 (128x128, format 87) since its draw`. In seven recorded frames from four recordings, the picture is the same byte for byte with and without the change.

**The cost:** in a match about one texture per batch is copied, 20 to 30 KB. While a match loads it is 40 MB for 600 batches.

Mods that change the field art go the same way, so they could have hit this too.
