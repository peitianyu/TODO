# 生成 README 用的真实窗口截图（列表 / 便签 / F1 面板 / 贴纸）。
# 用法： .\scripts\shot-readme.ps1      → doc\screenshots\*.png
param(
    [string]$OutDir = (Join-Path $PSScriptRoot "..\doc\screenshots")
)

$ErrorActionPreference = "Stop"

if (-not ("TpShot" -as [type])) {
Add-Type -AssemblyName System.Drawing
Add-Type @"
using System;
using System.Runtime.InteropServices;
public static class TpShot {
    [StructLayout(LayoutKind.Sequential)] public struct RECT { public int L, T, R, B; }
    [StructLayout(LayoutKind.Sequential)] public struct POINT { public int X, Y; }
    [DllImport("user32.dll")] public static extern bool SetProcessDPIAware();
    [DllImport("user32.dll")] public static extern bool SetForegroundWindow(IntPtr h);
    [DllImport("user32.dll")] public static extern bool SetWindowPos(IntPtr h, IntPtr after, int x, int y, int cx, int cy, uint flags);
    [DllImport("user32.dll")] public static extern bool SetCursorPos(int x, int y);
    [DllImport("user32.dll")] public static extern void keybd_event(byte vk, byte scan, uint flags, UIntPtr extra);
    [DllImport("user32.dll")] public static extern bool GetWindowRect(IntPtr h, ref RECT r);
    [DllImport("user32.dll")] public static extern bool GetClientRect(IntPtr h, ref RECT r);
    [DllImport("user32.dll")] public static extern bool ClientToScreen(IntPtr h, ref POINT p);
    [DllImport("user32.dll")] public static extern bool PrintWindow(IntPtr h, IntPtr hdc, uint flags);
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
}
"@
}
[void][TpShot]::SetProcessDPIAware()

$root = Split-Path $PSScriptRoot -Parent
$exe = Join-Path $root "bin\app_dev.exe"
if (-not (Test-Path $exe)) { $exe = Join-Path $root "bin\app.exe" }
if (-not (Test-Path $exe)) { throw "先跑 .\build-win.ps1 dev 或 release" }

$dir = Join-Path $env:TEMP "tp-readme"
if (Test-Path $dir) { Remove-Item $dir -Recurse -Force }
New-Item -ItemType Directory -Force -Path (Join-Path $dir "notes") | Out-Null
New-Item -ItemType Directory -Force -Path $OutDir | Out-Null

$utf8 = New-Object System.Text.UTF8Encoding($false)
function Write-Note([string]$name, [string]$text) {
    [IO.File]::WriteAllText((Join-Path $dir "notes\$name"), $text, $utf8)
}

Write-Note "20261205-083000.md" @"
---
color: yellow
pinned: true
---
本周工作
☐ 写周会材料 #工作
☑ 评审接口文档
✘ 旧版导出脚本
- 桌面贴纸已上线
- 按 F1 看快捷键
☐ 修导出乱码 @started(2026-12-05T07:00:00) @est(30m)
> 周五前给结论
"@

Write-Note "20261205-090000.md" @"
---
color: green
---
周末采购 #生活
☐ 咖啡豆
☐ 牛奶
☑ 洗碗布
"@

Write-Note "20261205-093000.md" @"
---
color: pink
---
牙医复诊
☐ 14:30 到诊 @due(2026-12-05)
"@

Write-Note "20261205-100000.md" @"
---
color: blue
---
接口对齐
☐ 补 3 个鉴权用例 @due(2026-12-03)
"@

Write-Note "20261205-103000.md" @"
---
color: purple
---
读书笔记
《人月神话》第 2 章
没有银弹，也没有银弹的替代品
``tp_store_reload()``
"@

Write-Note "20261205-110000.md" @"
---
color: green
sticker: true
---
灵感
☐ 便签可以直接复制成图片分享
☐ 贴纸形态挂在桌面上
- 数据就是一个 .md 文件
- Ctrl Alt N 随时唤起
"@

$env:TODOPLUS_DIR = $dir

