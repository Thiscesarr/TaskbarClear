# Renders assets\TaskbarClear.ico (16-256 px, PNG frames) with the same design as assets\logo.svg.
#   powershell -ExecutionPolicy Bypass -File tools\make-icon.ps1
Add-Type -AssemblyName System.Drawing
$root = Split-Path $PSScriptRoot
$out  = Join-Path $root 'assets\TaskbarClear.ico'

function Color($hex, $a = 255) {
    [System.Drawing.Color]::FromArgb($a, [Convert]::ToInt32($hex.Substring(1, 2), 16),
        [Convert]::ToInt32($hex.Substring(3, 2), 16), [Convert]::ToInt32($hex.Substring(5, 2), 16))
}

function RoundRect([float]$x, [float]$y, [float]$w, [float]$h, [float]$r) {
    $p = New-Object System.Drawing.Drawing2D.GraphicsPath
    $d = 2 * $r
    $p.AddArc($x, $y, $d, $d, 180, 90); $p.AddArc($x + $w - $d, $y, $d, $d, 270, 90)
    $p.AddArc($x + $w - $d, $y + $h - $d, $d, $d, 0, 90); $p.AddArc($x, $y + $h - $d, $d, $d, 90, 90)
    $p.CloseFigure(); $p
}

function Render([int]$s) {
    $k = $s / 256.0
    $bmp = New-Object System.Drawing.Bitmap $s, $s, ([System.Drawing.Imaging.PixelFormat]::Format32bppArgb)
    $g = [System.Drawing.Graphics]::FromImage($bmp)
    $g.SmoothingMode = 'AntiAlias'; $g.PixelOffsetMode = 'HighQuality'; $g.Clear([System.Drawing.Color]::Transparent)
    $shape = RoundRect 0 0 $s $s (56 * $k)
    $g.SetClip($shape)

    $sky = New-Object System.Drawing.Drawing2D.LinearGradientBrush (New-Object System.Drawing.PointF 0, 0), (New-Object System.Drawing.PointF $s, $s), (Color '#7B5CFF'), (Color '#14D6C4')
    $blend = New-Object System.Drawing.Drawing2D.ColorBlend 3
    $blend.Colors = @((Color '#7B5CFF'), (Color '#2E8BFF'), (Color '#14D6C4')); $blend.Positions = @(0.0, 0.55, 1.0)
    $sky.InterpolationColors = $blend
    $g.FillRectangle($sky, 0, 0, $s, $s)

    if ($s -ge 32) {
        foreach ($w in @(@(150, 110, 190, 120, 36), @(182, 150, 215, 165, 31))) {
            $p = New-Object System.Drawing.Drawing2D.GraphicsPath
            $p.AddBezier(0, $w[0] * $k, 60 * $k, $w[1] * $k, 120 * $k, $w[2] * $k, $s, $w[3] * $k)
            $p.AddLine($s, $w[3] * $k, $s, $s); $p.AddLine($s, $s, 0, $s); $p.CloseFigure()
            $g.FillPath((New-Object System.Drawing.SolidBrush ([System.Drawing.Color]::FromArgb($w[4], 255, 255, 255))), $p)
        }
        $g.FillEllipse((New-Object System.Drawing.SolidBrush ([System.Drawing.Color]::FromArgb(56, 255, 255, 255))), 156 * $k, 42 * $k, 60 * $k, 60 * $k)
    }

    $barY = 196 * $k; $barH = $s - $barY
    $bar = New-Object System.Drawing.Drawing2D.LinearGradientBrush (New-Object System.Drawing.PointF 0, 0), (New-Object System.Drawing.PointF ($s + 1), 0), (Color '#0E1220' 235), (Color '#0E1220' 0)
    $bb = New-Object System.Drawing.Drawing2D.ColorBlend 3
    $bb.Colors = @((Color '#0E1220' 235), (Color '#0E1220' 140), (Color '#0E1220' 0)); $bb.Positions = @(0.0, 0.45, 1.0)
    $bar.InterpolationColors = $bb
    $g.FillRectangle($bar, 0, $barY, $s, $barH)

    $alphas = 255, 235, 217, 199
    for ($i = 0; $i -lt 4; $i++) {
        $x = (62 + 36 * $i) * $k; $sz = [Math]::Max(2, 26 * $k)
        $ic = RoundRect $x (212 * $k) $sz $sz ([Math]::Max(0.6, 7 * $k))
        $g.FillPath((New-Object System.Drawing.SolidBrush ([System.Drawing.Color]::FromArgb($alphas[$i], 255, 255, 255))), $ic)
    }
    $g.Dispose()
    $ms = New-Object System.IO.MemoryStream
    $bmp.Save($ms, [System.Drawing.Imaging.ImageFormat]::Png); $bmp.Dispose()
    , $ms.ToArray()
}

$sizes = 16, 20, 24, 32, 40, 48, 64, 256
$frames = foreach ($s in $sizes) { , (Render $s) }
$fs = [System.IO.File]::Create($out); $bw = New-Object System.IO.BinaryWriter $fs
$bw.Write([UInt16]0); $bw.Write([UInt16]1); $bw.Write([UInt16]$sizes.Count)
$offset = 6 + 16 * $sizes.Count
for ($i = 0; $i -lt $sizes.Count; $i++) {
    $d = if ($sizes[$i] -ge 256) { 0 } else { $sizes[$i] }
    $bw.Write([byte]$d); $bw.Write([byte]$d); $bw.Write([byte]0); $bw.Write([byte]0)
    $bw.Write([UInt16]1); $bw.Write([UInt16]32); $bw.Write([UInt32]$frames[$i].Length); $bw.Write([UInt32]$offset)
    $offset += $frames[$i].Length
}
foreach ($f in $frames) { $bw.Write($f) }
$bw.Close()
# also keep a PNG of the large frame for previews
[System.IO.File]::WriteAllBytes((Join-Path $root 'assets\logo-256.png'), $frames[-1])
"wrote $out ($((Get-Item $out).Length) bytes)"
