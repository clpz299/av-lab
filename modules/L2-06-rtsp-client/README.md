# L2-06 RTSP 客户端实现（报文构造与解析层）

素材依据：`article/037`（RTSP 协议学习）、`article/045`（RTSP 协议实例分析）

## 目标

理解 **RTSP（RFC 2326）文本报文** 的组成，掌握「按方法构造请求」与「解析请求 / 响应」两个方向的实现，用自研命令行工具 `rtsp_tool` 完成一次可复现的**请求构造 → 落盘 → 解析回读**闭环。本模块只处理 RTSP 的文本报文层，不建立 TCP 连接、不发送 / 接收字节，回答“一条 RTSP 请求长什么样、一段抓包报文里有哪些字段”。

## 核心概念（工具实现依据）

- **报文 = 起始行 + 头部 + 空行 + 正文**：请求起始行为 `<METHOD> <url> RTSP/1.0`，响应起始行为 `RTSP/1.0 <status-code> <reason-phrase>`；头部与正文之间以**空行**分隔；
- **CSeq（命令序号）**：每个请求 / 响应都必须带 `CSeq`，请求与响应的 `CSeq` **一一对应**，是匹配应答的关键；
- **方法（METHOD）**：`OPTIONS` 查询可用方法、`DESCRIBE` 取媒体描述（SDP）、`SETUP` 建立会话并协商传输参数、`PLAY` 开始播放、`TEARDOWN` 结束会话；
- **方法相关头**：`DESCRIBE` 带 `Accept: application/sdp`；`SETUP` 带 `Transport`（如 `RTP/AVP;unicast;client_port=8000-8001`，声明 RTP/RTCP 端口）；`PLAY` / `TEARDOWN` 带 `Session` 标识会话；
- **公共头**：`CSeq` 与 `User-Agent` 每个请求都带；
- **SDP 正文**：`DESCRIBE` 的响应正文是 SDP，由 `Content-Type: application/sdp` 声明、`Content-Length` 给出字节数；SDP 用 `v=`（版本）、`o=`（会话源）、`s=`（会话名）、`m=`（媒体行）、`a=rtpmap`（负载映射）等行描述媒体；
- **CRLF 行结束**：RTSP 是文本协议，各头部行以 `CRLF` 结束，空行也是单独一行 `CRLF`。

## 子命令

```
rtsp_tool req <METHOD> <url> [cseq]    构造一条 RTSP 请求报文并打印（默认 cseq=1）
rtsp_tool parse <file>                 自动判别请求/响应，打印关键字段
```

- `req` 支持 `OPTIONS` / `DESCRIBE` / `SETUP` / `PLAY` / `TEARDOWN` 等方法，按方法补齐相应头部；
- `parse` 对请求与响应自动判别，打印英文键字段；正文命中 `application/sdp` 时追加一行 SDP 行数统计。

`parse` 主行格式：

```
RTSP: type=<request|response> method=<METHOD|-> status=<code|-> cseq=<n> headers=<k> body_len=<n> sdp=<yes|no>
```

若 `sdp=yes`，追加：

```
SDP: <n> lines
```

退出码：`0` 成功；`1` 参数 / 文件错误；`2` 报文畸形（不含 `RTSP/1.0` 起始行）。

## 依赖

- 便携工具链（gcc），见 `av-lab/` 仓库根 `README`；本模块为纯 C 单文件工具，**不需要 ffmpeg，也不依赖真实网络套接字**；
- 测试报文由 `scripts/rtsp_practice.ps1` 用 `rtsp_tool req` 自产请求、并在脚本内构造罐头响应 / 畸形报文，无需外部文件。

## 构建与运行

```powershell
# 通过仓库脚本构建全部模块（会把 rtsp_tool 输出到 build/bin）
powershell -NoProfile -File tools/build.ps1

# 单独跑本模块测试（参数为 rtsp_tool.exe 路径）
powershell -NoProfile -ExecutionPolicy Bypass -File modules/L2-06-rtsp-client/scripts/rtsp_practice.ps1 build/bin/rtsp_tool.exe
```

也可直接用工具链单独编译：

```powershell
. .\tools\avtool.ps1
& $AvTool.Gcc -O2 -std=c11 -Wall modules\L2-06-rtsp-client\src\rtsp_tool.c -o build\bin\rtsp_tool.exe
```

