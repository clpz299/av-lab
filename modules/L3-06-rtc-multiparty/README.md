# L3-06 多人实时通话系统（多端互通）

素材依据：`article/019`（WebRTC 能给我带来什么？）、`practice_project/README`（RTCStartupDemo）。

## 目标

用**一个零依赖的 Node 服务端**实现 N 方多人通话的「信令 + 媒体路由（SFU）+ 弱网降级」三件事，媒体用 JSON 消息模拟：

- 多人房间的加入/离开与成员表（roster）广播；
- 发布/订阅模型下的 SFU 转发——每个发布者只上传一路，服务端按订阅关系转发，且**不给发布者回自己的媒体**；
- 订阅者上报带宽后，服务端按 **simulcast 层**（`fhd`/`hd`/`sd`）做确定性选择并广播，用于演示弱网降级；
- 不同 `platform`（`browser`/`miniprogram`/`android`）的端能加入同一房间并互通，服务端只做路由，跨端 SDP 差异由客户端处理。

## 核心概念（实现依据）

- **Mesh vs SFU vs MCU——多人怎么组网**：
  - **Mesh（网状）**：任意两端直连，N 方共需 N×(N-1)/2 条连接；每个端要编码并上传 N-1 路，上行带宽随人数线性膨胀，3~4 人就会卡，只适合极小规模；
  - **MCU（多点控制单元）**：服务端把多路解码后混成一路再下发，客户端只收一路最省带宽，但服务端要做解码/混流，CPU 成本高、延迟大，且画面被合成后无法单独放大；
  - **SFU（选择性转发单元）**：服务端不解码、不混流，只按订阅关系转发原始编码流，是当前多人会议的主流（本服务端即简化版 SFU）。它省了服务端算力，代价是下行带宽随观看路数增长，需靠 simulcast/SVC 降码率。
- **多人房间的发布/订阅（pub/sub）**：与 1v1 信令不同，多人不是「点对点协商」而是「加入房间 -> 发布自己的轨道(track) -> 订阅别人的轨道」。服务端维护 `room.tracks`（谁发布了什么）和 `room.subs`（谁订阅了哪条轨道），收到发布者的媒体帧后，只把它转发给该轨道的订阅者——这就是 SFU 的核心；发布者自身不在订阅集合里，因此**不会收到自己的回声**。
- **simulcast 与层选择**：同一路视频被编码成多个分辨率层（如 `fhd` 1080p / `hd` 720p / `sd` 360p）同时发给 SFU，SFU 按每个订阅者的网络情况只转发其中一层。这样上行虽发 3 层，但 SFU 能按需下发，弱网端只收低层，强网端收高层，避免「一慢全慢」。层选择依据订阅者上报的可用带宽，本实现用固定阈值保证**确定、可断言**：`>=2000kbps -> fhd`、`>=800kbps -> hd`、`否则 sd`；若某轨道未提供所要求的层，则退到可用层中不高于目标码率的最高层（都不满足时退到最低可用层）。
- **跨端 SDP 差异与互通要点**：浏览器、小程序、Android 的 WebRTC 栈并不完全一致——小程序只提供 `live-pusher`/`live-player`（内部封装 RTC，SDP 不可见）、Android 常用原生 `PeerConnection`、浏览器走标准 `RTCPeerConnection`。三者协商时可能出现：
  - 编解码集合不同（浏览器偏好 `VP8/VP9/AV1`，部分端只支持 `H264`）；
  - H.264 的 `profile-level-id`、`packetization-mode` 不一致（需统一到 `42e01f`/`mode=1` 基线）；
  - 方向属性（`sendonly`/`recvonly`/`sendrecv`）与 `setup` 角色（`actpass`/`active`/`passive`）默认值不同。
  互通的关键是**服务端只负责路由，把媒体编解码/参数协商尽量统一到公共子集**；本服务端用 JSON 模拟媒体，因此平台差异只体现在 `platform` 字段与 roster 展示上，用于验证「不同端能进同一房间并互相收发」。
- **弱网降级策略**：除了 simulcast 选层，生产实践还包括——按上报带宽/丢包动态切层、`REMB`/`TWCC` 带宽估计、丢包重传(NACK)、前向纠错(FEC)、动态帧率与码率上限。本实现把「上报带宽 -> 选层」这条主链路做成确定性逻辑，便于自动化断言。

## 目录结构

```
modules/L3-06-rtc-multiparty/
├── CMakeLists.txt            # 注册 CTest：L3-06.multi_practice
├── README.md
├── server/
│   └── multi_server.js       # 零依赖 WebSocket 服务端：信令 + SFU 转发 + 弱网选层
├── tests/
│   └── multi_test.js         # 进程内测试：4 端 join/roster/转发/选层/断线
└── scripts/
    └── multi_practice.ps1    # 用 Invoke-AvNative 调 node 跑自测（UTF-8 BOM）
```

