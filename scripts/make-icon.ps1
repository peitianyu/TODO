# 生成应用图标 src\app.ico（便签 + 勾），纯 .NET 绘制 + 手写 ICO 容器。
# 用法： .\scripts\make-icon.ps1
param([string]$Out = (Join-Path (Split-Path $PSScriptRoot -Parent) "src\app.ico"))

$ErrorActionPreference = "Stop"
Add-Type -AssemblyName System.Drawing

# 极简设计：圆角便签 + 深色对勾
$sizes = @(16, 20, 24, 32, 40, 48, 64, 128, 256)
$bg     = [System.Drawing.Color]::FromArgb(255, 246, 196, 83)    # 暖黄
$fg     = [System.Drawing.Color]::FromArgb(255, 62, 50, 24)      # 深棕
$fold   = [System.Drawing.Color]::FromArgb(255, 232, 172, 52)    # 折角阴影

function New-IconBitmap([int]$s) {
    $bmp = New-Object System.Drawing.Bitmap $s, $s, ([System.Drawing.Imaging.PixelFormat]::Format32bppArgb)
    $g = [System.Drawing.Graphics]::FromImage($bmp)
    $g.SmoothingMode = [System.Drawing.Drawing2D.SmoothingMode]::AntiAlias
    $g.Clear([System.Drawing.Color]::Transparent)
    $u = $s / 256.0

    # 圆角方块
    $m = 6 * $u
    $radius = 46 * $u
    $d = $radius * 2
    $x = $m; $y = $m; $w = $s - 2 * $m; $h = $s - 2 * $m
    $path = New-Object System.Drawing.Drawing2D.GraphicsPath
    $path.AddArc($x, $y, $d, $d, 180, 90)
    $path.AddArc($x + $w - $d, $y, $d, $d, 270, 90)
    $path.AddArc($x + $w - $d, $y + $h - $d, $d, $d, 0, 90)
    $path.AddArc($x, $y + $h - $d, $d, $d, 90, 90)
    $path.CloseFigure()
    $brush = New-Object System.Drawing.SolidBrush $bg
    $g.FillPath($brush, $path)

    # 右下折角
    if ($s -ge 32) {
        $c = 58 * $u
        $tri = @(
            (New-Object System.Drawing.PointF (($x + $w - $c), ($y + $h))),
            (New-Object System.Drawing.PointF (($x + $w), ($y + $h - $c))),
            (New-Object System.Drawing.PointF (($x + $w), ($y + $h)))
        )
        $fb = New-Object System.Drawing.SolidBrush $fold
        $g.FillPolygon($fb, $tri)
        $fb.Dispose()
    }

    # 对勾
    $penW = [Math]::Max(2.0, 30 * $u)
    $pen = New-Object System.Drawing.Pen $fg, $penW
    $pen.StartCap = [System.Drawing.Drawing2D.LineCap]::Round
    $pen.EndCap = [System.Drawing.Drawing2D.LineCap]::Round
    $pen.LineJoin = [System.Drawing.Drawing2D.LineJoin]::Round
    $g.DrawLines($pen, [System.Drawing.PointF[]]@(
        (New-Object System.Drawing.PointF (72 * $u), (130 * $u)),
        (New-Object System.Drawing.PointF (112 * $u), (170 * $u)),
        (New-Object System.Drawing.PointF (186 * $u), (86 * $u))
    ))
    $pen.Dispose()
    $brush.Dispose()
    $path.Dispose()
    $g.Dispose()
    return $bmp
}

# 每张图 → 32 位 BGRA（自下而上）+ 1 位 AND 掩码
function Get-IconData([System.Drawing.Bitmap]$bmp) {
    $s = $bmp.Width
    $rect = New-Object System.Drawing.Rectangle 0, 0, $s, $s
    $data = $bmp.LockBits($rect, [System.Drawing.Imaging.ImageLockMode]::ReadOnly,
                          [System.Drawing.Imaging.PixelFormat]::Format32bppArgb)
    $stride = $data.Stride
    $buf = New-Object byte[] ($stride * $s)
    [System.Runtime.InteropServices.Marshal]::Copy($data.Scan0, $buf, 0, $buf.Length)
    $bmp.UnlockBits($data)

    $maskStride = [int]([Math]::Floor(($s + 31) / 32) * 4)
    $ms = New-Object System.IO.MemoryStream
    $bw = New-Object System.IO.BinaryWriter $ms
    # BITMAPINFOHEADER
    $bw.Write([UInt32]40); $bw.Write([Int32]$s); $bw.Write([Int32]($s * 2))
    $bw.Write([UInt16]1); $bw.Write([UInt16]32); $bw.Write([UInt32]0)
    $bw.Write([UInt32]($s * $s * 4)); $bw.Write([Int32]0); $bw.Write([Int32]0)
    $bw.Write([UInt32]0); $bw.Write([UInt32]0)
    for ($row = $s - 1; $row -ge 0; $row--) { $bw.Write($buf, $row * $stride, $s * 4) }
    $zero = New-Object byte[] ($maskStride * $s)
    $bw.Write($zero, 0, $zero.Length)
    $bw.Flush()
    $bytes = $ms.ToArray()
    $bw.Dispose(); $ms.Dispose()
    return $bytes
}

$blobs = @()
foreach ($s in $sizes) {
    $bmp = New-IconBitmap $s
    $blobs += , (Get-IconData $bmp)
    $bmp.Dispose()
}

$outDir = Split-Path $Out -Parent
if (!(Test-Path $outDir)) { New-Item -ItemType Directory -Force -Path $outDir | Out-Null }

$fs = [System.IO.File]::Create($Out)
$bw = New-Object System.IO.BinaryWriter $fs
$bw.Write([UInt16]0); $bw.Write([UInt16]1); $bw.Write([UInt16]$sizes.Count)
$offset = 6 + 16 * $sizes.Count
for ($i = 0; $i -lt $sizes.Count; $i++) {
    $s = $sizes[$i]
    $bw.Write([byte]($(if ($s -ge 256) { 0 } else { $s })))
    $bw.Write([byte]($(if ($s -ge 256) { 0 } else { $s })))
    $bw.Write([byte]0); $bw.Write([byte]0)
    $bw.Write([UInt16]1); $bw.Write([UInt16]32)
    $bw.Write([UInt32]$blobs[$i].Length)
    $bw.Write([UInt32]$offset)
    $offset += $blobs[$i].Length
}
foreach ($b in $blobs) { $bw.Write($b, 0, $b.Length) }
$bw.Flush(); $bw.Dispose(); $fs.Dispose()

Write-Host "wrote $Out  ($($sizes -join ', '))"
