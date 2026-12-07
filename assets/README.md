# av-lab · 公共测试素材目录

本目录存放**跨模块共享的测试素材**。素材体积大、可复现，**不纳入版本库**（见根目录 `.gitignore` 对 `assets/**/*.{mp4,gif,yuv,pcm,264,aac}` 的忽略规则），由脚本按需生成。

## 用途

- 为多个模块的示例/文章配图提供统一的小体积素材（色条视频、正弦音频、裸码流等）；
- 保证素材**可复现**：同一脚本在任何机器上生成结果一致，避免把二进制塞进仓库。

## 命名约定

| 前缀 | 类型 | 示例 |
|---|---|---|
| `video_` | 封装视频（mp4/ts/flv） | `video_colorbar_640x360.mp4` |
| `audio_` | 音频（wav/aac/pcm） | `audio_sine_1k_2s.wav` |
| `yuv_` | 原始像素（YUV420P） | `yuv_colorbar_640x360.yuv` |
| `stream_` | 裸码流（h264/h265） | `stream_h264_640x360.h264` |

## 生成方式

```powershell
# 统一生成一套公共素材到 assets/
powershell -NoProfile -File tools/make_assets.ps1
```

- 脚本读取便携工具链中的 ffmpeg（经 `tools/avtool.ps1` 解析）；
- 默认输出到本目录；已存在的文件默认跳过（`-Force` 可覆盖）；
- 各模块**专用**素材仍由模块自己的 `scripts/*_practice.ps1` 生成到 `build/_artifacts/<模块名>/`，两处互不干扰。

## 说明

- 这些素材由 ffmpeg 合成、无版权问题，可安全用于文章截图与演示；
- 如需长期引用的**固定**素材，请改为在对应模块的实验脚本中就地生成，保持「模块自产自验」的一致约定。
