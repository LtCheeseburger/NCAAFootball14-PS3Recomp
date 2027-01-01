# Rendering scoreboard (docs/history/road-to-good.md M0).
#
#   scoreboard.ps1 [-Build] [-Scenes S1,S6] [-Baseline <summary.json>] [-SetBaseline]
#
# For every scripted scene in scenes.json (scenes on one route share a run): runs ncaa14 (run_game.bat) under RenderDoc with the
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

function Invoke-Ours($route, [uint32[]]$at, $dir) {
    # One game run for every scene on this route: F12 at each flip (or frame) in $at.
    $env:NCAA_NO_SDL = '1'; $env:PAD_SCRIPT = $route.pad
    Remove-Item Env:RSX_CAP_KEY_AT, Env:RSX_CAP_KEY_AFTER, Env:RSX_CAP_ANCHOR_FLIP -EA SilentlyContinue
    if ($route.anchorDraws) {
        $env:RSX_CAP_KEY_AFTER = "$($route.anchorDraws):$($at -join ',')"
    } else { $env:RSX_CAP_KEY_AT = ($at -join ',') }
    Remove-Item Env:RSX_CAP_KEY_EVERY, Env:RSX_CAP, Env:RSX_CAP_MIN_DRAWS, Env:PAD_CLOCK, Env:RSX_CAP_KEY_CLOCK -EA SilentlyContinue
    if ($route.clock -eq 'flips') { $env:PAD_CLOCK = 'flips'; $env:RSX_CAP_KEY_CLOCK = 'flips' }
    $count = $at.Count
    $env:RSX_CAP_RRC = '1'; $env:RSX_CAP_DIR = $dir
    $env:NCAA_LAUNCHER = "`"$rd\renderdoccmd.exe`" capture"
    $buildDir = if ($env:NCAA_BUILD) { $env:NCAA_BUILD } else { Join-Path $root "build\game" }
    $gameExe = [IO.Path]::GetFullPath((Join-Path $buildDir "ncaa14.exe"))
    $before = @(Get-Process ncaa14 -EA SilentlyContinue | % Id)
    $p = Start-Process cmd.exe -ArgumentList '/c', "`"$root\tools\run_game.bat`"" -WorkingDirectory $root `
        -RedirectStandardOutput "$dir.out" -RedirectStandardError "$dir.err" -PassThru -WindowStyle Minimized
    # renderdoccmd starts the game and returns, so cmd.exe exits at once: wait on the game itself.

    $started = Get-Date; $deadline = $started.AddSeconds($route.secs); $mine = @()
    while ((Get-Date) -lt $deadline) {
        Start-Sleep 5
        $now = @(Get-Process ncaa14 -EA SilentlyContinue | ? { $before -notcontains $_.Id -and $_.Path -eq $gameExe })
        if ($now) { $mine = @($mine + ($now | % Id) | Select -Unique) }
        elseif ($mine -or ((Get-Date) - $started).TotalSeconds -gt 60) { break }   # exited or never started
        $done = @(Get-ChildItem $dir -Directory -Filter 'frame_*' -EA SilentlyContinue | ? { Test-Path "$($_.FullName)\capture.rrc.written" }).Count
        if ($done -ge $count) { break }
        if ([int]((Get-Date) - $started).TotalSeconds % 60 -lt 5) { "  $([int]((Get-Date) - $started).TotalSeconds)s game=$($mine -join ',') captures=$done/$count" }
    }
    "  wait loop done after $([int]((Get-Date) - $started).TotalSeconds)s"
    Start-Sleep 15   # let RenderDoc finish writing the last .rdc
    $kids = $mine | % { Get-Process -Id $_ -EA SilentlyContinue }
    foreach ($k in $kids) { Stop-Process -Id $k.Id -Force -EA SilentlyContinue }
    Remove-Item Env:NCAA_LAUNCHER, Env:RSX_CAP_RRC, Env:PAD_SCRIPT, Env:RSX_CAP_KEY_AT, Env:RSX_CAP_KEY_AFTER, Env:RSX_CAP_KEY_EVERY, Env:PAD_CLOCK, Env:RSX_CAP_KEY_CLOCK -EA SilentlyContinue
}

