cmake_minimum_required(VERSION 3.15)

# 模块：L2-03 FLV 封装格式解析器
# 产出：单文件工具 flv_parser + 端到端验证脚本

add_executable(flv_parser src/flv_parser.c)

find_program(PWSH_EXE NAMES pwsh powershell)
if(NOT PWSH_EXE)
    message(WARNING "未找到 PowerShell，跳过脚本类测试")
    return()
endif()

add_test(
    NAME L2-03.flv_parse_practice
    COMMAND ${PWSH_EXE} -NoProfile -ExecutionPolicy Bypass
            -File "${CMAKE_CURRENT_SOURCE_DIR}/scripts/flv_parse_practice.ps1"
            "$<TARGET_FILE:flv_parser>"
)
set_tests_properties(L2-03.flv_parse_practice PROPERTIES TIMEOUT 300)
