cmake_minimum_required(VERSION 3.15)

# 模块：L2-07 RTMP 协议实现（握手 + AMF0 编码层）
# 产出：单文件工具 rtmp_tool（c0c1 / check / amf-connect / amf-dump 子命令）+ 端到端验证脚本

add_executable(rtmp_tool src/rtmp_tool.c)

find_program(PWSH_EXE NAMES pwsh powershell)
if(NOT PWSH_EXE)
    message(WARNING "未找到 PowerShell，跳过脚本类测试")
    return()
endif()

add_test(
    NAME L2-07.rtmp_practice
    COMMAND ${PWSH_EXE} -NoProfile -ExecutionPolicy Bypass
            -File "${CMAKE_CURRENT_SOURCE_DIR}/scripts/rtmp_practice.ps1"
            "$<TARGET_FILE:rtmp_tool>"
)
set_tests_properties(L2-07.rtmp_practice PROPERTIES TIMEOUT 300)
