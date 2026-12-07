# player_core_practice.ps1 —— L3-11 跨平台播放器内核端到端实验
#
# 链路：player_core selftest（队列/同步/状态机/EOS/回调管线）
#       -> player_core sync（零漂移 / 视频超前 / 音频超前 三个场景）
#       -> 断言各场景决策统计与守恒关系
# 用法：powershell -NoProfile -ExecutionPolicy Bypass -File scripts\player_core_practice.ps1 <player_core.exe 路径>

param([string]$Exe)

$ErrorActionPreference = 'Stop'
. (Join-Path $PSScriptRoot '..\..\..\tools\avtool.ps1')

$repoRoot = (Resolve-Path (Join-Path $PSScriptRoot '..\..\..')).Path
$outDir   = Join-Path $repoRoot 'build\_artifacts\L3-11-player-core'
New-Item -ItemType Directory -Force -Path $outDir | Out-Null

if (-not $Exe) {
    $cand = Get-ChildItem -Path (Join-Path $repoRoot 'build') -Recurse -Filter 'player_core.exe' -ErrorAction SilentlyContinue | Select-Object -First 1
    if (-not $cand) { throw "未找到 player_core.exe，请先构建或显式传入路径" }
    $Exe = $cand.FullName
}
if (-not (Test-Path $Exe)) { throw "player_core 不存在: $Exe" }

function Assert-True([bool]$cond, [string]$msg) {
    if (-not $cond) { throw "断言失败: $msg" }
}
function Run-Tool([string[]]$ToolArgs) {
    Write-Host ("  $ player_core " + ($ToolArgs -join ' ')) -ForegroundColor DarkGray
    $r = Invoke-AvNative $Exe $ToolArgs
    if ($r.Output) { Write-Host "    $($r.Output -replace "`r?`n", "`n    ")" }
    return $r
}
# 从 sync 输出中取整数键值
function Get-Stat([string]$text, [string]$key) {
    if ($text -match ("(?m)^" + $key + ":\s*(\d+)")) { return [int]$Matches[1] }
    throw "输出缺少整数键 $key : $text"
}

# ---------- 1) selftest：内置确定性断言 ----------
Write-Host "== 1) selftest 自检（队列/同步/状态机/EOS/回调管线）==" -ForegroundColor Cyan
$st = Run-Tool @('selftest')
Assert-True ($st.Code -eq 0) "selftest 退出码应为 0，实际 $($st.Code): $($st.Output)"
$stLines = @($st.Output -split "`r?`n" | ForEach-Object { $_.Trim() })
Assert-True ($stLines -contains 'PASS') "selftest 应包含单独一行 PASS"
Assert-True (-not ($st.Output -match 'FAIL')) "selftest 不应出现 FAIL"
foreach ($name in @('queue','sync','state','pipeline')) {
    Assert-True ($stLines -contains "${name}: PASS") "自检项 $name 应为 PASS"
}
[System.IO.File]::WriteAllText((Join-Path $outDir 'selftest_stdout.txt'), $st.Output)

# ---------- 2) sync 场景 A：零漂移 -> 全部 OnTime ----------
Write-Host "== 2) sync 场景 A：零漂移（应全部 OnTime）==" -ForegroundColor Cyan
$framesA = 100
$a = Run-Tool @('sync','--fps','25','--audio-ppm','0','--video-ppm','0','--frames',"$framesA")
Assert-True ($a.Code -eq 0) "sync A 失败 (exit=$($a.Code)): $($a.Output)"
$onA = Get-Stat $a.Output 'OnTime'
$waA = Get-Stat $a.Output 'Waited'
$adA = Get-Stat $a.Output 'Advanced'
$drA = Get-Stat $a.Output 'Dropped'
$frA = Get-Stat $a.Output 'Frames'
Write-Host "    OnTime=$onA Waited=$waA Advanced=$adA Dropped=$drA Frames=$frA"
Assert-True ($frA -eq $framesA) "Frames 应等于 $framesA"
Assert-True ($onA -eq $framesA) "零漂移应全部 OnTime（$onA vs $framesA）"
Assert-True (($waA -eq 0) -and ($adA -eq 0) -and ($drA -eq 0)) "零漂移不应有 Waited/Advanced/Dropped"

# ---------- 3) sync 场景 B：视频超前（video-ppm>0）-> 出现 Waited、无 Dropped ----------
Write-Host "== 3) sync 场景 B：视频超前（video-ppm=50000，应出现 Waited）==" -ForegroundColor Cyan
$framesB = 200
$b = Run-Tool @('sync','--fps','25','--audio-ppm','0','--video-ppm','50000','--frames',"$framesB")
Assert-True ($b.Code -eq 0) "sync B 失败 (exit=$($b.Code)): $($b.Output)"
$onB = Get-Stat $b.Output 'OnTime'
$waB = Get-Stat $b.Output 'Waited'
$adB = Get-Stat $b.Output 'Advanced'
$drB = Get-Stat $b.Output 'Dropped'
$frB = Get-Stat $b.Output 'Frames'
Write-Host "    OnTime=$onB Waited=$waB Advanced=$adB Dropped=$drB Frames=$frB"
Assert-True ($frB -eq $framesB) "Frames 应等于 $framesB"
Assert-True ($waB -gt 0) "视频超前应出现 Waited（实际 $waB）"
Assert-True ($drB -eq 0) "视频超前不应丢帧（实际 $drB）"
Assert-True (($onB + $waB + $adB + $drB) -eq $frB) "四项之和应等于 Frames"

# ---------- 4) sync 场景 C：音频超前（audio-ppm>0）-> 出现 Advanced 与 Dropped ----------
Write-Host "== 4) sync 场景 C：音频超前（audio-ppm=50000，应出现 Advanced/Dropped）==" -ForegroundColor Cyan
$framesC = 200
$c = Run-Tool @('sync','--fps','25','--audio-ppm','50000','--video-ppm','0','--frames',"$framesC")
Assert-True ($c.Code -eq 0) "sync C 失败 (exit=$($c.Code)): $($c.Output)"
$onC = Get-Stat $c.Output 'OnTime'
$waC = Get-Stat $c.Output 'Waited'
$adC = Get-Stat $c.Output 'Advanced'
$drC = Get-Stat $c.Output 'Dropped'
$frC = Get-Stat $c.Output 'Frames'
Write-Host "    OnTime=$onC Waited=$waC Advanced=$adC Dropped=$drC Frames=$frC"
Assert-True ($frC -eq $framesC) "Frames 应等于 $framesC"
Assert-True ($adC -gt 0) "音频超前应出现 Advanced（实际 $adC）"
Assert-True ($drC -gt 0) "音频超前应出现 Dropped（实际 $drC）"
Assert-True (($onC + $waC + $adC + $drC) -eq $frC) "四项之和应等于 Frames"
[System.IO.File]::WriteAllText((Join-Path $outDir 'sync_scenarios_stdout.txt'), ($a.Output + "`r`n" + $b.Output + "`r`n" + $c.Output))

Write-Host "player_core_practice PASS" -ForegroundColor Green
Write-Host "产物目录: $outDir"
exit 0
