# RPCS3 reference captures for draw-by-draw comparison with rsxcap.
#
#   rpcs3ref.ps1 capture -Out <dir> [-Captures 60,100] [-Keys "30:ENTER,36:ENTER,110:X"] [-Savestate <file>]
#   rpcs3ref.ps1 extract -Rdc <file.rdc>
#   rpcs3ref.ps1 diff    -Ours <rsxcap frame_NNN\frame_KK> -Ref <file_x dir>
#
# capture: boots the CFBR disc in RPCS3 under RenderDoc with build\rpcs3ref\config_ref.yml
# (the BLUS31159 custom config at 100% resolution, so frames line up with ours) and the
# keyboard input profile NcaaRef (Enter = START, X = CROSS). Keys are sent to the RPCS3
# window and bring it to the front. -Savestate boots a savestate instead, which needs
# no keys: the way to get repeatable in-game scenes.
param([Parameter(Position=0)][string]$Cmd, [string]$Out, [int[]]$Captures = @(60),
      [string]$Keys = '', [string]$Savestate = '', [string]$Rdc, [string]$Ours, [string]$Ref,
      [string]$Rpcs3 = 'F:\Games\Emulators\RPCS3',
      [string]$Disc = $env:NCAA14_DISC)
$ErrorActionPreference = 'Stop'
$root = Split-Path -Parent (Split-Path -Parent $PSScriptRoot)
$qrd = 'C:\Program Files\RenderDoc\qrenderdoc.exe'
$refdir = Join-Path $root 'build\rpcs3ref'
New-Item -ItemType Directory -Force $refdir | Out-Null

function Initialize-Rpcs3Ref {
    $cfg = Join-Path $refdir ("config_ref_" + (Split-Path $Rpcs3 -Leaf) + '.yml')
    if (-not (Test-Path $cfg)) {
        (Get-Content "$Rpcs3\config\custom_configs\config_BLUS31159.yml") -replace '^(\s+Resolution Scale:) \d+', '$1 100' |
            Set-Content $cfg
    }
    $prof = "$Rpcs3\config\input_configs\global\NcaaRef.yml"
    if (-not (Test-Path $prof)) {
        $map = [ordered]@{ 'Left Stick Left'='A'; 'Left Stick Down'='S'; 'Left Stick Right'='D'; 'Left Stick Up'='W';
            'Right Stick Left'='Home'; 'Right Stick Down'='PgDown'; 'Right Stick Right'='End'; 'Right Stick Up'='PgUp';
            'Start'='Enter'; 'Select'='Backspace'; 'PS Button'='Backslash'; 'Square'='Z'; 'Cross'='X'; 'Circle'='C';
            'Triangle'='V'; 'Left'='Left'; 'Down'='Down'; 'Right'='Right'; 'Up'='Up'; 'R1'='R'; 'R2'='T'; 'R3'='G';
            'L1'='Q'; 'L2'='E'; 'L3'='F' }
        $lines = @('Player 1 Input:', '  Handler: Keyboard', '  Device: Keyboard', '  Config:') +
                 ($map.GetEnumerator() | % { "    $($_.Key): $($_.Value)" })
        Set-Content $prof $lines
    }
    return $cfg
}

function Invoke-Qrd([string]$script) {
    $p = Start-Process $qrd -ArgumentList '--python', "`"$PSScriptRoot\$script`"" -PassThru
    $p.WaitForExit()
}

switch ($Cmd) {
    'capture' {
        $cfg = Initialize-Rpcs3Ref
        if (-not $Savestate -and -not $Disc) { throw 'set NCAA14_DISC (or -Disc) to the disc folder' }
        $boot = if ($Savestate) { "--savestate `"$Savestate`"" } else { "`"$Disc\PS3_GAME\USRDIR\EBOOT.BIN`"" }
        # keys need the keyboard profile; a savestate boot needs none (and old builds quit on --input-config)
        $inp = if ($Savestate -or -not $Keys) { '' } else { '--input-config NcaaRef' }
        $keyList = @(); foreach ($k in ($Keys -split ',' | ? { $_ })) { $t, $n = $k -split ':'; $keyList += ,@([double]$t, $n.ToUpper()) }
        $json = @{ exe = "$Rpcs3\rpcs3.exe"; out = $Out; captures = $Captures; keys = $keyList; tail = 10
                   args = "--no-gui --config `"$cfg`" $inp $boot" } | ConvertTo-Json -Depth 4
        $jf = Join-Path $refdir 'last_capture.json'; Set-Content $jf $json
        $env:RDREF_CFG = $jf; Invoke-Qrd 'capture_rpcs3.py'
        Get-Content (Join-Path $Out 'capture_log.txt')
    }
    'extract' { $env:RDREF_RDC = $Rdc; Invoke-Qrd 'extract_rdc.py'; Get-Content (([IO.Path]::ChangeExtension($Rdc, $null)).TrimEnd('.') + '_x\extract_log.txt') }
    'diff'    { python "$PSScriptRoot\diff_passes.py" $Ours $Ref }
    default   { Get-Content $PSCommandPath -TotalCount 12 }
}
