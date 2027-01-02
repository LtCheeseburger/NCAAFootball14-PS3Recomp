# The game's own memory

The game manages its memory itself, in pools of a fixed size that were planned for the PS3. This page is about what happens when a pool is full.

## The start that loaded for ever

**What it looked like:** on January 1, 2027, 3 of about 44 starts with the full Revamped mod stood on LOADING for ever after the intro. The picture moved on at 60 FPS, so
no freeze report was written. Two of the three were looked at from outside while they stood there, and both showed the same.

**The cause:** it is in the game, and not in the mod. After the intro, two threads load files into the same pool: the main loop and a loading thread. Each takes a block
for a file and gives it back once the file is unpacked. The largest one is a file of 10,488,924 bytes in `qkl_boot.ast`, the same in EA's original and in Revamped. If the
loading thread still has its block at that moment, there is no room for it. All three hangs came while other programs kept the processor busy. Whether it also happens on an idle PC is not known.

EA's answer to a full pool (`0x0041F1A8`) is to stop: it writes the number `BADA110C` to address 0, which ends a PS3 game. Here a write to the first 64 KB does nothing, so
the game went on with address 0 as "its" block. It cleared 10 MB from there on, and with them its own program, which begins at `0x10000`. After that a function that
measures a text never found the end of it.

**The change:** `game/memory.cpp`. The game reaches the two functions that hand out memory (`0x00434414` and `0x0043448C`) through a table, and the table now names ours. We ask
the game's own function, and if it has no room, we wait a millisecond and ask again, for up to 30 seconds. The loading thread needs a fraction of a second.

| Then | What happens |
|---|---|
| There is room after a while | The game goes on. The log says `[memory] no room for 10488940 bytes, thread 19: there after 406 ms` |
| There is none after 30 seconds | The game ends with a message that names the mods, and a report `run\reports\no-memory-*.txt`. Going on would destroy the program |
| The caller said that it can do without | No waiting, as before |
| A request that does not come through the table fails | Those calls are inside `game.dll`, so they cannot wait. The log names the pool and the purpose. From 60 KB on the game ends with the report; below that it goes on, as before |

| Switch | What |
|---|---|
| `NCAA_MEMORY_WAIT=<ms>` | How long to wait at most. 0: as EA made it, with the hang |
| `NCAA_MEMORY_LOG=1` | Every request of 1 MB and more: size, address, thread, time |
| `NCAA_MEMORY_TEST=<ms>` | Fills the pool before the first request of 10 MB, and empties it that much later. This makes the fault happen at every start |

**Checked in the running game:** with `NCAA_MEMORY_TEST=400;NCAA_MEMORY_WAIT=0` the start hangs, with the same lines in the log as the real ones. With the wait it gets to the main
menu, with Revamped and as the original game. With the pool kept full it ends with the message.
38 starts in a row, 24 with Revamped and 14 of the original game, each beside 14 busy processes and the test suite, all reached the menu. In one of them, with Revamped, the real race came up by itself: no room for the 10 MB, and
there after 16 ms.
`tools/test_memory.py` checks the same on a made-up pool.

## The spikes on hands

In one match in December, hands were stretched into spikes, because one block of 7,480 bytes "could not be reserved while the game started". That is the same moment and may be
the same cause, but the match is gone, so this is a guess. If it happens again, the log now has a line that begins with `[memory] no room`.

## How much is left: the budget for mods

Measured on January 1, 2027 over whole games between two computers: one of the original game, two of Revamped V21 (each column has the fuller of the two). "Free" is the largest single piece that was still
free at the worst moment since the start. A file needs one piece, so that is how much larger a file may get, if everything else stays as it is.

| Block | What is in it | Size | Original, most used | Free | Revamped, most used | Free |
|---|---|--:|--:|--:|--:|--:|
| `10430B30` | Graphics card: textures and models | 233.0 MB | 205.7 MB | 27,738 KB | 220.5 MB | 12,522 KB |
| `10430BB0` | Graphics card: heads | 7.0 MB | 4.9 MB | 1,836 KB | 2.4 MB | 4,569 KB |
| `11000000` | Main memory, files while they are unpacked | 18.4 MB | 18.1 MB | 100 KB | 18.2 MB | 29 KB |
| `14800000` | Stadium, crowd, sideline | 23.1 MB | 21.6 MB | 1,389 KB | 22.1 MB | 724 KB |
| `15F20000` | Animations | 39.1 MB | 38.2 MB | 897 KB | 38.2 MB | 897 KB |
| `18700000` | Gameplay, AI, files | 18.0 MB | 16.8 MB | 1,128 KB | 16.7 MB | 1,228 KB |
| `12260000` | Animation state, catching | 14.6 MB | 12.9 MB | 1,481 KB | 13.2 MB | 1,065 KB |
| `130F0000` | Sounds | 13.1 MB | 11.4 MB | 1,685 KB | 11.5 MB | 1,558 KB |
| `13E00000` | Database, playbooks | 10.0 MB | 7.8 MB | 2,234 KB | 7.8 MB | 2,215 KB |
| `1A300000` | Menus in a game | 9.0 MB | 7.8 MB | 1,162 KB | 7.8 MB | 1,161 KB |
| `19900000` | Stadium and preloaded menus | 5.7 MB | 5.4 MB | 310 KB | 5.7 MB | 17 KB |
| `1AC00000` | Sound, work space | 7.0 MB | 3.6 MB | 3,456 KB | 3.6 MB | 3,456 KB |
| `10220000` | Small things of everyone | 2.1 MB | 0.0 MB | 2,112 KB | 0.7 MB | 1,437 KB |
| `10520000` | The scene around a game | 2.6 MB | 2.2 MB | 390 KB | 2.6 MB | 17 KB |

What a mod on top of Revamped can count on:

- **Textures and models:** about 12 MB, all of them together. Nothing else has this much room.
- **Animations:** under 1 MB, in both versions.
- **Stadium, crowd and sideline:** about 0.7 MB. The block that stadiums share with preloaded menus has 17 KB left, so it is full.
- **Main memory:** full for a moment. Files are unpacked there while a match loads, and 29 KB were left. This is the tightest of the large ones. Since January 1
  a request waits until there is room, so this costs time before it costs the match.
- **Database and playbooks:** 2.2 MB. **Sounds:** 1.5 MB. **Menus:** 1.1 MB.

Not in the table are 18 smaller blocks. Three of them are always full (`10100000`, `12FE3A00`, `19EB0000`), and what does not fit there goes into the larger ones.

Measured in the stadiums and with the teams of those three games. Others can need more: two games of Revamped already differ by 3 MB of textures. To measure your own mod, start the game, play, and run
`python -I tools\memory_pools.py` while it runs.

## What is not known

Whether the game accepts a larger block. On a PC there is enough memory for one: [GAME-3](roadmap.md#game-3).
