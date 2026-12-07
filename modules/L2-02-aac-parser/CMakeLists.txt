cmake_minimum_required(VERSION 3.15)

# 模块：L2-02 AAC 音频码流解析（ADTS 头部解构）
# 产出：单文件工具 aac_parser + 端到端验证脚本

add_executable(aac_parser src/aac_parser.c)

find_program(PWSH_EXE NAMES pwsh powershell)
if(NOT PWSH_EXE)
    message(WARNING "未找到 PowerShell，跳过脚本类测试")
    return()
endif()

add_test(
    NAME L2-02.aac_parse_practice
    COMMAND ${PWSH_EXE} -NoProfile -ExecutionPolicy Bypass
            -File "${CMAKE_CURRENT_SOURCE_DIR}/scripts/aac_parse_practice.ps1"
            "$<TARGET_FILE:aac_parser>"
)
set_tests_properties(L2-02.aac_parse_practice PROPERTIES TIMEOUT 300)
