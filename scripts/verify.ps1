# 逐项功能验证：每条都开一个真实窗口、发真实按键/鼠标，再回读文件断言。
# 用法： .\tools\verify.ps1
$ErrorActionPreference = "Stop"

if (-not ("Ver1" -as [type])) {
Add-Type @"
using System;
using System.Runtime.InteropServices;
public static class Ver1 {
    [StructLayout(LayoutKind.Sequential)] public struct RECT { public int L, T, R, B; }
    [StructLayout(LayoutKind.Sequential)] public struct POINT { public int X, Y; }
    [DllImport("user32.dll")] public static extern bool SetProcessDPIAware();
    [DllImport("user32.dll")] public static extern bool SetForegroundWindow(IntPtr h);
    [DllImport("user32.dll")] public static extern bool SetCursorPos(int x, int y);
    [DllImport("user32.dll")] public static extern void mouse_event(uint f, uint dx, uint dy, uint d, int e);
    [DllImport("user32.dll")] public static extern void keybd_event(byte vk, byte scan, uint flags, UIntPtr extra);
    [DllImport("user32.dll")] public static extern bool ClientToScreen(IntPtr h, ref POINT p);
    [DllImport("user32.dll")] public static extern bool SetWindowPos(IntPtr h, IntPtr after, int x, int y, int cx, int cy, uint flags);
    [DllImport("user32.dll")] public static extern int GetWindowLong(IntPtr h, int idx);
    [DllImport("user32.dll")] public static extern bool GetWindowRect(IntPtr h, out RECT r);
}
"@
}
[void][Ver1]::SetProcessDPIAware()

$root = Split-Path $PSScriptRoot -Parent
$exe = Join-Path $root "bin\app.exe"
$dir = Join-Path $env:TEMP "tp-verify"
$notes = Join-Path $dir "notes"
$utf8 = New-Object System.Text.UTF8Encoding($false)
$env:TODOPLUS_DIR = $dir

$script:seq = 0
$script:pass = 0
$script:fail = 0

$VK = @{ ctrl = 0x11; shift = 0x10; alt = 0x12; enter = 0x0D; grave = 0xC0; esc = 0x1B }

function Send-Combo([string]$combo) {
    $mods = @()
    $key = $combo
    while ($key.Contains("+")) {
        $i = $key.IndexOf("+")
        $mods += $key.Substring(0, $i)
        $key = $key.Substring($i + 1)
    }
    $modVk = @()
    foreach ($m in $mods) { $modVk += [byte]$VK[$m]; [Ver1]::keybd_event([byte]$VK[$m], 0, 0, [UIntPtr]::Zero) }
    Start-Sleep -Milliseconds 40
    $vk = if ($VK.ContainsKey($key)) { [byte]$VK[$key] } else { [byte][char]$key.ToUpper() }
    [Ver1]::keybd_event($vk, 0, 0, [UIntPtr]::Zero)
    Start-Sleep -Milliseconds 50
    [Ver1]::keybd_event($vk, 0, 2, [UIntPtr]::Zero)
    Start-Sleep -Milliseconds 40
    for ($i = $modVk.Count - 1; $i -ge 0; $i--) { [Ver1]::keybd_event($modVk[$i], 0, 2, [UIntPtr]::Zero) }
    Start-Sleep -Milliseconds 200
}

function Reset-Dir {
    if (Test-Path $dir) { Remove-Item $dir -Recurse -Force }
    New-Item -ItemType Directory -Force -Path $notes | Out-Null
}

function Start-Note([string]$body) {
    Reset-Dir
    $script:seq++
    $p = Join-Path $notes ("v" + $script:seq + ".md")
    [IO.File]::WriteAllText($p, "---`ncolor: yellow`n---`n" + $body, $utf8)
    $proc = Start-Process $exe -ArgumentList "--note", "`"$p`"" -PassThru
    Start-Sleep -Milliseconds 1700
    $h = $proc.MainWindowHandle
    [void][Ver1]::SetForegroundWindow($h)
    Start-Sleep -Milliseconds 350
    return [pscustomobject]@{ proc = $proc; hwnd = $h; path = $p }
}

function Stop-Note($t) {
    Start-Sleep -Milliseconds 900
    Stop-Process -Id $t.proc.Id -Force -ErrorAction SilentlyContinue
    Wait-Process -Id $t.proc.Id -Timeout 3 -ErrorAction SilentlyContinue
    Start-Sleep -Milliseconds 400
}

function Check($name, [bool]$ok, [string]$detail) {
    if ($ok) { $script:pass++; "  [PASS] $name" }
    else { $script:fail++; "  [FAIL] $name   $detail" }
}

function Click-Client($t, [int]$lx, [int]$ly) {
    $pt = New-Object Ver1+POINT
    $pt.X = $lx
    $pt.Y = $ly
    [void][Ver1]::ClientToScreen($t.hwnd, [ref]$pt)
    [void][Ver1]::SetCursorPos($pt.X, $pt.Y)
    Start-Sleep -Milliseconds 250
    [Ver1]::mouse_event(0x0002, 0, 0, 0, 0)
    Start-Sleep -Milliseconds 80
    [Ver1]::mouse_event(0x0004, 0, 0, 0, 0)
    Start-Sleep -Milliseconds 400
}

"== 便签窗口：行内操作 =="
$cases = @(
    @{ n = "Ctrl+Enter 插入方框（含光标位置）"; body = "任务`n"; keys = "ctrl+enter"; want = @("\xE2\x98\x90 任务") },
    @{ n = "Alt+D 完成";                       body = "☐ 任务`n"; keys = "alt+d"; want = @("☑ 任务", "@done(") },
    @{ n = "Alt+C 取消";                       body = "☐ 任务`n"; keys = "alt+c"; want = @("✘ 任务", "@cancelled(") },
    @{ n = "Alt+S 开始计时";                   body = "☐ 任务`n"; keys = "alt+s"; want = @("@started(") },
    @{ n = "Alt+Shift+A 归档";                 body = "☐ 待办`n☑ 完成`n"; keys = "alt+shift+a"; want = @("## Archive", "☑ 完成") },
    @{ n = "Ctrl+B 加粗";                      body = "abc`n"; keys = "ctrl+b"; want = @("****") },
    @{ n = "Ctrl+I 斜体";                      body = "abc`n"; keys = "ctrl+i"; want = @("**") },
    @{ n = "Ctrl+U 下划线";                    body = "abc`n"; keys = "ctrl+u"; want = @("<u></u>") },
    @{ n = "Alt+Shift+X 删除线";               body = "abc`n"; keys = "alt+shift+x"; want = @("~~~~") },
    @{ n = "Ctrl+` 行内代码";                  body = "abc`n"; keys = "ctrl+grave"; want = @("````") },
    @{ n = "Ctrl+K 链接";                      body = "abc`n"; keys = "ctrl+k"; want = @("[](url)") },
    @{ n = "Ctrl+Shift+L 无序列表";            body = "abc`n"; keys = "ctrl+shift+l"; want = @("• ") }
)

