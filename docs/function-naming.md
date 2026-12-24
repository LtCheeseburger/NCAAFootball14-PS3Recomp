# Naming the game's functions

How the [function atlas](function-atlas.md) turns evidence in the v1.02 executable into names, what each kind of name
means, and what to do next. Measured on 2026-12-18. All addresses are hexadecimal.

## Where the map stands

| Measure | Before | Now |
|---|--:|--:|
| Real PPU functions with a name | 1,850 of 96,812 (1.9%) | 16,398 of 96,812 (16.9%) |
| ...whose name says what the function is | not separated | 8,713 (9.0%) |
| Direct call instructions whose target has a name | 7,225 of 372,080 (1.9%) | 109,584 of 372,080 (29.5%) |
| Game text addresses linked to code | 13,373 | 26,976 |
| Class tables with a class name | 82 hints | 1,353, plus the 82 hints |

"Real" means a function descriptor points to it or a decoded call reaches it. Another 11,082 entries are split blocks
inside functions. The old total of 129,971 included 21,709 entries that are not code. See below.

## What the name types mean

`meaningful` in the `coverage` command excludes the four types marked *mechanical*. Those say where a function sits or
what one instruction does. They are useful when reading code but do not explain a purpose.

| Type | Count | Evidence | Trust |
|---|--:|---|---|
| `script_impl` | 2,699 | Descriptor, class and method passed together to the script bridge | Very high |
| `script_stub` | 2,716 | The small function that makes that bridge call | Very high |
| `lua_library` | 122 | Row in one of Lua's own name and function tables | High |
| `abi_helper` | 129 | Whole body saves or restores registers in the standard layout | Very high |
| `syscall_wrapper` | 14 | Branch-free body with one identified system call | High |
| `type_getter` | 2,105 | Whole body returns the class's own name | High |
| `command_getter` | 154 | Returns a console command's name or its help text | High |
| `string_hint` | 719 | One method name in diagnostic text | Medium. Text can be inlined from elsewhere |
| `class_install` | 357 | Stores exactly one named class table. *Mechanical* | Medium |
| `class_slot` | 5,421 | Appears only in one named class table. *Mechanical* | Class: high. Role: unknown |
| `global_leaf` | 817 | Reads, or returns the address of, one global. *Mechanical* | Exact, but the global is unnamed |
| `leaf` | 1,126 | Complete one- or two-instruction body. *Mechanical* | Exact |
| `verified`, `observed`, `inferred` | See the JSON | Reviewed by hand in [function-names.json](function-names.json) | As labelled |

Hand-reviewed names always win. An address for which one rule finds two different names gets no label from that rule. All findings,
including the losing ones, stay in the `claim` table.

## How each source works

### 1. The script bridge

The menus are scripts that call into C++. Every such call goes through one function, 0056D39C. Its callers load:

| Register | Content | Example at 0055C944 |
|---|---|---|
| r5 | Descriptor of the C++ function that does the work | 01BF0190, code 0055C984 |
| r6 | Class name | TelemetryAdapterClass |
| r7 | Method name | RegisterNotifyListener |

One call therefore names two functions: the stub and the implementation. The classes cover much of the game's front
end: Dynasty, recruiting, Ultimate Team, playbooks, rosters, replay, settings and online play. These are good entry
points for tracing a feature, because the name is the one the menu scripts use.

**A trap worth remembering.** The data at 01CB6820 to 01CBAE48 holds the same names beside function pointers. It looks
like `{name, function}` but is really a class name followed by `{function, name}` pairs. Reading it the obvious way
shifts about 2,200 names by one function. The code settles it: the functions load the name after their pointer and never the one
before. Lua's tables do use `{name, function}`. Never assume the direction of a table without checking the code.

### 2. Classes that report their own name

The executable has no C++ type information. However, many classes have a virtual function that only returns the class name.
A virtual table is the list of functions an object can be asked to run, so one such function identifies the whole list.

- 829 classes return both a short and a qualified name that agree, for example `News` and `Blaze::Mut::News`. These
  are mostly messages exchanged with EA's Blaze servers. `Mut` is Ultimate Team.
- 447 return one name, for example `FMShrine` or `LegacyBall`. It can be a component or state name rather than the exact C++ class.
- 77 are console commands whose help text starts with the command name, for example `goto [name] - jump to label`.

A function found in exactly one table belongs with that class. A function shared by several tables is inherited or was merged
by the linker, so no owner is claimed. A slot name such as `FMMovie.vf24` means "byte offset 24 in the table of
FMMovie". `Destructor_vf00` means the function also writes the table back into the object, which destructors do.

### 3. Text that was being missed

The scanner used to look for text from 01800000 up. The ELF section table shows code ends at 016D501C, firmware stubs
end at 016D9F00 and read-only data begins right after. Over 1 MB of text was skipped. The bounds now come from the sections.

