cmake_minimum_required(VERSION 3.15)

# 模块：L3-12 音视频质量监控与 QoE 体系
# 产出：零依赖 Node QoE 监控服务(qoe_server.js) + 静态看板(web/) + Node 测试
# 依赖：Node.js（内置 http 客户端与服务端，无需 npm install）
# 说明：本模块没有 C/C++ 目标，测试全部由 PowerShell 驱动 Node 脚本完成。

find_program(PWSH_EXE NAMES pwsh powershell)
if(NOT PWSH_EXE)
    message(WARNING "未找到 PowerShell，跳过脚本类测试")
    return()
endif()

find_program(NODE_EXE NAMES node)
if(NOT NODE_EXE)
    message(WARNING "未找到 Node.js，跳过 L3-12 QoE 测试")
    return()
endif()

add_test(
    NAME L3-12.qoe_practice
    COMMAND ${PWSH_EXE} -NoProfile -ExecutionPolicy Bypass
            -File "${CMAKE_CURRENT_SOURCE_DIR}/scripts/qoe_practice.ps1"
)
set_tests_properties(L3-12.qoe_practice PROPERTIES TIMEOUT 300)
