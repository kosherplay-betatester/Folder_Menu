# Draws the FolderMenu application icon (a folder with a small popup menu) and
# writes res\FolderMenu.ico with all the sizes Windows asks for.
#
#   powershell -ExecutionPolicy Bypass -File tools\make-icon.ps1
#
# Runs under Windows PowerShell 5.1 (System.Drawing).
param([string]$Out = (Join-Path $PSScriptRoot '..\res\FolderMenu.ico'))

Add-Type -AssemblyName System.Drawing

function New-RoundRect([single]$x, [single]$y, [single]$w, [single]$h, [single]$r) {
    $p = New-Object System.Drawing.Drawing2D.GraphicsPath
    $d = $r * 2
    $p.AddArc($x, $y, $d, $d, 180, 90)
    $p.AddArc($x + $w - $d, $y, $d, $d, 270, 90)
    $p.AddArc($x + $w - $d, $y + $h - $d, $d, $d, 0, 90)
    $p.AddArc($x, $y + $h - $d, $d, $d, 90, 90)
    $p.CloseFigure()
    $p
}

function New-IconBitmap([int]$size) {
    $bmp = New-Object System.Drawing.Bitmap $size, $size, ([System.Drawing.Imaging.PixelFormat]::Format32bppArgb)
    $g = [System.Drawing.Graphics]::FromImage($bmp)
    $g.SmoothingMode = 'AntiAlias'
    $g.PixelOffsetMode = 'HighQuality'
    $g.Clear([System.Drawing.Color]::Transparent)
    $g.ScaleTransform($size / 256.0, $size / 256.0)   # everything below is drawn on a 256 grid

    # Folder: back with tab, then the lighter front.
    $back = New-Object System.Drawing.SolidBrush ([System.Drawing.Color]::FromArgb(255, 224, 150, 20))
    $g.FillPath($back, (New-RoundRect 12 34 110 60 16))
    $g.FillPath($back, (New-RoundRect 12 58 232 162 18))
    $frontRect = New-Object System.Drawing.RectangleF 12, 84, 232, 140
    $front = New-Object System.Drawing.Drawing2D.LinearGradientBrush $frontRect,
        ([System.Drawing.Color]::FromArgb(255, 255, 226, 120)), ([System.Drawing.Color]::FromArgb(255, 250, 186, 40)), 90.0
    $g.FillPath($front, (New-RoundRect 12 84 232 140 18))

    # Popup menu card with three rows; the first one is the highlighted item.
    $shadow = New-Object System.Drawing.SolidBrush ([System.Drawing.Color]::FromArgb(70, 0, 0, 0))
    $g.FillPath($shadow, (New-RoundRect 110 112 140 140 16))
    $card = New-Object System.Drawing.SolidBrush ([System.Drawing.Color]::FromArgb(255, 255, 255, 255))
    $g.FillPath($card, (New-RoundRect 104 104 140 140 16))
    $hot = New-Object System.Drawing.SolidBrush ([System.Drawing.Color]::FromArgb(255, 37, 99, 235))
    $row = New-Object System.Drawing.SolidBrush ([System.Drawing.Color]::FromArgb(255, 100, 116, 139))
    $g.FillPath($hot, (New-RoundRect 122 124 104 24 8))
    $g.FillPath($row, (New-RoundRect 122 164 104 22 8))
    $g.FillPath($row, (New-RoundRect 122 202 104 22 8))

    $g.Dispose()
    $bmp
}

function Get-DibEntry([System.Drawing.Bitmap]$bmp) {
    # 32-bit BMP-format icon image: header, bottom-up BGRA rows, empty AND mask.
    $n = $bmp.Width
    $rect = New-Object System.Drawing.Rectangle 0, 0, $n, $n
    $data = $bmp.LockBits($rect, 'ReadOnly', 'Format32bppArgb')
    $pixels = New-Object byte[] ($n * $n * 4)
    [System.Runtime.InteropServices.Marshal]::Copy($data.Scan0, $pixels, 0, $pixels.Length)
    $bmp.UnlockBits($data)

    $ms = New-Object System.IO.MemoryStream
    $w = New-Object System.IO.BinaryWriter $ms
    $w.Write([int]40); $w.Write([int]$n); $w.Write([int]($n * 2)); $w.Write([int16]1); $w.Write([int16]32)
    $w.Write([int]0); $w.Write([int]($n * $n * 4)); $w.Write([int]0); $w.Write([int]0); $w.Write([int]0); $w.Write([int]0)
    for ($y = $n - 1; $y -ge 0; $y--) { $w.Write($pixels, $y * $n * 4, $n * 4) }
    $maskRow = [int]([Math]::Floor(($n + 31) / 32)) * 4
    $w.Write((New-Object byte[] ($maskRow * $n)))
    $w.Flush()
    , $ms.ToArray()
}

$sizes = 16, 20, 24, 32, 40, 48, 64, 256
$images = foreach ($s in $sizes) {
    $bmp = New-IconBitmap $s
    if ($s -eq 256) {
        $ms = New-Object System.IO.MemoryStream
        $bmp.Save($ms, [System.Drawing.Imaging.ImageFormat]::Png)
        $bytes = $ms.ToArray()
    } else {
        $bytes = Get-DibEntry $bmp
    }
    $bmp.Dispose()
    [pscustomobject]@{ Size = $s; Bytes = $bytes }
}

$fs = [System.IO.File]::Create($Out)
$w = New-Object System.IO.BinaryWriter $fs
$w.Write([int16]0); $w.Write([int16]1); $w.Write([int16]$images.Count)
$offset = 6 + 16 * $images.Count
foreach ($i in $images) {
    $dim = if ($i.Size -ge 256) { 0 } else { $i.Size }
    $w.Write([byte]$dim); $w.Write([byte]$dim); $w.Write([byte]0); $w.Write([byte]0)
    $w.Write([int16]1); $w.Write([int16]32); $w.Write([int]$i.Bytes.Length); $w.Write([int]$offset)
    $offset += $i.Bytes.Length
}
foreach ($i in $images) { $w.Write($i.Bytes) }
$w.Dispose(); $fs.Dispose()
"Wrote $Out ($((Get-Item $Out).Length) bytes, sizes: $($sizes -join ', '))"
