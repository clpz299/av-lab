# L2-11 音视频同步播放器（以音频为主时钟的同步调度内核）

素材依据：`article/009`（音视频同步原理及实现）、`article/029`（音视频同步算法）

## 目标

用一个不依赖 libav 的纯 C 程序，实现播放器的**同步调度内核**：把「以音频为主时钟、把每个视频帧与主时钟比对后决定按时显示 / 等待 / 丢帧」这套判断，从解码与渲染中剥离出来，做成受一份「包列表」文件驱动的可复用组件（即 `-可复用 SDK` 里的同步部件）。它回答的是播放器里最核心的一个问题：**当前这一帧视频，相对音频时钟到底是早了、准时，还是已经太晚该丢。**

## 核心概念（工具实现依据）

- **主时钟与同步源**：常见三种同步源——视频同步到音频、音频同步到视频、音视频同步到系统时钟。播放器普遍采用**音频为主时钟**：音频采样率固定、卡顿极易被人耳察觉，而视频帧间隔本来就是动态的（标称 25fps 也只是「大约每 40ms 一帧」）。本工具固定 `audio_master=1`。
- **主时钟（master clock）**：以音频包的时间戳推进。每读到一个音频包，就把主时钟推进到它的 `pts`；读到视频包时，用当前主时钟作为参照。
- **时间偏差 diff**：`diff = video_pts - master_clock`。`diff > 0` 表示视频还没到点（音频落后），`diff < 0` 表示视频已经过了点（音频领先）。
- **同步阈值**：`diff` 落在 `±threshold`（默认 40ms，约等于一个视频帧间隔）之内即视为同步。这正是 ffplay 的 `compute_target_delay()` 拿 `diff` 与 `sync_threshold` 比较的简化形式。
- **三分类**：
  | 分类 | 条件 | 调度含义 |
  |---|---|---|
  | `on_time` | `|diff| <= threshold` | 正常显示当前帧 |
  | `early` | `diff > threshold` | 视频来得太早，需要**等待**（缩短/拉长显示间隔） |
  | `dropped` | `diff < -threshold` | 视频来得太晚，已经追不上，应**丢帧**追赶 |
- **pts 与 duration**：包列表每行给出 `pts_ms`（该包在时间轴上的起点）与 `duration_ms`（该包占用的时长）。本内核只用到 pts，duration 作为格式占位保留，方便扩展成按主时钟逐包推进。

### 这套内核到真实播放器的映射

| 本工具 | 真实播放器（如 ffplay） |
|---|---|
| 包列表里的一行 `audio/video <pts> <dur>` | `av_read_frame()` 拿到的 AVPacket，`pkt.pts * av_q2d(time_base)` 换算成 ms |
| 主时钟随音频包 pts 推进 | `get_clock(&audclk)`：音频时钟由已播放采样数 + 缓冲区余量推算 |
| `diff = video_pts - clock` | 视频时钟与主时钟之差（`get_clock(&vidclk) - get_master_clock()`） |
| `on_time` | `diff` 在阈值内，按帧时长正常显示 |
| `early` | `diff` 偏正，`compute_target_delay()` 把 delay 拉长（甚至 `2*delay`），等待音频 |
| `dropped` | `diff` 偏负且超阈值，直接丢弃该帧，减少落后 |

换言之，本工具把「解码 → 取 pts → 与主时钟比较 → 分类」中的**比较与分类**这一步抽出来单独做，输入换成离线的时间戳列表，输出换成计数统计。真实播放器把这里的每一步换成对真实音视频帧的操作即可。

## 子命令

```
sync_player compute <packet_list_file> [threshold_ms]
```

输入文件每行一个包，字段以空白分隔：

```
audio <pts_ms> <duration_ms>
video <pts_ms> <duration_ms>
```

- 空行 / 纯空白行会被跳过；
- 第二参数 `threshold_ms` 可选，默认为 `40`。

退出码：`0` 成功；`1` 参数 / 文件错误；`2` 存在畸形行（类型不是 `audio`/`video`，或缺字段、字段非整数）。

## 依赖

- 便携工具链（gcc + ffmpeg/ffprobe），见 `av-lab/` 仓库根 README；
- 本工具为纯 C 单文件，运行 `compute` **不需要 ffmpeg**；测试时由 `scripts/sync_practice.ps1` 用 ffmpeg 自产真实音视频片并调用 ffprobe 取时间戳。

## 构建与运行

```powershell
powershell -NoProfile -File tools/build.ps1

# 单独跑本模块测试
powershell -NoProfile -ExecutionPolicy Bypass -File modules/L2-11-mini-player/scripts/sync_practice.ps1 build/bin/sync_player.exe
```

手工调用示例（包列表可自行构造）：

