# aec_practice.ps1 —— L2-16 NLMS 回声消除（AEC）端到端实验
#
# 链路：aec_demo 合成确定性「远端 + 回声 + 近端噪声」数据 -> NLMS 迭代估计房间响应
#       -> 用 ERLE 定量评估消回声效果 -> 断言收敛与数值门槛
# 用法：powershell -NoProfile -ExecutionPolicy Bypass -File scripts\aec_practice.ps1 <aec_demo.exe 路径>

param([string]$Exe)

$ErrorActionPreference = 'Stop'
. (Join-Path $PSScriptRoot '..\..\..\tools\avtool.ps1')

$repoRoot = (Resolve-Path (Join-Path $PSScriptRoot '..\..\..')).Path
$outDir   = Join-Path $repoRoot 'build\_artifacts\L2-16-aec-demo'
New-Item -ItemType Directory -Force -Path $outDir | Out-Null

if (-not $Exe) {
    $cand = Get-ChildItem -Path (Join-Path $repoRoot 'build') -Recurse -Filter 'aec_demo.exe' -ErrorAction SilentlyContinue | Select-Object -First 1
    if (-not $cand) { throw "未找到 aec_demo.exe，请先构建或显式传入路径" }
    $Exe = $cand.FullName
}
if (-not (Test-Path $Exe)) { throw "aec_demo 不存在: $Exe" }

function Assert-True([bool]$cond, [string]$msg) {
    if (-not $cond) { throw "断言失败: $msg" }
}
function Run-Tool([string[]]$ToolArgs) {
    Write-Host ("  $ aec_demo " + ($ToolArgs -join ' ')) -ForegroundColor DarkGray
    $r = Invoke-AvNative $Exe $ToolArgs
    if ($r.Output) { Write-Host "    $($r.Output -replace "`r?`n", "`n    ")" }
    return $r
}
# 多行输出常被插空行，统一用正则提取数字
function Get-Erle([string]$txt) {
    if ($txt -match 'ERLE_dB:\s*(-?\d+(?:\.\d+)?)') { return [double]$Matches[1] }
    throw "未能从输出解析 ERLE_dB"
}

# ---------- 1) 默认参数运行并断言收敛 ----------
Write-Host "== 1) 默认参数（filter_len=64, mu=0.5）：断言退出码 / OK / Converged ==" -ForegroundColor Cyan
$r = Run-Tool @()
Assert-True ($r.Code -eq 0) "默认运行退出码应为 0（实际 $($r.Code)）"
Assert-True ($r.Output -match '(?m)^OK\s*$') "输出应包含 OK"
Assert-True ($r.Output -match 'Converged:\s*yes') "默认参数应收敛（Converged: yes）"

# ---------- 2) 提取 ERLE 并断言 > 15 dB ----------
Write-Host "== 2) 提取 ERLE_dB 并断言 > 15 dB ==" -ForegroundColor Cyan
$e1 = Get-Erle $r.Output
Write-Host "    ERLE_dB = $e1"
Assert-True ($e1 -gt 15) "默认 ERLE 应 > 15 dB（实际 $e1）"

# ---------- 3) 第二组 filter_len=128 mu=0.8，断言退出码 0 且 ERLE 为正 ----------
Write-Host "== 3) filter_len=128 mu=0.8：断言退出码 0 且 ERLE 为正 ==" -ForegroundColor Cyan
$r2 = Run-Tool @('128', '0.8')
Assert-True ($r2.Code -eq 0) "第二组退出码应为 0（实际 $($r2.Code)）"
$e2 = Get-Erle $r2.Output
Write-Host "    ERLE_dB = $e2"
Assert-True ($e2 -gt 0) "第二组 ERLE 应为正（实际 $e2）"

Write-Host "aec_practice PASS" -ForegroundColor Green
Write-Host "产物目录: $outDir"
exit 0
