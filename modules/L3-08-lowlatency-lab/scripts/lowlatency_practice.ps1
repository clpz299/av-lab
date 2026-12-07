# lowlatency_practice.ps1 —— L3-08 秒开与低延迟优化专项端到端实验
#
# 链路：ffmpeg 自产已知视频 -> 切 1s 分片 HLS(-g 25 -keyint_min 25 -sc_threshold 0)
#       -> ffprobe 交叉核对分片时长/关键帧间隔
#       -> latency_tool startup 量化默认参数组首帧延迟
#       -> latency_tool optimize 对比默认组与低延迟组
#       -> 断言 低延迟首帧 < 默认首帧、降幅 > 0、HLS 分片≈1s
# 用法：powershell -NoProfile -ExecutionPolicy Bypass -File scripts\lowlatency_practice.ps1 [latency_tool.exe 路径]

param([string]$Exe)

$ErrorActionPreference = 'Stop'
. (Join-Path $PSScriptRoot '..\..\..\tools\avtool.ps1')

$repoRoot = (Resolve-Path (Join-Path $PSScriptRoot '..\..\..')).Path
$outDir   = Join-Path $repoRoot 'build\_artifacts\L3-08-lowlatency-lab'
New-Item -ItemType Directory -Force -Path $outDir | Out-Null

if (-not $Exe) {
    $cand = Get-ChildItem -Path (Join-Path $repoRoot 'build') -Recurse -Filter 'latency_tool.exe' -ErrorAction SilentlyContinue | Select-Object -First 1
    if (-not $cand) { throw "未找到 latency_tool.exe，请先构建或显式传入路径" }
    $Exe = $cand.FullName
}
if (-not (Test-Path $Exe)) { throw "latency_tool 不存在: $Exe" }

