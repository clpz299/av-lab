# L2-09 FFmpeg API 全链路（demux → decode → encode → mux）

素材依据：`article/`（FFmpeg 编解码与 API 系列）、`av-lab` L1-06 / L1-07 / L1-09

> **状态：脚手架（含代码骨架，默认不参与构建）**
> 本模块需要 FFmpeg **开发库**（`libavformat` / `libavcodec` / `libavutil` /
> `libswscale` / `libswresample` 的头文件与导入库）。本仓库便携工具链是
> BtbN win64-gpl **静态发行包**，只含 `ffmpeg/ffprobe/ffplay` 可执行文件，
> 不含开发头/导入库，因此在本机默认环境下无法编译。
> 按“可测优先 + 不可测降级为脚手架”的既定策略，本模块保留**完整可用的代码骨架**
> 与 CMake 守卫：一旦检测到 FFmpeg 开发库（或 `-DAV_FFMPEG_DEV=<前缀>`），
> 会自动参与构建与测试。

## 目标

把命令行 `ffmpeg -i in.mp4 out.mp4` 背后的**全链路**用代码显式展开，看清 FFmpeg
内部流水线的每一环：

```
avformat_open_input          解封装（demux）
  → avcodec_send_packet/receive_frame   解码（decode）
    → avcodec_send_frame/receive_packet 编码（encode）
      → av_interleaved_write_frame      封装（mux）
```

这是理解 FFmpeg 的核心落点，也是 L2-10（AVFilter 滤镜图）与 L2-11（同步播放器）的内核基础。

## 核心概念（骨架实现依据）

- **现代编解码 API**：FFmpeg 4.0 起用 `avcodec_send_packet` / `avcodec_receive_frame`（解码）
  与 `avcodec_send_frame` / `avcodec_receive_packet`（编码）取代旧的 `avcodec_decode_video2` /
  `avcodec_encode_video2`；循环内用 `AVERROR(EAGAIN)` / `AVERROR_EOF` 控制边界；
- **参数上下文**：输入侧 `avcodec_parameters_to_context`（codecpar → 解码器），
  输出侧 `avcodec_parameters_from_context`（编码器 → codecpar）；
- **时间基换算**：编码器 `time_base` 与输出流 `time_base` 可能不同，写包前须
  `av_packet_rescale_ts`，否则时长/播放速度错乱；
- **flush**：读完后向解码器与编码器各送一次 `NULL`，取出内部缓冲的剩余帧，再 `av_write_trailer`；
- **GLOBAL_HEADER**：当 `oformat->flags & AVFMT_GLOBALHEADER` 时（如 MP4/FLV），编码器须加
  `AV_CODEC_FLAG_GLOBAL_HEADER`，把 SPS/PPS 等参数集放进容器头部而非每个关键帧前。

## 子命令

```
transcode_demo <input> <output>    对 input 做一次全链路音视频重编码，写出 output
```

退出码：`0` 成功；`1` 参数/环境错误（找不到流、打不开编解码器等）；`2` FFmpeg 运行时错误。

## 依赖

- FFmpeg **开发库**（头文件 `lib*/lib*.h` + 导入库 `*.lib`）；
- 端到端脚本另需 ffmpeg/ffprobe 可执行文件（生成素材与交叉核对）。

## 构建与运行

默认环境（无开发库）下，CMake 会打印如下状态并**跳过**构建与测试：

```
[L2-09] 缺少 libavformat 的开发头/导入库
...
[L2-09] 未找到完整 FFmpeg 开发库，跳过构建与测试（本模块为脚手架，代码见 src/transcode_demo.c）
```

配置好开发库后：

```powershell
# 方式 A：开发库已在系统搜索路径中
powershell -NoProfile -File tools/build.ps1

# 方式 B：显式指定开发库前缀
cmake -S . -B build -DAV_FFMPEG_DEV=C:/ffmpeg-dev
cmake --build build
ctest --test-dir build -R L2-09

# 单跑本模块测试
powershell -NoProfile -ExecutionPolicy Bypass -File modules/L2-09-ffmpeg-transcode/scripts/transcode_practice.ps1 build/bin/transcode_demo.exe
```

## 预期输出（配置开发库后）

`scripts/transcode_practice.ps1` 依次执行：生成带音视频的素材 → `transcode_demo` 重编码 →
`ffprobe` 核对输出规格与时长，全部通过后打印 `transcode_practice PASS`。

`transcode_demo` 的 stdout：

```
OK: transcoded '<in>' -> '<out>'
```

## 踩坑清单

- **工具链只有可执行文件、没有开发库**：BtbN 的 `ffmpeg-master-latest-win64-gpl` 是运行包，
  要写 C 代码调用 libav* 必须另找带 `include/` 与 `lib/*.lib` 的开发包（或用 MSYS2 的 `-dev` 包）；
- **忘记 flush**：不向编解码器送 `NULL`，尾部若干帧会丢，输出时长偏短；
- **时间基未换算**：`av_packet_rescale_ts` 漏写会让输出时间戳按错误刻度解读，表现为倍速或时长异常；
- **GLOBAL_HEADER 未设**：MP4/FLV 里参数集没写进头部，播放器起播黑屏或直接报错；
- **ch_layout 用旧字段**：FFmpeg 6+ 已把 `channels/channel_layout` 换成 `AVChannelLayout ch_layout`，
  旧写法会编译告警甚至失败；
- **内存所有权**：`AVPacket`/`AVFrame` 送进 send_* 后仍归调用方，须 `unref`/`free`，否则泄漏；
- **pix_fmt 不匹配**：解码输出 `pix_fmt` 与编码器要求不一致时，需插入 `sws_scale`（或交给 L2-10 的 AVFilter）转换。

## 实测环境

| 项 | 值 |
|---|---|
| OS | Windows 10 19044 (x64) |
| 编译器 | gcc 16.2.0 (w64devkit 2.11.0) |
| ffmpeg/ffprobe | N-129130 (BtbN win64-gpl，**仅运行包，无开发库**） |
| 状态 | 脚手架：默认环境不可编译，代码骨架随仓库提供 |
