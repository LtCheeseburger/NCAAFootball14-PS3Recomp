# The stadium freeze of December 26 (N3)

Found and fixed on 2026-12-27. The fix is in `tools/ppu_hotfix.py` (`slot_wait`). `NCAA_SLOT_WAIT=0` turns it off; keep that
switch for one release.

## What was recorded

| | |
|---|---|
| Run | `fs1`, 2026-12-26 17:31, one of about 15 starts that day |
| Build | Test build close to patch 0079: `game.dll` of December 25, 11:56, host program of December 26 |
| Processor | Ryzen 9 9900X, all cores, files not in memory yet |
| Scene | Stadium load, frame 4,722, about 93 s after the start |
| Job that never finished | ShaderPatchSPU, block 0 of the frame. The earlier note named MorphGFHairSPU: the folder names are one off, see [spu-modules.md](spu-modules.md) |
| Who waited | LoopRender: 00F24228, 00F0F0EC, 00F0EB90, 00F0014C |

Which job finished last was not recorded. Every other worker was between jobs.

## The cause

The render thread hands shader patches to a job through a block of 16 bytes: *finish*, *start*, *put*. The job looks at its
block every 100 us and ends when it reads *finish*. There are two sets of blocks, used by the frames in turn.

When a frame starts, the game **clears a block and only then waits for the job that used it last**:

1. Frame A ends. The game sets *finish* in A's blocks.
2. Frame B runs.
3. The next frame takes A's blocks again: it clears them, then waits for A's jobs.

A job that has not looked between 1 and 3 never sees *finish*. It polls for good, and the render thread waits for good. On the
console nothing holds an SPU up for that long. On a PC, Windows can: the job runs on an ordinary thread. In the load the time
between 1 and 3 was 11 ms at the least and 29 ms in the middle, and jobs needed up to 222 ms to read the word.

The game does this in five places, in 00F0EB90, 00F0ECD8 and 00F0F0EC. A search of all its code found no others.

## The fix

The game's own wait for the job, moved to before the clear. The job needs nothing that comes later, so the wait always ends.
When the job is done already, which is nearly always, it costs a few reads. When it was not, `err.log` or the console says
`[slot-wait] ...`: without the fix that start would have frozen.

## Proof

A test program held the worker of a ShaderPatchSPU job for 150 ms at the moment its *finish* was set, during the stadium load.

| Build | Result |
|---|---|
| Before | Frozen at the first hold. Same threads in the same functions as on December 26 |
| With the fix | 3 holds, 3 waits, no freeze |
| With the fix, `NCAA_SLOT_WAIT=0` | Frozen at the first hold, in all three runs that reached one |

Holding all workers at once never froze the game: that holds up the render thread too.

Repeated on December 29 with stage 3 of the speed package, whose shorter sleeps change the timing of the load: with the fix 3 holds, 2 waits, and the game played on to the end
of the test; with `NCAA_SLOT_WAIT=0` frozen at the first hold, on the loading screen.

Two boots of the final build, nothing held, reached the stadium and played about 2,200 frames of plays each: no freeze, no report.
`tools/run_tests.py` passes, 13 of 13.

**Not done:** ten boots and a full game with the fix. The freeze came once in about 15 starts, so two boots alone prove little; the
proof is the table above.

## The second stop, on three cores

It was not a freeze. Two runs on three cores show it, `fin2` and `tri1`, and in both it lasts 3.0 s until the end of the run: the time the
game gets to end by itself after the test script has closed its window. With the window closed nobody takes graphics commands any more, so
the render thread waits until the program ends. In `tri1` the script asked for the end at 10:07:01.2 and the stop began at 10:07:01.5.

## Another one: the texture jobs, January 1, 2027 (open)

A tester's game stood still on the loading screen of a Dynasty game, 115 s after the start. Ryzen 5 2600X, files on a hard disk, the program of December 30 or 31.
Not reproduced. What follows comes from the freeze report and the translated code.

| Guest thread | Where | What it does |
|---|---|---|
| 14 | `005BB958`, `006BB438`, `00558F38`, `00558800` | Compresses a texture. It takes the big lock (object `[0x01C8B224]`), starts a group of `dxt_encoder_job`, and waits for the group without an end |
| 19 | `00040DF4`, `005CEF04` | Waits in a loop until something is loaded, and takes the same lock on each round. It sleeps on the lock's semaphore `0x193` |
| 21 | `004152A8`, `005D3DC4` | Tries to get the same lock (`[0x01C8C4FC]`) every millisecond. Without it there is no new picture |

Both pointers name one object: `005D08A0` creates it, and its base constructor `00592A60` writes the first pointer, the creator the second.

All five `dxt_encoder_job` runs finished 30.478 s before the report, no job was open, and every worker was between jobs. So the work was done, and thread 14 was not woken.
The list of finished jobs has no `program 00000000` after the five. That entry closes other groups, such as those of ShaderPatchSPU.

Not known: whether the group's own record finished, and whether its signal was lost on the worker's side or in `0055BAE4`, which hands signals on. The fix in `slot_wait` is
about another wait. Nothing between December 31 and ModTest-Alpha touches this one.

Next: hold a worker at the end of a `dxt_encoder_job`, as in the proof above, and see whether the load stops in the same place. The report should also print the group that a
thread waits for.

## What a freeze report says now

`run\reports\freeze-*.txt` is written after 30 seconds without a frame (`NCAA_HANG_SECS`). New:

- the build, the processor and the kind of scene;
- each job that has not finished, by its real name, what it waits for and what it works on;
- the eight jobs that finished last, for the game's queue and for others (`program 00000000` is an entry without a program);
- each worker, and the job it is in;
- it is also written when the player closes the window of a game that has stood still for 5 seconds, and when no first frame came
  within two minutes.

A report is not always a freeze: if the frames come back, its last line says so and when.
