cmake_minimum_required(VERSION 3.15)

# 模块：L3-11 跨平台播放器内核（FFmpeg + OpenGL ES）
# 产出：
#   (A) 可测内核 player_core（src/player_core.c）—— 默认参与构建与测试；
#   (B) 平台 / 渲染脚手架（platform/*.c）—— 默认不参与构建，依赖探测通过才编入。

# ---------- (A) 可测内核 ----------
add_executable(player_core src/player_core.c)

find_program(PWSH_EXE NAMES pwsh powershell)
if(NOT PWSH_EXE)
    message(WARNING "未找到 PowerShell，跳过脚本类测试")
    return()
endif()

add_test(
    NAME L3-11.player_core_practice
    COMMAND ${PWSH_EXE} -NoProfile -ExecutionPolicy Bypass
            -File "${CMAKE_CURRENT_SOURCE_DIR}/scripts/player_core_practice.ps1"
            "$<TARGET_FILE:player_core>"
)
set_tests_properties(L3-11.player_core_practice PROPERTIES TIMEOUT 300)

# ---------- (B) 平台 / 渲染脚手架（守卫模式，缺失依赖则跳过）----------
# FFmpeg 开发库：libavcodec / libavformat / libavutil 的开发头 + 导入库
find_path(AVCODEC_INCLUDE_DIR  NAMES libavcodec/avcodec.h)
find_path(AVFORMAT_INCLUDE_DIR NAMES libavformat/avformat.h)
find_path(AVUTIL_INCLUDE_DIR   NAMES libavutil/avutil.h)
find_library(AVCODEC_LIBRARY   NAMES avcodec)
find_library(AVFORMAT_LIBRARY  NAMES avformat)
find_library(AVUTIL_LIBRARY    NAMES avutil)

# 渲染后端：EGL + OpenGL ES 2.0
find_library(EGL_LIBRARY    NAMES EGL)
find_library(GLESV2_LIBRARY NAMES GLESv2)

if(AVCODEC_INCLUDE_DIR AND AVFORMAT_INCLUDE_DIR AND AVUTIL_INCLUDE_DIR
   AND AVCODEC_LIBRARY AND AVFORMAT_LIBRARY AND AVUTIL_LIBRARY
   AND EGL_LIBRARY AND GLESV2_LIBRARY)
    add_library(player_core_backend STATIC
        platform/ffmpeg_decoder_stub.c
        platform/gl_renderer_stub.c)
    target_compile_definitions(player_core_backend PRIVATE PLAYER_CORE_BACKEND_ENABLED)
    target_include_directories(player_core_backend PRIVATE
        ${AVCODEC_INCLUDE_DIR} ${AVFORMAT_INCLUDE_DIR} ${AVUTIL_INCLUDE_DIR})
    target_link_libraries(player_core_backend PRIVATE
        ${AVFORMAT_LIBRARY} ${AVCODEC_LIBRARY} ${AVUTIL_LIBRARY}
        ${EGL_LIBRARY} ${GLESV2_LIBRARY})
    message(STATUS "[L3-11] 找到 FFmpeg 开发库与 EGL/GLESv2，渲染后端脚手架参与构建（player_core_backend）")
else()
    message(STATUS "[L3-11] 未找到 FFmpeg 开发库/EGL，渲染后端为脚手架（见 platform/）")
endif()
