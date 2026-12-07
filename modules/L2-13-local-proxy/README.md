# L2-13 边下边播（本地代理 + 分片缓存）

素材依据：`article/008`（流媒体协议介绍，HLS 段）

## 目标

用不依赖任何第三方库的单文件 C 程序，解析 HLS 的 media playlist（.m3u8），把播放器「边下边播」时最核心的**分片预取 + 有界缓存淘汰**调度逻辑抽出来，做成受一份播放列表驱动的确定性模拟器：输出每个分片是命中缓存（HIT）还是需要临时拉取（MISS）、缓存淘汰了多少次、命中率是多少。它回答的是：**给定分片数与缓存容量，播放过程中播放器会不会卡、缓存要换出多少次。**

## 核心概念（工具实现依据）

- **HLS = 播放列表 + 分片**：以 `#EXTM3U` 开头的 m3u8 是索引，`#EXT-X-TARGETDURATION` 给出（最大）分片时长，每条 `#EXTINF:<dur>,` 后面紧跟一行分片 URI；播放器顺序下载这些 `.ts` 分片并播放。
- **边下边播（本地代理）**：播放器（或其本地代理）不预先下载整段视频，而是**边播放边向前预取**若干分片，用一个**有界缓存 / 缓冲窗口**存放它们；播放到某分片时若已在缓存则直接播（HIT），否则要先下载才播（MISS，表现为卡顿）。
- **有界缓存 + 淘汰**：缓存只能同时驻留 `capacity` 个分片；为给新预取的分片腾位置，必须**淘汰最先进缓存的分片**，淘汰一次计 `Evictions++`。
- **预取窗口 = 容量**：本模型让播放位置前方始终维持 `capacity` 个已驻留分片——起播前先预取前 `capacity` 个；每播完第 `i` 个，就预取第 `i+capacity` 个并淘汰一个。于是「预取领先量」恰等于「容量」，构成一段理想流水线。
- **命中率**：`HitRatio = Hits / N`，衡量缓存策略的有效性；且 `Hits + Misses` 恒等于分片总数 `N`（每个分片恰好被判定一次）。

### 调度模型（确定性）

1. 缓存容量 = `capacity`（最大同时驻留的分片数），初始为空；
2. 起播前预取前 `capacity` 个分片（不足则取全部）；
3. 对每个待播分片 `i`（0..N-1）：若已在缓存中记 `HIT`，否则记 `MISS` 并立即获取它；
4. 播完第 `i` 个后，预取第 `i+capacity` 个分片（若存在），并淘汰缓存中最早的分片以维持容量上限，淘汰一次 `Evictions++`；
5. 统计 `Hits` / `Misses`，且 `Hits + Misses == N`。

> 说明：在「预取领先量 = 容量」的理想模型下，待播分片总能提前驻留，故正常情形 `Hits=N`、`Misses=0`（`HitRatio=1.000`）。`MISS` 分支用于容纳真实网络下的下载延迟 / 失败——只有预取追不上播放进度时，播放器才需要停下临时拉取。

## 子命令

```
seg_cache <media.m3u8> [cache_capacity]
```

- 解析 `#EXT-X-TARGETDURATION`、每条 `#EXTINF` 及其紧随的分片 URI；
- 其它标签（`#EXT-X-ENDLIST` / `#EXT-X-VERSION` / `#EXT-X-MEDIA-SEQUENCE` …）一律忽略；
- 第二参数 `cache_capacity` 可选，默认 `2`。

退出码：`0` 成功；`1` 参数 / 文件错误（参数个数不对、容量非法、打不开文件）；`2` 播放列表非法（首行非 `#EXTM3U` 或没有任何分片）。

## 依赖

- 便携工具链（gcc + ffmpeg），见仓库根 README；
- 本工具为纯 C 单文件，运行 **不需要 ffmpeg**；测试时由 `scripts/seg_cache_practice.ps1` 用 ffmpeg 自产 HLS 素材。

## 构建与运行

