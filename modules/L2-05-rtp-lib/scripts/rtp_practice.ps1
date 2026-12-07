param([string]$Exe)
$ErrorActionPreference='Stop'
. (Join-Path $PSScriptRoot '..\..\..\tools\avtool.ps1')

$repoRoot=(Resolve-Path (Join-Path $PSScriptRoot '..\..\..')).Path
$outDir=Join-Path $repoRoot 'build\_artifacts\L2-05-rtp-lib'; New-Item -ItemType Directory -Force -Path $outDir|Out-Null

function Assert-True([bool]$cond,[string]$msg){ if(-not $cond){ throw "断言失败: $msg" } }
function Run-Tool([string[]]$ToolArgs){
    Write-Host ("  $ rtp_tool " + ($ToolArgs -join ' ')) -ForegroundColor DarkGray
    $r = Invoke-AvNative $Exe $ToolArgs
    if ($r.Output) { Write-Host "    $($r.Output -replace "`r?`n", "`n    ")" }
    return $r
}

if (-not $Exe) {
    $cand = Get-ChildItem -Path (Join-Path $repoRoot 'build') -Recurse -Filter 'rtp_tool.exe' -ErrorAction SilentlyContinue | Select-Object -First 1
    if (-not $cand) { throw "未找到 rtp_tool.exe，请先构建或显式传入路径" }
    $Exe = $cand.FullName
}
Assert-True (Test-Path $Exe) "rtp_tool 不存在: $Exe"

# ---------- 1) build：组装 RTP 包 ----------
Write-Host "== 1) build 组装 RTP 包 ==" -ForegroundColor Cyan
$bin = Join-Path $outDir 'pkt.bin'
# 注意：0x12345678 == 305419896，保证打包与解析的十进制回读一致
$r = Run-Tool @('build','96','1000','90000','0x12345678','hello-rtp',$bin)
Assert-True ($r.Code -eq 0) "build 失败 (exit=$($r.Code)): $($r.Output)"
Assert-True (Test-Path $bin) "包文件未生成: $bin"

# ---------- 2) 校验原始字节 ----------
Write-Host "== 2) 校验 12 字节固定头 + 负载字节 ==" -ForegroundColor Cyan
$bytes = [System.IO.File]::ReadAllBytes($bin)
Assert-True ($bytes.Length -eq 21) "包长应为 21 (12+9)，实际 $($bytes.Length)"
Assert-True ($bytes[0] -eq 0x80) "首字节应为 0x80 (V=2)，实际 0x$($bytes[0].ToString('X2'))"
Assert-True ($bytes[1] -eq 96)   "byte1 (PT) 应为 96，实际 $($bytes[1])"
Assert-True ($bytes[2] -eq 0x03 -and $bytes[3] -eq 0xE8) "seq 应为 0x03E8(1000)，实际 0x$($bytes[2].ToString('X2')) 0x$($bytes[3].ToString('X2'))"
Assert-True ($bytes[8] -eq 0x12 -and $bytes[9] -eq 0x34 -and $bytes[10] -eq 0x56 -and $bytes[11] -eq 0x78) "SSRC 字节应为 12 34 56 78"
$payloadAscii = -join ($bytes[12..20] | ForEach-Object { [char]$_ })
Assert-True ($payloadAscii -eq 'hello-rtp') "负载 ASCII 应为 hello-rtp，实际 $payloadAscii"

# ---------- 3) parse：解析并断言各字段 ----------
Write-Host "== 3) parse 解析并断言字段 ==" -ForegroundColor Cyan
$p = Run-Tool @('parse',$bin)
Assert-True ($p.Code -eq 0) "parse 失败 (exit=$($p.Code)): $($p.Output)"
$txt = $p.Output
Assert-True ($txt -match 'version=2\b')        "应报告 version=2"
Assert-True ($txt -match 'padding=0\b')       "应报告 padding=0"
Assert-True ($txt -match 'extension=0\b')     "应报告 extension=0"
Assert-True ($txt -match 'cc=0\b')            "应报告 cc=0"
Assert-True ($txt -match 'marker=0\b')        "应报告 marker=0"
Assert-True ($txt -match 'payload_type=96\b') "应报告 payload_type=96"
Assert-True ($txt -match 'seq=1000\b')        "应报告 seq=1000"
Assert-True ($txt -match 'timestamp=90000\b') "应报告 timestamp=90000"
Assert-True ($txt -match 'ssrc=305419896\b')  "应报告 ssrc=305419896"
Assert-True ($txt -match 'header_len=12\b')   "应报告 header_len=12"
Assert-True ($txt -match 'payload_len=9\b')   "应报告 payload_len=9"
Assert-True ($txt -match 'payload_hex: 68 65 6c 6c 6f 2d 72 74 70') "payload_hex 应为 hello-rtp 的字节"
Assert-True ($txt -match 'payload_ascii: hello-rtp') "payload_ascii 预览应为 hello-rtp"

# ---------- 4) 十六进制负载输入（可选分支）----------
Write-Host "== 4) 0xHEX 负载输入 ==" -ForegroundColor Cyan
$bin2 = Join-Path $outDir 'pkt_hex.bin'
$r2 = Run-Tool @('build','96','1','90000','305419896','0x68656c6c6f',$bin2)
Assert-True ($r2.Code -eq 0) "build（hex 负载）失败: $($r2.Output)"
$p2 = Run-Tool @('parse',$bin2)
Assert-True ($p2.Code -eq 0) "parse（hex 负载）失败: $($p2.Output)"
Assert-True ($p2.Output -match 'payload_len=5\b') "hex 负载长度应为 5"
Assert-True ($p2.Output -match 'payload_ascii: hello') "hex 负载 ASCII 预览应为 hello"

# ---------- 5) 踩坑：版本号 != 2 判为畸形 ----------
Write-Host "== 5) 踩坑：version != 2 返回退出码 2 ==" -ForegroundColor Cyan
$bad = Join-Path $outDir 'bad_version.bin'
$badBytes = New-Object byte[] 12
$badBytes[0] = 0x00   # V=0，非法版本
[System.IO.File]::WriteAllBytes($bad, $badBytes)
$pb = Run-Tool @('parse',$bad)
Assert-True ($pb.Code -eq 2) "非法版本应返回退出码 2，实际 $($pb.Code)"
Assert-True ($pb.Output -match 'version=') "错误信息应包含 version 字段"

Write-Host "rtp_practice PASS" -ForegroundColor Green
Write-Host "产物目录: $outDir"
exit 0
