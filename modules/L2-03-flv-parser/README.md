# L2-03 FLV 封装格式解析器

素材依据：`article/024`（视音频数据处理：FLV 封装格式解析）

## 目标

理解 **FLV 由「9 字节文件头 + 一串 Tag」构成**，掌握 Tag 头字段的字节布局与时间戳拼接方式；用一个自研命令行工具 `flv_parser` 遍历 FLV Tag 流，统计音频/视频/脚本 Tag 数量、时间戳范围，并从首个音/视频 Tag 的数据首字节取出编解码信息，替代 GUI 工具做快速确认。

## 核心概念（工具实现依据）

- **FLV Header（9 字节）**：`'F''L''V'` 签名(3) + `Version`(1，通常为 1) + `Flags`(1) + `DataOffset`(4, 大端，通常为 9)；
  - `Flags` 位域：`bit0`=hasAudio、`bit2`=hasVideo；
- **Tag 结构**：每个 Tag 前置 4 字节 `PreviousTagSize`，随后是 **11 字节 Tag 头** + `DataSize` 字节数据 + 结尾 4 字节 `PreviousTagSize`（值 = `11 + DataSize`）；
- **11 字节 Tag 头**：`TagType`(1) + `DataSize`(3) + `Timestamp`(3) + `TimestampExtended`(1) + `StreamID`(3)，除 TagType 外均为**大端**；
  - `TagType`：`8`=音频、`9`=视频、`18`=脚本（Script/onMetaData）；
- **时间戳**：低 24 位在 Tag 头第 5~7 字节，高 8 位是紧随其后的 `TimestampExtended`，拼成 32 位**毫秒**时间戳；
- **编解码标识**：
  - 视频 Tag 数据首字节高 4 位是 `FrameType`（1=关键帧、2=中间帧），低 4 位是 `CodecID`（7=AVC/H.264）；
  - 音频 Tag 数据首字节高 4 位是 `SoundFormat`（10=AAC）。

## 子命令

```
flv_parser <file.flv>        解析 FLV 文件头与逐个 Tag，汇总计数、时间戳范围与编解码标识
```

退出码：`0` 成功；`1` 参数/文件错误；`2` 文件头签名不是 `FLV`。

## 依赖

- 便携工具链（gcc + ffmpeg/ffprobe），见仓库根 README；
- 测试素材由 `scripts/flv_parse_practice.ps1` 用 ffmpeg `testsrc2`(视频) + `sine`(音频) 自产（320x240 / 25fps / 2s，H.264 + AAC），无需外部文件。

## 构建与运行

```powershell
powershell -NoProfile -File tools/build.ps1

# 单独跑本模块测试
powershell -NoProfile -File modules/L2-03-flv-parser/scripts/flv_parse_practice.ps1 build/bin/flv_parser.exe
```

## 预期输出（实测）

`scripts/flv_parse_practice.ps1` 打印 3 个实验段并断言：

1. **生成素材**：ffmpeg 用 `-f flv` 封装 testsrc2 + sine（H.264 + AAC），产物为非空 `.flv`；
2. **解析文件头与 Tag**：`flv_parser` 报告 `signature=FLV`、`version=1`、`hasVideo=1`、`hasAudio=1`，且 `audio Tag >= 1`、`video Tag >= 1`；
3. **交叉校验**：`ffprobe -show_entries format=format_name` 报告 `format_name=flv`。

`flv_parser` 对该测试片的实测输出：

```
FLV: signature=FLV version=1 hasAudio=1 hasVideo=1 dataOffset=9
Tags: total=142 audio=89 video=52 script=1 min_ts=0 max_ts=2077
VideoCodec=7 AudioFormat=10
```

> `min_ts=0`、`max_ts=2077`（毫秒）对应首个 Tag 与约 2s 处末个 Tag；
> `script=1` 是开头的 onMetaData 脚本 Tag；
> `VideoCodec=7`（AVC/H.264）、`AudioFormat=10`（AAC）与编码参数一致。

## 踩坑清单

- **Tag 头是大端**：`DataSize`/`Timestamp` 按小端读会得到离谱的值，必须逐字节 `<<16|<<8|<<0` 拼接；
- **时间戳超 24 位**：`Timestamp` 只有 3 字节，超过约 4.66 小时（2^24 ms）后必须并入 `TimestampExtended` 高 8 位，否则时间戳回绕；
- **时间戳单位是毫秒**：FLV 用毫秒而非微秒，换算到秒/显示帧间隔时不要按微秒处理；
- **PreviousTagSize 对齐**：4+11+DataSize+4 是固定节奏，漏读或多读 4 字节会导致后续 Tag 全部错位，表述上易与「Tag 头结尾」混淆；
- **视频首字节两个半字节易混**：高 4 位是 `FrameType`、低 4 位才是 `CodecID`（7=AVC），只取高 4 位会得到帧类型而非编解码 id；
- **Script Tag 是 AMF0 编码**：onMetaData 内容是 AMF 数据（含 duration/width/height 等），直接当二进制跳过更容易，完整解码需实现 AMF 解析。

## 实测环境

| 项 | 值 |
|---|---|
| OS | Windows 10 19044 (x64) |
| 编译器 | gcc 16.2.0 (w64devkit 2.11.0) |
| ffmpeg | N-129130 (BtbN win64-gpl) |
