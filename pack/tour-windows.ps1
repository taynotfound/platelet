# Uses a packed Platelet with pointer and keys as a person does and takes a picture after each step, to be looked at
# by somebody: tour-windows.ps1 FOLDER PICTURES. It judges nothing but whether the program is still there at the end.
param([string]$Folder, [string]$Pictures)
$ErrorActionPreference = 'Stop'
Add-Type -AssemblyName System.Drawing, System.Windows.Forms
Add-Type -Namespace Hand -Name Mouse -MemberDefinition '[DllImport("user32.dll")] public static extern void mouse_event(uint what, int x, int y, int data, UIntPtr extra);'

$folder = (Resolve-Path $Folder).Path
New-Item -ItemType Directory -Force $Pictures | Out-Null
$Pictures = (Resolve-Path $Pictures).Path
$root = Join-Path ([IO.Path]::GetTempPath()) ('pt-' + [Guid]::NewGuid().ToString('N'))
foreach ($d in 'config\platelet', 'data', 't') { New-Item -ItemType Directory -Force (Join-Path $root $d) | Out-Null }
[IO.File]::WriteAllText((Join-Path $root 'config\platelet\settings'), "setup 1`ntint platelet`n")
$env:APPDATA = Join-Path $root 'config'; $env:LOCALAPPDATA = Join-Path $root 'data'
$env:TEMP = $env:TMP = Join-Path $root 't'; $env:PLATELET_MUTE = '1'

$script:step = 0
function Shot([string]$name) {
    $script:step++
    $b = [Windows.Forms.Screen]::PrimaryScreen.Bounds
    $shot = New-Object Drawing.Bitmap $b.Width, $b.Height
    $g = [Drawing.Graphics]::FromImage($shot)
    $g.CopyFromScreen($b.Location, [Drawing.Point]::Empty, $b.Size)
    $shot.Save((Join-Path $Pictures ('{0:d2}-{1}.png' -f $script:step, $name))); $g.Dispose(); $shot.Dispose()
}
function Point([int]$x, [int]$y) { [Windows.Forms.Cursor]::Position = New-Object Drawing.Point $x, $y; [Hand.Mouse]::mouse_event(1, 1, 0, 0, [UIntPtr]::Zero); Start-Sleep -Milliseconds 150 }
function Tap([int]$x, [int]$y, [switch]$Right) {
    Point $x $y
    $down = if ($Right) { 8 } else { 2 }
    [Hand.Mouse]::mouse_event($down, 0, 0, 0, [UIntPtr]::Zero); Start-Sleep -Milliseconds 60
    [Hand.Mouse]::mouse_event($down * 2, 0, 0, 0, [UIntPtr]::Zero); Start-Sleep -Milliseconds 300
}
function Keys([string]$k) { [Windows.Forms.SendKeys]::SendWait($k); Start-Sleep -Milliseconds 400 }
function Go([string]$to, [int]$wait) { Keys '^l'; Keys $to; Keys '{ENTER}'; Start-Sleep $wait }

$p = Start-Process (Join-Path $folder 'platelet.exe') -PassThru
Start-Sleep 8; Shot 'start'
Go 'en.wikipedia.org/wiki/Blood' 8; Shot 'wikipedia'
Point 500 450; 1..8 | ForEach-Object { [Hand.Mouse]::mouse_event(0x800, 0, 0, -120, [UIntPtr]::Zero); Start-Sleep -Milliseconds 80 }; Start-Sleep 1; Shot 'scrolled'
Tap 500 400 -Right; Start-Sleep 1; Shot 'menu'; Keys '{ESC}'
Keys '^t'; Start-Sleep 1; Shot 'new-tab'
Go 'https://www.youtube.com/watch?v=aqz-KE-bpKQ' 15; Shot 'youtube'
Point 120 28; Start-Sleep 2; Shot 'over-a-tab'
Tap 120 28; Start-Sleep 2; Shot 'first-tab-again'
Go 'https://interactive-examples.mdn.mozilla.net/media/cc0-videos/flower.mp4' 6; Shot 'film'; Start-Sleep 1; Shot 'film-a-second-later'
Keys '^t'; Go 'https://news.ycombinator.com' 8; Shot 'hacker-news'
Keys '^t'; Go 'platelet://settings' 3; Shot 'settings'
Keys '^t'; Go 'platelet://extensions' 3; Shot 'extensions'
Tap 996 76; Start-Sleep 1; Shot 'main-menu'; Keys '{ESC}'
Keys '^+p'; Start-Sleep 1; Shot 'commands'; Keys '{ESC}'
Get-Process | Where-Object { $_.Path -and $_.Path.StartsWith($folder, 'OrdinalIgnoreCase') } | Format-Table ProcessName, @{ n = 'MB'; e = { [int]($_.PrivateMemorySize64 / 1MB) } } | Out-String
if ($p.HasExited) { "It ended by itself with $($p.ExitCode)."; exit 1 }
[void]$p.CloseMainWindow()
if (-not $p.WaitForExit(20000)) { Shot 'does-not-close'; 'It did not close.'; exit 1 }
'ok'
