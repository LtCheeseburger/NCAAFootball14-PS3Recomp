# The pauses while a stadium loads (N5)

Found and changed on 2026-12-27. The change is in `game/game_host.cpp` (`read_ahead`). `NCAA_DLL_AHEAD=0` turns it off; keep that
switch for one release. **Open:** ten boots and a full game with it.

This is not the stadium freeze (N3). The freeze never ended; these pauses do. See [stadium-freeze.md](stadium-freeze.md).

## The cause

Windows reads a program file in pieces of a few pages, each when its code first runs. `game.dll` is 406 MB. The first stadium of
a day runs hundreds of pieces for the first time, one after another, and from a hard disk each takes about 4 ms.

| The longest pause, without the change | |
|---|--:|
| Length | 2.6 to 3.1 s |
| Pieces of `game.dll` read from the disk in it | 746 to 776 |
| Time the game waited for its own files in it | 0.1 to 0.3 s |

A second start right after the first has no such pause: `game.dll` is still in memory. That is why some logs had pauses of seconds and
others none.

## What it was not

- **Hundreds of small reads.** The game does ask for its files in small pieces, but the pauses hold almost none of that time. Reading
  ahead in blocks did not help either: the 2,217 reads of one stadium load took 3.7 and 3.8 s as they are, 4.3 s in blocks of 256 KB
  and 6.0 s in blocks of 1 MB.
- **Threads that keep a core busy while they wait.** The pauses went away without touching them. They still cost processor time, and
  whether they slow the load on a PC with four or six cores was not measured.

## The change

A thread asks Windows for the whole of `game.dll`, 4 MB at a time, as soon as the window is up. It takes 8 to 10 s from the hard disk and
stays far ahead of the stadium. With less than about 2.5 GB of memory free it does nothing.

## Measured

Ryzen 9 9900X, game and `game.dll` on an external hard disk. Every run had a newly made copy of `game.dll`, so each was a true first start,
up to 8 s after the stadium appeared.

| | Without: 5 runs | With: 3 runs |
|---|--:|--:|
| Stops over 0.5 s | 3 to 5 | none |
| Those stops together | 4.4 to 6.3 s | - |
| Longest stop | 2.6 to 3.1 s | 0.39 to 0.45 s |
| Stadium, after the first frame | 110 to 116 s | 103 to 105 s |

Four of the five without the change are from the same evening's earlier builds. An earlier form of the change (pieces of 16 MB, started
with the library) had one stop of 0.7 s in four runs.

### When to start it

Three first starts each, in turns.

| Start of the read | Window up | Game's first picture | Longest stop in the 17 s after it |
|---|--:|--:|--:|
| Not at all | 2.8 to 4.9 s | 9.2 to 10.6 s | 0.3 to 0.7 s |
| With the library | 9.3 to 10.8 s | 9.8 to 11.6 s | 0.04 to 0.07 s |
| **With the window** | 2.7 to 3.0 s | 10.5 to 10.8 s | 0.03 to 0.06 s |
| With the first picture | 2.8 to 2.9 s | 9.2 to 10.0 s | 2.3 to 4.9 s |

So the change costs about a second before the first picture of a first start, and the opening is smoother for it.

## Measuring this again

Anything else that uses the same disk spoils the numbers. One set had to be thrown away because another program was copying disc files.
Opening `game.dll` without Windows' cache does not push it out of memory; a new copy written with `xcopy /J` does start cold.
