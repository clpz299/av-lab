# L2-18 频域语音降噪算法实现（谱减法）

素材依据：`article/031`（一个频域语音降噪算法实现及改进方法）

## 目标

用**纯 C11 单文件、不依赖任何第三方库**实现一个经典的频域语音降噪算法——**谱减法（spectral subtraction）**：先在时域对信号做 STFT 分帧加窗，逐帧 FFT 到频域，在幅度谱上减去噪声估计，保留原相位再 IFFT，最后用 Hann 窗 overlap-add 重建。回答“谱减法到底能提升多少信噪比”。

为了方便定量验证，工具自带一个确定性合成的含噪语音场景（正弦谐波 + 白噪声），并分别计算降噪前后的 SNR，输出 **SNR 提升（Improvement_dB）**。

## 核心概念（工具实现依据）

- **STFT / 分帧加窗**：语音是短时平稳的，把长信号切成短帧、每帧乘窗后做 FFT，得到时频表示。本工具用 **Hann 窗**、窗长 `fft_size`、跳步 `hop = fft_size/2`（50% 重叠）。Hann 窗减少频谱泄漏与截断效应。
- **radix-2 FFT/IFFT**：自带**迭代式基-2 快速傅里叶变换**（位反转置换 + 蝶形运算）。正向用 `e^{-j2πk/N}`，逆向用 `e^{+j2πk/N}` 并除以 `N`，故要求 `fft_size` 为 2 的幂。
- **谱减法原理**：带噪信号 `y = s + n`，短时傅里叶变换后 `Y(ω) = S(ω) + N(ω)`。若噪声与语音不相关、且噪声功率谱可估，则用带噪幅度谱减去噪声幅度谱估计即可得到“干净”幅度谱：
  `|S| = max(|Y| - alpha * |N|, beta * |Y|)`。
- **过减因子 alpha 与谱底系数 beta**：`alpha`（本工具取 1.5）补偿噪声估计误差、抑制“音乐噪声”；`beta`（取 0.02）设置**谱底**，避免相减后出现负值/过度归零，保留一点残余能量使听感更自然。
- **噪声估计**：本场景噪声是白噪声（频谱平坦），而干净信号最高只有 1800 Hz。因此取高频纯噪区（> 2500 Hz）的**平均幅度谱**作为“已知噪声底”，比用“前若干帧均值”更稳——后者会把每帧都存在的恒定音调一并减掉，反而破坏语音。
- **保留相位 / overlap-add 重建**：相减只改幅度，相位沿用带噪相位 `Y/|Y|`（人耳对相位不敏感）。IFFT 回到加窗时域帧后，按 Hann 窗做 **overlap-add**，并逐点除以**窗平方累加和**归一化，保证无修改时可**精确重建**。
- **SNR 定义**：`SNR = 10 * log10( sum(clean^2) / sum((x - clean)^2) )`，对带噪信号与降噪输出各算一次，`Improvement = SNR_out - SNR_in`。

## 子命令

```
denoise_demo [fft_size] [noise_db]
    fft_size   FFT 点数，必须是 2 的幂，默认 512
    noise_db   噪声量级（视为输入信噪比 dB，越大噪声越弱），默认 5
```

退出码：`0` 成功；`1` 参数错误（`fft_size` 非 2 的幂/<=0/过小，或 `noise_db` 非法）；`2` 降噪异常（`Improvement_dB <= 0`，理论不应发生）。

## 依赖

- 便携工具链 gcc（w64devkit），见 `av-lab/` 仓库根 README；
- 仅需 C 标准库与 `libm`（数学函数），**无任何第三方依赖**；
- 测试数据由程序自身确定性合成，无需外部素材。

## 构建与运行

```powershell
# 直接用便携 gcc 编译（模块自带 libm）
. .\tools\avtool.ps1
& $AvTool.Gcc -Wall -Wextra -std=c11 -O2 -o build\denoise_demo.exe modules\L2-18-denoise-demo\src\denoise_demo.c -lm

# 端到端验证脚本（缺省自动在 build 目录找 exe，也可显式传路径）
powershell -NoProfile -ExecutionPolicy Bypass -File modules\L2-18-denoise-demo\scripts\denoise_practice.ps1 build\denoise_demo.exe
```

## 预期输出（实测）

`scripts/denoise_practice.ps1` 依次执行：默认参数运行 -> 断言退出码 0/含 `OK` -> 正则提取 `Improvement_dB` 并断言 `> 3` -> 断言 `SNR_out > SNR_in` -> 再以 `fft_size=1024` 跑一组，全部通过后打印 `denoise_practice PASS`。

默认参数（`denoise_demo`，fft_size=512 / noise_db=5）实测 stdout：

```
SampleRate: 44100
FFTSize: 512
NoiseDB: 5
Samples: 88200
SNR_in_dB: 5.01
SNR_out_dB: 14.79
Improvement_dB: 9.78
OK
```

`fft_size=1024`（`denoise_demo 1024`）实测 stdout：

```
SampleRate: 44100
FFTSize: 1024
NoiseDB: 5
Samples: 88200
SNR_in_dB: 5.01
SNR_out_dB: 16.88
Improvement_dB: 11.87
OK
```

要点解读：

- `SNR_in_dB≈5.01` 与设定 `noise_db=5` 一致，说明噪声量级标定正确；
- 默认参数 **Improvement_dB≈9.78 dB**（> 3 dB 阈值），`fft_size=1024` 时约 **11.87 dB**：频点更细、噪声底估计更集中，提升更明显；
- 该提升是“合成白噪声 + 已知噪声底”下的稳定值，真实语音受噪声非平稳、估计误差等影响一般略低。

## 踩坑清单

- **FFT 点数必须是 2 的幂**：迭代式 radix-2 蝶形要求 `fft_size` 为 2 的幂，传入 500 之类会返回退出码 1；
- **不去边界的 overlap-add 会 0/0**：Hann 窗两端为 0，首尾帧窗平方和接近 0，直接除会放大噪声甚至产生 NaN；本工具在信号两端补零（左 `fft_size/2`、右 `fft_size`），只取回中间原始区间，并逐点除以窗平方累加和；
- **Hann 窗在 50% 重叠下不是“窗平方”COLA**：窗本身满足 `w[i]+w[i+N/2]=1`，但 `w^2` 之和不恒定，所以必须按累加的窗平方和做归一化，否则重建幅度会周期性起伏；
- **噪声估计别把音调减掉**：若用“前若干帧幅度均值”做噪声估计，恒定存在的正弦分量会被当成噪声一起减去，导致语音（信号）被破坏；本工具改在**纯噪高频区**估计噪声底，规避该问题；
- **白噪声频谱才可当“平坦底”**：噪声底估计依赖白噪声频谱平坦这一前提；有色噪声需改用逐频点噪声估计（如最小值统计 Minimum Statistics、递归平均等）；
- **谱底 beta 不能省**：相减结果可能为负，不做谱底会出现“音乐噪声”且难以重建，`beta*|Y|` 给了一个能量下限；
- **过减因子 alpha 要折中**：alpha 太小噪声残留多，太大语音损伤重；1.0~2.0 是经验区间，本工具用 1.5；
- **相位不更新**：谱减法沿用带噪相位，属于近似，进一步可用 MMSE/维纳滤波等方法改进。

## 实测环境

| 项 | 值 |
|---|---|
| OS | Windows 10 (x64) |
| 编译器 | gcc 16.2.0 (w64devkit) |
| 编译选项 | -Wall -Wextra -std=c11 -O2（零警告） |
| 采样率 | 44100 Hz |
| 默认参数 | fft_size=512, noise_db=5 |
