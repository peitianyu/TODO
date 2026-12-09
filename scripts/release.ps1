# 一条命令发布：打包 → 打 tag 推送 → 建 GitHub Release → 上传 exe 与 zip。
# 用法：
#   .\scripts\release.ps1 -Version 1.1.0 -NotesFile notes.md
# 依赖：仓库已配 origin、Windows 凭据里存着 github.com 的 token（git push 用同一个）。
param(
    [Parameter(Mandatory = $true)][string]$Version,     # 例 1.1.0
    [string]$Repo = "peitianyu/TODO",
    [string]$NotesFile,                                  # markdown 文件；不给则用版本号一句话
    [switch]$NoPush                                      # 只打包与建 Release，不动 git
)

$ErrorActionPreference = "Stop"
[Net.ServicePointManager]::SecurityProtocol = [Net.SecurityProtocolType]::Tls12

$root = Split-Path $PSScriptRoot -Parent
$bin = Join-Path $root "bin"
$zip = Join-Path $bin "todo-plus-$Version-win64.zip"
$exe = Join-Path $bin "app.exe"
$tag = "v$Version"

# --- 版本信息必须和 app.rc 一致，避免 exe 属性与 release 对不上 ---
$rc = Get-Content (Join-Path $root "src\app.rc") -Raw
if ($rc -notmatch "FILEVERSION\s+(\d+),(\d+),(\d+),(\d+)") { throw "app.rc 里找不到 FILEVERSION" }
$rcVersion = "$($Matches[1]).$($Matches[2]).$($Matches[3])"
if ($rcVersion -ne $Version) {
    throw "app.rc 的版本是 $rcVersion，和 -Version $Version 不一致；先改 app.rc 再发布"
}
if (-not (Test-Path $exe)) { throw "先跑 .\build-win.ps1 release" }

# --- app.h 里的 TP_APP_VERSION 也要和它一致，运行时的「检查更新」靠它比版本 ---
$h = Get-Content (Join-Path $root "src\app.h") -Raw
if ($h -notmatch '#define\s+TP_APP_VERSION\s+"([\d.]+)"') { throw "app.h 里找不到 TP_APP_VERSION" }
if ($Matches[1] -ne $Version) {
    throw "app.h 的 TP_APP_VERSION 是 $($Matches[1])，和 -Version $Version 不一致；先改 app.h 再发布"
}

# --- 打包 ---
Compress-Archive -Path $exe -DestinationPath $zip -Force
Write-Host ("zip: {0}  {1} bytes" -f $zip, (Get-Item $zip).Length)

# --- git tag ---
if (-not $NoPush) {
    if ((git status --porcelain)) { throw "工作区不干净，先提交" }
    git tag -f $tag | Out-Null
    git push | Out-Null
    git push -f origin $tag | Out-Null
    Write-Host "pushed branch and $tag"
}

# --- token：读 GCM 存在 Windows 凭据里的 github.com 条目，不打印 ---
if (-not ("TpCred" -as [type])) {
Add-Type @"
using System;
using System.Runtime.InteropServices;
public static class TpCred {
    [StructLayout(LayoutKind.Sequential, CharSet=CharSet.Unicode)]
    public struct CREDENTIAL {
        public int Flags;
        public int Type;
        public string TargetName;
        public string Comment;
        public System.Runtime.InteropServices.ComTypes.FILETIME LastWritten;
        public int CredentialBlobSize;
        public IntPtr CredentialBlob;
        public int Persist;
        public int AttributeCount;
        public IntPtr Attributes;
        public string TargetAlias;
        public string UserName;
    }
    [DllImport("advapi32.dll", SetLastError=true, CharSet=CharSet.Unicode, EntryPoint="CredReadW")]
    public static extern bool CredRead(string target, int type, int flags, out IntPtr cred);
    [DllImport("advapi32.dll", SetLastError=true)]
    public static extern bool CredFree(IntPtr buf);
}
"@
}
$ptr = [IntPtr]::Zero
$c = $null
foreach ($t in @("git:https://github.com", "https://github.com:$($env:USERNAME)")) {
    if ([TpCred]::CredRead($t, 1, 0, [ref]$ptr)) {
        $c = [Runtime.InteropServices.Marshal]::PtrToStructure($ptr, [Type]'TpCred+CREDENTIAL')
        break
    }
}
if (-not $c) { throw "Windows 凭据里没有 github.com 的 token（先 git push 一次）" }
$blob = New-Object byte[] $c.CredentialBlobSize
[Runtime.InteropServices.Marshal]::Copy($c.CredentialBlob, $blob, 0, $c.CredentialBlobSize)
[void][TpCred]::CredFree($ptr)
$token = ([Text.Encoding]::UTF8.GetString($blob).TrimEnd([char]0) -replace "[^\x21-\x7E]", "")
if (-not $token) { throw "凭据为空" }

$headers = @{
    Authorization = "token $token"
    "User-Agent"  = "todo-release"
    Accept        = "application/vnd.github+json"
}

# --- Release：已存在就复用（脚本可重复跑） ---
$rel = $null
try {
    $rel = Invoke-RestMethod -Method Get -Uri "https://api.github.com/repos/$Repo/releases/tags/$tag" -Headers $headers
    Write-Host "release exists: $($rel.html_url)"
} catch {
    $body = if ($NotesFile) { [IO.File]::ReadAllText((Resolve-Path $NotesFile), [Text.Encoding]::UTF8) } else { "" }
    $json = @{
        tag_name   = $tag
        name       = "Todo+ 便签 $Version"
        body       = $body
        draft      = $false
        prerelease = $false
    } | ConvertTo-Json -Depth 4
    $rel = Invoke-RestMethod -Method Post -Uri "https://api.github.com/repos/$Repo/releases" `
        -Headers $headers -Body ([Text.Encoding]::UTF8.GetBytes($json)) -ContentType "application/json; charset=utf-8"
    Write-Host "release created: $($rel.html_url)"
}

# --- 附件：exe 直下 + zip ---
foreach ($file in @($exe, $zip)) {
    $name = [IO.Path]::GetFileName($file)
    $up = "https://uploads.github.com/repos/$Repo/releases/$($rel.id)/assets?name=$name"
    try {
        $a = Invoke-RestMethod -Method Post -Uri $up -Headers $headers -InFile $file -ContentType "application/octet-stream"
        Write-Host ("asset: {0}  {1} bytes" -f $a.name, $a.size)
    } catch {
        Write-Host ("skip {0}（已存在或上传失败：{1}）" -f $name, $_.Exception.Message)
    }
}

Write-Host "done: https://github.com/$Repo/releases/tag/$tag"
