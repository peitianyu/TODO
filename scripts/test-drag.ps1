# 验证列表拖拽重排：真实鼠标按住卡片拖到别处松手 → 读回 front matter 的 order:。
# 用法： .\scripts\test-drag.ps1            # 建 4 条便签，把第 1 张拖到最下面
#        .\scripts\test-drag.ps1 -Click    # 回归：普通点击仍然打开便签窗口（进程数 2）
#        .\scripts\test-drag.ps1 -Shot      # 只开窗截图（out\drag-before.png）
param([switch]$Shot, [switch]$Click)
$ErrorActionPreference = "Stop"

if (-not ("TpDrag" -as [type])) {
Add-Type @"
using System;
using System.Collections.Generic;
using System.Runtime.InteropServices;
using System.Text;
public static class TpDrag {
    [StructLayout(LayoutKind.Sequential)] public struct POINT { public int X, Y; }
    [StructLayout(LayoutKind.Sequential)] public struct RECT { public int L, T, R, B; }
    public delegate bool EnumProc(IntPtr h, IntPtr lp);
    [DllImport("user32.dll")] public static extern bool SetProcessDPIAware();
    [DllImport("user32.dll")] public static extern bool SetForegroundWindow(IntPtr h);
    [DllImport("user32.dll")] public static extern bool SetCursorPos(int x, int y);
    [DllImport("user32.dll")] public static extern void mouse_event(uint f, int dx, int dy, uint d, IntPtr e);
    [DllImport("user32.dll")] public static extern bool ClientToScreen(IntPtr h, ref POINT p);
    [DllImport("user32.dll")] public static extern bool SetWindowPos(IntPtr h, IntPtr after, int x, int y, int cx, int cy, uint flags);
    [DllImport("user32.dll")] public static extern uint GetDpiForWindow(IntPtr h);
    [DllImport("user32.dll")] public static extern bool GetWindowRect(IntPtr h, out RECT r);
    [DllImport("user32.dll")] public static extern bool IsWindowVisible(IntPtr h);
    [DllImport("user32.dll")] public static extern uint GetWindowThreadProcessId(IntPtr h, out uint pid);
    [DllImport("user32.dll")] public static extern int GetWindowTextLength(IntPtr h);
    [DllImport("user32.dll", CharSet=CharSet.Unicode)] public static extern int GetClassName(IntPtr h, StringBuilder sb, int cap);
    [DllImport("user32.dll")] public static extern bool EnumWindows(EnumProc cb, IntPtr lp);
    public static List<IntPtr> OfProcess(uint pid) {
        var list = new List<IntPtr>();
        EnumWindows((h, lp) => {
            uint p; GetWindowThreadProcessId(h, out p);
            if (p != pid || !IsWindowVisible(h)) return true;
            var sb = new StringBuilder(256);
            GetClassName(h, sb, 256);
            if (GetWindowTextLength(h) > 0 || sb.ToString().Contains("CUI")) list.Add(h);
            return true;
        }, IntPtr.Zero);
        return list;
    }
}
"@
}
[void][TpDrag]::SetProcessDPIAware()

$root = Split-Path $PSScriptRoot -Parent
$dir = Join-Path $env:TEMP "tp-drag"
if (Test-Path $dir) { Remove-Item $dir -Recurse -Force }
New-Item -ItemType Directory -Force -Path (Join-Path $dir "notes") | Out-Null

