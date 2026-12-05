# 验证便签编辑器里的 Markdown 快捷键：真实按键 → 自动保存 → 读回文件。
# 用法： .\tools\test-keys.ps1
$ErrorActionPreference = "Stop"

if (-not ("TpKeys1" -as [type])) {
Add-Type @"
using System;
using System.Runtime.InteropServices;
public static class TpKeys1 {
    [StructLayout(LayoutKind.Sequential)] public struct RECT { public int L, T, R, B; }
    [StructLayout(LayoutKind.Sequential)] public struct POINT { public int X, Y; }
    [DllImport("user32.dll")] public static extern bool SetProcessDPIAware();
    [DllImport("user32.dll")] public static extern bool SetForegroundWindow(IntPtr h);
    [DllImport("user32.dll")] public static extern bool SetCursorPos(int x, int y);
    [DllImport("user32.dll")] public static extern void mouse_event(uint f, uint dx, uint dy, uint d, int e);
    [DllImport("user32.dll")] public static extern void keybd_event(byte vk, byte scan, uint flags, UIntPtr extra);
    [DllImport("user32.dll")] public static extern bool ClientToScreen(IntPtr h, ref POINT p);
    [DllImport("user32.dll")] public static extern bool SetWindowPos(IntPtr h, IntPtr after, int x, int y, int cx, int cy, uint flags);
    [DllImport("user32.dll")] public static extern uint GetDpiForWindow(IntPtr h);
}
"@
}
[void][TpKeys1]::SetProcessDPIAware()

$root = Split-Path $PSScriptRoot -Parent
$dir = Join-Path $env:TEMP "tp-keys"
if (Test-Path $dir) { Remove-Item $dir -Recurse -Force }
New-Item -ItemType Directory -Force -Path (Join-Path $dir "notes") | Out-Null
$note = Join-Path $dir "notes\20261204-120000.md"
$utf8 = New-Object System.Text.UTF8Encoding($false)
[IO.File]::WriteAllText($note, "---`ncolor: yellow`n---`nhello world`n", $utf8)

$env:TODOPLUS_DIR = $dir
$exe = Join-Path $root "bin\app.exe"
$p = Start-Process -FilePath $exe -ArgumentList "--note", "`"$note`"" -PassThru

function Click-Client([IntPtr]$h, [int]$lx, [int]$ly) {
    $scale = [TpKeys1]::GetDpiForWindow($h) / 96.0
    $pt = New-Object TpKeys1+POINT
    $pt.X = [int]($lx * $scale)
    $pt.Y = [int]($ly * $scale)
    [void][TpKeys1]::ClientToScreen($h, [ref]$pt)
    [void][TpKeys1]::SetCursorPos($pt.X, $pt.Y)
    Start-Sleep -Milliseconds 150
    [TpKeys1]::mouse_event(0x0002, 0, 0, 0, 0)
    Start-Sleep -Milliseconds 60
    [TpKeys1]::mouse_event(0x0004, 0, 0, 0, 0)
    Start-Sleep -Milliseconds 250
}

function Send-Ctrl([byte]$vk) {
    [TpKeys1]::keybd_event(0x11, 0, 0, [UIntPtr]::Zero)        # Ctrl down
    Start-Sleep -Milliseconds 40
    [TpKeys1]::keybd_event($vk, 0, 0, [UIntPtr]::Zero)
    Start-Sleep -Milliseconds 40
    [TpKeys1]::keybd_event($vk, 0, 2, [UIntPtr]::Zero)         # key up
    Start-Sleep -Milliseconds 40
    [TpKeys1]::keybd_event(0x11, 0, 2, [UIntPtr]::Zero)        # Ctrl up
    Start-Sleep -Milliseconds 250
}

function Send-CtrlShift([byte]$vk) {
    [TpKeys1]::keybd_event(0x11, 0, 0, [UIntPtr]::Zero)        # Ctrl down
    [TpKeys1]::keybd_event(0x10, 0, 0, [UIntPtr]::Zero)        # Shift down
    Start-Sleep -Milliseconds 40
    [TpKeys1]::keybd_event($vk, 0, 0, [UIntPtr]::Zero)
    Start-Sleep -Milliseconds 40
    [TpKeys1]::keybd_event($vk, 0, 2, [UIntPtr]::Zero)
    Start-Sleep -Milliseconds 40
    [TpKeys1]::keybd_event(0x10, 0, 2, [UIntPtr]::Zero)
    [TpKeys1]::keybd_event(0x11, 0, 2, [UIntPtr]::Zero)
    Start-Sleep -Milliseconds 250
}

function Send-AltShift([byte]$vk) {
    [TpKeys1]::keybd_event(0x12, 0, 0, [UIntPtr]::Zero)        # Alt down
    [TpKeys1]::keybd_event(0x10, 0, 0, [UIntPtr]::Zero)        # Shift down
    Start-Sleep -Milliseconds 40
    [TpKeys1]::keybd_event($vk, 0, 0, [UIntPtr]::Zero)
    Start-Sleep -Milliseconds 40
    [TpKeys1]::keybd_event($vk, 0, 2, [UIntPtr]::Zero)
    Start-Sleep -Milliseconds 40
    [TpKeys1]::keybd_event(0x10, 0, 2, [UIntPtr]::Zero)
    [TpKeys1]::keybd_event(0x12, 0, 2, [UIntPtr]::Zero)
    Start-Sleep -Milliseconds 250
}

try {
    $h = [IntPtr]::Zero
    for ($i = 0; $i -lt 60 -and $h -eq [IntPtr]::Zero; $i++) {
        Start-Sleep -Milliseconds 100
        $p.Refresh()
        $h = $p.MainWindowHandle
    }
    if ($h -eq [IntPtr]::Zero) { throw "拿不到窗口句柄" }
    [void][TpKeys1]::SetWindowPos($h, [IntPtr]::new(-1), 0, 0, 0, 0, 0x43)
    [void][TpKeys1]::SetForegroundWindow($h)
    Start-Sleep -Milliseconds 700

    Click-Client $h 40 60          # 点进正文
    Send-Ctrl 0x42                 # Ctrl+B → ****
    Start-Sleep -Milliseconds 900
    Write-Host "[1]" ([IO.File]::ReadAllText($note, $utf8))
    Click-Client $h 200 60         # 换一行点一下，避免接着上一次的光标
    Send-Ctrl 0x49                 # Ctrl+I → **
    Start-Sleep -Milliseconds 900
    Write-Host "[2]" ([IO.File]::ReadAllText($note, $utf8))
    Click-Client $h 300 60
    Send-AltShift 0x58             # Alt+Shift+X → ~~~~
    Start-Sleep -Milliseconds 900
    Write-Host "[3]" ([IO.File]::ReadAllText($note, $utf8))
    Click-Client $h 40 90
    Send-CtrlShift 0x4C            # Ctrl+Shift+L → • 列表
    Start-Sleep -Milliseconds 1200 # 等自动保存

    Write-Host "[4]" ([IO.File]::ReadAllText($note, $utf8))
} finally {
    if (!$p.HasExited) { Stop-Process -Id $p.Id -Force }
}

