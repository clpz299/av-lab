/*
 * ffmpeg_decoder_stub.c —— L3-11 平台脚手架：FFmpeg 解码接入骨架
 *
 * 状态：脚手架（含代码骨架，默认不参与构建）。
 *
 * 依赖：FFmpeg 开发库（libavformat / libavcodec / libavutil 的开发头 + 导入库）。
 *   本仓库便携工具链（BtbN win64-gpl 静态包）只含可执行文件，不含开发头 / 导入库，
 *   因此本文件默认不参与编译；CMakeLists.txt 用 find_path / find_library 守卫探测，
 *   只有在本机确实安装了 FFmpeg 开发库时才会把本文件编入可选目标 player_core_backend。
 *
 * 角色：把 player_core.c 里抽象出的 pc_backend_t.decode 函数指针，接到真实的
 *   FFmpeg 解码链路上——demux（avformat_open_input）-> 找流 -> 发/收包
 *   （avcodec_send_packet / avcodec_receive_frame）-> 产出帧（含 pts）。
 *
 * 下面给出「可编译但不接真实调用」的最小骨架与注释；首次接入时按注释补全即可。
 */
#if defined(PLAYER_CORE_BACKEND_ENABLED)

/* 真实开发环境下取消下面注释以启用 FFmpeg 头：
 * #include <libavformat/avformat.h>
 * #include <libavcodec/avcodec.h>
 * #include <libavutil/imgutils.h>
 */

#include <stdio.h>
#include <stdint.h>

/* 与 player_core.c 中的 pc_backend_t / pc_frame_t 保持同构的私有视图。
   接入时直接复用 player_core.c 的头（抽出公共头 player_core.h）。 */
typedef struct {
    int64_t pts_ms;
    int     is_key;
    int     seq;
} pc_frame_view_t;

typedef struct {
    void   *fmt_ctx;    /* AVFormatContext* */
    void   *dec_ctx;    /* AVCodecContext*  */
    int     video_stream_index;
    int     seq;
} ffmpeg_decoder_t;

/* 骨架：打开输入并初始化解码器。
 * 真实实现要点：
 *   avformat_open_input() -> avformat_find_stream_info()
 *   -> av_find_best_stream(AVMEDIA_TYPE_VIDEO)
 *   -> avcodec_find_decoder() / avcodec_alloc_context3() / avcodec_parameters_to_context()
 *   -> avcodec_open2()。 */
int ffmpeg_decoder_open(ffmpeg_decoder_t *d, const char *url)
{
    (void)d; (void)url;
    /* TODO: 补全上述 FFmpeg 调用链 */
    return -1;
}

/* 骨架：解码一包并产出一帧（pc_backend_t.decode 的真实实现）。
 * 真实实现要点：
 *   av_read_frame() -> 过滤出视频流 -> avcodec_send_packet()
 *   -> avcodec_receive_frame() -> 用 frame->pts * av_q2d(stream->time_base) 得到秒
 *   -> 换算为毫秒填入 pc_frame_view_t.pts_ms；关键帧判 AV_FRAME_FLAG_KEY。 */
int ffmpeg_decoder_decode(void *user, const void *pkt, pc_frame_view_t *out)
{
    ffmpeg_decoder_t *d = (ffmpeg_decoder_t *)user;
    (void)pkt; (void)out;
    /* TODO: 补全上述 FFmpeg 调用链；返回 0=成功 / 1=EOF / <0=错误 */
    d->seq++;
    return 1;
}

void ffmpeg_decoder_close(ffmpeg_decoder_t *d)
{
    (void)d;
    /* TODO: avcodec_free_context() + avformat_close_input() */
}

#endif /* PLAYER_CORE_BACKEND_ENABLED */
