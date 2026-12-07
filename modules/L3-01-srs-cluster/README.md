# L3-01 运营级流媒体服务器：SRS 集群

素材依据：`article/`（直播与流媒体服务器系列）、`av-lab` L1-11（RTMP 推拉流）、L1-12（HLS）、L1-13（WebRTC）

> **状态：脚手架（配置与架构文档，本机默认不构建运行）**
> SRS（Simple Realtime Server）是独立服务进程，通过可执行文件或 Docker 容器运行，
> 与本仓库的 C/C++ 构建、ctest 无关。本机（Windows）既没有 SRS 可执行文件、也没有 Docker，
> 无法端到端运行，故本模块**只提供配置骨架与架构文档**，不注册任何构建/测试目标；
> 顶层 CMake 仅做「依赖探测 + 状态提示」。所有配置与命令**未在本机验证**。

## 目标

把「单机 RTMP 服务」（见 L1-11）升级为一套**可横向扩展的运营级流媒体服务**：
用 SRS 搭出 **源站(origin) + 边缘(edge)** 两级集群，打通一条完整链路——

```
推流端 ──RTMP──▶ origin ──回源──▶ edge ──┬─ RTMP
                                         ├─ HTTP-FLV
                                         ├─ HLS
                                         └─ WebRTC
```

理解集群为什么存在（分担推流与拉流压力）、边缘如何回源、一路流如何被就地转成多种协议下发，
以及鉴权回调（HTTP hooks）在这条链路上的位置。

## 核心概念（骨架实现依据）

- **源站 / 边缘两级架构**：
  - **origin（源站）**：接收推流、持有原始流，是流量的「源头」；数量少、可用 io 多；
  - **edge（边缘）**：不接收推流，只在观众请求时向 origin **回源**取流，再做多协议分发；
    可水平扩展多台，贴近用户、分摊拉流压力。业务上常由 `up.xxx`（推流）与 `down.xxx`（播放）两个
    域名分别指向 origin 与 edge。
- **多协议输出**：同一路 RTMP 输入在 SRS 内被就地转封装/转发——
  - **RTMP**：低延迟互动直播（默认 1935）；
  - **HTTP-FLV**：走 HTTP 的长连接 FLV，浏览器播放友好（`http_remux`）；
  - **HLS**：切成 `.m3u8` + `.ts` 片段，兼容性最好、延迟较高（`hls`）；
  - **WebRTC**：超低延迟（亚秒级），由 `rtmp_to_rtc` / `rtc_server` 提供（默认 8000/udp）。
- **edge 回源（cluster mode remote）**：edge 的 `vhost` 里配 `cluster { mode remote; origin <ip:port>; }`，
  观众请求的流本地没有时，edge 自动向 origin 发 RTMP 拉流，拿到后转发给观众；一台 edge 可配多个
  origin 做故障切换。
- **源站集群（origin_cluster）**：多台 origin 通过 `cluster { mode local; origin_cluster on; coworkers ...; }`
  互相同步流信息，支撑**海量推流**；注意源站集群只做 RTMP，转 FLV 交给 edge。
- **鉴权回调（HTTP hooks）**：SRS 不支持在服务端写脚本，而是在推流/播放的关键节点回调业务服务器：
  `on_publish`/`on_unpublish`（推流）、`on_play`/`on_stop`（播放）。回调返回码 `0` 放行，非 `0` 拒绝。
  这是做「推流鉴权」「防盗链」「在线人数统计」的标准落点。
- **横向扩展**：加 edge 提升拉流容量；加 origin（配 origin_cluster）提升推流容量；前置 nginx 把
  播放请求负载均衡到多台 edge。

## 目录结构

```
L3-01-srs-cluster/
├── CMakeLists.txt            # 仅做 SRS/Docker 探测与状态提示（非构建目标）
├── README.md
└── config/                   # 集群配置骨架
    ├── srs.conf              # 源站(origin) SRS 配置：RTMP + HLS + HTTP-FLV + WebRTC + HTTP hooks 鉴权
    ├── docker-compose.yml    # 编排：1 origin + 2 edge（edge 回源 origin），内含 edge 配置
    ├── nginx-edge.conf       # nginx 反向代理/负载均衡到多台 edge（可选）
    ├── push_pull.sh          # 推/拉流命令骨架（Linux / macOS）
    └── push_pull.ps1         # 推/拉流命令骨架（Windows PowerShell）
```

## 依赖

- **SRS**（可执行文件，4.x / 5.x 均可）**或** **Docker**（推荐：用官方镜像 `ossrs/srs` 免编译）；
- 本机默认两者都**未安装**，因此本模块不参与构建与测试；
- 手动推/拉流验证还需 **ffmpeg / ffplay**（本仓库便携工具链已含）。

