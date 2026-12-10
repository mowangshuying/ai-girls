<#
.SYNOPSIS
    Draw the original vector mark (flower + smiley on a Qwen-purple tile) and
    pack it into res/app.ico plus a 256px PNG for the Qt window icon.

.DESCRIPTION
    Fallback generator, currently NOT the shipped icon: res/app.ico and
    res/app-icon.png are sprite-derived via scripts/make_icon.ps1. Running
    this overwrites both with an original vector-style mark -- a six-petal
    white flower with a yellow smiley centre, two leaves and sparkles on a
    rounded purple gradient tile, not derived from the character sprites
    (those carry the non-commercial/attribution licence).
    Everything is drawn with GDI+ at 1024 and downsampled with bicubic, so
    regeneration is deterministic:

        powershell -File scripts\design_icon.ps1

    Output: res/app.ico (PE resource, sizes 256/64/48/32/24/16, PNG
    entries) and res/app-icon.png (256px, embedded as :/app/app-icon.png
    for the window/taskbar icon). make_icon.ps1 remains the sprite-frame
    crop pipeline that documents the tray bounding-box composition rule.
#>
param(
    [string]$Ico = 'res/app.ico',
    [string]$Png = 'res/app-icon.png',
    [int[]]$Sizes = @(256, 64, 48, 32, 24, 16)
)

$ErrorActionPreference = 'Stop'
Add-Type -AssemblyName System.Drawing

$M = 1024
$bmp = New-Object System.Drawing.Bitmap($M, $M, [System.Drawing.Imaging.PixelFormat]::Format32bppArgb)
$g = [System.Drawing.Graphics]::FromImage($bmp)
$g.SmoothingMode     = [System.Drawing.Drawing2D.SmoothingMode]::AntiAlias
$g.PixelOffsetMode   = [System.Drawing.Drawing2D.PixelOffsetMode]::HighQuality
$g.InterpolationMode = [System.Drawing.Drawing2D.InterpolationMode]::HighQualityBicubic
$g.Clear([System.Drawing.Color]::Transparent)

function New-RoundedRectPath([int]$x, [int]$y, [int]$w, [int]$h, [int]$r) {
    $p = New-Object System.Drawing.Drawing2D.GraphicsPath
    $d = $r * 2
    $p.AddArc($x, $y, $d, $d, 180, 90)
    $p.AddArc($x + $w - $d, $y, $d, $d, 270, 90)
    $p.AddArc($x + $w - $d, $y + $h - $d, $d, $d, 0, 90)
    $p.AddArc($x, $y + $h - $d, $d, $d, 90, 90)
    $p.CloseFigure()
    return $p
}

# --- tile: rounded square, vertical purple gradient -------------------------
$radius = [int]($M * 0.22)
$tile = New-RoundedRectPath 0 0 $M $M $radius
$rect = New-Object System.Drawing.Rectangle(0, 0, $M, $M)
$grad = New-Object System.Drawing.Drawing2D.LinearGradientBrush(
    $rect,
    [System.Drawing.Color]::FromArgb(255, 142, 124, 248),
    [System.Drawing.Color]::FromArgb(255, 79, 70, 229), 90.0)
$g.FillPath($grad, $tile)
$grad.Dispose(); $tile.Dispose()

$cx = $M * 0.50
$cy = $M * 0.46

# --- soft halo behind the flower --------------------------------------------
$halo = New-Object System.Drawing.SolidBrush([System.Drawing.Color]::FromArgb(34, 255, 255, 255))
$hr = $M * 0.40
$g.FillEllipse($halo, [float]($cx - $hr), [float]($cy - $hr), [float]($hr * 2), [float]($hr * 2))
$halo.Dispose()

# --- leaves (behind petals) ---------------------------------------------------
$leafBrush = New-Object System.Drawing.SolidBrush([System.Drawing.Color]::FromArgb(255, 52, 199, 123))
foreach ($side in -1, 1) {
    $st = $g.Save()
    [void]$g.TranslateTransform([float]($cx + $side * 0.150 * $M), [float]($cy + 0.330 * $M))
    [void]$g.RotateTransform([float]($side * 28))
    $g.FillEllipse($leafBrush, [float](-0.130 * $M), [float](-0.055 * $M), [float](0.260 * $M), [float](0.110 * $M))
    [void]$g.Restore($st)
}
$leafBrush.Dispose()

# --- six white petals ---------------------------------------------------------
$petalBrush = New-Object System.Drawing.SolidBrush([System.Drawing.Color]::FromArgb(255, 255, 255, 255))
for ($i = 0; $i -lt 6; $i++) {
    $st = $g.Save()
    [void]$g.TranslateTransform([float]$cx, [float]$cy)
    [void]$g.RotateTransform([float]($i * 60))
    $g.FillEllipse($petalBrush, [float](-0.110 * $M), [float](-0.345 * $M), [float](0.220 * $M), [float](0.345 * $M))
    [void]$g.Restore($st)
}
$petalBrush.Dispose()

# --- yellow centre ------------------------------------------------------------
$centreBrush = New-Object System.Drawing.SolidBrush([System.Drawing.Color]::FromArgb(255, 255, 201, 77))
$cr = $M * 0.135
$g.FillEllipse($centreBrush, [float]($cx - $cr), [float]($cy - $cr), [float]($cr * 2), [float]($cr * 2))
$centreBrush.Dispose()

