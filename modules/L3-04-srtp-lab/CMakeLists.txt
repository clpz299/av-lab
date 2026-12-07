cmake_minimum_required(VERSION 3.15)

# 模块：L3-04 SRTP/DTLS 安全传输（密码学内核）
# 产出：单文件工具 srtp_tool + 端到端验证脚本

add_executable(srtp_tool src/srtp_tool.c)

find_program(PWSH_EXE NAMES pwsh powershell)
if(NOT PWSH_EXE)
    message(WARNING "未找到 PowerShell，跳过脚本类测试")
    return()
endif()

add_test(
    NAME L3-04.srtp_practice
    COMMAND ${PWSH_EXE} -NoProfile -ExecutionPolicy Bypass
            -File "${CMAKE_CURRENT_SOURCE_DIR}/scripts/srtp_practice.ps1"
            "$<TARGET_FILE:srtp_tool>"
)
set_tests_properties(L3-04.srtp_practice PROPERTIES TIMEOUT 300)
