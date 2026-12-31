# Rewrites of the generated game code

The game's own threads spend most of their time in lifted code, and about two thirds of that time is the imitation of
the PowerPC, not the game's work: byte swaps and checks on every load and store, registers read back from memory after
every store, condition bits packed and unpacked, helper calls. `tools/ppu_rewrite.py` rewrites the generated C++ text
so that the same work costs less. The results of the code stay the same. This matters most on processors with four
cores, where the game's threads are the limit.

The four steps come from another contributor's speed package (stage 7 of the merge plan). The scripts were ported to
our generated text, which differs from theirs by our hotfixes; the counts below are from our lift of v1.02.

## Where it sits

```
lift_all.py  ->  ppu_hotfix.py (runs native_vmx.py)  ->  ppu_rewrite.py  ->  build_game_dll.py
   <gen>\ppu_v102        changed in place                 <gen>\ppu_v102.rw      compiles ppu_v102.rw
```

- The order is fixed. The hotfixes and `native_vmx.py` read the text as the lifter writes it, and the rewrite reads
  what they leave. `ppu_rewrite.py` refuses a tree without the hotfix marks and refuses its own result as input;
  `ppu_hotfix.py` refuses a rewritten tree.
- The lift is never changed. The result is a second folder, written as `ppu_v102.rw.part` and renamed when every
  step has passed, so a stopped setup continues: a finished folder is kept (its `rewrite.json` names the script, the
  headers, the steps and the lift it was made from), an unfinished one is thrown away and made again.
- `build_game_dll.py` makes the folder itself when it is missing or out of date. `setup_game.py` runs the script as a
  step of its own first, so that it shows on the bar. The one-program build (`tools/build_game.bat`) compiles the
  lift as before: the rewritten code needs the library's own call table.
- Every rewrite counts its places and stops with a message when the text is not what it expects. Nothing is
  written then.

## The steps

| Step | What it does | Places in v1.02 | Theirs |
|---|---|---|---|
| `restrict` | The context pointer of every function is `__restrict`: the compiler may keep guest registers in host registers across guest stores. `PPU_CTX_SYNC` before each store-conditional, the one runtime call that reads the context another way | 104,706 functions, 6,251 store-conditionals | the same |
| `simd` | `vperm`, `lvlx`, `lvrx`: byte shuffles in place of 16-step loops (`game/dll/rewrite/ppu_simd.h`) | 35,668 + 23,323 + 1,920 = 60,911 | 60,911 |
| `vmx` | `vrsqrtefp`, `vrefp` on four lanes at once (`ppu_vmx_fast.h`) | 2,250 + 2,711 = 4,961 | 4,961 |
| `cheap` | See below (`cheap_mm.h`, `cheap_ops.h`, `cheap_vmx.h`) | all 104,706 functions | the same |

What `cheap` changes:

| Part | Before | After | Places |
|---|---|---|---|
| Loads | Range and alignment checks | None; the gcm reference word still takes the long way | every load |
| Stores | Range, two watch flags, the SPU line bitmap, alignment | One test of the bitmap | every store |
| Register saves on the stack | As any store | No test (`push`) | 261,201 |
| Jumps to another function | A per-thread variable, drained after every call | A real tail call | 27,088 |
| Indirect calls | The program's dispatcher | A table in the library, filled by `game_start` (`icall`) | 118,303 |
| Save and restore helpers | A call | Pasted into the caller | 87,705 |
| CR and XER bits | Packed into the register image in memory | Local variables; memory gets them only where another function reads them | 95,803 fields |
| Floating point | Three NaN tests per operation | One | the helper block of each file |
| Vector loads, stores, simple operations | Two 8-byte halves, loops | One instruction | 348,000 |

Their notes give 25,000 tail calls and 88,000 pasted helpers, rounded; 859 pieces of functions that are jumped to read
flags their jumper set, in both.

## Switches

Read when `game.dll` is built (by `build_game_dll.py`, and so by the setup program):

