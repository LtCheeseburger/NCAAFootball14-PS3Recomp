# Inputs (BLUS31159)

This project ships **no game data**. You need your own legally obtained copy of
NCAA Football 14 (BLUS31159) and its official v1.02 title update. Everything game-derived
(`inputs/`, `build/`, `run/`, captures, saves) is git-ignored.

## PARAM.SFO

| Where | CATEGORY | APP_VER | VERSION | PS3_SYSTEM_VER |
|---|---|---|---|---|
| Disc `PS3_GAME\PARAM.SFO` | DG (disc game) | 01.00 | 01.00 | 04.41 |
| Update `PARAM.SFO` | GD (patch) | **01.02** | 01.00 | 04.20 |

v1.02 is the latest official title update.

## Executables (SHA-256)

| File | Size | SHA-256 | Format |
|---|---|---|---|
| Disc `PS3_GAME\USRDIR\EBOOT.BIN` (v1.00) | 12,985,984 | `27fb330ac0134ed94ae3a7eb4f0096fc398e8752ed6d23ee41b32aa3cefe117a` | SELF, self_type 4 (APP), key rev 0x1C |
| Update `USRDIR\EBOOT.BIN` (v1.02) | 12,971,120 | `5b7c8350b12d45f78e3a419e3e2f7ed587406412a4a45d334e1faca39c441ddb` | SELF, self_type 8 (NPDRM), key rev 0x1C |

> **Open since January 1, 2027: our reference is not EA's file.** The v1.02 update from Sony (`UP0006-BLUS31159_00-NCAAFOOTBALL1400-A0102-V0100`)
> holds an `EBOOT.BIN` of 30,080,000 bytes (SHA-256 `c5843784ee05...`). It decrypts to a program of the same size as ours with
> another SHA-256, `741bef3cacbdcf63f8f13f3b5ee7f6fc7bd455748fef229b91cd8852e664b0e3`. The two differ in 58 bytes: texts (ours says CFP and
> NY6 where EA's says BCS) and two SDK numbers, no code. So the files below came from a modded copy, and `tools/check_setup.py`
> refuses the program of a player who has the original game and the real update.

## Pinned binary

The recomp is built against **the official v1.02 EBOOT**, decrypted to `inputs/EBOOT.ELF`:

- 30,077,256 bytes, SHA-256 **`7e91ba62d99f61e5da2aa05c3cd8879ad85ceaf5d464e3c42cf082fc238ca2ec`**
- NPD header: free license (type 3), content ID `UP0006-BLUS31159_00-NCAAFOOTBALL1400`, so no RAP is needed.
- Layout: entry/OPD `0x1BD0E48`; LOAD RX `0x10000` (29,042,408 B); LOAD RW `0x1BD0000`
  (filesz 962,916, memsz 1,642,824); three empty LOAD placeholders; TLS `0x1C6DCBC`;
  PROC_PARAM `0x1BC2680`; PRX_PARAM `0x1BC26A8`.

### Decrypting it yourself

This repo does not handle keys. Use RPCS3:

1. Copy the v1.02 update's `USRDIR\EBOOT.BIN` to `inputs\EBOOT_v102.BIN` (don't decrypt in place; RPCS3 writes next to the input).
2. RPCS3 → **Utilities → Decrypt PS3 Binaries**, select that file.
3. Rename the resulting `inputs\EBOOT_v102.elf` to `inputs\EBOOT.ELF` and check its SHA-256 matches the one above.

An update that was signed again for modified consoles gives a file with one other byte: the SDK number at file offset
`0x1BB268C` (`00340001` instead of `00330001`, SHA-256 `144dee9040da9cb1e8337844fbb685a0f06e560b8fee8d9ba1eac87b9e300c1c`
for the copy we have seen). The code is the same and nothing reads that number, so `tools/check_setup.py` accepts it.
A program that a gameplay mod changed is refused.

Disc data must be **unmodified**; `python -I tools/inventory.py` hashes your folders
(`NCAA14_DISC`, `NCAA14_GAME` env vars).
