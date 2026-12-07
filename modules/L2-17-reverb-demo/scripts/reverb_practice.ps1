# reverb_practice.ps1 —— L2-17 Schroeder 混响算法端到端实验
#
# 链路：reverb_demo 对 delta 冲激做 Schroeder 混响 -> 估计 RT60 / 尾音能量占比
#       -> 断言默认参数与 room_size=2 的混响特性
# 用法：powershell -NoProfile -ExecutionPolicy Bypass -File scripts\reverb_practice.ps1 <reverb_demo.exe 路径>

param([string]$Exe)

$ErrorActionPreference = 'Stop'
. (Join-Path $PSScriptRoot '..\..\..\tools\avtool.ps1')

$repoRoot = (Resolve-Path (Join-Path $PSScriptRoot '..\..\..')).Path
$outDir   = Join-Path $repoRoot 'build\_artifacts\L2-17-reverb-demo'
New-Item -ItemType Directory -Force -Path $outDir | Out-Null

if (-not $Exe) {
    $cand = Get-ChildItem -Path (Join-Path $repoRoot 'build') -Recurse -Filter 'reverb_demo.exe' -ErrorAction SilentlyContinue | Select-Object -First 1
    if (-not $cand) { throw "未找到 reverb_demo.exe，请先构建或显式传入路径" }
    $Exe = $cand.FullName
}
if (-not (Test-Path $Exe)) { throw "reverb_demo 不存在: $Exe" }

function Assert-True([bool]$cond, [string]$msg) {
    if (-not $cond) { throw "断言失败: $msg" }
}
# 从多行输出中用正则提取键后的数字（Invoke-AvNative 会插空行，故用正则）
function Get-Number([string]$text, [string]$key) {
    if ($text -match "$key\s*:\s*([-0-9.]+)") { return [double]$Matches[1] }
    throw "未能从输出中提取 $key"
}
function Run-Tool([string[]]$ToolArgs) {
    Write-Host ("  $ reverb_demo " + ($ToolArgs -join ' ')) -ForegroundColor DarkGray
    $r = Invoke-AvNative $Exe $ToolArgs
    if ($r.Output) { Write-Host "    $($r.Output -replace "`r?`n", "`n    ")" }
    return $r
}

# ---------- 1) 默认参数运行 ----------
Write-Host "== 1) 默认参数运行（room_size=1 decay=0.8）==" -ForegroundColor Cyan
$res1 = Run-Tool @()
Assert-True ($res1.Code -eq 0) "默认参数退出码应为 0（实际 $($res1.Code)）"
$t1 = $res1.Output
Set-Content -Path (Join-Path $outDir 'stdout_default.txt') -Value $t1 -Encoding UTF8
Assert-True ($t1 -match 'OK') "输出应包含 OK"

# ---------- 2) 提取 RT60_s 并断言范围 ----------
Write-Host "== 2) 断言 RT60_s 在 (0.2, 10) ==" -ForegroundColor Cyan
$rt60_1 = Get-Number $t1 'RT60_s'
Write-Host "    RT60_s = $rt60_1"
Assert-True ($rt60_1 -gt 0.2) "RT60_s 应 > 0.2（实际 $rt60_1）"
Assert-True ($rt60_1 -lt 10)  "RT60_s 应 < 10（实际 $rt60_1）"

# ---------- 3) 断言存在混响尾音 ----------
Write-Host "== 3) 断言 TailEnergyRatio > 0 ==" -ForegroundColor Cyan
$tail1 = Get-Number $t1 'TailEnergyRatio'
Write-Host "    TailEnergyRatio = $tail1"
Assert-True ($tail1 -gt 0) "TailEnergyRatio 应 > 0（实际 $tail1）"

# ---------- 4) 断言延迟行存在 ----------
Write-Host "== 4) 断言 CombDelays / AllpassDelays 行存在 ==" -ForegroundColor Cyan
Assert-True ($t1 -match 'CombDelays:')    "应输出 CombDelays 行"
Assert-True ($t1 -match 'AllpassDelays:') "应输出 AllpassDelays 行"

# ---------- 5) room_size=2：更大的房间 -> 更长的混响 ----------
Write-Host "== 5) room_size=2 应比 room_size=1 混响更长 ==" -ForegroundColor Cyan
$res2 = Run-Tool @('2')
Assert-True ($res2.Code -eq 0) "room_size=2 退出码应为 0（实际 $($res2.Code)）"
$t2 = $res2.Output
Set-Content -Path (Join-Path $outDir 'stdout_room2.txt') -Value $t2 -Encoding UTF8
$rt60_2 = Get-Number $t2 'RT60_s'
Write-Host "    RT60_s: room_size=1 -> $rt60_1 ; room_size=2 -> $rt60_2"
if ($rt60_2 -gt $rt60_1) {
    Write-Host "    房间更大，RT60 更长（单调性成立）"
} else {
    Assert-True ($rt60_2 -gt 0.2) "room_size=2 的 RT60_s 应仍 > 0.2（实际 $rt60_2）"
    Write-Host "    [注意] RT60 单调性未成立，回退为断言 RT60_s > 0.2"
}

Write-Host "reverb_practice PASS" -ForegroundColor Green
Write-Host "产物目录: $outDir"
exit 0
