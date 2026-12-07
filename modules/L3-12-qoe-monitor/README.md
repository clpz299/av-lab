# L3-12 音视频质量监控与 QoE 体系

素材依据：`article/019`（WebRTC 能给我带来什么？）、`modules/L3-02-webrtc-sfu`（零依赖 Node 服务 + 协议级测试的写法）、`modules/L1-13-webrtc`（浏览器 `getStats` 与信令）

## 目标

连通不等于好用——一次通话"能连上"只是及格线，用户真正在意的是**画面卡不卡、声音断不断、首帧要等多久**。本模块用**零依赖 Node.js** 实现一个 **QoE（体验质量）监控服务 + 看板**：

- 客户端周期性把从 `getStats()` 采到的统计量上报给服务端（`POST /report`）；
- 服务端按会话累计，换算成 **平均码率、丢包率、卡顿率、抖动、首帧时间、MOS 估计**；
- 通过 `GET /metrics` 暴露 JSON 指标，`GET /` 返回一个**纯原生 JS + 基础 CSS**（无任何外部 CDN）的静态看板。

## 核心概念（实现依据）

- **QoS 与 QoE 的分层**：QoS（Quality of Service）描述网络层客观指标（带宽、时延、抖动、丢包）；QoE（Quality of Experience）描述**用户主观感受到的质量**，如卡顿、花屏、声画不同步。工程上先采 QoS 原始量，再映射成 QoE 指标——本模块正是这条链路。
- **上报的字段来自 `getStats()`**：WebRTC 的 `RTCPeerConnection.getStats()` 会给出 `inbound-rtp` 的累计计数器：`bytesReceived`、`packetsReceived`、`packetsLost`、`jitter`、`framesDecoded`、`framesDropped` 等。这些是**单调递增的累计值**，不能直接相加，必须先做相邻样本的**差分**再累计（本服务端 `ingest()` 即用 `cur - last` 计算增量）。
- **平均码率**：`avgBitrateKbps = 总接收字节 × 8 ÷ 总采样时长(ms)`。注意单位换算恰好成立：`bits / ms = 1000 bit/s = 1 kbit/s`，所以直接用上式即得 kbps。
- **丢包率**：`lossRate = 累计丢包 ÷ (累计丢包 + 累计收包) × 100%`。分母用"丢包+收包"而非"发送总数"，因为接收端只知道这两个量。
- **卡顿/冻结检测**：时间在走、`framesDecoded` 却不推进，说明这一区间画面**冻结**（渲染停住）。`stallCount` = 冻结区间个数，`stallRatio` = 冻结区间 / 总区间 × 100%，这是比"平均码率"更贴近体感的指标——弱网下码率可能还行，但画面一顿一顿。
- **抖动（jitter）**：RTP 包到达间隔的不稳定程度，抖动大意味着解码器缓冲要加大、延迟增加。本服务同时给出平均值与最大值。
- **首帧时间**：从建连到画面首次渲染的耗时，直接决定"打开要等多久"，是直播/通话体验的关键指标。
- **MOS（Mean Opinion Score）**：语音/视频质量的主观打分，传统 ITU-T P.800 由人打分（1~5 分）。工程上常用 E-model 之类的**客观量回忆到 MOS**；本模块给出一个**简化的估计式**（见下），只用于演示口径，不代表标准 E-model。
- **简化 MOS 估计口径**：以无损伤 `4.5` 分起步，按三类损伤扣分并钳制到 `[1,5]`：
  - 丢包：每 1% 扣 `0.15`，最多扣 `2.0`；
  - 抖动：每 1ms 扣 `0.02`，最多扣 `1.0`；
  - 卡顿：每 1% 扣 `0.02`，最多扣 `1.5`。
  `mos = clamp(4.5 - 丢包扣分 - 抖动扣分 - 卡顿扣分, 1, 5)`；据此再分级：`>=4.0 good`、`>=3.0 fair`、`>=2.0 poor`、`<2.0 bad`。

