# L2-10 FFmpeg AVFilter 开发实战（C API 构建滤镜图）

素材依据：`article/`（FFmpeg 滤镜系列）、`av-lab` L1-07（命令行滤镜）

> **状态：脚手架（含代码骨架，默认不参与构建）**
> 本模块需要 FFmpeg **开发库**（含 `libavfilter` 及其依赖）。本仓库便携工具链是
> BtbN win64-gpl **静态发行包**，只含可执行文件、不含开发头/导入库，故本机默认环境无法编译。
> 按“可测优先 + 不可测降级为脚手架”的策略，本模块保留**完整代码骨架**与 CMake 守卫：
> 一旦检测到开发库（或 `-DAV_FFMPEG_DEV=<前缀>`），自动参与构建与测试。

## 目标

把 `-vf "hflip,scale=320:240,format=yuv420p"` 背后的机制用 C API 显式还原，
理解 **滤镜图（FilterGraph）** 这一 FFmpeg 处理音视频的核心抽象：

```
buffer(src) ──► hflip ──► scale ──► format ──► buffersink
   (源)         (中间滤镜节点)                      (汇)
```

对应命令行的 `-vf "<desc>"`：`avfilter_graph_parse_ptr` 把字符串描述实例化成一张图，
数据以帧为单位从源流向汇。

## 核心概念（骨架实现依据）

- **滤镜图三要素**：`AVFilterGraph`（图）、`AVFilterContext`（节点实例）、
  `AVFilterLink`（节点间连线）；解析字符串后由 `avfilter_graph_config` 校验并建立缓冲；
- **buffer / buffersink**：`buffer` 是所有源的入口（需声明 `video_size`/`pix_fmt`/`time_base`），
  `buffersink` 是所有汇的出口；中间滤镜由描述串给出；
- **接入方式**：`avfilter_inout_alloc` 造输入/输出端点，分别命名 `"in"` / `"out"`，
  交给 `avfilter_graph_parse_ptr` 自动接图；
- **拉模式**：`av_buffersrc_add_frame_flags` 推入一帧，`av_buffersink_get_frame` 取出一帧；
  真实场景里在循环中反复推拉即可处理整条流；
- **格式协商**：`format` 滤镜强制统一像素格式；缺它时 `scale` 会自行协商，但下游若固定要求
  YUV420P（如编码器）往往会失败——这也是命令行滤镜里常加 `,format=yuv420p` 的原因。

## 子命令

```
avfilter_demo [width height] [filter_graph]
# 默认：avfilter_demo 640 360 "hflip,scale=320:240,format=yuv420p"
```

退出码：`0` 成功；`1` 参数/环境错误；`2` 运行时错误。

## 依赖

- FFmpeg **开发库**（含 `libavfilter`）。

## 构建与运行

默认环境（无开发库）下，CMake 打印状态并**跳过**构建与测试：

```
[L2-10] 未找到完整 FFmpeg 开发库（含 libavfilter），跳过构建与测试（本模块为脚手架，代码见 src/avfilter_demo.c）
```

配置好开发库后：

```powershell
cmake -S . -B build -DAV_FFMPEG_DEV=C:/ffmpeg-dev
cmake --build build
ctest --test-dir build -R L2-10

powershell -NoProfile -ExecutionPolicy Bypass -File modules/L2-10-avfilter-demo/scripts/avfilter_practice.ps1 build/bin/avfilter_demo.exe
```

## 预期输出（配置开发库后）

```
graph: hflip,scale=320:240,format=yuv420p
in : 640x360 fmt=0
out: 320x240 fmt=0
OK
```

（`fmt=0` 即 `AV_PIX_FMT_YUV420P` 的枚举值。）

## 踩坑清单

- **忘记 `avfilter_graph_config`**：只 parse 不 config，图未建立缓冲与协商，推帧会直接失败；
- **buffer 源参数不完整**：缺 `video_size`/`pix_fmt`/`time_base` 任一，创建 filter 即报错；
- **命名不对齐**：`in`/`out` 两个端点名字必须与描述串里的开口一致，否则 parse 报“missing input/output”；
- **格式不统一**：下游是 YUV420P 编码器时，别忘了链尾 `,format=yuv420p`；
- **老 API 已移除**：`avfilter_register_all()` 在 FFmpeg 6.0 已删除，现代版本滤镜自动注册，写了会编译失败；
- **推拉顺序**：`add_frame` 是推、`get_frame` 是拉；一推一拉，或先 `add` 报 `AVERROR(EAGAIN)` 时再 `get`；
- **内存**：`AVFrame` 归调用方所有，取出的帧用完要 `av_frame_free`/`unref`。

## 实测环境

| 项 | 值 |
|---|---|
| OS | Windows 10 19044 (x64) |
| 编译器 | gcc 16.2.0 (w64devkit 2.11.0) |
| ffmpeg/ffprobe | N-129130 (BtbN win64-gpl，**仅运行包，无开发库**） |
| 状态 | 脚手架：默认环境不可编译，代码骨架随仓库提供 |
