# Rendering scoreboard (docs/road-to-good.md M0).
#
#   scoreboard.ps1 [-Build] [-Scenes S1,S6] [-Baseline <summary.json>] [-SetBaseline]
#
# For every scripted scene in scenes.json: runs ncaa14 (run_game.bat) under RenderDoc with the
# scene's PAD_SCRIPT and RSX_CAP_RRC=1, so the F12 capture at frame <at> writes both an RPCS3
# .rrc of the frame and a RenderDoc .rdc of our rendering of it; replays the .rrc in the private
# 1x RPCS3 copy under RenderDoc; extracts both captures; diffs passes (diff_passes.py), then ranks
# the draws of the worst pass (diff_draws.py). Writes build\scoreboard\<date-time>\summary.md and
# prints regressions against the baseline (build\scoreboard\baseline.json by default).
#
# Environment (nothing user-specific is hard-coded):
#   NCAA14_DISC / NCAA14_GAME / NCAA_ELF   as for run_game.bat
#   NCAA_RPCS3_1X    rpcs3.exe used for replay   (default build\rpcs3ref\rpcs3_1x\rpcs3.exe)
#   RENDERDOC_DIR    RenderDoc install           (default C:\Program Files\RenderDoc)
#   NCAA_BUILD_CMD   command run by -Build       (default tools\build_game.bat)
param([switch]$Build, [string[]]$Scenes = @(), [string]$Baseline = '', [switch]$SetBaseline)
$ErrorActionPreference = 'Continue'
$T = $PSScriptRoot
$root = Split-Path -Parent (Split-Path -Parent $T)
$rd = if ($env:RENDERDOC_DIR) { $env:RENDERDOC_DIR } else { 'C:\Program Files\RenderDoc' }
$rpcs3 = if ($env:NCAA_RPCS3_1X) { $env:NCAA_RPCS3_1X } else { Join-Path $root 'build\rpcs3ref\rpcs3_1x\rpcs3.exe' }
$regsRef = Join-Path $root 'build\rpcs3ref\rpcs3_regs_ref.rrc.gz'
if (-not $env:NCAA14_DISC) { throw 'set NCAA14_DISC' }
if (-not (Test-Path $rpcs3)) { throw "no 1x RPCS3 at $rpcs3 (set NCAA_RPCS3_1X)" }
$sbRoot = Join-Path $root 'build\scoreboard'
$run = Join-Path $sbRoot (Get-Date -Format 'yyyy-MM-dd_HHmm')
New-Item -ItemType Directory -Force $run | Out-Null
if (-not $Baseline) { $Baseline = Join-Path $sbRoot 'baseline.json' }

