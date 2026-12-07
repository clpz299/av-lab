cmake_minimum_required(VERSION 3.15)

# 模块：L2-01 H.264 码流解析器（SPS/PPS 字段级解析）
# 产出：单文件工具 h264_parser + 端到端验证脚本

add_executable(h264_parser src/h264_parser.c)

find_program(PWSH_EXE NAMES pwsh powershell)
if(NOT PWSH_EXE)
    message(WARNING "未找到 PowerShell，跳过脚本类测试")
    return()
endif()

add_test(
    NAME L2-01.h264_parse_practice
    COMMAND ${PWSH_EXE} -NoProfile -ExecutionPolicy Bypass
            -File "${CMAKE_CURRENT_SOURCE_DIR}/scripts/h264_parse_practice.ps1"
            "$<TARGET_FILE:h264_parser>"
)
set_tests_properties(L2-01.h264_parse_practice PROPERTIES TIMEOUT 300)
