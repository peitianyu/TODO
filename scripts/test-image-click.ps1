# 验证：便签里粘贴的图片，点一下就开大图查看器。
# 用法： .\scripts\test-image-click.ps1   → 临时目录里出 before.png / after.png
param(
    [string]$OutDir = (Join-Path $env:TEMP "tp-imgclick")
)

$ErrorActionPreference = "Stop"
Add-Type -AssemblyName System.Drawing

if (-not ("TpImg" -as [type])) {
Add-Type @"
using System;
using System.Runtime.InteropServices;
public static class TpImg {
    [StructLayout(LayoutKind.Sequential)] public struct RECT { public int L, T, R, B; }
    [StructLayout(LayoutKind.Sequential)] public struct POINT { public int X, Y; }
    [DllImport("user32.dll")] public static extern bool SetProcessDPIAware();
    [DllImport("user32.dll")] public static extern bool SetForegroundWindow(IntPtr h);
    [DllImport("user32.dll")] public static extern bool SetWindowPos(IntPtr h, IntPtr after, int x, int y, int cx, int cy, uint flags);
    [DllImport("user32.dll")] public static extern bool SetCursorPos(int x, int y);
    [DllImport("user32.dll")] public static extern bool GetWindowRect(IntPtr h, ref RECT r);
    [DllImport("user32.dll")] public static extern bool GetClientRect(IntPtr h, ref RECT r);
    [DllImport("user32.dll")] public static extern bool ClientToScreen(IntPtr h, ref POINT p);
    [DllImport("user32.dll")] public static extern bool PrintWindow(IntPtr h, IntPtr hdc, uint flags);
    [DllImport("user32.dll")] public static extern void mouse_event(uint flags, int dx, int dy, int data, UIntPtr extra);
    public delegate bool EnumProc(IntPtr h, IntPtr l);
    [DllImport("user32.dll")] public static extern bool EnumWindows(EnumProc cb, IntPtr p);
    [DllImport("user32.dll")] public static extern uint GetWindowThreadProcessId(IntPtr h, out uint pid);
    [DllImport("user32.dll")] public static extern bool IsWindowVisible(IntPtr h);
    public static IntPtr FindMain(uint pid) {
        IntPtr found = IntPtr.Zero;
        EnumWindows((h, l) => {
            uint p; GetWindowThreadProcessId(h, out p);
            if (p == pid && IsWindowVisible(h)) {
                RECT r = new RECT(); GetWindowRect(h, ref r);
                if (r.R - r.L > 200 && r.B - r.T > 200) { found = h; return false; }
            }
            return true;
        }, IntPtr.Zero);
        return found;
    }
    public static void Click(int x, int y) {
        SetCursorPos(x, y);
        System.Threading.Thread.Sleep(120);
        mouse_event(0x0002, 0, 0, 0, UIntPtr.Zero);   /* LEFTDOWN */
        System.Threading.Thread.Sleep(60);
        mouse_event(0x0004, 0, 0, 0, UIntPtr.Zero);   /* LEFTUP */
    }
}
"@
}
[void][TpImg]::SetProcessDPIAware()

$root = Split-Path $PSScriptRoot -Parent
$exe = Join-Path $root "bin\app_dev.exe"
if (-not (Test-Path $exe)) { $exe = Join-Path $root "bin\app.exe" }
if (-not (Test-Path $exe)) { throw "先跑 .\build-win.ps1 dev 或 release" }

if (Test-Path $OutDir) { Remove-Item $OutDir -Recurse -Force }
New-Item -ItemType Directory -Force -Path (Join-Path $OutDir "notes\assets") | Out-Null

