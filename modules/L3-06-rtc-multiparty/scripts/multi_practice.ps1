# multi_practice.ps1 —— L3-06 多人实时通话系统（多端互通）自测
#
# 链路：零依赖 Node 多人服务端(multi_server.js，信令 + SFU 转发 + 弱网 simulcast 层策略)
#       + Node 内置 WebSocket 客户端模拟 4 端（browser/miniprogram/android/browser）
# 断言：多人 join/roster、SFU 转发(发布者不收回声)、弱网层选择、断线 roster 广播
# 用法：powershell -NoProfile -ExecutionPolicy Bypass -File scripts\multi_practice.ps1

param([string]$NodeExe)

$ErrorActionPreference = 'Stop'
. (Join-Path $PSScriptRoot '..\..\..\tools\avtool.ps1')

$moduleDir = (Resolve-Path (Join-Path $PSScriptRoot '..')).Path
$testScript = Join-Path $moduleDir 'tests\multi_test.js'

if (-not $NodeExe) {
    $cmd = Get-Command node -ErrorAction SilentlyContinue
    if ($cmd) { $NodeExe = $cmd.Source }
}
if (-not $NodeExe -or -not (Test-Path $NodeExe)) {
    throw '未找到 Node.js；L3-06 的多人服务端与测试需要 node 运行时'
}

Write-Host "node: $NodeExe"
$ver = Invoke-AvNative $NodeExe @('--version')
Write-Host "  版本: $($ver.Output)"

Write-Host ''
Write-Host '== 多人实时通话系统自测（Node WebSocket 客户端模拟 4 端）==' -ForegroundColor Cyan

$r = Invoke-AvNative $NodeExe @($testScript)
if ($r.Output) { Write-Host $r.Output }

if ($r.Code -ne 0) { throw "multi_test.js 退出码应为 0（实际 $($r.Code)）" }
if ($r.Output -notmatch 'multi_practice PASS') { throw "multi_test.js 输出应包含 'multi_practice PASS'" }

Write-Host ''
Write-Host 'multi_practice PASS' -ForegroundColor Green
exit 0
