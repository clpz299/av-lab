# L2-15 视频下载 SDK

素材依据：`article/008`（流媒体协议介绍，HLS/分段传输相关段落）、素材库规划项「L2-15 视频下载 SDK（整视频 + HLS）：分段下载、m3u8 解析与合并、队列」。

## 目标

实现一个**可离线复现**的视频下载核心：把输入文件按固定大小切成 N 个分片，逐片落盘；再次运行时对已存在且大小正确的分片**直接复用（断点续传）**；最后按顺序把分片**拼接**成完整文件，并用 **CRC32** 校验源文件与合并文件是否一致。回答“分片调度是否正确、断点续传是否生效、合并结果是否无损”。

> 设计说明（如实）：本工具聚焦「**分片调度 / 断点续传 / 合并校验**」这三项核心算法，真实网络传输（HTTP Range 分片拉取、m3u8 播放列表解析等）在此以**本地文件随机读**抽象，属**可测优先的降级设计**——把不可控的网络 I/O 换成可复现的本地 I/O，从而零依赖地验证调度与校验逻辑本身。将来把「本地随机读」替换成真实 HTTP 客户端时，本模块的调度骨架（分片切分、续传判定、合并、校验）保持不变。

## 核心概念（工具实现依据）

- **分片（chunk）**：按固定 `chunk_size` 切分，`N = ceil(size / chunk_size)`，最后一片可能小于 `chunk_size`；
- **分片命名**：第 `k` 片落盘为 `<out_dir>/part_%04d.bin`，4 位补零保证字典序与顺序一致，便于“按文件名顺序合并”；
- **断点续传判定**：下载前检查目标分片文件**是否存在且大小正好等于该片应有字节数**；满足则记 `RESUMED` 并跳过写入，否则读取源文件对应区间写入，记 `DOWNLOADED`；
- **合并（merge）**：按分片顺序把 `part_0000.bin`… 依次追加写入 `<out_dir>/merged.bin`；
- **CRC32（CRC-32/ISO-HDLC）**：多项式 `0xEDB88320`（反射形式），初值 `0xFFFFFFFF`，逐字节 `crc = table[(crc ^ b) & 0xff] ^ (crc >> 8)`，结束时 `^ 0xFFFFFFFF` 取反；本工具用它做“源文件 vs 合并文件”的完整性比对；
- **随机读定位**：分片 `k` 从源文件偏移 `k * chunk_size` 起读 `want` 字节，等价于真实下载中的「按字节区间请求」（HTTP `Range: bytes=start-end`）。

## 子命令

本工具为单一入口、无子命令：

```
downloader <input_file> <out_dir> [chunk_size]
```

- `chunk_size` 默认 `65536` 字节，必须为正整数；
- 分片写入 `<out_dir>/part_%04d.bin`，合并结果写入 `<out_dir>/merged.bin`。

stdout 键名（英文 ASCII）：

```
Input: <路径>
InputSize: <字节>
ChunkSize: <字节>
Chunks: <N>
---
Chunk#0 bytes=65536 part=part_0000.bin DOWNLOADED
Chunk#1 ...
...
Merged: <out_dir>/merged.bin
MergedSize: <字节>
CRC32: <8位十六进制小写>
CRC32Match: yes|no
OK
```

退出码：`0` 成功且 CRC 一致；`1` 参数 / 文件错误（参数不对、打不开输入、无法创建目录 / 文件）；`2` 校验失败（`CRC32Match: no` 时的兜底）。

## 依赖

- 便携工具链（gcc），见 `av-lab/` 仓库根 README；本模块为纯 C 单文件工具，**不依赖第三方库**，也不依赖真实网络；
- 目录创建使用 Windows API `CreateDirectoryA`（`<windows.h>`），仅面向 Windows 环境；
- 测试素材由 `scripts/downloader_practice.ps1` 用 ffmpeg `testsrc2` + `libx264` 自产的小 MP4，无需外部文件。

## 构建与运行

```powershell
# 在 av-lab 目录下
powershell -NoProfile -File tools/build.ps1

# 单独跑本模块测试
powershell -NoProfile -ExecutionPolicy Bypass -File modules/L2-15-video-downloader/scripts/downloader_practice.ps1 build/bin/downloader.exe
```

手工调用示例：

```powershell
build/bin/downloader.exe build/_artifacts/L2-15-video-downloader/src.mp4 build/_artifacts/L2-15-video-downloader/dl 20000
```

## 预期输出（实测）

