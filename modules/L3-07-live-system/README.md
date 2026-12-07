# L3-07 端到端直播系统（采集→推流→CDN→拉流）

素材依据：`article/008`（流媒体协议介绍，HLS/CDN 段）；`modules/L1-12-hls`（HLS 切片与 m3u8）、`modules/L1-11-rtmp`（本地直播/推拉流）、`modules/L3-02-webrtc-sfu`（零依赖 Node 服务端 + Node 测试写法）。

## 目标

把直播链路最关键的一环——**CDN 分发**——用一个**零第三方依赖**的迷你系统端到端演示清楚：

```
主播端(推流) --> 源站 origin --> CDN 边缘 edge --> 客户端拉流
   采集/打包           静态托管          缓存 + 按需回源        HTTP 拉取
```

- 用 ffmpeg 把一段已知时长的视频切成 HLS（`.m3u8` + 一串 `.ts`），落到源站目录，视为「已经推好的直播内容」；
- `server/origin_server.js`：HTTP **源站**，托管 origin 目录里的 m3u8/ts；
- `server/edge_server.js`：HTTP **CDN 边缘节点**，带本地缓存——**命中直接返回，未命中回源拉取并落盘缓存**，并统计回源次数与命中次数；
- `tests/live_test.js`：同进程启动 origin 与 edge（端口用 `0` 由 OS 分配），从边缘连续拉取 m3u8 与全部 ts **两轮**，断言缓存与回源行为。

它回答的是：**第一次访问为什么慢（回源）、第二次为什么快（命中缓存），CDN 边缘到底缓存了什么。**

## 核心概念（实现依据）

- **CDN 的本质是「缓存 + 就近」**：源站只有一份内容，却要服务海量用户。CDN 在各地部署**边缘节点**，把内容缓存到离用户最近的地方。用户请求先到边缘：**命中（HIT）** 直接返回，**未命中（MISS）** 才**回源**去源站拉一份并缓存下来，之后同区域的用户都能命中。
- **按需回源（pull / lazy caching）**：边缘不是预先同步全量内容，而是「用户要什么、拉什么、缓存什么」。第一次访问必然回源（消耗源站带宽），第二次起命中（省带宽、降延迟）。
- **HLS 与 CDN 天然契合**：HLS 把直播流切成一个个小 `.ts` 文件，由 `.m3u8` 播放列表索引。每个 `.ts` 都是**可缓存的静态资源**，客户端不断取新的 m3u8 和 ts 即可直播——这正是 HTTP + CDN 能承载直播的原因（相比 RTMP 需要一个长连接，HLS 走的就是普通 HTTP 缓存体系）。
- **回源次数 vs 命中次数**：本系统用三个计数器量化边缘行为：
  - `edgeHits`：边缘缓存命中次数（直接由边缘响应的次数）；
  - `edgeMiss`：边缘缓存未命中次数；
  - `originHits`：**回源次数**（边缘向源站发起拉取的次数）。
  正常情况 `originHits == edgeMiss`（每次未命中都对应一次回源）；同一批资源被请求两轮时，第一轮 `edgeMiss = originHits = 资源数`、`edgeHits = 0`，第二轮 `edgeHits = 资源数`、`edgeMiss`/`originHits` 不再增长。
- **缓存键是 URL 路径**：边缘把请求路径映射为缓存目录下的文件（如 `/seg_000.ts` -> `{cacheDir}/seg_000.ts`）。`m3u8` 本身也被缓存，第二轮连同列表一起命中。
- **可测性：port=0**：测试里 `startOriginServer(dir, 0, cb)` / `startEdgeServer(originBase, cacheDir, 0, cb)` 都由 OS 分配随机端口，并经回调把真实端口回传，避免端口冲突、便于并行。

## 目录结构

```
modules/L3-07-live-system/
├── CMakeLists.txt              # 无 C/C++ 目标，仅注册 PowerShell 驱动的 Node 测试
├── README.md                   # 本文档
├── server/
│   ├── origin_server.js        # 零依赖 HTTP 源站（静态托管 origin 目录的 m3u8/ts）
│   └── edge_server.js          # 零依赖 CDN 边缘（本地缓存 + 按需回源 + 命中/回源统计）
├── tests/
│   └── live_test.js            # 同进程启动 origin+edge(port=0)，两轮拉流 + 断言
└── scripts/
    └── live_practice.ps1       # PowerShell 入口：ffmpeg 产 HLS + 运行 node 测试 + 断言
```

## 依赖

- **Node.js**（运行源站/边缘与测试；全部用 Node 内置 `http` / `fs`，**无需 npm install**，零第三方依赖）；
- **ffmpeg**（仅测试脚本用它生成 HLS 素材，运行服务不需要）；
- **PowerShell**（脚本入口，用于 CMake/CTest 驱动）。

## 构建与运行

```powershell
# 直接跑 Node 测试（同进程启动 port=0，OS 分配随机端口）
node modules/L3-07-live-system/tests/live_test.js

# 用 PowerShell 脚本入口跑（含 ffmpeg 产素材、断言与输出）
powershell -NoProfile -ExecutionPolicy Bypass -File modules/L3-07-live-system/scripts/live_practice.ps1

# 通过 CTest 跑本模块用例
ctest -R "L3-07" -V

# 手动起一套（先源站、再边缘；端口可自定）
node modules/L3-07-live-system/server/origin_server.js build/_artifacts/L3-07-live-system/origin 8621
node modules/L3-07-live-system/server/edge_server.js http://127.0.0.1:8621 build/_artifacts/L3-07-live-system/edge-cache 8622
```

导出的接口：

