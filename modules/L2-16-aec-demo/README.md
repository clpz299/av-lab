# L2-16 Speex 回声消除代码分析（NLMS AEC）

素材依据：`article/003`（Speex 回声消除代码分析）

## 目标

用纯 C 单文件工具 `aec_demo` 实现一个**回声消除（AEC, Acoustic Echo Cancellation）内核**，把 Speex 里那套“自适应滤波估计回声路径”的思路，落到最朴素的 **NLMS（归一化最小均方）** 逐样本算法上，并在**确定性合成数据**上定量回答一个问题：滤波器学习之后，到底消掉了多少回声（用 **ERLE** 衡量）。

- 工具本身不依赖任何第三方库，只用到 `libm`（`exp`、`log10`）；
- 合成场景固定随机种子，**跨运行输出完全一致**，便于回归；
- 指标 ERLE 可复现、可断言，天然适合做端到端验证。

## 核心概念（工具实现依据）

- **AEC 场景**：远端说话人的声音经扬声器播放后，又被本地麦克风拾到，形成**回声**。AEC 的目标是从麦克风信号 `mic[n]` 中“减掉”这段回声，只留下近端（本地）语音。回声路径（扬声器→房间→麦克风）可近似为一个线性 FIR 冲激响应 `h`，回声即远端参考信号 `x` 与 `h` 的卷积 `(x*h)[n]`：

  ```
  mic[n] = (x*h)[n] + v[n]        // v[n] 为近端信号/噪声
  ```

- **自适应滤波**：真实 `h` 未知，用一个长度 L 的滤波器 `h_hat` 去逼近它，估计回声 `y_hat[n]=sum_k h_hat[k]*x[n-k]`，残差 `e[n]=mic[n]-y_hat[n]`。残差越小，说明 `h_hat` 越接近 `h`，消回声越干净。
- **NLMS 更新公式**（本工具核心）：逐样本按梯度方向修正 `h_hat`，并用参考信号功率做归一化，使步长对信号幅度不敏感：

  ```
  h_hat[k] += mu * e[n] * x[n-k] / (eps + sum_j x[n-j]^2)
  ```

  其中 `mu` 为步长（学习率，`0<mu<2` 稳定），`eps` 为分母保护项（防止参考信号静音时除零）。相比标准 LMS，这里的“除以参考功率”就是 NLMS 的“N（Normalized）”。
- **与 Speex 的呼应**：Speex 的 AEC 用的是 **MDF（Multi-Delay Filter，多延迟分段频域自适应滤波）**——把长滤波器切成若干块、在频域用 FFT 做**分块乘法**以降低计算量（`article/003` 中的 `spx_fft`、重叠保留法、`W += PHI` 更新）；其更新本质仍是 LMS：**`步长 × 误差 × 远端`**。本工具把“分块+频域”简化为“时域逐样本”，保留同一个灵魂公式：`h_hat += mu * e * x / norm`。Speex 用 `power_1/ prop` 做**逐频点归一化步长**，对应这里的**全局归一化**；Speex 的**前景/背景双滤波器**、`leak_estimate` **双讲检测** 与 `RER` 残余回声控制，是为真实双讲场景服务的工程化增强，本工具在单讲合成场景下从简。
- **ERLE（Echo Return Loss Enhancement）**：消回声增益，定义为处理前后回声能量比的对数：

  ```
  ERLE = 10 * log10( sum(mic^2) / sum(e^2) )    [dB]
  ```

  只取**跳过收敛前 1/4 的后 3/4 段**统计（前段滤波器尚未收敛，会把指标拉低）。ERLE 越大表示消回声越彻底；`>10 dB` 视为有效收敛。

## 子命令

```
aec_demo [filter_len] [mu]    默认 filter_len=64, mu=0.5
```

输出（键名英文 ASCII）：

```
FilterLen: <L>
Mu: <mu>
Samples: <N>
ERLE_dB: <值，2 位小数>
Converged: yes|no
OK
```

退出码：`0` 成功；`1` 参数错误（负数/0/非数值）；`2` 算法未收敛（ERLE_dB <= 0，理论不应发生）。

## 依赖

- 便携工具链（gcc），见 `av-lab/` 仓库根 README；
- 工具本身为纯 C 单文件，**不依赖第三方库**，仅链接系统 `libm`；
- 测试全自动，无需任何外部素材（合成数据在程序内固定种子生成）。

## 构建与运行

用工具链 gcc 直接编译（自测方式）：

