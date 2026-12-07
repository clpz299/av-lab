/*
 * avfilter_demo.c —— L2-10 FFmpeg AVFilter 开发实战（C API 构建滤镜图）
 *
 * 素材依据：article/（FFmpeg 滤镜系列）、av-lab L1-07（命令行滤镜）
 *
 * 功能：
 *   用 libavfilter 的 C API 亲手搭一张滤镜图并渲染，理解 `-vf "..."` 背后的机制：
 *     buffer(src) -> hflip -> scale -> format(yuv420p) -> buffersink
 *   程序自造一帧渐变图（不依赖外部素材），推入滤镜图，取出处理后的帧，
 *   打印输入/输出的像素格式与宽高，验证滤镜链生效。
 *
 * 用法：
 *   avfilter_demo [width height] [filter_graph]
 *   默认：avfilter_demo 640 360 "hflip,scale=320:240,format=yuv420p"
 *
 * 退出码：
 *   0  成功
 *   1  参数/环境错误（滤镜不存在、图构建失败等）
 *   2  运行时错误（推帧/取帧失败）
 *
 * 环境依赖：
 *   需要 FFmpeg 开发库（含 libavfilter）。本仓库便携工具链为运行包，不含开发头/导入库，
 *   故本模块默认不参与编译与测试；配置好开发库后由 CMake 自动启用。详见 README.md。
 */
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include <libavfilter/avfilter.h>
#include <libavfilter/buffersrc.h>
#include <libavfilter/buffersink.h>
#include <libavutil/opt.h>
#include <libavutil/imgutils.h>

static void die(const char *msg)
{
    fprintf(stderr, "[avfilter_demo] ERROR: %s\n", msg);
}

/* 构造一帧 YUV420P 渐变图，作为滤镜图的输入 */
static AVFrame *make_gradient(int w, int h)
{
    AVFrame *f = av_frame_alloc();
    if (!f) return NULL;
    f->format = AV_PIX_FMT_YUV420P;
    f->width  = w;
    f->height = h;

    if (av_frame_get_buffer(f, 0) < 0) { av_frame_free(&f); return NULL; }
    if (av_frame_make_writable(f) < 0) { av_frame_free(&f); return NULL; }

    /* Y 平面渐变 */
    for (int y = 0; y < h; y++) {
        for (int x = 0; x < w; x++) {
            f->data[0][y * f->linesize[0] + x] = (uint8_t)((x + y) & 0xFF);
        }
    }
    /* U/V 平面置中（灰） */
    for (int p = 1; p < 3; p++) {
        int pw = (w + 1) / 2, ph = (h + 1) / 2;
        for (int y = 0; y < ph; y++)
            for (int x = 0; x < pw; x++)
                f->data[p][y * f->linesize[p] + x] = 128;
    }
    return f;
}

int main(int argc, char **argv)
{
    int in_w = 640, in_h = 360;
    const char *graph_desc = "hflip,scale=320:240,format=yuv420p";

    if (argc >= 3) { in_w = atoi(argv[1]); in_h = atoi(argv[2]); }
    if (argc >= 4) { graph_desc = argv[3]; }
    if (in_w <= 0 || in_h <= 0) {
        fprintf(stderr, "usage: avfilter_demo [width height] [filter_graph]\n");
        return 1;
    }

    /* FFmpeg 4.0+ 起滤镜已自动注册，无需再调用 avfilter_register_all()（6.0 起该函数已移除） */
    int ret = 0;
    AVFilterGraph *graph = avfilter_graph_alloc();
    if (!graph) { die("avfilter_graph_alloc failed"); return 1; }

    AVFilterContext *src_ctx = NULL, *sink_ctx = NULL;
    char args[256];

    /* 1) buffer 源：声明输入帧的格式与时间基 */
    const AVFilter *buffersrc = avfilter_get_by_name("buffer");
    if (!buffersrc) { die("filter 'buffer' not found"); ret = 1; goto done; }
    snprintf(args, sizeof(args),
             "video_size=%dx%d:pix_fmt=%d:time_base=1/25:pixel_aspect=1/1",
             in_w, in_h, AV_PIX_FMT_YUV420P);
    if (avfilter_graph_create_filter(&src_ctx, buffersrc, "in",
                                     args, NULL, graph) < 0) {
        die("create buffer src failed");
        ret = 1; goto done;
    }

    /* 2) buffersink 汇：承接滤镜输出 */
    const AVFilter *buffersink = avfilter_get_by_name("buffersink");
    if (!buffersink) { die("filter 'buffersink' not found"); ret = 1; goto done; }
    if (avfilter_graph_create_filter(&sink_ctx, buffersink, "out",
                                     NULL, NULL, graph) < 0) {
        die("create buffersink failed");
        ret = 1; goto done;
    }

    /* 3) 解析并接入中间滤镜链 */
    AVFilterInOut *inputs  = avfilter_inout_alloc();
    AVFilterInOut *outputs = avfilter_inout_alloc();
    if (!inputs || !outputs) { die("avfilter_inout_alloc failed"); ret = 1; goto done; }

    outputs->name       = av_strdup("in");
    outputs->filter_ctx = src_ctx;
    outputs->pad_idx    = 0;
    outputs->next       = NULL;

    inputs->name        = av_strdup("out");
    inputs->filter_ctx  = sink_ctx;
    inputs->pad_idx     = 0;
    inputs->next        = NULL;

    if (avfilter_graph_parse_ptr(graph, graph_desc, &inputs, &outputs, NULL) < 0) {
        die("avfilter_graph_parse_ptr failed");
        ret = 1; goto done;
    }
    if (avfilter_graph_config(graph, NULL) < 0) {
        die("avfilter_graph_config failed");
        ret = 1; goto done;
    }

    /* 4) 造帧 -> 推入 -> 取出 */
    AVFrame *in_frame = make_gradient(in_w, in_h);
    if (!in_frame) { die("make_gradient failed"); ret = 1; goto done; }

    if (av_buffersrc_add_frame_flags(src_ctx, in_frame, AV_BUFFERSRC_FLAG_KEEP_REF) < 0) {
        die("av_buffersrc_add_frame_flags failed");
        ret = 2; goto frame_done;
    }

    AVFrame *out_frame = av_frame_alloc();
    if (!out_frame) { die("av_frame_alloc(out) failed"); ret = 1; goto frame_done; }

    if (av_buffersink_get_frame(sink_ctx, out_frame) < 0) {
        die("av_buffersink_get_frame failed");
        ret = 2; goto frame_done;
    }

    printf("graph: %s\n", graph_desc);
    printf("in : %dx%d fmt=%d\n", in_w, in_h, AV_PIX_FMT_YUV420P);
    printf("out: %dx%d fmt=%d\n", out_frame->width, out_frame->height, out_frame->format);
    printf("OK\n");

    av_frame_free(&out_frame);

frame_done:
    av_frame_free(&in_frame);
done:
    avfilter_graph_free(&graph);
    return ret;
}
