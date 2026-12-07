# downloader_practice.ps1 —— L2-15 视频下载 SDK 端到端实验
#
# 链路：ffmpeg 自产小 MP4 二进制素材 -> downloader 分片下载（首遍 DOWNLOADED）
#       -> 第二次同目录再跑（分片已存在，全部 RESUMED，体现断点续传）
#       -> 合并 merged.bin 并做 CRC32 一致性校验
# 用法：powershell -NoProfile -ExecutionPolicy Bypass -File scripts\downloader_practice.ps1 <downloader.exe 路径>

param([string]$Exe)

$ErrorActionPreference = 'Stop'
. (Join-Path $PSScriptRoot '..\..\..\tools\avtool.ps1')

$repoRoot = (Resolve-Path (Join-Path $PSScriptRoot '..\..\..')).Path
$outDir   = Join-Path $repoRoot 'build\_artifacts\L2-15-video-downloader'
New-Item -ItemType Directory -Force -Path $outDir | Out-Null

function Assert-True([bool]$cond, [string]$msg) {
    if (-not $cond) { throw "断言失败: $msg" }
}
function Run-Tool([string[]]$ToolArgs) {
    Write-Host ("  $ downloader " + ($ToolArgs -join ' ')) -ForegroundColor DarkGray
    $r = Invoke-AvNative $Exe $ToolArgs
    if ($r.Output) { Write-Host "    $($r.Output -replace "`r?`n", "`n    ")" }
    return $r
}

if (-not $Exe) {
    $cand = Get-ChildItem -Path (Join-Path $repoRoot 'build') -Recurse -Filter 'downloader.exe' -ErrorAction SilentlyContinue | Select-Object -First 1
    if (-not $cand) { throw "未找到 downloader.exe，请先构建或显式传入路径" }
    $Exe = $cand.FullName
}
Assert-True (Test-Path $Exe) "downloader 不存在: $Exe"

# ---------- 1) 生成测试源文件（真实二进制素材）----------
Write-Host "== 1) 用 ffmpeg 生成小 MP4 素材 ==" -ForegroundColor Cyan
$srcMp4 = Join-Path $outDir 'src.mp4'
$ffArgs = @(
    '-y','-f','lavfi','-i','testsrc2=size=160x120:rate=15:duration=2',
    '-c:v','libx264','-pix_fmt','yuv420p',$srcMp4
)
$rf = Invoke-AvNative $AvTool.Ffmpeg $ffArgs
Assert-True ($rf.Code -eq 0) "ffmpeg 生成素材失败: $($rf.Output)"
Assert-True (Test-Path $srcMp4) "素材未生成: $srcMp4"
$srcLen = (Get-Item $srcMp4).Length
Assert-True ($srcLen -gt 0) "素材为空: $srcMp4"
Write-Host "  素材: $srcMp4 ($srcLen 字节)"

$chunkSize = 20000
$dlDir = Join-Path $outDir 'dl'
if (Test-Path $dlDir) { Remove-Item -Recurse -Force $dlDir }

# ---------- 2) 第一次运行：全新分片，应为 DOWNLOADED ----------
Write-Host "== 2) 第一次运行（全新分片）==" -ForegroundColor Cyan
$r1 = Run-Tool @($srcMp4, $dlDir, "$chunkSize")
Assert-True ($r1.Code -eq 0) "第一次运行失败 (exit=$($r1.Code)): $($r1.Output)"
$t1 = $r1.Output
Assert-True ($t1 -match 'OK') "输出应含 OK"
Assert-True ($t1 -match 'CRC32Match:\s*yes') "CRC32Match 应为 yes"

$mIn  = [regex]::Match($t1, 'InputSize:\s*(\d+)').Groups[1].Value
$mMer = [regex]::Match($t1, 'MergedSize:\s*(\d+)').Groups[1].Value
Assert-True ($mIn -ne '' -and $mMer -ne '') "应能解析 InputSize / MergedSize"
Assert-True ([int64]$mMer -eq [int64]$mIn) "MergedSize($mMer) 应等于 InputSize($mIn)"

# ---------- 3) 第一次运行应有 DOWNLOADED ----------
Write-Host "== 3) 第一次运行应出现 DOWNLOADED ==" -ForegroundColor Cyan
$downloaded1 = ([regex]::Matches($t1, 'DOWNLOADED')).Count
Assert-True ($downloaded1 -gt 0) "第一次运行 DOWNLOADED 次数应 > 0，实际 $downloaded1"
Write-Host "  DOWNLOADED 次数 = $downloaded1"

# ---------- 4) 第二次运行：分片已在，应全部 RESUMED ----------
Write-Host "== 4) 第二次运行（同一 out_dir，断点续传）==" -ForegroundColor Cyan
$r2 = Run-Tool @($srcMp4, $dlDir, "$chunkSize")
Assert-True ($r2.Code -eq 0) "第二次运行失败 (exit=$($r2.Code)): $($r2.Output)"
$t2 = $r2.Output
Assert-True ($t2 -match 'CRC32Match:\s*yes') "第二次运行 CRC32Match 应为 yes"

$mChunks = [regex]::Match($t2, 'Chunks:\s*(\d+)').Groups[1].Value
Assert-True ($mChunks -ne '') "应能解析 Chunks"
$resumed2 = ([regex]::Matches($t2, 'RESUMED')).Count
Assert-True ($resumed2 -eq [int]$mChunks) "第二次运行 RESUMED 次数($resumed2) 应等于 Chunks($mChunks)"
Write-Host "  RESUMED 次数 = $resumed2 / Chunks = $mChunks"

Write-Host "downloader_practice PASS" -ForegroundColor Green
Write-Host "产物目录: $outDir"
exit 0