# 造一张 400x300 的测试图：四角不同颜色，缩放后一眼能看出是否放大
$bmp = New-Object System.Drawing.Bitmap 400, 300
$g = [System.Drawing.Graphics]::FromImage($bmp)
$g.Clear([System.Drawing.Color]::FromArgb(250, 240, 200))
$br = New-Object System.Drawing.SolidBrush ([System.Drawing.Color]::FromArgb(60, 130, 220))
$g.FillRectangle($br, 40, 40, 160, 100)
$br.Dispose()
$pen = New-Object System.Drawing.Pen ([System.Drawing.Color]::FromArgb(200, 60, 60)), 6
$g.DrawRectangle($pen, 20, 20, 360, 260)
$pen.Dispose()
$font = New-Object System.Drawing.Font "Segoe UI", 36
$g.DrawString("400x300", $font, [System.Drawing.Brushes]::Black, 20, 180)
$g.Dispose()
$bmp.Save((Join-Path $OutDir "notes\assets\test.png"), [System.Drawing.Imaging.ImageFormat]::Png)
$bmp.Dispose(); $font.Dispose()

$note = Join-Path $OutDir "notes\20261209-160000.md"
$utf8 = New-Object System.Text.UTF8Encoding($false)
[IO.File]::WriteAllText($note, @"
---
color: yellow
---
图片测试
![](assets/test.png)
点图片看大图
"@, $utf8)

$env:TODOPLUS_DIR = (Join-Path $OutDir "")
$p = Start-Process -FilePath $exe -ArgumentList "--note", "`"$note`"" -PassThru
$h = [IntPtr]::Zero
for ($i = 0; $i -lt 40 -and $h -eq [IntPtr]::Zero; $i++) {
    Start-Sleep -Milliseconds 150
    $h = [TpImg]::FindMain([uint32]$p.Id)
}
if ($h -eq [IntPtr]::Zero) { throw "拿不到窗口句柄" }
Start-Sleep -Milliseconds 1200
[void][TpImg]::SetWindowPos($h, [IntPtr]::Zero, 80, 60, 640, 720, 0x0004)
Start-Sleep -Milliseconds 700

function Save-Shot([IntPtr]$h, [string]$name) {
    $wr = New-Object TpImg+RECT
    [void][TpImg]::GetWindowRect($h, [ref]$wr)
    $cr = New-Object TpImg+RECT
    [void][TpImg]::GetClientRect($h, [ref]$cr)
    $pt = New-Object TpImg+POINT
    [void][TpImg]::ClientToScreen($h, [ref]$pt)
    $w = $wr.R - $wr.L; $ht = $wr.B - $wr.T
    $b = New-Object System.Drawing.Bitmap $w, $ht
    $gr = [System.Drawing.Graphics]::FromImage($b)
    $hdc = $gr.GetHdc()
    [void][TpImg]::PrintWindow($h, $hdc, 2)
    $gr.ReleaseHdc($hdc); $gr.Dispose()
    $rect = New-Object System.Drawing.Rectangle ($pt.X - $wr.L), ($pt.Y - $wr.T), $cr.R, $cr.B
    $crop = $b.Clone($rect, $b.PixelFormat)
    $path = Join-Path $OutDir $name
    $crop.Save($path, [System.Drawing.Imaging.ImageFormat]::Png)
    $crop.Dispose(); $b.Dispose()
    Write-Host ("wrote {0}  ({1}x{2})" -f $path, $cr.R, $cr.B)
}

[void][TpImg]::SetForegroundWindow($h)
Start-Sleep -Milliseconds 300
[void][TpImg]::SetCursorPos(4, 4)
Start-Sleep -Milliseconds 250
Save-Shot $h "before.png"

# 客户端坐标：图在正文第 2 行，左上角大约 (16, 标题栏 + 6 + 27 + 2)
$cr = New-Object TpImg+RECT
[void][TpImg]::GetClientRect($h, [ref]$cr)
$pt = New-Object TpImg+POINT
[void][TpImg]::ClientToScreen($h, [ref]$pt)
$cx = [int]($pt.X + 90)
$cy = [int]($pt.Y + 190)
Write-Host ("click at {0},{1}" -f $cx, $cy)
[TpImg]::Click($cx, $cy)
Start-Sleep -Milliseconds 1000
[void][TpImg]::SetCursorPos(4, 4)
Start-Sleep -Milliseconds 400
Save-Shot $h "after.png"

Stop-Process -Id $p.Id -Force
