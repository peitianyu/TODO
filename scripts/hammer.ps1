# 反复悬停/右键/点菜单，直到应用退出，然后把 gdb 的输出打印出来。
# 用法： powershell -File scripts\hammer.ps1 -Loops 20
param([int]$Loops = 20)
$ErrorActionPreference = "Stop"
$root = Split-Path $PSScriptRoot -Parent
Set-Location $root
. (Join-Path $PSScriptRoot "window.ps1")

$dir = Join-Path $env:TEMP "tp-arc"
$env:TODOPLUS_DIR = $dir
$gdb = "C:\msys64\mingw64\bin\gdb.exe"
$log = Join-Path $root "out\gdb.txt"
$errlog = Join-Path $root "out\gdb-err.txt"
Remove-Item $log, $errlog -ErrorAction SilentlyContinue

$gp = Start-Process $gdb -ArgumentList '-batch', '-ex', 'set confirm off', '-ex', 'set pagination off', '-ex', 'run',
    '-ex', 'bt', '--args', 'bin\app.exe' -RedirectStandardOutput $log -RedirectStandardError $errlog `
    -WindowStyle Hidden -PassThru
Write-Output "gdb pid=$($gp.Id)"
Start-Sleep -Milliseconds 4000

$apps = Get-Process app -ErrorAction SilentlyContinue
if (-not $apps) { Write-Output "no app process"; exit 1 }
$appId = $apps[0].Id
$h = Find-AppWindow -ProcId $appId
Write-Output "app pid=$appId hwnd=$h"
Lock-Window $h
Start-Sleep -Milliseconds 800

for ($n = 0; $n -lt $Loops; $n++) {
    foreach ($y in 220, 400, 560) {
        $pt = Screen-Point $h 200 $y
        [void][Win5]::SetCursorPos($pt.X, $pt.Y)
        Start-Sleep -Milliseconds 160
        if (-not (Get-Process -Id $appId -ErrorAction SilentlyContinue)) {
            Write-Output "died while hovering y=$y at loop $n"
            break
        }
    }
    $pt = Screen-Point $h 200 220
    Click-At $pt -Right
    Start-Sleep -Milliseconds 300
    if (-not (Get-Process -Id $appId -ErrorAction SilentlyContinue)) { Write-Output "died after rclick loop $n"; break }
    $m = Screen-Point $h 110 339
    Click-At $m
    Start-Sleep -Milliseconds 300
    if (-not (Get-Process -Id $appId -ErrorAction SilentlyContinue)) { Write-Output "died after menu loop $n"; break }
    Write-Output "loop $n ok"
}

$alive = [bool](Get-Process -Id $appId -ErrorAction SilentlyContinue)
Write-Output "alive=$alive"
if ($alive) { Stop-Process -Id $appId -Force -ErrorAction SilentlyContinue }
Start-Sleep -Milliseconds 1500
if (-not $gp.HasExited) { Stop-Process -Id $gp.Id -Force -ErrorAction SilentlyContinue }
Write-Output "--- gdb out:"
Get-Content $log -Raw -ErrorAction SilentlyContinue
Write-Output "--- gdb err:"
Get-Content $errlog -Raw -ErrorAction SilentlyContinue
