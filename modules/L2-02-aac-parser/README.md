# L2-02 AAC 音频码流解析（ADTS 头部解构）

素材依据：`article/023`（视音频数据处理：AAC 音频码流解析）

## 目标

理解 **AAC 裸流（`.aac`）由 ADTS 帧拼接而成**：每帧以 7 字节（无校验时）ADTS 头开头，
头里描述了 profile（对象类型）、采样率、声道数、帧长等关键信息。用一个自研命令行分析器
`aac_parser` 逐帧解构 ADTS 头，回答「这段 AAC 裸流的采样率/声道/时长到底是多少」，
不依赖容器与外部库。

## 核心概念（工具实现依据）

- **同步字 syncword（12 bit = 0xFFF）**：ADTS 帧的分隔标志，表现为字节流中「首字节 `0xFF`、
  次字节高 4 位为 `0xF`」（实测首 2 字节为 `FF F1`）。
- **ADTS 头部字段（按比特顺序，MSB 优先）**：
  | 字段 | 位宽 | 含义 |
  |---|---|---|
  | syncword | 12 | 恒为 `0xFFF` |
  | MPEG version | 1 | `0`=MPEG-4，`1`=MPEG-2 |
  | layer | 2 | 恒为 `00` |
  | protection_absent | 1 | `1`=无 CRC 校验（头 7 字节），`0`=有 CRC（头再 +2 字节） |
  | profile | 2 | 音频对象类型：`0`=Main、`1`=LC、`2`=SSR、`3`=LTP |
  | sampling_frequency_index | 4 | 采样率查表索引 |
  | channel_configuration | 3 | 声道配置 |
  | frame_length | 13 | 整帧字节数（**含 ADTS 头**） |
  | number_of_raw_data_blocks | 2 | 帧内原始数据块数 |
- **采样率查表**：`0..12` → `96000 / 88200 / 64000 / 48000 / 44100 / 32000 / 24000 /
  22050 / 16000 / 12000 / 11025 / 8000 / 7350`；`13/14` 保留，`15` 为显式位置（本工具不处理）。
- **每帧采样数** = `1024 * (number_of_raw_data_blocks + 1)`；**时长** = 总采样数 / 采样率。
- **ADTS vs ASC**：AAC 裸流每帧带 ADTS 头；MP4 内的 AAC 去掉 ADTS 头，改用 `esds` 里的
  **AudioSpecificConfig(ASC)** 描述（见 L1-09）。故本工具只适用于 ADTS 裸流。

## 子命令

```
aac_parser <input.aac>   扫描 ADTS 帧，解构首帧头部并汇总帧数 / 总采样数 / 时长
```

退出码：`0` 成功解析到至少一个 ADTS 帧；`1` 参数/文件错误；`2` 未发现 ADTS 同步字。

## 依赖

- 便携工具链（gcc + ffmpeg/ffprobe），见仓库根 README；
- 测试素材由 `scripts/aac_parse_practice.ps1` 用 ffmpeg `sine` + 内置 `aac` 编码器自产
  （440Hz / 2s / 44100Hz / 单声道 / 64kbps，即 AAC-LC），无需外部文件。

## 构建与运行

```powershell
powershell -NoProfile -File tools/build.ps1

# 单独跑本模块测试
powershell -NoProfile -File modules/L2-02-aac-parser/scripts/aac_parse_practice.ps1 build/bin/aac_parser.exe
```

## 预期输出（实测）

`scripts/aac_parse_practice.ps1` 打印 4 个实验段并断言：

1. **生成素材**：ffmpeg 产出 ADTS 裸流，首 2 字节应为 `FF F1`（同步字）；
2. **解构 ADTS**：`aac_parser` 解析出 `sample_rate=44100`、`channels=1`、`profile=LC`，
   且 `总采样 = 帧数 * 1024`；
3. **ffprobe 交叉复核**：`codec_name=aac`、`sample_rate=44100`、`channels=1` 与解析结果一致；
4. **踩坑用例**：把不含同步字的数据喂给分析器，返回退出码 `2` 并提示缺少 ADTS 同步字。

`aac_parser` 典型输出（对 440Hz/2s/44100Hz/单声道 测试片）：

```
AAC: profile=LC sample_rate=44100 channels=1 frame_length=203 (first frame)
Frames: 88 TotalSamples: 90112 Duration: 2.043s
SyncErrors: 0
```

> 说明：源为 2s@44100 = 88200 采样，AAC 每帧 1024 采样，向上取整得 88 帧 → 90112 采样 →
> 2.043s（多出的部分是编码器 priming/padding 帧）；`SyncErrors: 0` 表示整条裸流均能按
> `frame_length` 顺序无缝拼接，未发生同步丢失。

最终打印 `aac_parse_practice PASS`，产物在 `build/_artifacts/L2-02-aac-parser/`。

## 踩坑清单

- **ADTS ≠ ASC**：MP4 内的 AAC 是 ASC（无 ADTS 头），直接喂给本工具会因找不到 `0xFFF`
  返回退出码 `2`；需先 `-f adts` 导出（或 `-bsf:a aac_adtstoasc` 反向转换，见 L1-09）。
- **`frame_length` 含头**：该字段是**整帧**字节数（7 字节头 + payload），若误当成纯 payload
  长度会逐帧错位，很快失去同步。
- **头长 7 还是 9 字节**：`protection_absent=0` 时头另有 2 字节 CRC；按固定 7 字节解析会错位。
- **payload 中的伪同步字**：AAC 载荷里可能恰好出现 `0xFFF`，因此**必须按 `frame_length`
  顺序前进**，而不是在整段数据里盲搜同步字，否则会把载荷中的巧合字节误判为帧头。
- **采样率索引 15**：表示「显式采样率」，需从头部之后额外读取 24 bit，易被忽略（本工具不处理，返回 0）。
- **`channel_configuration` 未必等于声道数**：`0` 表示「在 AOT 中另行定义」，`7` 表示 8 声道
  （7.1）；仅常见配置（如 `1`=单声道）才与声道数一致。
- **时长含 priming**：AAC 编码器会引入 priming/padding 帧，解析时长常略大于名义时长（2s → 2.043s），
  属正常现象。

## 实测环境

| 项 | 值 |
|---|---|
| OS | Windows 10 19044 (x64) |
| 编译器 | gcc 16.2.0 (w64devkit 2.11.0) |
| ffmpeg | N-129130 (BtbN win64-gpl) |
