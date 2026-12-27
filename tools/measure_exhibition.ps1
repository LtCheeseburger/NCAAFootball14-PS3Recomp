# Muted local profiling run. Run in PowerShell 7 with NCAA14_DISC and NCAA_BUILD set.
# The trace clock is relative to first hook, while FRAME_LOG uses absolute QPC.
[CmdletBinding()]
param(
    [Parameter(Mandatory)][ValidatePattern('^[A-Za-z0-9_-]+$')][string]$Name,
    [ValidateRange(30,1800)][int]$Seconds=420,
    [ValidateRange(1,60000)][int]$ParkGraceMs=1000,
    [ValidateRange(0,1760)][int]$TraceStart=170,
    [switch]$Timeline,
    [switch]$FreeFlips,   # do not hold VSYNC flips to the vblank (GCM_FLIP_VSYNC=0)
    [ValidateRange(0,3000)][int]$MenuShift=0,   # press the main menu buttons this many flips earlier; 2700 skips the idle wait
    [ValidateRange(0,100000)][int]$StadiumFlips=0, # stop this many flips after the stadium is reached; 0 = run the full time
    [ValidateRange(0,64)][int]$Threads=0,        # limit the game to the first N logical processors; 0 = all
    [switch]$DryRun
)
$ErrorActionPreference='Stop'
$root=Split-Path -Parent $PSScriptRoot
$prefix=Join-Path $root "build\$Name"
if (!$env:NCAA14_DISC -or !$env:NCAA_BUILD) { throw 'Set NCAA14_DISC and NCAA_BUILD first.' }
$exe=(Get-Item -LiteralPath (Join-Path $env:NCAA_BUILD 'ncaa14.exe')).FullName
if (!(Test-Path -LiteralPath (Join-Path $env:NCAA14_DISC 'PS3_GAME\USRDIR'))) { throw 'Disc directory is missing PS3_GAME\USRDIR.' }
foreach ($suffix in '.err','.out','.csv','.trace','.run.json','.pad') {
    if (Test-Path -LiteralPath "$prefix$suffix") { throw "Choose a fresh run name. Already exists: $prefix$suffix" }
}
if (Get-Process -Name ncaa14 -ErrorAction SilentlyContinue) { throw 'A game is already running.' }
# The main menu is up from about flip 1780. START presses there did nothing, except once at flip 3000,
# when one started another game. So the only START presses are those for the title screens.
$menu=@((5100,16384),(5700,32),(6120,16384),(7800,16384),(9000,16384),(10200,16384))
$settings=@{
    NCAA_PICTURE='0'   # measure the original picture, whatever the launcher is set to. RSX_SCALE and the others still work
    PS3_MUTE='1'; NCAA_NO_SDL='1'; PAD_CLOCK='flips'; RSX_CAP_KEY_CLOCK='flips'
    RSX_CAP_KEY_AFTER='1200:999999'; FRAME_LOG="$prefix.csv"
    PAD_SCRIPT='720:8,1200:8,1680:8,'+(($menu | ForEach-Object { "$($_[0]-$MenuShift):$($_[1])" }) -join ',')+',+600:16384,+4100:16384,+5600:16384,+7100:16384'
    GCM_PARK_GRACE_MS="$ParkGraceMs"; GCM_PARK_LOG='50'; GCM_TITLE_RECYCLE='0'; GCM_FLIP_VSYNC=$(if ($FreeFlips) {'0'} else {'1'})
    GCM_SEMA_ACQUIRE='1'; GCM_SEMA_ACQUIRE_MS='250'
    PS3_FTRACE=$null; PS3_FTRACE_CAP=$null; NCAA_LAUNCHER=$null; NCAA_CALL_TRACE=$null
    RSX_CAP_ANCHOR_FLIP=$null; RSX_CAP_KEY_AT=$null; RSX_CAP_KEY_EVERY=$null
    PAD_FILE="$prefix.pad"; NCAA_DEBUG_LOG='0'; PS3_VERBOSE='0'; PS3_STDIO_UNBUFFERED='0'
}
if ($Timeline) {
    if ($Seconds -lt $TraceStart+40) { throw 'Allow 15 seconds of trace time and 25 seconds for flushing.' }
    $settings.PS3_FTRACE="${TraceStart}:$($Seconds-$TraceStart-25):build/$Name.trace"
    $settings.PS3_FTRACE_CAP='3000000'
}
if ($DryRun) { $settings; return }
function Set-RunVariable([string]$Key,$Value) {
    if ($null -eq $Value) { Remove-Item -LiteralPath "Env:$Key" -ErrorAction Ignore }
    else { [Environment]::SetEnvironmentVariable($Key,[string]$Value) }
}
$old=@{}
$self=[Diagnostics.Process]::GetCurrentProcess(); $allCores=$self.ProcessorAffinity
$watch=[Diagnostics.Stopwatch]::StartNew()
try {
    foreach ($key in $settings.Keys) {
        $old[$key]=[Environment]::GetEnvironmentVariable($key)
        # $null would create an empty variable on .NET 9 and later. An empty RSX_CAP_ANCHOR_FLIP
        # reads as flip 0, which fired every relative input during boot.
        Set-RunVariable $key $settings[$key]
    }
    # Children inherit the limit, so it holds from the game's first instruction.
    if ($Threads) { $self.ProcessorAffinity=[IntPtr]([long]$allCores -band (([long]1 -shl $Threads)-1)) }
    $cmd=Start-Process -FilePath "$env:SystemRoot\System32\cmd.exe" -ArgumentList '/d /c tools\run_game.bat' -WorkingDirectory $root -WindowStyle Hidden -RedirectStandardOutput "$prefix.out" -RedirectStandardError "$prefix.err" -PassThru
} finally {
    $self.ProcessorAffinity=$allCores
    foreach ($key in $old.Keys) { Set-RunVariable $key $old[$key] }
}
$game=$null
while (!$cmd.HasExited -and !$game -and $watch.Elapsed.TotalSeconds -lt 25) {
    Start-Sleep -Milliseconds 250
    $game=Get-Process -Name ncaa14 -ErrorAction SilentlyContinue | Where-Object {
        $_.Path -eq $exe -and $_.Parent.Id -eq $cmd.Id
    } | Select-Object -First 1
}
$forced=$false
if (!$game -and !$cmd.HasExited) { throw 'Could not identify child. Check the run logs and close the test window manually.' }
# The log is written in blocks, so the stop comes some seconds late.
# "Press X to continue" waits after the load. The scripted press comes during the load, and the game took it
# in some runs and ignored it in others. So press again, but only while the stadium has not appeared.
$retryFrom=11000-$MenuShift; $retries=0; $retryAt=$null
$stadiumAt=$null; $busy=$null; $logPos=0; $logTail=''; $affinity=if ($game) { '0x{0:X}' -f [long]$game.ProcessorAffinity }
while ($game -and !$game.HasExited -and $watch.Elapsed.TotalSeconds -lt $Seconds) {
    Start-Sleep -Seconds 1
    if (!(Test-Path -LiteralPath "$prefix.csv")) { continue }
    $file=[IO.File]::Open("$prefix.csv",'Open','Read','ReadWrite')
    try {
        $null=$file.Seek($logPos,'Begin'); $logPos=$file.Length
        $lines=($logTail+[IO.StreamReader]::new($file).ReadToEnd()) -split "`n"
    } finally { $file.Dispose() }
    $logTail=$lines[-1]; $flip=0
    foreach ($line in $lines | Select-Object -SkipLast 1) {
        $cell=$line -split ','
        if ($cell[1] -notmatch '^\d+$') { continue }
        $flip=[int]$cell[1]
        if ($null -eq $stadiumAt -and [int]$cell[2] -ge 1200) { $stadiumAt=$flip; $game.Refresh(); $cpu0=$game.TotalProcessorTime; $cpuAt=$watch.Elapsed }
    }
    if ($null -eq $stadiumAt -and $flip -ge $retryFrom -and (!$retryAt -or ($watch.Elapsed-$retryAt).TotalSeconds -gt 20)) {
        [IO.File]::WriteAllText("$prefix.pad",'0x4000'); $retries++; $retryAt=$watch.Elapsed
    }
    if ($null -ne $stadiumAt) {
        $game.Refresh(); $span=$watch.Elapsed-$cpuAt
        if (!$game.HasExited -and $span.TotalSeconds -gt 5) { $busy=[Math]::Round(($game.TotalProcessorTime-$cpu0)/$span,2) }
        if ($StadiumFlips -and $flip -ge $stadiumAt+$StadiumFlips) { break }
    }
}
$wait=if ($null -ne $stadiumAt -and $StadiumFlips) { 0 } else { [Math]::Max(0,[int]($Seconds*1000-$watch.ElapsedMilliseconds)) }
$early=$game -and $game.HasExited
if ($game -and !$game.WaitForExit($wait)) {
    $null=$game.CloseMainWindow()
    if (!$game.WaitForExit(5000)) { $game.Kill(); $forced=$true }
}
$null=$cmd.WaitForExit(5000)
$metadata=[ordered]@{elapsed=$watch.Elapsed.TotalSeconds; forced=$forced; exited_by_itself=[bool]$early; affinity=$affinity; stadium_cores_busy=$busy; continue_retries=$retries; executable=$exe; settings=$settings}
$metadata | ConvertTo-Json | Set-Content -LiteralPath "$prefix.run.json"
$metadata