function Assert-True([bool]$cond, [string]$msg) {
    if (-not $cond) { throw "断言失败: $msg" }
}
function Run-Tool([string[]]$ToolArgs) {
    Write-Host ("  $ latency_tool " + ($ToolArgs -join ' ')) -ForegroundColor DarkGray
    $r = Invoke-AvNative $Exe $ToolArgs
    if ($r.Output) { Write-Host "    $($r.Output -replace "`r?`n", "`n    ")" }
    return $r
}

$fps    = 25      # 帧率
$segSec = 1       # 期望的 HLS 分片时长（秒）
$durSec = 8       # 素材时长（秒）

# ---------- 0) ffmpeg 自产已知视频（GOP=1s，关键帧每 1s 一个）----------
Write-Host "== 0) 生成已知视频（testsrc2 320x240@25，8s，GOP=1s）==" -ForegroundColor Cyan
$src = Join-Path $outDir 'src.mp4'
$r = Invoke-AvNative $AvTool.Ffmpeg @(
    '-hide_banner','-loglevel','error','-y',
    '-f','lavfi','-i',"testsrc2=size=320x240:rate=${fps}:duration=${durSec}",
    '-c:v','libx264','-pix_fmt','yuv420p',
    '-g','25','-keyint_min','25','-sc_threshold','0','-an',
    $src)
if ($r.Code -ne 0) { throw "生成视频失败: $($r.Output)" }
Assert-True (Test-Path $src) "src.mp4 未生成"
Write-Host ("    src.mp4 大小: " + (Get-Item $src).Length + " B")

# ---------- 1) 切 HLS（1s 分片）----------
Write-Host "== 1) 切成 1s 分片 HLS（-hls_time 1 -hls_list_size 0）==" -ForegroundColor Cyan
$m3u8 = Join-Path $outDir 'index.m3u8'
Get-ChildItem -Path $outDir -Filter 'seg_*.ts' -ErrorAction SilentlyContinue | Remove-Item -Force
if (Test-Path $m3u8) { Remove-Item $m3u8 -Force }
$r = Invoke-AvNative $AvTool.Ffmpeg @(
    '-hide_banner','-loglevel','error','-y',
    '-i',$src,'-c','copy','-f','hls',
    '-hls_time','1','-hls_list_size','0','-hls_playlist_type','vod',
    '-hls_segment_filename',"$outDir/seg_%03d.ts", $m3u8)
if ($r.Code -ne 0) { throw "切片失败: $($r.Output)" }
Assert-True (Test-Path $m3u8) "m3u8 未生成"
$tsCount = (Get-ChildItem -Path $outDir -Filter 'seg_*.ts').Count
Write-Host "    生成 .ts 分片数: $tsCount"
Assert-True ($tsCount -ge 2) "应至少生成 2 个 .ts 分片（实际 $tsCount）"

# ---------- 2) ffprobe 交叉核对：分片时长 ≈ 1s ----------
Write-Host "== 2) ffprobe 交叉核对分片时长 ==" -ForegroundColor Cyan
$seg0 = Join-Path $outDir 'seg_000.ts'
Assert-True (Test-Path $seg0) "seg_000.ts 未生成"
$segDurTxt = (Invoke-AvNative $AvTool.Ffprobe @(
    '-v','error','-show_entries','format=duration','-of','default=nw=1:nk=1', $seg0)).Output.Trim()
$segDur = [double]$segDurTxt
Write-Host "    seg_000.ts 时长=$segDur s（期望约 ${segSec}s）"
Assert-True ([Math]::Abs($segDur - $segSec) -lt 0.2) "HLS 分片时长应约 ${segSec}s（实际 $segDur）"

# ---------- 3) ffprobe 交叉核对：关键帧间隔 ≈ 1s（= GOP 25 帧 @ 25fps）----------
Write-Host "== 3) ffprobe 交叉核对关键帧间隔 ==" -ForegroundColor Cyan
$kf = Invoke-AvNative $AvTool.Ffprobe @(
    '-v','error','-select_streams','v:0','-skip_frame','nokey',
    '-show_entries','frame=key_frame','-of','csv=p=0', $src)
$kfCount = (($kf.Output -split "`r?`n") | Where-Object { $_.Trim() -eq '1' }).Count
$all = Invoke-AvNative $AvTool.Ffprobe @(
    '-v','error','-select_streams','v:0',
    '-show_entries','frame=key_frame','-of','csv=p=0', $src)
$frameCount = (($all.Output -split "`r?`n") | Where-Object { $_.Trim() -ne '' }).Count
Assert-True ($kfCount -ge 2) "应存在多个关键帧（实际 $kfCount）"
$keyIntFrames = [double]$frameCount / [double]$kfCount
$keyIntSec    = $keyIntFrames / $fps
Write-Host "    总帧数=$frameCount 关键帧数=$kfCount 平均关键帧间隔=$keyIntFrames 帧（$keyIntSec s）"
Assert-True ([Math]::Abs($keyIntSec - 1) -lt 0.2) "关键帧间隔应约 1s（实际 $keyIntSec）"

# ---------- 4) latency_tool startup：量化默认参数组首帧延迟 ----------
Write-Host "== 4) latency_tool startup：默认参数组 ==" -ForegroundColor Cyan
$st = Run-Tool @('startup','--segment','4','--gop','50','--fps','25','--probesize','5000','--analyzeduration','5000')
Assert-True ($st.Code -eq 0) "startup 失败 (exit=$($st.Code))"
$stxt = $st.Output
Assert-True ($stxt -match 'FirstFrameMs:\s*([0-9.]+)') "startup 应输出 FirstFrameMs"
$firstFrame = [double]$Matches[1]
Assert-True ($stxt -match 'SteadyLatencyMs:\s*([0-9.]+)') "startup 应输出 SteadyLatencyMs"
$steady = [double]$Matches[1]
Write-Host "    FirstFrameMs=$firstFrame SteadyLatencyMs=$steady"
Assert-True ($firstFrame -gt 0) "FirstFrameMs 应 > 0"
Assert-True ($steady -gt 0)     "SteadyLatencyMs 应 > 0"

# ---------- 5) latency_tool optimize：默认 vs 低延迟 ----------
Write-Host "== 5) latency_tool optimize：低延迟优化对比 ==" -ForegroundColor Cyan
$op = Run-Tool @('optimize')
Assert-True ($op.Code -eq 0) "optimize 失败 (exit=$($op.Code))"
$otxt = $op.Output
Assert-True ($otxt -match 'DefaultFirstFrameMs:\s*([0-9.]+)')    "optimize 应输出 DefaultFirstFrameMs"
$defFf = [double]$Matches[1]
Assert-True ($otxt -match 'LowLatencyFirstFrameMs:\s*([0-9.]+)') "optimize 应输出 LowLatencyFirstFrameMs"
$lowFf = [double]$Matches[1]
Assert-True ($otxt -match 'ReductionPct:\s*([0-9.]+)')           "optimize 应输出 ReductionPct"
$redPct = [double]$Matches[1]
Assert-True ($otxt -match 'PASS') "optimize 应输出 PASS"
Write-Host "    Default=$defFf LowLatency=$lowFf ReductionPct=$redPct%"
Assert-True ($lowFf -lt $defFf) "低延迟首帧应小于默认首帧（$lowFf vs $defFf）"
Assert-True ($redPct -gt 0)     "降幅应 > 0（实际 $redPct）"

Write-Host "lowlatency_practice PASS" -ForegroundColor Green
Write-Host "产物目录: $outDir"
exit 0
