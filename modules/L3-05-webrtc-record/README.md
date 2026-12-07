# L3-05 WebRTC 音视频录制与转码

素材依据：`article/028`（webRTC 是如何实现音视频的录制，MediaRecorder + MediaStream Recording API）、`article/006`（RTSP 媒体协议流的录制方案及其覆盖策略）。

## 目标

打通「**录制产物 → 转码/修复 → 完整性校验**」这条服务端链路：把浏览器端 `MediaRecorder` 产出的 WebM 录制文件，在服务端转封装/转码成便于分发与播放的 MP4，并用 ffprobe 校验流结构与时长。

> **诚实定位（可测优先的抽象）**：浏览器端的 `MediaRecorder` 通常产出 WebM（VP8/VP9 + Opus）。本机无法运行浏览器，因此本模块**不采集真实摄像头**，而是聚焦**服务端录制产物的转码/修复/校验**这一可测链路：用 ffmpeg 合成一段**等价的 WebM“录制产物”**（VP9 视频 + Opus 音频），再对它做转封装/转码与完整性校验。**真实录制发生在前端 `MediaRecorder`**，服务端拿到的是它产出的 WebM blob，正是本工具处理的输入形态。

## 核心概念（实现依据）

- **MediaRecorder 产出 WebM**：`new MediaRecorder(stream, { mimeType: 'video/webm;codecs=vp8' })`，`ondataavailable` 按 `timeslice` 切片回调，最后 `new Blob(buffer, { type: 'video/webm' })` 得到录制文件；Chrome 默认 VP8/VP9 + Opus，故录制产物是 **WebM 容器**；
- **容器与编码是两层**：WebM 是容器（Matroska 子集），里面对视频常用 VP8/VP9、音频用 Opus/Vorbis；MP4 是另一套容器，主流用 H.264/H.265 + AAC。切换容器时**编码不变则可只转封装（remux），编码要换就得转码（transcode）**；
- **转封装 vs 转码**：`-c copy` 只换容器、最快但要求目标容器支持源编码（例如把 VP9 塞进 MP4 只能被少数播放器识别）；转码 `-c:v libx264 -c:a aac` 重新编码，兼容性最好但有画质/耗时代价。本工具默认走**转码**，保证产出的 MP4 能被广泛播放；
- **faststart 与 moov**：MP4 的索引表 `moov` 默认写在文件**末尾**，必须整段下载完才能起播；`-movflags +faststart` 会在收尾时把 `moov` **前移**到文件开头，支持边下边播——这正是「**服务端转码 + 文件修复**」里的“修复”动作之一；
- **录制文件修复**：录制被异常中断时，WebM/“裸”文件往往**缺少收尾的 cues/索引**，播放器进度条拖动异常或时长识别不出；用 ffmpeg 读一遍再重新封装（`-c copy` 或转码）即可**重建索引与时长**，得到结构完整的文件；
- **校验靠 ffprobe 而非“能打开”**：用 `-print_format json -show_format -show_streams` 拿到结构化的流列表与时长，才能自动化断言“确有视频流、确有音频流、时长合理”。

## 目录结构

```
modules/L3-05-webrtc-record/
├── CMakeLists.txt              # 无 C/C++ 目标：注册 PowerShell 驱动的端到端测试
├── README.md                   # 本文档
├── server/
│   └── record_tool.js          # 零依赖 Node 工具：make-webm / transcode / verify
└── scripts/
    └── record_practice.ps1      # 端到端实验脚本（合成→转码→校验）
```

## 依赖

- **Node.js**（v24 可用）：运行 `server/record_tool.js`，**零第三方依赖**（只用内置 `node:child_process`/`node:fs`/`node:path`），**无需 `npm install`**；
- **FFmpeg / ffprobe**：便携工具链 `.avtoolchain` 提供；脚本通过 `. tools/avtool.ps1` 解析路径，并以环境变量 `AV_FFMPEG` 传给 node；
- 本模块用到 ffmpeg 的 `libvpx-vp9`（WebM 视频）、`libopus`（WebM 音频）、`libx264` + `aac`（MP4 转码）。

## 构建与运行

```powershell
# 单独跑本模块端到端测试（合成 WebM -> 转码 MP4 -> ffprobe 校验）
powershell -NoProfile -File modules/L3-05-webrtc-record/scripts/record_practice.ps1

# 或单独调用 Node 工具（先把工具链 ffmpeg 路径通过 AV_FFMPEG 传进来）
node modules/L3-05-webrtc-record/server/record_tool.js make-webm build/_artifacts/L3-05-webrtc-record/record.webm 2
node modules/L3-05-webrtc-record/server/record_tool.js transcode build/_artifacts/L3-05-webrtc-record/record.webm build/_artifacts/L3-05-webrtc-record/record.mp4
node modules/L3-05-webrtc-record/server/record_tool.js verify   build/_artifacts/L3-05-webrtc-record/record.mp4
```