## 目录结构

```
modules/L3-12-qoe-monitor/
├── CMakeLists.txt            # 无 C/C++ 目标，仅注册 PowerShell 驱动的 Node 测试
├── README.md                 # 本文档
├── server/
│   └── qoe_server.js         # 零依赖 QoE 监控服务（http，接收上报并计算指标、暴露 /metrics 与看板）
├── web/
│   └── dashboard.html        # 原生 JS + 基础 CSS 的静态看板（无任何外部 CDN）
├── tests/
│   └── qoe_test.js           # 同进程启服务 + 上报 normal/weak 两段样本 + 断言指标与看板
└── scripts/
    └── qoe_practice.ps1      # PowerShell 入口：用 Invoke-AvNative 运行 node 测试并断言
```

## 依赖

- **Node.js**（运行 QoE 服务与测试；服务端为纯 `http` 模块，测试用内置 `http` 客户端，**无需 npm install**）；
- **PowerShell**（仅脚本入口 `scripts/qoe_practice.ps1` 需要，用于 CMake/CTest 驱动）；
- **零第三方依赖**：不 `require` 任何 npm 包，看板不引用任何外部 CDN 资源。

## 构建与运行

```powershell
# 直接跑 Node 测试（同进程启动 port=0，OS 分配随机端口，避免端口冲突）
node modules/L3-12-qoe-monitor/tests/qoe_test.js

# 用 PowerShell 脚本入口跑（含断言与 BOM 编码）
powershell -NoProfile -ExecutionPolicy Bypass -File modules/L3-12-qoe-monitor/scripts/qoe_practice.ps1

# 通过 CTest 跑本模块用例
ctest -R "L3-12" -V

# 手动起服务（默认端口 8622），浏览器打开看板
node modules/L3-12-qoe-monitor/server/qoe_server.js 8622
# 浏览器访问 http://127.0.0.1:8622/
```

服务端 HTTP 接口：

| 方法 | 路径 | 说明 |
|---|---|---|
| `POST` | `/report` | 上报样本；body 可为单样本 `{sessionId, timestamp, bytesReceived, ...}`、`{sessionId, sample}` 或批量 `{sessionId, samples:[...]}` |
| `GET` | `/metrics` | 返回全部会话指标与聚合指标（JSON） |
| `GET` | `/` | 返回静态看板 `web/dashboard.html` |
| `GET` | `/health` | 健康检查 `{ok:true}` |

上报样本字段（均为累计计数器）：`timestamp`、`bytesReceived`、`packetsReceived`、`packetsLost`、`jitter`、`framesDecoded`、`framesDropped`、`firstFrameMs`。

## 预期输出（实测）

`node tests/qoe_test.js`：

```
QOE_READY http://127.0.0.1:xxxxx
Session normal: AvgBitrateKbps=640 LossRate=0 StallCount=0 StallRatio=0 Jitter=5 Mos=4.4
Session weak:   AvgBitrateKbps=320 LossRate=5 StallCount=2 StallRatio=20 Jitter=30 Mos=2.75
[ok]   normal 平均码率约 640 kbps  -- avgBitrateKbps=640
[ok]   normal 丢包率接近 0%  -- lossRate=0
[ok]   normal 无卡顿(stallCount=0)  -- stallCount=0
[ok]   normal MOS 优秀(>=4.0)  -- mos=4.4 quality=good
[ok]   weak 平均码率约 320 kbps  -- avgBitrateKbps=320
[ok]   weak 丢包率约 5%  -- lossRate=5
[ok]   weak 检测到 2 次卡顿冻结  -- stallCount=2 stallRatio=20
[ok]   weak MOS 一般(2.0,3.5) 区间  -- mos=2.75 quality=poor
[ok]   weak 首帧时间上报正确  -- firstFrameMs=1500
[ok]   聚合指标含两个会话  -- sessionCount=2
[ok]   GET / 返回 200  -- status=200
[ok]   GET / 为 HTML  -- contentType=text/html; charset=utf-8
[ok]   看板 HTML 含关键元素且无外部 CDN  -- markers ok, no CDN
qoe_practice PASS
```

