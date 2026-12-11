# Capture only the ncaa14 game window's client area.
# Default: copies from the screen ONLY when the game window is verifiably the
# foreground window, so no other window can end up in the image; otherwise
# writes nothing. -Background: no focus change at all -- asks Windows to render
# just the game window itself (PrintWindow, PW_RENDERFULLCONTENT), which cannot
# include any other window. Usage: shot_window.ps1 <out.png> [-Background]
param([string]$Out, [switch]$Background)
Add-Type -AssemblyName System.Drawing
Add-Type @"
using System; using System.Runtime.InteropServices;
public static class W {
  [DllImport("user32.dll")] public static extern bool GetClientRect(IntPtr h, out RECT r);
  [DllImport("user32.dll")] public static extern bool ClientToScreen(IntPtr h, ref POINT p);
  [DllImport("user32.dll")] public static extern bool SetForegroundWindow(IntPtr h);
  [DllImport("user32.dll")] public static extern IntPtr GetForegroundWindow();
  [DllImport("user32.dll")] public static extern bool ShowWindow(IntPtr h, int c);
  [DllImport("user32.dll")] public static extern bool IsIconic(IntPtr h);
  [DllImport("user32.dll")] public static extern bool PrintWindow(IntPtr h, IntPtr hdc, uint flags);
  [DllImport("user32.dll")] public static extern void keybd_event(byte k, byte s, uint f, UIntPtr e);
  [StructLayout(LayoutKind.Sequential)] public struct RECT { public int L, T, R, B; }
  [StructLayout(LayoutKind.Sequential)] public struct POINT { public int X, Y; }
}
"@
$p = Get-Process ncaa14 -ErrorAction SilentlyContinue | Select-Object -First 1
if (-not $p -or $p.MainWindowHandle -eq 0) { Write-Output "no window"; exit 1 }
$h = $p.MainWindowHandle
if ($Background) {
  if ([W]::IsIconic($h)) { Write-Output "game window minimized; nothing captured"; exit 2 }
  $r = New-Object W+RECT; [void][W]::GetClientRect($h, [ref]$r)
  $bmp = New-Object System.Drawing.Bitmap ([Math]::Max(1,$r.R)), ([Math]::Max(1,$r.B))
  $g = [System.Drawing.Graphics]::FromImage($bmp)
  $hdc = $g.GetHdc()
  $ok = [W]::PrintWindow($h, $hdc, 3)   # PW_CLIENTONLY | PW_RENDERFULLCONTENT
  $g.ReleaseHdc($hdc)
  if (-not $ok) { $g.Dispose(); $bmp.Dispose(); Write-Output "PrintWindow failed"; exit 2 }
  $bmp.Save($Out); $g.Dispose(); $bmp.Dispose()
  Write-Output "$($p.MainWindowTitle) -> $Out (background)"
  exit 0
}
[void][W]::ShowWindow($h, 9)
# An ALT tap lets SetForegroundWindow succeed from a background process.
[W]::keybd_event(0x12, 0, 0, [UIntPtr]::Zero); [W]::keybd_event(0x12, 0, 2, [UIntPtr]::Zero)
[void][W]::SetForegroundWindow($h); Start-Sleep -Milliseconds 500
if ([W]::GetForegroundWindow() -ne $h) { Write-Output "game window not in front; nothing captured"; exit 2 }
$r = New-Object W+RECT; [void][W]::GetClientRect($h, [ref]$r)
$pt = New-Object W+POINT; [void][W]::ClientToScreen($h, [ref]$pt)
$bmp = New-Object System.Drawing.Bitmap ([Math]::Max(1,$r.R)), ([Math]::Max(1,$r.B))
$g = [System.Drawing.Graphics]::FromImage($bmp)
$g.CopyFromScreen($pt.X, $pt.Y, 0, 0, $bmp.Size)
if ([W]::GetForegroundWindow() -ne $h) { $g.Dispose(); $bmp.Dispose(); Write-Output "focus changed; discarded"; exit 2 }
$bmp.Save($Out); $g.Dispose(); $bmp.Dispose()
Write-Output "$($p.MainWindowTitle) -> $Out"
