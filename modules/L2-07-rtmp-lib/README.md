# L2-07 RTMP 协议实现（握手 + AMF0 编码层）

素材依据：`article/049`（RTMP 协议详解）。

## 目标

以「**不依赖任何第三方库**」的方式，用自研单文件工具 `rtmp_tool` 实现 RTMP 握手报文的字节级构造与校验，并实现命令消息所用的 **AMF0 编码层**（编码 + 解码闭环）。回答两个问题：握手三个阶段各自的报文字节布局长什么样；`connect` 命令在 RTMP 命令消息里是如何被 AMF0 序列化与反序列化的。

## 核心概念（工具实现依据）

- **RTMP**：Adobe 为 Flash Player 与服务器之间音视频/数据传输设计的私有协议，工作在 **TCP** 之上，默认端口 **1935**；消息体用 AMF0/AMF3 编码；
- **握手**（article/049 第 3、6 节）：连接建立后客户端与服务端各自发出三个**定长**块。客户端发 `C0/C1/C2`，服务端发 `S0/S1/S2`；顺序为客户端先发 `C0+C1`，服务端回 `S0+S1`，客户端再发 `C2`，服务端回 `S2`，握手完成；
- **C0/S0（1 字节）**：协议版本号，RTMP 正式版本为 **3**（0-2 已废弃，32-255 禁用，用于与文本协议区分）；
- **C1/S1（1536 字节）**：`time(4) + zero(4) + random(1528)`。`zero` 必须为 0，`random` 用于区分「新握手」与「对握手的响应」，无需密码学随机；
- **C2/S2（1536 字节）**：几乎是对端 `C1/S1` 的回显，含 `time1 + time2 + random echo`；
- **AMF0**（Action Message Format 0）：RTMP 命令消息的序列化格式，本工具覆盖常用类型——
  - `0x00` number：8 字节 **IEEE 754 双精度大端**；
  - `0x01` boolean：1 字节；
  - `0x02` string：**2 字节大端长度** + UTF-8 字节；
  - `0x03` object：属性序列，每项为「2 字节键长 + 键 + AMF0 值」，以空键 + `0x09`（`00 00 09`）结束；
  - `0x05` null。

`connect` 命令即 `string "connect" + number 1.0 + object {app, tcUrl}` 三件套。

## 子命令

```
rtmp_tool c0c1 <out.bin>                       生成客户端握手 C0(0x03) + C1(1536) 写入文件
rtmp_tool check <file>                         校验一个 S0S1S2(3073 字节) 握手指
rtmp_tool amf-connect <app> <tcUrl> <out.bin>  编码 connect 命令为 AMF0 序列并写入文件
rtmp_tool amf-dump <file>                      逐条解码 AMF0 顶层值并打印
```

- `check` 校验 `S0==0x03` 且总长度为 `1+1536+1536=3073`；
- `amf-connect` 的对象固定含 `app` 与 `tcUrl` 两个键，顺序固定；
- `amf-dump` 打印形式为 `AMF: <index> type=<string|number|object|bool|null> value=<...>`；对 object 展开为 `key=value` 键值对（多对以空格分隔）。

退出码：`0` 成功；`1` 参数 / 文件错误；`2` 格式错误（握手长度或版本不符，或 AMF0 编码非法）。

## 依赖

- 便携工具链（gcc），见 `av-lab/` 仓库根 README；本模块为纯 C 单文件工具，**不需要 ffmpeg，也不依赖真实网络**；
- 测试素材由 `scripts/rtmp_practice.ps1` 用 `rtmp_tool` 自产并在内存中合成，无需外部文件。

## 构建与运行

```powershell
powershell -NoProfile -File tools/build.ps1

# 单独跑本模块测试
powershell -NoProfile -ExecutionPolicy Bypass -File modules/L2-07-rtmp-lib/scripts/rtmp_practice.ps1 build/bin/rtmp_tool.exe
```

