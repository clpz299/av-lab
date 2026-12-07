# L3-08 秒开与低延迟优化专项

素材依据：`article/008`（流媒体协议介绍，HLS/低延迟段）、`case_interview/002`（第 60 题）。

## 目标

回答一个直击体验的问题：**从点击播放到第一帧画面出现，到底卡了多久，又是被哪些参数拖慢的？** 用不依赖任何第三方库的单文件 C 程序 `latency_tool`，把「首帧延迟 / 秒开」拆解成**可量化、可复现**的模型，量化 **首帧延迟** 与 **启动缓冲参数**（`probesize`、`analyzeduration`、HLS 分片时长、GOP）之间的关系，并演示一组「低延迟参数」相对「默认参数」能把首帧延迟压低多少。它同时给出**稳态延迟**（播放过程中持续存在的延迟），让你看清「秒开」和「低延迟播放」是两件事、要分别治理。

> ⚠️ 重要声明：本工具**不做真实网络/编解码测量**，而是用一套写清楚假设的**确定性算术模型**来量化各参数的影响。模型自洽、可复现，用于理解参数间的因果与量级，而非替代真实压测。

## 核心概念（工具实现依据）

- **秒开 = 首帧延迟**：从起播指令发出到第一帧上屏的时间。它由「拉流/分析 → 缓冲到可播 → 解码首帧」几段串起来，任一环变长都会拖慢秒开。
- **启动缓冲参数**：`probesize`（解复用器探测缓冲上限，字节）与 `analyzeduration`（探测时长上限，微秒）决定了**为了分析流要先读多少数据**。默认值很大（`probesize` 5000KB、`analyzeduration` 5s），秒开被显著拉长；调小能加速起播，代价是流信息分析不足可能误判。
- **分片时长（segment）**：HLS 起播必须先完整拿到至少一个分片，分片越长，首帧越晚；分片时长同时也决定**稳态延迟**的下限。
- **GOP（关键帧间隔）**：只有关键帧才能作为解码起点，起播需对齐到最近的关键帧；GOP 越大，可起播的「落脚点」越稀疏，起播缓冲的最短媒体时长也越大。
- **稳态延迟**：进入播放后持续存在的端到端时延，主要来自播放器 buffer 里积压的分片（本模型取 3 个分片）加上编码/打包延迟，与首帧延迟相互独立。
- **低延迟优化**：把分片时长、GOP、`probesize`、`analyzeduration` 一起调小，形成一套「低延迟参数组」，是直播/连麦场景秒开与低延迟的常见做法。

### 模型假设（确定性、可复现）

工具用下列**固定公式**（常数见 `src/latency_tool.c` 顶部宏定义）计算：

```
首帧延迟(ms) = PlaylistMs + AnalyzeMs + BufferFetchMs + DecodeSetupMs

  PlaylistMs    = 100                                          # 拉取/解析 m3u8 的固定开销
  AnalyzeMs     = min(analyzeduration, readMs)                 # 探测阶段耗时，受两因素取小
  readMs        = probesize(KB) * 8 / BITRATE_KBPS * 1000      # 读满 probesize 所需时间
  BufferFetchMs = max(segment, gop / fps) * BITRATE_KBPS / DOWNLINK_KBPS * 1000
                                                              # 起播需缓冲的最短媒体时长换算的下载耗时
  DecodeSetupMs = 150                                          # 解码器初始化 + 首帧解码固定开销

稳态延迟(ms)   = LIVE_BUFFER_SEGS * segment * 1000 + LIVE_ENCODE_MS
                                                              # 3 个分片缓冲 + 100ms 编码/打包延迟
```

常数：`BITRATE_KBPS = 2000`（流码率）、`DOWNLINK_KBPS = 8000`（下行带宽 = 4x 实时）、`LIVE_BUFFER_SEGS = 3`、`LIVE_ENCODE_MS = 100`。

模型要点：

- **两处取 min / max 体现「木桶效应」**：`AnalyzeMs` 同时受 `analyzeduration` 与「读满 `probesize` 的时间」约束，谁小听谁的；`BufferFetchMs` 取「一个分片」与「一个 GOP」中更大者，谁大听谁的。
- **调小低延迟参数必然降低首帧延迟**：`probesize`↓ → `readMs`↓ → `AnalyzeMs`↓；`segment`↓、`gop`↓ → `BufferFetchMs`↓；三者叠加即得显著的降幅。
- **稳态延迟只随分片时长线性变化**，与探测参数无关——秒开优化不等于稳态低延迟优化。

## 子命令

```
latency_tool startup --segment <秒> --gop <帧> --fps <帧率> --probesize <KB> --analyzeduration <ms>
latency_tool optimize
```

- `startup`：按给定参数计算并打印首帧延迟、稳态延迟及各分项（键值均为英文 ASCII）；
- `optimize`：固定 `fps=25`，用「默认参数组」与「低延迟参数组」各算一遍首帧延迟，打印对比与降幅百分比，末行输出 `PASS` / `FAIL`。

两组参数：

| 组 | segment(s) | gop(帧) | probesize(KB) | analyzeduration(ms) |
|---|---|---|---|---|
| 默认 | 4 | 50 | 5000 | 5000 |
| 低延迟 | 1 | 25 | 32 | 200 |

