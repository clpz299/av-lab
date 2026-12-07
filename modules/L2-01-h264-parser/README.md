# L2-01 H.264 码流解析器（SPS/PPS 字段级解析）

素材依据：`article/022`（H.264 视频码流解析）、`article/042`（H.264 分析器）

## 目标

在 L1-05 的 NALU 列表工具之上再进一步：**不依赖容器与任何第三方库**，直接从 Annex-B 裸流中定位 SPS/PPS，用 Exp-Golomb 位读取逐字段解析 SPS，算出真实的**分辨率、帧率、profile/level**。回答“这段裸流到底是多少分辨率、多少帧率”。

## 核心概念（工具实现依据）

- **NALU 起始码**：Annex-B 用 `00 00 01`（3 字节）或 `00 00 00 01`（4 字节）分隔 NALU，扫描方式与 `h264_nalu` 一致；
- **NALU 头 1 字节**：`forbidden_zero_bit(1)` + `nal_ref_idc(2)` + `nal_unit_type(5)`；`type=7` 为 SPS、`type=8` 为 PPS；
- **RBSP 与防竞争字节**：SPS 的有效载荷是 RBSP，裸流里为避免出现起始码，会把 `00 00 00/01/02/03` 中的第 3 个字节插成 `03`；解析前须去防竞争（`00 00 03 -> 00 00`）；
- **指数哥伦布编码 Exp-Golomb**：SPS 大量字段用 `ue(v)`（无符号）与 `se(v)`（有符号）变长编码，需按“前导零个数”逐位解码；
- **编码尺寸 vs 显示尺寸**：`pic_width_in_mbs_minus1`、`pic_height_in_map_units_minus1` 得到的是 **16 的整数倍**的编码尺寸；真实显示宽高还要按 `chroma_format_idc` 决定的裁剪单位减去 `frame_cropping` 偏移。例如 640x360 会被编码成 640x368，再裁掉底部 8 行；
- **帧率**：来自 VUI `timing_info`，`fps = time_scale / (2 * num_units_in_tick)`（H.264 一个 frame 含 2 个 field tick）；无 VUI 时报 `unknown`。

## 子命令

```
h264_parser <annexb.h264>    解析首个 SPS/PPS，输出 profile/level/宽高/帧率等字段
```

退出码：`0` 成功；`1` 参数/文件错误；`2` 未发现起始码或未找到 SPS。

## 依赖

- 便携工具链（gcc + ffmpeg/ffprobe），见 `av-lab/` 仓库根 README；
- 测试素材由 `scripts/h264_parse_practice.ps1` 用 ffmpeg `testsrc2` + `libx264` 自产（640x360 / 25fps / 2s），无需外部文件。

## 构建与运行

```powershell
powershell -NoProfile -File tools/build.ps1

# 单独跑本模块测试
powershell -NoProfile -ExecutionPolicy Bypass -File modules/L2-01-h264-parser/scripts/h264_parse_practice.ps1 build/bin/h264_parser.exe
```

## 预期输出（实测）

`scripts/h264_parse_practice.ps1` 依次执行：生成 MP4 -> 导出 Annex-B 裸流 -> `h264_parser` 解析 -> 断言宽高/帧率 -> `ffprobe` 交叉核对，全部通过后打印 `h264_parse_practice PASS`。

`h264_parser` 对 640x360@25 / 2s 测试片的实测 stdout：

```
SPS: profile=High(100) level=30 width=640 height=360 fps=25.00
Level: 3.0
Chroma: 1 (4:2:0)
Coded size: 640x368
Frame-Cropping: flag=1 left=0 right=0 top=0 bottom=4
Timing: fixed_frame_rate=0 num_units_in_tick=1 time_scale=50
PPS: id=0 sps_id=0
Total NALUs: 55
SPS=2 PPS=2 IDR=2
```

要点解读：

- `width=640 height=360` 与素材、`ffprobe` 完全一致；
- `Coded size: 640x368` 说明编码尺寸是 16 的整数倍（360 向上对齐到 368），`Frame-Cropping bottom=4` 配合 4:2:0 的裁剪单位（`SubHeightC * (2 - frame_mbs_only) = 2`）裁掉 `2*4=8` 行得到 360；
- `fps=25.00` 由 `time_scale=50 / (2 * num_units_in_tick=1)` 算出；
- `SPS=2 PPS=2`：`h264_mp4toannexb` 在每个 IDR 前重复 SPS/PPS，保证裸流可随机 seek。

## 踩坑清单

- **直接喂 MP4 会失败**：MP4 内 H.264 是 AVCC（长度前缀）存储，没有起始码；须先 `-bsf:v h264_mp4toannexb -f h264` 转成裸流，否则返回退出码 `2`；
- **忘记去防竞争字节**：不解 `00 00 03`，字段会整体错位，profile/宽高全乱；
- **Exp-Golomb 取错**：`ue(v)` 要先数前导零再读等长后缀位（`(1<<zeros)-1+suffix`），漏掉减一会得到偏大的值；
- **把编码尺寸当显示尺寸**：`pic_width_in_mbs_minus1` 直接乘 16 会得到 640x368，必须再按 `frame_cropping` 与色度裁剪单位扣减才是 360；
- **裁剪单位随色度/帧场变化**：`CropUnitX/Y` 依 `chroma_format_idc` 与 `frame_mbs_only_flag` 不同而不同（4:2:0 帧为 2x2），写死 1 会裁错；
- **高 profile 才有额外字段**：仅当 `profile_idc ∈ {100,110,122,244,44,83,86,118,128,138,139,134,135}` 才读 `chroma_format_idc`、位深、scaling_matrix 等；漏读会让后续字段全部错位；
- **帧率不是恒定的**：`fixed_frame_rate_flag=0` 时按 VUI 算出的只是标称帧率；真正逐帧时间戳由容器/切片给出；
- **裸流无封装层**：宽高信息只在 SPS 里，`ffprobe` 读裸流时也依赖解析 SPS，二者应一致，可作为交叉验证。

## 实测环境

| 项 | 值 |
|---|---|
| OS | Windows 10 19044 (x64) |
| 编译器 | gcc 16.2.0 (w64devkit 2.11.0) |
| ffmpeg/ffprobe | N-129130 (BtbN win64-gpl) |