foreach ($c in $cases) {
    $t = Start-Note $c.body
    Send-Combo $c.keys
    Stop-Note $t
    $txt = [IO.File]::ReadAllText($t.path, $utf8)
    $ok = $true
    foreach ($w in $c.want) {
        $needle = $w
        if (-not $txt.Contains($needle)) { $ok = $false }
    }
    Check $c.n $ok ("实际: " + ($txt -replace "`r?`n", "\n"))
}

"== 便签窗口：钉住 / 粘贴图片 / 保存 =="
$t = Start-Note "标题`n`n内容`n"
$style0 = [Ver1]::GetWindowLong($t.hwnd, -20)
Click-Client $t 327 20                     # 📍 按钮
Start-Sleep -Milliseconds 700
$style1 = [Ver1]::GetWindowLong($t.hwnd, -20)
$txt = [IO.File]::ReadAllText($t.path, $utf8)
Check "点 📍 钉住窗口" (($style1 -band 8) -ne 0) "exstyle=$style1"
Check "钉住写入 ontop" ($txt.Contains("ontop: true")) $txt
Check "钉住不写 pinned" (-not $txt.Contains("pinned: true")) $txt
Stop-Note $t

$t = Start-Note "标题`n`n内容`n"
$style2 = [Ver1]::GetWindowLong($t.hwnd, -20)
Check "重开仍钉住" (($style2 -band 8) -ne 0) "exstyle=$style2"
Stop-Note $t

# 粘贴图片
$png = Join-Path $env:TEMP "tp-verify-shot.png"
Add-Type -AssemblyName System.Drawing -ErrorAction SilentlyContinue
$bmp = New-Object System.Drawing.Bitmap 160, 90
$g = [System.Drawing.Graphics]::FromImage($bmp)
$g.Clear([System.Drawing.Color]::FromArgb(255, 70, 140, 210))
$g.Dispose()
$bmp.Save($png, [System.Drawing.Imaging.ImageFormat]::Png)
$bmp.Dispose()
powershell -STA -Command "Add-Type -AssemblyName System.Windows.Forms; Add-Type -AssemblyName System.Drawing; [System.Windows.Forms.Clipboard]::SetImage([System.Drawing.Image]::FromFile('$png'))" | Out-Null

$t = Start-Note "标题`n`n内容`n"
Click-Client $t 120 90
Send-Combo "ctrl+v"
Start-Sleep -Milliseconds 1200
$txt = [IO.File]::ReadAllText($t.path, $utf8)
$imgs = @(Get-ChildItem (Join-Path $notes "assets") -Filter *.png -ErrorAction SilentlyContinue)
Stop-Note $t
Check "Ctrl+V 粘贴图片写入引用" ($txt.Contains("![](")) $txt
Check "图片落盘到 notes/assets" ($imgs.Count -eq 1) ("assets=" + $imgs.Count)

"== 列表窗口 =="
Reset-Dir
$proc = Start-Process $exe -PassThru
Start-Sleep -Milliseconds 1700
$h = $proc.MainWindowHandle
[void][Ver1]::SetForegroundWindow($h)
Start-Sleep -Milliseconds 400
$before = @(Get-ChildItem $notes -Filter *.md).Count
Click-Client ([pscustomobject]@{ hwnd = $h }) 371 20      # 标题栏 +
Start-Sleep -Milliseconds 1500
$after = @(Get-ChildItem $notes -Filter *.md).Count
$procs = @(Get-Process app -ErrorAction SilentlyContinue).Count
Get-Process app -ErrorAction SilentlyContinue | Stop-Process -Force
Check "列表 + 新建便签" ($after -eq $before + 1) "before=$before after=$after"
Check "新建后多一个便签窗口" ($procs -ge 2) "procs=$procs"

"== 回归测试 =="
Push-Location $root
$out = & .\build-win.ps1 test 2>&1 | Out-String
Pop-Location
Check "test_store 通过" ($out -match "test_store: ok") $out

""
"结果: $script:pass 通过, $script:fail 失败"
if ($script:fail -gt 0) { exit 1 }



