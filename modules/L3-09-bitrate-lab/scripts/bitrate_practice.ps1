# bitrate_practice.ps1 —— L3-09 码率控制（CBR/VBR/ABR/发送方预估）端到端实验
#
# 链路：内置确定性网络轨迹 -> bitrate_tool estimate 逐窗口估计 + AIMD 决策
#       -> 断言过载/稳定/欠载轨迹的决策 -> 令牌桶整形平均码率断言 -> selfcheck 内置自检
# 用法：powershell -NoProfile -ExecutionPolicy Bypass -File scripts\bitrate_practice.ps1 <bitrate_tool.exe 路径>

param([string]$Exe)

$ErrorActionPreference = 'Stop'
. (Join-Path $PSScriptRoot '..\..\..\tools\avtool.ps1')

$repoRoot = (Resolve-Path (Join-Path $PSScriptRoot '..\..\..')).Path
$outDir   = Join-Path $repoRoot 'build\_artifacts\L3-09-bitrate-lab'
New-Item -ItemType Directory -Force -Path $outDir | Out-Null

if (-not $Exe) {
    $cand = Get-ChildItem -Path (Join-Path $repoRoot 'build') -Recurse -Filter 'bitrate_tool.exe' -ErrorAction SilentlyContinue | Select-Object -First 1
    if (-not $cand) { throw "未找到 bitrate_tool.exe，请先构建或显式传入路径" }
    $Exe = $cand.FullName
}
if (-not (Test-Path $Exe)) { throw "bitrate_tool 不存在: $Exe" }

function Assert-True([bool]$cond, [string]$msg) {
    if (-not $cond) { throw "断言失败: $msg" }
}
function Run-Tool([string[]]$ToolArgs) {
    Write-Host ("  $ bitrate_tool " + ($ToolArgs -join ' ')) -ForegroundColor DarkGray
    $r = Invoke-AvNative $Exe $ToolArgs
    if ($r.Output) { Write-Host "    $($r.Output -replace "`r?`n", "`n    ")" }
    return $r
}

# 令牌桶实验参数与期望
$tokRate = 500
$tokBurst = 100
$tokDuration = 2000

# ---------- 1) overload 轨迹：应最终 decrease，且估计码率低于初值 300 ----------
Write-Host "== 1) estimate overload（延迟梯度上升，应判过载）==" -ForegroundColor Cyan
$ov = Run-Tool @('estimate','--trace','overload')
Assert-True ($ov.Code -eq 0) "estimate overload 失败 (exit=$($ov.Code)): $($ov.Output)"
$ovTxt = $ov.Output
Assert-True ($ovTxt -match 'Window:\d+\s+EstKbps:\d+\s+Decision:\S+') "overload 应含逐窗口行"
Assert-True ($ovTxt -match 'Decision:decrease') "overload 应判 decrease"
Assert-True ($ovTxt -match 'FinalKbps:(\d+)')   "overload 应含 FinalKbps"
$ovFinal = [int]$Matches[1]
Write-Host "    overload FinalKbps=$ovFinal"
Assert-True ($ovFinal -lt 300) "overload 最终估计码率应低于初值 300（实际 $ovFinal）"
[System.IO.File]::WriteAllText((Join-Path $outDir 'overload_stdout.txt'), $ovTxt)

# ---------- 2) stable 轨迹：应保持 hold ----------
Write-Host "== 2) estimate stable（延迟梯度≈0，应判 hold）==" -ForegroundColor Cyan
$st = Run-Tool @('estimate','--trace','stable')
Assert-True ($st.Code -eq 0) "estimate stable 失败 (exit=$($st.Code)): $($st.Output)"
$stTxt = $st.Output
Assert-True ($stTxt -match 'Decision:hold')     "stable 应判 hold"
Assert-True (-not ($stTxt -match 'Decision:decrease')) "stable 不应判 decrease"
Assert-True (-not ($stTxt -match 'Decision:increase')) "stable 不应判 increase"
Assert-True ($stTxt -match 'FinalKbps:(\d+)')   "stable 应含 FinalKbps"
$stFinal = [int]$Matches[1]
Write-Host "    stable FinalKbps=$stFinal"
Assert-True ($stFinal -eq 300) "stable 保持初值 300（实际 $stFinal）"
[System.IO.File]::WriteAllText((Join-Path $outDir 'stable_stdout.txt'), $stTxt)

# ---------- 3) underuse 轨迹：应最终 increase，且估计码率高于初值 300 ----------
Write-Host "== 3) estimate underuse（延迟梯度下降，应判欠载）==" -ForegroundColor Cyan
$un = Run-Tool @('estimate','--trace','underuse')
Assert-True ($un.Code -eq 0) "estimate underuse 失败 (exit=$($un.Code)): $($un.Output)"
$unTxt = $un.Output
Assert-True ($unTxt -match 'Decision:increase') "underuse 应判 increase"
Assert-True ($unTxt -match 'FinalKbps:(\d+)')    "underuse 应含 FinalKbps"
$unFinal = [int]$Matches[1]
Write-Host "    underuse FinalKbps=$unFinal"
Assert-True ($unFinal -gt 300) "underuse 最终估计码率应高于初值 300（实际 $unFinal）"
[System.IO.File]::WriteAllText((Join-Path $outDir 'underuse_stdout.txt'), $unTxt)

# ---------- 4) token 令牌桶：平均码率应在目标 ±10% 内 ----------
Write-Host "== 4) token 令牌桶整形（目标 $tokRate kbps）==" -ForegroundColor Cyan
$tk = Run-Tool @('token','--rate',"$tokRate",'--burst',"$tokBurst",'--duration',"$tokDuration")
Assert-True ($tk.Code -eq 0) "token 失败 (exit=$($tk.Code)): $($tk.Output)"
$tkTxt = $tk.Output
Assert-True ($tkTxt -match 'SentKB:([0-9.]+)')  "token 应含 SentKB"
Assert-True ($tkTxt -match 'AvgKbps:([0-9.]+)') "token 应含 AvgKbps"
$avg = [double]$Matches[1]
Write-Host "    AvgKbps=$avg （目标 $tokRate，允许 ±10%）"
Assert-True ([Math]::Abs($avg - $tokRate) -le 0.10 * $tokRate) "令牌桶平均码率应在目标 ±10% 内（$avg vs $tokRate）"
[System.IO.File]::WriteAllText((Join-Path $outDir 'token_stdout.txt'), $tkTxt)

# ---------- 5) selfcheck：内置断言全过 ----------
Write-Host "== 5) selfcheck 内置断言 ==" -ForegroundColor Cyan
$sc = Run-Tool @('selfcheck')
Assert-True ($sc.Code -eq 0) "selfcheck 退出码应为 0，实际 $($sc.Code): $($sc.Output)"
$scTxt = $sc.Output
Assert-True ($scTxt -match '\bPASS\b') "selfcheck 应打印 PASS"
Assert-True (-not ($scTxt -match '\bFAIL\b')) "selfcheck 不应出现 FAIL"
[System.IO.File]::WriteAllText((Join-Path $outDir 'selfcheck_stdout.txt'), $scTxt)

Write-Host "bitrate_practice PASS" -ForegroundColor Green
Write-Host "产物目录: $outDir"
exit 0
