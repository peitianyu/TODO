# 只验证 Enter：便签预置列表行，Ctrl+End 到末尾，按 Enter，读回文件。
$ErrorActionPreference = "Stop"

if (-not ("TpEnt1" -as [type])) {
Add-Type @"
using System;
using System.Runtime.InteropServices;
public static class TpEnt1 {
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
[void][TpEnt1]::SetProcessDPIAware()

$root = Split-Path $PSScriptRoot -Parent
$case = 0
$dir = ""
$note = ""
$utf8 = New-Object System.Text.UTF8Encoding($false)
$log = Join-Path $env:TEMP "tp-enter-result.txt"
Set-Content -Path $log -Value "" -Encoding UTF8
function Say([string]$s) { Add-Content -Path $log -Value $s -Encoding UTF8 }

function Click-Client([IntPtr]$h, [int]$lx, [int]$ly) {
    $scale = [TpEnt1]::GetDpiForWindow($h) / 96.0
    $pt = New-Object TpEnt1+POINT
    $pt.X = [int]($lx * $scale); $pt.Y = [int]($ly * $scale)
    [void][TpEnt1]::ClientToScreen($h, [ref]$pt)
    [void][TpEnt1]::SetCursorPos($pt.X, $pt.Y)
    Start-Sleep -Milliseconds 150
    [TpEnt1]::mouse_event(0x0002, 0, 0, 0, 0)
    Start-Sleep -Milliseconds 60
    [TpEnt1]::mouse_event(0x0004, 0, 0, 0, 0)
    Start-Sleep -Milliseconds 250
}
function Key-Down([byte]$vk) { [TpEnt1]::keybd_event($vk, 0, 0, [UIntPtr]::Zero) }
function Key-Up([byte]$vk) { [TpEnt1]::keybd_event($vk, 0, 2, [UIntPtr]::Zero) }

function Run([string]$body, [string]$expect, [string]$absent = "") {
    $script:case++
    $script:dir = Join-Path $env:TEMP "tp-enter-$($script:case)"
    if (Test-Path $script:dir) { Remove-Item $script:dir -Recurse -Force }
    New-Item -ItemType Directory -Force -Path (Join-Path $script:dir "notes") | Out-Null
    $script:note = Join-Path $script:dir "notes\20261204-120000.md"
    [IO.File]::WriteAllText($script:note, "---`ncolor: yellow`n---`n$body", $utf8)
    $env:TODOPLUS_DIR = $dir
    $exe = Join-Path $root "bin\app_dev.exe"
    $p = Start-Process -FilePath $exe -ArgumentList "--note", "`"$note`"" -PassThru
    try {
        $h = [IntPtr]::Zero
        for ($i = 0; $i -lt 60 -and $h -eq [IntPtr]::Zero; $i++) {
            Start-Sleep -Milliseconds 100; $p.Refresh(); $h = $p.MainWindowHandle
        }
        [void][TpEnt1]::SetWindowPos($h, [IntPtr]::new(-1), 0, 0, 0, 0, 0x43)
        [void][TpEnt1]::SetForegroundWindow($h)
        Start-Sleep -Milliseconds 800
        Click-Client $h 120 80
        Key-Down 0x11; Key-Down 0x23; Start-Sleep -Milliseconds 60; Key-Up 0x23; Key-Up 0x11   # Ctrl+End
        Start-Sleep -Milliseconds 500
        Key-Down 0x0D; Start-Sleep -Milliseconds 60; Key-Up 0x0D
        Start-Sleep -Milliseconds 3000
        $text = [IO.File]::ReadAllText($script:note, $utf8)
        $ok = $text.Contains($expect)
        if ($absent) { $ok = $ok -and (-not $text.Contains($absent)) }
        Write-Host ("'{0}' -> expect '{1}': {2}" -f ($body -replace "`n", "\n"), ($expect -replace "`n", "\n"), $(if ($ok) { "PASS" } else { "FAIL" }))
        Write-Host ("  got: " + ($text -replace "`r?`n", "\n"))
        Say ("'{0}' -> expect '{1}': {2}" -f ($body -replace "`n", "\n"), ($expect -replace "`n", "\n"), $(if ($ok) { "PASS" } else { "FAIL" }))
        Say ("  got: " + ($text -replace "`r?`n", "\n"))
        return $ok
    } finally {
        if (!$p.HasExited) { Stop-Process -Id $p.Id -Force }
        $p.WaitForExit(3000) | Out-Null
        Start-Sleep -Milliseconds 600
    }
}

$pass = $true
$pass = (Run "1. a" "1. a`n2. ") -and $pass
$pass = (Run "- a" "- a`n- ") -and $pass
$pass = (Run "- [ ] a" "- [ ] a`n- [ ] ") -and $pass
$pass = (Run "3) a" "3) a`n4) ") -and $pass
$pass = (Run "9. a`n10. b" "9. a`n10. b`n11. ") -and $pass
# 空列表项上回车：结束列表，标记被删掉（文件里不应再出现 "- "）
$pass = (Run "- " "" "- ") -and $pass
Say ("ALL: " + $(if ($pass) { "PASS" } else { "FAIL" }))
Write-Host ("ALL: " + $(if ($pass) { "PASS" } else { "FAIL" }))
