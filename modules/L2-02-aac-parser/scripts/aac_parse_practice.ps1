# aac_parse_practice.ps1 —— L2-02 AAC 音频码流解析（ADTS 头部解构）端到端实验
#
# 链路：ffmpeg 自产 ADTS 裸流 -> aac_parser 解构 ADTS 头 -> ffprobe 交叉复核
# 用法：powershell -NoProfile -File scripts\aac_parse_practice.ps1 <aac_parser.exe 路径>

param([string]$Exe)

$ErrorActionPreference = 'Stop'
. (Join-Path $PSScriptRoot '..\..\..\tools\avtool.ps1')

$repoRoot = (Resolve-Path (Join-Path $PSScriptRoot '..\..\..')).Path
$outDir   = Join-Path $repoRoot 'build\_artifacts\L2-02-aac-parser'
New-Item -ItemType Directory -Force -Path $outDir | Out-Null

if (-not $Exe) {
    $cand = Get-ChildItem -Path (Join-Path $repoRoot 'build') -Recurse -Filter 'aac_parser.exe' -ErrorAction SilentlyContinue | Select-Object -First 1
    if (-not $cand) { throw "未找到 aac_parser.exe，请先构建或显式传入路径" }
    $Exe = $cand.FullName
}
if (-not (Test-Path $Exe)) { throw "aac_parser 不存在: $Exe" }

function Assert-True([bool]$cond, [string]$msg) {
    if (-not $cond) { throw "断言失败: $msg" }
}
function Run-Tool([string[]]$ToolArgs) {
    Write-Host ("  $ aac_parser " + ($ToolArgs -join ' ')) -ForegroundColor DarkGray
    $r = Invoke-AvNative $Exe $ToolArgs
    if ($r.Output) { Write-Host "    $($r.Output -replace "`r?`n", "`n    ")" }
    return $r
}

# ---------- 0) ffmpeg 自产 ADTS AAC 裸流 ----------
Write-Host "== 0) 生成 ADTS AAC 素材 ==" -ForegroundColor Cyan
$aac = Join-Path $outDir 'out.aac'
$r = Invoke-AvNative $AvTool.Ffmpeg @(
    '-hide_banner','-loglevel','error','-y',
    '-f','lavfi','-i','sine=frequency=440:duration=2:sample_rate=44100',
    '-c:a','aac','-b:a','64k','-ac','1','-f','adts',
    $aac)
if ($r.Code -ne 0) { throw "生成 ADTS 失败: $($r.Output)" }
Assert-True (Test-Path $aac) "ADTS 未生成"
$ab = [System.IO.File]::ReadAllBytes($aac)
Assert-True ($ab.Length -gt 0) "ADTS 为空"
$head2 = ($ab[0..1] | ForEach-Object { $_.ToString('X2') }) -join ' '
Write-Host "    首 2 字节: $head2  (大小: $($ab.Length) B)"
Assert-True ($ab[0] -eq 0xFF -and (($ab[1] -band 0xF0) -eq 0xF0)) "ADTS 应以同步字 0xFFF 起始"

# ---------- 1) aac_parser 解构 ADTS 头 ----------
Write-Host "== 1) 解析 ADTS：profile / 采样率 / 声道 / 时长 ==" -ForegroundColor Cyan
$res = Run-Tool @($aac)
Assert-True ($res.Code -eq 0) "aac_parser 解析失败 (exit=$($res.Code))"
$txt = $res.Output
Assert-True ($txt -match 'sample_rate=44100') "应解析出 sample_rate=44100"
Assert-True ($txt -match 'channels=1')       "应解析出 channels=1"
Assert-True ($txt -match 'profile=LC')       "应解析出 profile=LC"

if ($txt -match 'Frames:\s*(\d+)')          { $frames  = [int]$Matches[1]  } else { throw "未能解析帧数" }
if ($txt -match 'TotalSamples:\s*(\d+)')    { $samples = [long]$Matches[1] } else { throw "未能解析总采样数" }
Write-Host "    帧数=$frames, 总采样=$samples"
Assert-True ($frames -gt 40) "2s@44100 应有数十帧（实际 $frames）"
Assert-True ($samples -eq $frames * 1024) "总采样应 = 帧数*1024（单帧 1024 采样）"

# ---------- 2) ffprobe 交叉复核 ----------
Write-Host "== 2) ffprobe 交叉复核 ==" -ForegroundColor Cyan
$probe = Invoke-AvNative $AvTool.Ffprobe @(
    '-v','error','-select_streams','a:0',
    '-show_entries','stream=codec_name,sample_rate,channels',
    '-of','default=nw=1', $aac)
Assert-True ($probe.Code -eq 0) "ffprobe 解析失败: $($probe.Output)"
Write-Host "    $($probe.Output -replace "`r?`n", " / ")"
Assert-True ($probe.Output -match 'codec_name=aac')    "ffprobe 应报告 codec_name=aac"
Assert-True ($probe.Output -match 'sample_rate=44100') "ffprobe 应报告 sample_rate=44100"
Assert-True ($probe.Output -match 'channels=1')        "ffprobe 应报告 channels=1"

# ---------- 3) 踩坑：非 ADTS 输入应返回退出码 2 ----------
Write-Host "== 3) 踩坑：非 ADTS 输入报错退出 ==" -ForegroundColor Cyan
$bad = Join-Path $outDir 'not_adts.bin'
$bytes = New-Object System.Collections.Generic.List[byte]
1..64 | ForEach-Object { $bytes.Add([byte](0x10 + $_)) }  # 无 0xFFF 同步字
[System.IO.File]::WriteAllBytes($bad, $bytes.ToArray())
$r = Run-Tool @($bad)
Assert-True ($r.Code -eq 2) "非 ADTS 输入应返回退出码 2，实际 $($r.Code)"
Assert-True ($r.Output -match 'ADTS') "错误信息应提示 ADTS 同步字缺失"

Write-Host "aac_parse_practice PASS" -ForegroundColor Green
Write-Host "产物目录: $outDir"
exit 0
