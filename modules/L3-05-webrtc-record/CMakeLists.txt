cmake_minimum_required(VERSION 3.15)

# 模块：L3-05 WebRTC 音视频录制与转码
# 产出：Node 录制/转码工具(record_tool.js) + 端到端脚本
# 依赖：Node.js + FFmpeg

find_program(PWSH_EXE NAMES pwsh powershell)
if(NOT PWSH_EXE)
    message(WARNING "未找到 PowerShell，跳过脚本类测试")
    return()
endif()

find_program(NODE_EXE NAMES node)
if(NOT NODE_EXE)
    message(WARNING "未找到 Node.js，跳过 L3-05 测试")
    return()
endif()

add_test(
    NAME L3-05.record_practice
    COMMAND ${PWSH_EXE} -NoProfile -ExecutionPolicy Bypass
            -File "${CMAKE_CURRENT_SOURCE_DIR}/scripts/record_practice.ps1"
)
set_tests_properties(L3-05.record_practice PROPERTIES TIMEOUT 300)
