# sdp_practice.ps1 —— L2-08 SDP 会话描述解析端到端实验
#
# 链路：ffmpeg 以 RTP 封装输出并打印 SDP 块 -> 抽取 v= 起的 SDP 文本到 gen.sdp
#       -> sdp_parser 解析会话级字段与媒体段 -> 断言媒体段/编解码器
# 用法：powershell -NoProfile -ExecutionPolicy Bypass -File scripts\sdp_practice.ps1 <sdp_parser.exe 路径>

param([string]$Exe)

$ErrorActionPreference = 'Stop'
. (Join-Path $PSScriptRoot '..\..\..\tools\avtool.ps1')

$repoRoot = (Resolve-Path (Join-Path $PSScriptRoot '..\..\..')).Path
$outDir   = Join-Path $repoRoot 'build\_artifacts\L2-08-sdp-parser'
New-Item -ItemType Directory -Force -Path $outDir | Out-Null

if (-not $Exe) {
    $cand = Get-ChildItem -Path (Join-Path $repoRoot 'build') -Recurse -Filter 'sdp_parser.exe' -ErrorAction SilentlyContinue | Select-Object -First 1
    if (-not $cand) { throw "未找到 sdp_parser.exe，请先构建或显式传入路径" }
    $Exe = $cand.FullName
}
if (-not (Test-Path $Exe)) { throw "sdp_parser 不存在: $Exe" }

function Assert-True([bool]$cond, [string]$msg) {
    if (-not $cond) { throw "断言失败: $msg" }
}
function Run-Tool([string[]]$ToolArgs) {
    Write-Host ("  $ sdp_parser " + ($ToolArgs -join ' ')) -ForegroundColor DarkGray
    $r = Invoke-AvNative $Exe $ToolArgs
    if ($r.Output) { Write-Host "    $($r.Output -replace "`r?`n", "`n    ")" }
    return $r
}

$gen = Join-Path $outDir 'gen.sdp'

# ---------- 0) 让 ffmpeg 以 RTP 封装输出并打印 SDP ----------
Write-Host "== 0) ffmpeg 输出 RTP 并打印 SDP 块 ==" -ForegroundColor Cyan
$r = Invoke-AvNative $AvTool.Ffmpeg @(
    '-hide_banner','-loglevel','info',
    '-f','lavfi','-i','testsrc2=size=320x240:rate=25:duration=0.2',
    '-c:v','libx264','-pix_fmt','yuv420p',
    '-f','rtp','rtp://127.0.0.1:5004')

# 从合并日志里抽取从 'v=' 起、匹配 <小写字母>= 的 SDP 行（跳过空行），遇到非 SDP 行即结束
$sdpLines = New-Object System.Collections.Generic.List[string]
$inSdp = $false
foreach ($ln in ($r.Output -split "`r?`n")) {
    if (-not $inSdp) {
        if ($ln -match '^v=') { $inSdp = $true; $sdpLines.Add($ln) }
        continue
    }
    if ($ln -match '^[a-z]=') { $sdpLines.Add($ln); continue }
    if ($ln -match '^\s*$')   { continue }   # 跳过 PowerShell 合并 stderr 时夹入的空行
    break                                     # 遇到非 SDP 行，判定块结束
}

if ($sdpLines.Count -gt 0) {
    $source = 'ffmpeg-gen'
    Write-Host "    从 ffmpeg 日志抽取到 $($sdpLines.Count) 行 SDP"
} else {
    # 回退：内置 canned SDP（含 H.264 视频段与 opus 音频段）
    $source = 'canned'
    Write-Host "    未能从 ffmpeg 日志提取到 SDP，回退到内置 canned SDP" -ForegroundColor Yellow
    $canned = @'
v=0
o=- 0 0 IN IP4 127.0.0.1
s=Canned SDP
c=IN IP4 127.0.0.1
t=0 0
a=tool:av-lab
m=video 5004 RTP/AVP 96
a=rtpmap:96 H264/90000
a=fmtp:96 packetization-mode=1
m=audio 5006 RTP/AVP 97
a=rtpmap:97 opus/48000/2
'@
    $sdpLines = New-Object System.Collections.Generic.List[string]
    foreach ($ln in ($canned -split "`r?`n")) { if ($ln.Length -gt 0) { $sdpLines.Add($ln) } }
}

[System.IO.File]::WriteAllText($gen, (($sdpLines -join "`n") + "`n"), (New-Object System.Text.UTF8Encoding($false)))
Write-Host "    SDP 来源: $source -> $gen"

# ---------- 1) sdp_parser 解析 gen.sdp ----------
Write-Host "== 1) sdp_parser 解析 SDP ==" -ForegroundColor Cyan
$res = Run-Tool @($gen)
Assert-True ($res.Code -eq 0) "sdp_parser 解析失败 (exit=$($res.Code))"
$txt = $res.Output

Assert-True ($txt -match 'SDP:\s*v=') "应输出 SDP 全局行且含 v="
Assert-True ($txt -match 'media_sections=(\d+)') "应输出 media_sections="
$nSec = [int]$Matches[1]
Write-Host "    media_sections=$nSec"
Assert-True ($nSec -ge 1) "媒体段数应 >= 1（实际 $nSec）"

# ---------- 2) 断言媒体段与编解码器 ----------
Write-Host "== 2) 断言媒体段 / pts / codecs ==" -ForegroundColor Cyan
Assert-True ($txt -match '(?m)^m=(audio|video)\b') "应至少有一个 m= 媒体段行"
Assert-True ($txt -match '(?m)^m=\S+\s+port=\S+')   "媒体段行应含 port="
Assert-True ($txt -match 'proto=RTP/AVP')            "媒体段行应含 proto=RTP/AVP"
Assert-True ($txt -match 'pts=[0-9]')                "媒体段行应含 pts= 列表"
Assert-True ($txt -match 'codecs=[A-Za-z]')          "应检测到编解码器（codecs=）"
Assert-True ($txt -match 'codecs=.*H264')            "codecs 应含 H264（来自 a=rtpmap）"

# ---------- 3) 踩坑：非 SDP 输入返回退出码 2 ----------
Write-Host "== 3) 踩坑：非 SDP 报文返回退出码 2 ==" -ForegroundColor Cyan
$bad = Join-Path $outDir 'not_sdp.txt'
[System.IO.File]::WriteAllText($bad, "hello`nworld`n", (New-Object System.Text.UTF8Encoding($false)))
$rb = Run-Tool @($bad)
Assert-True ($rb.Code -eq 2) "非 SDP 输入应返回退出码 2（实际 $($rb.Code)）"
Assert-True ($rb.Output -match 'v=') "错误信息应提示缺少 v= 行"

Write-Host "sdp_practice PASS" -ForegroundColor Green
Write-Host "产物目录: $outDir"
exit 0
