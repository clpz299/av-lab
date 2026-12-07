cmake_minimum_required(VERSION 3.15)

# 模块：L2-10 FFmpeg AVFilter 开发实战（滤镜图构建与渲染）
# 产出：单文件工具 avfilter_demo（用 libavfilter C API 构建滤镜图并处理一帧/一段流）
#
# 环境依赖：libavfilter / libavformat / libavcodec / libavutil（含 libswscale）
#           的开发头（lib*.h）与导入库（*.lib）。
# 本仓库便携工具链只含可执行文件，不含开发头/导入库，故默认仅保留代码骨架。
# 配置带开发库的 FFmpeg（或用 -DAV_FFMPEG_DEV=<前缀>）后自动启用。

set(AV_FILTER_LIBS avfilter avformat avcodec avutil swscale)

set(AV_HINTS "")
if(AV_FFMPEG_DEV)
    list(APPEND AV_HINTS "${AV_FFMPEG_DEV}/include" "${AV_FFMPEG_DEV}/lib")
endif()

set(AV_FOUND TRUE)
set(AV_INCLUDE_DIRS "")
set(AV_LINK_LIBS "")
foreach(lib IN LISTS AV_FILTER_LIBS)
    find_path(AV_${lib}_INCLUDE_DIR NAMES lib${lib}/${lib}.h HINTS ${AV_HINTS})
    find_library(AV_${lib}_LIBRARY NAMES ${lib} HINTS ${AV_HINTS})
    if(AV_${lib}_LIBRARY AND AV_${lib}_INCLUDE_DIR)
        list(APPEND AV_INCLUDE_DIRS "${AV_${lib}_INCLUDE_DIR}")
        list(APPEND AV_LINK_LIBS "${AV_${lib}_LIBRARY}")
    else()
        set(AV_FOUND FALSE)
        message(STATUS "[L2-10] 缺少 lib${lib} 的开发头/导入库")
    endif()
endforeach()

if(NOT AV_FOUND)
    message(STATUS "[L2-10] 未找到完整 FFmpeg 开发库（含 libavfilter），跳过构建与测试（本模块为脚手架，代码见 src/avfilter_demo.c）")
    return()
endif()

add_executable(avfilter_demo src/avfilter_demo.c)
target_include_directories(avfilter_demo PRIVATE ${AV_INCLUDE_DIRS})
target_link_libraries(avfilter_demo PRIVATE ${AV_LINK_LIBS})

find_program(PWSH_EXE NAMES pwsh powershell)
if(NOT PWSH_EXE)
    message(STATUS "[L2-10] 未找到 PowerShell，跳过端到端脚本测试")
    return()
endif()

add_test(
    NAME L2-10.avfilter_practice
    COMMAND ${PWSH_EXE} -NoProfile -ExecutionPolicy Bypass
            -File "${CMAKE_CURRENT_SOURCE_DIR}/scripts/avfilter_practice.ps1"
            "$<TARGET_FILE:avfilter_demo>"
)
set_tests_properties(L2-10.avfilter_practice PROPERTIES TIMEOUT 300)