`scripts/qoe_practice.ps1`（实测，退出码 0）以 `qoe_practice PASS` 结尾。

要点解读：

- `normal` 会话每 1s 采样一次，每区间收 80000 字节 => `800000×8/10000 = 640 kbps`，零丢包、抖动 5ms、帧率稳定 => `mos=4.4`（good）；
- `weak` 会话每区间收 95 包、丢 5 包 => `50/(50+950)=5%`；帧数序列在 i=5、i=8 两处不推进 => 冻结 2 次，`stallRatio=20%`；抖动 30ms => `mos=2.75`（poor）；
- 两段刻意构造一"良"一"差"，用以验证指标随网络劣化而单调恶化（码率下降、丢包/卡顿上升、MOS 下降）。

## 踩坑清单

- **累计计数器不能直接相加**：`bytesReceived` 等是单调递增的累计值，直接累加会得到天文数字；必须保存上一帧、用**增量**累计（本服务端 `ingest()` 里的 `cur - last`）。首个样本只作基线，不产生增量。
- **差分要为负时钳零**：上报乱序或计数器回绕可能让增量变负，本实现用 `if (dBytes > 0)` 之类的判断丢弃负增量，避免指标被污染。
- **卡顿检测看"帧数是否推进"而非"码率**：弱网下码率可能仍不算低，但画面照样一顿一顿；用 `framesDecoded` 区间内是否推进来判定冻结，比单看码率更贴近体感。
- **码率单位换算**：`bits/ms` 恰好等于 `kbit/s`（`1 bit/ms = 1000 bit/s = 1 kbit/s`），所以 `字节×8 ÷ 时长(ms)` 直接就是 kbps，别再除 1000。
- **丢包率分母**：接收端只有"丢包"和"收包"两个量，分母要用二者之和，而不是发送端总数。
- **简化 MOS 不是标准 E-model**：本式的系数是**演示用**的经验值，不追求与 ITU-T P.800/E-model 完全一致；真实产品应据业务标定。
- **看板禁止外部依赖**：题目要求不引用任何 CDN；本看板用原生 `fetch`/DOM 与内联 CSS，离线可用。测试专门断言 HTML 不含 `cdn` 链接。
- **固定端口会冲突**：测试用 `startQoeServer(0, ...)` 让 OS 分配随机端口，再从 `server.address().port` 取真实端口回传；裸用固定端口多实例/CI 并行会撞。
- **`framesDecoded` 抖动会误报冻结**：真实环境帧率非恒定，个别区间没新帧属正常；生产上应结合"连续 N 个区间无帧"或"低于阈值帧率累计时长"才判卡顿，本实现用"单区间零推进"以便演示与测试。
- **PowerShell 脚本要用 UTF-8 with BOM**：脚本含中文字符串，无 BOM 的 UTF-8 在 Windows PowerShell 5.1 下会乱码；需落盘为 `EF BB BF` 开头（本脚本已确认）。
- **Node 往 stderr 写日志**：PowerShell 5.1 在 `$ErrorActionPreference='Stop'` 下会把 stderr 误判为致命错误，故经 `Invoke-AvNative` 临时切到 `Continue`，再用退出码判定成败。

## 实测环境

| 项 | 值 |
|---|---|
| OS | Windows 10 19044（x64） |
| Node.js | v24.16.0（内置 http 客户端/服务端，无需 npm 包） |
| 运行方式 | `node tests/qoe_test.js`、`powershell -File scripts/qoe_practice.ps1` |
| QoE 服务 | 自研零依赖（纯 `http` 模块），测试用 port=0 随机端口 |
| 结果 | 13/13 断言通过，输出 `qoe_practice PASS`，退出码 0 |