## 依赖

- **Node.js**（运行多人服务端与测试；用 Node 内置全局 `WebSocket` 客户端，**不需要 `npm install`**，无任何第三方依赖）；
- 服务端为纯 `http` + `crypto` 手写 RFC6455 帧，**零第三方依赖**。

## 构建与运行

```powershell
# 1) 直接跑进程内自测（port=0 由 OS 分配，避免端口冲突）
node modules/L3-06-rtc-multiparty/tests/multi_test.js

# 2) 通过 PowerShell 脚本跑（断言退出码 0 且输出含 multi_practice PASS）
powershell -NoProfile -ExecutionPolicy Bypass `
  -File modules/L3-06-rtc-multiparty/scripts/multi_practice.ps1

# 3) 手动起服务端（默认 8620，可传端口；port=0 时由 OS 分配并打印实际端口）
node modules/L3-06-rtc-multiparty/server/multi_server.js 8620
# 启动后打印： MULTI_READY ws://127.0.0.1:8620
```

服务端作为模块使用：

```javascript
const { startMultiServer } = require('./server/multi_server.js');
startMultiServer(0, (err, port) => console.log('listening on', port));
```

## 预期输出（实测）

`node tests/multi_test.js` 真实输出（退出码 0）：

```
[ok]   4 端 join 同一房间，roster 含 4 个 peer
[ok]   roster 含各端 platform  -- {"A":"browser","B":"miniprogram","C":"android","D":"browser"}
[ok]   A 发布 v1（带 fhd/hd/sd 三层）
[ok]   B/C/D 均订阅 v1 成功
[ok]   B/C/D 收到 A 转发的 media  -- B=3 C=3 D=3
[ok]   转发 seq 递增（服务端按轨道自增）  -- seqs=[1,2,3]
[ok]   发布者 A 不收到自己的媒体回声  -- A.media=0
[ok]   B 上报 500kbps -> 选择 sd 层
[ok]   C 上报 3000kbps -> 选择 fhd 层
[ok]   弱网后转发给 B 的 media 带所选层(sd)
[ok]   D leave 后其余 peer 收到 roster(3 个)
[ok]   roster(3) 不再包含 D  -- ["A","B","C"]
multi_practice PASS
```

`scripts/multi_practice.ps1` 真实输出末尾（退出码 0）：

```
== 多人实时通话系统自测（Node WebSocket 客户端模拟 4 端）==
...（同上 12 条 [ok]）
multi_practice PASS

multi_practice PASS
```

## 踩坑清单

- **发布者会收到自己的回声**：SFU 转发时必须把发布者从订阅者集合里排除（或按 `peerId` 过滤），否则本地会听到自己说话，本测试专门断言 `A 不收到 media`；
- **用固定端口导致冲突**：并行测试或多实例时写死端口会 `EADDRINUSE`；测试与脚本一律用 `port=0` 让 OS 分配，再从回调/`server.address().port` 取实际端口；
- **掩码方向搞反**：RFC6455 规定客户端->服务端的帧必须带掩码、服务端->客户端不加掩码；实现解析时要按 4 字节循环异或解掩码，否则解析出乱码 JSON 而静默失败；
- **层选择阈值不统一**：如果不同端用不同阈值，切换点会在两端不一致导致抖动；把阈值集中成常量（本实现 `2000/800`）保证确定性，便于断言与复用；
- **订阅顺序与发布顺序竞争**：若订阅者先于发布者到达，`subscribe` 时轨道还不存在会报错；生产需做「先订阅后发布」的占位订阅或订阅补偿，本演示用「先发布再订阅」的确定顺序；
- **断线不清理 = 幽灵成员**：socket `close`/`error` 时若不删 `room.peers` 及其订阅、发布的轨道，roster 会残留已离开的端；务必在关闭回调里做幂等清理（本实现用 `peer.cleaned` 防止重复清理）；
- **roster 只发给新人**：只在 join 时给新人回一份名单不够，其余端不会知道有人进出；应在 join/leave 时**向全房间广播**整个 roster；
- **平台字段只做展示**：服务端不解析真实 SDP，`platform` 仅用于演示多端互通与 roster 展示；真正的跨端编解码协商在客户端完成，服务端不能替客户端改 SDP。

## 实测环境

| 项 | 值 |
|---|---|
| OS | Windows 10 (x64) |
| Node.js | v24.16.0（内置全局 `WebSocket` 客户端，无需 npm 包） |
| 多人服务端 | 自研零依赖（http + crypto 手写 WebSocket 帧），`port=0` 由 OS 分配 |
| 测试 | 进程内 `startMultiServer(0,...)` + 4 个 Node WebSocket 客户端 |
| PowerShell | Windows PowerShell 5.1（脚本 UTF-8 with BOM） |
