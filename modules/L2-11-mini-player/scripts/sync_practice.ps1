# sync_practice.ps1 —— L2-11 音视频同步播放器（音频为主时钟）端到端实验
#
# 链路：ffmpeg 自产真实音视频片(320x240@25 + 440Hz sine, 2s) -> ffprobe 列时间戳
#       -> 合成 packet_list.txt(按 pts 交织) -> sync_player compute 分类
#       -> 断言 packets/video/audio/on_time 与 audio_master=1
# 用法：powershell -NoProfile -ExecutionPolicy Bypass -File scripts\sync_practice.ps1 <sync_player.exe 路径>

param([string]$Exe)

$ErrorActionPreference = 'Stop'
. (Join-Path $PSScriptRoot '..\..\..\tools\avtool.ps1')

$repoRoot = (Resolve-Path (Join-Path $PSScriptRoot '..\..\..')).Path
$outDir   = Join-Path $repoRoot 'build\_artifacts\L2-11-mini-player'
New-Item -ItemType Directory -Force -Path $outDir | Out-Null

if (-not $Exe) {
    $cand = Get-ChildItem -Path (Join-Path $repoRoot 'build') -Recurse -Filter 'sync_player.exe' -ErrorAction SilentlyContinue | Select-Object -First 1
    if (-not $cand) { throw "未找到 sync_player.exe，请先构建或显式传入路径" }
    $Exe = $cand.FullName
}
if (-not (Test-Path $Exe)) { throw "sync_player 不存在: $Exe" }

