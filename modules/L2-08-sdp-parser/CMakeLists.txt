cmake_minimum_required(VERSION 3.15)

# 模块：L2-08 SDP 会话描述解析（RFC 4566）
# 产出：单文件工具 sdp_parser + 端到端验证脚本

add_executable(sdp_parser src/sdp_parser.c)

find_program(PWSH_EXE NAMES pwsh powershell)
if(NOT PWSH_EXE)
    message(WARNING "未找到 PowerShell，跳过脚本类测试")
    return()
endif()

add_test(
    NAME L2-08.sdp_practice
    COMMAND ${PWSH_EXE} -NoProfile -ExecutionPolicy Bypass
            -File "${CMAKE_CURRENT_SOURCE_DIR}/scripts/sdp_practice.ps1"
            "$<TARGET_FILE:sdp_parser>"
)
set_tests_properties(L2-08.sdp_practice PROPERTIES TIMEOUT 300)
