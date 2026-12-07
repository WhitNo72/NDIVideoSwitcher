<#
  Draws res\app.ico (the program's icon): a dark rounded square with a red (program) and a green (preview)
  picture over a grey bus. The same picture is drawn in code for the window and the notification area
  (makeIcon in src\host_ui.cpp); keep the two alike if you change one.

    powershell -ExecutionPolicy Bypass -File res\make-icon.ps1
#>
Add-Type -AssemblyName System.Drawing
$sizes = 16, 20, 24, 32, 40, 48, 64, 256
$frames = @()
foreach ($s in $sizes) {
  $bmp = New-Object System.Drawing.Bitmap $s, $s, ([System.Drawing.Imaging.PixelFormat]::Format32bppArgb)
  $g = [System.Drawing.Graphics]::FromImage($bmp)
  $g.SmoothingMode = 'AntiAlias'
  $g.PixelOffsetMode = 'HighQuality'
  $g.Clear([System.Drawing.Color]::Transparent)
  $r = $s * 0.2
  $p = New-Object System.Drawing.Drawing2D.GraphicsPath
  $d = 2 * $r
  $p.AddArc(0, 0, $d, $d, 180, 90); $p.AddArc($s - $d, 0, $d, $d, 270, 90)
  $p.AddArc($s - $d, $s - $d, $d, $d, 0, 90); $p.AddArc(0, $s - $d, $d, $d, 90, 90); $p.CloseFigure()
  $g.FillPath((New-Object System.Drawing.SolidBrush ([System.Drawing.Color]::FromArgb(0x1F, 0x29, 0x37))), $p)
  $fill = {
    param($c, $x0, $y0, $x1, $y1)
    $g.FillRectangle((New-Object System.Drawing.SolidBrush $c), [single]($x0 * $s), [single]($y0 * $s),
                     [single](($x1 - $x0) * $s), [single](($y1 - $y0) * $s))
  }
  & $fill ([System.Drawing.Color]::FromArgb(0xE5, 0x39, 0x35)) 0.14 0.30 0.48 0.66
  & $fill ([System.Drawing.Color]::FromArgb(0x43, 0xA0, 0x47)) 0.52 0.30 0.86 0.66
  & $fill ([System.Drawing.Color]::FromArgb(0x90, 0x9A, 0xA8)) 0.14 0.74 0.86 0.82
  $g.Dispose()
  $ms = New-Object System.IO.MemoryStream
  $bmp.Save($ms, [System.Drawing.Imaging.ImageFormat]::Png)
  $bmp.Dispose()
  $frames += , @($s, $ms.ToArray())
}
$out = New-Object System.IO.MemoryStream
$w = New-Object System.IO.BinaryWriter $out
$w.Write([uint16]0); $w.Write([uint16]1); $w.Write([uint16]$frames.Count)
$offset = 6 + 16 * $frames.Count
foreach ($f in $frames) {
  $sz = $f[0]; $len = $f[1].Length
  $w.Write([byte]($(if ($sz -ge 256) { 0 } else { $sz }))); $w.Write([byte]($(if ($sz -ge 256) { 0 } else { $sz })))
  $w.Write([byte]0); $w.Write([byte]0); $w.Write([uint16]1); $w.Write([uint16]32)
  $w.Write([uint32]$len); $w.Write([uint32]$offset)
  $offset += $len
}
foreach ($f in $frames) { $w.Write($f[1]) }
$w.Flush()
[System.IO.File]::WriteAllBytes((Join-Path $PSScriptRoot 'app.ico'), $out.ToArray())
Write-Host "Wrote $(Join-Path $PSScriptRoot 'app.ico')"