function Invoke-Replay($frame, $out) {
    if (-not (Test-Path "$frame\capture_filled.rrc")) { python "$T\rrc.py" fill "$frame\capture.rrc" $regsRef "$frame\capture_filled.rrc" | Out-Null }
    # Long in-game frames need a later trigger (RDREF_REPLAY_CAPS=40,65 RDREF_REPLAY_TAIL=20).
    $capsR = if ($env:RDREF_REPLAY_CAPS) { @($env:RDREF_REPLAY_CAPS -split ',' | % { [int]$_ }) } else { @(20, 30) }
    $tailR = if ($env:RDREF_REPLAY_TAIL) { [int]$env:RDREF_REPLAY_TAIL } else { 4 }
    $json = @{ exe = $rpcs3; out = $out; captures = $capsR; keys = @(); tail = $tailR
               args = "--no-gui --rsx-capture `"$frame\capture_filled.rrc`"" } | ConvertTo-Json
    $jf = Join-Path $out '..\replay.json'; Set-Content $jf $json; $env:RDREF_CFG = (Resolve-Path $jf)
    $p = Start-Process "$rd\qrenderdoc.exe" -ArgumentList '--python', "`"$T\capture_rpcs3.py`"" -PassThru
    $waitMs = 1000 * ([int](($capsR | Measure-Object -Maximum).Maximum) + $tailR + 150)
    if (-not $p.WaitForExit($waitMs)) { Stop-Process -Id $p.Id -Force }
}

function Get-DisplayCandidate($dir) {
    $path = Join-Path $dir 'passes.json'
    if (!(Test-Path $path)) { return }
    $last = (Get-Content $path -Raw | ConvertFrom-Json).passes | Select-Object -Last 1
    # The private 1x reference and the native runner finish on 8-bit colour.
    # An interrupted replay can end on a full-size FP16 scene instead.
    if ($last.png -and $last.fmt -match '^[RB]8G8[BR]8A8_UNORM' -and
        (Test-Path (Join-Path $dir $last.png))) { return $last }
}

function Invoke-Extract($rdc, $draws) {
    if ($draws -ne $null) { $env:RDREF_DRAWS = "$draws" } else { Remove-Item Env:RDREF_DRAWS -EA SilentlyContinue }
    $env:RDREF_RDC = $rdc
    $p = Start-Process "$rd\qrenderdoc.exe" -ArgumentList '--python', "`"$T\extract_rdc.py`"" -PassThru
    if (-not $p.WaitForExit(600000)) { Stop-Process -Id $p.Id -Force }
    Remove-Item Env:RDREF_DRAWS -EA SilentlyContinue
    return ($rdc -replace '\.rdc$', '_x')
}

$cfg = Get-Content "$T\scenes.json" -Raw | ConvertFrom-Json
$want = @($cfg.scenes | ? { -not $Scenes.Count -or $Scenes -contains $_.id })
# capture flips per scene, then one run per route with the sorted union
$caps = @{}
foreach ($sc in $want) {
    $n = if ($sc.every) { [int]$sc.count } else { 1 }
    $caps[$sc.id] = @(0..($n - 1) | % { [uint32]($sc.at + $_ * [int]$sc.every) })
}
$runDir = @{}; $order = @{}
foreach ($rn in @($want | % route | Select -Unique)) {
    $route = $cfg.routes.$rn
    $list = @($want | ? route -eq $rn | % { $caps[$_.id] } | Sort-Object -Unique)
    $rd_ = Join-Path $run "route_$rn"; New-Item -ItemType Directory -Force $rd_ | Out-Null
    "[route $rn] capturing ours at $($list -join ',')"
    Invoke-Ours $route $list "$rd_\ours"
    $runDir[$rn] = "$rd_\ours"; $order[$rn] = $list
}
foreach ($sc in $want) {
    $sd = Join-Path $run "$($sc.id)_$($sc.name)"; New-Item -ItemType Directory -Force $sd | Out-Null
    # captures are numbered frame_100.. in trigger order, i.e. in the sorted list's order
    $dirs = @(Get-ChildItem $runDir[$sc.route] -Directory -Filter 'frame_*' -EA SilentlyContinue | Sort Name)
    $mineIdx = @($caps[$sc.id] | % { [array]::IndexOf($order[$sc.route], $_) })
    # first complete capture whose final backbuffer is not black
    # (rsxcap's backbuffer.bmp reads back black for some in-game 3D frames that do draw;
    # the RenderDoc capture is what gets scored, so then take the capture with the most draws)
    $frame = $null; $ours = $null; $best = $null; $bestN = -1
    foreach ($f in @($mineIdx | ? { $_ -lt $dirs.Count } | % { $dirs[$_] })) {
        $o = Get-ChildItem $f.FullName -Filter 'ours_*.rdc' | Select -First 1
        $bb = Get-ChildItem $f.FullName -Recurse -Filter 'backbuffer.bmp' | Sort FullName | Select -Last 1
        if (-not $o -or -not $bb -or -not (Test-Path "$($f.FullName)\capture.rrc")) { continue }
        $m = Select-String -Path (Join-Path $bb.DirectoryName 'manifest.txt') -Pattern 'draws=(\d+)' | Select -First 1
        $nd = if ($m) { [int]$m.Matches[0].Groups[1].Value } else { 0 }
        if ($nd -gt $bestN) { $bestN = $nd; $best = @($f, $o) }
        $mean = python -c "from PIL import Image,ImageStat;print(sum(ImageStat.Stat(Image.open(r'$($bb.FullName)').convert('L')).mean))"
        if ([double]$mean -gt 8) { $frame = $f; $ours = $o; Set-Content "$sd\picked.txt" "$($f.Name) mean $mean"; break }
    }
    if (-not $ours -and $best -and $bestN -gt 50) {
        $frame, $ours = $best; Set-Content "$sd\picked.txt" "$($frame.Name) draws $bestN (backbuffer.bmp black)"
    }
    if (-not $ours -or -not (Test-Path "$($frame.FullName)\capture.rrc")) { Set-Content "$sd\status.txt" "no capture (route or crash; see $($runDir[$sc.route]).err)"; continue }
    "[$($sc.id)] replaying in RPCS3 1x"
    Invoke-Replay $frame.FullName "$sd\ref"
    $ox = Invoke-Extract $ours.FullName $null
    $display = Get-DisplayCandidate $ox
    if (!$display) { Set-Content "$sd\status.txt" 'missing native display pass'; continue }
    $ref = $null
    foreach ($candidate in (Get-ChildItem "$sd\ref" -Filter 'rpcs3_*.rdc' -EA SilentlyContinue | Sort-Object Name -Descending)) {
        $rx = Invoke-Extract $candidate.FullName $null
        $last = Get-DisplayCandidate $rx
        if ($last -and $last.w -eq $display.w -and $last.h -eq $display.h) {
            $ref = $candidate
            Add-Content "$sd\picked.txt" "reference $($ref.Name)"
            break
        }
    }
    if (!$ref) { Set-Content "$sd\status.txt" 'no matching final colour target (see ref\capture_log.txt)'; continue }
    python "$T\diff_passes.py" $ox $rx "$sd\diff" | Out-Null
    # rank the draws of the worst pass
    $worst = Select-String -Path "$sd\diff\report.txt" -Pattern '^\s+[\d.]+\s+ours pass (\d+) .*vs rpcs3 pass (\d+)' | Select -First 1
    if ($worst) {
        $pi = [int]$worst.Matches[0].Groups[1].Value; $ri = [int]$worst.Matches[0].Groups[2].Value
        $ox = Invoke-Extract $ours.FullName $pi; $rx = Invoke-Extract $ref.FullName $ri
        python "$T\diff_draws.py" $ox $rx $pi "$sd\draws" 5 $ri | Out-Null
    }
    Get-ChildItem "$sd\diff\side_by_side_*.png" | Sort Name | Select -Last 1 | Copy-Item -Destination "$sd\thumb.png"
}
python "$T\scoreboard.py" $run $Baseline
$rc = $LASTEXITCODE
$measured = @((Get-Content "$run\summary.json" -Raw | ConvertFrom-Json).scenes | ? { $_.backbuffer -ne $null }).Count
if ($measured -and ($SetBaseline -or -not (Test-Path $Baseline))) { Copy-Item "$run\summary.json" $Baseline; "baseline <- $run" }
exit $rc
