# Phase 2 — Static analysis of `inputs/EBOOT.ELF` (official v1.02)

Run 2026-11-19 against ps3recomp `de4f090`. Outputs (git-ignored): `build/analysis/EBOOT/*.json`, `build/analysis/spu/`, `build/analysis/hle_nids.cpp`.
Reproduce:
```
python external/ps3recomp/tools/ppu_loader.py inputs/EBOOT.ELF -o build/analysis/EBOOT
python external/ps3recomp/tools/gen_hle_nids.py --all --out build/analysis/hle_nids.cpp
python external/ps3recomp/tools/nid_database.py --dump --json > build/analysis/nid_db.json
python -I tools/import_coverage.py build/analysis/EBOOT/EBOOT.imports.json build/analysis/hle_nids.cpp build/analysis/nid_db.json external/ps3recomp/libs inputs/rpcs3-baseline-2026-11-19.log docs/import-coverage.md
python external/ps3recomp/tools/extract_spu_images.py inputs/EBOOT.ELF -o build/analysis/spu
```

## Image

| | |
|---|---|
| Entry OPD → code | `0x1BD0E48` → `0x10250`, TOC `0x1C75050` |
| Text | `0x10000`, 0x1BB26E8 bytes (~29 MB) |
| Data | `0x1BD0000`, filesz 0xEB164, memsz 0x191148 (BSS 0xA5FE4) |
| OPD descriptors / unique functions | 79,939 / **57,998** (~4× Tornado's 17,138; Uncharted's is 14,104) |
| Indirect calls (`bcctrl`) | ~104,600 (SNC-style virtual/function-pointer calls, all via OPD → covered by the OPD table) |
| Computed jumps (`bctr`) | **~8** real ones. Jump tables are almost absent, so function boundaries should be clean. |

## Firmware imports — 360 across 25 libraries

