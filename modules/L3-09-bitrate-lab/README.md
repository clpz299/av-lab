# L3-09 码率控制（CBR/VBR/ABR/发送方预估）

素材依据：`article/001`（WebRTC 发送方码率预估实现解析）、`article/002`（码率控制基本概念）

## 目标

把实时通信里「发送方该用多大码率发」这件事，抽成一台**不依赖任何第三方库、确定性可复现**的单文件 C 工具。它用一份硬编码的「到达时间 / 丢包序列」驱动，演示 WebRTC GCC（Google Congestion Control）思想的三件核心事情：

1. **基于到达延迟趋势的过载检测**（Trendline / 到达时间滤波 + 最小二乘拟合直线斜率）；
2. **基于丢包率的码率下调**；
3. **AIMD 码率调整**：过载乘性减、欠载乘性增，输出 `increase` / `hold` / `decrease` 决策。

再用一个**令牌桶（token bucket）**模拟发送端整形，回答「目标码率给定后，实际发出去的平均码率是多少」。

## 核心概念（工具实现依据）

### 码率控制的四种模式（来自 `article/002`）

- **CRF / CQP**：恒定质量 / 恒定 QP，瞬时码率随场景复杂度波动，**不约束平均码率**；
- **ABR（平均码率）**：以文件/时段的平均码率为目标，瞬时码率可波动；
- **CBR（恒定码率）**：码率保持恒定，x264 用 `--vbv-maxrate --vbv-bufsize` 在 VBR 基础上加限制来逼近。

> 实时通信里没有「文件」，控制目标是**随时间自适应地估计当前网络可用带宽**，本质是 ABR 的在线版本，再靠发送端整形（pacing/token bucket）让瞬时发送速率服从目标码率。

### 延迟梯度 → 网络状态（来自 `article/001`）

发送两个包（组）的间隔记为 `Ds = Ts1 - Ts0`，接收端接收间隔记为 `Dr = Tr1 - Tr0`，则**延迟梯度**

```
delta = Dr - Ds
```

若网络毫无抖动，`delta` 应恒为 0；现实中有抖动、排队、丢包，`delta` 会抖动。发送方只需比较**相邻包组**的 `delta`，**无需收发时钟对齐**（只比差值，单位一致即可）。据此把网络分成三态：

- `delta` 持续为正且超过动态门槛 → **OverUse（过载）**；
- `delta` 持续为负且低于门槛 → **UnderUse（轻载）**；
- 其余 → **Normal（正常）**。

判断以**包组**为单位（WebRTC pacing 默认 5ms 一组），单包测量误差太大、burst 发送会冲击网络。

### Trendline 滤波 + 最小二乘斜率

发送方估计默认用 **Trendline Filter**：对 `delta` 先做一阶平滑，再把「(时间点, 平滑后累计延迟)」散点用**最小二乘法**拟合成一条直线，**看斜率变化趋势**判断负载情况。本工具即：

- 平滑：`smoothed = 0.9 * smoothed + 0.1 * delta`；
- 累计：`acc += smoothed`；
- 每个评估窗口（本工具 `WINDOW_PACKETS = 4` 个包）对 `(到达时间, acc)` 做最小二乘拟合，得斜率 `slope`；
- `slope > OVERUSE_SLOPE` 判过载，`slope < UNDERUSE_SLOPE` 判欠载，否则正常。

> 本工具把 `delta` 的平滑与累计合到一起，相当于把「包组延迟梯度」和「累计延迟」用同一条趋势线表达——是对 GCC 的**近似简化**，但保留了「斜率趋势 → 过载/正常/欠载」的核心判据。

### AIMD 码率调整（来自 `article/001`）

- 过载时**乘性减**，取 `0.85 * rate`（文章：按 0.85 降低码率）；
- 欠载时**乘性增**，取 `1.08 * rate`（文章：乘性增期间每秒至多增加 8% 的码率）；
- 正常时**保持**；
- 估计码率被约束在 `[MIN_KBPS, MAX_KBPS] = [100, 3000]` kbps。

> 丢包也会触发下调：本工具每窗口统计丢包率，`> 10%` 时直接判 `decrease`（与延迟判据并列，取更保守者）。三条内置轨迹均无丢包，故丢包分支不触发，但逻辑每窗口都在计算。

### 令牌桶整形

令牌以 `rate` 速率注入桶中，桶容量 = 一个 `burst` 时长的令牌量（即允许一次突发）；发送每包 `PACKET_BYTES = 1200` 字节需消耗等量令牌，令牌不足则等待。起始满桶允许一次突发，长程平均发送速率被限定到 `rate`。由于起始满桶会额外多发一个 burst 的量，实测平均码率约为 `rate * (1 + burst/duration)`。

**确定性约定**：所有轨迹数据（每包单向延迟 `owd`、丢包标志）都硬编码在 `src/bitrate_tool.c` 顶部，无任何随机数；发包间隔固定 `SEND_INTERVAL_MS = 20ms`，`arrival = send + owd`。

## 子命令

```
bitrate_tool estimate --trace <overload|stable|underuse>
bitrate_tool token    --rate <kbps> --burst <ms> --duration <ms>
bitrate_tool selfcheck
```

- `estimate`：用内置轨迹跑估计算法，逐窗口打印 `Window:N EstKbps:... Decision:...`，末尾打印 `FinalKbps:...` / `Decision:...`；
- `token`：令牌桶模拟，打印 `TargetKbps/BurstMs/DurationMs/Packets/SentKB/AvgKbps`；
- `selfcheck`：内置断言（overload 应 `decrease`、underuse 应 `increase`、stable 应 `hold`、令牌桶平均码率 ≈ 目标），全过打印 `PASS`。

