cmake_minimum_required(VERSION 3.15)

# 模块：L3-09 码率控制（CBR/VBR/ABR/发送方预估）
# 产出：单文件工具 bitrate_tool + 端到端验证脚本

add_executable(bitrate_tool src/bitrate_tool.c)

find_program(PWSH_EXE NAMES pwsh powershell)
if(NOT PWSH_EXE)
    message(WARNING "未找到 PowerShell，跳过脚本类测试")
    return()
endif()

add_test(
    NAME L3-09.bitrate_practice
    COMMAND ${PWSH_EXE} -NoProfile -ExecutionPolicy Bypass
            -File "${CMAKE_CURRENT_SOURCE_DIR}/scripts/bitrate_practice.ps1"
            "$<TARGET_FILE:bitrate_tool>"
)
set_tests_properties(L3-09.bitrate_practice PROPERTIES TIMEOUT 300)
