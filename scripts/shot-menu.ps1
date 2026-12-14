# 用真实鼠标输入打开便签的「…」菜单，再把窗口截成 PNG。
# 用法： .\tools\shot-menu.ps1 [便签文件] [输出png]
param(
    [string]$Note = (Join-Path $env:TEMP "tp-demo\notes\20261204-101500.md"),
    [string]$Out = (Join-Path $PSScriptRoot "..\out\menu.png"),
    [string]$Exe = "",
    [switch]$List,
    [switch]$Close,
    [switch]$Plain
)

$ErrorActionPreference = "Stop"

if (-not ("ShotWin4" -as [type])) {
Add-Type -AssemblyName System.Drawing
Add-Type @"
using System;
using System.Runtime.InteropServices;
public static class ShotWin4 {
    [StructLayout(LayoutKind.Sequential)] public struct RECT { public int L, T, R, B; }
    [StructLayout(LayoutKind.Sequential)] public struct POINT { public int X, Y; }
    [DllImport("user32.dll")] public static extern bool SetProcessDPIAware();
    [DllImport("user32.dll")] public static extern bool SetForegroundWindow(IntPtr h);
    [DllImport("user32.dll")] public static extern bool SetCursorPos(int x, int y);
    [DllImport("user32.dll")] public static extern void mouse_event(uint f, uint dx, uint dy, uint d, int e);
    [DllImport("user32.dll")] public static extern void keybd_event(byte vk, byte scan, uint flags, UIntPtr extra);
    [DllImport("user32.dll")] public static extern bool GetWindowRect(IntPtr h, out RECT r);
    [DllImport("user32.dll")] public static extern bool ClientToScreen(IntPtr h, ref POINT p);
    [DllImport("user32.dll")] public static extern bool SetWindowPos(IntPtr h, IntPtr after, int x, int y, int cx, int cy, uint flags);
    [DllImport("user32.dll")] public static extern uint GetDpiForWindow(IntPtr h);
}
"@
}

[void][ShotWin4]::SetProcessDPIAware()

$exe = if ($Exe) { $Exe } else { Join-Path $PSScriptRoot "..\bin\app.exe" }
if (!(Test-Path $exe)) { throw "找不到 $exe" }
if ($List) {
    $p = Start-Process -FilePath $exe -PassThru
} else {
    $p = Start-Process -FilePath $exe -ArgumentList "--note", "`"$Note`"" -PassThru
}
try {
    $h = [IntPtr]::Zero
    for ($i = 0; $i -lt 60 -and $h -eq [IntPtr]::Zero; $i++) {
        Start-Sleep -Milliseconds 100
        $p.Refresh()
        $h = $p.MainWindowHandle
    }
    if ($h -eq [IntPtr]::Zero) { throw "拿不到窗口句柄" }
    Start-Sleep -Milliseconds 600
    [void][ShotWin4]::SetWindowPos($h, [IntPtr]::new(-1), 0, 0, 0, 0, 0x0001 -bor 0x0002 -bor 0x0040)
    [void][ShotWin4]::SetForegroundWindow($h)
    Start-Sleep -Milliseconds 600

    # 「…」按钮：客户区逻辑坐标 (313, 20) → 物理像素 → 屏幕坐标
    if ($List -or $Plain) {
        Start-Sleep -Milliseconds 800
    } else {
    $scale = [ShotWin4]::GetDpiForWindow($h) / 96.0
    $pt = New-Object ShotWin4+POINT
    $pt.X = [int](278 * $scale)   # 「…」中心：标题栏右侧三钮靠左那个
    $pt.Y = [int](15 * $scale)
    if ($Close) { $pt.X = [int](357 * $scale) }
    [void][ShotWin4]::ClientToScreen($h, [ref]$pt)
    Write-Host "click at screen $($pt.X),$($pt.Y)"

    [void][ShotWin4]::SetCursorPos($pt.X, $pt.Y)
    Start-Sleep -Milliseconds 250
    [ShotWin4]::mouse_event(0x0002, 0, 0, 0, 0)   # LEFTDOWN
    Start-Sleep -Milliseconds 80
    [ShotWin4]::mouse_event(0x0004, 0, 0, 0, 0)   # LEFTUP
    Start-Sleep -Milliseconds 800
    }

    $p.Refresh()
    if ($p.HasExited) {
        Write-Host "exited=True（窗口已关闭）"
        return
    }
    $r = New-Object ShotWin4+RECT
    [void][ShotWin4]::GetWindowRect($h, [ref]$r)
    $w = $r.R - $r.L
    $ht = $r.B - $r.T
    $bmp = New-Object System.Drawing.Bitmap $w, $ht
    $g = [System.Drawing.Graphics]::FromImage($bmp)
    $g.CopyFromScreen($r.L, $r.T, 0, 0, (New-Object System.Drawing.Size $w, $ht))
    $g.Dispose()
    $full = [System.IO.Path]::GetFullPath($Out)
    $dir = Split-Path $full -Parent
    if (!(Test-Path $dir)) { New-Item -ItemType Directory -Force -Path $dir | Out-Null }
    $bmp.Save($full, [System.Drawing.Imaging.ImageFormat]::Png)
    $bmp.Dispose()
    Write-Host "wrote $full  ${w}x${ht} px"
    Start-Sleep -Milliseconds 500
    $p.Refresh()
    Write-Host "exited=$($p.HasExited)"
} finally {
    if (!$p.HasExited) { Stop-Process -Id $p.Id -Force }
}

