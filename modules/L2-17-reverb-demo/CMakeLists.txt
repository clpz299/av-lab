cmake_minimum_required(VERSION 3.15)

# 模块：L2-17 Schroeder 混响算法实现
# 产出：单文件工具 reverb_demo + 端到端验证脚本

add_executable(reverb_demo src/reverb_demo.c)
target_link_libraries(reverb_demo PRIVATE m)

find_program(PWSH_EXE NAMES pwsh powershell)
if(NOT PWSH_EXE)
    message(WARNING "未找到 PowerShell，跳过脚本类测试")
    return()
endif()

add_test(
    NAME L2-17.reverb_practice
    COMMAND ${PWSH_EXE} -NoProfile -ExecutionPolicy Bypass
            -File "${CMAKE_CURRENT_SOURCE_DIR}/scripts/reverb_practice.ps1"
            "$<TARGET_FILE:reverb_demo>"
)
set_tests_properties(L2-17.reverb_practice PROPERTIES TIMEOUT 300)