退出码：`0` 成功；`1` 参数错误；`2` 自检失败。

## 依赖

- 便携工具链（gcc），见仓库根 README；
- 本工具为纯 C 单文件，**不依赖 ffmpeg / 任何第三方库**，测试也不需要外部素材。

## 构建与运行

```powershell
powershell -NoProfile -File tools/build.ps1

# 单独跑本模块测试
powershell -NoProfile -ExecutionPolicy Bypass -File modules/L3-09-bitrate-lab/scripts/bitrate_practice.ps1 build/bin/bitrate_tool.exe
```

手工调用示例：

```powershell
build/bin/bitrate_tool.exe estimate --trace overload
build/bin/bitrate_tool.exe estimate --trace stable
build/bin/bitrate_tool.exe estimate --trace underuse
build/bin/bitrate_tool.exe token --rate 500 --burst 100 --duration 2000
build/bin/bitrate_tool.exe selfcheck
```

## 预期输出（实测）

`scripts/bitrate_practice.ps1` 依次执行：`estimate` 三条轨迹 -> 断言决策与码率走向 -> `token` 断言平均码率在目标 ±10% -> `selfcheck` 断言内置自检全过，最后打印 `bitrate_practice PASS`。

`estimate --trace overload` 实测 stdout：

```
Trace: overload
InitKbps: 300
Window:1 EstKbps:255 Decision:decrease
Window:2 EstKbps:217 Decision:decrease
Window:3 EstKbps:184 Decision:decrease
Window:4 EstKbps:157 Decision:decrease
Window:5 EstKbps:133 Decision:decrease
FinalKbps:133
Decision:decrease
```

`estimate --trace stable` 实测 stdout：

```
Trace: stable
InitKbps: 300
Window:1 EstKbps:300 Decision:hold
Window:2 EstKbps:300 Decision:hold
Window:3 EstKbps:300 Decision:hold
Window:4 EstKbps:300 Decision:hold
Window:5 EstKbps:300 Decision:hold
FinalKbps:300
Decision:hold
```

`estimate --trace underuse` 实测 stdout：

```
Trace: underuse
InitKbps: 300
Window:1 EstKbps:324 Decision:increase
Window:2 EstKbps:350 Decision:increase
Window:3 EstKbps:378 Decision:increase
Window:4 EstKbps:408 Decision:increase
Window:5 EstKbps:441 Decision:increase
FinalKbps:441
Decision:increase
```

`token --rate 500 --burst 100 --duration 2000` 实测 stdout：

```
TargetKbps:500
BurstMs:100
DurationMs:2000
Packets:108
SentKB:126.562
AvgKbps:518.400
```

要点解读：

- 过载轨迹延迟梯度持续为正 → 每窗口 `decrease`，估计码率从 300 一路降到 133；
- 稳定轨迹梯度 ≈ 0 → 每窗口 `hold`，码率稳定在 300；
- 欠载轨迹梯度持续为负 → 每窗口 `increase`，码率从 300 升到 441；
- 令牌桶平均 `518.4 kbps`，高于目标 500 约 3.7%，来自起始满桶的一次突发（`500 * (1 + 100/2000) ≈ 525`），在 ±10% 容差内。

## 踩坑清单

- **延迟梯度比的是差值**：`delta = Dr - Ds`，只要收发单位一致就无需 NTP/时钟同步；误以为要同步时钟会引入不必要的复杂度；
- **单包而不是包组**：单个包的测量误差过大，真实 GCC 以包组为单位判断；本工具以 `WINDOW_PACKETS` 个包为一窗口做拟合，正是这一思想的简化；
- **斜率要对时间回归**：趋势线纵轴是「累计延迟」，横轴是「到达时间」；拿延迟对包序号回归会得到错误趋势（本工具横轴用到达时间，且利用了最小二乘对横轴平移不变的特性）；
- **过载 ≠ 一有延迟就判**：GCC 需要 `delta` 超门槛并**持续**一段 `overuse_time_th` 才算过载；本工具以「一个窗口的斜率」近似「持续」，窗口太小易抖动、太大反应慢；
- **门槛要动态**：`del_var_th` 静态过大不敏感、过小会把抖动误判为过载，真实实现会动态调整（出于与 TCP 竞争的公平性），本工具用固定门槛简化；
- **乘性增/减因子**：过载 `0.85`、欠载 `1.08`（每秒至多 +8%）都取自 `article/001`，写成其他值会改变收敛轨迹；
- **令牌桶起始满桶会多发一个 burst**：平均码率约 `rate*(1+burst/duration)`；想要更贴近目标可让 burst 远小于 duration，或让桶起始为空；
- **固定步进的粒度误差**：令牌桶以 1ms 步进、按整包发送，平均码率与目标存在与包大小同量级的偏差；断言容差取 ±10% 覆盖之；
- **`-Wall -Wextra` 零警告**：本工具刻意不引入 `math.h`（四舍五入手写、比较用差值取绝对值），单文件即编译即过；
- **PowerShell 脚本需 UTF-8 BOM**：脚本含中文，PowerShell 5.1 默认按 ANSI 读文件，缺 BOM 会整段解析报错；本仓库脚本一律存为 **UTF-8 with BOM**。

## 实测环境

| 项 | 值 |
|---|---|
| OS | Windows 10 19044 (x64) |
| 编译器 | gcc 16.2.0 (w64devkit 2.11.0) |
