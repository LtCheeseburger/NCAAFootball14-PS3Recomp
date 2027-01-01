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
| Update `USRDIR\EBOOT.BIN` (v1.02) | 30,080,000 | `c5843784ee057f9c0073b72a1f956b3431dcd2c3effc08e36ab4b693b3a7806d` | SELF, self_type 8 (NPDRM), key rev 0x1C |

The update is Sony's package `UP0006-BLUS31159_00-NCAAFOOTBALL1400-A0102-V0100-PE.pkg` (520,005,472 bytes). [Sony's server](http://b0.ww.np.dl.playstation.net/tppkg/np/BLUS31159/BLUS31159_T26/46d7aad2dfe4b588/UP0006-BLUS31159_00-NCAAFOOTBALL1400-A0102-V0100-PE.pkg) still
has it, checked on January 1, 2027. The SHA-1 of everything but its last 32 bytes is `f9ab2b99dfba5f0698b350233694b8944bfd31ab`, as Sony's list of updates says. Until January 1, 2027 this page named
another `EBOOT.BIN` (12,971,120 bytes, `5b7c8350b12d...`) as the official one: that was a copy with the changes of College
Football Revamped, and setup refused the real one.

## Pinned binary

The recomp is built against **the official v1.02 EBOOT**, decrypted to `inputs/EBOOT.ELF`:

- 30,077,256 bytes, SHA-256 **`741bef3cacbdcf63f8f13f3b5ee7f6fc7bd455748fef229b91cd8852e664b0e3`**
- NPD header: free license (type 3), content ID `UP0006-BLUS31159_00-NCAAFOOTBALL1400`, so no RAP is needed.
- Layout: entry/OPD `0x1BD0E48`; LOAD RX `0x10000` (29,042,408 B); LOAD RW `0x1BD0000`
  (filesz 962,916, memsz 1,642,824); three empty LOAD placeholders; TLS `0x1C6DCBC`;
  PROC_PARAM `0x1BC2680`; PRX_PARAM `0x1BC26A8`.

### Decrypting it yourself

This repo does not handle keys. Use RPCS3:

1. Copy the v1.02 update's `USRDIR\EBOOT.BIN` to `inputs\EBOOT_v102.BIN` (don't decrypt in place; RPCS3 writes next to the input).
2. RPCS3 → **Utilities → Decrypt PS3 Binaries**, select that file.
3. Rename the resulting `inputs\EBOOT_v102.elf` to `inputs\EBOOT.ELF` and check its SHA-256 matches the one above.

`tools/check_setup.py` also accepts the same program with changes in these places, because the code is the same:

| File offset | What | EA's | Others seen |
|---|---|---|---|
| `0x1BB268C`, `0x1BB26B4` | SDK numbers, which nothing reads | `00420001` | `00330001`, `00340001` (signed again for modified consoles) |
| ten texts between `0x16E9DE4` and `0x1750F44` | words on the screen | BCS, BCS Bowl, BCS Rankings, Media, End of 1st Quarter, AVERAGE ATTENDANCE | CFP, NY6 Bowl, CFP Rankings, AP, End of 1st QTR, AVG ATTENDANCE (College Football Revamped) |

`ELF_TEXTS` and `ELF_SDK` in that file list them. The copy this project was built with until then (SHA-256 `7e91ba62d99f...`)
is one of these. A program with any other change is refused.

Disc data must be **unmodified**; `python -I tools/inventory.py` hashes your folders
(`NCAA14_DISC`, `NCAA14_GAME` env vars).
