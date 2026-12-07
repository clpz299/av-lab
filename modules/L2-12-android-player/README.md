# L2-12 Android 播放器 SDK 集成（Media3 / ExoPlayer 起步，可换 IJK/FFmpeg 内核）

素材依据：`article/`（Android 音视频、播放器系列）、`av-lab` L1-13（WebRTC 前端）

> **状态：脚手架（含可运行的 Android 工程骨架，本机默认不构建）**
> 本模块是 **Android 工程**，用 Gradle 构建，需要 Android SDK（可选 NDK）。
> 本机默认环境不含 Android SDK/NDK，故不参与仓库的 C/C++ 构建与 ctest，
> 顶层 CMake 仅做「依赖探测 + 状态提示」。工程骨架见 `android/` 目录。

## 目标

在一台 Android 设备/模拟器上跑起一个**最小可用播放器**，打通播放器集成的完整链路：
选内核 → 建工程 → 配权限 → 绑定视图 → 生命周期管理。以此为起点，再谈换内核（IJK/FFmpeg）、
自定义渲染、协议扩展（RTMP/HLS）等进阶话题。

## 核心概念（骨架实现依据）

- **播放内核选型**：三条主流路线——
  - **Media3 / ExoPlayer**（官方，本文骨架默认）：纯 Java/Kotlin，协议与格式覆盖全，扩展性好；
  - **IJKPlayer**（B 站）：基于 FFmpeg 的软解内核，老牌、协议兼容性强；
  - **自集成 FFmpeg**：用 NDK 编译 `libav*` 交叉编译产物，自己写 JNI 桥接，可控性最高、成本也最高；
- **PlayerView 绑定**：`view.player = player` 一行把内核与视图关联，画面/字幕/控制条由它统一管理；
- **生命周期**：`onCreate` 建、`onStart` play、`onStop` pause、`onDestroy` release —— 漏掉 release 必泄漏；
- **权限**：播放网络流需 `INTERNET`；本地播放还需 `READ_MEDIA_VIDEO`（Android 13+）等；
- **媒体源**：`MediaItem.fromUri(...)` 统一接收本地文件、HTTP、HLS；RTMP 需额外引入
  `media3-datasource-rtmp` 扩展。

## 目录结构

```
L2-12-android-player/
├── CMakeLists.txt              # 仅做 Android SDK 探测与状态提示（非构建目标）
├── README.md
└── android/                    # 可独立用 Android Studio 打开的 Gradle 工程
    ├── settings.gradle.kts
    ├── build.gradle.kts        # 根：声明 AGP / Kotlin 版本
    ├── gradle.properties
    └── app/
        ├── build.gradle.kts    # 模块：compileSdk / 依赖（media3）
        └── src/main/
            ├── AndroidManifest.xml
            ├── java/com/avlab/player/MainActivity.kt
            └── res/layout/activity_main.xml
```

## 依赖

- **Android SDK**（`ANDROID_HOME` / `ANDROID_SDK_ROOT`）；本机默认未安装；
- 首次构建需联网下载 Gradle 与 Maven 依赖；
- 若换 IJK/FFmpeg 内核，还需 **Android NDK** 与交叉编译工具链。

## 构建与运行

默认环境（无 Android SDK）下，顶层 CMake 打印状态并跳过：

```
[L2-12] 未检测到 Android SDK（ANDROID_HOME/ANDROID_SDK_ROOT），跳过；本模块为脚手架，工程骨架见 android/
```

已安装 SDK 后：

```powershell
# 用命令行构建 debug APK（首次会自动下载 Gradle）
cd modules/L2-12-android-player/android
./gradlew assembleDebug

# 安装到已连接设备
./gradlew installDebug
adb shell am start -n com.avlab.player/.MainActivity
```

或直接用 **Android Studio** 打开 `android/` 目录运行。

## 换内核（要点）

- **换 IJKPlayer**：在 `app/build.gradle.kts` 引入 IJK 的 aar/AAR 依赖，用 `IjkVideoView` 替换 `PlayerView`，
  `MainActivity` 里把 `ExoPlayer.Builder` 换成 IJK 的初始化；
- **换自编译 FFmpeg**：用 NDK 交叉编译 `libav*` 的 `.so`，写 JNI 桥（音视频解码 + `ANativeWindow`/`AudioTrack`
  渲染），再在 Kotlin 侧封装 `Player` 接口；这条路线与 L2-09/L2-10 的 FFmpeg API 直接衔接；
- **扩展协议**：HLS 由 Media3 自带；RTMP/DASH 等加对应 `media3-datasource-*` 或自定义 `DataSource`。

## 踩坑清单

- **本机无 Android SDK**：`./gradlew` 直接失败，须先装 SDK 并设置 `ANDROID_HOME`；
- **忘了 `INTERNET` 权限**：网络流起播即报错 `SecurityException`；
- **onDestroy 未 release**：切换页面后后台仍在解码，耗电且可能崩溃；
- **主线程建播放器**：`ExoPlayer.Builder(...).build()` 应在主线程；解码在内部线程，勿自己再开线程喂数据；
- **明文 HTTP 被拦**：Android 9+ 默认禁明文。若播 `http://`，需在 `manifest` 配 `usesCleartextTraffic` 或加网络安全配置；
- **模拟器与真机差异**：部分硬解器/DRM 仅真机支持，验证要上真机。

## 实测环境

| 项 | 值 |
|---|---|
| OS | Windows 10 19044 (x64) |
| Android SDK | **未安装**（本机默认环境） |
| 状态 | 脚手架：工程骨架随仓库提供，配置 Android SDK 后可用 Gradle 构建 |
