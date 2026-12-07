cmake_minimum_required(VERSION 3.15)

# 模块：L2-11 音视频同步播放器（以音频为主时钟的同步调度内核）
# 产出：单文件工具 sync_player（compute 子命令）+ 端到端验证脚本

add_executable(sync_player src/sync_player.c)

find_program(PWSH_EXE NAMES pwsh powershell)
if(NOT PWSH_EXE)
    message(WARNING "未找到 PowerShell，跳过脚本类测试")
    return()
endif()

add_test(
    NAME L2-11.sync_practice
    COMMAND ${PWSH_EXE} -NoProfile -ExecutionPolicy Bypass
            -File "${CMAKE_CURRENT_SOURCE_DIR}/scripts/sync_practice.ps1"
            "$<TARGET_FILE:sync_player>"
)
set_tests_properties(L2-11.sync_practice PROPERTIES TIMEOUT 300)
