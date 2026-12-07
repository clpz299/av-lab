cmake_minimum_required(VERSION 3.15)

# 模块：L2-09 FFmpeg API 全链路（demux -> decode -> filter -> encode -> mux）
# 产出：单文件工具 transcode_demo（调用 libav* 完成一次完整转码）
#
# 环境依赖：libavformat / libavcodec / libavutil / libswscale / libswresample
#           的开发头（lib*.h）与导入库（*.lib）。
# 本仓库便携工具链（BtbN win64-gpl 静态包）只含可执行文件，不含开发头/导入库，
# 因此在默认环境下本模块不参与编译与测试，仅保留代码骨架（详见 README）。
# 若配置了带开发库的 FFmpeg（或用 -DAV_FFMPEG_DEV=<前缀> 指定），本模块会自动启用。

set(AV_REQUIRED_LIBS avformat avcodec avutil swscale swresample)

# 可选提示：开发者目录前缀，例如 -DAV_FFMPEG_DEV=C:/ffmpeg-dev
set(AV_HINTS "")
if(AV_FFMPEG_DEV)
    list(APPEND AV_HINTS "${AV_FFMPEG_DEV}/include" "${AV_FFMPEG_DEV}/lib")
endif()

set(AV_FOUND TRUE)
set(AV_INCLUDE_DIRS "")
set(AV_LINK_LIBS "")
foreach(lib IN LISTS AV_REQUIRED_LIBS)
    find_path(AV_${lib}_INCLUDE_DIR NAMES lib${lib}/${lib}.h HINTS ${AV_HINTS})
    find_library(AV_${lib}_LIBRARY NAMES ${lib} HINTS ${AV_HINTS})
    if(AV_${lib}_LIBRARY AND AV_${lib}_INCLUDE_DIR)
        list(APPEND AV_INCLUDE_DIRS "${AV_${lib}_INCLUDE_DIR}")
        list(APPEND AV_LINK_LIBS "${AV_${lib}_LIBRARY}")
    else()
        set(AV_FOUND FALSE)
        message(STATUS "[L2-09] 缺少 lib${lib} 的开发头/导入库")
    endif()
endforeach()

if(NOT AV_FOUND)
    message(STATUS "[L2-09] 未找到完整 FFmpeg 开发库，跳过构建与测试（本模块为脚手架，代码见 src/transcode_demo.c）")
    return()
endif()

add_executable(transcode_demo src/transcode_demo.c)
target_include_directories(transcode_demo PRIVATE ${AV_INCLUDE_DIRS})
target_link_libraries(transcode_demo PRIVATE ${AV_LINK_LIBS})

find_program(PWSH_EXE NAMES pwsh powershell)
if(NOT PWSH_EXE)
    message(STATUS "[L2-09] 未找到 PowerShell，跳过端到端脚本测试")
    return()
endif()

add_test(
    NAME L2-09.transcode_practice
    COMMAND ${PWSH_EXE} -NoProfile -ExecutionPolicy Bypass
            -File "${CMAKE_CURRENT_SOURCE_DIR}/scripts/transcode_practice.ps1"
            "$<TARGET_FILE:transcode_demo>"
)
set_tests_properties(L2-09.transcode_practice PROPERTIES TIMEOUT 300)
