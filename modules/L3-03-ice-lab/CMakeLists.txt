cmake_minimum_required(VERSION 3.15)

# 模块：L3-03 ICE/STUN/TURN 穿透实战
# 产出：单文件工具 stun_tool + 端到端验证脚本

add_executable(stun_tool src/stun_tool.c)

find_program(PWSH_EXE NAMES pwsh powershell)
if(NOT PWSH_EXE)
    message(WARNING "未找到 PowerShell，跳过脚本类测试")
    return()
endif()

add_test(
    NAME L3-03.stun_practice
    COMMAND ${PWSH_EXE} -NoProfile -ExecutionPolicy Bypass
            -File "${CMAKE_CURRENT_SOURCE_DIR}/scripts/stun_practice.ps1"
            "$<TARGET_FILE:stun_tool>"
)
set_tests_properties(L3-03.stun_practice PROPERTIES TIMEOUT 300)
