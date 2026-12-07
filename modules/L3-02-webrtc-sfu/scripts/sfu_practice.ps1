# sfu_practice.ps1 —— L3-02 WebRTC 信令服务器 + SFU 架构实验
#
# 链路：同进程启动零依赖 SFU 服务(port=0) + 3 个 WebSocket 客户端
#   覆盖：join/roster、publish/subscribe、media 转发(SFU 不回环)、leave 更新 roster
# 用法：powershell -NoProfile -File scripts\sfu_practice.ps1

$ErrorActionPreference = 'Stop'

$moduleDir = (Resolve-Path (Join-Path $PSScriptRoot '..')).Path
$avLabDir  = (Resolve-Path (Join-Path $moduleDir '..\..')).Path

# 引入便携工具链（提供 $AvTool.* 与 Invoke-AvNative）
. (Join-Path $avLabDir 'tools\avtool.ps1')

$nodeCmd = Get-Command node -ErrorAction SilentlyContinue
if (-not $nodeCmd) { throw '未找到 Node.js；L3-02 的 SFU 服务与测试需要 node 运行时' }
$node = $nodeCmd.Source
Write-Host ("node: {0}" -f $node)
Write-Host ("version: {0}" -f (& $node --version))

Write-Host ''
Write-Host '== SFU 信令 + 媒体转发协议测试 ==' -ForegroundColor Cyan

Push-Location $moduleDir
try {
    $r = Invoke-AvNative -Exe $node -CliArgs @('tests/sfu_test.js')
} finally {
    Pop-Location
}

Write-Host $r.Output

if ($r.Code -ne 0) { throw ("sfu_test.js 退出码应为 0（实际 {0}）" -f $r.Code) }
if ($r.Output -notmatch 'sfu_practice PASS') { throw '测试输出未包含 sfu_practice PASS' }

Write-Host ''
Write-Host 'sfu_practice PASS'
exit 0