## 构建与运行

本机默认环境（无 SRS、无 Docker）下，顶层 CMake 打印状态并**跳过**：

```
[L3-01] 未检测到 SRS/Docker，跳过；本模块为脚手架，配置骨架见 config/
```

**方式 A：Docker（推荐）** —— 在 `config/` 目录下启动整个集群：

```bash
cd modules/L3-01-srs-cluster/config
docker compose up -d        # 启动 origin + edge1 + edge2
docker compose ps           # 查看容器状态
docker compose logs -f      # 跟踪日志（Ctrl+C 退出）
docker compose down         # 停止并删除容器
```

**方式 B：本地 SRS 可执行文件** —— 直接跑源站配置：

```bash
srs -c config/srs.conf
```

**推流 / 拉流（需本机有 ffmpeg）**：

```bash
# 1) 推流到 origin（RTMP 1935）：合成源 testsrc2 + 正弦音
ffmpeg -re -f lavfi -i testsrc2=size=640x360:rate=25 \
       -f lavfi -i sine=frequency=440 \
       -c:v libx264 -preset veryfast -tune zerolatency -g 50 \
       -c:a aac -f flv rtmp://127.0.0.1:1935/live/test

# 2) 从 edge 拉流：RTMP
ffplay rtmp://127.0.0.1:1936/live/test

# 3) 从 edge 拉流：HTTP-FLV
ffplay http://127.0.0.1:8181/live/test.flv

# 4) 从 edge 拉流：HLS
ffplay http://127.0.0.1:8181/live/test.m3u8
```

> 上述端口映射与命令骨架见 `config/docker-compose.yml`、`config/push_pull.sh`、`config/push_pull.ps1`。

## 关键流程

**推流 → edges 回源 → 多协议分发**：

1. **推流**：推流端（ffmpeg / OBS）把 H.264 + AAC 封成 FLV，经 **RTMP** 推到 **origin:1935**；
2. **观众请求 edge**：观众向 **edge** 请求某一路流（RTMP 或 HTTP 8080）；
3. **edge 回源**：edge 本地无此流 → 按 `cluster { mode remote; origin ...; }` 向 **origin:1935** 发起 RTMP 拉流；
4. **origin 转发**：origin 把该路流回送给 edge（一路 origin 可同时喂多台 edge）；
5. **多协议分发**：edge 拿到流后就地转封装下发——
   - RTMP 客户端 → 原样 RTMP；
   - HTTP-FLV 客户端 → `http_remux` 转成 `.flv`；
   - HLS 客户端 → `hls` 切成 `.m3u8` / `.ts`；
   - WebRTC 客户端 → `rtmp_to_rtc` 转成 RTC（8000/udp）；
6. **鉴权**：推流/播放前 SRS 经 `http_hooks` 回调业务服务器（`on_publish`/`on_play`），返回码 `0` 放行、非 `0` 拒绝。

## 踩坑清单

- **本机无 SRS/Docker**：本模块**无法端到端验证**，只能提供骨架；需先装 Docker 或使用官方镜像；
- **http_hooks 回调不可达**：钩子开着但回调服务没起时，SRS 会**拒绝推流/播放**（返回非 0）。测试期要么先起回调服务，要么临时关闭 `http_hooks`。这也是 **edge 不能照搬 origin 配置**的原因——edge 只做回源分发，不需要钩子；
- **edge 未配 `cluster mode remote`**：edge 收到请求后不会回源，表现为无流/播放失败；
- **WebRTC 收不到**：`rtc_server` 的 `candidate` 必须是客户端**可直连**的地址（本机 `127.0.0.1` 或局域网 IP），否则 SDP 里协商出的地址不可达；
- **HLS 起播慢**：首个切片要等 `hls_fragment`（如 2s）生成后才写出 `.m3u8`，别误以为没生效；
- **宿主机端口冲突**：1935/8080/1985 已被占用会导致容器启动失败，改用其它映射端口；
- **edge 跨机访问 origin**：Docker 网络里用服务名 `origin:1935`；跨物理机部署要换成 origin 的真实 IP:1935，并放行防火墙；
- **HLS ts 序号复位**：容器重启后切片序号可能复位，老播放器缓存旧 m3u8 会出现「卡住/回放」。

## 实测环境

| 项 | 值 |
|---|---|
| OS | Windows 10 (x64) |
| SRS 可执行文件 | **未安装**（本机默认环境） |
| Docker | **未安装**（本机默认环境） |
| ffmpeg / ffplay | 便携工具链（BtbN win64-gpl），本模块仅作命令骨架引用 |
| 状态 | 脚手架：配置与架构文档随仓库提供，本机**未端到端验证** |
