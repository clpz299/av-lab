cmake_minimum_required(VERSION 3.15)

# 模块：L3-06 多人实时通话系统（多端互通）
# 产出：零依赖 Node 多方信令/SFU 服务(multi_server.js) + Node 测试
# 依赖：Node.js

find_program(PWSH_EXE NAMES pwsh powershell)
if(NOT PWSH_EXE)
    message(WARNING "未找到 PowerShell，跳过脚本类测试")
    return()
endif()

find_program(NODE_EXE NAMES node)
if(NOT NODE_EXE)
    message(WARNING "未找到 Node.js，跳过 L3-06 测试")
    return()
endif()

add_test(
    NAME L3-06.multi_practice
    COMMAND ${PWSH_EXE} -NoProfile -ExecutionPolicy Bypass
            -File "${CMAKE_CURRENT_SOURCE_DIR}/scripts/multi_practice.ps1"
)
set_tests_properties(L3-06.multi_practice PROPERTIES TIMEOUT 300)
