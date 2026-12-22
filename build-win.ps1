# Todo+ 便签 · Windows 构建脚本
#   .\build-win.ps1 lib       用 gcc 编 CUI → lib/libcui.a
#   .\build-win.ps1 dev       gcc -O0 编应用 → bin/app_dev.exe（迭代，约 1 秒）
#   .\build-win.ps1 release   gcc -O2 编应用 → bin/app.exe（发布）
#   .\build-win.ps1 test      编译并运行文件层测试
#   .\build-win.ps1 test-lan  局域网互传自测（本机两个实例走真 UDP/TCP）
#   .\build-win.ps1 shot      无头渲染列表与弹窗截图到 out\
#   .\build-win.ps1 clean     清理产物（保留 bin\notes 便签数据）
#
# 说明：tcc 只能链接 Linux ELF；Windows 上 tcc 无法读 mingw 的 COFF 目标文件
# （实测 “unrecognized file type”），所以 dev 与 release 都用 gcc，
# 只是 dev 不开优化、release 开 -O2；Linux/WSL 下仍可用 build.sh 的 tcc 流程。
param([Parameter(Position = 0)][string]$Cmd = "help")

$ErrorActionPreference = "Stop"
$root = $PSScriptRoot
# CUI 已内嵌在 third_party\cui（见 third_party\cui\VENDOR.md）
$cui  = (Resolve-Path (Join-Path $root "third_party\cui")).Path
$inc  = Join-Path $cui "include"
$libD = Join-Path $root "lib"
$lib  = Join-Path $libD "libcui.a"
$bin  = Join-Path $root "bin"
$obj  = Join-Path $root "build\obj-win"

$gcc = "gcc"
$ar  = "ar"

# 工具链：PATH 里没有 gcc / windres 时自动用 MSYS2 的 mingw64
# （常见情况：直接双击 PowerShell 跑脚本，没把 MSYS2 的 bin 加进 PATH）
function Use-Toolchain {
    if ((Get-Command $gcc -ErrorAction SilentlyContinue) -and
        (Get-Command windres -ErrorAction SilentlyContinue)) { return }
    $cands = @(
        "C:\msys64\mingw64\bin", "C:\msys64\ucrt64\bin", "C:\msys64\mingw32\bin",
        "C:\mingw64\bin", "C:\mingw32\bin"
    )
    if ($env:MSYS2_ROOT) { $cands += (Join-Path $env:MSYS2_ROOT "mingw64\bin") }
    foreach ($d in $cands) {
        if ((Test-Path (Join-Path $d "gcc.exe")) -and (Test-Path (Join-Path $d "windres.exe"))) {
            $env:Path = "$d;$env:Path"
            Write-Host "工具链: $d"
            return
        }
    }
    throw "找不到 gcc / windres：把 MSYS2 的 mingw64\bin 加进 PATH，或改脚本里 Use-Toolchain 的候选目录"
}
Use-Toolchain

$winLibs = @(
    "-luser32", "-lgdi32", "-lopengl32", "-lshell32",
    "-limm32", "-ldwmapi", "-lcomdlg32", "-lole32", "-luuid", "-lwininet", "-lws2_32"
)

function Cui-Sources {
    $list = Get-ChildItem (Join-Path $cui "src") -Filter *.c |
            Where-Object { $_.Name -ne "cui_bidi.c" -and $_.Name -ne "cui_shape.c" } |
            ForEach-Object { $_.FullName }
    $list += Join-Path $cui "src\render\cui_render_gl.c"
    $list += Join-Path $cui "src\render\cui_render_sw.c"
    $list += Join-Path $cui "src\platform\cui_app.c"
    $list += Join-Path $cui "src\platform\cui_dialogs.c"
    $list += Join-Path $cui "src\platform\cui_app_win32.c"
    return $list
}

function App-Sources {
    return Get-ChildItem (Join-Path $root "src") -Filter *.c | ForEach-Object { $_.FullName }
}