function Assert-True([bool]$cond, [string]$msg) {
    if (-not $cond) { throw "断言失败: $msg" }
}
function Run-Tool([string[]]$ToolArgs) {
    Write-Host ("  $ sync_player " + ($ToolArgs -join ' ')) -ForegroundColor DarkGray
    $r = Invoke-AvNative $Exe $ToolArgs
    if ($r.Output) { Write-Host "    $($r.Output -replace "`r?`n", "`n    ")" }
    return $r
}
# 把 ffprobe 的逐行 pts_time（秒，纯数字）转成毫秒整数数组
function Parse-PtsMs([string]$text) {
    $list = New-Object System.Collections.ArrayList
    foreach ($line in ($text -split "`r?`n")) {
        $t = $line.Trim()
        if ($t -eq '' -or $t -eq 'N/A') { continue }
        $d = 0.0
        if ([double]::TryParse($t, [ref]$d)) {
            [void]$list.Add([int][Math]::Round($d * 1000.0))
        }
    }
    return ,$list
}

# ---------- 0) ffmpeg 生成真实音视频片 ----------
Write-Host "== 0) 生成真实音视频素材（320x240@25 + 440Hz sine，2s）==" -ForegroundColor Cyan
$mp4 = Join-Path $outDir 'src.mp4'
$r = Invoke-AvNative $AvTool.Ffmpeg @(
    '-hide_banner','-loglevel','error','-y',
    '-f','lavfi','-i','testsrc2=size=320x240:rate=25:duration=2',
    '-f','lavfi','-i','sine=frequency=440:duration=2',
    '-c:v','libx264','-pix_fmt','yuv420p',
    '-c:a','aac','-shortest',
    $mp4)
if ($r.Code -ne 0) { throw "生成 MP4 失败: $($r.Output)" }
Assert-True (Test-Path $mp4) "MP4 未生成"
Write-Host ("    MP4 大小: " + (Get-Item $mp4).Length + " B")

# ---------- 1) ffprobe 列出视频帧 / 音频包时间戳 ----------
Write-Host "== 1) ffprobe 列出视频帧/音频包 pts_time ==" -ForegroundColor Cyan
$vOut = Invoke-AvNative $AvTool.Ffprobe @(
    '-v','error','-select_streams','v','-show_entries','frame=pts_time','-of','csv=p=0', $mp4)
Assert-True ($vOut.Code -eq 0) "ffprobe 视频失败: $($vOut.Output)"
$aOut = Invoke-AvNative $AvTool.Ffprobe @(
    '-v','error','-select_streams','a','-show_entries','packet=pts_time','-of','csv=p=0', $mp4)
Assert-True ($aOut.Code -eq 0) "ffprobe 音频失败: $($aOut.Output)"

$vPts = Parse-PtsMs $vOut.Output
$aPts = Parse-PtsMs $aOut.Output
Write-Host ("    视频帧数: " + $vPts.Count + " / 音频包数: " + $aPts.Count)
Assert-True ($vPts.Count -gt 0) "视频应至少 1 帧"
Assert-True ($aPts.Count -gt 0) "音频应至少 1 包"

# ---------- 2) 合成 packet_list.txt（按 pts 交织）----------
Write-Host "== 2) 合成 packet_list.txt（按 pts 交织，video=40ms / audio=23ms）==" -ForegroundColor Cyan
$packets = New-Object System.Collections.ArrayList
foreach ($p in $vPts) { [void]$packets.Add([pscustomobject]@{ kind='video'; pts=$p; dur=40 }) }
foreach ($p in $aPts) { [void]$packets.Add([pscustomobject]@{ kind='audio'; pts=$p; dur=23 }) }
$sorted = $packets | Sort-Object -Property pts
$pktFile = Join-Path $outDir 'packet_list.txt'
$sb = New-Object System.Text.StringBuilder
foreach ($pk in $sorted) { [void]$sb.AppendLine("$($pk.kind) $($pk.pts) $($pk.dur)") }
[System.IO.File]::WriteAllText($pktFile, $sb.ToString(), (New-Object System.Text.UTF8Encoding($false)))
Write-Host ("    包总数: " + $sorted.Count + " -> $pktFile")

# ---------- 3) sync_player compute ----------
Write-Host "== 3) sync_player compute 同步分类 ==" -ForegroundColor Cyan
$res = Run-Tool @('compute', $pktFile)
Assert-True ($res.Code -eq 0) "sync_player 失败 (exit=$($res.Code)): $($res.Output)"
$txt = $res.Output

Assert-True ($txt -match 'SYNC: packets=(\d+) audio=(\d+) video=(\d+) on_time=(\d+) early=(\d+) dropped=(\d+) threshold_ms=(\d+)') "第一行统计格式不符: $txt"
$nPackets = [int]$Matches[1]; $nAudio = [int]$Matches[2]; $nVideo = [int]$Matches[3]
$nOn = [int]$Matches[4]; $nEarly = [int]$Matches[5]; $nDrop = [int]$Matches[6]; $nThr = [int]$Matches[7]
Write-Host "    packets=$nPackets audio=$nAudio video=$nVideo on_time=$nOn early=$nEarly dropped=$nDrop threshold_ms=$nThr"

Assert-True ($nPackets -gt 0) "packets 应 > 0"
Assert-True ($nVideo -ge 40) "video 应 >= 40（2s@25fps≈50 帧），实际 $nVideo"
Assert-True ($nAudio -gt 0) "audio 应 > 0"
Assert-True ($nOn -gt 0) "on_time 应 > 0"
Assert-True (($nOn + $nEarly + $nDrop) -eq $nVideo) "on_time+early+dropped 应等于 video"
Assert-True ($nThr -eq 40) "默认 threshold_ms 应为 40"

$m2 = [regex]::Match($txt, 'SYNC: audio_master=1 first_pts_ms=(-?\d+) last_pts_ms=(-?\d+)')
Assert-True $m2.Success "第二行应含 audio_master=1"
Write-Host ("    audio_master=1 first_pts_ms=" + $m2.Groups[1].Value + " last_pts_ms=" + $m2.Groups[2].Value)

Write-Host "sync_practice PASS" -ForegroundColor Green
Write-Host "产物目录: $outDir"
exit 0
