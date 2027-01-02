# Does the game run at the right speed?

Yes, as far as it was measured. The same game program ran here and in RPCS3 0.0.26-14600 on January 1, 2027, in matches between two computer teams on the original game, and its own numbers were read from
memory about 30 times a second. It was a short check: two stretches of a minute here, 53 seconds there. RPCS3 stands in for the console, which was not measured.

The game moves players, ball and clocks in fixed steps of 1/30 s. So a slow or a fast PC cannot change what happens in a play, only how many steps there are in a second. That number is right:

| Measured | Here | RPCS3 |
|---|---|---|
| One step | 33.333 ms, always | 33.333 ms, always |
| Simulated time against real time | 0.998 to 0.999 over a minute | 0.999 |
| Game clock, seconds per real second | 0.996 and 1.005 | 1.000 |
| Play clock | 0.997 to 1.003 | 0.999 |
| How fast a kicked ball falls | 10.73 yd/s² | 10.73 yd/s² |
| Kick-off: in the air, highest point | 3.47 and 3.50 s, 17.8 and 17.9 yd | 3.27 s, 15.9 yd (another kicker) |
| Top speed of each of the 22 players, middle | 9.0 and 9.1 yd/s | 9.1 yd/s |
| Speed of all that run, 99% are below | 9.8 and 9.9 yd/s | 10.1 yd/s |
| A player's fall, middle | 1.13 s (3) | 1.13 s (9) |
| The kicker's run and kick | 3.66 s (1) | 3.78 s (1) |

10.73 yd/s² is 9.81 m/s², so the ball falls as it does outside. The teams were not the same, which explains the differences between kickers and runners.

Not compared: throws, the time from the snap to the throw and to the rush, the kick meter, the delay of a button, and the length of cutscenes. Getting up took 0.72 s here (3 times) and 1.27 s there (8 times). The
game has several ways to get up, and that is too few to say anything.

## Where the numbers are

| What | Address |
|---|---|
| The simulation's clock: an object whose first word is `0x018A95E0`. `+40` interval, `+48` simulated time (ns), `+68` last step, `+CC` length of a fixed step | found by its first word |
| Ball: the word at `+4` of what `0x01CAACE8` points to. `+50` place (yards, the middle number is the height), `+FC` state (1 held, 2 passed, 5 dead, 8 kicked, 9 waits), `+13C` who has it | `0x01CAACE8` |
| Clocks: `+4` quarter, `+14` play clock, `+18` game clock, each with its value at `+1C` | `0x01CAC7B8` |
| The 22 players: first word `0x0188C9A8`, 0x2860 bytes apart. `+50` place, `+370` what they are doing ([gameplay-states.md](gameplay-states.md)) | found by their first word |
