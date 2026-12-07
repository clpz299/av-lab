param([string]$Exe)
$ErrorActionPreference='Stop'
. (Join-Path $PSScriptRoot '..\..\..\tools\avtool.ps1')

$repoRoot=(Resolve-Path (Join-Path $PSScriptRoot '..\..\..')).Path
$outDir=Join-Path $repoRoot 'build\_artifacts\L2-06-rtsp-client'; New-Item -ItemType Directory -Force -Path $outDir|Out-Null

function Assert-True([bool]$cond,[string]$msg){ if(-not $cond){ throw "断言失败: $msg" } }
function Run-Tool([string[]]$ToolArgs){
    Write-Host ("  $ rtsp_tool " + ($ToolArgs -join ' ')) -ForegroundColor DarkGray
    $r = Invoke-AvNative $Exe $ToolArgs
    if ($r.Output) { Write-Host "    $($r.Output -replace "`r?`n", "`n    ")" }
    return $r
}

if (-not $Exe) {
    $cand = Get-ChildItem -Path (Join-Path $repoRoot 'build') -Recurse -Filter 'rtsp_tool.exe' -ErrorAction SilentlyContinue | Select-Object -First 1
    if (-not $cand) { throw "未找到 rtsp_tool.exe，请先构建或显式传入路径" }
    $Exe = $cand.FullName
}
Assert-True (Test-Path $Exe) "rtsp_tool 不存在: $Exe"

$url = 'rtsp://127.0.0.1:8554/live.sdp'

# ---------- 1) req：构造 OPTIONS/DESCRIBE/SETUP/PLAY 请求 ----------
Write-Host "== 1) req 构造请求报文 ==" -ForegroundColor Cyan
$methods = 'OPTIONS','DESCRIBE','SETUP','PLAY'
$cseq = 1
$setupText = $null
foreach ($m in $methods) {
    $r = Run-Tool @('req',$m,$url,"$cseq")
    Assert-True ($r.Code -eq 0) "$m 构造失败 (exit=$($r.Code)): $($r.Output)"
    $txt = $r.Output
    Assert-True ($txt -match ("^" + $m + " ")) "$m 起始行应以 '$m ' 开头"
    Assert-True ($txt -match 'CSeq:')          "$m 应包含 CSeq 头"
    Assert-True ($txt -match 'RTSP/1\.0')      "$m 应包含 RTSP/1.0"
    if ($m -eq 'SETUP') {
        Assert-True ($txt -match 'Transport: RTP/AVP;unicast;client_port=8000-8001') "SETUP 应带方法相关 Transport 头"
        # PowerShell 捕获原生多行输出会插入空行，这里归一到规范 CRLF 再落盘
        $setupText = ($txt -split "\r?\n" | Where-Object { $_ -ne '' }) -join "`r`n"
    }
    $cseq++
}

# ---------- 2) 构造一段标准 RTSP 响应（200 OK + SDP）----------
Write-Host "== 2) 构造罐头 RTSP 响应 ==" -ForegroundColor Cyan
$sdp = @(
    'v=0',
    'o=- 0 0 IN IP4 127.0.0.1',
    's=av-lab RTSP session',
    'm=video 0 RTP/AVP 96',
    'a=rtpmap:96 H264/90000'
) -join "`r`n"
$sdpLen = [System.Text.Encoding]::ASCII.GetByteCount($sdp)
$resp = "RTSP/1.0 200 OK`r`n" +
        "CSeq: 2000`r`n" +
        "Content-Type: application/sdp`r`n" +
        "Content-Length: $sdpLen`r`n" +
        "`r`n" +
        $sdp
$respPath = Join-Path $outDir 'response.txt'
[System.IO.File]::WriteAllText($respPath, $resp)
Assert-True (Test-Path $respPath) "响应文件未生成: $respPath"

# ---------- 3) parse：解析响应并断言字段 ----------
Write-Host "== 3) parse 解析响应 ==" -ForegroundColor Cyan
$p = Run-Tool @('parse',$respPath)
Assert-True ($p.Code -eq 0) "parse 失败 (exit=$($p.Code)): $($p.Output)"
$txt = $p.Output
Assert-True ($txt -match 'type=response\b') "应判别为 response"
Assert-True ($txt -match 'status=200\b')    "状态码应为 200"
Assert-True ($txt -match 'cseq=2000\b')     "cseq 应为 2000"
Assert-True ($txt -match 'sdp=yes\b')       "应识别到 application/sdp"
Assert-True ($txt -match 'SDP: 5 lines')    "应统计出 5 行 SDP"

# ---------- 4) parse：解析请求报文 ----------
Write-Host "== 4) parse 解析请求 ==" -ForegroundColor Cyan
$reqPath = Join-Path $outDir 'request.txt'
[System.IO.File]::WriteAllText($reqPath, ($setupText + "`r`n`r`n"))
$pr = Run-Tool @('parse',$reqPath)
Assert-True ($pr.Code -eq 0) "parse 请求失败: $($pr.Output)"
Assert-True ($pr.Output -match 'type=request\b')  "应判别为 request"
Assert-True ($pr.Output -match 'method=SETUP\b')  "method 应为 SETUP"
Assert-True ($pr.Output -match 'status=- ')       "请求无 status"
Assert-True ($pr.Output -match 'cseq=3\b')        "cseq 应为 3"
Assert-True ($pr.Output -match 'headers=3\b')     "应有 3 个头（CSeq/User-Agent/Transport）"

# ---------- 5) 踩坑：缺少 RTSP/1.0 起始行判为畸形 ----------
Write-Host "== 5) 踩坑：非 RTSP 报文返回退出码 2 ==" -ForegroundColor Cyan
$badPath = Join-Path $outDir 'not_rtsp.txt'
[System.IO.File]::WriteAllText($badPath, "GET / HTTP/1.1`r`nHost: example.com`r`n`r`n")
$pb = Run-Tool @('parse',$badPath)
Assert-True ($pb.Code -eq 2) "非 RTSP 报文应返回退出码 2，实际 $($pb.Code)"
Assert-True ($pb.Output -match 'RTSP/1\.0') "错误信息应提示缺少 RTSP/1.0"

Write-Host "rtsp_practice PASS" -ForegroundColor Green
Write-Host "产物目录: $outDir"
exit 0
