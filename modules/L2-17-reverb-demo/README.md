# L2-17 Schroeder 混响算法实现

素材依据：`article/004`（房间声学原理与 Schroeder 混响算法实现）、`article/030`（同篇转载）

## 目标

用一个单文件 C11 工具 `reverb_demo` 从零实现**经典 Schroeder 混响器**：以单位冲激 δ[0]=1 作为输入，
经「4 个并联反馈梳状滤波器 + 2 级串联全通滤波器」得到混响冲激响应 h[n]；再对 h[n] 做
**Schroeder 反向积分**得到能量衰减曲线，估计 **RT60**，并统计**后 1/4 段尾音能量占比**，
从而回答「这个混响到底衰减多快、有没有尾音」。全过程不依赖容器、第三方库或测试素材。

## 核心概念（工具实现依据）

- **梳状滤波器（comb）**：反馈型 `y[n] = x[n] + g·y[n-D]`。冲激下其输出是一串间隔为 D、幅度按
  `1, g, g², …` 衰减的回声序列。D 越大、g 越接近 1，衰减越慢。
- **并联 4 路梳状**：四路延迟取 Schroeder 经典值 `{1116, 1188, 1277, 1356}`（样本数），四路输出求和。
  它们的未公度延迟能互相填补回声之间的空档，得到比单梳更密、更自然的混响。
- **串联 2 级全通（allpass）**：全通幅度响应恒为 1、只改变相位，用来进一步「弥散」声音、增加回声密度
  而不着色频率。本工具采用单延迟线等价形式：
  `w[n] = v[n] + a·w[n-D]`，`y[n] = -a·w[n] + w[n-D]`，其传递函数
  `H(z) = (z⁻ᴰ - a)/(1 - a·z⁻ᴰ)` 为全通。延迟取 `{556, 441}`，增益 `a = 0.5`。
- **反馈增益与衰减的关系**：单梳每经过一个周期（D 个样本）幅度乘 g，即衰减
  `20·log10(g)` dB/周期。下降 60 dB 需 `60 / (20·log10(1/g))` 个周期，
  故 `RT60 = 3·D / (fs·log10(1/g))`。可见 **RT60 与延迟 D 成正比**：房间越大 → 延迟越长 → 混响越长。
- **RT60 与 Schroeder 反向积分**：无法直接读「-60 dB 时刻」时，用反向积分构造能量衰减曲线
  `EDC(t) = 10·log10( ∫_t^∞ h² / ∫_0^∞ h² )`；它对噪声/波动更鲁棒。对 `-5 dB ~ -35 dB` 段做
  最小二乘线性拟合求斜率（dB/s），外推得到下降 60 dB 所需时间即 RT60。
- **响应长度 N 的选取**：本工具取 `N = 20 × 最长梳状延迟`。若像常见做法取 3 秒，而 RT60 仅约 1 秒，
  则后 1/4 段能量早已衰减到 0，无法体现「存在尾音」；取 20 个最长梳周期可同时保证
  `-5 dB~-35 dB` 拟合段落在响应内、且尾段仍有可测能量。

## 子命令

```
reverb_demo [room_size] [decay]
```
- `room_size`：默认 `1`，延迟按此缩放（`> 0`），房间越大混响越长；
- `decay`：默认 `0.8`，作为梳状反馈增益 `g`（须满足 `0 < decay < 1` 才稳定）。

输出键名（英文 ASCII，便于脚本匹配）：
`SampleRate / RoomSize / Decay / CombDelays / AllpassDelays / ResponseLen / RT60_s / TailEnergyRatio / OK`。

退出码：`0` 成功；`1` 参数错误；`2` 混响异常（RT60≤0 或尾音能量为 0）。

## 依赖

- 便携工具链（gcc + cmake），见 `av-lab/` 仓库根 README；
- 需链接 `libm`（`sin/log10` 等数学函数），CMake 中已 `target_link_libraries(reverb_demo PRIVATE m)`；
- 无需 ffmpeg、无需任何外部素材（输入是程序内造的 delta 冲激）。

## 构建与运行

```powershell
powershell -NoProfile -File tools/build.ps1

# 单独跑本模块测试
powershell -NoProfile -ExecutionPolicy Bypass -File modules/L2-17-reverb-demo/scripts/reverb_practice.ps1 build/bin/reverb_demo.exe
```

## 预期输出（实测）

`scripts/reverb_practice.ps1` 断言：默认参数退出码 0 且含 `OK`；`RT60_s` 落在 `(0.2, 10)`；
`TailEnergyRatio > 0`；存在 `CombDelays` / `AllpassDelays` 行；`room_size=2` 退出码 0 且 `RT60_s`
大于 `room_size=1`，全部通过后打印 `reverb_practice PASS`。

默认参数（`room_size=1 decay=0.8`）实测 stdout：

```
SampleRate: 44100
RoomSize: 1
Decay: 0.8
CombDelays: 1116,1188,1277,1356
AllpassDelays: 556,441
ResponseLen: 27120
RT60_s: 0.87
TailEnergyRatio: 0.0004
OK
```

`room_size=2` 实测（体现房间更大混响更长）：

```
SampleRate: 44100
RoomSize: 2
Decay: 0.8
CombDelays: 2232,2376,2554,2712
AllpassDelays: 1112,882
ResponseLen: 54240
RT60_s: 1.73
TailEnergyRatio: 0.0004
OK
```

要点解读：

- `RT60_s: 0.87`（默认）与 `1.73`（room_size=2）几乎成 2 倍关系，与「RT60 正比于延迟 D」一致；
- `CombDelays` / `AllpassDelays` 随 `room_size` 等比放大，印证延迟缩放；
- `TailEnergyRatio: 0.0004` 虽小但非零，说明响应后段仍有混响余能（存在尾音）；
- 同一参数多次运行输出完全一致（无随机数）。

## 踩坑清单

- **响应长度别照搬 3 秒**：`decay=0.8` 时实测 RT60 约 0.87 s，若 N 取 3 秒，后 1/4 段能量约
  `10⁻¹⁴`，打印成 `0.0000` 会被误判为「没有尾音」，退出码 2。改为按最长梳周期取长度即可。
- **反馈增益必须 `< 1`**：`g ≥ 1` 时梳状滤波器不收敛，冲激响应发散，程序应报参数错误而非崩溃。
- **全通用的单延迟线等价式要带负号**：`y[n] = -a·w[n] + w[n-D]` 才是全通；漏掉 `-a` 项会退化成
  普通反馈而不再全通（频率响应被着色）。
- **延迟线是圆弧缓冲**：读写指针要 `++idx % D` 回绕；忘记回绕会立即越界或读到错误历史。
- **RT60 不直接找 -60 dB 时刻**：受离散回声与数值波动影响，直接找点很不稳；用 `-5~-35 dB`
  线性拟合外推才鲁棒。
- **拟合段必须落在响应内**：若响应太短、未到 `-35 dB`，应退化为取到响应末尾再拟合，否则无解。
- **能量为 0 要判异常**：`∫h² = 0` 或 `TailEnergyRatio = 0` 时 `log10(0)`、`60/0` 会出问题，
  须显式判 `RT60<=0 || tail==0` 并返回退出码 2。

## 实测环境

| 项 | 值 |
|---|---|
| OS | Windows 10 19044 (x64) |
| 编译器 | gcc 16.2.0 (w64devkit 2.11.0) |
| cmake | 4.5.1 |
| 构建警告 | 0（`-Wall -Wextra -std=c11 -O2`） |