退出码：`0` 成功；`1` 参数错误（子命令未知、参数缺失或取值非正数）；`2` `optimize` 未产生正向收益（打印 `FAIL`）。

## 依赖

- 便携工具链（gcc + ffmpeg/ffprobe），见仓库根 README；
- 本工具为纯 C 单文件，运行**不需要 ffmpeg**（仅链接数学库 `m`）；测试时由 `scripts/lowlatency_practice.ps1` 用 ffmpeg 自产素材。

## 构建与运行

```powershell
powershell -NoProfile -File tools/build.ps1

# 单独跑本模块测试
powershell -NoProfile -ExecutionPolicy Bypass -File modules/L3-08-lowlatency-lab/scripts/lowlatency_practice.ps1 build/bin/latency_tool.exe
```

手工调用示例：

```powershell
build/bin/latency_tool.exe startup --segment 4 --gop 50 --fps 25 --probesize 5000 --analyzeduration 5000
build/bin/latency_tool.exe optimize
```

## 预期输出（实测）

`scripts/lowlatency_practice.ps1` 依次执行：ffmpeg 自产 8s/25fps 素材 -> 切 1s 分片 HLS -> `ffprobe` 交叉核对分片时长≈1s、关键帧间隔≈1s -> `latency_tool startup` 量化默认组 -> `latency_tool optimize` 对比，全部通过后打印 `lowlatency_practice PASS`。

`latency_tool startup --segment 4 --gop 50 --fps 25 --probesize 5000 --analyzeduration 5000` 的实测 stdout：

```
SegmentSec: 4.000
Gop: 50
Fps: 25.000
ProbesizeKB: 5000
AnalyzedurationMs: 5000
---
PlaylistMs: 100.0
AnalyzeMs: 5000.0
BufferFetchMs: 1000.0
DecodeSetupMs: 150.0
FirstFrameMs: 6250.0
SteadyLatencyMs: 12100.0
```

`latency_tool optimize` 的实测 stdout：

```
DefaultSegmentSec: 4.000
DefaultGop: 50
DefaultFps: 25.000
DefaultProbesizeKB: 5000
DefaultAnalyzedurationMs: 5000
DefaultFirstFrameMs: 6250.0
LowLatencySegmentSec: 1.000
LowLatencyGop: 25
LowLatencyFps: 25.000
LowLatencyProbesizeKB: 32
LowLatencyAnalyzedurationMs: 200
LowLatencyFirstFrameMs: 628.0
ReductionMs: 5622.0
ReductionPct: 90.0
PASS
```

要点解读：

- 默认组 `FirstFrameMs: 6250` = 100（playlist）+ 5000（探测，被 `analyzeduration` 顶住）+ 1000（缓冲 max(4s, 50/25=2s)=4s 分片）+ 150（解码）；
- 低延迟组 `FirstFrameMs: 628` = 100 + 128（`probesize` 32KB 换算 `readMs≈128ms`，取 min 后 128）+ 250（缓冲 max(1s, 1s)）+ 150；
- `ReductionPct: 90.0`：低延迟参数组把首帧延迟压到约 1/10；
- 低延迟组的 `segment=1`、`gop=25 @ 25fps` 正是脚本实产 HLS 的参数，`ffprobe` 交叉核对分片时长≈1s、关键帧间隔≈1s，与模型假设对齐。

## 踩坑清单

- **模型不是测量**：本工具输出的是**确定性公式的结果**，用于理解参数因果；真实延迟受网络抖动、编解码器、播放器实现影响，须以真机压测为准；
- **`analyzeduration` 与 `probesize` 是「取小」关系**：只调小其中一个，另一个仍可能顶住 `AnalyzeMs`——秒开优化要两个一起调小；
- **分片时长有下限**：HLS 分片必须关键帧对齐，分片时长不能小于 GOP；把 `segment` 调到比 `gop/fps` 还小不会让 `BufferFetchMs` 继续下降（被 GOP 顶住）；
- **秒开 ≠ 稳态低延迟**：`optimize` 只优化首帧延迟；稳态延迟由播放器缓冲深度与分片时长决定，需单独治理（如更低延迟协议）；
- **`probesize` 调太小有风险**：真实场景下探测数据不足会导致流信息缺失、起播失败或误判码率，低延迟需在「起播速度」与「分析可靠性」间权衡；
- **HLS 切片受 GOP 约束**：`-hls_time 1` 只有在关键帧间隔 ≤ 1s 时才生效，需 `-g 25 -keyint_min 25 -sc_threshold 0`（25fps 下每 1s 一个 IDR），否则 `-hls_time` 形同失效、只切出 1 段；
- **PowerShell 脚本需 UTF-8 BOM**：脚本含中文，PowerShell 5.1 默认按 ANSI 读文件，缺 BOM 会整段解析报错；本仓库脚本一律存为 **UTF-8 with BOM**；
- **原生多行输出会被插空行**：`Invoke-AvNative` 在 PS 5.1 下捕获原生多行输出时行间会混入空行，提取数字务必用正则 `-match`，不要逐行精确匹配。

## 实测环境

| 项 | 值 |
|---|---|
| OS | Windows 10 19044 (x64) |
| 编译器 | gcc 16.2.0 (w64devkit 2.11.0) |
| ffmpeg/ffprobe | N-129130 (BtbN win64-gpl) |
