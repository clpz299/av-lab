# L3-10 HEVC/H.265 编解码与码流分析

素材依据：`article/022`（H.264 视频码流解析）、`article/042`（H.264 分析器）；
本模块在 L2-01（H.264 解析器）之上把同一套“起始码拆分 + 位流字段解析”迁移到 **HEVC/H.265**，并处理两代编码标准之间的关键差异。

## 目标

不依赖容器与任何第三方库，直接从 Annex-B 裸流中拆分 NAL 单元、识别 NAL 类型，并逐字段解析 **SPS**，算出真实的**分辨率、CTU 尺寸、profile/tier/level**。回答“这段 HEVC 裸流由哪些 NAL 组成、分辨率与编码块尺寸是多少”。

## 核心概念（工具实现依据）

- **NALU 起始码**：与 H.264 相同，Annex-B 用 `00 00 01`（3 字节）或 `00 00 00 01`（4 字节）分隔 NAL；
- **NAL 头是 2 字节（与 H.264 的 1 字节不同）**：`forbidden_zero_bit(1)` + `nal_unit_type(6)` + `nuh_layer_id(6)` + `nuh_temporal_id_plus1(3)`。因此 `type = (byte0 >> 1) & 0x3F`；`VPS=32`、`SPS=33`、`PPS=34`、`IDR_W_RADL=19`、`IDR_N_LP=20`、`TRAIL_R=1`；
- **新增 VPS**：H.265 引入了视频参数集 VPS（type 32），在 SPS 之前描述多层/时间子层信息，是 H.264 所没有的；
- **RBSP 与防竞争字节**：与 H.264 相同，`00 00 03 -> 00 00` 去防竞争后再解析；
- **profile_tier_level 更复杂**：H.265 的 PTL 不再是 3 个字节，而是 `general_profile_space(2) + general_tier_flag(1) + general_profile_idc(5) + 32 位兼容标志 + 4 位源/帧标志 + 43 位约束标志 + 1 位 inbld/reserved` 共 **88 位**，随后才是 `general_level_idc(8)`；子层还各有一段定长 PTL。漏读/多读任意一位都会让后续字段整体错位；
- **编码尺寸即显示尺寸（有例外）**：H.265 的 `pic_width_in_luma_samples`、`pic_height_in_luma_samples` 单位是**亮度样本**，通常就等于显示分辨率；只有在 `conformance_window_flag=1` 时，才需按色度采样扣除 `conf_win_*_offset * SubWidthC/SubHeightC`（4:2:0 时 SubWidthC=SubHeightC=2）得到可见区域；
- **CTU 尺寸由 log2 字段算出**：`log2_min_luma_coding_block_size = log2_min_luma_coding_block_size_minus3 + 3`，`Log2CtbSize = log2_min + log2_diff_max_min_luma_coding_block_size`，`CTUSize = 1 << Log2CtbSize`（常见为 64）；
- **level_idc 换算**：H.265 中 `Level = general_level_idc / 30`（如 120 -> 4.0、153 -> 5.1），与 H.264 的 `idc/10` 不同。

## 子命令

```
hevc_parser info  <file.h265>   打印 NAL 统计与 SPS 宽高/CTU（英文键值）
hevc_parser nal   <file.h265>   逐 NAL 列出类型名与长度
hevc_parser check <file.h265>   自检：VPS/SPS/PPS 存在且宽高有效
```

退出码：`0` 成功；`1` 参数/文件错误；`2` 未发现起始码、未找到 SPS，或 check 失败。

## 依赖

- 便携工具链（gcc + ffmpeg/ffprobe），见 `av-lab/` 仓库根 README；
- 测试素材由 `scripts/hevc_practice.ps1` 用 ffmpeg `testsrc2` + `libx265` 自产（640x360 / 25fps / 2s），无需外部文件。

## 构建与运行

```powershell
powershell -NoProfile -File tools/build.ps1

# 单独跑本模块测试
powershell -NoProfile -ExecutionPolicy Bypass -File modules/L3-10-hevc-lab/scripts/hevc_practice.ps1 build/bin/hevc_parser.exe
```

## 预期输出（实测）

`scripts/hevc_practice.ps1` 依次执行：生成 HEVC 裸流 -> `hevc_parser info` 解析 -> 断言宽高与 VPS/SPS/PPS -> `hevc_parser nal` 列表 -> `hevc_parser check` -> `ffprobe` 交叉核对，全部通过后打印 `hevc_practice PASS`。

