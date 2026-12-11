# L3-11 跨平台播放器内核（FFmpeg + OpenGL ES）

素材依据：`article/009`（音视频同步原理及实现）、`article/029`（音视频同步算法）

> **状态**：本模块采用**双层结构**。
> - **(A) 可测内核** `player_core`（`src/player_core.c`）：**已实现**，默认参与构建与测试，零第三方依赖。
> - **(B) 平台 / 渲染脚手架** `platform/*.c`（FFmpeg 解码接入 + OpenGL ES 渲染）：**状态：脚手架（含代码骨架，默认不参与构建）**。本机不具备 FFmpeg 开发库与 EGL/GLESv2，CMakeLists 用守卫模式探测依赖，缺失时提示并跳过编译，不因缺依赖导致 configure 失败。

## 目标

把 L2-11「音视频同步播放器」升级为**可复用的跨平台播放器内核**：把播放器里与「解码器 / 渲染后端」无关的三块核心逻辑——**有界帧队列（缓冲与背压）**、**基于 PTS 的主时钟与 A/V 同步**、**播放状态机**——抽象成一个**与 FFmpeg / OpenGL ES 完全解耦**的纯 C 内核，使它可以脱离真实解码 / 渲染后端独立做确定性单测。解码器与渲染器被抽象为**函数指针回调**（`pc_backend_t`），真实实现（FFmpeg 解码 + EGL/GLES 渲染）落在 `platform/` 脚手架里。它回答的是：**给定帧率与音视频时钟漂移，内核会等待多少帧、追赶多少帧、丢多少帧，以及状态机是否走得对。**

## 与 L2-11 的关系（本模块的定位）

| 维度 | L2-11 mini-player | L3-11 player-core（本模块） |
|---|---|---|
| 输入 | 一份「包列表」文件（离线时间戳） | 命令行参数（fps / 漂移 ppm / 帧数）+ 回调式后端 |
| 同步 | 单次分类，`compute` 一次性统计 | 逐步推进主时钟的**状态机式**调度（等待/追赶/丢帧） |
| 缓冲 | 无 | **有界帧队列**（feed/dequeue、满时丢最旧） |
| 后端 | 无 | 解码器/渲染器抽象为**函数指针回调**，可插入 FFmpeg/GL |
| 平台 | 无 | FFmpeg 解码 + OpenGL ES 渲染脚手架（守卫模式） |

本模块**不重复** L2-11 的「读包列表分类」功能，重心在**可复用内核抽象 + 有界队列 + 时钟同步状态机**。

## 核心概念（内核实现依据）

- **有界帧队列（ring buffer）**：解码与渲染之间用固定容量的环形队列解耦——解码端 `push`（feed），渲染端 `pop`（dequeue）。队列**满**时丢**最旧**帧以维持有界延迟（丢帧策略，累计 `drops`）；**空**时 `pop` 返回「无帧」，渲染端据此等待或触发 EOS。
- **主时钟（master clock）**：以音频为主时钟。视频帧按 `diff = video_pts - master_clock` 与阈值比较，决定调度动作。
- **A/V 同步决策**（`threshold` 默认 40ms，`catchup = 2 * threshold`）：

  | 决策 | 条件 | 含义 |
  |---|---|---|
  | `ONTIME` | `|diff| <= threshold` | 准时，直接显示并把主时钟推进到该帧 PTS |
  | `WAITED` | `diff > threshold` | 视频太早，**等待**音频时钟追上（累计等待时长） |
  | `ADVANCED` | `-catchup <= diff < -threshold` | 略晚，**追赶**：立即显示、不再等待 |
  | `DROPPED` | `diff < -catchup` | 太晚，**丢帧**追赶 |

- **漂移模型（确定性）**：`audio_ppm` / `video_ppm` 分别给音频时钟与视频 PTS 加上 `ppm/1e6` 的速率偏移。视频 PTS 按 `i * (1000/fps) * (1 + video_ppm/1e6)` 生成；主时钟由墙钟折算 `master = real_time * (1 + audio_ppm/1e6)`。
  - **音频时钟快**（`audio_ppm>0`）→ 主时钟跑到视频前面 → `diff` 转负 → 先 `ADVANCED` 再 `DROPPED`；
  - **视频 PTS 快**（`video_ppm>0`）→ `diff` 转正 → 周期性 `WAITED`；
  - **零漂移** → 全程 `ONTIME`。
- **播放状态机**：`IDLE → BUFFERING → PLAYING ↔ PAUSED → EOS`，含**转移合法性**（如 `IDLE→PLAYING` 非法、`EOS→PLAYING` 非法、`EOS→IDLE` 允许复位重播）。
- **EOS 判定**：数据源结束（解码回调返回 EOF）**且**有界队列排空后，状态机转入 `EOS`。

