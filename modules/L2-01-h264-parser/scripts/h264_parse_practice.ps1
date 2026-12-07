# h264_parse_practice.ps1 —— L2-01 H.264 SPS/PPS 字段级解析端到端实验
#
# 链路：ffmpeg 自产已知分辨率 MP4(640x360@25) -> 导出 Annex-B 裸流 -> h264_parser 解析 SPS/PPS
#       -> 断言宽高/帧率 -> 用 ffprobe 交叉核对
# 用法：powershell -NoProfile -ExecutionPolicy Bypass -File scripts\h264_parse_practice.ps1 <h264_parser.exe 路径>

param([string]$Exe)

$ErrorActionPreference = 'Stop'
. (Join-Path $PSScriptRoot '..\..\..\tools\avtool.ps1')

$repoRoot = (Resolve-Path (Join-Path $PSScriptRoot '..\..\..')).Path
$outDir   = Join-Path $repoRoot 'build\_artifacts\L2-01-h264-parser'
New-Item -ItemType Directory -Force -Path $outDir | Out-Null

if (-not $Exe) {
    $cand = Get-ChildItem -Path (Join-Path $repoRoot 'build') -Recurse -Filter 'h264_parser.exe' -ErrorAction SilentlyContinue | Select-Object -First 1
    if (-not $cand) { throw "未找到 h264_parser.exe，请先构建或显式传入路径" }
    $Exe = $cand.FullName
}
if (-not (Test-Path $Exe)) { throw "h264_parser 不存在: $Exe" }

function Assert-True([bool]$cond, [string]$msg) {
    if (-not $cond) { throw "断言失败: $msg" }
}
function Run-Tool([string[]]$ToolArgs) {
    Write-Host ("  $ h264_parser " + ($ToolArgs -join ' ')) -ForegroundColor DarkGray
    $r = Invoke-AvNative $Exe $ToolArgs
    if ($r.Output) { Write-Host "    $($r.Output -replace "`r?`n", "`n    ")" }
    return $r
}

# 期望分辨率（已知尺寸，便于比对）
$expW = 640
$expH = 360
$expFps = 25

# ---------- 0) ffmpeg 自产已知尺寸 MP4 素材 ----------
Write-Host "== 0) 生成已知尺寸 H.264 MP4 素材（640x360@25，2s）==" -ForegroundColor Cyan
$mp4 = Join-Path $outDir 'src.mp4'
$r = Invoke-AvNative $AvTool.Ffmpeg @(
    '-hide_banner','-loglevel','error','-y',
    '-f','lavfi','-i',"testsrc2=size=${expW}x${expH}:rate=${expFps}:duration=2",
    '-c:v','libx264','-pix_fmt','yuv420p',
    '-g','25','-keyint_min','25','-sc_threshold','0','-an',
    $mp4)
if ($r.Code -ne 0) { throw "生成 MP4 失败: $($r.Output)" }
Assert-True (Test-Path $mp4) "MP4 未生成"
Write-Host ("    MP4 大小: " + (Get-Item $mp4).Length + " B")

# ---------- 1) 导出 Annex-B 裸流 ----------
Write-Host "== 1) 导出 Annex-B 裸流（-bsf:v h264_mp4toannexb）==" -ForegroundColor Cyan
$annexb = Join-Path $outDir 'src_annexb.h264'
$r = Invoke-AvNative $AvTool.Ffmpeg @(
    '-hide_banner','-loglevel','error','-y',
    '-i', $mp4,
    '-c:v','copy','-bsf:v','h264_mp4toannexb','-f','h264',
    $annexb)
if ($r.Code -ne 0) { throw "导出裸流失败: $($r.Output)" }
Assert-True (Test-Path $annexb) "裸流未生成"

# ---------- 2) 用 h264_parser 解析 SPS/PPS ----------
Write-Host "== 2) h264_parser 解析裸流 SPS/PPS ==" -ForegroundColor Cyan
$res = Run-Tool @($annexb)
Assert-True ($res.Code -eq 0) "h264_parser 解析失败 (exit=$($res.Code))"
$txt = $res.Output

Assert-True ($txt -match 'SPS:') "应输出 SPS 行"
Assert-True ($txt -match 'PPS:') "应输出 PPS 行"
Assert-True ($txt -match 'profile=\S+\(\d+\)') "SPS 行应含 profile 名称与 idc"

# ---------- 3) 断言宽高（正则容错空格） ----------
Write-Host "== 3) 断言解析出的宽高 ==" -ForegroundColor Cyan
Assert-True ($txt -match "width\s*=\s*$expW")  "解析宽应为 $expW"
Assert-True ($txt -match "height\s*=\s*$expH") "解析高应为 $expH"
if ($txt -match 'width\s*=\s*(\d+)')  { $pW = [int]$Matches[1] } else { throw "未能解析 width" }
if ($txt -match 'height\s*=\s*(\d+)') { $pH = [int]$Matches[1] } else { throw "未能解析 height" }
Write-Host "    解析值: ${pW}x${pH}"

# ---------- 4) 断言帧率（VUI timing_info 计算） ----------
Write-Host "== 4) 断言解析出的帧率 ==" -ForegroundColor Cyan
Assert-True ($txt -match 'fps=([0-9.]+)') "SPS 行应含数值 fps（VUI timing_info）"
$pFps = [double]$Matches[1]
Write-Host "    解析帧率: $pFps"
Assert-True ([Math]::Abs($pFps - $expFps) -lt 0.5) "帧率应约为 $expFps（实际 $pFps）"

# ---------- 5) ffprobe 交叉核对 ----------
Write-Host "== 5) ffprobe 交叉核对宽高/profile/level ==" -ForegroundColor Cyan
$probe = Invoke-AvNative $AvTool.Ffprobe @(
    '-v','error','-select_streams','v:0',
    '-show_entries','stream=width,height,profile,level',
    '-of','default=nw=1', $mp4)
Assert-True ($probe.Code -eq 0) "ffprobe 解析失败: $($probe.Output)"
Write-Host "    $($probe.Output -replace "`r?`n", " / ")"
Assert-True ($probe.Output -match "width=$expW")  "ffprobe 宽应为 $expW"
Assert-True ($probe.Output -match "height=$expH") "ffprobe 高应为 $expH"
if ($probe.Output -match 'width=(\d+)')  { $fW = [int]$Matches[1] } else { throw "ffprobe 未报 width" }
if ($probe.Output -match 'height=(\d+)') { $fH = [int]$Matches[1] } else { throw "ffprobe 未报 height" }
Assert-True ($pW -eq $fW) "解析宽应与 ffprobe 一致（$pW vs $fW）"
Assert-True ($pH -eq $fH) "解析高应与 ffprobe 一致（$pH vs $fH）"
if ($probe.Output -match 'level=(\d+)') {
    $fLv = [int]$Matches[1]
    if ($txt -match 'level\s*=\s*(\d+)') {
        $pLv = [int]$Matches[1]
        Assert-True ($pLv -eq $fLv) "解析 level 应与 ffprobe 一致（$pLv vs $fLv）"
    }
}

Write-Host "h264_parse_practice PASS" -ForegroundColor Green
Write-Host "产物目录: $outDir"
exit 0
