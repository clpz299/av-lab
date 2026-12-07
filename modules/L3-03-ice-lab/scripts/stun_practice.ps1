param([string]$Exe)
$ErrorActionPreference='Stop'
. (Join-Path $PSScriptRoot '..\..\..\tools\avtool.ps1')

$repoRoot=(Resolve-Path (Join-Path $PSScriptRoot '..\..\..')).Path
$outDir=Join-Path $repoRoot 'build\_artifacts\L3-03-ice-lab'; New-Item -ItemType Directory -Force -Path $outDir|Out-Null

function Assert-True([bool]$cond,[string]$msg){ if(-not $cond){ throw "断言失败: $msg" } }
function Run-Tool([string[]]$ToolArgs){
    Write-Host ("  $ stun_tool " + ($ToolArgs -join ' ')) -ForegroundColor DarkGray
    $r = Invoke-AvNative $Exe $ToolArgs
    if ($r.Output) { Write-Host "    $($r.Output -replace "`r?`n", "`n    ")" }
    return $r
}
# PowerShell 捕获原生命令多行输出会在行间插空行，用多行正则按行首锚定取字段
function Get-Field([string]$text,[string]$key){
    $m = [regex]::Match($text, "(?m)^" + [regex]::Escape($key) + ":\s*(.+?)\s*$")
    if ($m.Success) { return $m.Groups[1].Value.Trim() }
    return $null
}

if (-not $Exe) {
    $cand = Get-ChildItem -Path (Join-Path $repoRoot 'build') -Recurse -Filter 'stun_tool.exe' -ErrorAction SilentlyContinue | Select-Object -First 1
    if (-not $cand) { throw "未找到 stun_tool.exe，请先构建或显式传入路径" }
    $Exe = $cand.FullName
}
Assert-True (Test-Path $Exe) "stun_tool 不存在: $Exe"

# ---------- 1) build：构造 Binding Request ----------
Write-Host "== 1) build 构造 Binding Request ==" -ForegroundColor Cyan
$r = Run-Tool @('build','bob','192.0.2.1','32853')
Assert-True ($r.Code -eq 0) "build 失败 (exit=$($r.Code)): $($r.Output)"
$hex = Get-Field $r.Output 'Hex'
Assert-True ([bool]$hex) "build 输出应包含 Hex 字段"
Assert-True ($hex -match '^[0-9A-Fa-f]+$') "Hex 字段应为纯十六进制串，实际 $hex"
$buildFp = Get-Field $r.Output 'Fingerprint'
Assert-True ($buildFp -match '^0x[0-9A-Fa-f]{8}$') "build 应输出 Fingerprint 字段，实际 $buildFp"
Assert-True ($r.Output -match 'MessageType: 0x0001 \(BindingRequest\)') "应报告 BindingRequest"
Assert-True ($r.Output -match 'MagicCookie: 0x2112A442') "应报告 MagicCookie = 0x2112A442"
$hexPath = Join-Path $outDir 'bind_request.hex'
[System.IO.File]::WriteAllText($hexPath, $hex)

# ---------- 2) parse：解析并断言 build/parse 往返一致 ----------
Write-Host "== 2) parse 解析并断言往返一致 ==" -ForegroundColor Cyan
$p = Run-Tool @('parse',$hex)
Assert-True ($p.Code -eq 0) "parse 失败 (exit=$($p.Code)): $($p.Output)"
Assert-True ($p.Output -match 'MessageType: 0x0001 \(BindingRequest\)') "应判别为 BindingRequest"
Assert-True ($p.Output -match 'MagicCookie: 0x2112A442') "MagicCookie 应为 0x2112A442"
Assert-True ($p.Output -match 'Attr: USERNAME len=3') "应含 USERNAME 属性（len=3）"
$xa = Get-Field $p.Output 'XORMappedAddress'
Assert-True ($xa -eq '192.0.2.1:32853') "XOR-MAPPED-ADDRESS 应解出 192.0.2.1:32853，实际 $xa"
$parseFp = Get-Field $p.Output 'Fingerprint'
Assert-True ($parseFp -eq $buildFp) "parse 回读的 Fingerprint 应与 build 一致（build=$buildFp parse=$parseFp）"

# ---------- 3) fingerprint：校验指纹一致 ----------
Write-Host "== 3) fingerprint 校验指纹一致 ==" -ForegroundColor Cyan
$f = Run-Tool @('fingerprint',$hex)
Assert-True ($f.Code -eq 0) "fingerprint 失败 (exit=$($f.Code)): $($f.Output)"
$fpVal  = Get-Field $f.Output 'Fingerprint'
$attrFp = Get-Field $f.Output 'AttrFingerprint'
Assert-True ($fpVal -eq $buildFp)  "fingerprint 计算值应与 build 一致（calc=$fpVal build=$buildFp）"
Assert-True ($attrFp -eq $buildFp) "包内 FINGERPRINT 应等于计算值（attr=$attrFp）"
Assert-True ($f.Output -match 'Match: yes') "应报告 Match: yes"

# ---------- 4) 踩坑：Magic Cookie 不符返回退出码 2 ----------
Write-Host "== 4) 踩坑：MagicCookie 不符返回退出码 2 ==" -ForegroundColor Cyan
$badHex = $hex.Substring(0,8) + 'DEADBEEF' + $hex.Substring(16)
$pb = Run-Tool @('parse',$badHex)
Assert-True ($pb.Code -eq 2) "错误 MagicCookie 应返回退出码 2，实际 $($pb.Code)"
Assert-True ($pb.Output -match 'magic cookie') "错误信息应提示 magic cookie"

Write-Host "stun_practice PASS" -ForegroundColor Green
Write-Host "产物目录: $outDir"
exit 0