| 接口 | 说明 |
|---|---|
| `startOriginServer(dir, port, cb)` | 启动源站，托管 `dir`；`port=0` 时 `cb(actualPort)` 回传真实端口 |
| `startEdgeServer(originBase, cacheDir, port, cb)` | 启动边缘，缓存到 `cacheDir`、回源到 `originBase`；`cb(actualPort)` 回传真实端口 |
| `edge.getStats()` | 返回 `{ edgeHits, edgeMiss, originHits }` 计数快照 |

## 预期输出（实测）

`scripts/live_practice.ps1` 依次执行：ffmpeg 生成 4s / 1 秒一片的 HLS 到 origin -> `node tests/live_test.js` 启动 origin+edge 并从边缘拉流两轮 -> 断言退出码 0，最后打印 `live_practice PASS`。

`node tests/live_test.js`（4 个 ts 分片，Node.js v24.16.0 实测）：

```
OriginReady http://127.0.0.1:52001
EdgeReady http://127.0.0.1:52002
[ok]   源站素材就绪  -- reuse existing HLS
[ok]   m3u8 解析出分片  -- segments=4
[ok]   首轮全部 MISS 并回源  -- EdgeHits=0 EdgeMiss=5 OriginHits=5
[ok]   次轮全部 HIT 且不再回源  -- EdgeHits=5 EdgeMiss=5 OriginHits=5
[ok]   两轮拉取内容字节一致  -- m3u8 + 4 ts
[ok]   edge 缓存目录已落盘文件  -- cacheFiles=5
EdgeHits:5
EdgeMiss:5
OriginHits:5
live_practice PASS
```

要点解读：

- `segments=4`：4s / 1 秒一片，恰切成 4 个 ts；加上 m3u8 共 `1 + 4 = 5` 个资源；
- 首轮 `EdgeHits=0 EdgeMiss=5 OriginHits=5`：缓存为空，5 个资源全部未命中、逐一回源；
- 次轮 `EdgeHits=5 EdgeMiss=5 OriginHits=5`：5 个资源全部命中（`EdgeHits` 增长到 5），`EdgeMiss`/`OriginHits` 保持不变（**不再回源**）；
- `EdgeHits:5 EdgeMiss:5 OriginHits:5`：ASCII 键值统计，便于脚本/人工核对。

## 踩坑清单

- **固定端口会冲突**：测试用 `port=0` 监听随机端口（OS 分配），再把真实端口经回调回传；裸用固定端口，多实例/CI 并行必撞。
- **首轮要先清缓存**：测试开始会 `fs.rmSync(cacheDir, { recursive: true })`，否则上一轮遗留的缓存会让「首轮全 MISS」的断言失败。
- **缓存键要用 URL 路径而非整串 URL**：边缘按 `/seg_000.ts` 映射到 `cacheDir/seg_000.ts`；直接用完整 URL 当文件名会因含 `:` `/` 而写盘失败。
- **目录穿越要挡**：把请求路径用 `path.resolve(root, '.' + urlPath)` 解析后再校验是否仍在 `root` 之下，否则 `../` 可读到缓存目录之外的文件。
- **回源拉取要不落空**：边缘对源站返回非 200 要判失败（本实现回 502），否则会把错误页当成内容缓存下来。
- **m3u8 也要缓存**：`.ts` 会被频繁请求容易被想到，但 `.m3u8` 同样是静态资源、同样该缓存；漏缓存会让每轮都回源一次列表。
- **缓存写盘要先建目录**：`cacheDir` 下若按子路径缓存，写文件前要 `fs.mkdir(dirname, { recursive: true })`。
- **HLS 切片受 GOP 约束**：`libx264` 默认 GOP 远大于 1s，`-hls_time 1` 会被关键帧约束而失效（4s 素材只切出 1 段）；要 1 秒一片必须固定关键帧间隔（`-g 25 -keyint_min 25 -sc_threshold 0`）。
- **PowerShell 脚本要用 UTF-8 with BOM**：脚本含中文字符串，无 BOM 的 UTF-8 在 Windows PowerShell 5.1 下会乱码；本脚本已落盘为 `EF BB BF` 开头。
- **Node 往 stderr 写日志**：PowerShell 5.1 在 `$ErrorActionPreference='Stop'` 下会把 stderr 误判为致命错误，故经 `Invoke-AvNative` 临时切到 `Continue`，再用 `$LASTEXITCODE` 判成败。

## 已知限制

- **本地静态 HLS 演示**：源站托管的是 ffmpeg 预生成的静态 HLS 切片（对应「已推好的一批内容」），未实现真正的实时收流（RTMP/SRT 推流）与滚动切片窗口；直播的「实时补齐新切片」需在此之上再加收流与切片打包环节。
- **单进程、单边缘**：origin 与 edge 跑在同一进程内、边缘只有一级、缓存无过期与淘汰（无 TTL/LRU），也不模拟多地域就近调度；真实 CDN 有分层缓存、回源合并、一致性哈希与多级调度。
- **无并发合并（collapse）**：多个并发请求同一未命中资源会各自回源；生产边缘会用「回源合并」只回源一次。
- **断言基于计数不变式**：测试核对的是 `EdgeHits/EdgeMiss/OriginHits` 计数与内容字节一致，未做真实码流解码校验（切片内容由 ffmpeg 保证）。

## 实测环境

| 项 | 值 |
|---|---|
| OS | Windows 10 19044（x64） |
| Node.js | v24.16.0（内置 `http`/`fs`，无需 npm 包） |
| ffmpeg | N-129130-gcd39c36377-20261119 (win64-gpl) |
| 运行方式 | `node tests/live_test.js`、`powershell -File scripts/live_practice.ps1` |
| 结果 | 6/6 断言通过，输出 `live_practice PASS`，退出码 0 |
