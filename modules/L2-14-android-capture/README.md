# L2-14 Android 采集与硬编（Camera2 + MediaCodec）

素材依据：`article/`（Android 音视频、采集与硬编系列）、`av-lab` L2-12（Android 播放器）

> **状态：脚手架（含可运行的 Android 工程骨架，本机默认不构建）**
> 本模块是 **Android 工程**，用 Gradle 构建，需要 Android SDK（可选 NDK）。
> 本机默认环境不含 Android SDK/NDK，故不参与仓库的 C/C++ 构建与 ctest，
> 顶层 CMake 仅做「依赖探测 + 状态提示」。工程骨架见 `android/` 目录。

## 目标

在一台 Android 设备/模拟器上跑通一条**采集 → 硬编**的最小链路：用 Camera2 采集摄像头画面，
经 Surface 直连 MediaCodec 硬编码为 H.264 码流，可选叠加 AudioRecord 采 PCM + AAC 硬编，
最终用 MediaMuxer 封装成 MP4（或对接推流）。以此为起点，再谈多路编码、推流（RTMP/SRT）、
滤镜与美颜等进阶话题。

## 核心概念（骨架实现依据）

- **Camera2 采集管线**：
  - `CameraManager` 负责枚举相机（`cameraIdList`）并按 `LENS_FACING` 选后置/前置；
  - `CameraDevice` 打开相机（`openCamera`，异步回调需指定 `Handler`）；
  - `CameraCaptureSession` 创建采集会话，会话的**输出目标**就是各个 `Surface`；
  - `CaptureRequest`（`TEMPLATE_RECORD`/`TEMPLATE_PREVIEW`）循环发送（`setRepeatingRequest`）持续采帧；
  - 输出端可以是 `SurfaceView`/`TextureView` 的预览 `Surface`，也可以是**编码器的输入 Surface**；
- **MediaCodec 硬编 H.264**：
  - 用 `MediaFormat.createVideoFormat("video/avc", w, h)` 配置，`KEY_COLOR_FORMAT = COLOR_FormatSurface`；
  - `codec.createInputSurface()` 得到一个输入 `Surface`，把它加进 Camera2 会话输出；
    **相机画面直接写入编码器输入，无需手动喂 ByteBuffer**（Surface 零拷贝路径）；
  - 通过 `setCallback` 或 `dequeueOutputBuffer` 取编码输出，数据是 H.264 NAL 单元；
  - 首个输出常带 `BUFFER_FLAG_CODEC_CONFIG`，即 SPS/PPS（打包/推流时需要头信息）；
- **音视频同步**：每帧携带 `presentationTimeUs`（来自采集时间戳），音视频两轨按同一时间基准对齐，
  封装/推流时据此打时间戳；
- **音频链路（可选）**：`AudioRecord` 采集 PCM → `MediaCodec`（`audio/mp4a-latm`）编码 AAC →
  与视频轨一起注入 `MediaMuxer` 写 MP4；
- **线程模型**：相机操作与编码都在后台 `HandlerThread`（带 `Looper`）上执行，回调用该线程的 `Handler`，
  避免阻塞主线程（相机 API 对线程敏感）。

## 目录结构

```
L2-14-android-capture/
├── CMakeLists.txt              # 仅做 Android SDK 探测与状态提示（非构建目标）
├── README.md
└── android/                    # 可独立用 Android Studio 打开的 Gradle 工程
    ├── settings.gradle.kts
    ├── build.gradle.kts        # 根：声明 AGP / Kotlin 版本
    ├── gradle.properties
    └── app/
        ├── build.gradle.kts    # 模块：compileSdk / 依赖
        └── src/main/
            ├── AndroidManifest.xml   # CAMERA / RECORD_AUDIO 权限
            ├── java/com/avlab/capture/MainActivity.kt
            └── res/layout/activity_main.xml
```

## 依赖

- **Android SDK**（`ANDROID_HOME` / `ANDROID_SDK_ROOT`）；本机默认未安装；
- 首次构建需联网下载 Gradle 与 Maven 依赖；
- 采集与硬编使用 Android 平台 API（Camera2 / MediaCodec / MediaMuxer / AudioRecord），
  无需额外三方库；如后续接入自研 native 编码或软编，才需要 **Android NDK**。

## 构建与运行

默认环境（无 Android SDK）下，顶层 CMake 打印状态并跳过：

```
[L2-14] 未检测到 Android SDK（ANDROID_HOME/ANDROID_SDK_ROOT），跳过；本模块为脚手架，工程骨架见 android/
```

已安装 SDK 后：

```powershell
# 用命令行构建 debug APK（首次会自动下载 Gradle）
cd modules/L2-14-android-capture/android
./gradlew assembleDebug

# 安装到已连接设备
./gradlew installDebug
adb shell am start -n com.avlab.capture/.MainActivity
```

或直接用 **Android Studio** 打开 `android/` 目录运行。

## 关键流程

骨架中的调用顺序（对应 `MainActivity.kt` 注释的步骤 1–5）：

1. **配置编码器**：`MediaCodec.createEncoderByType("video/avc")` → `configure(COLOR_FormatSurface)`
   → `createInputSurface()` 拿到输入 `Surface` → `start()`；
2. **打开相机**：`CameraManager.openCamera(...)`，回调运行在后台 `HandlerThread`；
3. **建采集会话**：`createCaptureSession(输出列表, ...)`，把「编码器输入 Surface」（及可选预览 Surface）
   作为会话输出目标；
4. **循环采集**：`setRepeatingRequest(TEMPLATE_RECORD)`，相机帧连续输出到编码器输入 Surface；
5. **取包**：编码器输出回调 `onOutputBufferAvailable` 中 `getOutputBuffer` 取出 H.264 帧
   （含 SPS/PPS），带 `presentationTimeUs` 时间戳，交给 `MediaMuxer` 落盘或网络推流。

销毁时逆序释放：`captureSession.close()` → `cameraDevice.close()` → `videoEncoder.stop()/release()`
→ `HandlerThread.quitSafely()`。

## 踩坑清单

- **本机无 Android SDK**：`./gradlew` 直接失败，须先装 SDK 并设置 `ANDROID_HOME`；
- **忘了 CAMERA / RECORD_AUDIO 权限**：`openCamera` 抛 `SecurityException`，需运行时申请；
- **未选到合适分辨率/方向**：采集尺寸须与 `CameraCharacteristics` 支持的尺寸匹配，方向靠
  `SENSOR_ORIENTATION` + 显示旋转计算，否则画面拉伸/倒置；
- **编码器未 `start()` 就建会话**：Surface 无效，会话配置失败（`onConfigureFailed`）；
- **忘记 `createInputSurface`**：误用普通输入模式则无法从相机直接写 Surface，需手动喂帧；
- **时间戳丢失/错误**：`presentationTimeUs` 决定了播放时长与音视频同步，乱填会导致音画不同步；
- **主线程做相机/编码**：会卡 UI 甚至 ANR，务必放到 `HandlerThread`；
- **未释放资源**：会话/相机/编码器/线程漏关会泄漏，切前后台需成对处理；
- **模拟器差异**：部分硬编器与相机能力仅真机具备，验证要上真机。

## 实测环境

| 项 | 值 |
|---|---|
| OS | Windows 10 19044 (x64) |
| Android SDK | **未安装**（本机默认环境） |
| Android NDK | 未安装 |
| 状态 | 脚手架：工程骨架随仓库提供，配置 Android SDK 后可用 Gradle 构建 |
