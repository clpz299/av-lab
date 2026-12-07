cmake_minimum_required(VERSION 3.15)

# 模块：L2-12 Android 播放器 SDK 集成
# 产出：Android 工程骨架（Gradle + Kotlin + Media3/ExoPlayer；可选 IJK/FFmpeg 内核）
#
# 本模块不是 CMake 原生目标：Android 工程用 Gradle 构建，需要 Android SDK（+ NDK）。
# 本机默认环境不含 Android SDK/NDK，故这里仅做「依赖探测 + 状态提示」，
# 不参与本仓库的 C/C++ 构建与 ctest。详见本目录 README.md。
#
# 若已安装 Android SDK，可用 ANDROID_HOME / ANDROID_SDK_ROOT 指向它，
# 然后进入 android/ 目录执行 ./gradlew assembleDebug（首次需联网下载依赖）。

set(_android_sdk "")
foreach(_var ANDROID_HOME ANDROID_SDK_ROOT)
    if(DEFINED ENV{${_var}} AND NOT "$ENV{${_var}}" STREQUAL "")
        set(_android_sdk "$ENV{${_var}}")
    endif()
endforeach()

if(_android_sdk)
    message(STATUS "[L2-12] 检测到 Android SDK: ${_android_sdk}")
    message(STATUS "[L2-12] Android 工程请用 Gradle 构建：cd modules/L2-12-android-player/android && ./gradlew assembleDebug")
else()
    message(STATUS "[L2-12] 未检测到 Android SDK（ANDROID_HOME/ANDROID_SDK_ROOT），跳过；本模块为脚手架，工程骨架见 android/")
endif()

# 不注册任何 add_executable / add_test —— Android 工程由 Gradle 构建，非 CMake 目标。
