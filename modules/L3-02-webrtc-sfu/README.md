# L3-02 WebRTC 信令服务器 + SFU 架构

素材依据：`article/019`（WebRTC 能给我带来什么？——点对点连接、NAT 遍历、SRTP/DTLS/ICE/SDP、以及"同步广播/多人流"的演进方向）；`av-lab` 的 `modules/L1-13-webrtc`（零依赖 WebSocket 信令服务器与协议级测试写法）。

## 目标

在 L1-13 的 1v1 信令服务器基础上，往"多人会议"方向走一步：实现一个**零依赖**的
**信令 + SFU-lite 媒体路由**服务，把 SFU（选择性转发单元）最核心的三件事落地：

- **房间管理**：`room -> peers -> published tracks` 的层次结构；
- **发布/订阅**：peer 发布轨道（publish），其它 peer 订阅轨道（subscribe）；
- **转发**：发布者的媒体包只被转发给「订阅了该轨道」的 peer，而不是人人互发（P2P/Mesh）。

真实媒体（RTP 二进制）用 JSON 消息 `media{trackId, seq, payload}` 模拟，聚焦本质逻辑。

## 核心概念（实现依据）

- **信令与媒体分离**：WebRTC 规范只定义"两个 peer 之间怎么传媒体"（SRTP over DTLS over ICE/UDP）与能力协商（SDP），
  **没有定义双方如何交换 SDP/ICE**——这段必须业务自己做，即**信令**。本项目把信令（JSON over WebSocket）
  与媒体转发（同一通道内的 `media` 包）都放在一个零依赖服务里演示。
- **SFU vs Mesh vs MCU**：
  - **Mesh（全互联）**：每个端与其他所有端各建一条连接。N 人会议时每端要上行 `N-1` 路、下行 `N-1` 路，
    上行带宽随人数线性增长，人数一多就崩；
  - **MCU（多点控制单元）**：服务器把所有人的流**混流/转码**成一路再下发。下行省，但服务器要解码/编码，
    CPU 成本高、延迟大、画质有损；
  - **SFU（选择性转发单元）**：服务器**只转发不混合**——每个端只上行**一份**自己的码流，服务器按"谁订阅了谁"
    把对应包转发出去。服务器转发不编解码，成本低、延迟小、保留原画质，是目前主流会议方案（如 mediasoup、Janus、LiveKit）。
- **房间 / 发布 / 订阅模型**：一次会议即一个 `room`；端加入房间后 `publish` 自己的轨道（video/audio），
  想看别人就 `subscribe` 对方轨道。SFU 维护两条关系：`track -> 发布者`、`track -> 订阅者集合`，
  转发时**只发给订阅者、且不回环给发布者自己**。
- **为什么 SFU 比全互联省上行**：Mesh 下每端上行 = 自己码率 × (N-1)；SFU 下每端上行 = 自己码率 × 1
  （只发给服务器一次）。代价是服务器要承担 N 份下行的转发带宽，但服务器通常有更好的带宽与位置，
  这个交换在多人场景下非常划算。
- **信令共用一个连接**：本实现把房间/发布/订阅信令与媒体转发都放在同一条 WebSocket 上，
  便于聚焦"控制面 + 转发面"的配合；真实生产会把媒体面拆到 ICE/UDP（SRTP）通道。

## 目录结构

```
modules/L3-02-webrtc-sfu/
├── CMakeLists.txt          # 无 C/C++ 目标，仅注册 PowerShell 驱动的 Node 测试
├── README.md               # 本文档
├── server/
│   └── sfu_server.js       # 零依赖信令 + SFU-lite 媒体路由服务（http + crypto 手写 RFC6455）
├── tests/
│   └── sfu_test.js         # 同进程启动服务 + 3 个 WebSocket 客户端的协议级测试
└── scripts/
    └── sfu_practice.ps1    # PowerShell 入口：用 Invoke-AvNative 运行 node 测试并断言
```

## 依赖

- **Node.js**（运行 SFU 服务与测试；用 Node 内置全局 `WebSocket` 客户端，**无需 npm install**）；
- SFU 服务端为纯 `http` + `crypto` 手写 RFC6455 帧，**零第三方依赖**，不 `require('ws')`；
- **PowerShell**（仅脚本入口 `scripts/sfu_practice.ps1` 需要，用于 CMake/CTest 驱动）。

## 构建与运行

```powershell
# 直接跑 Node 测试（同进程启动 port=0，OS 分配随机端口，避免端口冲突）
node modules/L3-02-webrtc-sfu/tests/sfu_test.js

# 用 PowerShell 脚本入口跑（含断言与 BOM 编码）
powershell -NoProfile -ExecutionPolicy Bypass -File modules/L3-02-webrtc-sfu/scripts/sfu_practice.ps1

# 通过 CTest 跑本模块用例
ctest -R "L3-02" -V

# 手动起服务（默认端口 8615；也可传自定义端口）
node modules/L3-02-webrtc-sfu/server/sfu_server.js 8615
```

服务端暴露的消息协议（客户端 -> 服务端）：