function Start-App([string]$noteArg) {
    if ($noteArg) {
        $p = Start-Process -FilePath $exe -ArgumentList "--note", "`"$noteArg`"" -PassThru
    } else {
        $p = Start-Process -FilePath $exe -PassThru
    }
    $h = [IntPtr]::Zero
    for ($i = 0; $i -lt 40 -and $h -eq [IntPtr]::Zero; $i++) {
        Start-Sleep -Milliseconds 150
        $h = [TpShot]::FindMain([uint32]$p.Id)
    }
    if ($h -eq [IntPtr]::Zero) { throw "拿不到窗口句柄" }
    return @{ P = $p; H = $h }
}

function Save-Shot([IntPtr]$h, [string]$name) {
    $wr = New-Object TpShot+RECT
    [void][TpShot]::GetWindowRect($h, [ref]$wr)
    $cr = New-Object TpShot+RECT
    [void][TpShot]::GetClientRect($h, [ref]$cr)
    $pt = New-Object TpShot+POINT
    [void][TpShot]::ClientToScreen($h, [ref]$pt)
    $w = $wr.R - $wr.L; $ht = $wr.B - $wr.T
    $bmp = New-Object System.Drawing.Bitmap $w, $ht
    $g = [System.Drawing.Graphics]::FromImage($bmp)
    $hdc = $g.GetHdc()
    [void][TpShot]::PrintWindow($h, $hdc, 2)
    $g.ReleaseHdc($hdc); $g.Dispose()
    # 只留客户区，去掉窗口边框
    $rect = New-Object System.Drawing.Rectangle ($pt.X - $wr.L), ($pt.Y - $wr.T), $cr.R, $cr.B
    $crop = $bmp.Clone($rect, $bmp.PixelFormat)
    $path = Join-Path $OutDir $name
    $crop.Save($path, [System.Drawing.Imaging.ImageFormat]::Png)
    $crop.Dispose(); $bmp.Dispose()
    Write-Host ("wrote {0}  ({1}x{2})" -f $path, $cr.R, $cr.B)
}

# 1) 列表
$a = Start-App ""
Start-Sleep -Milliseconds 1800
[void][TpShot]::SetCursorPos(4, 4)     # 鼠标移开，别让卡片处于悬停态
Start-Sleep -Milliseconds 400
Save-Shot $a.H "list.png"
Stop-Process -Id $a.P.Id -Force
Start-Sleep -Milliseconds 600

# 2) 便签 + 3) F1 面板
$b = Start-App (Join-Path $dir "notes\20261205-083000.md")
Start-Sleep -Milliseconds 1400
# 超时行很长：拉宽窗口让整行（含 @est）都看得见
[void][TpShot]::SetWindowPos($b.H, [IntPtr]::Zero, 80, 60, [int](620 * 1.5), [int](420 * 1.5), 0x0004)
Start-Sleep -Milliseconds 600
[void][TpShot]::SetCursorPos(4, 4)
Start-Sleep -Milliseconds 200
Save-Shot $b.H "note.png"

# 面板按窗口高度自适应：把窗口拉大一些，18 条键一屏给完
[void][TpShot]::SetWindowPos($b.H, [IntPtr]::Zero, 80, 60, [int](560 * 1.5), [int](800 * 1.5), 0x0004)
Start-Sleep -Milliseconds 500
[void][TpShot]::SetForegroundWindow($b.H)
Start-Sleep -Milliseconds 200
[TpShot]::keybd_event(0x70, 0, 0, [UIntPtr]::Zero)
Start-Sleep -Milliseconds 60
[TpShot]::keybd_event(0x70, 0, 2, [UIntPtr]::Zero)
Start-Sleep -Milliseconds 600
Save-Shot $b.H "help.png"
Stop-Process -Id $b.P.Id -Force
Start-Sleep -Milliseconds 600

# 4) 贴纸
$c = Start-App (Join-Path $dir "notes\20261205-110000.md")
Start-Sleep -Milliseconds 1400
[void][TpShot]::SetCursorPos(4, 4)
Start-Sleep -Milliseconds 300
Save-Shot $c.H "sticker.png"
Stop-Process -Id $c.P.Id -Force

Write-Host "done"
