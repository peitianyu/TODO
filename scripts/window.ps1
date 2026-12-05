# 找到指定进程的顶层可见窗口，把它挪到 (0,0) 置顶，并确认鼠标命中它。
# 用法： . .\scripts\window.ps1; $h = Find-AppWindow -ProcId 1234; Lock-Window $h
if (-not ("Win5" -as [type])) {
Add-Type @"
using System;
using System.Text;
using System.Collections.Generic;
using System.Runtime.InteropServices;
public static class Win5 {
    public delegate bool EnumProc(IntPtr h, IntPtr lp);
    [DllImport("user32.dll")] public static extern bool EnumWindows(EnumProc cb, IntPtr lp);
    [DllImport("user32.dll")] public static extern uint GetWindowThreadProcessId(IntPtr h, out uint pid);
    [DllImport("user32.dll")] public static extern bool IsWindowVisible(IntPtr h);
    [DllImport("user32.dll")] public static extern int GetWindowTextLength(IntPtr h);
    [DllImport("user32.dll", CharSet=CharSet.Unicode)] public static extern int GetClassName(IntPtr h, StringBuilder sb, int cap);
    [DllImport("user32.dll")] public static extern bool SetWindowPos(IntPtr h, IntPtr after, int x, int y, int cx, int cy, uint flags);
    [DllImport("user32.dll")] public static extern bool SetForegroundWindow(IntPtr h);
    [DllImport("user32.dll")] public static extern bool SetCursorPos(int x, int y);
    [DllImport("user32.dll")] public static extern void mouse_event(uint f, int dx, int dy, uint d, IntPtr e);
    [DllImport("user32.dll")] public static extern void keybd_event(byte vk, byte scan, uint flags, UIntPtr extra);
    [DllImport("user32.dll")] public static extern bool ClientToScreen(IntPtr h, ref POINT p);
    [DllImport("user32.dll")] public static extern IntPtr WindowFromPoint(POINT p);
    [DllImport("user32.dll")] public static extern bool SetProcessDPIAware();
    [DllImport("user32.dll")] public static extern bool GetWindowRect(IntPtr h, out RECT r);
    [StructLayout(LayoutKind.Sequential)] public struct POINT { public int X, Y; }
    [StructLayout(LayoutKind.Sequential)] public struct RECT { public int L, T, R, B; }

    public static List<IntPtr> OfProcess(uint pid) {
        var list = new List<IntPtr>();
        EnumWindows((h, lp) => {
            uint p; GetWindowThreadProcessId(h, out p);
            if (p == pid && IsWindowVisible(h)) {
                var sb = new StringBuilder(256); GetClassName(h, sb, 256);
                if (GetWindowTextLength(h) > 0 || sb.ToString().Contains("CUI")) list.Add(h);
            }
            return true;
        }, IntPtr.Zero);
        return list;
    }
}
"@
}
[void][Win5]::SetProcessDPIAware()

function Find-AppWindow([int]$ProcId, [int]$TimeoutMs = 4000) {
    $deadline = (Get-Date).AddMilliseconds($TimeoutMs)
    while ((Get-Date) -lt $deadline) {
        $ws = [Win5]::OfProcess([uint32]$ProcId)
        if ($ws.Count -gt 0) { return $ws[0] }
        Start-Sleep -Milliseconds 100
    }
    return [IntPtr]::Zero
}

# 置顶并移到左上角，保证合成鼠标真的落在它身上
function Lock-Window([IntPtr]$H, [int]$X = 0, [int]$Y = 0) {
    [void][Win5]::SetWindowPos($H, [IntPtr]::new(-1), $X, $Y, 0, 0, 0x43)
    [void][Win5]::SetForegroundWindow($H)
    Start-Sleep -Milliseconds 300
}

function Screen-Point([IntPtr]$H, [int]$Cx, [int]$Cy) {
    $pt = New-Object Win5+POINT
    $pt.X = $Cx; $pt.Y = $Cy
    [void][Win5]::ClientToScreen($H, [ref]$pt)
    return $pt
}

function Hit-Test($Pt) {
    $under = [Win5]::WindowFromPoint($Pt)
    $pid2 = 0
    [void][Win5]::GetWindowThreadProcessId($under, [ref]$pid2)
    return @{ hwnd = $under; pid = $pid2 }
}

function Click-At($Pt, [switch]$Right) {
    [void][Win5]::SetCursorPos($Pt.X, $Pt.Y)
    Start-Sleep -Milliseconds 120
    if ($Right) {
        [Win5]::mouse_event(0x0008, 0, 0, 0, [IntPtr]::Zero)
        Start-Sleep -Milliseconds 80
        [Win5]::mouse_event(0x0010, 0, 0, 0, [IntPtr]::Zero)
    } else {
        [Win5]::mouse_event(0x0002, 0, 0, 0, [IntPtr]::Zero)
        Start-Sleep -Milliseconds 60
        [Win5]::mouse_event(0x0004, 0, 0, 0, [IntPtr]::Zero)
    }
    Start-Sleep -Milliseconds 350
}

function Save-WindowShot([IntPtr]$H, [string]$Path) {
    $r = New-Object Win5+RECT
    [void][Win5]::GetWindowRect($H, [ref]$r)
    $w = $r.R - $r.L; $h = $r.B - $r.T
    if ($w -le 0 -or $h -le 0) { return $false }
    $bmp = New-Object System.Drawing.Bitmap $w, $h
    $g = [System.Drawing.Graphics]::FromImage($bmp)
    $g.CopyFromScreen($r.L, $r.T, 0, 0, (New-Object System.Drawing.Size $w, $h))
    $g.Dispose()
    $bmp.Save($Path)
    $bmp.Dispose()
    return $true
}
