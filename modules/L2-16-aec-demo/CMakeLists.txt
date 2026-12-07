cmake_minimum_required(VERSION 3.15)

# 模块：L2-16 Speex 回声消除代码分析（NLMS AEC）
# 产出：单文件工具 aec_demo + 端到端验证脚本

add_executable(aec_demo src/aec_demo.c)
target_link_libraries(aec_demo PRIVATE m)

find_program(PWSH_EXE NAMES pwsh powershell)
if(NOT PWSH_EXE)
    message(WARNING "未找到 PowerShell，跳过脚本类测试")
    return()
endif()

add_test(
    NAME L2-16.aec_practice
    COMMAND ${PWSH_EXE} -NoProfile -ExecutionPolicy Bypass
            -File "${CMAKE_CURRENT_SOURCE_DIR}/scripts/aec_practice.ps1"
            "$<TARGET_FILE:aec_demo>"
)
set_tests_properties(L2-16.aec_practice PROPERTIES TIMEOUT 300)
