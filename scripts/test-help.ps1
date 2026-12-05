# 验证 F1 / 底栏 ? 的快捷键面板：真实按键 → 截图
param([string]$Mode = "f1", [switch]$List, [switch]$Sticker)
$ErrorActionPreference = "Stop"

if (-not ("TpF1" -as [type])) {
Add-Type -AssemblyName System.Drawing
Add-Type @"
using System;
using System.Runtime.InteropServices;
public static class TpF1 {
    [StructLayout(LayoutKind.Sequential)] public struct RECT { public int L, T, R, B; }
    [StructLayout(LayoutKind.Sequential)] public struct POINT { public int X, Y; }
    [DllImport("user32.dll")] public static extern bool SetProcessDPIAware();
    [DllImport("user32.dll")] public static extern bool SetForegroundWindow(IntPtr h);
    [DllImport("user32.dll")] public static extern void keybd_event(byte vk, byte scan, uint flags, UIntPtr extra);
    [DllImport("user32.dll")] public static extern bool SetCursorPos(int x, int y);
    [DllImport("user32.dll")] public static extern bool GetWindowRect(IntPtr h, ref RECT r);
    [DllImport("user32.dll")] public static extern bool GetClientRect(IntPtr h, ref RECT r);
    [DllImport("user32.dll")] public static extern bool ClientToScreen(IntPtr h, ref POINT p);
    [DllImport("user32.dll")] public static extern bool PrintWindow(IntPtr h, IntPtr hdc, uint flags);
    [DllImport("user32.dll")] public static extern void mouse_event(uint f, int dx, int dy, int d, int e);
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
    [DllImport("user32.dll")] public static extern uint GetDpiForWindow(IntPtr h);
}
"@
}
[void][TpF1]::SetProcessDPIAware()

$root = Split-Path $PSScriptRoot -Parent
if (-not $PSScriptRoot) { $root = "d:\work\cui_test\todo" }
$dir = Join-Path $env:TEMP "tp-help"
if (Test-Path $dir) { Remove-Item $dir -Recurse -Force }
New-Item -ItemType Directory -Force -Path (Join-Path $dir "notes") | Out-Null
$note = Join-Path $dir "notes\20261205-100000.md"
$front = if ($Sticker) { "---`ncolor: yellow`nsticker: true`n---`n" } else { "---`ncolor: yellow`n---`n" }
[IO.File]::WriteAllText($note, $front + "工作清单`n☐ 写周报 @started(12-05 09:00) @est(1h)`n☐ 回邮件`n", (New-Object System.Text.UTF8Encoding($false)))

$env:TODOPLUS_DIR = $dir
$exe = Join-Path $root "bin\app_dev.exe"
$outDir = Join-Path $root "out"
New-Item -ItemType Directory -Force -Path $outDir | Out-Null

if ($List) {
    $p = Start-Process -FilePath $exe -PassThru
} else {
    $p = Start-Process -FilePath $exe -ArgumentList "--note", "`"$note`"" -PassThru
}
for ($i = 0; $i -lt 40 -and $p.MainWindowHandle -eq 0; $i++) { Start-Sleep -Milliseconds 100; $p.Refresh() }
$h = $p.MainWindowHandle
for ($i = 0; $i -lt 20 -and $h -eq 0; $i++) {
    Start-Sleep -Milliseconds 150
    $h = [TpF1]::FindMain([uint32]$p.Id)
}
if ($h -eq 0) { throw "window not found" }
Start-Sleep -Milliseconds 600

$wr = New-Object TpF1+RECT; [void][TpF1]::GetWindowRect($h, [ref]$wr)
$cr = New-Object TpF1+RECT; [void][TpF1]::GetClientRect($h, [ref]$cr)
$scale = [TpF1]::GetDpiForWindow($h) / 96.0
Write-Host ("win=({0},{1})-({2},{3}) client={4}x{5} scale={6}" -f $wr.L, $wr.T, $wr.R, $wr.B, $cr.R, $cr.B, $scale)

function Shot([string]$name) {
    $r = New-Object TpF1+RECT
    [void][TpF1]::GetWindowRect($h, [ref]$r)
    $w = $r.R - $r.L; $ht = $r.B - $r.T
    $bmp = New-Object System.Drawing.Bitmap $w, $ht
    $g = [System.Drawing.Graphics]::FromImage($bmp)
    $hdc = $g.GetHdc()
    [void][TpF1]::PrintWindow($h, $hdc, 2)
    $g.ReleaseHdc($hdc); $g.Dispose()
    $path = Join-Path $outDir $name
    $bmp.Save($path, [System.Drawing.Imaging.ImageFormat]::Png)
    $bmp.Dispose()
    Write-Host "wrote $path"
}

function TapF1 {
    [void][TpF1]::SetForegroundWindow($h)
    Start-Sleep -Milliseconds 150
    [TpF1]::keybd_event(0x70, 0, 0, [UIntPtr]::Zero)
    Start-Sleep -Milliseconds 60
    [TpF1]::keybd_event(0x70, 0, 2, [UIntPtr]::Zero)
    Start-Sleep -Milliseconds 400
}

function Click-Client([int]$lx, [int]$ly) {
    $pt = New-Object TpF1+POINT
    $pt.X = [int]($lx * $scale); $pt.Y = [int]($ly * $scale)
    [void][TpF1]::ClientToScreen($h, [ref]$pt)
    [void][TpF1]::SetCursorPos($pt.X, $pt.Y)
    Start-Sleep -Milliseconds 200
    [TpF1]::mouse_event(0x0002, 0, 0, 0, 0)
    Start-Sleep -Milliseconds 60
    [TpF1]::mouse_event(0x0004, 0, 0, 0, 0)
    Start-Sleep -Milliseconds 400
}

function Hover-Client([int]$lx, [int]$ly) {
    $pt = New-Object TpF1+POINT
    $pt.X = [int]($lx * $scale); $pt.Y = [int]($ly * $scale)
    [void][TpF1]::ClientToScreen($h, [ref]$pt)
    [void][TpF1]::SetCursorPos($pt.X, $pt.Y)
    Start-Sleep -Milliseconds 900
}

switch ($Mode) {
    "f1" {
        Shot "help-0-initial.png"
        TapF1
        Shot "help-1-f1-open.png"
        TapF1
        Shot "help-2-f1-close.png"
    }    "hover" {
        Hover-Client 358 405
        Shot "help-3-hover.png"
    }
    "click" {
        Click-Client 358 405
        Shot "help-4-click.png"
    }
    "wheel" {
        Click-Client 358 405
        Hover-Client 190 210
        [TpF1]::mouse_event(0x0800, 0, 0, -720, 0)
        Start-Sleep -Milliseconds 500
        Shot "help-5-wheel.png"
    }
    default { throw "unknown mode $Mode" }
}

Start-Sleep -Milliseconds 300
$p.Kill()
Write-Host "done"
