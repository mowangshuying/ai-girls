<#
.SYNOPSIS
    Build an app.ico from one exported sprite frame (current shipped icon path).

.DESCRIPTION
    The shipped res/app.ico and res/app-icon.png are derived from a qianwen
    sprite frame via this script; the tray icon's bounding-box composition
    rule mirrors this pipeline. scripts/design_icon.ps1 remains the original
    vector-mark generator as a fallback alternative. Pipeline: crop the source frame to its alpha bounding
    box (the sheet frames carry a lot of transparent padding), then draw that crop
    centred into square canvases at several icon sizes and pack the PNG payloads
    into an ICO container (PNG-compressed entries, Vista+).

    Regenerate with:
        & build\bin\Debug\ai-girls.exe --dump-frame 0 --out frame0.png
        powershell -File scripts\make_icon.ps1 -Source frame0.png -Out res\app.ico
#>
param(
    [Parameter(Mandatory = $true)][string]$Source,
    [Parameter(Mandatory = $true)][string]$Out,
    [int[]]$Sizes = @(256, 64, 48, 32, 24, 16),
    [double]$PaddingRatio = 0.08
)

$ErrorActionPreference = 'Stop'
Add-Type -AssemblyName System.Drawing

$srcPath = (Resolve-Path $Source).Path
$bmp = New-Object System.Drawing.Bitmap($srcPath)

# --- alpha bounding box -----------------------------------------------------
$rect = New-Object System.Drawing.Rectangle(0, 0, $bmp.Width, $bmp.Height)
$data = $bmp.LockBits($rect, [System.Drawing.Imaging.ImageLockMode]::ReadOnly,
                      [System.Drawing.Imaging.PixelFormat]::Format32bppArgb)
$stride = [Math]::Abs($data.Stride)
$px = New-Object byte[] ($stride * $bmp.Height)
[System.Runtime.InteropServices.Marshal]::Copy($data.Scan0, $px, 0, $px.Length)
$null = $bmp.UnlockBits($data)

$minX = $bmp.Width; $minY = $bmp.Height; $maxX = -1; $maxY = -1
for ($y = 0; $y -lt $bmp.Height; $y++) {
    $row = $y * $stride
    for ($x = 0; $x -lt $bmp.Width; $x++) {
        if ($px[$row + $x * 4 + 3] -ne 0) {
            if ($x -lt $minX) { $minX = $x }
            if ($x -gt $maxX) { $maxX = $x }
            if ($y -lt $minY) { $minY = $y }
            if ($y -gt $maxY) { $maxY = $y }
        }
    }
}
if ($maxX -lt 0) { $bmp.Dispose(); throw "source has no opaque pixel: $srcPath" }
$crop = New-Object System.Drawing.Rectangle($minX, $minY, ($maxX - $minX + 1), ($maxY - $minY + 1))
Write-Output ("crop: {0}x{1} at ({2},{3}) of {4}x{5}" -f $crop.Width, $crop.Height, $crop.X, $crop.Y, $bmp.Width, $bmp.Height)

# --- square canvases --------------------------------------------------------
$pngs = @()
foreach ($s in $Sizes) {
    $canvas = New-Object System.Drawing.Bitmap($s, $s, [System.Drawing.Imaging.PixelFormat]::Format32bppArgb)
    $canvas.SetResolution(96, 96)
    $g = [System.Drawing.Graphics]::FromImage($canvas)
    $g.InterpolationMode = [System.Drawing.Drawing2D.InterpolationMode]::HighQualityBicubic
    $g.SmoothingMode = [System.Drawing.Drawing2D.SmoothingMode]::HighQuality
    $g.PixelOffsetMode = [System.Drawing.Drawing2D.PixelOffsetMode]::HighQuality
    $g.Clear([System.Drawing.Color]::Transparent)

    $inner = [int][Math]::Round($s * (1.0 - 2.0 * $PaddingRatio))
    $scale = [Math]::Min($inner / $crop.Width, $inner / $crop.Height)
    $w = [int][Math]::Round($crop.Width * $scale)
    $h = [int][Math]::Round($crop.Height * $scale)
    $x = [int](($s - $w) / 2)
    $y = [int](($s - $h) / 2)
    $dest = New-Object System.Drawing.Rectangle($x, $y, $w, $h)
    $g.DrawImage($bmp, $dest, $crop, [System.Drawing.GraphicsUnit]::Pixel)
    $g.Dispose()

    $ms = New-Object System.IO.MemoryStream
    $canvas.Save($ms, [System.Drawing.Imaging.ImageFormat]::Png)
    $pngs += ,@(($s), $ms.ToArray())
    $ms.Dispose(); $canvas.Dispose()
}
$bmp.Dispose()

# --- ICO container (PNG-compressed entries) ---------------------------------
$outDir = Split-Path -Parent $Out
if ($outDir -and -not (Test-Path $outDir)) { New-Item -ItemType Directory -Path $outDir | Out-Null }
$fs = [System.IO.File]::Create((Join-Path (Get-Location) $Out))
$bw = New-Object System.IO.BinaryWriter($fs)

$bw.Write([uint16]0)          # reserved
$bw.Write([uint16]1)          # type: icon
$bw.Write([uint16]$pngs.Count)

$offset = 6 + 16 * $pngs.Count
foreach ($entry in $pngs) {
    $s = $entry[0]; $bytes = $entry[1]
    $dim = if ($s -ge 256) { 0 } else { $s }
    $bw.Write([byte]$dim)                 # width  (0 = 256)
    $bw.Write([byte]$dim)                 # height
    $bw.Write([byte]0)                    # palette colours
    $bw.Write([byte]0)                    # reserved
    $bw.Write([uint16]1)                  # planes
    $bw.Write([uint16]32)                 # bit count
    $bw.Write([uint32]$bytes.Length)      # size of payload
    $bw.Write([uint32]$offset)            # payload offset
    $offset += $bytes.Length
}
foreach ($entry in $pngs) { $bw.Write($entry[1]) }

$bw.Flush(); $bw.Close(); $fs.Close()
Write-Output ("ico: {0} ({1} bytes, {2} images)" -f $Out, (Get-Item $Out).Length, $pngs.Count)
