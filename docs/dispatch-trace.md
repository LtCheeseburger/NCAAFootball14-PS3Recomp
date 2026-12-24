# Indirect PPU dispatch and render-object tables

## What the first trace establishes

The separate trace56 diagnostic executable reused the perf55 objects except for the PPU loader. A muted 120-second run used scripted controller input through flip 6120 and reached team selection. The trace covers startup and menus together. No frame-rate comparison is valid with this instrumentation enabled. The local file build/trace56-menu.csv has SHA-256 5ed8bcc338d0d74a524cec1680a0d4d801c0b7bc50138da7ca5778b6ef346492.

| Measurement | Result |
|---|---:|
| Distinct thread, LR, target, TOC and dispatch mode tuples | 25,386 |
| Candidate guest branch PCs | 11,395 |
| Distinct requested targets | 5,348 |
| Different PC and target pairs | 18,163 |
| Tuples matching both a decoded linked branch kind and a target descriptor with the recorded TOC | 25,386 |

A direct branch carries a destination in its instruction. An indirect branch asks the CPU to use a register. Here the trace records the target before dispatch. The link register (LR) normally contains the instruction after the call, so LR minus four gives a candidate branch PC. A non-linking transfer can retain an old LR. A descriptor match proves the code and TOC pair exists in the executable. Neither check proves a particular object instance, successful return, ordering across threads or execution frequency. The database keeps these observations separate from static edges.

## Render-object dispatch

The generated instructions load a table pointer from the first word of an object, read a descriptor at a fixed byte offset and load its code pointer into CTR. The hotfix surrounds three such transfers with ncaa_vt_guard. The first parser missed six dynamic rows because the inserted guard contained extra statements. The corrected parser decodes all three original branch instructions in the ELF.

| Candidate table base | 006FE854 at +0C | 006FE960 at +14 | 006FE9C4 at +18 |
|---|---|---|---|
| 018BEF30 | 00011E80 | 006F52A8 | 006F5C1C |
| 018BF0C8 | 006FD2D0 | 006FD520 | 006FDD8C |

The scanner found 119,083 aligned descriptor pointers in 11,089 runs of at least three adjacent pointers across file-backed load segments. Arrays of callbacks can also satisfy that condition. For each requested target, find pointers to all descriptors with matching code and TOC. Subtract the slot offset from each location, then intersect the sets across the three sites. Only the two bases above survive. The grouping assumes the sites use the same table layout. Recording the actual table pointer at each guarded call would test that assumption.

At 00011E80 the entry immediately returns zero. Later code emitted inside the same generated body is unreachable from that entry by fallthrough. At 006FDD8C the code reads a child pointer at +04, an index from [[object+0C]+04] and dispatches through the child's +24 slot at 006FDDB8. The observed target 016661E0 clears a selected bit in the word at child+50. The meaning of that bit remains open.

## User-command callback

The log registered descriptor 01C415C0 for 00F33500. Its call at 00F3357C requested 0038ACD4 on 11 guest threads in the complete capture. That routine contains reservation operations and calls 0043B858, which calls 004344B0. These are static relationships. The trace does not retain a nesting stack.

At 00434530, slot +24 requested 01465CC4. That predicate tests the unsigned half-open interval [object+28, object+2C) using the values read from those fields. Slot +20 at 00434570 requested 01465A18, 01466730 or 01467398. Eight candidate table bases support these pairings. There is no proof yet that this callback determines the gameplay interval.

## Reproduction

Use the normal patch series and a separate game build directory. Set the CMake cache option NCAA_TRACE_CALLS=ON when configuring the diagnostic build. It defaults off. Point NCAA_BUILD at that executable's folder. Use a fresh writable CSV path for each capture because the diagnostic build opens it for replacement on first dispatch. Close the game normally before importing.

```powershell
$env:NCAA_CALL_TRACE = "$PWD\build\new-menu.csv"
& .\tools\run_game.bat
Remove-Item Env:NCAA_CALL_TRACE
python tools/function_map.py trace build/new-menu.csv
python tools/function_map.py targets 00F3357C
python tools/function_map.py tables '006FE854+C,006FE960+14,006FE9C4+18'
python tools/function_map.py tables '00434530+24,00434570+20'
```

The tracer remembers unique requests per host thread, so diagnostic memory use grows with diversity. Repeated imports of an identical file are deduplicated by digest. The targets and tables commands combine imported captures. For scene-specific analysis restrict dispatch_map by capture in SQL. A full index rebuild replaces the database. Keep local CSV files and reimport them afterward. The refresh command preserves observations.

## Mechanical names

The atlas adds 1,126 leaf labels derived from complete paths of one or two PowerPC instructions. These include immediate returns, constant results, unsigned field loads and narrow stores. The signed displacement is relative to r3. A label such as Leaf.ReadU32_R3+0x10 describes the operation without assigning a class or a purpose to the field. Identical behavior can occur at many addresses. The address remains the identifier. Manual annotations have priority. Of these labels, 198 occur among the menu trace targets.