`hevc_parser info` 对 640x360@25 / 2s 测试片的实测 stdout（节选）：

```
Stream: HEVC Annex-B
TotalNAL:58
NalVPS:2
NalSPS:2
NalPPS:2
NalIDR:1
NalTRAIL:47
Width:640
Height:360
CodedWidth:640
CodedHeight:360
CTUSize:64
CTULog2:6
MinCBLog2:3
ProfileIdc:1
Profile:Main
Tier:0
LevelIdc:63
Level:2.1
ChromaFormatIdc:1
ConfWindowFlag:0
```

要点解读：

- `Width:640 Height:360` 与素材、`ffprobe` 完全一致；H.265 的 `pic_width/height_in_luma_samples` 直接给出显示尺寸，此处 `ConfWindowFlag:0` 无裁剪；
- `CTUSize:64`：由 `log2_min_luma_coding_block_size_minus3(=0)+3 = 3` 与 `log2_diff(=3)` 得 `Log2CtbSize=6`，即 64x64；
- `NalVPS:2 NalSPS:2 NalPPS:2`：libx265 在每次关键帧前重发一份参数集（首帧前 + `keyint=25` 处），与 H.264 的 `h264_mp4toannexb` 行为类似；
- `NalIDR:1`：首帧是 IDR（NAL#4 为 `IDR_N_LP` type 20）；第 25 帧处因 x265 默认 **open-GOP** 被编码为 CRA（type 21）而非 IDR，故 IDR 只有 1 个，其余为 TRAIL_R/TRAIL_N；
- `Level:2.1`（`LevelIdc:63`）：分辨率较小，x265 自动选择了较低 level；换算为 `63/30 = 2.1`。

## 与 H.264 的差异点（重点）

| 维度 | H.264 | HEVC/H.265 |
|---|---|---|
| NAL 头长度 | 1 字节 | 2 字节（多出层/时间子层字段） |
| 取 type | `byte & 0x1F` | `(byte0 >> 1) & 0x3F` |
| 参数集 | SPS/PPS | VPS/SPS/PPS |
| 分辨率字段 | `pic_width_in_mbs_minus1`（单位 16） | `pic_width_in_luma_samples`（单位像素） |
| profile_tier_level | 8+8+8 位 | 88 位 general PTL + 8 位 level |
| level 换算 | `idc/10` | `idc/30` |
| 帧率来源 | VUI `timing_info(fps=time_scale/2/num_units_in_tick)` | VUI + `sps_max_sub_layers`，字段布局不同 |

## 踩坑清单

- **直接喂 MP4 会失败**：MP4 内 HEVC 为长度前缀（hvcC）存储，没有起始码；须先 `-bsf:v hevc_mp4toannexb -f hevc` 转成裸流，否则返回退出码 `2`；
- **NAL 头只读 1 字节**：把 H.264 的 `byte & 0x1F` 照搬到 H.265 会得到错误 type（少了层/时间子层位），必须读 2 字节并 `>>1 & 0x3F`；
- **PTL 长度写死错**：H.265 的 general PTL 是固定 88 位（含 32 兼容标志 + 4 源标志 + 43 约束 + 1 inbld），少读一位后面全乱；
- **跳过 43 位时用 32 位累加溢出**：实现里应用“跳过”而非“读取”，避免 `unsigned` 左移溢出未定义行为；
- **忘记去防竞争字节**：不解 `00 00 03`，字段会整体错位，宽高乱码；
- **子层 PTL 未按 max_sub_layers 处理**：`sps_max_sub_layers_minus1 > 0` 时须先读子层 present 标志、补零到 8，再逐子层跳 88/8 位，否则读不到 `sps_seq_parameter_set_id`；
- **conformance window 的裁剪单位**：仅当 `conformance_window_flag=1` 时才按 `SubWidthC/SubHeightC` 扣减；4:2:0 是 2x2，4:2:2 是 2x1，4:4:4 是 1x1；
- **裸流无封装层**：宽高只存在于 SPS，`ffprobe` 读裸流时同样解析 SPS，二者一致可作为交叉验证。

## 实测环境

| 项 | 值 |
|---|---|
| OS | Windows 10 19044 (x64) |
| 编译器 | gcc 16.2.0 (w64devkit 2.11.0) |
| ffmpeg/ffprobe | N-129130 (BtbN win64-gpl) |
| HEVC 编码器 | libx265（静态 ffmpeg 内置） |