if ($Build) {
    $cmd = if ($env:NCAA_BUILD_CMD) { $env:NCAA_BUILD_CMD } else { "`"$root\tools\build_game.bat`"" }
    & cmd.exe /c $cmd 2>&1 | Select-String ' error |error:|FAILED' | % Line
}

function Invoke-Ours($sc, $dir) {
    $env:NCAA_NO_SDL = '1'; $env:PAD_SCRIPT = $sc.pad; $env:RSX_CAP_KEY_AT = "$($sc.at)"
    Remove-Item Env:RSX_CAP_KEY_EVERY, Env:RSX_CAP, Env:RSX_CAP_MIN_DRAWS -EA SilentlyContinue
    $env:RSX_CAP_RRC = '1'; $env:RSX_CAP_DIR = $dir
    $env:NCAA_LAUNCHER = "`"$rd\renderdoccmd.exe`" capture"
    $p = Start-Process cmd.exe -ArgumentList '/c', "`"$root\tools\run_game.bat`"" -WorkingDirectory $root `
        -RedirectStandardOutput "$dir.out" -RedirectStandardError "$dir.err" -PassThru -WindowStyle Minimized
    # renderdoccmd starts the game and returns, so cmd.exe exits at once: wait on the game itself.
    $before = @(Get-Process ncaa14 -EA SilentlyContinue | % Id)
    $started = Get-Date; $deadline = $started.AddSeconds($sc.secs); $mine = @()
    while ((Get-Date) -lt $deadline) {
        Start-Sleep 5
        $now = @(Get-Process ncaa14 -EA SilentlyContinue | ? { $before -notcontains $_.Id })
        if ($now) { $mine = @($mine + ($now | % Id) | Select -Unique) }
        elseif ($mine -or ((Get-Date) - $started).TotalSeconds -gt 60) { break }   # exited or never started
    }
    $kids = $mine | % { Get-Process -Id $_ -EA SilentlyContinue }
    foreach ($k in $kids) { Stop-Process -Id $k.Id -Force -EA SilentlyContinue }
    Remove-Item Env:NCAA_LAUNCHER, Env:RSX_CAP_RRC, Env:PAD_SCRIPT, Env:RSX_CAP_KEY_AT -EA SilentlyContinue
}

function Invoke-Replay($frame, $out) {
    python "$T\rrc.py" fill "$frame\capture.rrc" $regsRef "$frame\capture_filled.rrc" | Out-Null
    $json = @{ exe = $rpcs3; out = $out; captures = @(20, 30); keys = @(); tail = 4
               args = "--no-gui --rsx-capture `"$frame\capture_filled.rrc`"" } | ConvertTo-Json
    $jf = Join-Path $out '..\replay.json'; Set-Content $jf $json; $env:RDREF_CFG = (Resolve-Path $jf)
    $p = Start-Process "$rd\qrenderdoc.exe" -ArgumentList '--python', "`"$T\capture_rpcs3.py`"" -PassThru
    if (-not $p.WaitForExit(180000)) { Stop-Process -Id $p.Id -Force }
}

function Invoke-Extract($rdc, $draws) {
    if ($draws -ne $null) { $env:RDREF_DRAWS = "$draws" } else { Remove-Item Env:RDREF_DRAWS -EA SilentlyContinue }
    $env:RDREF_RDC = $rdc
    $p = Start-Process "$rd\qrenderdoc.exe" -ArgumentList '--python', "`"$T\extract_rdc.py`"" -PassThru
    if (-not $p.WaitForExit(600000)) { Stop-Process -Id $p.Id -Force }
    Remove-Item Env:RDREF_DRAWS -EA SilentlyContinue
    return ($rdc -replace '\.rdc$', '_x')
}

$all = (Get-Content "$T\scenes.json" -Raw | ConvertFrom-Json).scenes
foreach ($sc in $all) {
    if ($Scenes.Count -and $Scenes -notcontains $sc.id) { continue }
    $sd = Join-Path $run "$($sc.id)_$($sc.name)"; New-Item -ItemType Directory -Force $sd | Out-Null
    if (-not $sc.pad) { Set-Content "$sd\status.txt" 'not scripted'; continue }
    "[$($sc.id)] capturing ours"
    Invoke-Ours $sc "$sd\ours"
    $frame = Get-ChildItem "$sd\ours" -Directory -Filter 'frame_*' -EA SilentlyContinue | Select -First 1
    $ours = if ($frame) { Get-ChildItem $frame.FullName -Filter 'ours_*.rdc' | Select -First 1 }
    if (-not $ours -or -not (Test-Path "$($frame.FullName)\capture.rrc")) { Set-Content "$sd\status.txt" 'no capture (route or crash; see ours.err)'; continue }
    "[$($sc.id)] replaying in RPCS3 1x"
    Invoke-Replay $frame.FullName "$sd\ref"
    $ref = Get-ChildItem "$sd\ref" -Filter 'rpcs3_*.rdc' -EA SilentlyContinue | Sort Name | Select -Last 1
    if (-not $ref) { Set-Content "$sd\status.txt" 'replay failed (see ref\capture_log.txt)'; continue }
    $ox = Invoke-Extract $ours.FullName $null; $rx = Invoke-Extract $ref.FullName $null
    python "$T\diff_passes.py" $ox $rx "$sd\diff" | Out-Null
    # rank the draws of the worst pass
    $worst = Select-String -Path "$sd\diff\report.txt" -Pattern '^\s+[\d.]+\s+ours pass (\d+)' | Select -First 1
    if ($worst) {
        $pi = [int]$worst.Matches[0].Groups[1].Value
        $ox = Invoke-Extract $ours.FullName $pi; $rx = Invoke-Extract $ref.FullName $pi
        python "$T\diff_draws.py" $ox $rx $pi "$sd\draws" 5 | Out-Null
    }
    Get-ChildItem "$sd\diff\side_by_side_*.png" | Sort Name | Select -Last 1 | Copy-Item -Destination "$sd\thumb.png"
}
python "$T\scoreboard.py" $run $Baseline
$rc = $LASTEXITCODE
$measured = @((Get-Content "$run\summary.json" -Raw | ConvertFrom-Json).scenes | ? { $_.backbuffer -ne $null }).Count
if ($measured -and ($SetBaseline -or -not (Test-Path $Baseline))) { Copy-Item "$run\summary.json" $Baseline; "baseline <- $run" }
exit $rc
