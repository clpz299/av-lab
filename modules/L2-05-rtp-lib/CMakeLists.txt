cmake_minimum_required(VERSION 3.15)

# 模块：L2-05 RTP/UDP 协议解析与打包
# 产出：单文件工具 rtp_tool（build / parse 子命令）+ 端到端验证脚本

add_executable(rtp_tool src/rtp_tool.c)

find_program(PWSH_EXE NAMES pwsh powershell)
if(NOT PWSH_EXE)
    message(WARNING "未找到 PowerShell，跳过脚本类测试")
    return()
endif()

add_test(
    NAME L2-05.rtp_practice
    COMMAND ${PWSH_EXE} -NoProfile -ExecutionPolicy Bypass
            -File "${CMAKE_CURRENT_SOURCE_DIR}/scripts/rtp_practice.ps1"
            "$<TARGET_FILE:rtp_tool>"
)
set_tests_properties(L2-05.rtp_practice PROPERTIES TIMEOUT 300)