```powershell
build/bin/sync_player.exe compute out/packet_list.txt
build/bin/sync_player.exe compute out/packet_list.txt 20
```

## 预期输出（实测）

`scripts/sync_practice.ps1` 依次执行：

1. **ffmpeg 自产素材**：`testsrc2=size=320x240:rate=25:duration=2` + `sine=frequency=440:duration=2`，`libx264`/`aac`，`-shortest` 产出 `src.mp4`；
2. **ffprobe 取时间戳**：视频 `-select_streams v -show_entries frame=pts_time -of csv=p=0`，音频 `-select_streams a -show_entries packet=pts_time -of csv=p=0`；秒 → 毫秒取整；
3. **合成 `packet_list.txt`**：视频包给 40ms、音频包给 23ms 的时长，把音视频包**按 pts 归并交织**成一份列表；
4. **`sync_player compute`**：分类统计；
5. **断言**：`packets>0`、`video>=40`、`audio>0`、`on_time>0`、`on_time+early+dropped==video`、`threshold_ms==40`、`audio_master=1`。

实测脚本输出：

```
== 0) 生成真实音视频素材（320x240@25 + 440Hz sine，2s）==
    MP4 大小: 88028 B
== 1) ffprobe 列出视频帧/音频包 pts_time ==
    视频帧数: 50 / 音频包数: 88
== 2) 合成 packet_list.txt（按 pts 交织，video=40ms / audio=23ms）==
    包总数: 138 -> .../build/_artifacts/L2-11-mini-player/packet_list.txt
== 3) sync_player compute 同步分类 ==
  $ sync_player compute .../build/_artifacts/L2-11-mini-player/packet_list.txt
    SYNC: packets=138 audio=88 video=50 on_time=50 early=0 dropped=0 threshold_ms=40
    SYNC: audio_master=1 first_pts_ms=-23 last_pts_ms=1997
sync_practice PASS
产物目录: .../build/_artifacts/L2-11-mini-player
```

`sync_player` 的两行 stdout（英文键，便于脚本匹配）：

```
SYNC: packets=138 audio=88 video=50 on_time=50 early=0 dropped=0 threshold_ms=40
SYNC: audio_master=1 first_pts_ms=-23 last_pts_ms=1997
```

要点解读：

- `video=50`：2s @ 25fps 恰为 50 帧；`audio=88`：2s 的 AAC 包（每包 1024 采样 @ 44.1kHz ≈ 23.2ms）；
- `on_time=50 early=0 dropped=0`：音视频本身就对齐，且阈值 40ms 覆盖了音频包间隔抖动，故全部判为「准时」；
- `first_pts_ms=-23`：AAC 编码器有 priming/padding，首个音频包的 pts 略小于 0（实测约 -23ms），这是真实编码器行为而非错误；
- `last_pts_ms=1997`：最后包的 pts 约为 2s 减一帧。

## 踩坑清单

- **首个音频 pts 可能为负**：AAC 有编码器延时，`ffprobe` 报出的首包 `pts_time` 约为 `-0.023`；解析时不要默认使用无符号整数，正则/解析都要允许 `-` 号。
- **主时钟推进时机**：主时钟应在「读到音频包时」推进到该包 pts；若先读完所有音频再处理视频，主时钟会停在末尾，所有视频都会被误判为 `dropped`，`on_time` 变 0。
- **交织顺序很关键**：本实验必须把音视频包**按 pts 归并**后再喂给工具；若图省事「先写全部 audio、再写全部 video」，视频相对主时钟就全是「迟到」，结果失真。
- **阈值不能照搬**：40ms 约等于一个视频帧间隔，是 ffplay 一类的经验值；帧率、网络抖动不同时应调整，否则要么频繁等待要么频繁丢帧。
- **`duration` 目前不参与判定**：本内核只用 pts 定位；真实播放器还要用帧时长来算显示延时，扩展时别忘了把 duration 一并推进主时钟。
- **畸形行要定位到行号**：解析失败返回退出码 `2` 并打印行号，便于排查是素材抽取环节还是列表拼接环节出错。
- **PowerShell 脚本需 UTF-8 BOM**：脚本含中文，`powershell` 5.1 默认按 ANSI 读文件，缺 BOM 会整段解析报错；本仓库脚本一律存为 **UTF-8 with BOM**。

## 实测环境

| 项 | 值 |
|---|---|
| OS | Windows 10 19044 (x64) |
| 编译器 | gcc 16.2.0 (w64devkit 2.11.0) |
| ffmpeg/ffprobe | N-129130-gcd39c36377-20261119 (win64-gpl) |
| 运行方式 | `powershell -NoProfile -ExecutionPolicy Bypass -File modules/L2-11-mini-player/scripts/sync_practice.ps1 build/bin/sync_player.exe` |