# 4 条便签：文件名就是排序的兜底依据，标题用来在截图里认人
$utf8 = New-Object System.Text.UTF8Encoding($false)
$names = @("20261201-100000", "20261202-100000", "20261203-100000", "20261204-100000")
for ($i = 0; $i -lt $names.Count; $i++) {
    $p = Join-Path $dir ("notes\" + $names[$i] + ".md")
    [IO.File]::WriteAllText($p, "---`ncolor: yellow`n---`n第 $($i + 1) 张`n", $utf8)
    Start-Sleep -Milliseconds 60     # 让 mtime 分出先后
}

$env:TODOPLUS_DIR = $dir
$exe = Join-Path $root "bin\app_dev.exe"
$p = Start-Process -FilePath $exe -PassThru

function Find-Window([int]$ProcId, [int]$TimeoutMs = 5000) {
    $deadline = (Get-Date).AddMilliseconds($TimeoutMs)
    while ((Get-Date) -lt $deadline) {
        $ws = [TpDrag]::OfProcess([uint32]$ProcId)
        if ($ws.Count -gt 0) { return $ws[0] }
        Start-Sleep -Milliseconds 100
    }
    return [IntPtr]::Zero
}

function Screen-Point([IntPtr]$H, [int]$Cx, [int]$Cy) {
    $pt = New-Object TpDrag+POINT
    $pt.X = $Cx; $pt.Y = $Cy
    [void][TpDrag]::ClientToScreen($H, [ref]$pt)
    return $pt
}

function Save-Shot([IntPtr]$H, [string]$Path) {
    $r = New-Object TpDrag+RECT
    [void][TpDrag]::GetWindowRect($H, [ref]$r)
    $w = $r.R - $r.L; $h = $r.B - $r.T
    $bmp = New-Object System.Drawing.Bitmap $w, $h
    $g = [System.Drawing.Graphics]::FromImage($bmp)
    $g.CopyFromScreen($r.L, $r.T, 0, 0, (New-Object System.Drawing.Size $w, $h))
    $g.Dispose()
    $bmp.Save($Path)
    $bmp.Dispose()
}

try {
    $h = Find-Window $p.Id
    if ($h -eq [IntPtr]::Zero) { throw "没找到列表窗口" }
    [void][TpDrag]::SetWindowPos($h, [IntPtr]::new(-1), 0, 0, 0, 0, 0x43)
    [void][TpDrag]::SetForegroundWindow($h)
    Start-Sleep -Milliseconds 1200

    $out = Join-Path $root "out"
    New-Item -ItemType Directory -Force -Path $out | Out-Null
    Save-Shot $h (Join-Path $out "drag-before.png")
    if ($Shot) { Write-Host "截图：out\drag-before.png"; return }

    # 第 1 张卡片（列表从上往下第一张，逻辑 y≈177）
    $scale = [TpDrag]::GetDpiForWindow($h) / 96.0
    $from = Screen-Point $h ([int](200 * $scale)) ([int](177 * $scale))
    $to   = Screen-Point $h ([int](200 * $scale)) ([int](450 * $scale))

    [void][TpDrag]::SetCursorPos($from.X, $from.Y)
    Start-Sleep -Milliseconds 200
    [TpDrag]::mouse_event(0x0002, 0, 0, 0, [IntPtr]::Zero)      # 按下
    Start-Sleep -Milliseconds 120

    if (-not $Click) {
        # 分几步移动，像真人拖拽（一次跳到底会被当成点击）
        for ($s = 1; $s -le 10; $s++) {
            $x = [int]($from.X + ($to.X - $from.X) * $s / 10)
            $y = [int]($from.Y + ($to.Y - $from.Y) * $s / 10)
            [void][TpDrag]::SetCursorPos($x, $y)
            Start-Sleep -Milliseconds 60
        }
        Start-Sleep -Milliseconds 200
    }
    [TpDrag]::mouse_event(0x0004, 0, 0, 0, [IntPtr]::Zero)      # 松手
    Start-Sleep -Milliseconds 1500

    $extra = @(Get-Process -Name "app_dev" -ErrorAction SilentlyContinue)
    if ($Click) {
        Write-Host ("普通点击后 app_dev 进程数：" + $extra.Count + "（应该是 2：列表 + 便签窗口）")
    } else {
        Write-Host ("app_dev 进程数：" + $extra.Count + "（>1 说明拖完又打开了便签窗口）")
    }
    Save-Shot $h (Join-Path $out "drag-after.png")

    Write-Host "--- notes 下的 order: ---"
    Get-ChildItem (Join-Path $dir "notes") -Filter *.md | ForEach-Object {
        $m = Select-String -Path $_.FullName -Pattern '^order:\s*(\S+)'
        $order = if ($m) { $m.Matches[0].Groups[1].Value } else { "-" }
        Write-Host ("{0}  order={1}" -f $_.Name, $order)
    }
} finally {
    # 列表 + 被点开的便签窗口都是 app_dev.exe，一起收掉
    Get-Process -Name "app_dev" -ErrorAction SilentlyContinue | Stop-Process -Force
}
