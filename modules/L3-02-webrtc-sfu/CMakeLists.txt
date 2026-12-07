cmake_minimum_required(VERSION 3.15)

# 模块：L3-02 WebRTC 信令服务器 + SFU 架构
# 产出：零依赖 Node 信令/SFU 服务(sfu_server.js) + Node 测试
# 依赖：Node.js

find_program(PWSH_EXE NAMES pwsh powershell)
if(NOT PWSH_EXE)
    message(WARNING "未找到 PowerShell，跳过脚本类测试")
    return()
endif()

find_program(NODE_EXE NAMES node)
if(NOT NODE_EXE)
    message(WARNING "未找到 Node.js，跳过 L3-02 测试")
    return()
endif()

add_test(
    NAME L3-02.sfu_practice
    COMMAND ${PWSH_EXE} -NoProfile -ExecutionPolicy Bypass
            -File "${CMAKE_CURRENT_SOURCE_DIR}/scripts/sfu_practice.ps1"
)
set_tests_properties(L3-02.sfu_practice PROPERTIES TIMEOUT 300)