# 图标资源：src\app.rc + src\app.ico → build\app.res（windres）
function App-Resource {
    $rc = Join-Path $root "src\app.rc"
    $ico = Join-Path $root "src\app.ico"
    if (!(Test-Path $rc)) { return $null }
    if (!(Test-Path $ico)) {
        & (Join-Path $root "scripts\make-icon.ps1") | Out-Null
    }
    New-Item -ItemType Directory -Force -Path (Join-Path $root "build") | Out-Null
    $res = Join-Path $root "build\app.res"
    Push-Location (Join-Path $root "src")
    try {
        & windres -O coff -o $res "app.rc"
        if ($LASTEXITCODE -ne 0) { throw "windres 失败" }
    } finally { Pop-Location }
    return $res
}

function Do-Lib {
    New-Item -ItemType Directory -Force -Path $libD, $obj | Out-Null
    Remove-Item (Join-Path $obj "*.o") -ErrorAction SilentlyContinue

    $srcs = Cui-Sources
    Write-Host "==> gcc 编译 $($srcs.Count) 个文件（-O3 -fno-lto）"
    $n = 0
    foreach ($s in $srcs) {
        $o = Join-Path $obj ((Split-Path $s -Leaf) -replace '\.c$', '.o')
        & $gcc -c -O3 -std=gnu99 -DNDEBUG -fno-lto -ffunction-sections -fdata-sections `
            -Wno-unused-parameter -Wno-missing-field-initializers -I $inc -o $o $s
        if ($LASTEXITCODE -ne 0) { throw "编译失败：$s" }
        $n++
        Write-Progress -Activity "编译 CUI" -Status "$n / $($srcs.Count)" -PercentComplete (100 * $n / $srcs.Count)
    }
    Write-Progress -Activity "编译 CUI" -Completed

    if (Test-Path $lib) { Remove-Item $lib -Force }
    $objs = Get-ChildItem (Join-Path $obj "*.o") | ForEach-Object { $_.FullName }
    & $ar rcs $lib @objs
    if ($LASTEXITCODE -ne 0) { throw "ar 失败" }
    Write-Host "==> $lib"
}

function Do-Dev {
    if (-not (Test-Path $lib)) { throw "缺少 $lib，先运行 .\build-win.ps1 lib" }
    if (Get-Process -Name "app_dev" -ErrorAction SilentlyContinue) {
        throw "app_dev.exe 还在运行，Windows 不允许覆盖它 —— 先关掉窗口再编译"
    }
    New-Item -ItemType Directory -Force -Path $bin | Out-Null
    $srcs = App-Sources
    $res = App-Resource
    Write-Host "==> gcc -O0 编应用（迭代构建）"
    & $gcc -O0 -g -std=gnu99 -DNDEBUG -I $inc `
        -o (Join-Path $bin "app_dev.exe") @srcs $res $lib @winLibs
    if ($LASTEXITCODE -ne 0) { throw "gcc 构建失败" }
    Write-Host "==> bin\app_dev.exe"
}

function Do-Release {
    if (-not (Test-Path $lib)) { throw "缺少 $lib，先运行 .\build-win.ps1 lib" }
    if (Get-Process -Name "app" -ErrorAction SilentlyContinue) {
        throw "app.exe 还在运行，Windows 不允许覆盖它 —— 先在托盘右键「退出」再编译"
    }
    New-Item -ItemType Directory -Force -Path $bin | Out-Null
    $srcs = App-Sources
    $res = App-Resource
    Write-Host "==> gcc 编应用（发布构建 -O2 -Wall -Wextra）"
    & $gcc -O2 -std=gnu99 -DNDEBUG -Wall -Wextra -Wno-missing-field-initializers `
        -Wno-unused-parameter -mwindows -I $inc -o (Join-Path $bin "app.exe") @srcs $res $lib @winLibs
    if ($LASTEXITCODE -ne 0) { throw "gcc 构建失败" }
    Write-Host "==> bin\app.exe"
}

function Do-Test {
    New-Item -ItemType Directory -Force -Path $bin | Out-Null
    Write-Host "==> gcc 编译 tests/test_store.c"
    & $gcc -std=gnu99 -O1 -I $inc -I (Join-Path $root "src") `
        -o (Join-Path $bin "test_store.exe") `
        (Join-Path $root "tests\test_store.c") (Join-Path $root "src\store.c")
    if ($LASTEXITCODE -ne 0) { throw "测试编译失败" }
    & (Join-Path $bin "test_store.exe")
    if ($LASTEXITCODE -ne 0) { throw "测试失败" }
}

# 局域网互传：同一进程里开两个窗口模型，走真 UDP 广播 + 真 TCP 验证一遍
function Do-TestLan {
    New-Item -ItemType Directory -Force -Path $bin | Out-Null
    Write-Host "==> gcc 编译 tests/test_lan.c"
    & $gcc -std=gnu99 -O1 -I $inc -I (Join-Path $root "src") `
        -o (Join-Path $bin "test_lan.exe") `
        (Join-Path $root "tests\test_lan.c") (Join-Path $root "src\lan.c") -lws2_32
    if ($LASTEXITCODE -ne 0) { throw "局域网互传测试编译失败" }
    & (Join-Path $bin "test_lan.exe")
    if ($LASTEXITCODE -ne 0) { throw "局域网互传测试失败" }
}

function Do-Shot {
    $exe = Join-Path $bin "app_dev.exe"
    if (-not (Test-Path $exe)) { throw "先运行 .\build-win.ps1 dev" }

    $demo = Join-Path $env:TEMP "tp-demo"
    Remove-Item $demo -Recurse -Force -ErrorAction SilentlyContinue
    New-Item -ItemType Directory -Force -Path (Join-Path $demo "notes") | Out-Null

    $utf8 = New-Object System.Text.UTF8Encoding($false)
    [IO.File]::WriteAllText((Join-Path $demo "notes\20261204-101500.md"), @"
---
color: yellow
---

# 2d slam 的仿真环境设计

## 1. 传感器设计
- lds
- cam
- 碰撞检测

**重点**：位姿图优化，~~旧方案~~ 改成分段优化，`PoseGraph` 每 10 帧一次。

- [ ] 完成位姿图优化
- [x] 调研 SelfToF

> 下周三前给结论
"@, $utf8)
    [IO.File]::WriteAllText((Join-Path $demo "notes\20261203-120000.md"), @"
---
color: green
---

## 任务列表

- [ ] 完成位姿图优化
- [ ] 调研 SelfToF 算法
- [x] 单点 tof 方案
"@, $utf8)
    [IO.File]::WriteAllText((Join-Path $demo "notes\20261202-090000.md"), @"
---
color: pink
---

### 周五复盘

- [ ] 整理会议纪要
- [x] 更新周报
"@, $utf8)

    $out = Join-Path $root "out"
    New-Item -ItemType Directory -Force -Path $out | Out-Null

    $env:TODOPLUS_DIR = $demo
    & $exe --shot (Join-Path $out "list.png") --frames 30
    & $exe --shot (Join-Path $out "note.png") --frames 30 --note (Join-Path $demo "notes\20261204-101500.md")
}

function Do-Clean {
    # 只清产物，保留 bin\notes、bin\trash 里的便签数据
    Remove-Item (Join-Path $root "build"), "$libD\libcui.a" -Recurse -Force -ErrorAction SilentlyContinue
    Get-ChildItem $bin -File -ErrorAction SilentlyContinue | Remove-Item -Force
    Write-Host "已清理（保留 bin\notes、bin\trash）"
}

switch ($Cmd.ToLower()) {
    "lib"     { Do-Lib }
    "dev"     { Do-Dev }
    "release" { Do-Release }
    "test"    { Do-Test }
    "test-lan" { Do-TestLan }
    "shot"    { Do-Shot }
    "clean"   { Do-Clean }
    default {
        Write-Host "用法: .\build-win.ps1 [lib|dev|release|test|test-lan|shot|clean]"
        exit 1
    }
}
