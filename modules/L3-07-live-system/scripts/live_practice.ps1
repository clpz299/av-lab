# live_practice.ps1 —— L3-07 端到端直播系统（源站 -> CDN 边缘 -> 拉流）实验
#
# 链路：ffmpeg 自产 4s / 1 秒一片的 HLS(m3u8 + ts) 作为「已推流的直播内容」落盘到 origin 目录
#       -> node tests/live_test.js 同进程启动 origin(源站) 与 edge(CDN 边缘, port=0)
#       -> 从 edge 连续拉取 m3u8 与全部 ts 两轮：
#            第一轮全部 MISS 回源、第二轮全部 HIT、两轮内容字节一致、edge 缓存目录落盘
#       -> 断言 exit code 为 0
# 用法：powershell -NoProfile -ExecutionPolicy Bypass -File scripts\live_practice.ps1

$ErrorActionPreference = 'Stop'
. (Join-Path $PSScriptRoot '..\..\..\tools\avtool.ps1')

$moduleDir = (Resolve-Path (Join-Path $PSScriptRoot '..')).Path
$avLabDir  = (Resolve-Path (Join-Path $moduleDir '..\..')).Path
$repoRoot  = (Resolve-Path (Join-Path $avLabDir '..')).Path
$outDir    = Join-Path $repoRoot 'build\_artifacts\L3-07-live-system'
$originDir = Join-Path $outDir 'origin'
New-Item -ItemType Directory -Force -Path $originDir | Out-Null

function Assert-True([bool]$cond, [string]$msg) {
    if (-not $cond) { throw "断言失败: $msg" }
}

# ---------- 0) ffmpeg 自产 4s / 1 秒一片的 HLS 到 origin 目录 ----------
Write-Host "== 0) 生成 4s / 1 秒一片的 HLS 到 origin（当作已推流的直播内容）==" -ForegroundColor Cyan
$m3u8 = Join-Path $originDir 'index.m3u8'
Get-ChildItem -Path $originDir -Filter 'seg_*.ts' -ErrorAction SilentlyContinue | Remove-Item -Force
if (Test-Path $m3u8) { Remove-Item $m3u8 -Force }
# 关键帧对齐 1s（-g 25 = 25fps 下每 1s 一个 IDR），否则 libx264 默认 GOP 远大于 1s，
# -hls_time 1 会被关键帧约束而失效（只会切出 1 段）。
$r = Invoke-AvNative $AvTool.Ffmpeg @(
    '-hide_banner','-loglevel','error','-y',
    '-f','lavfi','-i','testsrc2=size=320x240:rate=25:duration=4',
    '-c:v','libx264','-pix_fmt','yuv420p',
    '-g','25','-keyint_min','25','-sc_threshold','0',
    '-f','hls','-hls_time','1','-hls_list_size','0',
    '-hls_segment_filename',"$originDir/seg_%03d.ts", $m3u8)
if ($r.Code -ne 0) { throw "生成 HLS 失败: $($r.Output)" }
Assert-True (Test-Path $m3u8) "m3u8 未生成"
$tsCount = (Get-ChildItem -Path $originDir -Filter '*.ts').Count
Assert-True ($tsCount -gt 0) "应至少生成 1 个 .ts 分片"
Write-Host "    origin: m3u8=1 ts=$tsCount"

# ---------- 1) node 运行端到端 CDN 测试 ----------
Write-Host "== 1) node 运行 tests/live_test.js（origin + edge，port=0）==" -ForegroundColor Cyan
$nodeCmd = Get-Command node -ErrorAction SilentlyContinue
if (-not $nodeCmd) { throw '未找到 Node.js；L3-07 的直播服务与测试需要 node 运行时' }
$node = $nodeCmd.Source
Write-Host ("node: {0}" -f $node)
Write-Host ("version: {0}" -f (& $node --version))

Push-Location $moduleDir
try {
    $r = Invoke-AvNative -Exe $node -CliArgs @('tests/live_test.js')
} finally {
    Pop-Location
}

Write-Host $r.Output

if ($r.Code -ne 0) { throw ("live_test.js 退出码应为 0（实际 {0}）" -f $r.Code) }
if ($r.Output -notmatch 'live_practice PASS') { throw '测试输出未包含 live_practice PASS' }

Write-Host ''
Write-Host "live_practice PASS" -ForegroundColor Green
Write-Host "产物目录: $outDir"
exit 0
