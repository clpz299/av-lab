cmake_minimum_required(VERSION 3.15)

# 模块：L3-10 HEVC/H.265 编解码与码流分析
# 产出：单文件工具 hevc_parser + 端到端验证脚本

add_executable(hevc_parser src/hevc_parser.c)

find_program(PWSH_EXE NAMES pwsh powershell)
if(NOT PWSH_EXE)
    message(WARNING "未找到 PowerShell，跳过脚本类测试")
    return()
endif()

add_test(
    NAME L3-10.hevc_practice
    COMMAND ${PWSH_EXE} -NoProfile -ExecutionPolicy Bypass
            -File "${CMAKE_CURRENT_SOURCE_DIR}/scripts/hevc_practice.ps1"
            "$<TARGET_FILE:hevc_parser>"
)
set_tests_properties(L3-10.hevc_practice PROPERTIES TIMEOUT 300)
