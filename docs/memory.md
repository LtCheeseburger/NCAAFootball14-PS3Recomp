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

## What is not known

How full each pool gets during a match, and so how large the files of a mod may be: [GAME-3](roadmap.md#game-3).
