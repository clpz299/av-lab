# denoise_practice.ps1 —— L2-18 频域语音降噪（谱减法）端到端实验
#
# 链路：denoise_demo 在合成含噪语音上做 STFT + 谱减 + overlap-add 重建
#       -> 断言退出码/OK -> 正则提取 SNR_in/SNR_out/Improvement 并断言提升 > 3dB
#       -> 再跑 fft_size=1024 断言成功
# 用法：powershell -NoProfile -ExecutionPolicy Bypass -File scripts\denoise_practice.ps1 <denoise_demo.exe 路径>

param([string]$Exe)

$ErrorActionPreference = 'Stop'
. (Join-Path $PSScriptRoot '..\..\..\tools\avtool.ps1')

$repoRoot = (Resolve-Path (Join-Path $PSScriptRoot '..\..\..')).Path
$outDir   = Join-Path $repoRoot 'build\_artifacts\L2-18-denoise-demo'
New-Item -ItemType Directory -Force -Path $outDir | Out-Null

if (-not $Exe) {
    $cand = Get-ChildItem -Path (Join-Path $repoRoot 'build') -Recurse -Filter 'denoise_demo.exe' -ErrorAction SilentlyContinue | Select-Object -First 1
    if (-not $cand) { throw "未找到 denoise_demo.exe，请先构建或显式传入路径" }
    $Exe = $cand.FullName
}
if (-not (Test-Path $Exe)) { throw "denoise_demo 不存在: $Exe" }

function Assert-True([bool]$cond, [string]$msg) {
    if (-not $cond) { throw "断言失败: $msg" }
}
function Run-Tool([string[]]$ToolArgs) {
    Write-Host ("  $ denoise_demo " + ($ToolArgs -join ' ')) -ForegroundColor DarkGray
    $r = Invoke-AvNative $Exe $ToolArgs
    if ($r.Output) { Write-Host "    $($r.Output -replace "`r?`n", "`n    ")" }
    return $r
}
function Get-Number([string]$text, [string]$key) {
    if ($text -notmatch [regex]::Escape($key) + '\s*([-+]?[0-9]*\.?[0-9]+)') {
        throw "未能从输出中提取 $key"
    }
    return [double]$Matches[1]
}

# ---------- 1) 默认参数运行 ----------
Write-Host "== 1) 默认参数运行 denoise_demo ==" -ForegroundColor Cyan
$res = Run-Tool @()
Assert-True ($res.Code -eq 0) "默认运行应退出 0（实际 $($res.Code)）"
$txt = $res.Output
Assert-True ($txt -match 'OK') "输出应含 OK"

# ---------- 2) 提取并断言 Improvement > 3 ----------
Write-Host "== 2) 断言 SNR 提升 > 3 dB ==" -ForegroundColor Cyan
$improve = Get-Number $txt 'Improvement_dB:'
$snrIn   = Get-Number $txt 'SNR_in_dB:'
$snrOut  = Get-Number $txt 'SNR_out_dB:'
Write-Host "    SNR_in=$snrIn  SNR_out=$snrOut  Improvement=$improve"
Assert-True ($improve -gt 3.0) "谱减法 SNR 提升应 > 3 dB（实际 $improve）"

# ---------- 3) 断言 SNR_out > SNR_in ----------
Write-Host "== 3) 断言 SNR_out > SNR_in ==" -ForegroundColor Cyan
Assert-True ($snrOut -gt $snrIn) "SNR_out 应大于 SNR_in（$snrOut vs $snrIn）"

# ---------- 4) fft_size=1024 再跑一组 ----------
Write-Host "== 4) fft_size=1024 运行 ==" -ForegroundColor Cyan
$res2 = Run-Tool @('1024')
Assert-True ($res2.Code -eq 0) "fft_size=1024 应退出 0（实际 $($res2.Code)）"
Assert-True ($res2.Output -match 'OK') "fft_size=1024 输出应含 OK"

Write-Host "denoise_practice PASS" -ForegroundColor Green
Write-Host "产物目录: $outDir"
exit 0
