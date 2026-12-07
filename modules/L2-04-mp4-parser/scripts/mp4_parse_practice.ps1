# mp4_parse_practice.ps1 —— L2-04 MP4 封装结构解析端到端实验
#
# 链路：ffmpeg 自产带音视频的 MP4 -> mp4_parser 递归解析 box 树 -> 关键元数据汇总 -> ffprobe 交叉校验时长
# 用法：powershell -NoProfile -File scripts\mp4_parse_practice.ps1 <mp4_parser.exe 路径>

param([string]$Exe)

$ErrorActionPreference = 'Stop'
. (Join-Path $PSScriptRoot '..\..\..\tools\avtool.ps1')

$repoRoot = (Resolve-Path (Join-Path $PSScriptRoot '..\..\..')).Path
$outDir   = Join-Path $repoRoot 'build\_artifacts\L2-04-mp4-parser'
New-Item -ItemType Directory -Force -Path $outDir | Out-Null

if (-not $Exe) {
    $cand = Get-ChildItem -Path (Join-Path $repoRoot 'build') -Recurse -Filter 'mp4_parser.exe' -ErrorAction SilentlyContinue | Select-Object -First 1
    if (-not $cand) { throw "未找到 mp4_parser.exe，请先构建或显式传入路径" }
    $Exe = $cand.FullName
}
if (-not (Test-Path $Exe)) { throw "mp4_parser 不存在: $Exe" }

function Assert-True([bool]$cond, [string]$msg) {
    if (-not $cond) { throw "断言失败: $msg" }
}
function Run-Tool([string[]]$ToolArgs) {
    Write-Host ("  $ mp4_parser " + ($ToolArgs -join ' ')) -ForegroundColor DarkGray
    $r = Invoke-AvNative $Exe $ToolArgs
    if ($r.Output) { Write-Host "    $($r.Output -replace "`r?`n", "`n    ")" }
    return $r
}

# ---------- 0) ffmpeg 自产带音视频的 MP4 素材 ----------
Write-Host "== 0) 生成带音视频的 MP4 素材 ==" -ForegroundColor Cyan
$mp4 = Join-Path $outDir 'out.mp4'
$r = Invoke-AvNative $AvTool.Ffmpeg @(
    '-hide_banner','-loglevel','error','-y',
    '-f','lavfi','-i','testsrc2=size=320x240:rate=25:duration=2',
    '-f','lavfi','-i','sine=frequency=440:duration=2',
    '-c:v','libx264','-pix_fmt','yuv420p',
    '-c:a','aac','-shortest',
    $mp4)
if ($r.Code -ne 0) { throw "生成 MP4 失败: $($r.Output)" }
Assert-True (Test-Path $mp4) "out.mp4 未生成"
Write-Host ("    out.mp4 大小: " + (Get-Item $mp4).Length + " B")

# ---------- 1) 递归解析 box 树并断言关键内容 ----------
Write-Host "== 1) mp4_parser 递归解析 box 树 ==" -ForegroundColor Cyan
$res = Run-Tool @($mp4)
Assert-True ($res.Code -eq 0) "mp4_parser 解析失败 (exit=$($res.Code))"
$txt = $res.Output
Assert-True ($txt -match 'ftyp')      "输出应包含顶层 ftyp box"
Assert-True ($txt -match 'moov')      "输出应包含 moov box"
Assert-True ($txt -match 'tracks=2')  "应识别出 2 条 track（video + audio）"
Assert-True ($txt -match 'MVID \(mvhd\): timescale=(\d+) duration=(\d+)') "应输出 mvhd 的 timescale/duration"

# 解析 mp4_parser 汇总的 MVID 时长（duration / timescale）
$ts  = [int64]$Matches[1]
$dur = [int64]$Matches[2]
Assert-True ($ts -gt 0) "mvhd timescale 应大于 0"
$parserDur = [double]$dur / [double]$ts
Write-Host ("    mp4_parser 时长: {0:N3}s (timescale={1} duration={2})" -f $parserDur, $ts, $dur)

# ---------- 2) ffprobe 交叉校验容器时长 ----------
Write-Host "== 2) ffprobe 交叉校验时长 ==" -ForegroundColor Cyan
$probe = Invoke-AvNative $AvTool.Ffprobe @(
    '-v','error',
    '-show_entries','format=duration',
    '-of','default=nw=1',
    $mp4)
Assert-True ($probe.Code -eq 0) "ffprobe 解析 MP4 失败: $($probe.Output)"
Write-Host "    $($probe.Output -replace "`r?`n", " / ")"
if ($probe.Output -match 'duration=([0-9.]+)') { $probeDur = [double]$Matches[1] } else { throw "ffprobe 未返回 duration" }
Write-Host ("    ffprobe 时长: {0:N3}s" -f $probeDur)
$diff = [Math]::Abs($parserDur - $probeDur)
Assert-True ($diff -lt 0.5) "mp4_parser 与 ffprobe 时长偏差过大 ($parserDur vs $probeDur)"

Write-Host "mp4_parse_practice PASS" -ForegroundColor Green
Write-Host "产物目录: $outDir"
exit 0
