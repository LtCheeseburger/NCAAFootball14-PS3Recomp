@echo off
setlocal
rem Run ncaa14.exe. Disc is read from the RPCS3 disc folder (read-only use);
rem all writable state (/dev_hdd0: saves, cache) goes to the local, git-ignored run\dev_hdd0.
set "ROOT=%~dp0.."
rem A release package brings its own Python, and has ncaa14.exe and game.dll beside this folder.
if exist "%ROOT%\python\python.exe" set "PATH=%ROOT%\python;%PATH%"
if not defined NCAA_BUILD if exist "%ROOT%\ncaa14.exe" set "NCAA_BUILD=%ROOT%"
rem Base game: official v1.02 EBOOT decrypted to inputs\EBOOT.ELF, unmodified disc data.
rem NCAA14_DISC = your BLUS31159 disc folder (read-only). NCAA14_GAME (optional) = the
rem installed v1.02 update folder; it is mirrored into run\dev_hdd0 so nothing is written there.
rem Files that setup copied into game\ beside the program come first (tools\copy_game.py). A variable that is set already wins.
set "OWN=%ROOT%\game"
if not defined NCAA_ELF if exist "%OWN%\EBOOT.ELF" set "NCAA_ELF=%OWN%\EBOOT.ELF"
if not defined NCAA14_DISC if exist "%OWN%\disc\PS3_GAME\USRDIR" set "NCAA14_DISC=%OWN%\disc"
if not defined NCAA14_GAME if exist "%OWN%\dev_hdd0\game\BLUS31159\USRDIR" set "NCAA14_GAME=%OWN%\dev_hdd0\game\BLUS31159"
if not defined NCAA_ELF set "NCAA_ELF=%ROOT%\inputs\EBOOT.ELF"
if not defined NCAA14_DISC (echo Set NCAA14_DISC to your BLUS31159 disc folder & exit /b 1)
set "PS3_VFS_ROOT=%NCAA14_DISC%"
rem First start: check every input and name the bad file. It passes once, then stays out of the way.
rem Run python -I tools\check_setup.py yourself at any time. NCAA_SKIP_CHECK=1 starts regardless.
if not defined NCAA_SKIP_CHECK if not exist "%ROOT%\run\setup.json" python -I "%ROOT%\tools\check_setup.py" --run 1>&2 || exit /b 1
rem Which edition these files are, for the game's list of mods and the launcher: run\edition.txt.
python -I "%ROOT%\tools\check_setup.py" --edition 1>nul 2>nul
rem The update in game\ is a copy of our own: the game runs from it and may write there. The player's own folder gets a working copy in run\.
set "PS3_HDD0_ROOT=%ROOT%\run\dev_hdd0"
for %%g in ("%OWN%\dev_hdd0\game\BLUS31159") do for %%h in ("%NCAA14_GAME%") do if /i "%%~fg"=="%%~fh" set "PS3_HDD0_ROOT=%OWN%\dev_hdd0"
if defined NCAA14_GAME if "%PS3_HDD0_ROOT%"=="%ROOT%\run\dev_hdd0" if not exist "%ROOT%\run\dev_hdd0\game\BLUS31159\USRDIR" (echo First start: preparing the update folder. This can take a few minutes. 1>&2 & python -I "%ROOT%\tools\make_hdd0_view.py" 1>&2 || exit /b 1)
echo [run_game] PS3_VFS_ROOT=%PS3_VFS_ROOT% PS3_HDD0_ROOT=%PS3_HDD0_ROOT% 1>&2
rem /dev_hdd1 (the game's cache partition: xml/, tempxml/, Replays/) MUST be local too.
rem Unset, the runtime resolved it under PS3_VFS_ROOT -- i.e. inside the RPCS3 disc folder.
set "PS3_HDD1_ROOT=%ROOT%\run\dev_hdd1"
if not exist "%PS3_HDD1_ROOT%" mkdir "%PS3_HDD1_ROOT%"
rem Saves and trophies: one place for every release, so a new release folder, or an erased one, keeps them.
rem Saves of an older release (gamedata\ in its folder) are copied there once. The launcher does the same.
if defined PS3_GAMEDATA_ROOT goto saves_set
set "PS3_GAMEDATA_ROOT=%USERPROFILE%\Saved Games\NCAA Football 14 Recompiled"
if exist "%PS3_GAMEDATA_ROOT%\dev_hdd0" goto saves_set
if not exist "%ROOT%\gamedata\dev_hdd0" goto saves_set
robocopy "%ROOT%\gamedata" "%PS3_GAMEDATA_ROOT%" /E /XD dev_hdd0 /NFL /NDL /NJH /NJS /NP 1>&2
robocopy "%ROOT%\gamedata\dev_hdd0" "%PS3_GAMEDATA_ROOT%\dev_hdd0.part" /E /NFL /NDL /NJH /NJS /NP 1>&2
if not errorlevel 8 ren "%PS3_GAMEDATA_ROOT%\dev_hdd0.part" dev_hdd0
:saves_set
rem savedata_backup there keeps the last 10 versions of every save, and the last one of each of 14 days.
rem A deleted save moves to savedata_deleted. A damaged one gives way to its newest good version (patch 0074).
if not defined PS3_SAVEDATA_BACKUPS set "PS3_SAVEDATA_BACKUPS=10"
if not defined PS3_SAVEDATA_DAYS set "PS3_SAVEDATA_DAYS=14"
rem Crash, freeze (30 s without a frame) and lost graphics device reports (game/crash_report.cpp).
if not defined NCAA_REPORT_DIR set "NCAA_REPORT_DIR=%ROOT%\run\reports"
rem Performance log, one text file per start: run\perf (docs\perf-test.md). Nothing is sent anywhere. NCAA_PERF_LOG=0: off.
if not defined NCAA_PERF_DIR set "NCAA_PERF_DIR=%ROOT%\run\perf"
rem Mods: the folders in mods\ that mods\mods.txt switches on (game/mods.cpp). NCAA_MODS=0: none.
if not defined NCAA_MODS set "NCAA_MODS=%ROOT%\mods"
rem Where the game's own PC Settings screen reads and writes the two files of options below (game/options.cpp).
if not defined NCAA_OPTIONS set "NCAA_OPTIONS=%ROOT%\run"
set "PS3_TITLE=BLUS31159"
rem 1 is for the toolkit's other renderer, which this game never starts. It only sent every graphics command word
rem down a slow diagnostic path (5% of a heavy frame's graphics time) for the same picture.
if not defined RSX_LIVE_DRAW set "RSX_LIVE_DRAW=0"
rem A thread that has been waiting in back-to-back short sleeps for 3 ms gives its core back (patch 0060).
rem Fewer slow frames at scene cuts and 0.2 to 0.6 cores less (docs\cpu-threads.md). 0: never.
if not defined PS3_USLEEP_SPIN_US set "PS3_USLEEP_SPIN_US=3000"
rem Compiled guest pixel shaders are cached here (local, git-ignored; built from the
rem game's own shaders, so never commit or share it). The in-game material set took
rem minutes of D3DCompile per run without it.
if not defined RSX_FP_CACHE_DIR set "RSX_FP_CACHE_DIR=%ROOT%\run\shader_cache"
rem The pipelines the game needs, found by playing: numbers only. They are built during the intro and the menus from the
rem programs on your disc (game/shader_programs.cpp). The shader cache keeps the ones your own games add. RSX_PIPE_AHEAD=0: off.
if not defined NCAA_PIPELINES set "NCAA_PIPELINES=%ROOT%\tools\pipelines.txt"
rem The in-game final composite (HUD + tone-mapped scene -> display, fp 0x0CF5FC01)
rem arrives with colour mask 0 and the screen stayed black; until the mask state is
rem understood, a display draw with mask 0 writes all channels (patch 0010).
if not defined NCAA_DISPLAY_CMASK set "NCAA_DISPLAY_CMASK=1"
rem NCAA renders each frame into a 1280x720 offscreen surface (0xE560000) and then
rem composites it into the display buffer with one draw. That works now that a texture
rem which is an offscreen RT binds the RT (D3D12 backend). RT_DISPLAY_BY_SIZE (treat any
rem 1280x720 surface as the backbuffer) split every frame at that surface's clear and
rem showed ~5 of ~26 draws, so it is opt-in: NCAA_RT_BY_SIZE=1.
if defined NCAA_RT_BY_SIZE set "RT_DISPLAY_BY_SIZE=1"
rem Picture options (docs\picture-options.md): NAME=VALUE lines the launcher's Picture screen writes. No file: the original
rem PS3 picture. A variable that is set already wins over the file. NCAA_PICTURE=0 leaves the file alone.
if "%NCAA_PICTURE%"=="0" goto picture_set
if not exist "%NCAA_OPTIONS%\picture.txt" goto picture_set
for /f "usebackq tokens=1,2 delims== " %%a in ("%NCAA_OPTIONS%\picture.txt") do for %%n in (RSX_SCALE RSX_ASPECT RSX_FULLSCREEN RSX_UPSCALE RSX_AA RSX_ANISO RSX_SHARPEN RSX_SHADOWS RSX_AO RSX_VOLUMETRIC RSX_GRASS RSX_BLOOM RSX_GLARE RSX_DOF RSX_BRIGHTNESS RSX_CONTRAST RSX_SATURATION RSX_HDR RSX_HDR_WHITE RSX_HDR_PEAK RSX_FPS) do if "%%a"=="%%n" if not defined %%n set "%%n=%%b"
:picture_set
rem Performance options (docs\older-pcs.md): NAME=VALUE lines the launcher's Performance screen writes. No file: the game as it is.
rem A variable that is set already wins over the file. NCAA_PERFORMANCE=0 leaves the file alone.
rem NCAA_PLAY_FPS=30: plays at a steady 30, as cutscenes are; auto: only once this PC keeps missing 60. NCAA_PRIORITY=high: ahead of other programs.
if "%NCAA_PERFORMANCE%"=="0" goto performance_set
if not exist "%NCAA_OPTIONS%\performance.txt" goto performance_set
for /f "usebackq tokens=1,2 delims== " %%a in ("%NCAA_OPTIONS%\performance.txt") do for %%n in (NCAA_PLAY_FPS NCAA_PRIORITY) do if "%%a"=="%%n" if not defined %%n set "%%n=%%b"
:performance_set
rem After the intro NCAA moves its command stream into a main-memory ring whose
rem segments are never linked by JUMPs (patch 0007): continue the walker at each new
rem segment's begin. And publish fences faster than the 200us default (~6600/s).
if not defined GCM_WINDOW_HANDOFF set "GCM_WINDOW_HANDOFF=1"
rem NCAA builds each frontend frame in its own context, ends it with RETURN and calls
rem cellGcmSetDefaultCommandBuffer to go back to the default ring. Without the repoint
rem every later frame stayed in the 0x24000-byte frontend arena and overran it (the
rem post-intro deadlock). "keep" = repoint without rewinding the default ring (patch 0007).
if not defined GCM_DEFAULT_CTX_REPOINT set "GCM_DEFAULT_CTX_REPOINT=keep"
if not defined GCM_REF_PACE_US set "GCM_REF_PACE_US=5"
rem NCAA 14 always patches its self-JUMP parks, but a hitch (a load between
rem plays) can delay the patch past the runtime's 50 ms grace; the forced
rem "jump-park" resync then skipped commands the game waits on and it froze.
if not defined GCM_PARK_GRACE_MS set "GCM_PARK_GRACE_MS=1000"
rem The game ends each frame with a GPU wait that its vblank handler releases: two
rem vblanks in gameplay, so 30 FPS. Honour it, but for 250 ms at most (its longest
rem interval is 100 ms). GCM_SEMA_ACQUIRE=0 removes the frame limit.
if not defined GCM_SEMA_ACQUIRE set "GCM_SEMA_ACQUIRE=1"
if not defined GCM_SEMA_ACQUIRE_MS set "GCM_SEMA_ACQUIRE_MS=250"
rem Menus ask for VSYNC flips (60 Hz). The game's own limiter is set to 65, so without
rem this they rendered at 65 FPS beside a 60 Hz update. GCM_FLIP_VSYNC=0 removes the hold.
if not defined GCM_FLIP_VSYNC set "GCM_FLIP_VSYNC=1"
rem The game moves its command buffer through ring segments itself. The runtime could see
rem a switch half done, take it for an overrun and rewind the ring: the game then froze.
if not defined GCM_TITLE_RECYCLE set "GCM_TITLE_RECYCLE=0"
rem F12 in the game window captures one whole frame, every GPU batch (manifest, render
rem targets, textures, shaders) to build\rsxcap\frame_NNN\frame_KK (patch 0024). Numbering
rem continues past existing folders. RSX_CAP_KEY_AT=<frame> triggers it from a script; RSX_CAP_KEY_EVERY=<n> repeats it.
if not defined RSX_CAP_DIR set "RSX_CAP_DIR=%ROOT%\build\rsxcap"
if not exist "%RSX_CAP_DIR%" mkdir "%RSX_CAP_DIR%"
if not defined RSX_CAP_TEX set "RSX_CAP_TEX=1"
if not defined RSX_CAP_HLSL set "RSX_CAP_HLSL=1"
set "PS3_MAIN_STACK_LV2=1"
rem Keep redirected runs quiet too. NCAA_DEBUG_LOG=1 restores live diagnostics.
if not defined PS3_VERBOSE set "PS3_VERBOSE=0"
if not defined PS3_STDIO_UNBUFFERED set "PS3_STDIO_UNBUFFERED=0"
if "%NCAA_DEBUG_LOG%"=="1" (
    set "PS3_VERBOSE=1"
    set "PS3_STDIO_UNBUFFERED=1"
)
rem EA's position-independent SPU modules (audio/animation plugins) are not lifted
rem relocatably yet; interpret them when the job kernel branches into them.
set "SPU_INTERP_UNLIFTED=1"
rem Each transfer of an SPU looked its engine up under a lock: 8%% of the time of the thread that mixes the sound.
if not defined SPU_MFC_LOOKUP_CACHE set "SPU_MFC_LOOKUP_CACHE=1"
echo [run_game] ELF=%NCAA_ELF% 1>&2
if not defined NCAA_BUILD set "NCAA_BUILD=%ROOT%\build\game"
rem NCAA_LAUNCHER runs the game through another program, e.g. under RenderDoc:
rem   set NCAA_LAUNCHER="C:\Program Files\RenderDoc\renderdoccmd.exe" capture
rem (then F12 also writes a RenderDoc capture of that frame; see tools/rpcs3ref).
rem On the same line, because cmd reads on after the game ends: a script updated meanwhile started the game again.
rem 75: the game's menus ask for a new start (game/menus.cpp). This script then runs again from its beginning, with the
rem variables as they were before it, so that changed mods and settings count.
%NCAA_LAUNCHER% "%NCAA_BUILD%\ncaa14.exe" "%NCAA_ELF%" %* & (if errorlevel 75 if not errorlevel 76 endlocal & "%~f0" %*) & call exit /b %%errorlevel%%
