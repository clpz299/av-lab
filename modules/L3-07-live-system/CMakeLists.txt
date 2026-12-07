cmake_minimum_required(VERSION 3.15)

# 模块：L3-07 端到端直播系统（采集→推流→CDN→拉流）
# 产出：零依赖 Node 源站(server/origin_server.js) + CDN 边缘(server/edge_server.js) + Node 测试
# 依赖：Node.js（零第三方依赖）；测试由 PowerShell 驱动
# 说明：本模块没有 C/C++ 目标，测试全部由 PowerShell 驱动 Node 脚本完成。

find_program(PWSH_EXE NAMES pwsh powershell)
if(NOT PWSH_EXE)
    message(WARNING "未找到 PowerShell，跳过脚本类测试")
    return()
endif()

find_program(NODE_EXE NAMES node)
if(NOT NODE_EXE)
    message(WARNING "未找到 Node.js，跳过 L3-07 测试")
    return()
endif()

add_test(
    NAME L3-07.live_practice
    COMMAND ${PWSH_EXE} -NoProfile -ExecutionPolicy Bypass
            -File "${CMAKE_CURRENT_SOURCE_DIR}/scripts/live_practice.ps1"
)
set_tests_properties(L3-07.live_practice PROPERTIES TIMEOUT 300)
