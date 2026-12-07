cmake_minimum_required(VERSION 3.15)

# 模块：L3-08 秒开与低延迟优化专项
# 产出：单文件工具 latency_tool + 端到端验证脚本

add_executable(latency_tool src/latency_tool.c)
target_link_libraries(latency_tool PRIVATE m)

find_program(PWSH_EXE NAMES pwsh powershell)
if(NOT PWSH_EXE)
    message(WARNING "未找到 PowerShell，跳过脚本类测试")
    return()
endif()

add_test(
    NAME L3-08.lowlatency_practice
    COMMAND ${PWSH_EXE} -NoProfile -ExecutionPolicy Bypass
            -File "${CMAKE_CURRENT_SOURCE_DIR}/scripts/lowlatency_practice.ps1"
            "$<TARGET_FILE:latency_tool>"
)
set_tests_properties(L3-08.lowlatency_practice PROPERTIES TIMEOUT 300)