### 抽象到真实播放器的映射

| 本内核 | 真实跨平台播放器 |
|---|---|
| `pc_backend_t.decode` 回调 | FFmpeg `avcodec_send_packet` / `avcodec_receive_frame`（见 `platform/ffmpeg_decoder_stub.c`） |
| `pc_backend_t.render` 回调 | OpenGL ES 上传 YUV 纹理 + 着色器 YUV→RGB + `eglSwapBuffers`（见 `platform/gl_renderer_stub.c`） |
| 有界帧队列 | 解码线程与渲染线程之间的帧缓冲 / 背压队列 |
| 主时钟 + 同步决策 | ffplay 的 `get_master_clock()` + `compute_target_delay()` |
| 状态机 + EOS | 播放器 UI 状态与播放结束回调 |

## 子命令

```
player_core selftest
player_core sync --fps <n> --audio-ppm <n> --video-ppm <n> --frames <n> [--threshold <ms>]
```

- `selftest`：内置确定性断言，覆盖 queue/sync/state/pipeline 四项，全部通过打印 `PASS`；
- `sync`：打印同步决策统计，键值均为英文 ASCII（`Frames`/`OnTime`/`Waited`/`Advanced`/`Dropped`/`WaitMs`/`FinalClockMs`）；
- `--key value` 与 `--key=value` 两种写法均支持；`--threshold` 可选，默认 `40`。

退出码：`0` 成功；`1` 参数 / 用法错误；`2` 自检失败。

## 目录结构

```
modules/L3-11-player-core/
├── CMakeLists.txt                      # 内核默认构建 + 脚手架守卫
├── README.md
├── src/player_core.c                   # (A) 可测内核（已实现）
├── platform/
│   ├── ffmpeg_decoder_stub.c           # (B) 脚手架：FFmpeg 解码接入骨架
│   └── gl_renderer_stub.c              # (B) 脚手架：OpenGL ES 渲染骨架
└── scripts/player_core_practice.ps1    # 端到端验证脚本
```

## 依赖

- **可测内核**：仅需便携工具链（gcc），运行 `selftest` / `sync` **不需要 ffmpeg**；
- **平台脚手架**：需要 FFmpeg 开发库（libavcodec/libavformat/libavutil 开发头 + 导入库）与 EGL/GLESv2。本仓库便携工具链（BtbN win64-gpl 静态包）只含可执行文件，故脚手架默认不参与构建。

## 构建与运行

本模块已注册为 `add_executable(player_core)` + `add_test(L3-11.player_core_practice)`，并在顶层 `CMakeLists.txt` 通过 `add_subdirectory(modules/L3-11-player-core)` 注册；既可通过 `tools/build.ps1` 全量构建，也可按下述方式独立编译自测：

```powershell
# 独立编译内核
. .\tools\avtool.ps1
& $AvTool.Gcc -O2 -std=c11 -Wall -Wextra -o $env:TEMP\player_core.exe modules\L3-11-player-core\src\player_core.c -lm

# 手动跑内核
$env:TEMP\player_core.exe selftest
$env:TEMP\player_core.exe sync --fps 25 --audio-ppm 50000 --video-ppm 0 --frames 200

# 端到端验证脚本
powershell -NoProfile -ExecutionPolicy Bypass -File modules/L3-11-player-core/scripts/player_core_practice.ps1 $env:TEMP\player_core.exe
```

## 预期输出（实测）

`scripts/player_core_practice.ps1` 依次执行：`selftest` 自检 -> 三个 `sync` 场景（零漂移 / 视频超前 / 音频超前）-> 断言决策统计与守恒关系，全部通过后打印 `player_core_practice PASS`。

`player_core selftest` 实测 stdout：

```
queue: PASS
sync: PASS
state: PASS
pipeline: PASS
PASS
```

`player_core sync` 三个场景实测 stdout（关键行）：

```
# 场景 A：零漂移（全部准时）
sync: fps=25 audio_ppm=0 video_ppm=0 frames=100 threshold_ms=40 catchup_ms=80
Frames: 100
OnTime: 100
Waited: 0
Advanced: 0
Dropped: 0

# 场景 B：视频超前（出现等待）
sync: fps=25 audio_ppm=0 video_ppm=50000 frames=200 threshold_ms=40 catchup_ms=80
OnTime: 191
Waited: 9
Advanced: 0
Dropped: 0
WaitMs: 378.0

# 场景 C：音频超前（出现追赶与丢帧）
sync: fps=25 audio_ppm=50000 video_ppm=0 frames=200 threshold_ms=40 catchup_ms=80
OnTime: 21
Waited: 0
Advanced: 20
Dropped: 159
```