手工调用示例：

```powershell
build/bin/rtsp_tool.exe req SETUP rtsp://127.0.0.1:8554/live.sdp 3
build/bin/rtsp_tool.exe parse build/_artifacts/L2-06-rtsp-client/response.txt
```

## 预期输出（实测）

`scripts/rtsp_practice.ps1` 打印 5 个实验段并断言：

1. **req 构造请求**：依次构造 `OPTIONS / DESCRIBE / SETUP / PLAY`，断言起始行以方法名开头、含 `CSeq:` 与 `RTSP/1.0`，`SETUP` 还须带 `Transport: RTP/AVP;unicast;client_port=8000-8001`；
2. **构造罐头响应**：写入 `response.txt`（`200 OK` + `CSeq` + `application/sdp` + `Content-Length` + 空行 + 5 行 SDP）；
3. **parse 解析响应**：断言 `type=response`、`status=200`、`cseq=2000`、`sdp=yes`、`SDP: 5 lines`；
4. **parse 解析请求**：把 SETUP 请求落盘后解析，断言 `type=request`、`method=SETUP`、`status=-`、`cseq=3`、`headers=3`；
5. **踩坑用例**：写入一段 `GET / HTTP/1.1`（非 RTSP），`parse` 返回退出码 `2` 并提示缺少 `RTSP/1.0`。

`rtsp_tool req SETUP ...` 的实测 stdout（每行以 CRLF 结束，末尾一个空行）：

```
SETUP rtsp://127.0.0.1:8554/live.sdp RTSP/1.0
CSeq: 3
User-Agent: av-lab-rtsp-tool
Transport: RTP/AVP;unicast;client_port=8000-8001
```

`rtsp_tool parse` 对罐头响应的实测输出：

```
RTSP: type=response method=- status=200 cseq=2000 headers=3 body_len=98 sdp=yes
SDP: 5 lines
```

`rtsp_tool parse` 对 SETUP 请求的实测输出：

```
RTSP: type=request method=SETUP status=- cseq=3 headers=3 body_len=0 sdp=no
```

脚本最终输出：

```
rtsp_practice PASS
产物目录: <repo>/build/_artifacts/L2-06-rtsp-client
```

## 踩坑清单

- **空行不能省**：头部与正文之间的空行是分隔标记；`parse` 逐行读到空行才开始算正文，缺了空行正文会被当成头部；
- **请求 / 响应靠起始行区分**：响应第一行以 `RTSP/1.0` 开头，请求第一行以**方法名**开头；只判断“是否含 RTSP/1.0”会把两者混淆，须看**首 token**；
- **CSeq 必须回填**：响应里的 `CSeq` 要和请求一致，才能把应答对上请求；解析时单独抽取该字段，不能只数头部个数；
- **`Content-Length` 与正文长度**：正文长度以 `Content-Length` 为准（含 CRLF 的字节数）；若字段缺失再退回“读取剩余字节”。写罐头报文时两者不一致会导致行数统计错误；
- **`Transport` 端口成对**：`client_port=8000-8001` 是 **RTP/RTCP 一对**端口（RTP=偶数、RTCP=奇数），少一半会被服务端拒绝；
- **CRLF 而非 LF**：RTSP 用 `CRLF` 结束行；用 LF 手写报文时，某些服务端会解析失败。本工具解析时对行尾 `CR` / 空白做容错裁剪；
- **PowerShell 捕获多行输出会插空行**：脚本用 `rtsp_tool req` 产出请求再喂给 `parse` 做回读时，PS 5.1 捕获原生多行输出会在行间插入空行，必须先归一到规范 `CRLF` 再落盘，否则 `parse` 会把首行后的空行误判为“头部结束”；
- **别把 SDP 当普通正文**：只有 `Content-Type` 命中 `application/sdp` 才统计 SDP 行数；否则同一段正文可能是别的负载（如 `application/rtx` 等）。

## 实测环境

| 项 | 值 |
|---|---|
| OS | Windows 10 19044 (x64) |
| 编译器 | gcc 16.2.0 (w64devkit 2.11.0) |
| 运行方式 | `powershell -NoProfile -ExecutionPolicy Bypass -File modules/L2-06-rtsp-client/scripts/rtsp_practice.ps1 build/bin/rtsp_tool.exe` |