`record_tool.js` 的子命令与退出码：

| 子命令 | 作用 | 成功输出键 |
|---|---|---|
| `make-webm <out.webm> [seconds]` | 合成 WebM 录制产物（VP9 + Opus） | `OK make-webm ...` |
| `transcode <in.webm> <out.mp4>` | 转码为 MP4 并 `-movflags +faststart` | `OK transcode ...` |
| `verify <file>` | ffprobe 打印流与时长 | `Streams: / Video: / Audio: / Duration:` |

退出码：`0` 成功；`1` 参数/文件错误；`2` ffmpeg/ffprobe 执行失败。ffmpeg 路径取自 `--ffmpeg <path>` 或环境变量 `AV_FFMPEG`，缺省尝试 `ffmpeg`。

## 预期输出（实测）

脚本打印 3 个实验段并断言，最终 `webrtc_record_practice PASS`，产物在 `build/_artifacts/L3-05-webrtc-record/`。

真实运行输出（Windows 10 / Node v24.16.0 / ffmpeg N-129130）：

```
node: ...\node.exe
  版本: v24.16.0
ffmpeg: ...\ffmpeg.exe

== 1) make-webm：合成 WebM 录制产物（VP9 + Opus）==
  OK make-webm out=...\build\_artifacts\L3-05-webrtc-record\record.webm seconds=2 codec=libvpx-vp9/opus

== 2) transcode：webm -> mp4（-movflags +faststart）==
  OK transcode in=...\record.webm out=...\record.mp4 faststart=1 codec=libx264/aac

== 3) verify：ffprobe 校验 mp4 流与时长 ==
  Streams: 2
Video: h264 640x360
Audio: aac 48000Hz 1ch
Duration: 2
    Duration 解析 = 2 s

webrtc_record_practice PASS
产物目录: ...\build\_artifacts\L3-05-webrtc-record
```

实测结果汇总：

| 步骤 | 结果 |
|---|---|
| make-webm | 退出码 0，`record.webm` 生成（VP9 + Opus，640x360@30，2s） |
| transcode | 退出码 0，`record.mp4` 生成（libx264 + aac，`+faststart`） |
| verify（mp4） | `Streams: 2`、`Video: h264 640x360`、`Audio: aac 48000Hz 1ch`、`Duration: 2`（>1s 断言通过） |
| 脚本整体 | `webrtc_record_practice PASS`，退出码 0 |

## 踩坑清单

- **转封装不等于转码**：`-c copy` 换容器最快，但把 VP9 装进 MP4 后不少播放器不认；面向通用播放要显式转码（本工具用 `libx264`+`aac`）；
- **`+faststart` 只在输出 MP4/MOV 时有效**：它靠收尾时移动 `moov` 生效，对 WebM 等容器无意义；漏写会导致网络播放必须整段下载完才起播；
- **WebM 里的 VP9 编码较慢**：`libvpx-vp9` 默认是“慢而好”的档位，合成测试片时应加 `-deadline realtime -cpu-used 5` 提速，否则小片也可能等待过久；
- **录制中断文件缺索引**：`MediaRecorder` 若未走完 `stop()`，WebM 可能没有收尾 cues，时长/拖动异常；用 ffmpeg 重新封装一遍即可重建索引与时长（本工具的 transcode 即隐含该修复）；
- **音频单/多声道**：`sine` 合成源是单声道，转码后 `Audio: ... 1ch` 属正常；若源为立体声要留意 `-ac` 别误改声道；
- **ffprobe 输出解析**：多行文本在 PowerShell 里经 `Invoke-AvNative` 捕获会插入空行，脚本用正则 `Duration:\s*([0-9.]+)` 提取数值，不要按固定行号取值；
- **时长取整**：源恰为 2s 时 `format.duration` 可能输出整 `2`，断言应写“> 1s”这类区间判断，别写“等于 2.000”。

## 实测环境

| 项 | 值 |
|---|---|
| OS | Windows 10 (x64) |
| Node.js | v24.16.0（零第三方依赖，无需 npm install） |
| FFmpeg | N-129130-gcd39c36377-20261119（win64-gpl，含 `libvpx-vp9` / `libopus` / `libx264` / `aac`） |
| WebM 视频编码器 | `libvpx-vp9`（VP9；亦可回退 `libvpx`/VP8） |
| WebM 音频编码器 | `libopus` |
| MP4 转码编码器 | `libx264` + `aac`（`-movflags +faststart`） |
