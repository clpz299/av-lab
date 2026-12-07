cmake_minimum_required(VERSION 3.15)

# 模块：L2-15 视频下载 SDK
# 产出：单文件工具 downloader + 端到端验证脚本

add_executable(downloader src/downloader.c)

find_program(PWSH_EXE NAMES pwsh powershell)
if(NOT PWSH_EXE)
    message(WARNING "未找到 PowerShell，跳过脚本类测试")
    return()
endif()

add_test(
    NAME L2-15.downloader_practice
    COMMAND ${PWSH_EXE} -NoProfile -ExecutionPolicy Bypass
            -File "${CMAKE_CURRENT_SOURCE_DIR}/scripts/downloader_practice.ps1"
            "$<TARGET_FILE:downloader>"
)
set_tests_properties(L2-15.downloader_practice PROPERTIES TIMEOUT 300)
