# hevc_practice.ps1 —— L3-10 HEVC/H.265 码流分析端到端实验
#
# 链路：ffmpeg 自产已知分辨率 HEVC 裸流(640x360@25, libx265) -> hevc_parser 解析 NAL/SPS
#       -> 断言宽高与 VPS/SPS/PPS 存在 -> 用 ffprobe 交叉核对宽高
# 用法：powershell -NoProfile -ExecutionPolicy Bypass -File scripts\hevc_practice.ps1 <hevc_parser.exe 路径>

param([string]$Exe)

$ErrorActionPreference = 'Stop'
. (Join-Path $PSScriptRoot '..\..\..\tools\avtool.ps1')

$repoRoot = (Resolve-Path (Join-Path $PSScriptRoot '..\..\..')).Path
$outDir   = Join-Path $repoRoot 'build\_artifacts\L3-10-hevc-lab'
New-Item -ItemType Directory -Force -Path $outDir | Out-Null

if (-not $Exe) {
    $cand = Get-ChildItem -Path (Join-Path $repoRoot 'build') -Recurse -Filter 'hevc_parser.exe' -ErrorAction SilentlyContinue | Select-Object -First 1
    if (-not $cand) { throw "未找到 hevc_parser.exe，请先构建或显式传入路径" }
    $Exe = $cand.FullName
}
if (-not (Test-Path $Exe)) { throw "hevc_parser 不存在: $Exe" }

function Assert-True([bool]$cond, [string]$msg) {
    if (-not $cond) { throw "断言失败: $msg" }
}
function Run-Tool([string[]]$ToolArgs) {
    Write-Host ("  $ hevc_parser " + ($ToolArgs -join ' ')) -ForegroundColor DarkGray
    $r = Invoke-AvNative $Exe $ToolArgs
    if ($r.Output) { Write-Host "    $($r.Output -replace "`r?`n", "`n    ")" }
    return $r
}

# 期望分辨率（已知尺寸，便于比对）
$expW = 640
$expH = 360
$expFps = 25

# ---------- 0) ffmpeg 自产已知尺寸 HEVC 裸流 ----------
Write-Host "== 0) 生成已知尺寸 HEVC 裸流（640x360@25，libx265，2s）==" -ForegroundColor Cyan
$h265 = Join-Path $outDir 'src.h265'
$r = Invoke-AvNative $AvTool.Ffmpeg @(
    '-hide_banner','-loglevel','error','-y',
    '-f','lavfi','-i',"testsrc2=size=${expW}x${expH}:rate=${expFps}:duration=2",
    '-c:v','libx265','-pix_fmt','yuv420p',
    '-x265-params','keyint=25:min-keyint=25:scenecut=0',
    '-an','-f','hevc',
    $h265)
if ($r.Code -ne 0) { throw "生成 HEVC 裸流失败: $($r.Output)" }
Assert-True (Test-Path $h265) "HEVC 裸流未生成"
Write-Host ("    裸流大小: " + (Get-Item $h265).Length + " B")

# ---------- 1) hevc_parser info：断言宽高与 VPS/SPS/PPS ----------
Write-Host "== 1) hevc_parser info 解析 NAL 统计与 SPS ==" -ForegroundColor Cyan
$res = Run-Tool @('info', $h265)
Assert-True ($res.Code -eq 0) "hevc_parser info 解析失败 (exit=$($res.Code))"
$txt = $res.Output

Assert-True ($txt -match 'Width:(\d+)')  "应输出 Width 行"
$pW = [int]$Matches[1]
Assert-True ($txt -match 'Height:(\d+)') "应输出 Height 行"
$pH = [int]$Matches[1]
Assert-True ($pW -eq $expW) "解析宽应为 $expW（实际 $pW）"
Assert-True ($pH -eq $expH) "解析高应为 $expH（实际 $pH）"
Write-Host "    解析值: ${pW}x${pH}"

foreach ($nalKey in @('NalVPS','NalSPS','NalPPS')) {
    Assert-True ($txt -match "$nalKey`:(\d+)") "应输出 $nalKey 行"
    $n = [int]$Matches[1]
    Assert-True ($n -ge 1) "$nalKey 应 >= 1（实际 $n）"
}
Assert-True ($txt -match 'CTUSize:(\d+)') "应输出 CTU 尺寸"
Write-Host ("    CTU 尺寸: " + $Matches[1])

# ---------- 2) hevc_parser nal：逐 NAL 列出类型名与长度 ----------
Write-Host "== 2) hevc_parser nal 列出 NAL 单元 ==" -ForegroundColor Cyan
$nal = Run-Tool @('nal', $h265)
Assert-True ($nal.Code -eq 0) "hevc_parser nal 失败 (exit=$($nal.Code))"
$nalLines = ($nal.Output -split "`r?`n") | Where-Object { $_ -match '^Nal#' }
Assert-True ($nalLines.Count -ge 3) "应至少列出 3 个 NAL（实际 $($nalLines.Count)）"
foreach ($t in @('VPS_NUT','SPS_NUT','PPS_NUT')) {
    Assert-True ($nal.Output -match $t) "NAL 列表应含 $t"
}
Write-Host ("    NAL 行数: " + $nalLines.Count)

# ---------- 3) hevc_parser check：自检 VPS/SPS/PPS 与宽高 ----------
Write-Host "== 3) hevc_parser check 自检 ==" -ForegroundColor Cyan
$chk = Run-Tool @('check', $h265)
Assert-True ($chk.Code -eq 0) "hevc_parser check 失败 (exit=$($chk.Code)): $($chk.Output)"
Assert-True ($chk.Output -match 'Check:OK') "check 应输出 Check:OK"

# ---------- 4) ffprobe 交叉核对宽高 ----------
Write-Host "== 4) ffprobe 交叉核对宽高/codec ==" -ForegroundColor Cyan
$probe = Invoke-AvNative $AvTool.Ffprobe @(
    '-v','error','-select_streams','v:0',
    '-show_entries','stream=width,height,codec_name',
    '-of','default=nw=1', $h265)
Assert-True ($probe.Code -eq 0) "ffprobe 解析失败: $($probe.Output)"
Write-Host "    $($probe.Output -replace "`r?`n", " / ")"
Assert-True ($probe.Output -match 'codec_name=hevc') "ffprobe codec 应为 hevc"
Assert-True ($probe.Output -match "width=$expW")  "ffprobe 宽应为 $expW"
Assert-True ($probe.Output -match "height=$expH") "ffprobe 高应为 $expH"
if ($probe.Output -match 'width=(\d+)')  { $fW = [int]$Matches[1] } else { throw "ffprobe 未报 width" }
if ($probe.Output -match 'height=(\d+)') { $fH = [int]$Matches[1] } else { throw "ffprobe 未报 height" }
Assert-True ($pW -eq $fW) "解析宽应与 ffprobe 一致（$pW vs $fW）"
Assert-True ($pH -eq $fH) "解析高应与 ffprobe 一致（$pH vs $fH）"

Write-Host "hevc_practice PASS" -ForegroundColor Green
Write-Host "产物目录: $outDir"
exit 0
