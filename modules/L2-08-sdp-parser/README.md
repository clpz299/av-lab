# L2-08 SDP 会话描述解析（RFC 4566）

素材依据：`article/016`（Web前端 WebRTC 攻略-媒体协商与 SDP 简析）、`article/008`（流媒体协议介绍）

## 目标

用纯 C 单文件工具 `sdp_parser` 解析文本形式的 SDP（Session Description Protocol，RFC 4566）：
逐行读取 `<type>=<value>`，收集会话级字段（`v=` 版本、`o=` origin 用户名、`s=` 会话名），
在每个 `m=` 行处切分**媒体段（media section）**，解析段内 `m=<media> <port> <proto> <fmt ...>`
与 `a=rtpmap:<pt> <codec>/<clock>[/<channels>]`，据此回答“这份 SDP 描述了几个媒体段、
每段是什么媒体、用什么端口与传输协议、承载哪些 payload type、对应哪些编解码器”。

## 核心概念（工具实现依据）

- **SDP 文本格式**：每行形如 `<type>=<value>`，`type` 是单个字符字段名（`v/o/s/t/c/m/a/b/...`），`=` 后为值；行序有约定但解析时按类型分派即可；
- **会话级 vs 媒体级**：`v=`、`o=`、`s=`、`t=` 等属于会话级；每个 `m=` 行**开启一个新的媒体段**，其后的 `c=`、`a=`、`b=` 等归属该段，直到下一个 `m=`；
- **`m=` 行**：`m=<media> <port> <proto> <fmt list>`，例如 `m=video 5004 RTP/AVP 96`；`<fmt list>` 是 payload type（PT）列表，本工具存为 `pts=`；
- **`a=rtpmap`（RFC 4566 起，动态 PT 必配）**：`a=rtpmap:<pt> <encoding name>/<clock rate>[/<channels>]`，把动态 PT 映射到编解码器名与时钟频率，如 `a=rtpmap:96 H264/90000`、`a=rtpmap:97 opus/48000/2`；本工具取 `/` 前段为编解码器名；
- **`a=fmtp`**：编解码器格式参数（如 `a=fmtp:96 packetization-mode=1`），本工具识别但不在概要中展开；
- **origin 行**：`o=<username> <sess-id> <sess-version> <nettype> <addrtype> <unicast-address>`，本工具取第一个 token 作为 `origin=`。

## 子命令

```
sdp_parser <file.sdp>    解析 SDP，输出全局概要行 + 每个媒体段一行
```

输出（标签为英文 ASCII）：

```
SDP: v=<version> origin=<user> session=<s> media_sections=<n>
m=<audio|video> port=<p> proto=<RTP/AVP> pts=<list> codecs=<comma list>
```

退出码：`0` 成功；`1` 参数/文件错误；`2` 非 SDP（文件中无 `v=` 行）。

## 依赖

- 便携工具链（gcc），见仓库根 README；工具本身为纯 C 单文件，**不依赖第三方库**；
- 测试素材由 `scripts/sdp_practice.ps1` 调用 ffmpeg 以 RTP 封装输出并打印 SDP 生成；若日志中抽不出 SDP，则回退到脚本内置的 canned SDP。

## 构建与运行

```powershell
powershell -NoProfile -File tools/build.ps1

# 单独跑本模块测试
powershell -NoProfile -ExecutionPolicy Bypass -File modules/L2-08-sdp-parser/scripts/sdp_practice.ps1 build/bin/sdp_parser.exe
```

手工调用示例：

```powershell
build/bin/sdp_parser.exe build/_artifacts/L2-08-sdp-parser/gen.sdp
```

## 预期输出（实测）

脚本先让 ffmpeg 输出 RTP 并把日志里的 SDP 块抄到 `build/_artifacts/L2-08-sdp-parser/gen.sdp`：

```
v=0
o=- 0 0 IN IP4 127.0.0.1
s=No Name
c=IN IP4 127.0.0.1
t=0 0
a=tool:libavformat 63.21.100
m=video 5004 RTP/AVP 96
a=framerate:25
a=rtpmap:96 H264/90000
a=fmtp:96 packetization-mode=1
```

`sdp_parser` 对该 SDP 的 stdout：

```
SDP: v=0 origin=- session=No Name media_sections=1
m=video port=5004 proto=RTP/AVP pts=96 codecs=H264
```

回退用 canned SDP（含 H.264 视频段与 opus 音频段）时的 stdout：

```
SDP: v=0 origin=- session=Canned SDP media_sections=2
m=video port=5004 proto=RTP/AVP pts=96 codecs=H264
m=audio port=5006 proto=RTP/AVP pts=97 codecs=opus
```

脚本最终输出：

```
== 0) ffmpeg 输出 RTP 并打印 SDP 块 ==
    从 ffmpeg 日志抽取到 10 行 SDP
    SDP 来源: ffmpeg-gen -> <repo>/build/_artifacts/L2-08-sdp-parser/gen.sdp
== 1) sdp_parser 解析 SDP ==
== 2) 断言媒体段 / pts / codecs ==
== 3) 踩坑：非 SDP 报文返回退出码 2 ==
sdp_practice PASS
产物目录: <repo>/build/_artifacts/L2-08-sdp-parser
```

> 说明：本次实测 ffmpeg 只输出视频（`testsrc2` 无音频输入），因此 `media_sections=1`；canned 回退分支含音频段，用于覆盖多段解析路径。

## 踩坑清单

- **非 SDP 输入要拒绝**：文件里没有 `v=` 行时返回退出码 `2`，避免把任意文本“解析”成空结果；
- **ffmpeg 日志需二次清洗**：ffmpeg 把 SDP 打到 stderr，经 PowerShell `2>&1` 合并后，日志里会夹入空行并装饰错误记录；抽取时要跳过空行，用 `^[a-z]=` 判定 SDP 行、遇到非 SDP 行即结束，不能遇到第一个空行就停；
- **`m=` 必须在对应 `a=` 之前**：SDP 的段归属靠行序，`m=` 之前的 `a=`（如 `a=tool:`）属于会话级，不应计入任何媒体段；
- **port 可能自带斜杠**：RTP 的 `port` 可为 `port/count`（RTCP 端口对），本工具按原样字符串保留，不做拆分；
- **静态 PT 无 rtpmap**：如 PT `0=PCMU`、`8=PCMA` 是静态映射，SDP 里通常没有 `a=rtpmap`；此时 `codecs` 捕获不到名字，属正常现象，需查表补全；
- **行尾 CRLF**：Windows 上生成的 SDP 每行以 `\r\n` 结束，解析前须剥掉 `\r`，否则 `session=`、`pts=` 等值尾会多一个不可见字符；
- **`o=` 字段多**：origin 行有 6 个字段，取 username 只能取第一个 token，多取会把会话 ID 当用户名；
- **`v=` 版本号不必恒为 0**：RFC 4566 固定为 `0`，但工具不硬编码，只要求存在 `v=` 行即视为 SDP。

## 实测环境

| 项 | 值 |
|---|---|
| OS | Windows 10 19044 (x64) |
| 编译器 | gcc 16.2.0 (w64devkit 2.11.0) |
| ffmpeg/ffprobe | N-129130 (BtbN win64-gpl) |
| 运行方式 | `powershell -NoProfile -ExecutionPolicy Bypass -File modules/L2-08-sdp-parser/scripts/sdp_practice.ps1 build/bin/sdp_parser.exe` |
