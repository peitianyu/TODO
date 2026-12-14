# 点开便签的「…」菜单，再点其中的一项，把结果截下来（验证弹窗用）。
# 用法： .\scripts\_probe-lan.ps1 -Exe .\bin\app_dev.exe -ItemX 206 -ItemY 198
param(
    [string]$Exe = (Join-Path $PSScriptRoot "..\bin\app_dev.exe"),
    [string]$Note = (Join-Path $env:TEMP "tp-demo\notes\20261204-101500.md"),
    [string]$Out = (Join-Path $PSScriptRoot "..\out\lan-dialog.png"),
    [int]$MenuX = 278, [int]$MenuY = 15,
    [int]$ItemX = 206, [int]$ItemY = 198,
    [switch]$List
)
$ErrorActionPreference = "Stop"
$Exe = (Resolve-Path $Exe).Path
$Note = (Resolve-Path $Note).Path

if (-not ("ProbeLan" -as [type])) {
Add-Type -AssemblyName System.Drawing
Add-Type @"
using System;
using System.Runtime.InteropServices;
public static class ProbeLan {
    [StructLayout(LayoutKind.Sequential)] public struct RECT { public int L, T, R, B; }
    [StructLayout(LayoutKind.Sequential)] public struct POINT { public int X, Y; }
    [DllImport("user32.dll")] public static extern bool SetProcessDPIAware();
    [DllImport("user32.dll")] public static extern bool SetForegroundWindow(IntPtr h);
    [DllImport("user32.dll")] public static extern bool SetCursorPos(int x, int y);
    [DllImport("user32.dll")] public static extern void mouse_event(uint f, uint dx, uint dy, uint d, int e);
    [DllImport("user32.dll")] public static extern bool GetWindowRect(IntPtr h, out RECT r);
    [DllImport("user32.dll")] public static extern bool ClientToScreen(IntPtr h, ref POINT p);
    [DllImport("user32.dll")] public static extern bool SetWindowPos(IntPtr h, IntPtr after, int x, int y, int cx, int cy, uint flags);
    [DllImport("user32.dll")] public static extern uint GetDpiForWindow(IntPtr h);
}
"@
}
[void][ProbeLan]::SetProcessDPIAware()

function Click-Client($h, $scale, [int]$x, [int]$y) {
    $pt = New-Object ProbeLan+POINT
    $pt.X = [int]($x * $scale)
    $pt.Y = [int]($y * $scale)
    [void][ProbeLan]::ClientToScreen($h, [ref]$pt)
    [void][ProbeLan]::SetCursorPos($pt.X, $pt.Y)
    Start-Sleep -Milliseconds 200
    [ProbeLan]::mouse_event(0x0002, 0, 0, 0, 0)
    Start-Sleep -Milliseconds 80
    [ProbeLan]::mouse_event(0x0004, 0, 0, 0, 0)
}

$p = if ($List) { Start-Process -FilePath $Exe -PassThru }
     else { Start-Process -FilePath $Exe -ArgumentList "--note", "`"$Note`"" -PassThru }
try {
    $h = [IntPtr]::Zero
    for ($i = 0; $i -lt 60 -and $h -eq [IntPtr]::Zero; $i++) {
        Start-Sleep -Milliseconds 100
        $p.Refresh()
        $h = $p.MainWindowHandle
    }
    if ($h -eq [IntPtr]::Zero) { throw "拿不到窗口句柄" }
    Start-Sleep -Milliseconds 600
    [void][ProbeLan]::SetWindowPos($h, [IntPtr]::new(-1), 0, 0, 0, 0, 0x0001 -bor 0x0002 -bor 0x0040)
    [void][ProbeLan]::SetForegroundWindow($h)
    Start-Sleep -Milliseconds 600
    $scale = [ProbeLan]::GetDpiForWindow($h) / 96.0

    Click-Client $h $scale $MenuX $MenuY      # 打开「…」/ 点 wifi
    if (-not $List) {
        Start-Sleep -Milliseconds 700
        Click-Client $h $scale $ItemX $ItemY  # 点菜单项
    }
    Start-Sleep -Milliseconds 1000

    $r = New-Object ProbeLan+RECT
    [void][ProbeLan]::GetWindowRect($h, [ref]$r)
    $w = $r.R - $r.L; $ht = $r.B - $r.T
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
} finally {
    Start-Sleep -Milliseconds 300
    if (!$p.HasExited) { Stop-Process -Id $p.Id -Force }
}