```powershell
powershell -NoProfile -File tools/build.ps1

# 单独跑本模块测试
powershell -NoProfile -ExecutionPolicy Bypass -File modules/L2-13-local-proxy/scripts/seg_cache_practice.ps1 build/bin/seg_cache.exe
```

手工调用示例：

```powershell
build/bin/seg_cache.exe build/_artifacts/L2-13-local-proxy/index.m3u8
build/bin/seg_cache.exe build/_artifacts/L2-13-local-proxy/index.m3u8 4
```

## 预期输出（实测）

`scripts/seg_cache_practice.ps1` 依次执行：生成 4s / 1 秒一片的 HLS -> 统计 `.ts` 分片数 -> `seg_cache`（容量 2）-> 断言 `Segments == ts数`、`Hits + Misses == Segments`、`Evictions` 为整数、容量 2 复跑存在命中，最后打印 `seg_cache_practice PASS`。

`seg_cache` 对 4 分片 / 容量 2 的实测 stdout：

```
Playlist: build/_artifacts/L2-13-local-proxy/index.m3u8
Segments: 4
TargetDuration: 1
TotalDuration: 4.000
Capacity: 2
---
Seg#0 seg_000.ts dur=1.000 HIT
Seg#1 seg_001.ts dur=1.000 HIT
Seg#2 seg_002.ts dur=1.000 HIT
Seg#3 seg_003.ts dur=1.000 HIT
Evictions: 2
Hits: 4
Misses: 0
HitRatio: 1.000
OK
```

要点解读：

- `Segments: 4`：4s / 1 秒一片，恰切成 4 个分片；
- `Evictions: 2`：容量 2 时，播完 `Seg#0`、`Seg#1` 各触发一次「预取 `i+2` 并淘汰最早」，共 2 次；
- `Hits: 4 Misses: 0`：预取领先量等于容量，4 个分片全部提前驻留，全程无卡顿；
- `HitRatio: 1.000`：命中率 = 4 / 4。

## 踩坑清单

- **`-hls_time` 受 GOP 约束**：`libx264` 默认 GOP 远大于 1s，`-hls_time 1` 会被关键帧约束而失效——4s 素材只能切出 **1 段**；要得到 1 秒一片必须固定关键帧间隔（`-g 25 -keyint_min 25 -sc_threshold 0`，25fps 下即每 1s 一个 IDR）。
- **首行必须是 `#EXTM3U`**：否则直接判为非法播放列表（退出码 2）；本工具只认首个非空行以 `#EXTM3U` 开头。
- **`#EXTINF` 与 URI 成对**：时长标签的**下一行非 `#` 行**才是分片 URI；只统计「`#EXTINF` 后紧跟的 URI」，避免把别的裸行误当分片。
- **忽略标签别解析错**：`#EXT-X-ENDLIST` / `#EXT-X-VERSION` / `#EXT-X-MEDIA-SEQUENCE` 等对调度无影响，忽略即可；但它们同样以 `#` 开头，不能当作 URI。
- **行尾换行兼容**：m3u8 可能用 `\n` 或 `\r\n`，解析前要统一去掉行尾 `\r`，否则 URI 末尾会带上不可见字符。
- **容量与分片数的关系**：容量 ≥ 分片数时不发生淘汰（`Evictions=0`）；容量越小淘汰越多，但本模型下命中率不变（预取总能追上）。
- **PowerShell 脚本需 UTF-8 BOM**：脚本含中文，PowerShell 5.1 默认按 ANSI 读文件，缺 BOM 会整段解析报错；本仓库脚本一律存为 **UTF-8 with BOM**。
- **原生多行输出会被插空行**：`Invoke-AvNative` 在 PS 5.1 下捕获原生多行输出时行间会混入空行，提取数字务必用正则 `-match`，不要逐行精确匹配。

## 实测环境

| 项 | 值 |
|---|---|
| OS | Windows 10 19044 (x64) |
| 编译器 | gcc 16.2.0 (w64devkit 2.11.0) |
| ffmpeg | N-129130-gcd39c36377-20261119 (win64-gpl) |
