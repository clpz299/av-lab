param([string]$Exe)
$ErrorActionPreference='Stop'
. (Join-Path $PSScriptRoot '..\..\..\tools\avtool.ps1')

$repoRoot=(Resolve-Path (Join-Path $PSScriptRoot '..\..\..')).Path
$outDir=Join-Path $repoRoot 'build\_artifacts\L2-07-rtmp-lib'; New-Item -ItemType Directory -Force -Path $outDir|Out-Null

function Assert-True([bool]$cond,[string]$msg){ if(-not $cond){ throw "断言失败: $msg" } }
function Run-Tool([string[]]$ToolArgs){
    Write-Host ("  $ rtmp_tool " + ($ToolArgs -join ' ')) -ForegroundColor DarkGray
    $r = Invoke-AvNative $Exe $ToolArgs
    if ($r.Output) { Write-Host "    $($r.Output -replace "`r?`n", "`n    ")" }
    return $r
}

if (-not $Exe) {
    $cand = Get-ChildItem -Path (Join-Path $repoRoot 'build') -Recurse -Filter 'rtmp_tool.exe' -ErrorAction SilentlyContinue | Select-Object -First 1
    if (-not $cand) { throw "未找到 rtmp_tool.exe，请先构建或显式传入路径" }
    $Exe = $cand.FullName
}
Assert-True (Test-Path $Exe) "rtmp_tool 不存在: $Exe"

# ---------- 1) c0c1：生成 C0 + C1，校验长度与首字节 ----------
Write-Host "== 1) c0c1 生成客户端握手 C0+C1 ==" -ForegroundColor Cyan
$c0c1 = Join-Path $outDir 'c0c1.bin'
$r = Run-Tool @('c0c1',$c0c1)
Assert-True ($r.Code -eq 0) "c0c1 失败 (exit=$($r.Code)): $($r.Output)"
Assert-True (Test-Path $c0c1) "握手文件未生成: $c0c1"
$bytes = [System.IO.File]::ReadAllBytes($c0c1)
Assert-True ($bytes.Length -eq 1537) "C0+C1 应为 1537 字节，实际 $($bytes.Length)"
Assert-True ($bytes[0] -eq 0x03) "C0 首字节应为 0x03，实际 0x$($bytes[0].ToString('X2'))"

# ---------- 2) check：合成 S0S1S2 并校验 ----------
Write-Host "== 2) check 校验合成 S0S1S2 ==" -ForegroundColor Cyan
$s0s1s2 = Join-Path $outDir 's0s1s2.bin'
$synth = New-Object byte[] 3073
$synth[0] = 0x03   # S0
[System.IO.File]::WriteAllBytes($s0s1s2, $synth)
$c = Run-Tool @('check',$s0s1s2)
Assert-True ($c.Code -eq 0) "check 失败 (exit=$($c.Code)): $($c.Output)"
Assert-True ($c.Output -match 'ok=1') "check 应报告 ok=1"
Assert-True ($c.Output -match 's1_len=1536') "check 应报告 s1_len=1536"
Assert-True ($c.Output -match 's2_len=1536') "check 应报告 s2_len=1536"

# ---------- 3) amf-connect -> amf-dump：编码并回读 ----------
Write-Host "== 3) amf-connect 编码 connect 命令并 amf-dump 回读 ==" -ForegroundColor Cyan
$amfBin = Join-Path $outDir 'connect.amf'
$e = Run-Tool @('amf-connect','live','rtmp://127.0.0.1/live',$amfBin)
Assert-True ($e.Code -eq 0) "amf-connect 失败 (exit=$($e.Code)): $($e.Output)"
Assert-True (Test-Path $amfBin) "AMF 文件未生成: $amfBin"
$d = Run-Tool @('amf-dump',$amfBin)
Assert-True ($d.Code -eq 0) "amf-dump 失败 (exit=$($d.Code)): $($d.Output)"
$txt = $d.Output
Assert-True ($txt -match 'connect') "amf-dump 应含 'connect'"
Assert-True ($txt -match 'app')     "amf-dump 应含 'app'"
Assert-True ($txt -match 'live')    "amf-dump 应含 'live'"

# ---------- 4) 踩坑：S0 版本非法 -> 退出码 2 ----------
Write-Host "== 4) 踩坑：S0 版本 != 3 返回退出码 2 ==" -ForegroundColor Cyan
$bad = Join-Path $outDir 'bad_s0.bin'
$badBytes = New-Object byte[] 3073
$badBytes[0] = 0x00   # S0 版本非法
[System.IO.File]::WriteAllBytes($bad, $badBytes)
$cb = Run-Tool @('check',$bad)
Assert-True ($cb.Code -eq 2) "非法 S0 应返回退出码 2，实际 $($cb.Code)"

Write-Host "rtmp_practice PASS" -ForegroundColor Green
Write-Host "产物目录: $outDir"
exit 0