| type | 字段 | 说明 |
|---|---|---|
| `join` | `{room, peerId}` | 加入房间（重复 join 视为换房） |
| `leave` | `{}` | 离开房间 |
| `publish` | `{trackId, kind}` | 发布一条轨道（kind 形如 video/audio） |
| `subscribe` | `{trackId}` | 订阅某条轨道 |
| `unpublish` | `{trackId}` | 取消发布（仅发布者） |
| `media` | `{trackId, seq, payload}` | 媒体包，仅转发给该轨道订阅者（不回环发布者） |

服务端 -> 客户端：`joined`、`roster`（当前房间 peers 与 tracks）、`subscribed`、`media`、`error`。

## 预期输出（实测）

`node tests/sfu_test.js`（Node.js v24.16.0，实测）：

```
SFU_READY ws://127.0.0.1:50614
[ok]   三端 join 后各收到 roster(peers=3)  -- A=3 B=3 C=3
[ok]   A 发布 v1 后 roster 含该轨道  -- trackId=v1 kind=video
[ok]   B/C 订阅 v1 成功(roster.subscribers 含各自)
[ok]   SFU 将 A 的媒体包转发给订阅者 B  -- seq=1,2,3 publisher=A
[ok]   SFU 将 A 的媒体包转发给订阅者 C  -- seq=1,2,3
[ok]   发布者 A 不收到自己发布的转发(SFU 不回环)  -- A.media=0
[ok]   C 离开后 A/B 收到更新 roster(peers=2)  -- A=[A,B] B=[A,B]
sfu_practice PASS
```

`scripts/sfu_practice.ps1`（实测，退出码 0）：

```
node: ...\node.exe
version: v24.16.0

== SFU 信令 + 媒体转发协议测试 ==
SFU_READY ws://127.0.0.1:50663
[ok]   三端 join 后各收到 roster(peers=3)  -- A=3 B=3 C=3
[ok]   A 发布 v1 后 roster 含该轨道  -- trackId=v1 kind=video
[ok]   B/C 订阅 v1 成功(roster.subscribers 含各自)
[ok]   SFU 将 A 的媒体包转发给订阅者 B  -- seq=1,2,3 publisher=A
[ok]   SFU 将 A 的媒体包转发给订阅者 C  -- seq=1,2,3
[ok]   发布者 A 不收到自己发布的转发(SFU 不回环)  -- A.media=0
[ok]   C 离开后 A/B 收到更新 roster(peers=2)  -- A=[A,B] B=[A,B]
sfu_practice PASS

sfu_practice PASS
```

## 踩坑清单

- **固定端口会冲突**：测试里用 `startSfuServer(0, ...)` 监听随机端口（OS 分配），再把真实端口通过回调回传；
  服务端 `listen(port, cb)` 从 `server.address().port` 取实际端口。裸用固定端口，多实例/CI 并行必撞。
- **客户端帧必须带掩码**：RFC6455 规定客户端 -> 服务端的帧 `MASK` 位为 1，服务端要按 4 字节循环异或还原；
  只处理不带掩码的帧会解析出错。服务端 -> 客户端的帧则不带掩码。
- **帧长有三种编码**：`len<126` 直接放，`126` 用 2 字节，`127` 用 8 字节（BigUInt64）。写死 1 字节长度会在稍大的 JSON 上崩。
- **不要给发布者回环**：SFU 转发时必须跳过发布者本人（`if (subId === peer.peerId) continue;`），
  否则发布者会收到自己发送的包，测试里专门断言 `A.media === 0`。
- **断线要清理订阅关系**：peer 断开/离开时，除从房间移除，还要下线它发布的轨道、把它从别人的订阅集合里摘除，
  否则会"往死连接转发"。清理后广播新的 `roster`，让剩下的端及时更新。
- **订阅关系挂在轨道上而非 peer 上**：一个轨道有多个订阅者，用 `Set<peerId>` 表达；`roster` 里带出
  `subscribers` 数组，前端/测试据此判断订阅是否生效。
- **SFU 只转发、不混流**：本实现保存并转发原始 `payload`，服务器不做任何编解码；
  这也是 SFU 相比 MCU 成本低、延迟小的根本原因。
- **PowerShell 脚本要用 UTF-8 with BOM**：脚本含中文字符串，无 BOM 的 UTF-8 在 Windows PowerShell 5.1 下会乱码；
  需落盘为 `EF BB BF` 开头（本脚本已确认）。
- **Node 往 stderr 写日志**：PowerShell 5.1 在 `$ErrorActionPreference='Stop'` 下会把 stderr 误判为致命错误，
  故经 `Invoke-AvNative` 临时切到 `Continue`，再用 `$LASTEXITCODE` 判成败。

## 实测环境

| 项 | 值 |
|---|---|
| OS | Windows 10 19044（x64，NT 10.0.19044.0） |
| Node.js | v24.16.0（内置全局 `WebSocket` 客户端，无需 npm 包） |
| 运行方式 | `node tests/sfu_test.js`、`powershell -File scripts/sfu_practice.ps1` |
| SFU 服务 | 自研零依赖（http + crypto 手写 WebSocket 帧），测试用 port=0 随机端口 |
| 测试客户端 | 同进程 3 个 WebSocket 客户端（A/B/C） |
| 结果 | 7/7 断言通过，输出 `sfu_practice PASS`，退出码 0 |
