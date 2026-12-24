# Connecting CPU profiles, SPU code and frame waits

## Reproduce the reports

Run from the repository root. A fresh atlas includes the SPU operation index. On an older database run index-spu and refresh before querying. The CPU profile inputs below are local, historical evidence. The profile command also accepts a completed PS3_FTRACE text file.

```powershell
python tools/function_map.py index-spu
python tools/function_map.py refresh
python tools/function_map.py show 3F920 --module job_util_job_memcpy
python tools/function_map.py op wrch:MFC_Cmd --module job_util_job_memcpy
python tools/function_map.py op local_backedge --limit 10
$p = 'build/evidence-2026-12-15/perf'
python tools/profile_atlas.py "$p/prof_game1.json" "$p/prof_game2.json" "$p/prof_flyover.json" --json build/atlas-cpu.json
```

## What spent CPU time

The saved CPU profiles predate the current vertex optimization. The table counts sampled instruction pointers across threads. These are not calls, milliseconds, percentages of one thread or current-build benchmarks.

| Sampled generated symbol | Flyover | Game 1 | Game 2 |
|---|---:|---:|---:|
| job_util_job_memcpy at 3F920 | 720 | 794 | 610 |
| job_util_job_memcpy at 3F958 | 276 | 276 | 229 |
| PPU at 005C5D90 | 35 | 62 | 41 |

Five different host threads hit each of the two SPU blocks in every capture. Game 1 accumulated approximately ten CPU seconds per busy worker during a 10.625 second sample. The sampled PC can also be in a shared helper such as mfc_for. It would be incorrect to charge every shared helper sample to a specific caller. The atlas joins exact symbol names and leaves host samples in the per-thread report.

### SPU queue scan

The module name job_util_job_memcpy is an image identifier. Treating every sample in this image as a memory copy would miss the queue scan. The local-store addresses below belong to that image.

1. **3F8F4** starts the cursor at r124, computes its end from r109, initializes the candidate to zero and its score to all ones.
2. **3F920** reads the local-store entry, aligns it with a byte rotation, checks a sentinel and a mask, and compares candidate scores as unsigned words. Both rejection and selection paths lead to 3F958.
3. **3F958** advances by eight bytes. At the end a zero candidate returns via r79. A selected candidate goes through 3F3D8 and 3F3E8.
4. **3F3D8** separates a 128-byte line address and the offset within it. **3F3E8** reserves that line using GETLLAR (D0), checks the expected doubleword, prepares the replacement, then conditionally writes with PUTLLC (B4). A failed conditional write repeats the reservation. A mismatch returns without updating the line.

This distinction matters for the lower-core-count target. Sleeping inside the score loop could delay a valid job. Sleeping on a failed conditional write could delay a worker that lost a race. The next experiment should count empty returns, successful selections and failed conditional stores separately. Establish the producer notification path before adding any blocking wait. An empty scan alone does not prove the next scan will also be empty.

The static operation index counts 1,781 generated MFC command write sites across 937 bodies and 1,066 tag-status reads across 702 bodies. It finds 5,802 backward jumps to local labels in 3,526 bodies. Transfers across functions use the separate edge table. For example, the 3F958 to 3F920 loop is a cross-function transfer. Inline counts can include overlapping code and do not measure execution frequency.

### PPU polling

005C5EC8 calls 005C5D90. The latter retries 64-bit conditional stores, dispatches through slot +18 at 005C5E10 and reads system time at 005C5E20. The separate menu trace associates that indirect call with 014639F4, which checks whether a reserved signed word at object+28 is positive. No gameplay trace has yet established that every invocation uses the same target. The runtime reservation implementation also coordinates SPU line invalidation. A raw host compare-exchange alone does not establish equivalent semantics.

## Capturing another run

Use PowerShell 7 with NCAA14_DISC and NCAA_BUILD set to the desired folders. Pick a fresh name. The harness runs the game muted, writes to the normal local game cache, sends scripted controller inputs and closes the child it started after the time limit. It may force-close that test child if it does not respond. DryRun only validates settings. Timeline adds instrumentation and is for diagnosis.

```powershell
./tools/measure_exhibition.ps1 -Name trialA -Timeline -DryRun
./tools/measure_exhibition.ps1 -Name trialA -Timeline
python tools/exhibition_report.py build/trialA
python tools/profile_atlas.py build/trialA.trace --json build/trialA-report.json
```

The script sets the 1,200-draw threshold to establish a relative input anchor and places the capture trigger beyond the intended test duration. The report checks the relative button sequence and groups frame intervals by guest flip ranges. Neither the draw threshold nor a completed input sequence proves the scene. Verify the scene independently. Use separate runs without Timeline for performance comparisons.

The frame log clock is absolute QueryPerformanceCounter time in milliseconds. PS3_FTRACE records microseconds relative to the first hook. Do not directly join those clocks. Trace groups clip spans to the requested interval. Merged sleep runs include gaps and may straddle capture boundaries. Their call counts apply to the original runs. Spans can overlap across threads and nested operations. Dropped records, an incomplete file or missing trace data restrict what can be concluded. The consumer reports label offset and expected value, which can be reused by different producers. Identifying the producer requires matching command submission evidence.

## First corrected exhibition attempt

The local pacing57 run used perf55 with GCM_PARK_GRACE_MS=1000, a 420-second budget and the timeline enabled from 170 to 395 seconds. The game logged ten absolute presses through flip 7800. It never reported the draw threshold, so it never reached the relative inputs. The last presentation heartbeat reported 8,375 presents. The last complete frame CSV row had flip 8,224. These logs buffer differently. Only 130.086 seconds of complete frame intervals were available. The 289.914 remaining seconds include startup, shutdown and missing frame records. Do not report an FPS average for that interval.

The graphics FIFO reader logged a jump-park resync from 00101830 to 00175D10 and reported recovering three label writes and zero fences. The resync preceded a period of no further presentation heartbeats. The timeline started after that event. It cannot tell whether the resync caused the stall or was a symptom.

The 225-second timeline contains 175,281 records with zero recorded drops. It has 148,047 syscall spans, 13,709 import spans and 13,525 merged sleep runs. No completed semaphore wait or drain spans appear. This does not rule out a wait already outstanding, a missing hook, or an earlier GPU dependency.

Guest thread 21, FGGameRender, has a merged sleep run covering the entire window. The run includes 5,264,174 calls before clipping. Its LR 00558FB8 belongs to a branch to a register-save helper. Guest syscall instructions leave LR unchanged, so the helper must not be blamed for the sleep. The surrounding 00558FB0 path issues syscall 141 with a requested 50 microseconds at 00559040. The caller 0055915C invokes that path at 00559340 and repeats when it returns nonzero. Multiple generated owners share the prologue. The timeline cannot identify which of the 37 static outer call sites was active. FGGameCore also has a merged sleep run at LR 0040AF14, associated with a call to 0068F508.

Next, capture a window spanning flips 7800 through 9000, log the live park word before and after the grace interval and distinguish FIFO producer progress from a stale write head. Compare the 1,000 ms grace with a longer experimental value using the same script. A single successful load would not justify changing the default.