手工调用示例：

```powershell
build/bin/rtmp_tool.exe c0c1 out/c0c1.bin
build/bin/rtmp_tool.exe amf-connect live rtmp://127.0.0.1/live out/connect.amf
build/bin/rtmp_tool.exe amf-dump out/connect.amf
```

## 预期输出（实测）

`scripts/rtmp_practice.ps1` 打印 4 个实验段并断言：

1. **c0c1**：生成 1537 字节文件，首字节 `0x03`；
2. **check**：在内存中合成 `0x03` + 3072 个零字节（即 S0S1S2），`check` 通过、`ok=1`；
3. **amf-connect → amf-dump**：编码后回读，输出含 `connect` / `app` / `live`；
4. **踩坑**：把 S0 改成 `0x00`，`check` 返回退出码 `2`。

`rtmp_tool` 各子命令实测 stdout：

```
$ rtmp_tool c0c1 out/c0c1.bin
RTMP: c0=03 c1_len=1536 total=1537

$ rtmp_tool check out/s0s1s2.bin
RTMP: s0=03 s1_len=1536 s2_len=1536 ok=1

$ rtmp_tool amf-connect live rtmp://127.0.0.1/live out/connect.amf
AMF: len=66 hex=0x42

$ rtmp_tool amf-dump out/connect.amf
AMF: 0 type=string value=connect
AMF: 1 type=number value=1
AMF: 2 type=object value=app=live tcUrl=rtmp://127.0.0.1/live
```

`connect.amf` 为 66 字节（`0x42`），与上表逐段累加一致：`"connect"` 项 10 + `1.0` 项 9 + object 项 47 = 66。其中 `"connect"` 项 = `1+2+7`；object 项 = 起始 1 + `app` 项 12 + `tcUrl` 项 31 + 结束 3；`app` 项 = 键 `2+3` + 值 `3+4`；`tcUrl` 项 = 键 `2+5` + 值 `3+21`。

脚本最终输出：

```
rtmp_practice PASS
产物目录: <repo>/build/_artifacts/L2-07-rtmp-lib
```

## 踩坑清单

- **版本号写死为 3**：C0/S0 的低位版本号必须是 `3`；`0-2` 是早期专利版本、`32-255` 被禁用以区别于以可打印字符开头的文本协议。收到非 3 的 S0 应判为畸形；
- **握手块是定长而非变长**：`C1/S1/C2/S2` 均为固定 **1536** 字节，`C0/S0` 固定 **1** 字节，S0S1S2 合计 **3073** 字节；不要用「可变长的 chunk」思路去切握手；
- **C1 的 zero 字段必须为 0**：`time(4) + zero(4) + random(1528)`，第 4-7 字节固定为 0，写错会破坏对端解析；
- **AMF0 是网络字节序**：string 的长度、number 的双精度都是**大端**；在 x86（小端）上直接 `memcpy` 会得到反序结果，必须逐字节移位；
- **number 是 IEEE 754 双精度**：AMF0 的 number 恒为 8 字节 `double`，不是整数也不是 float32；
- **object 有显式结束标记**：属性序列以空键（`00 00`）加 `0x09` 收尾，即 `00 00 09`；漏写结束标记会让解析方一直等待下一个键；
- **string 长度上限 65535**：AMF0 键/值的长度字段为 2 字节，超长需要分块或改用 AMF3；
- **握手的 random 无需真随机**：它只用于区分「主动发起」与「响应」，本工具为可复现采用确定性伪随机，不用于安全用途。

## 实测环境

| 项 | 值 |
|---|---|
| OS | Windows 10 19044 (x64) |
| 编译器 | gcc 16.2.0 (w64devkit 2.11.0) |
| 运行方式 | `powershell -NoProfile -ExecutionPolicy Bypass -File modules/L2-07-rtmp-lib/scripts/rtmp_practice.ps1 build/bin/rtmp_tool.exe` |