`scripts/downloader_practice.ps1` 依次执行：`ffmpeg` 生成小 MP4 素材 → 首次运行（全新分片，应出现 `DOWNLOADED`）→ 断言 `OK` / `CRC32Match: yes` / `MergedSize == InputSize` → 第二次同目录再跑（分片已在，应全部 `RESUMED`）→ 断言 `RESUMED` 次数等于 `Chunks`。

素材为 `testsrc2=size=160x120:rate=15:duration=2`、`libx264` 编码的小 MP4（实测约 25600 字节），`chunk_size=20000` 时切成 2 片。

**第一次运行（全新分片）** `downloader` 实测 stdout：

```
Input: <repo>/build/_artifacts/L2-15-video-downloader/src.mp4
InputSize: 25600
ChunkSize: 20000
Chunks: 2
---
Chunk#0 bytes=20000 part=part_0000.bin DOWNLOADED
Chunk#1 bytes=5600 part=part_0001.bin DOWNLOADED
Merged: <repo>/build/_artifacts/L2-15-video-downloader/dl/merged.bin
MergedSize: 25600
CRC32: 5f7ad4fd
CRC32Match: yes
OK
```

**第二次运行（同一 out_dir，分片已存在 → 断点续传）** 实测 stdout：

```
Input: <repo>/build/_artifacts/L2-15-video-downloader/src.mp4
InputSize: 25600
ChunkSize: 20000
Chunks: 2
---
Chunk#0 bytes=20000 part=part_0000.bin RESUMED
Chunk#1 bytes=5600 part=part_0001.bin RESUMED
Merged: <repo>/build/_artifacts/L2-15-video-downloader/dl/merged.bin
MergedSize: 25600
CRC32: 5f7ad4fd
CRC32Match: yes
OK
```

要点解读：

- 第一次全部 `DOWNLOADED`，第二次全部 `RESUMED`（次数 `2 / 2 == Chunks`），说明续传判定生效；
- 两次 `MergedSize` 均等于 `InputSize`（25600），`CRC32` 一致（`5f7ad4fd`）且 `CRC32Match: yes`，说明合并无损。

脚本最终输出：

```
downloader_practice PASS
产物目录: <repo>/build/_artifacts/L2-15-video-downloader
```

退出码补充验证（同一 `downloader.exe`）：正常 `0`；输入文件不存在时 `1`；把某个分片文件改成同尺寸的损坏内容后再运行，`CRC32Match: no` 且退出码 `2`。

## 踩坑清单

- **续传判定必须同时校验“存在 + 尺寸正确”**：只看文件是否存在，会把“上次写了一半”的残片当成已完成，导致合并结果损坏；只看尺寸不看内容，仍无法发现同尺寸损坏——因此最后一步的 CRC32 校验必不可少；
- **分片命名要能保持顺序**：`part_%04d.bin` 的补零宽度要足够，否则 `part_10.bin` 会排在 `part_2.bin` 前；本工具合并时按 `k` 递增索引而非字符串排序，规避该问题；
- **最后一片字节数**：`want = size - k*chunk_size`，末片可能小于 `chunk_size`（本例 `5600`），续传判定要用“该片应有的尺寸”而不是固定 `chunk_size`；
- **空文件 / 0 字节边界**：`N = ceil(size/chunk_size)` 在 `size=0` 时为 `0`，此时直接生成空的 `merged.bin`，CRC32 为空串的 `0x00000000`；
- **`chunk_size` 必须为正**：为 `0` 会触发除零；本工具对 `<= 0` 或非数字直接返回退出码 `1`；
- **目录要先建**：`fopen(..., "wb")` 不会自动创建父目录；本工具逐级 `CreateDirectoryA` 创建 `out_dir`，并跳过 `盘符:` 前缀避免把盘符当目录；
- **路径分隔符混用**：Windows 上 `fopen` 同时接受 `/` 与 `\`；工具内部用 `/` 拼接，输出里会出现 `...dl/merged.bin` 这种混排，功能无影响；
- **CRC 参数别写错**：CRC-32/ISO-HDLC 用的是**反射**多项式 `0xEDB88320`、初值 `0xFFFFFFFF` 并**结果取反**；漏掉取反或用了非反射的 `0x04C11DB7` 会得到完全不同的值。

## 实测环境

| 项 | 值 |
|---|---|
| OS | Windows 10 19044 (x64) |
| 编译器 | gcc 16.2.0 (w64devkit 2.11.0) |
| 编译选项 | `-Wall -Wextra -std=c11 -O2`（零警告） |
| ffmpeg | N-129130 及更新 (win64-gpl) |
| 运行方式 | `powershell -NoProfile -ExecutionPolicy Bypass -File modules/L2-15-video-downloader/scripts/downloader_practice.ps1 build/bin/downloader.exe` |