Full table: [import-coverage.md](import-coverage.md). Summary: **272 implemented** (35 of them through the runtime's `ps3_hle_register_ctx` path), **31 stubs** (body only returns/logs), **92 missing**.

### Ranked HLE work list (missing or partial that matters to boot and play)

| # | Item | Why it matters | Effort |
|---|---|---|---|
| 1 | **cellSpurs custom workloads**: `cellSpursAddWorkloadWithAttribute`, `ReadyCountStore`, `ShutdownWorkload`/`WaitForWorkloadShutdown`, plus missing `cellSpursGetSpuThreadId` | EA runs its own SPURS **policy modules** (no SPURS tasks or job chains), on one 5-SPU instance named **"Render-Ant-Sim-Comp-Movie"**. Render, ANT animation, sim, compression and movie all live there. The HLE scheduler has to run EA's policy code faithfully. | High; biggest risk. Strong case for the libsre LLE path (FIRMWARE_LLE.md) |
| 2 | **Where EA's SPU code lives.** Only 2 SPU ELFs are embedded (5,268 B @ `0x1934680` and 74,580 B @ `0x1A6AA00`) | Most SPU policy/job code must come from raw (non-ELF) blobs in the EBOOT or from the `.ast` archives. That has to be found before the SPU lifter can do anything. The 74 KB image is likely the **"Sound 1/1"** raw SPU thread group (mixer). | Medium; investigation |
| 3 | sysPrxForUser `sys_prx_load/start/stop/unload_module`, `sys_prx_register_library` | The game loads 14 firmware sprx at boot (libhttp, libnet, libssl, libsysutil_np*, libsysutil_search, libpngdec, libmic, …). With HLE these just need to return success with a fake module ID. | Low |
| 4 | cellGcmSys: `cellGcmGetLastSecondVTime`, `_cellGcmFunc15`; stubs `SetTileInfo`, `SetFlipImmediate`, `GetControlRegister`, `GetLastFlipTime`, default command/segment word size | `SetTileInfo` and `GetControlRegister` are real rendering paths; the others affect frame pacing | Medium |
| 5 | cellSysutil `cellSaveDataFixedDelete`; stubs `cellSaveDataFixedLoad2/Save2`, `cellAudioOutConfigure` (seen called) | Dynasty/RTG saves use the Fixed* API; AudioOutConfigure runs at boot | Medium |
| 6 | cellSearchUtility (8, 4 unnamed NIDs) | Custom soundtrack / media browse; can return "no content" | Low |
| 7 | sys_io `cellKbRead`/`SetLEDStatus` + 3 unnamed NIDs | Keyboard (name entry); stub as "no keyboard" | Low |
| 8 | sceNp (17 missing + 6 stubs), sceNpCommerce2 (~37), sceNpTrophy `AbortHandle`, cellHttp cookies, cellCelpEnc / cellCelp8Enc (18, voice chat), cellMic stubs | All online/voice. Offline stubs that return "not signed in / not available" are enough | Low, but many |
| 9 | `sys_net_abort_socket`, `sys_net_get_sockinfo` | Online only | Low |

ps3recomp falls back to an unresolved-NID default for anything not registered (`PS3_HLE_UNRESOLVED` in `runtime/ppu/ppu_hle.cpp`), so the "low" rows won't stop Phase 3 linking. They're runtime-behaviour work.

## Comparison with the RPCS3 baseline

- RPCS3 ran these as **LLE** (real firmware): cellSpurs, cellSync, cellGcmSys, sysPrxForUser, sys_fs, sys_net, cellHttp/Ssl, cellPngDec, cellRtc, cellSysmodule and others. So the baseline proves the game works on *real* SPURS, but tells us nothing about ps3recomp's HLE SPURS.
- RPCS3 logs only some HLE calls, so "seen" in the coverage table is a lower bound. A **trace-level** RPCS3 run (HLE logging on) would give the real "actually called" list (Phase 2 step 3). It also needs the clean (unmodded) setup.

## Where EA's SPU code lives (answered 2026-11-19)

**All of it is in the EBOOT.** Every one of the 5,670 SPU code blocks RPCS3 compiled during the baseline run (185,185 instructions, from both cache files under `cache\BLUS31159\*\spu-safe-v1-tane.dat`) matches bytes in `inputs/EBOOT.ELF`, inside the rodata range `0x1933C80`–`0x1BB2680`. Nothing comes from the `.ast` archives.

- **428 named modules**, each stored as a `BuiltElfName` record + name, then a small header (`0x30`, code size, …) and raw SPU code. They aren't real ELFs, so `extract_spu_images.py` only finds 2 of them. The AudioCore and SndPlayer audio modules are packed at unaligned offsets, each with its EA build path.
- **About 125 ran** in the baseline. Breakdown in [spu-modules.md](spu-modules.md): animation graph and clip codecs (126 modules), ANT animation kernels (180, mostly tiny math ops), audio DSP and decoders (61), the AudioCore audio graph (24), physics (8), render (ShaderPatch, CrowdCull, Stadium verts, skinning, hair morph, DXT encode), rwcodec decompression (LZX/zlib/RefPack/LZMA), RealAI, and the EAExpression VM.
- RPCS3's cache gives each block's **local-store load address**, so the extraction tool can place each module correctly before the SPU lifter runs.

Tools: `tools/spu_cache_map.py` (cache → EBOOT offsets) and `tools/spu_modules.py` (module table → `docs/spu-modules.md`).

Coverage caveat: modules that didn't run in that session (e.g. many ANT kernels, `GameSkinningSPU`, the LZMA codec) still have to be lifted. Lift **all 428** from the EBOOT, and use the cache only to check addresses and coverage.

## EA SPU module format + extractor (2026-11-19)

Decoded against the RPCS3 cache (`tools/extract_spu_modules.py`):

```
"BuiltElfName" record … "<path>/<name>.elf\0"  [optional extra records, e.g. .ScopeTagData]
g+0x00  16-byte GUID / signature          (16-aligned; image start)
g+0x10  u32 entry offset (from g)          — same place as WWS job modules, so lift_jobmods works
g+0x14  u32 image size
g+0x18  u32 BSS size
g+0x1C  u32 flags  0x80000080 = fixed, image at LS 0x80 (entry = 0x80 + off)
                   0x80000000 = position-independent (audio, animation, AudioCore "-spu-pic")
g+0x30  code
```

Results: of the 428 names, **351 are real modules** (2.5 MB): 35 fixed, 314 position-independent and 2 true SPU ELFs (`job_util_job_memcpy`, `EAExpressionSPU`). The other **77 are string-table entries** with no code. Against RPCS3: every executed block lies inside its module, and **18 of the 21 fixed modules that ran are confirmed at LS 0x80**. The 3 exceptions have only 1–7 matched blocks, likely identical snippets credited to the wrong module.

Lift test (`tools/lift_spu_modules.py` → `build/gen/spu/`, git-ignored): **349/349 modules lift, 27,100 SPU functions**. 324 are clean. The other 25 contain 1,545 `.word` entries, which are inline data decoded as code, not missing instructions. Worst: `spudeceaspeex`, the rwcodec jobs, `charactersetcurrentpose`/`getcurrentpose`. Fix with per-module `--code-end` and seeds.

## How EA's SPU modules get loaded (traced 2026-11-19)

**What the PPU code shows (static):**
- **Audio modules (55):** referenced by **direct 32-bit pointers** in data tables (SndPlayer decoder/DSP tables around file `0x1C7F79C`, plus the AudioCore graph). Their EBOOT address is known at build time.
- **Everything else** (render, physics, AI, animation graph, ANT kernels, rwcodec, EAExpression) has **no static reference**. Ruled out: absolute pointers (checked from 0x400 before each image through its end), `lis/addi` constants, TOC-relative `addis rX,r2` / `addi rX,r2` / loads, offset-from-section-start tables, and FNV-1a name hashes. Addresses are built at run time, probably by EA's plugin/job registry from asset data.

**SPU side (from the 2 real ELFs and RPCS3's cache):**
- `job_util_job_memcpy.elf` holds a small job at LS `0x80`, plus **~4 KB of resident code at the top of local store** (segments at `0x3EDC0`, `0x3EF80`–`0x3FF80`, `0x3FF80`). RPCS3 ran code exactly there (blocks at LS `0x3F000`–`0x3FDA4`). This is **EA's job kernel**: it stays resident under EA's custom SPURS workload and DMAs each **fixed job** to LS `0x80`, entering at `0x80 + entry_off` (`0xB0` for most).
- Fixed jobs carry a unique **16-byte signature** (four `ila` instructions) at LS `0x80`. That's the same convention ps3recomp's WWS job-module support keys on (`lift_jobmods.py`: "the runtime picks the resident one by content signature").
- **Position-independent modules** are loaded by their host programs (the SndPlayer mixer, AudioCore, the ANT/animation runtime) at whatever LS address is free. RPCS3 saw the same module at different addresses.
- `EAExpressionSPU.elf` is a normal SPU program linked at LS `0x80` (GCC 4.1.1, SDK 4.20).
- One unnamed fixed job opens the section (`0x1933C80`, 0x980 bytes + 0x1080 BSS). It now comes out as `unnamed_job_0`, giving **352 modules** in total.

**Registration plan for the recomp:**

| Module kind | Key | ps3recomp mechanism |
|---|---|---|
| Fixed jobs (36) | 16-byte signature at LS `0x80` | `lift_jobmods`-style resident-module-by-signature dispatch |
| PIC modules (314) | 16-byte signature at the load address | lift with `--reloc`, register with `spu_overlay_register_region_reloc` |
| Audio modules with static EAs (55, overlap with PIC) | source EA | optionally `spu_overlay_register_verified_region` (the `--engine-elf` model) |
| job_util kernel + EAExpression (ELFs) | ELF image fingerprint | `build_spu_workloads.py` |

Matching on content means **we don't need to reverse EA's PPU-side registry**: whatever EA address the PPU computes, the SPU ends up with the same bytes in local store.

**Policy module (found 2026-11-19):** the only custom workload is created at PPU `0x55AF6C`–`0x55B018`:
`_cellSpursWorkloadAttributeInitialize(attr=r1+0x80, rev=1, sdk=0x330000, pm=*(0x1C89E84), size=r25, data=r27+0x780, priority[8]={1×8}, minContention=1, …)` then `cellSpursAddWorkloadWithAttribute(spurs=*(r30+0x87C), &wid=r27+0x788, attr)`.
The table at va `0x1C89E80` holds `{0x1944680 = job_util_job_memcpy ELF (job kernel), 0x1945B80 = policy module, …}`. The **policy module is raw SPU code at va `0x1945B80`** (file `0x1935B80`, ~28 KB up to the ROPASPU record), with no header, immediately after the job_util ELF. Caveat: RPCS3's SPU cache has no blocks matching it at the standard policy-module LS address `0xA00`, so its load address and entry are still unverified.

**Was open:** EA's custom SPURS **policy module** (the code `cellSpursAddWorkloadWithAttribute` points at). The job kernel above runs under it, but the policy itself hasn't been pinned down. Next step: find the `AddWorkloadWithAttribute` call site in the PPU code and read its policy-module argument.

## Open questions for Phase 3

1. ~~Where do EA's SPU modules come from?~~ ~~Module header?~~ Both answered above. Remaining SPU work:
   - Lift position-independent modules with `--reloc` (`spu_overlay_register_region_reloc`) instead of at the one LS address RPCS3 happened to use.
   - Per-module `--code-end` for the 25 modules with data tails.
   - Lift the 2 real ELFs through `build_spu_workloads.py`.
   - Registration: the modules are DMA'd from fixed EBOOT addresses, so `lift_jobmods.py --engine-elf`-style "verified streamed region keyed by EA" is the likely fit. Confirm how EA's SPURS policy loads them (probably by EA → GUID).
2. HLE SPURS vs LLE `libsre.prx` from your firmware (RPCS3's `dev_flash`): decide before lifting SPU code.
3. 57,998 functions makes for a large lift: check generated-C size and clang-cl compile time early (split TUs).

## EA job manager protocol (reverse-engineered 2026-11-20, work in progress)

Addresses are from our runs; the layout is stable, the absolute EAs depend on allocation order.

**PPU side.**
- `func_009E4950(queue, item)` is a job-queue front end. It takes mutex `queue+0x118`. If `queue+0x124` is set it submits at once through `0x558ED0` (job manager). Otherwise it appends `item` to a pending list (`queue+0x24` head, `+0x28` tail, nodes from the pool at `queue+0x2C`) and pumps with `0x9E42E0` until that returns 0.
- The movie decode thread submits its VP6 frame job here, then waits on cond 37 (its own completion object, at decode-context `+0x10`).
- Completion signals that cond in `func_00A184F0`, reached only from the task body `func_00A17218`. That body's OPD (`0x1C2BF38`) has no static reference, so it is invoked through a run-time function pointer.

**Shared memory.**
- Job-slot list nodes (0x40 bytes) at `0x198F45C0`... (in our runs): `+0` state (`0x12` idle?, `0xC0A`, `0x6`, `0x8`, `0xC`), `+4` next, `+8` **assigned SPU key** (0 = unassigned), `+0xC` job record, `+0x10` `0x198FD380`, `+0x18` next record, `+0x1C` flags.
- Job records (0x80 bytes) at `0x198FC480`...: binary EA, entry (`0xB0`), sizes, and the job name inline (e.g. `ShaderPatchSPU`).
- Job-manager header at `0x198FD480`: counters, plus two SPU key lists (`0x1000`-`0x1004`, `0x2000`-`0x2004`).
- Per-SPU contexts (0x80 bytes) at `0x198FD580 + 0x80*i`. The SPU thread's `r3` points here, `+0x58` = key (`0x2000+i`), and they carry the kernel signature.

**SPU side** (job_util kernel, resident at the top of LS).
- The boot code at 0x90 DMAs the per-SPU context into LS 0.
- The main loop walks the node chain (GET 0x80 at `pc 0x3F808` into LS `0x3EF00`). It compares node `+8` with its key `r87` (set from the context at boot `0x1F4`), claims matching nodes atomically (`0x3F3D8`), fetches the job record and binary, and calls `bisl $r0, $r10` at `0x3FBBC` with entry from LS `0x3EFDC`.
- It reports to the PPU proxy through `sys_spu_thread_send_event` (`0x3FCE4`), which waits for the lv2 status in RdInMbox. The proxy (`0x55BD30`) replies with `sys_spu_thread_write_spu_mb`.

**Current blocker:** every node has `+8 = 0`, so no SPU ever claims a job. Next: trace `0x558ED0` (PPU submit into the slot list) to see where the SPU key should be written and why it is not.

### Update (later 2026-11-20): jobs run; the PPU continuation never does
- **Job records** (0x80 bytes, e.g. `0x198FC400`, `0x198FC580`): `+0` run/progress counter (SPUs bump it 1->4 while instances run); `+0x18` the **SPU binary EA** (`0x01A7AA80` = EAExpressionSPU, the movie decoder job) *or*, for a PPU continuation, a **PPU function OPD** (`0x01C2BF38` = the decoder completion task `func_00A17218`, written by `func_00558A78`); `+0x24` count; `+0x28` **dependent record** (decode job `0x198FC580` -> continuation `0x198FC400`).
- **Nodes:** the movie decode thread (`func_00559568`) pops a free node, sets `+8 = 0x01BEFFD8` (the SPU key; the same value sits at per-SPU context `+0x68`, so this is the kernel's `r87`), `+0xC` = record, `+0 = 0`. SPUs fetch these nodes (pc `0x3F808`/`0x3F714`) and claim them (`+8` -> 0).
- **SPU jobs complete:** spu1/2/3 fetch the decoder record at job start (pc `0x3F090`) and job end (pc `0x3F104`).
- **The continuation is never run on the PPU.** spu0 fetched the continuation record `0x198FC400` through the ordinary job-start path (pc `0x3F090`). No SPU ever raised `sys_spu_thread_send_event` (zero `WrOutIntrMbox`), so the PPU proxy (tid 12) never got a request. The kernel's flag-4 branch (`0x3FA68`) is a kernel swap (DMA 0xE80 bytes over LS 0x3F000 from EA r110), not a PPU handoff.
- **Open questions:** how EA routes a PPU-OPD record. Either a node key reserved for PPU workers, which tid 13 (the job manager's PPU thread, `func_005599CC`) services; or a record flag the SPU checks to forward via send_event. And why spu0 took one through the SPU path.
- **Next steps:** watch node `+8` values for the continuation's node (`PPU_WVAL=0x198FC400` finds who links it); disassemble tid 13's loop after its semaphore wait (`0x559CE0`+) for the PPU-job execution path (a `bcctrl` through record `+0x18`).
- **All nodes use one key (`0x01BEFFD8`).** The render thread submits about 2,000 render jobs in 35 s (records `0x198FC880`/`0x198FC900`), so the render job pipeline flows. The decoder job is linked by `func_00559568`. The continuation record `0x198FC400` is linked by `func_005593C4`, with the same key. The SPU therefore claims the PPU continuation like any job, and the kernel's job-run path must recognise a PPU record (record field, probably `+0x1C` type or `+0x18` being an OPD) and forward it to the PPU proxy via send_event. That forward never happens in our runs.
- **Next:** dump the continuation record (`NCAA_DUMP_RANGES=198FC400:80`) and compare with an SPU record. Then trace the kernel's job-run decision (`0x3F0C0` -> `0x3F748` -> `0x3FAC8`) for that record with `SPU_WATCHLSA` on the descriptor block, to see which branch it takes and why the send_event at `0x3FCC0` is never reached.
- **PPU continuations go to PPU workers, not SPUs** (traced 2026-11-20). The continuation record has `+0x1C = 0` (SPU jobs: 1 or 3), `+0x18` = the PPU OPD, `+0x2C` = the decode context, and a dependency count `+0x20` (up to 3, one per SPU decode job). The job manager's PPU thread (tid 13, `func_005599CC`) assigns it to a PPU worker via `0x55798C`. If the worker sleeps (flag `+0x21`), the submitter clears the flag and issues raw `sc 91` (= `sys_semaphore_destroy`) on the worker's semaphore `+0x28`. ps3recomp and RPCS3 both answer EBUSY while a thread waits, so the worker wakes on its 33 ms wait timeout instead; not a divergence.
- **Next session:** follow the worker after `0x55798C`. Does any PPU thread ever call the record's `+0x18` OPD (`0x01C2BF38`, i.e. `func_00A17218`)? Watch the dependency count `+0x20` reaching 0 (`PPU_WWATCH` on the record), and which thread runs PPU jobs (BCTRL ring for tid 13 / the "Render-Ant-Sim-Comp-Movie" PPU thread).

### Update: movie stalls on an audio job with no decoder (2026-11-20)
- The decoder's completion task `func_00A17218` **does** run: 4 times on tid 13 via `func_00557844`, i.e. 4 frames are decoded. The 5th frame's continuation (`0x198FC400`, `+0x20` = 1 pending dependency) never fires.
- The live job `0x198FC380` is type 1 (SPU) with **`+0x18` = 0 (no binary), size 0, entry 0**. Its `+0x70` descriptor holds `0x00558EE8` (a stale return address) and `0xAC44` (44100 Hz), so it is most likely the movie's **audio** job, built without a decoder binary. EA's audio decoders are the PIC SndPlayer/AudioCore plugins on the "Sound" SPU, and **that SPU faults early** (job kernel -> speex job overlay 211 -> interpreted plugin -> return to 0x2074 -> drain-resume at 0x230 -> stop). So the sound system never comes up, which plausibly starves the movie's audio job.
- Done so far: kernel boot-code lookups (0x80-0x230) dropped (`--drop-lookup 80:234 --keep 90`); fixed jobs and the EAExpression overlay lifted with `--return-entries`. The Sound SPU still stops at 0x2074.
