# seg_cache_practice.ps1 —— L2-13 边下边播（本地代理 + 分片缓存）端到端实验
#
# 链路：ffmpeg 自产 4s / 1 秒一片的 HLS(m3u8 + ts) -> seg_cache 模拟分片预取与有界缓存
#       -> 断言 Segments==ts数、Hits+Misses==Segments、Evictions/Hits 合法
# 用法：powershell -NoProfile -ExecutionPolicy Bypass -File scripts\seg_cache_practice.ps1 <seg_cache.exe 路径>

param([string]$Exe)

$ErrorActionPreference = 'Stop'
. (Join-Path $PSScriptRoot '..\..\..\tools\avtool.ps1')

$repoRoot = (Resolve-Path (Join-Path $PSScriptRoot '..\..\..')).Path
$outDir   = Join-Path $repoRoot 'build\_artifacts\L2-13-local-proxy'
New-Item -ItemType Directory -Force -Path $outDir | Out-Null

if (-not $Exe) {
    $cand = Get-ChildItem -Path (Join-Path $repoRoot 'build') -Recurse -Filter 'seg_cache.exe' -ErrorAction SilentlyContinue | Select-Object -First 1
    if (-not $cand) { throw "未找到 seg_cache.exe，请先构建或显式传入路径" }
    $Exe = $cand.FullName
}
if (-not (Test-Path $Exe)) { throw "seg_cache 不存在: $Exe" }

$cap = 2                                            # 本实验统一用容量 2

function Assert-True([bool]$cond, [string]$msg) {
    if (-not $cond) { throw "断言失败: $msg" }
}
function Run-Tool([string[]]$ToolArgs) {
    Write-Host ("  $ seg_cache " + ($ToolArgs -join ' ')) -ForegroundColor DarkGray
    $r = Invoke-AvNative $Exe $ToolArgs
    if ($r.Output) { Write-Host "    $($r.Output -replace "`r?`n", "`n    ")" }
    return $r
}

# ---------- 0) ffmpeg 自产 4s / 1 秒一片的 HLS ----------
Write-Host "== 0) 生成 4s / 1 秒一片的 HLS（m3u8 + ts）==" -ForegroundColor Cyan
$m3u8 = Join-Path $outDir 'index.m3u8'
Get-ChildItem -Path $outDir -Filter 'seg_*.ts' -ErrorAction SilentlyContinue | Remove-Item -Force
if (Test-Path $m3u8) { Remove-Item $m3u8 -Force }
# 关键帧对齐 1s（-g 25 = 25fps 下每 1s 一个 IDR），否则 libx264 默认 GOP 远大于 1s，
# -hls_time 1 会被关键帧约束而失效（只会切出 1 段）。
$r = Invoke-AvNative $AvTool.Ffmpeg @(
    '-hide_banner','-loglevel','error','-y',
    '-f','lavfi','-i','testsrc2=size=320x240:rate=25:duration=4',
    '-c:v','libx264','-pix_fmt','yuv420p',
    '-g','25','-keyint_min','25','-sc_threshold','0',
    '-f','hls','-hls_time','1','-hls_list_size','0',
    '-hls_segment_filename',"$outDir/seg_%03d.ts", $m3u8)
if ($r.Code -ne 0) { throw "生成 HLS 失败: $($r.Output)" }
Assert-True (Test-Path $m3u8) "m3u8 未生成"

# ---------- 1) 统计 .ts 分片数 ----------
$tsCount = (Get-ChildItem -Path $outDir -Filter '*.ts').Count
Write-Host "    m3u8=$m3u8"
Write-Host "    生成 .ts 分片数: $tsCount"
Assert-True ($tsCount -gt 0) "应至少生成 1 个 .ts 分片"

# ---------- 2) seg_cache（根 m3u8，容量 2）----------
Write-Host "== 1) seg_cache 模拟分片预取 / 有界缓存（容量 $cap）==" -ForegroundColor Cyan
$res = Run-Tool @($m3u8, "$cap")
Assert-True ($res.Code -eq 0) "seg_cache 失败 (exit=$($res.Code)): $($res.Output)"
$txt = $res.Output
Assert-True ($txt -match 'OK') "输出应含 OK"

# ---------- 3) 断言 Segments == ts 数 ----------
Assert-True ($txt -match 'Segments:\s*(\d+)') "输出应含 Segments:"
$segs = [int]$Matches[1]
Write-Host "    Segments=$segs / tsCount=$tsCount"
Assert-True ($segs -eq $tsCount) "Segments 应等于 .ts 分片数（$segs vs $tsCount）"

# ---------- 4) 断言 Hits + Misses == Segments ----------
Assert-True ($txt -match 'Hits:\s*(\d+)')   "输出应含 Hits:"
$hits = [int]$Matches[1]
Assert-True ($txt -match 'Misses:\s*(\d+)') "输出应含 Misses:"
$misses = [int]$Matches[1]
Write-Host "    Hits=$hits Misses=$misses (sum=$($hits + $misses))"
Assert-True (($hits + $misses) -eq $segs) "Hits+Misses 应等于 Segments（$($hits + $misses) vs $segs）"

# ---------- 5) 断言 Evictions 存在且为整数 ----------
Assert-True ($txt -match 'Evictions:\s*(\d+)') "输出应含整数 Evictions:"
$evic = [int]$Matches[1]
Write-Host "    Evictions=$evic"

# ---------- 6) 容量>=2 且分片数>=4 时 Hits > 0 ----------
if ($cap -ge 2 -and $segs -ge 4) {
    Write-Host "== 2) 容量 $cap 复跑，确认存在命中 ==" -ForegroundColor Cyan
    $res2 = Run-Tool @($m3u8, "$cap")
    Assert-True ($res2.Code -eq 0) "seg_cache 复跑失败 (exit=$($res2.Code))"
    Assert-True ($res2.Output -match 'Hits:\s*(\d+)') "复跑输出应含 Hits:"
    $hits2 = [int]$Matches[1]
    Write-Host "    复跑 Hits=$hits2"
    Assert-True ($hits2 -gt 0) "容量>=2 且分片数>=4 时 Hits 应 > 0（实际 $hits2）"
}

Write-Host "seg_cache_practice PASS" -ForegroundColor Green
Write-Host "产物目录: $outDir"
exit 0
