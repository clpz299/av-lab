# L2-05 RTP/UDP 协议解析与打包

素材依据：`article/025`（视音频数据处理：UDP-RTP 协议解析）、`article/044`（[Video and Audio Data Processing] UDP-RTP 协议解析）

## 目标

理解 **RTP（RFC 3550）固定头 12 字节** 的字节级布局，掌握「按字段打包」与「按字段解析」两个方向的实现，并用自研命令行工具 `rtp_tool` 完成一次可复现的 RTP 包**打包 → 落盘 → 解析回读**闭环。

## 核心概念（工具实现依据）

- **RTP 固定头（12 字节）**：传输层之上承载实时音视频的轻量头，字段如下表；
- **大端字节序**：RTP 的 `seq`/`timestamp`/`SSRC` 均为网络字节序（big-endian）；
- **CSRC**：`CC` 字段表示贡献源个数，每个 4 字节，跟在固定头之后（本工具打包时 `CC=0`，解析时按 `header_len = 12 + CC*4` 计算）；
- **负载类型 PT**：7 bit，`96` 起为动态负载类型（如 H.264 / OPUS）；
- **标记位 M**：用于标识帧边界（如一个视频帧的最后一个分片）；
- **RTP / UDP / MPEG-TS 的关系**：TS 数据前加 RTP 头 → 再加 UDP 头发出；本工具聚焦「RTP 头」这一层，不依赖真实网络。

固定头字节布局：

| 字节 | 位 | 字段 | 说明 |
|---|---|---|---|
| 0 | 7-6 | V | 版本，必须为 `2` |
| 0 | 5 | P | 填充位 |
| 0 | 4 | X | 扩展位 |
| 0 | 3-0 | CC | CSRC 计数 |
| 1 | 7 | M | 标记位 |
| 1 | 6-0 | PT | 负载类型 |
| 2-3 | | sequence number | 大端 16 bit |
| 4-7 | | timestamp | 大端 32 bit |
| 8-11 | | SSRC | 大端 32 bit |

## 子命令

```
rtp_tool build <pt> <seq> <timestamp> <ssrc> <payload|0xHEX> <out.bin>
rtp_tool build <pt> <seq> <timestamp> <ssrc> -hex <b0> <b1> ... <out.bin>
rtp_tool parse <in.bin>
```

- 数值参数支持十进制或 `0x` 前缀十六进制（如 `0x12345678`）；
- 负载参数：以 `0x` 开头按**连续十六进制**解析，否则按 **ASCII 字符串**写入原样字节；也可用 `-hex` 逐个给出十六进制字节；
- `parse` 打印英文键字段，并附带负载的 `payload_hex` 与 `payload_ascii` 预览。

退出码：`0` 成功；`1` 参数 / 文件错误；`2` 格式错误（版本号 `!= 2`，或长度不足以容纳固定头）。

## 依赖

- 便携工具链（gcc），见仓库根 README；本模块为纯 C 单文件工具，**不需要 ffmpeg，也不依赖真实 UDP 套接字**；
- 测试素材由 `scripts/rtp_practice.ps1` 用 `rtp_tool build` 自产，无需外部文件。

## 构建与运行

```powershell
powershell -NoProfile -File tools/build.ps1

# 单独跑本模块测试
powershell -NoProfile -File modules/L2-05-rtp-lib/scripts/rtp_practice.ps1 build/bin/rtp_tool.exe
```

手工调用示例：

```powershell
build/bin/rtp_tool.exe build 96 1000 90000 0x12345678 hello-rtp out/pkt.bin
build/bin/rtp_tool.exe parse out/pkt.bin
```

## 预期输出（实测）

`scripts/rtp_practice.ps1` 打印 5 个实验段并断言：

1. **build 组装**：`pt=96 seq=1000 timestamp=90000 ssrc=0x12345678(305419896)`、负载 `hello-rtp`；
2. **原始字节校验**：文件长 `21`（12+9），首字节 `0x80`，`byte1=0x60(PT=96)`，`seq` 大端 `03 E8`，`SSRC` 大端 `12 34 56 78`；
3. **parse 字段回读**：`version=2 padding=0 extension=0 cc=0 marker=0 payload_type=96 seq=1000 timestamp=90000 ssrc=305419896 header_len=12 payload_len=9`；
4. **`0xHEX` 负载**：`0x68656c6c6f` → `payload_len=5`、`payload_ascii: hello`；
5. **踩坑用例**：把首字节改成 `0x00`（V=0），`parse` 返回退出码 `2` 并提示 `version=0 (expected 2)`。

`rtp_tool parse` 典型输出：

```
RTP: version=2 padding=0 extension=0 cc=0 marker=0 payload_type=96 seq=1000 timestamp=90000 ssrc=305419896 header_len=12 payload_len=9
payload_hex: 68 65 6c 6c 6f 2d 72 74 70
payload_ascii: hello-rtp
```

脚本最终输出：

```
rtp_practice PASS
产物目录: <repo>/build/_artifacts/L2-05-rtp-lib
```

## 踩坑清单

- **字节序**：`seq`/`timestamp`/`SSRC` 是大端（网络序）；在 x86（小端）上直接 `memcpy` 结构体会得到反序结果，必须逐字节移位拼接；
- **`header_len` 不等于固定 12**：固定头本身 12 字节，但带 `CC` 时还有 `CC*4` 字节的 CSRC 列表；解析时按 `12 + CC*4` 计算才不会把 CSRC 误当负载；
- **版本号必须校验**：非 RTP 数据（如裸 TS、随机字节）首字节高两位往往不是 `10`；本工具对 `version != 2` 返回退出码 `2`，避免「看似能解析」的错误；
- **`PT` 只有 7 bit**：`byte1` 的高 1 位是 `M`；`PT = byte1 & 0x7f`，`M = byte1 >> 7`，混用会跑位；
- **负载参数形态**：`0x...` 是十六进制串（长度必须为偶数），普通字符串按 ASCII 原样写入；两者语义不同，别把 `0x68656c6c6f` 当成字面字符串；
- **不要混淆容器层次**：RTP 头与 UDP 头、TS 头是三层独立封装，本工具只做 RTP 头一层；真实抓包解析还需先剥 UDP/IP（见 L1 网络相关模块）。

> 说明：脚本为保持「打包—解析」十进制回读一致，采用 `SSRC=0x12345678`，其十进制即断言中的 `305419896`。

## 实测环境

| 项 | 值 |
|---|---|
| OS | Windows 10 19044 (x64) |
| 编译器 | gcc 16.2.0 (w64devkit 2.11.0) |
| 运行方式 | `powershell -NoProfile -File modules/L2-05-rtp-lib/scripts/rtp_practice.ps1 build/bin/rtp_tool.exe` |