| Setting | Effect |
|---|---|
| `NCAA_REWRITE=0` | None of it. The library is compiled from the lift, as before stage 7 |
| `NCAA_REWRITE_SKIP=cheap` (or `restrict`, `simd`, `vmx`; several with commas) | That step is left out |
| `NCAA_REWRITE_SKIP=icall` | `cheap` without the call table: indirect calls go to the program's dispatcher |
| `NCAA_REWRITE_SKIP=push` | `cheap` with the bitmap test on stack stores too |
| `NCAA_REWRITE_SKIP=nj` | The vector helpers are given VSCR 0, as before 2026-12-30: very small numbers are kept, not counted as zero |
| `NCAA_DLL_OPT=-O3`, `NCAA_DLL_EXTRA=-march=x86-64-v3` | For trials only. The default stays `-O2` with our flags; `NCAA_DLL_EXTRA` is refused for a library without AVX2 |

The library prints the steps it was made with when it starts: `[game] game.dll: generated code rewritten (...)`.
Object files of both kinds can stay in one work folder, so switching back and forth compiles only what changed.

`NCAA_CPU=sse41` works with every step: the headers use SSE4.1 at most, except three vector shifts that take the old
lane code when the build has no AVX2. Without the multiply-add instruction `vmaddfp` and `vnmsubfp` are kept as one
copy per file: pasted at every use they made one file's code six times as large (19 MB against 3 MB).

## What it gives up

- **Memory diagnostics.** `PPU_RWATCH`, `PPU_WWATCH` and their relatives, the vector-store watch and the null-read
  report hook the paths that `cheap` removes. Build with `NCAA_REWRITE_SKIP=cheap` for those.
- **Dispatcher bookkeeping.** Indirect calls that go through the library's table are not counted in the program's
  call depth and do not appear in its list of virtual calls (crash reports). `NCAA_REWRITE_SKIP=icall` brings both
  back.
- **The flags in memory.** `ctx->cr` and `ctx->xer` are current only where another function reads them. A dump of a
  context from outside can show older flags, and with `restrict` older registers. The copy of CR that a function saves
  on its stack can hold an older cr2 to cr4 than on the console; it only ever goes back into that function's own
  variables.
- **VSCR.** Read as non-Java mode (the NJ bit set), which is how a PS3 thread starts and how RPCS3 runs one: the vector helpers
  count numbers under about 1.2e-38 as zero, in their operands and their results, exactly as the toolkit's own helpers do when
  they are given that bit. Before 2026-12-30 it was read as 0, and EA's "divide by a length, mask where the length is 0" then gave
  infinity for a length like 1e-40 (the contributor saw towels fly apart). The float compares and conversions do not change, as in
  the toolkit and RPCS3 (the contributor's own version flushed the compares' inputs and only the results of the sums). The saturation
  bit is not kept by `vctsxs`. The lifted code writes VSCR nowhere and reads it only as an argument; the script stops if that
  changes, and at any helper that takes VSCR and is not on its list. What a real console does rests on RPCS3 and the contributor;
  it was not checked on hardware.

## What it relies on

