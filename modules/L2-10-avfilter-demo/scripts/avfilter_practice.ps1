# avfilter_practice.ps1 —— L2-10 AVFilter 滤镜图端到端实验
#
# 链路：avfilter_demo 自造一帧 -> 经 hflip+scale+format 滤镜图 -> 断言输出尺寸/格式
# 用法：powershell -NoProfile -ExecutionPolicy Bypass -File scripts\avfilter_practice.ps1 <avfilter_demo.exe 路径>
#
# 说明：本脚本仅在配置了 FFmpeg 开发库（能编译出 avfilter_demo）的环境中运行。

param([string]$Exe)

$ErrorActionPreference = 'Stop'
. (Join-Path $PSScriptRoot '..\..\..\tools\avtool.ps1')

$repoRoot = (Resolve-Path (Join-Path $PSScriptRoot '..\..\..')).Path
$outDir   = Join-Path $repoRoot 'build\_artifacts\L2-10-avfilter-demo'
New-Item -ItemType Directory -Force -Path $outDir | Out-Null

if (-not $Exe) {
    $cand = Get-ChildItem -Path (Join-Path $repoRoot 'build') -Recurse -Filter 'avfilter_demo.exe' -ErrorAction SilentlyContinue | Select-Object -First 1
    if (-not $cand) { throw "未找到 avfilter_demo.exe，请先构建或显式传入路径" }
    $Exe = $cand.FullName
}
if (-not (Test-Path $Exe)) { throw "avfilter_demo 不存在: $Exe" }

function Assert-True([bool]$cond, [string]$msg) {
    if (-not $cond) { throw "断言失败: $msg" }
}
function Run-Tool([string[]]$ToolArgs) {
    Write-Host ("  $ avfilter_demo " + ($ToolArgs -join ' ')) -ForegroundColor DarkGray
    $r = Invoke-AvNative $Exe $ToolArgs
    if ($r.Output) { Write-Host "    $($r.Output -replace "`r?`n", "`n    ")" }
    return $r
}

# ---------- 1) 默认滤镜链：hflip,scale=320:240,format=yuv420p ----------
Write-Host "== 1) 默认滤镜链 640x360 -> scale 320x240 ==" -ForegroundColor Cyan
$res = Run-Tool @('640','360','hflip,scale=320:240,format=yuv420p')
Assert-True ($res.Code -eq 0) "滤镜渲染失败 (exit=$($res.Code))"
Assert-True ($res.Output -match 'OK') "应输出 OK"
Assert-True ($res.Output -match 'in\s*:\s*640x360')  "输入应为 640x360"
Assert-True ($res.Output -match 'out\s*:\s*320x240') "输出应被 scale 为 320x240"

# ---------- 2) 自定义滤镜链：只缩放 ----------
Write-Host "== 2) 自定义滤镜链 scale=160:120 ==" -ForegroundColor Cyan
$res2 = Run-Tool @('640','360','scale=160:120')
Assert-True ($res2.Code -eq 0) "自定义滤镜链失败 (exit=$($res2.Code))"
Assert-True ($res2.Output -match 'out\s*:\s*160x120') "输出应被 scale 为 160x120"

Write-Host "avfilter_practice PASS" -ForegroundColor Green
Write-Host "产物目录: $outDir"
exit 0
