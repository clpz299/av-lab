cmake_minimum_required(VERSION 3.15)

# 模块：L2-13 边下边播（本地代理 + 分片缓存）
# 产出：单文件工具 seg_cache + 端到端验证脚本

add_executable(seg_cache src/seg_cache.c)

find_program(PWSH_EXE NAMES pwsh powershell)
if(NOT PWSH_EXE)
    message(WARNING "未找到 PowerShell，跳过脚本类测试")
    return()
endif()

add_test(
    NAME L2-13.seg_cache_practice
    COMMAND ${PWSH_EXE} -NoProfile -ExecutionPolicy Bypass
            -File "${CMAKE_CURRENT_SOURCE_DIR}/scripts/seg_cache_practice.ps1"
            "$<TARGET_FILE:seg_cache>"
)
set_tests_properties(L2-13.seg_cache_practice PROPERTIES TIMEOUT 300)
