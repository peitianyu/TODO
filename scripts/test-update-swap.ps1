# 验证替换脚本的两种路径：
#   1) 目标没被占用 → 立刻 move /y 成功，启动新程序
#   2) 目标被占用（模拟 app.exe 正在运行）→ 等它放手后再换
# 用 whoami.exe / hostname.exe 冒充新旧程序，跑完看 app.exe 是不是被换掉了。
$ErrorActionPreference = "Stop"
$d = Join-Path $env:TEMP "tpupd"
if (Test-Path $d) { Remove-Item $d -Recurse -Force }
New-Item -ItemType Directory -Force -Path $d | Out-Null

$old = Join-Path $d "app.exe"
$new = Join-Path $d "app.exe.new"
Copy-Item "$env:WINDIR\System32\whoami.exe" $old
Copy-Item "$env:WINDIR\System32\hostname.exe" $new
$oldSize = (Get-Item $old).Length
$newSize = (Get-Item $new).Length

function New-Script([string]$path, [string]$exe, [string]$fresh) {
    $lines = @(
        '@echo off',
        'for /l %%i in (1,1,120) do (',
        ('  >nul 2>&1 move /y "{0}" "{1}" && goto run' -f $fresh, $exe),
        '  >nul ping -n 2 127.0.0.1',
        ')',
        ('start "" "{0}"' -f $exe),
        'goto bye',
        ':run',
        ('start "" "{0}"' -f $exe),
        ':bye',
        'del "%~f0"'
    )
    [IO.File]::WriteAllText($path, ($lines -join "`r`n") + "`r`n", [Text.Encoding]::ASCII)
}

# ---- 1) 没有占用：直接换 ----
$s1 = Join-Path $d "swap1.cmd"
New-Script $s1 $old $new
Start-Process -FilePath "cmd.exe" -ArgumentList "/c", "`"$s1`"" -WindowStyle Hidden -Wait
Start-Sleep -Milliseconds 1200
$now = (Get-Item $old).Length
Write-Host ("case1: app.exe {0} -> {1} (new={2})  脚本还在={3}" -f $oldSize, $now, $newSize, (Test-Path $s1))

# ---- 2) 被占用：先锁住，脚本要等 ----
Copy-Item "$env:WINDIR\System32\whoami.exe" $old -Force
Copy-Item "$env:WINDIR\System32\hostname.exe" $new -Force
$s2 = Join-Path $d "swap2.cmd"
New-Script $s2 $old $new
$fs = [IO.File]::Open($old, 'Open', 'Read', 'None')     # 独占：模拟正在运行的 exe
Start-Process -FilePath "cmd.exe" -ArgumentList "/c", "`"$s2`"" -WindowStyle Hidden | Out-Null
Start-Sleep -Milliseconds 2500
$during = (Get-Item $old).Length
$fs.Dispose()
Start-Sleep -Seconds 4
$after = (Get-Item $old).Length
Write-Host ("case2: 占用中 {0}（应={1}）  放手后 {2}（应={3}）  脚本还在={4}" -f `
    $during, $oldSize, $after, $newSize, (Test-Path $s2))
