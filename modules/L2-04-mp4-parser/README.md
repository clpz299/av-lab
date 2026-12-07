# L2-04 MP4 封装结构解析

素材依据：`article/026`（如何生成 mp4 文件，MP4 的 box/原子结构与 `moov`/`mdat` 布局）。

## 目标

自己动手写一个命令行解析器 `mp4_parser`，从字节层递归遍历 MP4 的 **ISO-BMFF box 树**，把嵌套层级、每个 box 的类型与大小打印出来；并从中抽取关键元数据（`ftyp` 品牌、`mvhd` 时间刻度/时长、每条 `trak` 的 handler 与编解码格式），用「看得见的树」替代黑盒，理解 MP4 为什么是「盒子里装盒子」。

## 核心概念（工具实现依据）

- **box（原子）**：MP4 的最小结构单元，统一为「`size`(4 字节大端) + `type`(4 字节) + 载荷」；`size` 含头本身；
- **大 box 扩展**：`size==1` 时后跟 8 字节 `largesize`（64 位）；`size==0` 表示延伸到文件/父 box 末尾；
- **两类 box**：叶子 box 直接带数据（如 `mdat`）；容器 box 的载荷又是若干子 box（`moov`/`trak`/`mdia`/`minf`/`stbl`/`edts`/`dinf`/`udta`/`mvex`）；
- **full-box**：`version`(1) + `flags`(3) 之后才是有效载荷；`meta` 即 full-box，需先跳过这 4 字节再进子 box；
- **轨道信息位置**：`trak` → `mdia` → `hdlr`（`handler_type` 取 `vide`/`soun`）、`minf` → `stbl` → `stsd`（首个 sample entry 类型即编解码，如 `avc1`/`mp4a`）；
- **时长换算**：`mvhd` 的 `duration/timescale` 即电影整体时长（秒）。

## 子命令

```
mp4_parser <input.mp4>       递归打印 box 树，并汇总 ftyp / mvhd / 各 trak 信息
```

退出码：`0` 成功；`1` 参数/文件错误；`2` 不是合法的 box 流（首 box 非法、box 越界或 size 异常）。

## 依赖

- 便携工具链（gcc + ffmpeg/ffprobe），见仓库根 `README`；
- 测试素材由 `scripts/mp4_parse_practice.ps1` 用 ffmpeg `testsrc2` + `sine` 自产（320x240 / 25fps / 2s 的 `libx264` + `aac`），无需外部文件。

## 构建与运行

```powershell
# 通过仓库脚本构建全部模块（会把 mp4_parser 输出到 build/bin）
powershell -NoProfile -File tools/build.ps1

# 单独跑本模块测试（参数为 mp4_parser.exe 路径）
powershell -NoProfile -File modules/L2-04-mp4-parser/scripts/mp4_parse_practice.ps1 build/bin/mp4_parser.exe
```

也可直接用工具链单独编译：

```powershell
. .\tools\avtool.ps1
& $AvTool.Gcc -O2 -std=c11 -Wall modules\L2-04-mp4-parser\src\mp4_parser.c -o build\bin\mp4_parser.exe
```

## 预期输出（实测）

`scripts/mp4_parse_practice.ps1` 打印 2 个实验段并断言：

1. **解析 box 树**：`mp4_parser` 退出码 `0`，输出含顶层 `ftyp`、`moov`，且汇总行出现 `tracks=2`；
2. **交叉校验**：由 `mvhd`（`duration/timescale`）算出的时长与 `ffprobe -show_entries format=duration` 一致（偏差 < 0.5s）。

对 320x240/25fps/2s + 440Hz/2s 的测试片，`mp4_parser` 实测输出如下（各级 box 大小随编码器版本略有波动）：

```
ftyp 32
free 8
mdat 84936
moov 3052
  mvhd 108
  trak 1409
    tkhd 92
    edts 36
      elst 28
    mdia 1273
      mdhd 32
      hdlr 45
      minf 1188
        vmhd 20
        dinf 36
          dref 28
        stbl 1124
          stsd 192
          stts 24
          stss 20
          ctts 408
          stsc 40
          stsz 220
          stco 212
  trak 1429
    tkhd 92
    edts 36
      elst 28
    mdia 1293
      mdhd 32
      hdlr 45
      minf 1208
        smhd 16
        dinf 36
          dref 28
        stbl 1148
          stsd 126
          stts 24
          stsc 352
          stsz 372
          stco 212
          sgpd 26
          sbgp 28
  udta 98
    meta 90
      hdlr 33
      ilst 45

MP4: ftyp=isom tracks=2
MVID (mvhd): timescale=44100 duration=88200
Track1: handler=vide codec=avc1
Track2: handler=soun codec=mp4a
```

`MVID (mvhd): timescale=44100 duration=88200` → `88200 / 44100 = 2.000s`，与 `ffprobe` 的 `duration=2.000000` 一致。脚本最终打印：

```
mp4_parse_practice PASS
```

产物目录：`build/_artifacts/L2-04-mp4-parser/`。

## 踩坑清单

- **box 大小含头本身**：`size` 是从本 box 起始算起的整块长度（含 8 字节头），不是载荷长度；算子 box 范围时要 `pos + size`，进子 box 要 `pos + header`；
- **`size==1` 才读 `largesize`**：`mdat` 也可能用 64 位长度；忽略该分支会把 8 字节 `largesize` 当成 `type` 继续解析而错位；
- **`size==0` 表示到末尾**：部分流式/分片文件用 `size==0`，需按父 box 剩余长度收尾，不能当非法值直接报错；
- **`meta` 是 full-box**：`meta` 的载荷前 4 字节是 `version/flags`，不跳过就会把版本号当子 box 的 `size`，导致整棵树解析失败；判断容器时对 `meta` 要特殊处理；
- **不要把 `stsd` 当普通容器递归**：`stsd` 的载荷先有 `version/flags`(4) 和 `entry_count`(4) 才是 sample entry，直接按「size+type 循环」会错位；本工具只取首个 sample entry 的 `type` 作为 codec；
- **`hdlr` 的 `handler_type` 不在开头**：要先跳 `version/flags`(4) 和 `pre_defined`(4)，从偏移 8 取 4 字节，否则得到 `mhlr`/`hdlr` 之类的错值；
- **`moov` 未必在文件头**：默认在 `mdat` 之后（末尾），`-movflags +faststart` 才前移；解析时按实际出现顺序遍历，不要假设 `moov` 紧跟 `ftyp`。

## 实测环境

| 项 | 值 |
|---|---|
| OS | Windows 10 19044 (x64) |
| 编译器 | gcc 16.2.0 (w64devkit 2.11.0) |
| ffmpeg | N-129130 (BtbN win64-gpl) |
