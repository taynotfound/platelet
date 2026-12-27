# Opens a page with a packed Platelet the way a person does, in a window on the desktop, takes a picture of the
# screen, closes the window and looks whether anything is still running: open-windows.ps1 FOLDER PICTURE.png
param([string]$Folder, [string]$Picture)
$ErrorActionPreference = 'Stop'
Add-Type -AssemblyName System.Drawing, System.Windows.Forms

$folder = (Resolve-Path $Folder).Path
$root = Join-Path ([IO.Path]::GetTempPath()) ('pw-' + [Guid]::NewGuid().ToString('N'))
foreach ($d in 'config\platelet', 'data', 't') { New-Item -ItemType Directory -Force (Join-Path $root $d) | Out-Null }
$page = Join-Path $root 'page.html'
Set-Content $page '<!doctype html><title>Opened well</title><body style="background:rgb(18,196,106);font:40px sans-serif"><h1>Opened well</h1>'
[IO.File]::WriteAllText((Join-Path $root 'config\platelet\settings'), "setup 1`ntint platelet`ndark 0`n")
$env:APPDATA = Join-Path $root 'config'; $env:LOCALAPPDATA = Join-Path $root 'data'
$env:TEMP = $env:TMP = Join-Path $root 't'; $env:PLATELET_MUTE = '1'

# Everything that runs out of the folder, whatever it is called.
function Running { @(Get-Process | Where-Object { $_.Path -and $_.Path.StartsWith($folder, 'OrdinalIgnoreCase') }) }

# How much of the screen has the colour of the page.
function Look {
    $b = [Windows.Forms.Screen]::PrimaryScreen.Bounds
    $shot = New-Object Drawing.Bitmap $b.Width, $b.Height
    $g = [Drawing.Graphics]::FromImage($shot)
    $g.CopyFromScreen($b.Location, [Drawing.Point]::Empty, $b.Size)
    $hits = 0; $all = 0
    for ($y = 0; $y -lt $b.Height; $y += 16) { for ($x = 0; $x -lt $b.Width; $x += 16) {
        $c = $shot.GetPixel($x, $y); $all++
        if ([Math]::Abs($c.R - 18) -lt 8 -and [Math]::Abs($c.G - 196) -lt 8 -and [Math]::Abs($c.B - 106) -lt 8) { $hits++ }
    } }
    $shot.Save($script:target); $g.Dispose(); $shot.Dispose()
    $hits / $all
}

$target = $ExecutionContext.SessionState.Path.GetUnresolvedProviderPathFromPSPath($Picture)
$p = Start-Process (Join-Path $folder 'platelet.exe') -ArgumentList ([Uri]$page).AbsoluteUri -PassThru
$part = 0
for ($i = 0; $i -lt 30 -and $part -lt 0.2; $i++) { Start-Sleep 2; $part = Look; if ($p.HasExited) { break } }
'{0:P0} of the screen has the colour of the page after {1} s' -f $part, (2 * $i)
Running | Format-Table Id, ProcessName, @{ n = 'MB'; e = { [int]($_.WorkingSet64 / 1MB) } } | Out-String

$good = $part -ge 0.2
if ($p.HasExited) { "It ended by itself with $($p.ExitCode)."; $good = $false } else {
    $p.Refresh()
    "The window took the request to close: $($p.CloseMainWindow())"
    if (-not $p.WaitForExit(20000)) { 'It did not close.'; $good = $false }
}
Start-Sleep 8
$left = Running
if ($left) { "Still running: $($left.ProcessName -join ', ')"; $left | Stop-Process -Force; $good = $false } else { 'Nothing is left running.' }
if ($good) { 'ok' } else { 'BAD'; exit 1 }
