# qoe_practice.ps1 —— L3-12 音视频质量监控与 QoE 体系实验
#
# 链路：同进程启动零依赖 QoE 监控服务(port=0)，用 Node 内置 http 客户端
#   上报 normal(正常) 与 weak(弱网丢包/卡顿) 两段样本序列，
#   再 GET /metrics 断言码率/丢包率/卡顿次数/MOS，并 GET / 校验看板 HTML。
# 用法：powershell -NoProfile -ExecutionPolicy Bypass -File scripts\qoe_practice.ps1

$ErrorActionPreference = 'Stop'

$moduleDir = (Resolve-Path (Join-Path $PSScriptRoot '..')).Path

# 引入便携工具链（提供 $AvTool.* 与 Invoke-AvNative）
. (Join-Path $PSScriptRoot '..\..\..\tools\avtool.ps1')

$nodeCmd = Get-Command node -ErrorAction SilentlyContinue
if (-not $nodeCmd) { throw '未找到 Node.js；L3-12 的 QoE 服务与测试需要 node 运行时' }
$node = $nodeCmd.Source
Write-Host ("node: {0}" -f $node)
Write-Host ("version: {0}" -f (& $node --version))

Write-Host ''
Write-Host '== QoE 监控服务指标计算 + 看板测试 ==' -ForegroundColor Cyan

Push-Location $moduleDir
try {
    $r = Invoke-AvNative -Exe $node -CliArgs @('tests/qoe_test.js')
} finally {
    Pop-Location
}

Write-Host $r.Output

if ($r.Code -ne 0) { throw ("qoe_test.js 退出码应为 0（实际 {0}）" -f $r.Code) }
if ($r.Output -notmatch 'qoe_practice PASS') { throw '测试输出未包含 qoe_practice PASS' }

Write-Host ''
Write-Host 'qoe_practice PASS'
exit 0