# --- face: eyes, smile, cheeks --------------------------------------------------
$ink = [System.Drawing.Color]::FromArgb(255, 55, 42, 99)
$eyeBrush = New-Object System.Drawing.SolidBrush($ink)
$er = $M * 0.020
foreach ($side in -1, 1) {
    $g.FillEllipse($eyeBrush, [float]($cx + $side * 0.050 * $M - $er), [float]($cy - 0.030 * $M - $er), [float]($er * 2), [float]($er * 2))
}
$eyeBrush.Dispose()
$pen = New-Object System.Drawing.Pen($ink, [float]($M * 0.018))
$pen.StartCap = [System.Drawing.Drawing2D.LineCap]::Round
$pen.EndCap   = [System.Drawing.Drawing2D.LineCap]::Round
$g.DrawArc($pen, [float]($cx - 0.055 * $M), [float]($cy - 0.005 * $M), [float](0.110 * $M), [float](0.090 * $M), 15.0, 150.0)
$pen.Dispose()
$blush = New-Object System.Drawing.SolidBrush([System.Drawing.Color]::FromArgb(110, 255, 111, 165))
$br = $M * 0.028
foreach ($side in -1, 1) {
    $g.FillEllipse($blush, [float]($cx + $side * 0.095 * $M - $br), [float]($cy + 0.035 * $M - $br), [float]($br * 2), [float]($br * 2))
}
$blush.Dispose()

# --- sparkles (asymmetric, keeps the mark lively) -------------------------------
function Get-StarPoints([double]$x, [double]$y, [double]$s) {
    $k = $s * 0.30
    return @(
        [System.Drawing.PointF]::new($x,         $y - $s),
        [System.Drawing.PointF]::new($x + $k,    $y - $k),
        [System.Drawing.PointF]::new($x + $s,    $y),
        [System.Drawing.PointF]::new($x + $k,    $y + $k),
        [System.Drawing.PointF]::new($x,         $y + $s),
        [System.Drawing.PointF]::new($x - $k,    $y + $k),
        [System.Drawing.PointF]::new($x - $s,    $y),
        [System.Drawing.PointF]::new($x - $k,    $y - $k)
    )
}
foreach ($sp in @(@(0.205, 0.225, 0.055, 225), @(0.815, 0.300, 0.036, 195), @(0.755, 0.135, 0.024, 170))) {
    $sb = New-Object System.Drawing.SolidBrush([System.Drawing.Color]::FromArgb($sp[3], 255, 255, 255))
    $pts = Get-StarPoints ($sp[0] * $M) ($sp[1] * $M) ($sp[2] * $M)
    $g.FillPolygon($sb, $pts)
    $sb.Dispose()
}

$g.Dispose()

# --- downsample to icon sizes ----------------------------------------------------
$pngs = @()
foreach ($s in $Sizes) {
    $small = New-Object System.Drawing.Bitmap($s, $s, [System.Drawing.Imaging.PixelFormat]::Format32bppArgb)
    $small.SetResolution(96, 96)
    $gs = [System.Drawing.Graphics]::FromImage($small)
    $gs.InterpolationMode = [System.Drawing.Drawing2D.InterpolationMode]::HighQualityBicubic
    $gs.PixelOffsetMode   = [System.Drawing.Drawing2D.PixelOffsetMode]::HighQuality
    $gs.SmoothingMode     = [System.Drawing.Drawing2D.SmoothingMode]::AntiAlias
    $gs.DrawImage($bmp, (New-Object System.Drawing.Rectangle(0, 0, $s, $s)))
    $gs.Dispose()
    $ms = New-Object System.IO.MemoryStream
    $small.Save($ms, [System.Drawing.Imaging.ImageFormat]::Png)
    $pngs += ,@(($s), $ms.ToArray())
    $ms.Dispose(); $small.Dispose()
}
$bmp.Dispose()

# --- write 256 PNG (Qt window-icon resource) --------------------------------------
$png256 = $pngs | Where-Object { $_[0] -eq 256 } | Select-Object -First 1
[System.IO.File]::WriteAllBytes($Png, $png256[1])

# --- ICO container (PNG-compressed entries, Vista+) --------------------------------
$dir = Split-Path -Parent $Ico
if ($dir -and -not (Test-Path $dir)) { New-Item -ItemType Directory -Path $dir | Out-Null }
$fs = [System.IO.File]::Create($Ico)
$bw = New-Object System.IO.BinaryWriter($fs)
$bw.Write([uint16]0)
$bw.Write([uint16]1)
$bw.Write([uint16]$pngs.Count)
$offset = 6 + 16 * $pngs.Count
foreach ($entry in $pngs) {
    $s = $entry[0]; $bytes = $entry[1]
    $dim = if ($s -ge 256) { 0 } else { $s }
    $bw.Write([byte]$dim); $bw.Write([byte]$dim)
    $bw.Write([byte]0);    $bw.Write([byte]0)
    $bw.Write([uint16]1);  $bw.Write([uint16]32)
    $bw.Write([uint32]$bytes.Length)
    $bw.Write([uint32]$offset)
    $offset += $bytes.Length
}
foreach ($entry in $pngs) { $bw.Write($entry[1]) }
$bw.Flush(); $bw.Close(); $fs.Close()

Write-Output ("ico: {0} ({1} bytes, {2} images)" -f $Ico, (Get-Item $Ico).Length, $pngs.Count)
Write-Output ("png: {0} ({1} bytes)" -f $Png, (Get-Item $Png).Length)
