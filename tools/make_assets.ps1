# make_assets.ps1 —— 生成 av-lab 公共测试素材到 assets/
# 用法： powershell -NoProfile -File tools\make_assets.ps1 [-Force]
# 依赖：便携工具链中的 ffmpeg（经 tools\avtool.ps1 解析）

param(
    [switch]$Force
)

$ErrorActionPreference = 'Stop'
. (Join-Path $PSScriptRoot 'avtool.ps1')

$repoRoot = Split-Path -Parent $PSScriptRoot
$outDir   = Join-Path $repoRoot 'assets'
New-Item -ItemType Directory -Force -Path $outDir | Out-Null

# 统一素材参数
$W = 640; $H = 360; $FPS = 25; $DUR = 2

function New-Asset {
    param([string]$Name, [string[]]$FfmpegArgs, [string]$Output)
    $target = Join-Path $outDir $Output
    if ((Test-Path $target) -and (-not $Force)) {
        Write-Host "skip   : $Output (已存在，使用 -Force 覆盖)" -ForegroundColor DarkGray
        return
    }
    Write-Host "making : $Output" -ForegroundColor Cyan
    $args = $FfmpegArgs + @('-y', $target)
    $r = Invoke-AvNative $AvTool.Ffmpeg $args
    if ($r.Code -ne 0) {
        throw "生成失败: $Output`n$($r.Output)"
    }
}

# 1) 色条视频（封装 mp4）
New-Asset -Name 'video' -Output 'video_colorbar_640x360.mp4' -FfmpegArgs @(
    '-hide_banner', '-loglevel', 'error',
    '-f', 'lavfi', '-i', "testsrc=size=${W}x${H}:rate=${FPS}:duration=${DUR}",
    '-pix_fmt', 'yuv420p'
)

# 2) 正弦音频（wav）
New-Asset -Name 'audio' -Output 'audio_sine_1k_2s.wav' -FfmpegArgs @(
    '-hide_banner', '-loglevel', 'error',
    '-f', 'lavfi', '-i', 'sine=frequency=1000:duration=2'
)

# 3) 原始像素（YUV420P）
New-Asset -Name 'yuv' -Output 'yuv_colorbar_640x360.yuv' -FfmpegArgs @(
    '-hide_banner', '-loglevel', 'error',
    '-f', 'lavfi', '-i', "testsrc=size=${W}x${H}:rate=1:duration=1",
    '-pix_fmt', 'yuv420p', '-f', 'rawvideo'
)

# 4) 裸 H.264 码流
New-Asset -Name 'stream' -Output 'stream_h264_640x360.h264' -FfmpegArgs @(
    '-hide_banner', '-loglevel', 'error',
    '-f', 'lavfi', '-i', "testsrc=size=${W}x${H}:rate=${FPS}:duration=${DUR}",
    '-c:v', 'libx264', '-pix_fmt', 'yuv420p', '-g', "$FPS", '-keyint_min', "$FPS", '-sc_threshold', '0',
    '-f', 'h264'
)

Write-Host "assets 生成完成 -> $outDir" -ForegroundColor Green