要点解读：

- **场景 A**：音视频时钟同步推进，每帧 `diff≈0`，100 帧全部 `OnTime`；
- **场景 B**：视频 PTS 每帧比主时钟快约 `fi*Δ = 40ms * 5% = 2ms`，`diff` 线性增长，超过 40ms 阈值后触发一次 `WAITED`（等待主时钟追上），随后重新累积，200 帧内共等待 9 次；
- **场景 C**：音频时钟每帧比视频 PTS 快约 2ms，`diff` 转负：先在 `[-80,-40]` 区间 `ADVANCED`（20 帧），越过 `-80ms` 后 `DROPPED`（159 帧）；
- 三个场景均满足守恒关系 `OnTime + Waited + Advanced + Dropped == Frames`。

## 平台 / 渲染脚手架状态说明

- **状态：脚手架（含代码骨架，默认不参与构建）**；
- `platform/ffmpeg_decoder_stub.c`：给出 `avformat_open_input` → `avcodec_send_packet`/`avcodec_receive_frame` 的解码接入骨架与注释，未接真实调用；
- `platform/gl_renderer_stub.c`：给出 EGL 上下文创建 → YUV 纹理上传 → YUV→RGB 着色器 → `eglSwapBuffers` 的渲染接入骨架与注释，未接真实调用；
- 两文件主体包在 `#if defined(PLAYER_CORE_BACKEND_ENABLED)` 中；只有 CMake `find_path`/`find_library` 同时找到 FFmpeg 开发库与 EGL/GLESv2 时，才定义该宏并编入可选静态库 `player_core_backend`；
- 依赖缺失时 CMake 输出：`[L3-11] 未找到 FFmpeg 开发库/EGL，渲染后端为脚手架（见 platform/）`，并跳过，不影响内核构建与测试。

## 踩坑清单

- **内核必须与后端解耦**：时钟、队列、状态机都只依赖 `pc_frame_t` / 回调指针，不 `#include` 任何 FFmpeg/GL 头，否则内核无法脱离真实依赖做单测；
- **有界队列要定死“满”的策略**：本内核选“丢最旧”以约束延迟；若改成“丢最新/阻塞”，行为与断言都要随之调整；
- **丢帧不是冻结时间**：`sync` 模型里丢帧后墙钟仍按帧间隔推进（`real += fi`），否则主时钟会被“冻住”，统计会失真；
- **`ADVANCED` 与 `WAITED` 方向相反**：`diff>threshold` 是视频太早（等待），`diff<-threshold` 才是太晚（追赶/丢帧）；阈值符号写反会让整张统计表反转；
- **状态转移要显式合法化**：`IDLE→PLAYING` 跳过缓冲、`EOS→PLAYING` 从结束态直接播放都应判非法；若只用一个 `state=` 赋值不校验，状态机会“跑飞”；
- **EOS 是“源结束 + 队列排空”两个条件的合取**：只看源 EOF 会漏掉队列里还没渲染的帧，导致提前判尾；
- **PowerShell 锚点匹配踩 `\r\n`**：`(?m)^name: PASS$` 在 Windows 原生多行输出上会因行尾 `\r` 而失配，判定整行请用 `-split` 后 `-contains`，或把正则写成 `\r?$`；
- **PowerShell 双引号里 `"$name:"` 会被当成驱动器**：`"$name: PASS"` 会报 `InvalidVariableReferenceWithDrive`，须写成 `"${name}: PASS"`；
- **PowerShell 脚本需 UTF-8 BOM**：脚本含中文，PowerShell 5.1 默认按 ANSI 读文件，缺 BOM 会整段解析报错；本仓库脚本一律存为 **UTF-8 with BOM**。

## 已知限制

- **(A) 内核**：`sync` 是**确定性简化模型**，用 ppm 线性漂移代替真实音频采样/缓冲余量推算，不做真实线程与 sleeps；用于验证调度决策的正确性而非真实计时；
- **(B) 脚手架**：FFmpeg 解码与 OpenGL ES 渲染**均未接真实调用**，仅在注释中给出接入要点；本机无法编译验证该部分；
- 音频侧未建模重采样、抖动缓冲（jitter buffer）与音频丢包隐藏，这些在真实内核中还需补齐。

## 实测环境

| 项 | 值 |
|---|---|
| OS | Windows 10 19044 (x64) |
| 编译器 | gcc 16.2.0 (w64devkit 2.11.0) |
| 运行方式 | `powershell -NoProfile -ExecutionPolicy Bypass -File modules/L3-11-player-core/scripts/player_core_practice.ps1 $env:TEMP\player_core.exe` |
