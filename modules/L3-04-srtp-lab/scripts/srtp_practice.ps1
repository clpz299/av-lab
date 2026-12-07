param([string]$Exe)
$ErrorActionPreference='Stop'
. (Join-Path $PSScriptRoot '..\..\..\tools\avtool.ps1')

$repoRoot=(Resolve-Path (Join-Path $PSScriptRoot '..\..\..')).Path
$outDir=Join-Path $repoRoot 'build\_artifacts\L3-04-srtp-lab'; New-Item -ItemType Directory -Force -Path $outDir|Out-Null

function Assert-True([bool]$cond,[string]$msg){ if(-not $cond){ throw "断言失败: $msg" } }
function Run-Tool([string[]]$ToolArgs){
    Write-Host ("  $ srtp_tool " + ($ToolArgs -join ' ')) -ForegroundColor DarkGray
    $r = Invoke-AvNative $Exe $ToolArgs
    if ($r.Output) { Write-Host "    $($r.Output -replace "`r?`n", "`n    ")" }
    return $r
}

if (-not $Exe) {
    $cand = Get-ChildItem -Path (Join-Path $repoRoot 'build') -Recurse -Filter 'srtp_tool.exe' -ErrorAction SilentlyContinue | Select-Object -First 1
    if (-not $cand) { throw "未找到 srtp_tool.exe，请先构建或显式传入路径" }
    $Exe = $cand.FullName
}
Assert-True (Test-Path $Exe) "srtp_tool 不存在: $Exe"

# ---------- 1) demo：内置标准测试向量自检 ----------
Write-Host "== 1) demo 自检（AES/SHA1/HMAC/KDF/AES-CM 往返）==" -ForegroundColor Cyan
$r = Run-Tool @('demo')
Assert-True ($r.Code -eq 0) "demo 退出码应为 0，实际 $($r.Code): $($r.Output)"
Assert-True ($r.Output -match '\bOK\b') "demo 输出应包含 OK"
$lines = ($r.Output -split "`r?`n") | Where-Object { $_ -match ':' }
foreach ($ln in $lines) { Assert-True ($ln -match ': PASS') "自检行应为 ': PASS'，实际: $ln" }
Assert-True (-not ($r.Output -match 'FAIL')) "demo 不应出现 FAIL"
[System.IO.File]::WriteAllText((Join-Path $outDir 'demo_stdout.txt'), $r.Output)

# ---------- 2) aes：FIPS-197 附录 C.1 ----------
Write-Host "== 2) aes AES-128 ECB（FIPS-197 C.1）==" -ForegroundColor Cyan
$a = Run-Tool @('aes','00112233445566778899aabbccddeeff','000102030405060708090a0b0c0d0e0f')
Assert-True ($a.Code -eq 0) "aes 失败 (exit=$($a.Code)): $($a.Output)"
$ma = [regex]::Match($a.Output,'[0-9a-fA-F]{32}')
Assert-True $ma.Success "aes 输出应含 32 位 hex: $($a.Output)"
$gotAes = $ma.Value.ToLower()
Assert-True ($gotAes -eq '69c4e0d86a7b0430d8cdb78070b4c55a') "AES 密文应为 69c4e0d86a7b0430d8cdb78070b4c55a，实际 $gotAes"

# ---------- 3) hmac：RFC 2202 用例 1 ----------
Write-Host "== 3) hmac HMAC-SHA1（RFC 2202 case 1）==" -ForegroundColor Cyan
$h = Run-Tool @('hmac','0b0b0b0b0b0b0b0b0b0b0b0b0b0b0b0b0b0b0b0b','Hi There')
Assert-True ($h.Code -eq 0) "hmac 失败 (exit=$($h.Code)): $($h.Output)"
$mh = [regex]::Match($h.Output,'[0-9a-fA-F]{40}')
Assert-True $mh.Success "hmac 输出应含 40 位 hex: $($h.Output)"
$gotHmac = $mh.Value.ToLower()
Assert-True ($gotHmac -eq 'b617318655057264e28bc0b6fb378c8ef146be00') "HMAC 应为 b617318655057264e28bc0b6fb378c8ef146be00，实际 $gotHmac"

# ---------- 4) kdf：RFC 3711 附录 B.3 ----------
Write-Host "== 4) kdf 密钥导出（RFC 3711 B.3）==" -ForegroundColor Cyan
$k = Run-Tool @('kdf','E1F97A0D3E018BE0D64FA32C06DE4139','0EC675AD498AFEEBB6960B3AABE6','cipher_key')
Assert-True ($k.Code -eq 0) "kdf 失败 (exit=$($k.Code)): $($k.Output)"
$mk = [regex]::Match($k.Output,'[0-9a-fA-F]{32}')
Assert-True $mk.Success "kdf cipher_key 输出应含 32 位 hex（16 字节）: $($k.Output)"
Assert-True ($mk.Value.ToLower() -eq 'c61e7a93744f39ee10734afe3ff7a087') "kdf cipher_key 应为 c61e7a93744f39ee10734afe3ff7a087，实际 $($mk.Value.ToLower())"

Write-Host "srtp_practice PASS" -ForegroundColor Green
Write-Host "产物目录: $outDir"
exit 0
