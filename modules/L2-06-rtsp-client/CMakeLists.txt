cmake_minimum_required(VERSION 3.15)

# 模块：L2-06 RTSP 客户端（报文构造与解析层）
# 产出：单文件工具 rtsp_tool（req / parse 子命令）+ 端到端验证脚本

add_executable(rtsp_tool src/rtsp_tool.c)

find_program(PWSH_EXE NAMES pwsh powershell)
if(NOT PWSH_EXE)
    message(WARNING "未找到 PowerShell，跳过脚本类测试")
    return()
endif()

add_test(
    NAME L2-06.rtsp_practice
    COMMAND ${PWSH_EXE} -NoProfile -ExecutionPolicy Bypass
            -File "${CMAKE_CURRENT_SOURCE_DIR}/scripts/rtsp_practice.ps1"
            "$<TARGET_FILE:rtsp_tool>"
)
set_tests_properties(L2-06.rtsp_practice PROPERTIES TIMEOUT 300)
