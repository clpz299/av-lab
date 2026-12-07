# flv_parse_practice.ps1 —— L2-03 FLV 封装格式解析端到端实验
#
# 链路：ffmpeg 自产 FLV(testsrc2 + sine, H.264 + AAC) -> flv_parser 解析头与 Tag -> ffprobe 交叉校验容器类型
# 用法：powershell -NoProfile -ExecutionPolicy Bypass -File scripts\flv_parse_practice.ps1 <flv_parser.exe 路径>

param([string]$Exe)

$ErrorActionPreference = 'Stop'
. (Join-Path $PSScriptRoot '..\..\..\tools\avtool.ps1')

$repoRoot = (Resolve-Path (Join-Path $PSScriptRoot '..\..\..')).Path
$outDir   = Join-Path $repoRoot 'build\_artifacts\L2-03-flv-parser'
New-Item -ItemType Directory -Force -Path $outDir | Out-Null

function Assert-True([bool]$cond, [string]$msg) {
    if (-not $cond) { throw "断言失败: $msg" }
}

if (-not $Exe) {
    $cand = Get-ChildItem -Path (Join-Path $repoRoot 'build') -Recurse -Filter 'flv_parser.exe' -ErrorAction SilentlyContinue | Select-Object -First 1
    if (-not $cand) { throw "未找到 flv_parser.exe，请先构建或显式传入路径" }
    $Exe = $cand.FullName
}
if (-not (Test-Path $Exe)) { throw "flv_parser 不存在: $Exe" }

# ---------- 0) ffmpeg 自产 FLV 素材 ----------
Write-Host "== 0) 生成 FLV 素材（H.264 视频 + AAC 音频）==" -ForegroundColor Cyan
$flv = Join-Path $outDir 'out.flv'
$r = Invoke-AvNative $AvTool.Ffmpeg @(
    '-hide_banner','-loglevel','error','-y',
    '-f','lavfi','-i','testsrc2=size=320x240:rate=25:duration=2',
    '-f','lavfi','-i','sine=frequency=440:duration=2:sample_rate=44100',
    '-c:v','libx264','-pix_fmt','yuv420p',
    '-c:a','aac','-shortest',
    '-f','flv', $flv)
if ($r.Code -ne 0) { throw "生成 FLV 失败: $($r.Output)" }
Assert-True (Test-Path $flv) "FLV 未生成"
Write-Host ("    FLV 大小: " + (Get-Item $flv).Length + " B")

# ---------- 1) flv_parser 解析 FLV 头与 Tag ----------
Write-Host "== 1) flv_parser 解析 FLV 文件头与 Tag ==" -ForegroundColor Cyan
Write-Host ("  $ flv_parser " + $flv) -ForegroundColor DarkGray
$res = Invoke-AvNative $Exe @($flv)
if ($res.Output) { Write-Host "    $($res.Output -replace "`r?`n", "`n    ")" }
Assert-True ($res.Code -eq 0) "flv_parser 解析失败 (exit=$($res.Code))"

$txt = $res.Output
Assert-True ($txt -match 'signature=FLV') "输出应包含 signature=FLV"
Assert-True ($txt -match 'version=1')     "FLV 版本应为 1"
Assert-True ($txt -match 'hasVideo=1')    "输出应报告 hasVideo=1"
Assert-True ($txt -match 'hasAudio=1')    "输出应报告 hasAudio=1"

if ($txt -match 'audio=(\d+)\s+video=(\d+)\s+script=(\d+)') {
    $nAudio = [int]$Matches[1]; $nVideo = [int]$Matches[2]; $nScript = [int]$Matches[3]
} else {
    throw "未能从输出解析 Tag 计数"
}
Write-Host "    audio Tag=$nAudio, video Tag=$nVideo, script Tag=$nScript"
Assert-True ($nVideo -ge 1) "视频 Tag 数应 >= 1（实际 $nVideo）"
Assert-True ($nAudio -ge 1) "音频 Tag 数应 >= 1（实际 $nAudio）"

# ---------- 2) ffprobe 交叉校验容器类型 ----------
Write-Host "== 2) ffprobe 交叉校验容器类型 ==" -ForegroundColor Cyan
$probe = Invoke-AvNative $AvTool.Ffprobe @(
    '-v','error','-show_entries','format=format_name','-of','default=nw=1', $flv)
Assert-True ($probe.Code -eq 0) "ffprobe 解析失败: $($probe.Output)"
Write-Host "    $($probe.Output -replace "`r?`n", " / ")"
Assert-True ($probe.Output -match 'format_name=.*flv') "ffprobe 应识别为 flv 容器"

Write-Host "flv_parse_practice PASS" -ForegroundColor Green
Write-Host "产物目录: $outDir"
exit 0
