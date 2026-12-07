# record_practice.ps1 —— L3-05 WebRTC 音视频录制与转码 端到端实验
#
# 链路：node 合成 WebM(录制产物) -> transcode 为 mp4(+faststart) -> ffprobe verify
# 用法：powershell -NoProfile -File scripts\record_practice.ps1

$ErrorActionPreference = 'Stop'
. (Join-Path $PSScriptRoot '..\..\..\tools\avtool.ps1')

$repoRoot = (Resolve-Path (Join-Path $PSScriptRoot '..\..\..')).Path
$outDir   = Join-Path $repoRoot 'build\_artifacts\L3-05-webrtc-record'
New-Item -ItemType Directory -Force -Path $outDir | Out-Null

$tool = Join-Path $PSScriptRoot '..\server\record_tool.js'

function Assert-True([bool]$cond, [string]$msg) {
    if (-not $cond) { throw "断言失败: $msg" }
}

$node = Get-Command node -ErrorAction SilentlyContinue
Assert-True ($null -ne $node) "未找到 Node.js；L3-05 的录制/转码工具需要 node 运行时"
Write-Host "node: $($node.Source)"
Write-Host "  版本: $((& $node.Source --version))"

# 把工具链里的 ffmpeg 通过环境变量交给 node（record_tool.js 读 AV_FFMPEG）
$env:AV_FFMPEG = $AvTool.Ffmpeg
Write-Host "ffmpeg: $env:AV_FFMPEG"

function Invoke-RecordTool([string[]]$a) {
    return Invoke-AvNative $node.Source (@($tool) + $a)
}

# ---------- 1) 合成 WebM 录制产物 ----------
Write-Host ''
Write-Host '== 1) make-webm：合成 WebM 录制产物（VP9 + Opus）==' -ForegroundColor Cyan
$webm = Join-Path $outDir 'record.webm'
$r1 = Invoke-RecordTool @('make-webm', $webm, '2')
Write-Host "  $($r1.Output)"
Assert-True ($r1.Code -eq 0) "make-webm 退出码应为 0（实际 $($r1.Code)）"
Assert-True (Test-Path $webm) "webm 未生成：$webm"

# ---------- 2) 转码/转封装为 mp4（+faststart）----------
Write-Host ''
Write-Host '== 2) transcode：webm -> mp4（-movflags +faststart）==' -ForegroundColor Cyan
$mp4 = Join-Path $outDir 'record.mp4'
$r2 = Invoke-RecordTool @('transcode', $webm, $mp4)
Write-Host "  $($r2.Output)"
Assert-True ($r2.Code -eq 0) "transcode 退出码应为 0（实际 $($r2.Code)）"
Assert-True (Test-Path $mp4) "mp4 未生成：$mp4"

# ---------- 3) verify：ffprobe 校验 ----------
Write-Host ''
Write-Host '== 3) verify：ffprobe 校验 mp4 流与时长 ==' -ForegroundColor Cyan
$r3 = Invoke-RecordTool @('verify', $mp4)
Write-Host "  $($r3.Output)"
Assert-True ($r3.Code -eq 0) "verify 退出码应为 0（实际 $($r3.Code)）"
Assert-True ($r3.Output -match 'Video:') "verify 输出应含 Video:"
Assert-True ($r3.Output -match 'Audio:') "verify 输出应含 Audio:"
$m = [regex]::Match($r3.Output, 'Duration:\s*([0-9]+(?:\.[0-9]+)?)')
Assert-True $m.Success "verify 输出应含可解析的 Duration:"
$dur = [double]$m.Groups[1].Value
Write-Host "    Duration 解析 = $dur s"
Assert-True ($dur -gt 1) "Duration 应大于 1s（实际 $dur）"

Write-Host ''
Write-Host 'webrtc_record_practice PASS' -ForegroundColor Green
Write-Host "产物目录: $outDir"
exit 0
