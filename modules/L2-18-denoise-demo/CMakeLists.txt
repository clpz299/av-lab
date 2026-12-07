cmake_minimum_required(VERSION 3.15)

# 模块：L2-18 频域语音降噪算法实现（谱减法）
# 产出：单文件工具 denoise_demo + 端到端验证脚本

add_executable(denoise_demo src/denoise_demo.c)
target_link_libraries(denoise_demo PRIVATE m)

find_program(PWSH_EXE NAMES pwsh powershell)
if(NOT PWSH_EXE)
    message(WARNING "未找到 PowerShell，跳过脚本类测试")
    return()
endif()

add_test(
    NAME L2-18.denoise_practice
    COMMAND ${PWSH_EXE} -NoProfile -ExecutionPolicy Bypass
            -File "${CMAKE_CURRENT_SOURCE_DIR}/scripts/denoise_practice.ps1"
            "$<TARGET_FILE:denoise_demo>"
)
set_tests_properties(L2-18.denoise_practice PROPERTIES TIMEOUT 300)
