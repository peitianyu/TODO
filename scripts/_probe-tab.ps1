# 验证便签编辑器的 Tab：列表行按 Tab 应整行缩进 4 格（多级列表），并自动落盘。
# 用法： .\scripts\_probe-tab.ps1
param(
    [string]$Exe = (Join-Path $PSScriptRoot "..\bin\app_dev.exe"),
    [string]$Out = (Join-Path $PSScriptRoot "..\out\tab-list.png")
)
$ErrorActionPreference = "Stop"
$Exe = (Resolve-Path $Exe).Path

if (-not ("ProbeTab" -as [type])) {
Add-Type -AssemblyName System.Drawing
Add-Type -AssemblyName System.Windows.Forms
Add-Type @"
using System;
using System.Runtime.InteropServices;
public static class ProbeTab {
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
[void][ProbeTab]::SetProcessDPIAware()

$demo = Join-Path $env:TEMP "tp-tab"
Remove-Item $demo -Recurse -Force -ErrorAction SilentlyContinue
New-Item -ItemType Directory -Force -Path (Join-Path $demo "notes") | Out-Null
$note = Join-Path $demo "notes\20260101-000000.md"
$utf8 = New-Object System.Text.UTF8Encoding($false)
[IO.File]::WriteAllText($note, "测试便签`n- 一级`n- 待缩进", $utf8)
$env:TODOPLUS_DIR = $demo

$p = Start-Process -FilePath $Exe -ArgumentList "--note", "`"$note`"" -PassThru
try {
    $h = [IntPtr]::Zero
    for ($i = 0; $i -lt 60 -and $h -eq [IntPtr]::Zero; $i++) {
        Start-Sleep -Milliseconds 100
        $p.Refresh()
        $h = $p.MainWindowHandle
    }
    if ($h -eq [IntPtr]::Zero) { throw "拿不到窗口句柄" }
    Start-Sleep -Milliseconds 600
    [void][ProbeTab]::SetWindowPos($h, [IntPtr]::new(-1), 0, 0, 0, 0, 0x0001 -bor 0x0002 -bor 0x0040)
    [void][ProbeTab]::SetForegroundWindow($h)
    Start-Sleep -Milliseconds 600
    $scale = [ProbeTab]::GetDpiForWindow($h) / 96.0

    # 点正文中间，确保焦点在编辑器里
    $pt = New-Object ProbeTab+POINT
    $pt.X = [int](200 * $scale); $pt.Y = [int](200 * $scale)
    [void][ProbeTab]::ClientToScreen($h, [ref]$pt)
    [void][ProbeTab]::SetCursorPos($pt.X, $pt.Y)
    Start-Sleep -Milliseconds 200
    [ProbeTab]::mouse_event(0x0002, 0, 0, 0, 0)
    Start-Sleep -Milliseconds 80
    [ProbeTab]::mouse_event(0x0004, 0, 0, 0, 0)
    Start-Sleep -Milliseconds 400

    [System.Windows.Forms.SendKeys]::SendWait("^{END}")   # 光标到正文最后
    Start-Sleep -Milliseconds 300
    [System.Windows.Forms.SendKeys]::SendWait("{TAB}")    # 列表行：整行缩进一级
    Start-Sleep -Milliseconds 1200
    [System.Windows.Forms.SendKeys]::SendWait("{ENTER}")  # 续行应保留缩进 + 标记
    Start-Sleep -Milliseconds 1200
    [System.Windows.Forms.SendKeys]::SendWait("+{TAB}")   # Shift+Tab：回退一级
    Start-Sleep -Milliseconds 1500                        # 等自动保存（0.5 秒后落盘）
    [System.Windows.Forms.SendKeys]::SendWait("^{HOME}")  # 光标移开，看非光标行的层级符号
    Start-Sleep -Milliseconds 600

    $r = New-Object ProbeTab+RECT
    [void][ProbeTab]::GetWindowRect($h, [ref]$r)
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
    Write-Host "wrote $full"

    Write-Host "---- file ----"
    $text = [IO.File]::ReadAllText($note)
    $text
    Write-Host "---- check ----"
    if ($text -match "(?m)^    - 待缩进") { Write-Host "PASS: Tab 缩进了 4 格" }
    else { Write-Host "FAIL: 没有 '    - 待缩进'" }
    if ($text -match "(?m)^- \s*$") { Write-Host "PASS: Shift+Tab 退回一级" }
    else { Write-Host "FAIL: 最后一行没有退回 '- '" }
} finally {
    Start-Sleep -Milliseconds 300
    if (!$p.HasExited) { Stop-Process -Id $p.Id -Force }
}
