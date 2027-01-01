# Function atlas for BLUS31159 v1.02

The local SQLite database is a map of generated code. A generated function can represent an original routine, a split block, a firmware stub or a dispatch helper. Names describe evidence at an entry point. They do not reconstruct lost C++ symbols or prove a routine ran during a particular play.

## Explore the index

Run from the repository root with Python 3.10 or newer. Build needs the local v1.02 ELF, build/analysis/EBOOT loader output, the generated ppu_v102 and spu_all trees and the toolkit in external/ps3recomp. Keep build/functions.sqlite local. It can be recreated without editing the generated files.

```powershell
python tools/function_map.py build
python tools/function_map.py report
python tools/function_map.py find flip
python tools/function_map.py sites 016D8A00
python tools/function_map.py handlers build/perf55-field.out
python tools/function_map.py show 00F241C8
python tools/function_map.py show 0122EBC8 --limit 50
python tools/function_map.py show B0 --module addfloat_kernel
```

Addresses in these commands are hexadecimal. A lookup returns the generated file and definition line, descriptor aliases, known references in both directions and any evidence attached to the name. A site count measures occurrences in generated source. It cannot rank hot paths. Line numbers change after regeneration. Rebuild the index when the lift or hotfixes change.

### Coverage and limits

| Evidence | Current result | Meaning |
|---|---:|---|
| PPU header vs definitions | 129,971 matching addresses | Generated C++ entry points. 21,709 of them are data decoded as code |
| ELF descriptors | 79,939 pointing to 57,998 distinct addresses | Every target has a definition. Multiple descriptors can share code |
| Firmware stubs | 360 address and NID pairs agree, 345 named | 15 NIDs need more evidence. Resolution does not establish HLE correctness |
| PPU indirect calls | 143,815 generated occurrences across 38,682 bodies | Targets require register, vtable or runtime evidence |
| SPU definitions | 47,093 across 353 images | All headers agree and every image entry is registered |
| SPU dispatch tables | 46,739 registered, 347 dispatch stubs, 7 other bodies | The source count overstates registered targets |
| Hand annotations | 11 verified, 78 observed, 21 inferred | Reviewed names. Rules add about 28,000 more |

The ELF SHA-256 check pins the executable. Generated sources are local inputs and their provenance still depends on the lift process. The tool reads descriptors from ELF load segments using loader-provided bounds. An OPD is a pair of code address and table-of-contents pointer. The latter initializes r2 so guest code can reach globals. Calling a raw address without its expected r2 can yield valid instructions and wrong data.

SPU local addresses repeat across jobs. Always use the module with the address. For example, addfloat_kernel at B0 belongs to image 376. The generated job registration code selects an overlay using a signature. The same numeric address in another image can do entirely different work.

The 351 manifest job records are supplemented by two workload registrations in spu_workloads.c. Of the original 33 source-count differences, 32 disappear when counting only registered entries. The remaining ovl_EAExpressionSPU record says zero while its table contains 1,005 entries. Keep it separate from EAExpressionSPU. The seven unregistered bodies belong to job_util_job_memcpy at 80, 88, 98, A0, A8, B4 and D0. Direct transfers can still reach these. Check dispatch traces before changing registration. See external/ps3recomp/tools/spu_lifter.py around the cross-function stub generator and game/CMakeLists.txt around SPU_LIFTED.

See the [dispatch trace and virtual table investigation](dispatch-trace.md) for the first menu capture, candidate render tables and automatic leaf labels.

See [address references and class clues](address-references.md) for the provisional method names from diagnostic text, descriptor-table writes, and transfer and job synchronization paths.