```powershell
. .\tools\avtool.ps1
New-Item -ItemType Directory -Force -Path build\bin | Out-Null
& $AvTool.Gcc -Wall -Wextra -std=c11 -O2 modules/L2-16-aec-demo/src/aec_demo.c -o build/bin/aec_demo.exe -lm

# 运行
build/bin/aec_demo.exe
build/bin/aec_demo.exe 128 0.8
```

模块自带 `CMakeLists.txt`，定义可执行目标 `aec_demo` 与测试 `L2-16.aec_practice`；在被注册进根 `CMakeLists.txt` 后即可由 `ctest -R L2-16` 触发。

单独跑本模块端到端脚本：

```powershell
powershell -NoProfile -ExecutionPolicy Bypass -File modules/L2-16-aec-demo/scripts/aec_practice.ps1 build/bin/aec_demo.exe
```

## 预期输出（实测）

默认参数（`filter_len=64, mu=0.5`）的实测 stdout：

```
FilterLen: 64
Mu: 0.50
Samples: 8192
ERLE_dB: 59.95
Converged: yes
OK
```

第二组参数（`filter_len=128, mu=0.8`）的实测 stdout：

```
FilterLen: 128
Mu: 0.80
Samples: 8192
ERLE_dB: 58.96
Converged: yes
OK
```

脚本 `scripts/aec_practice.ps1` 实测输出（末尾）：

```
== 1) 默认参数（filter_len=64, mu=0.5）：断言退出码 / OK / Converged ==
    ERLE_dB: 59.95
== 2) 提取 ERLE_dB 并断言 > 15 dB ==
    ERLE_dB = 59.95
== 3) filter_len=128 mu=0.8：断言退出码 0 且 ERLE 为正 ==
    ERLE_dB = 58.96
aec_practice PASS
产物目录: <repo>/build/_artifacts/L2-16-aec-demo
```

要点解读：

- 默认场景 ERLE ≈ **59.95 dB**，收敛判据 `>10 dB` 满足，实测显著超过脚本门槛 `>15 dB`；近端噪声极小（幅度 `1e-3`），故残差几乎等于近端噪声本身，理论 ERLE 上限很高；
- 加大到 `filter_len=128` 仍为 **58.96 dB**，说明更长滤波器在相同收敛段下同样稳定；数值细微差别来自随机序列与滤波器阶数的不同。

## 踩坑清单

- **除零**：参考信号可能出现连续静音，NLMS 分母必须加 `eps`，否则 `norm=0` 会得到 `inf/NaN` 让系数炸掉；
- **卷积边界**：`x[n-k]` 在 `n<k` 时索引为负，必须按 0 处理（等价于在 `x` 前补 L-1 个零），否则读到越界内存；
- **ERLE 统计段**：必须跳过收敛前段。若从 `n=0` 全段统计，未收敛期间残差很大，会把 ERLE 拉低甚至为负；
- **步长范围**：NLMS 稳定要求 `0<mu<2`；本工具只校验 `mu>0`，`mu` 过大（接近 2）会出现振荡不收敛；
- **固定种子**：`srand(12345)` 固定后 `rand()` 序列确定，工具输出才可复现；一旦改动取值顺序（如先生成噪声再生成 `h`），ERLE 数值会变，需同步更新 README 的实测值；
- **近端噪声量级**：`v[n]` 决定 ERLE 上限。若放大近端噪声，ERLE 会下降——这正对应真实场景“近端越大、消回声越难”；
- **滤波器长度与回声长度**：合成时 `h` 的长度严格等于 `filter_len`，AEC 才能完美建模回声；若真实回声路径长于滤波器，残留回声会使 ERLE 明显下降（Speex 用 MDF 分段来覆盖长时延）；
- **输出被插空行**：`Invoke-AvNative` 合并多行输出时会夹入空行，脚本不能按固定行号取值，必须用正则 `ERLE_dB:\s*(-?\d+(?:\.\d+)?)` 提取。

## 实测环境

| 项 | 值 |
|---|---|
| OS | Windows 10 19044 (x64) |
| 编译器 | gcc 16.2.0 (w64devkit) |
| 运行方式 | `powershell -NoProfile -ExecutionPolicy Bypass -File modules/L2-16-aec-demo/scripts/aec_practice.ps1 build/bin/aec_demo.exe` |
| 默认参数 ERLE_dB | 59.95 |
| filter_len=128/mu=0.8 ERLE_dB | 58.96 |