## How the names were checked

| Check | Independent evidence compared | Result |
|---|---|---|
| Script methods | Data table against the registers at the call | 2,205 of 2,205 agree |
| Class slots | Diagnostic text against the table's class name | 139 of 139 agree |
| Table installers | Diagnostic text against the table's class name | 3 of 3 agree |
| Earlier labels | Before and after | None changed |

The first two run as tests. This supports the class and method names. It does not prove what a function does,
and it does not validate roles, which are not claimed.

## 21,709 "functions" are data

Everything the lifter produced at or above 016D9F00 is read-only data decoded as instructions: text, tables and the
embedded SPU programs.

- It accounts for **5.80 GB of 6.62 GB of generated C++ (87.6%)**.
- No descriptor points there. No target in the recorded menu trace is there.
- Of the 557 static references from below that line, 549 come from 016D9EE8, where decoding ran off the end of the firmware stubs.
- The other references come from seven words in the code section that only look like branches. They are constants: 49742400 is
  the float 1,000,000, 48435000 is 200,000, and 49545355 is the text `ITSU`.

The normal build compiles all of it, which takes about an hour and limits parallel jobs because memory runs out.
Stopping the lift at 016D9F00 should cut both sharply. **This has not been tried.** Before adopting it, compare the remaining
functions byte for byte with the current lift, then boot, reach gameplay and confirm there are no missing targets.

## What was learned about the runtime

| Address | Name | Why it matters |
|---|---|---|
| 014064xx, 016D4Exx | `Abi.SaveGpr_*` and relatives | The most-called unnamed entries were register-saving helpers. Ignore them when reading a call graph |
| 0056D39C | `ScriptBridge.InvokeWithHooks` | Single point where all menu calls can be logged |
| 0056D5F0 | `Debug.DiscardVariadicReturnZero` | Does nothing. 1,781 functions call it, apparently for removed log messages. Their arguments still describe the caller |
| 013F45B8, 013E98CC, 013E9E90, 013EC554 | `memset`, `memcpy`, `memmove`, `strlen` | Candidates for native replacements if a profile shows them as hot |
| 008038E4, 008039AC, 008035EC | `RefString.*` | Shared strings with a 16-bit count. 01CA4DD4 is the empty string |
| 00690194, 00690168 | Semaphore wait and post | Direct callers are places where threads block or wake |
| 00A90BC8 | `Math.WrapAngleDifference` | Its callers are likely movement or animation code |

## Commands

```powershell
python tools/function_map.py index-refs
python tools/function_map.py coverage
python tools/function_map.py find DynastyRecruiting
python tools/function_map.py claims 0055C984
python tools/function_map.py subsystems
python tools/function_map.py worklist --limit 50
python tools/function_map.py export
```

`index-refs` rebuilds the names in a few seconds and keeps imported traces. `subsystems` lists the dominant classes in
each 128 KB of code. `worklist` ranks unnamed functions by distinct callers. `export` writes
build/function-names.csv, which opens in a spreadsheet. Keep that file local.

## Map of the code so far

Related code tends to sit together, so named neighbours suggest where to look. They do not prove an unnamed function's role.

| Address range | Mostly |
|---|---|
| 00860000 to 008DFFFF | Menu script classes: Dynasty, Ultimate Team, settings, online |
| 00F60000 to 00F9FFFF | Online adaptors: login, lobby, pre-game, web offers |
| 00760000 to 0079FFFF, 014E0000 to 0155FFFF | Blaze server messages |
| 00B20000 to 00CBFFFF | On-field player states and assignments: Juke, Dive, Pitch, Scramble, Stumble |
| 00DC0000 to 00DFFFFF | Ball and pylon physics (`LegacyBall`, `LegacyPylon`) |
| 00900000 to 0097FFFF, 01580000 to 0159FFFF | Animation blending and codecs |
| 00FC0000 to 010FFFFF | Login flow, sessions, career statistics |
| 01120000 to 0115FFFF | Lua |

Large areas have no names yet, including 00180000 to 0021FFFF, 00240000 to 002FFFFF and 00440000 to 0053FFFF.

## Next steps, best return first

1. **Follow names outward.** An implementation such as `DynastyAdapterClass::X` usually calls the engine function that
   does the work. List engine functions reached from only one class.
2. **Field names of the server messages.** The Blaze classes appear to carry member names as text. Tying them to
   offsets would document the data layouts.
3. **Name inherited slots.** Compare tables that share functions to recover parent classes and name each slot once for the family.
4. **Trace a live play.** The existing trace covers menus. Of its 5,348 targets, 1,122 now have names. A gameplay trace would
   show which on-field states run.
5. **Hand review from `worklist`.** Each of the top entries is called from over 800 functions.

Full naming is a long job. Automatic rules can place most functions in a class or subsystem, but the purpose of
each one still needs reading or a trace.