See [naming the game's functions](function-naming.md) for coverage, name types, the checks behind them and the next steps. See [player states](gameplay-states.md) for the on-field code.

See [CPU and SPU profile analysis](profile-atlas.md) for the worker queue scan, static operation counts, and the repeatable exhibition test.

## First investigation — frame submission

1. **Startup** — The ELF entry descriptor at 01BD0E48 points to 00010250. The lift restores r2, sets up the initial stack and transfers to 0001026C. This is an example of two generated symbols on a single startup path.
2. **Frontend gate** — 005C31F0 contains the only indexed direct call to 00F241C8. The existing dbg_5c31f0 probe identifies a nonzero field at object offset 0x08 and a byte at offset 0x44 of the object reached through 0x24. An indirect caller could bypass this gate.
3. **End of frame** — 00F241C8 calls 0122EF04, the firmware stub at 016D8A38 for cellGcmSetDefaultCommandBuffer, then 00F24028. The last function is a candidate for swapping command contexts. Verify by tracing the before and after context pointers.
4. **Command buffer** — 0122EF04 reads offsets 0x08 and 0x04, advances the current pointer and writes a word. A fallback loads a descriptor from 0x0C. Identify the command word and callback before removing any apparent wait. Elsewhere 00ED5A04 returns 0xA000 words, or 0x28000 bytes. This is 0x4000 bytes larger than the 0x24000 frontend allocation described in tools/ppu_hotfix.py. An arena limit must use its actual end, especially after earlier writes.
5. **Flip submission** — A separate path at 0126B390 references mutex lock and unlock, cellGcmSetPrepareFlip and 0122EBC8. That last routine calls _cellGcmSetFlipCommand via 016D8920 with return PC 0122EC18. Its indirect call returns to 0122EC54. The static graph does not establish a direct chain from the frontend gate to this flip.
6. **Vblank** — 016D8A00 is cellGcmSetVBlankHandler. Its four generated callers are 00F317FC, 00F31808, 0126A934 and 0126AA9C. Record the passed descriptor, resolved code and TOC, guest tick, flip count and gameplay state at registration. Check which handler runs and which semaphore it releases before attempting a 60 FPS change.

## Vblank registration and pacing evidence

The local perf55-field.out log records VBlankHandler descriptor 01C415D8 on line 68 and UserHandler descriptor 01C415C0 on line 111. Both use TOC 01C75050. These lines establish registration requests. They cannot establish callback frequency, invocation count or which paths ran in live play. Use the handlers command on a new run to compare.

### Counting a call once

The generated code sets the guest link register to the return PC. Subtract four to locate the branch instruction. The index reads the big-endian instruction from a loadable ELF segment and decodes the branch type and destination independently. An indirect call has a known source PC but an unknown destination. The sites command accepts a direct target address and groups matching owners by branch PC.

| Measure | Count |
|---|---:|
| Lifted linked call occurrences | 633,240 |
| Distinct decoded guest PCs | 476,326 |
| PCs in multiple generated bodies | 69,236 |
| Direct linked branches | 372,080 |
| Linked branches via CTR / LR | 104,244 / 2 |
| Decoded destination disagreements | 0 |

All 490,802 direct PPU call occurrences were matched. Of the 143,815 indirect helper occurrences, 142,438 have matching same-line link assignments. The remaining 1,377 require separate analysis, including non-linking transfers. This is a cross-check of the lift against the executable, not an exhaustive scan for instructions missed by the lifter. Overlapping code also means a count of generated bodies cannot recover the original number of C++ methods.

### Vblank registration sites

| Guest PC | Lifted owner | Argument in r3 |
|---|---|---|
| 00F32034 | 00F317FC and 00F31808 | 01C415D8 resolves to 00F3361C |
| 0126A978 | 0126A934 | zero |
| 0126AD6C | 0126AA9C | 01C66480 resolves to 0126A2C0 |
| 0126ADC8 | 0126AA9C | zero |
| 0126AE00 | 0126AA9C | zero |
| 0126AE48 | 0126AA9C | unresolved across incoming branches |

The field log agrees with the first row. Registration code stores a label index at device +13B4 and the address returned by cellGcmGetLabelAddress at 01CB0C08. The callback 00F3361C dereferences that pointer and subtracts one from a nonzero word. It returns at 00F33638. Later text touching 01CB0C0C in the same generated body is beyond that return and should not be attributed to the countdown.

### How the wait is encoded

Device offsets here are hexadecimal. 00F32B90 updates the current interval at +13AC and keeps a saved value at +13B0. A restore path copies the saved value back. In the path at 00F31318, a signed interval greater than one enters this sequence.

1. At 00F31338, 008DF500 emits semaphore offset and acquire methods 0064 and 0068 for the label with expected value zero. See cellGcmSys.c under the subchannel-zero semaphore case.
2. At 00F3134C, 0122F110 emits backend offset and release methods 1D6C and 1D70 with the interval as payload. The byte remapping pairs with the backend release handling in rsx_commands.c.
3. Once the release takes effect, a value of two requires two countdown ticks before a subsequent zero acquire can succeed. At 59.94 Hz that is about 33.37 ms between eligible releases in steady state. GPU work, CPU stalls and tick phase affect measured waits. At one the displayed path skips this pair, so it cannot alone explain all other pacing.

The separate user handler 00F33500 contains an indirect call at 00F3357C. Record its CTR target and compare it to the vblank callback path before assigning it a timing role. The safe next experiment is to correlate the label index, release value and tick count with per-frame hold time while preserving the interval. The existing [timing baseline](performance-baseline.md) records stadium interval two.

### Naming rules

Edit [function-names.json](function-names.json) and run `python tools/function_map.py refresh`. This updates annotations without scanning the entire lift. Keep the address stable and cite a concrete instruction, field, caller, registration or trace. Use verified for a demonstrated narrow contract, observed for a directly visible operation and inferred for an interpretation needing more proof. Import and entry labels come from metadata. Preserve conflicting evidence in notes. Never name a caller after its callee alone.

The first trace covers boot and menus. Collect a separate gameplay trace with explicit scene markers. Keep per-thread counters and flush outside the hot loop. Correlate the four vblank registration sites with the handler actually observed. For live-play testing, the scripted relative inputs need a flip anchor. The renderer sets RSX_CAP_ANCHOR_FLIP when the draw threshold in RSX_CAP_KEY_AFTER is reached. Verify the anchor and each press in the log. Keep capture overhead out of timed intervals.

### Useful SQLite queries

```sql
-- Find direct callers of firmware routines.
SELECT printf('%08X',src), name, sites FROM edge e
JOIN label l ON l.module=e.module AND l.addr=e.dst
WHERE l.confidence='import' AND name LIKE '%Flip%' AND kind='call';

-- Remaining unresolved imports.
SELECT library, printf('%08X',nid), printf('%08X',addr)
FROM firmware WHERE name IS NULL ORDER BY library;

-- Compare job metadata with the registered dispatch table.
SELECT j.module, expected, count(r.addr) AS registered
FROM job j LEFT JOIN spu_role r ON r.module=j.module AND r.role='registered'
GROUP BY j.module HAVING expected != count(r.addr);
```