| Assumption | Why it holds | Guard |
|---|---|---|
| The whole 4 GB guest space is backed | `game/main.cpp` commits pages on first touch | none; the one-program build does the same |
| The SPU line bitmap exists before guest code runs | `game_host.cpp` calls `spu_coh_reserve(NULL, 0)` before `game_start` | `game_start` returns NULL without it, and the program refuses the library |
| No raw SPU registers are read by lifted code | The lifted code makes no `sys_raw_spu_*` call | none |
| A function reads no volatile flag that its caller set, and none after a call | Checked for all functions on every run | the script stops (unreachable code behind a function's end, and 256 functions that call themselves first, are left out) |
| A called function hands cr2 to cr4 back unchanged | The PowerPC calling rules | none: this is the part that only play can show |
| A register save on the stack is not on a line an SPU holds | Reasoned by the other contributor; `push` switches it off | none |
| Functions the program replaces with host code are not pasted into callers | `ncaa_native_replace` writes a jump over the function's first bytes | they are marked `noinline`; the list (`NATIVE_REPLACED`) is compared with `ppu_loader.cpp` by the script and by its test |

## How it was checked

| What | How | Result |
|---|---|---|
| Vector helpers | `tools/test_ppu_rewrite.py`: random cases against the code they replace, NaNs and denormals among them, built for SSE4.1 and for AVX2 | no difference |
| Very small numbers (2026-12-30) | The same test: every float helper the rewritten code runs, with VSCR 0 and with NJ set, on zeros, denormals, smallest normals, infinities, NaNs and products near 2^-126, against the toolkit's helpers; 6 million cases a helper; six wrong versions made on purpose | no difference; each wrong version fails |
| The rewrite itself | The same test: 16 functions in the lifter's shapes (flags, loads and stores, vectors, floats, calls, jumps, our hotfix shapes) run before and after the rewrite on the same random inputs; registers and memory compared. Every step left out in turn, and `icall` and `push`. Seven wrong rewrites made on purpose (flag names swapped, a write-back left out, operands swapped, a helper line dropped, the carry turned over) each made it fail | the same results |
| Refusals | The same test: sixteen changed texts, each must stop the script | all stop |
| The port | Our script against the contributor's own `cheap_hotfix.py`, function by function, on our whole lift: the flags each function reads at entry, and the rewritten text | the same flags; 104,705 of 104,706 functions the same to the byte. The one left is `func_005C5EC8`, where their script stops at our timer hotfix and ours keeps the statement behind the call |
| Counts | The script on our lift | the table above |
| Compiling | Five rewritten files (051, the largest; 014 and 042 with LoopRender's hotfixes; 057 with the save helpers; 017 with the guarded calls), with the build's own flags, for AVX2 and for SSE4.1 | all compile; the objects are under half the size of the lift's and compile two to six times as fast |

## In the game, 2026-12-29

The whole library was built (422 files in 169 s on a Ryzen 9 9900X; `game.dll` is 218 MB where it was 426) and played, together with the six native
command writers of toolkit patch 0115.

| Check | Result |
|---|---|
| First match, 200 s, computer against computer, 198 pictures looked at as sheets | Menus, loading, the show before the kick-off, kick-off, plays, tackles, the clock and the downs: no fault seen. No crash report |
| Threads in a match on the whole PC, before and after (one match each) | LoopRender 65% of a core to 33%, LoopSimulation 46% to 26%, all threads 2.6 cores to 1.9 |
| Stage 2 against the final build, three pairs each on three and on four slowed cores | Plays 34 to 59 FPS and 56 to 60; a quarter to a third less processor use. Table in [performance-baseline.md](performance-baseline.md#the-rest-of-the-speed-package-older-pcs-2026-12-29). The final build holds stages 3 to 8 as well, so this is not the rewrite's share alone |
| About 25 further matches of 165 to 200 s with the rewritten library | No crash, no freeze of the game's own |

Ten starts in a row and a full game of 50 minutes with overtime passed with it ([performance-baseline.md](performance-baseline.md#ten-starts-and-a-full-game-with-the-final-build)).

Not checked: a library made for a processor without AVX2 in the game (five files compile for it), `-O3`, a setup
run from a release package, Dynasty and the other modes.

## For whoever changes the lifter or the hotfixes

- A new hotfix that puts a statement into a lifted function: run `python -I tools/ppu_rewrite.py <lift> <out> --check`
  (every step, no output folder, one to two minutes). It stops at a shape it does not know. A statement after a call on
  the same line must carry the hotfix mark and read no flag.
- A new `ncaa_native_replace` in the toolkit: add the address to `NATIVE_REPLACED` in `tools/ppu_rewrite.py`.
- A change to a header in `game/dll/rewrite/` or to the script changes the setup recipe: players build `game.dll` again.
