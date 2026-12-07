# transcode_practice.ps1 —— L2-09 FFmpeg API 全链路转码端到端实验
#
# 链路：ffmpeg 自产已知规格 MP4(640x360@25 + 440Hz 正弦音频) -> transcode_demo 全链路重编码
#       -> ffprobe 核对输出规格与时长 -> 断言
# 用法：powershell -NoProfile -ExecutionPolicy Bypass -File scripts\transcode_practice.ps1 <transcode_demo.exe 路径>
#
# 说明：本脚本仅在配置了 FFmpeg 开发库（能编译出 transcode_demo）的环境中运行。

param([string]$Exe)

$ErrorActionPreference = 'Stop'
. (Join-Path $PSScriptRoot '..\..\..\tools\avtool.ps1')

$repoRoot = (Resolve-Path (Join-Path $PSScriptRoot '..\..\..')).Path
$outDir   = Join-Path $repoRoot 'build\_artifacts\L2-09-ffmpeg-transcode'
New-Item -ItemType Directory -Force -Path $outDir | Out-Null

if (-not $Exe) {
    $cand = Get-ChildItem -Path (Join-Path $repoRoot 'build') -Recurse -Filter 'transcode_demo.exe' -ErrorAction SilentlyContinue | Select-Object -First 1
    if (-not $cand) { throw "未找到 transcode_demo.exe，请先构建或显式传入路径" }
    $Exe = $cand.FullName
}
if (-not (Test-Path $Exe)) { throw "transcode_demo 不存在: $Exe" }

function Assert-True([bool]$cond, [string]$msg) {
    if (-not $cond) { throw "断言失败: $msg" }
}
function Run-Tool([string[]]$ToolArgs) {
    Write-Host ("  $ transcode_demo " + ($ToolArgs -join ' ')) -ForegroundColor DarkGray
    $r = Invoke-AvNative $Exe $ToolArgs
    if ($r.Output) { Write-Host "    $($r.Output -replace "`r?`n", "`n    ")" }
    return $r
}

$expW = 640
$expH = 360

# ---------- 0) ffmpeg 自产带音视频的已知规格素材 ----------
Write-Host "== 0) 生成已知规格素材（640x360@25 视频 + 440Hz 音频，2s）==" -ForegroundColor Cyan
$src = Join-Path $outDir 'src.mp4'
$r = Invoke-AvNative $AvTool.Ffmpeg @(
    '-hide_banner','-loglevel','error','-y',
    '-f','lavfi','-i',"testsrc2=size=${expW}x${expH}:rate=25:duration=2",
    '-f','lavfi','-i','sine=frequency=440:sample_rate=44100:duration=2',
    '-c:v','libx264','-pix_fmt','yuv420p','-c:a','aac',
    $src)
if ($r.Code -ne 0) { throw "生成素材失败: $($r.Output)" }
Assert-True (Test-Path $src) "素材未生成"
Write-Host ("    素材大小: " + (Get-Item $src).Length + " B")

# ---------- 1) transcode_demo 全链路转码 ----------
Write-Host "== 1) transcode_demo 全链路重编码 ==" -ForegroundColor Cyan
$dst = Join-Path $outDir 'out.mp4'
$res = Run-Tool @($src, $dst)
Assert-True ($res.Code -eq 0) "转码失败 (exit=$($res.Code))"
Assert-True (Test-Path $dst) "输出文件未生成"
Assert-True ($res.Output -match 'OK:') "应输出 OK 行"

# ---------- 2) ffprobe 核对输出视频规格 ----------
Write-Host "== 2) ffprobe 核对输出视频规格 ==" -ForegroundColor Cyan
$probe = Invoke-AvNative $AvTool.Ffprobe @(
    '-v','error','-select_streams','v:0',
    '-show_entries','stream=width,height,codec_name',
    '-of','default=nw=1', $dst)
Assert-True ($probe.Code -eq 0) "ffprobe 解析失败: $($probe.Output)"
Write-Host "    $($probe.Output -replace "`r?`n", " / ")"
Assert-True ($probe.Output -match "width=$expW")  "输出宽应为 $expW"
Assert-True ($probe.Output -match "height=$expH") "输出高应为 $expH"

# ---------- 3) ffprobe 核对输出音频与时长 ----------
Write-Host "== 3) ffprobe 核对输出音频与时长 ==" -ForegroundColor Cyan
$probe2 = Invoke-AvNative $AvTool.Ffprobe @(
    '-v','error','-select_streams','a:0',
    '-show_entries','stream=codec_name,sample_rate',
    '-of','default=nw=1', $dst)
Assert-True ($probe2.Code -eq 0) "ffprobe 解析音频失败: $($probe2.Output)"
Write-Host "    $($probe2.Output -replace "`r?`n", " / ")"
Assert-True ($probe2.Output -match 'sample_rate=44100') "输出音频采样率应为 44100"

$dur = Invoke-AvNative $AvTool.Ffprobe @(
    '-v','error','-show_entries','format=duration','-of','default=nw=1:nk=1', $dst)
Assert-True ($dur.Code -eq 0) "ffprobe 时长解析失败"
if ($dur.Output -match '([0-9.]+)') { $d = [double]$Matches[1] } else { throw "未能解析时长" }
Write-Host "    时长: $d s"
Assert-True ([Math]::Abs($d - 2.0) -lt 0.3) "输出时长应约为 2s（实际 $d）"

Write-Host "transcode_practice PASS" -ForegroundColor Green
Write-Host "产物目录: $outDir"
exit 0
