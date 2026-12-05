# 验证便签窗口透明度：Alt+O 循环 → 读回分层 alpha → 屏幕截图看透出的桌面
param([switch]$Sticker)
$ErrorActionPreference = "Stop"

if (-not ("TpOp" -as [type])) {
Add-Type -AssemblyName System.Drawing
Add-Type @"
using System;
using System.Runtime.InteropServices;
public static class TpOp {
    [StructLayout(LayoutKind.Sequential)] public struct RECT { public int L, T, R, B; }
    [StructLayout(LayoutKind.Sequential)] public struct POINT { public int X, Y; }
    [DllImport("user32.dll")] public static extern bool SetProcessDPIAware();
    [DllImport("user32.dll")] public static extern bool ClientToScreen(IntPtr h, ref POINT p);
    [DllImport("user32.dll")] public static extern bool SetCursorPos(int x, int y);
    [DllImport("user32.dll")] public static extern uint GetDpiForWindow(IntPtr h);
    [DllImport("user32.dll")] public static extern void mouse_event(uint f, int dx, int dy, int d, int e);
    [DllImport("user32.dll")] public static extern bool SetForegroundWindow(IntPtr h);
    [DllImport("user32.dll")] public static extern bool SetWindowPos(IntPtr h, IntPtr after, int x, int y, int cx, int cy, uint flags);
    [DllImport("user32.dll")] public static extern bool GetWindowRect(IntPtr h, ref RECT r);
    [DllImport("user32.dll")] public static extern void keybd_event(byte vk, byte scan, uint flags, UIntPtr extra);
    [DllImport("user32.dll", SetLastError=true)] public static extern IntPtr GetWindowLongPtrA(IntPtr h, int index);
    [DllImport("user32.dll", SetLastError=true)] public static extern bool GetLayeredWindowAttributes(IntPtr h, out uint color, out byte alpha, out uint flags);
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
[void][TpOp]::SetProcessDPIAware()

$root = Split-Path $PSScriptRoot -Parent
$exe = Join-Path $root "bin\app_dev.exe"
if (-not (Test-Path $exe)) { $exe = Join-Path $root "bin\app.exe" }
$outDir = Join-Path $root "out"
New-Item -ItemType Directory -Force -Path $outDir | Out-Null

$dir = Join-Path $env:TEMP "tp-op"
if (Test-Path $dir) { Remove-Item $dir -Recurse -Force }
New-Item -ItemType Directory -Force -Path (Join-Path $dir "notes") | Out-Null
$note = Join-Path $dir "notes\20261205-150000.md"
$front = if ($Sticker) { "---`ncolor: green`nsticker: true`nopacity: 70`n---`n" } else { "---`ncolor: yellow`n---`n" }
[IO.File]::WriteAllText($note, $front + "透明度测试`n☐ 按 Alt+O 循环 100 → 90 → 80 → 70 → 60`n", (New-Object System.Text.UTF8Encoding($false)))
$env:TODOPLUS_DIR = $dir

$p = Start-Process -FilePath $exe -ArgumentList "--note", "`"$note`"" -PassThru
$h = [IntPtr]::Zero
for ($i = 0; $i -lt 40 -and $h -eq [IntPtr]::Zero; $i++) { Start-Sleep -Milliseconds 150; $h = [TpOp]::FindMain([uint32]$p.Id) }
if ($h -eq [IntPtr]::Zero) { throw "window not found" }
Start-Sleep -Milliseconds 800
[void][TpOp]::SetForegroundWindow($h)
Start-Sleep -Milliseconds 300
$scale = [TpOp]::GetDpiForWindow($h) / 96.0

function Click-Client([int]$lx, [int]$ly) {
    $pt = New-Object TpOp+POINT
    $pt.X = [int]($lx * $scale); $pt.Y = [int]($ly * $scale)
    [void][TpOp]::ClientToScreen($h, [ref]$pt)
    [void][TpOp]::SetCursorPos($pt.X, $pt.Y)
    Start-Sleep -Milliseconds 200
    [TpOp]::mouse_event(0x0002, 0, 0, 0, 0)
    Start-Sleep -Milliseconds 60
    [TpOp]::mouse_event(0x0004, 0, 0, 0, 0)
    Start-Sleep -Milliseconds 400
}

function Read-Alpha {
    $col = 0; $al = 0; $fl = 0
    if ([TpOp]::GetLayeredWindowAttributes($h, [ref]$col, [ref]$al, [ref]$fl)) { return [int]$al }
    return 255   # not layered = fully opaque
}

function Send-AltO {
    [void][TpOp]::SetForegroundWindow($h)
    Start-Sleep -Milliseconds 120
    [TpOp]::keybd_event(0x12, 0, 0, [UIntPtr]::Zero)     # Alt down
    Start-Sleep -Milliseconds 50
    [TpOp]::keybd_event(0x4F, 0, 0, [UIntPtr]::Zero)     # O
    Start-Sleep -Milliseconds 50
    [TpOp]::keybd_event(0x4F, 0, 2, [UIntPtr]::Zero)
    Start-Sleep -Milliseconds 50
    [TpOp]::keybd_event(0x12, 0, 2, [UIntPtr]::Zero)
    Start-Sleep -Milliseconds 700    # 让窗口重绘稳定，连按两次才不会被吞
}

function Shot-Screen([string]$name) {
    $r = New-Object TpOp+RECT
    [void][TpOp]::GetWindowRect($h, [ref]$r)
    $w = $r.R - $r.L; $ht = $r.B - $r.T
    $bmp = New-Object System.Drawing.Bitmap $w, $ht
    $g = [System.Drawing.Graphics]::FromImage($bmp)
    $g.CopyFromScreen($r.L, $r.T, 0, 0, (New-Object System.Drawing.Size $w, $ht))
    $g.Dispose()
    $path = Join-Path $outDir $name
    $bmp.Save($path, [System.Drawing.Imaging.ImageFormat]::Png)
    $bmp.Dispose()
    Write-Host ("wrote {0}" -f $path)
}

Write-Host ("alpha start : {0}" -f (Read-Alpha))
if ($Sticker) {
    Write-Host "sticker + opacity:70 -> expect 178 (70%)"
    Shot-Screen "opacity-sticker.png"
    Start-Sleep -Milliseconds 200
    Stop-Process -Id $p.Id -Force
    Write-Host "done"
    return
}

# Alt+O 是「透明 ⇄ 不透明」：没设过就切到 80%，再按回 100%，且不写 front matter
Send-AltO
Write-Host ("alpha Alt+O : {0}  (default 80% -> 204)" -f (Read-Alpha))
Send-AltO
Write-Host ("alpha Alt+O : {0}  (back to 100% -> 255)" -f (Read-Alpha))

$md = [IO.File]::ReadAllText($note)
$hit = ($md -split "`n" | Where-Object { $_ -like "opacity:*" }) -join ""
Write-Host ("front matter after Alt+O: {0}  (expected none)" -f $(if ($hit) { $hit } else { "(none)" }))

# 滑条：点「…」打开菜单，把滑块从 100% 拖到约 50%
function Drag-Slider([int]$x1, [int]$y1, [int]$x2, [int]$y2) {
    $a = New-Object TpOp+POINT
    $a.X = [int]($x1 * $scale); $a.Y = [int]($y1 * $scale)
    [void][TpOp]::ClientToScreen($h, [ref]$a)
    [void][TpOp]::SetCursorPos($a.X, $a.Y)
    Start-Sleep -Milliseconds 250
    [TpOp]::mouse_event(0x0002, 0, 0, 0, 0)
    Start-Sleep -Milliseconds 150
    $b = New-Object TpOp+POINT
    $b.X = [int]($x2 * $scale); $b.Y = [int]($y2 * $scale)
    [void][TpOp]::ClientToScreen($h, [ref]$b)
    [void][TpOp]::SetCursorPos($b.X, $b.Y)
    Start-Sleep -Milliseconds 350
    [TpOp]::mouse_event(0x0004, 0, 0, 0, 0)
    Start-Sleep -Milliseconds 400
}

Click-Client 278 15      # 「…」
Start-Sleep -Milliseconds 500
Shot-Screen "opacity-menu.png"
Drag-Slider 266 106 180 106
Write-Host ("alpha after drag : {0}  (~50% -> 127)" -f (Read-Alpha))
Shot-Screen "opacity-50.png"

$md = [IO.File]::ReadAllText($note)
$hit = ($md -split "`n" | Where-Object { $_ -like "opacity:*" }) -join ""
Write-Host ("front matter after drag: {0}  (expected opacity: 50)" -f $(if ($hit) { $hit } else { "(none)" }))

Send-AltO
Write-Host ("alpha Alt+O : {0}  (hide -> 255)" -f (Read-Alpha))
Send-AltO
Write-Host ("alpha Alt+O : {0}  (show again -> 127)" -f (Read-Alpha))

Start-Sleep -Milliseconds 300
Stop-Process -Id $p.Id -Force
Write-Host "done"
