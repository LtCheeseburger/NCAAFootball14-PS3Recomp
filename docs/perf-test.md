# Performance test: send a log from your PC

The game has only been measured on one fast PC (Ryzen 9 9900X, RTX 4070). Logs from other
processors and graphics cards show what limits the frame rate there. Slow PCs, laptops, AMD and
Intel graphics and processors with 4 to 8 cores help the most.

## What to do

1. Set the game up as the [README](../README.md#play-it-no-build-tools-needed) says. The log is on by default.
2. Close other heavy programs. Plug a laptop in.
3. **Warm up first.** Start a Play Now game, play a few downs and quit. The first match on a new copy
   compiles its shaders and stops for seconds at a time. Later ones do not.
4. Start the game again. Choose Play Now, pick two teams and play at least one quarter. About
   10 minutes is ideal. A full game is better still.
5. Quit. Press **Performance logs** in the launcher, or open `run\perf`, and take the newest `perf-<date>-<time>.txt`.
6. Open a [performance log issue](https://github.com/LtCheeseburger/NCAAFootball14-PS3Recomp/issues/new?template=performance-log.yml)
   and drag the file into it. Say which teams and stadium, and anything you noticed.

If the game crashes or freezes, send the log anyway: it is written every 10 seconds, so it is
there. **Do not post the `.dmp` files from `run\reports`.** They hold game memory.

## What is in the log

It is plain text. Read it before you send it. Nothing is sent by the game itself.

| Line | Content |
|---|---|
| Top | Build, processor, cores, memory, graphics cards and driver, Windows version, screen size and refresh rate, power source, SSD or hard disk, a fixed list of our own settings |
| `frames` | Every 10 seconds, for menus, plays and cutscenes apart: frame rate, slowest 1%, how many frames were late, and the average time in each part. "play" is any 3D scene the game runs at 60 FPS, "cutscene" any scene it limits to 30 |
| `slow` | Each frame over 50 ms and where its time went. `disk_ms` is how long the game's threads waited for files in it. `shaders` counts pipelines that were not ready when a frame needed them, `shader_ms` the wait for them (before December 27: every pipeline built, and the time it took) |
| `clock` | Every 10 seconds, one value per second: the graphics card's core and memory clock in MHz, its time per frame, and how long the game waited for it. A card that saves power at light load runs its memory slowly, and frames then take several times longer |
| `system` | Cores in use, processor speed as Windows states it (often just the base speed), free memory, graphics memory, sound gaps, the game's file reads (how many, megabytes, time waited, slowest) and what the log itself cost |
| `threads` | Once a minute: the busiest threads of the game |
| `total` | Once a minute: everything since the start |
| `event` | A crash, a freeze or a lost graphics device, with the time |

It does not hold your user name, the computer's name, folder paths, serial numbers, save data or
anything you typed.

## What it costs

Nothing we can measure. The same recorded frames, drawn with the log off and on in turns
(Ryzen 9 9900X, RTX 4070, no frame limit):

| Recorded frame | Log off | Log on | Spread between equal runs |
|---|--:|--:|--:|
| Stadium, 801 draws | 7.20 ms | 7.15 ms | 0.13 ms |
| Early stadium frame | 4.56 ms | 4.54 ms | 0.04 ms |

The log's work on the graphics thread is about half a microsecond of a 16,667 microsecond frame.
Its own thread uses about 0.1 s of processor time at the start and next to none after that. Each
log states its own cost.

The graphics thread adds a few numbers to a fixed block of memory once per frame. It takes no
lock, allocates nothing and never touches a file. A thread at the lowest priority writes the text
every 10 seconds. Two GPU timestamps in one batch of 16 measure the graphics card.

`NCAA_PERF_LOG=0` turns all of it off. `NCAA_PERF_DIR` moves the folder.

## Reading logs

```powershell
python -I tools\perf_report.py run\perf
```

It prints a few lines per log, with a hint at what limits each scene: the graphics card, the
graphics thread, or the game's own threads. `--detail` adds the worst frames and the busiest
threads. The code is `game/perf_log.cpp`; the numbers come from patch 0069.
