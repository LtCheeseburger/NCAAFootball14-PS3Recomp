# Benchmark, 2026-12-28

The build of December 27 (main 0468de6) against the one of December 28, on the same PC: at full power, and with the processor, the main memory and the
graphics memory cut down.

**PC:** Ryzen 9 9900X (12 cores, 24 threads), 32 GB, RTX 4070 12 GB, Windows 11, 165 Hz display.
**Match:** the same exhibition, played by the computer, measured from the start of the show before the kick-off, 40 to 70 s. One match for each line,
so differences of a few FPS in the slowest 1% mean nothing.
**4K** is 2160p with SMAA, 4x shadows, contact shadows, light beams, 3D grass and HDR. 720p is the original picture.

## Full power

| | Plays: FPS, slowest 1% | Cutscenes: FPS, slowest 1%, longest stop | Cores busy | Memory | Graphics memory | Card busy |
|---|--:|--:|--:|--:|--:|--:|
| Dec 27, 720p | 60.0, 53.9 | 29.9, 19.0, 94 ms | 4.5 | 2.7 GB | 0.85 GB | 21% |
| Dec 28, 720p | 60.0, 53.1 | 30.0, 26.7, 45 ms | 2.2 | 2.6 GB | 0.96 GB | 21% |
| Dec 27, 4K | 60.0, 52.8 | 29.9, 18.5, 106 ms | 4.6 | 2.6 GB | 1.7 GB | 34% |
| Dec 28, 4K | 59.9, 44.8 | 30.0, 26.4, 45 ms | 2.3 | 2.7 GB | 1.8 GB | 34% |

The 44.8 is one frame of 61 ms. Two other 4K matches of the new build that day had 51.4 and 51.7.

## With pictures in between ([what that is](../in-between-pictures.md))

| | Shown a second: plays, cutscenes | Plays, slowest 1% | Cutscenes, slowest 1% | Cores busy | Graphics memory | Card busy, power |
|---|--:|--:|--:|--:|--:|--:|
| 720p, `display` | 165, 164 | 54.5 | 27.2 | 2.1 | 1.1 GB | 29%, 42 W |
| 720p, `max` | 881, 866 | 50.6 | 24.4 | 2.7 | 1.1 GB | 74%, 122 W |
| 4K, `display` | 120, 102 | 53.3 | 25.2 | 2.3 | 2.6 GB | 75%, 166 W |
| 4K, `max` | 120, 98 | 54.7 | 26.0 | 2.2 | 2.6 GB | 67%, 153 W |

One of four 720p matches with `display` had 40.9 in plays: the game waited 2.9 ms in every frame for the card. The PC was in use during it. A window in
front of the game and a fourth buffer in the swap chain were tried afterwards and changed nothing (52.3 and 53.7), so the cause is not known.

## Cut down

A processor limit is an affinity mask from the start of the game. The memory limit is a hard maximum for its working set. Graphics memory is taken by a
second program that keeps it in use.

| Limit, 720p | Build | Plays, FPS | Cutscenes, FPS | Longest stop | Sound, lowest speed | Cores busy |
|---|---|--:|--:|--:|--:|--:|
| 4 threads, one on each of 4 cores | Dec 27 | 28 | 17 | 2.6 s | 83% | 3.9 of 4 |
| | Dec 28 | 60 | 30 | 0.05 s | 100% | 2.0 of 4 |
| 2 cores, 4 threads | Dec 27 | 27 | 25 | 2.7 s | 91% | 3.9 of 4 |
| | Dec 28 | 56 | 30 | 0.1 s | 100% | 2.7 of 4 |
| 1 GB of memory | Dec 27 | 60 | 30 | 0.09 s | 100% | 4.5 |
| | Dec 28 | 60 | 30 | 0.05 s | 100% | 2.2 |
| 4 threads, 1.5 GB of memory, 0.3 to 0.5 GB on the card | Dec 27 | 28 | 19 | 2.8 s | 63% | 3.9 of 4 |
| | Dec 28 | 60 | 30 | 0.05 s | 100% | 2.2 of 4 |

With everything limited the new build's slowest 1% in plays was 34.7 FPS.

With the 4K options the graphics memory could not be cut: Windows left the game its 1.7 to 1.8 GB and took the memory from the second program instead,
also when that one held 10.5 GB. So nothing is known about 4K on a card with less than 2 GB, or less than 3 GB with pictures in between.

## What this does not say

- A core of this PC is much faster than one of 2013. [Four slowed cores](../cpu-threads.md#four-slow-cores-2026-12-28) are closer to an old PC: about 50 FPS in plays.
- Memory over the limit stays in the PC's fast memory ("standby"), so bringing it back costs little. A PC that really has no more would read it from disk.
- The graphics chip runs at full speed. Only its memory was taken.
- A complete game has not been measured with this build.
