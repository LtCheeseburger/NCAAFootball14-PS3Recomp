# From PowerPC instructions to class and method clues

The [function atlas](function-atlas.md) now includes executable references to text and runs of descriptor pointers. Keep the database local. Its text comes from the supplied v1.02 image. The annotations are separate from generated code and have no effect on execution.

## Queries

A normal build populates the index. For an existing database, index-refs recomputes these tables and annotations without discarding imported dispatch records. Prefix an address with 0x to find where it is formed, or @ to list references near an entry. Quote the @ argument in PowerShell.

```powershell
python tools/function_map.py index-refs
python tools/function_map.py refs 0x018BEF30
python tools/function_map.py refs '@006F52A8'
python tools/function_map.py refs BlockGpuOnTransfer
python tools/function_map.py classes CareerStatbook
python tools/function_map.py find GetPlayerInjuries
```

All offsets below are hexadecimal. The classes command lists the descriptor run base, byte offset from the start of that run, target code address and diagnostic name. The true table may start elsewhere. Multiple adjacent tables can share one run.

## What the scanner proves

A PowerPC instruction holds only part of many addresses. For example, at 006F516C the high half sets r7 to 018C0000. At 006F5174 an add with signed immediate EF30 subtracts 10D0, yielding 018BEF30. Treating the low half as unsigned would point 64 KiB too high. At 006F518C a word store writes the result through r6 at offset zero. The entry at 006F5164 copied r3 into r6. Together these show where the object gets its table.

The scanner follows a limited set of integer instructions, with up to 48 bytes between steps. It discards overwritten values and stops tracking at branches or unsupported instructions. It does not follow pointers through memory, loaders, registers copied by arbitrary instructions or the TOC. It takes the code and data ranges from the ELF sections and looks for printable terminated ASCII in the data. It can miss text in other regions and references to substrings. Addresses are linked to the nearest preceding lifted entry, which can be a split block. The PC is stronger evidence than the inferred owner. Immediate values can also be numeric constants. Verify data flow before assigning a semantic name.

| Evidence | Measured coverage |
|---|---:|
| Descriptor run starts referenced | 9,045 of 11,089 |
| Word stores of a recognized table address | 27,803 |
| Distinct text addresses referenced | 26,976 |
| Nearby PPU entries with text references | 16,727 |
| Entries with a qualified method-like diagnostic | 745 |
| Entries with multiple conflicting method names | 24 |
| Provisional string labels after manual overrides | 719 |
| Candidate table runs with consistent owner hints | 82 across 72 owner names |

An automatic string_hint requires exactly one distinct method-like name beginning a diagnostic. One matching string can come from an allocation tag, inline helper or copied message. Even a unique hint can be wrong. A table_hint requires two different method names and two distinct code entries, with the same owner across all recognized hints. These are correlated clues, not recovered debug symbols. For example, CareerStatbookConcrete has 13 methods near run 01918010. The offsets +1C, +20 and +24 suggest row count, row name and header accessors. No call to these methods is implied by a static match.

## Two render-object families

The [dispatch investigation](dispatch-trace.md) narrowed three menu call sites to two table candidates. The executable also contains these independent store sequences.

| Table | Initial write | Slot-zero write | Slot +14 | Text referenced by slot +14 |
|---|---|---|---|---|
| 018BEF30 | 006F518C via r6 | 006F51D0 via r31 | 006F52A8 | Five color-matrix parameter names with indices 0 through 4 |
| 018BF0C8 | 006FB2F4 via r7 | 006FB354 via r31 | 006FD520 | RnaTexture at instruction 006FDBE4 |

The two initializers also write object fields +04, +08 and +0C. Reinstallation by the slot-zero function is consistent with destruction, but that role needs call-site and lifetime evidence. Nearby IGeometry and ITexture text alone cannot identify the class. Track actual object pointers at the guarded menu calls before locking in a class layout.

## Separate GPU synchronization paths

| Candidate role | Acquire PC | Evidence |
|---|---|---|
| Frame interval | 00F31338 | Expected value zero followed by release of the device interval at 00F3134C |
| DevicePlatC::BlockGpuOnTransfer | 00F33394 | Release at 00F33370, acquire with the same r30 label and r28 value, then release with zero at 00F333B4 |
| JobSimpleC::BlockGpuOnCompletion | 00F0056C | Expected value read from r31+2C, with enter and leave markers surrounding the operation |

At 00F332E4 the method name appears alongside both write-back and wait-label diagnostics. The ELF confirms calls to the matching helpers, and 00EE5460 calls this routine directly. At 00F004C4 there is no indexed direct linked caller. Check indirect, tail and split-entry paths before calling it unused.

All three use 008DF500 to emit a command. Time spent writing that command does not measure the later wait in the GPU command consumer. To attribute stalls, record the label index, expected value and guest call PC at emission and correlate them with acquire start and completion. Separate reused labels by submission order. Removing every wait would also affect transfer and job ordering.
