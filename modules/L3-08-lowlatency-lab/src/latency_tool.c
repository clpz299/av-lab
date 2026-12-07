/*
 * latency_tool.c —— L3-08 秒开与低延迟优化：启动/首帧延迟量化工具
 *
 * 素材依据：article/008（流媒体协议介绍，HLS/低延迟段）、case_interview/002（第 60 题）
 *
 * 功能：
 *   用一个「简单但自洽」的确定性模型，量化「秒开/首帧延迟」与启动缓冲参数
 *   （probesize / analyzeduration / 分片时长 / GOP）之间的关系，并演示
 *   低延迟参数组相对默认参数组的首帧延迟降幅。
 *
 * 模型假设（可复现的确定性公式，非真实测量）：
 *   首帧延迟(ms) = PlaylistMs + AnalyzeMs + BufferFetchMs + DecodeSetupMs
 *     - PlaylistMs   ：拉取/解析 m3u8 的固定开销            = 100 ms
 *     - AnalyzeMs    ：探测阶段耗时
 *                      = min(analyzeduration, 读满 probesize 所需时间)
 *                      读满 probesize 时间 = probesize(KB)*8 / BITRATE_KBPS * 1000
 *     - BufferFetchMs：起播前需缓冲 max(一个分片, 一个 GOP) 的媒体；
 *                      按 流码率/下行带宽 比例换算成下载耗时
 *                      = max(segment, gop/fps) * BITRATE_KBPS/DOWNLINK_KBPS * 1000
 *     - DecodeSetupMs：解码器初始化 + 首帧解码固定开销       = 150 ms
 *   稳态延迟(ms) = LIVE_BUFFER_SEGS * segment * 1000 + LIVE_ENCODE_MS
 *
 * 用法：
 *   latency_tool startup --segment <秒> --gop <帧> --fps <帧率>
 *                        --probesize <KB> --analyzeduration <ms>
 *   latency_tool optimize
 *
 * 退出码：
 *   0  成功（optimize 会额外打印 PASS）
 *   1  参数错误（子命令未知、参数缺失或取值非法）
 *   2  模型对比未产生正向收益（optimize 打印 FAIL）
 */
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <math.h>

/* ---- 模型常数（确定性假设，见 README「模型假设」）---- */
#define BITRATE_KBPS     2000.0   /* 视频码率 = 2000 kbps */
#define DOWNLINK_KBPS    8000.0   /* 下行带宽 = 4x 实时 */
#define PLAYLIST_MS      100.0    /* 拉取/解析 m3u8 的固定开销 */
#define DECODE_SETUP_MS  150.0    /* 解码器初始化 + 首帧解码固定开销 */
#define LIVE_BUFFER_SEGS 3.0      /* 稳态下播放器保持缓冲的分片数 */
#define LIVE_ENCODE_MS   100.0    /* 编码/打包引入的固定延迟 */

typedef struct {
    double segment;     /* 分片时长(秒) */
    double gop;         /* 关键帧间隔(帧) */
    double fps;         /* 帧率(帧/秒) */
    double probesize;   /* 探测缓冲大小(KB) */
    double analyzedur;  /* 探测时长上限(ms) */
} Params;

typedef struct {
    double playlist_ms;
    double analyze_ms;
    double buffer_fetch_ms;
    double decode_ms;
    double first_frame_ms;
    double steady_ms;
} Result;

static Result compute(const Params *p)
{
    Result r;
    double read_ms;
    double gop_sec;
    double media_sec;

    /* 探测阶段：须读满 probesize 才能完成流分析；
       实际探测时长受 analyzeduration 上限约束。 */
    read_ms = p->probesize * 8.0 / BITRATE_KBPS * 1000.0;
    r.playlist_ms = PLAYLIST_MS;
    r.analyze_ms  = fmin(p->analyzedur, read_ms);

    /* 起播前须缓冲的最短媒体时长 = max(一个分片, 一个 GOP)，
       按 流码率/下行带宽 之比换算为下载耗时。 */
    gop_sec    = p->gop / p->fps;
    media_sec  = fmax(p->segment, gop_sec);
    r.buffer_fetch_ms = media_sec * BITRATE_KBPS / DOWNLINK_KBPS * 1000.0;

    r.decode_ms      = DECODE_SETUP_MS;
    r.first_frame_ms = r.playlist_ms + r.analyze_ms + r.buffer_fetch_ms + r.decode_ms;

    /* 稳态延迟：维持 LIVE_BUFFER_SEGS 个分片的缓冲 + 编码固定延迟。 */
    r.steady_ms = LIVE_BUFFER_SEGS * p->segment * 1000.0 + LIVE_ENCODE_MS;
    return r;
}

/* 解析一个必须为正数的数值参数；成功返回 0。 */
static int parse_num(const char *s, double *out)
{
    char  *end = NULL;
    double v   = strtod(s, &end);
    if (end == s || (end && *end != '\0') || !(v > 0.0))  /* !(v>0) 同时挡住 NaN 与非正数 */
        return -1;
    *out = v;
    return 0;
}

static void print_result(const Result *r)
{
    printf("PlaylistMs: %.1f\n", r->playlist_ms);
    printf("AnalyzeMs: %.1f\n", r->analyze_ms);
    printf("BufferFetchMs: %.1f\n", r->buffer_fetch_ms);
    printf("DecodeSetupMs: %.1f\n", r->decode_ms);
    printf("FirstFrameMs: %.1f\n", r->first_frame_ms);
    printf("SteadyLatencyMs: %.1f\n", r->steady_ms);
}

static int cmd_startup(int argc, char **argv)
{
    Params p = { 0.0, 0.0, 0.0, 0.0, 0.0 };
    int have_seg = 0, have_gop = 0, have_fps = 0, have_ps = 0, have_ad = 0;
    int i;

    for (i = 2; i < argc;) {
        const char *key = argv[i];
        const char *val;
        double v;

        if (i + 1 >= argc) {
            fprintf(stderr, "参数 %s 缺少取值\n", key);
            return 1;
        }
        val = argv[i + 1];
        if (parse_num(val, &v) != 0) {
            fprintf(stderr, "参数 %s 取值非法: %s（应为正数）\n", key, val);
            return 1;
        }

        if      (strcmp(key, "--segment") == 0)         { p.segment   = v; have_seg = 1; }
        else if (strcmp(key, "--gop") == 0)             { p.gop       = v; have_gop = 1; }
        else if (strcmp(key, "--fps") == 0)             { p.fps       = v; have_fps = 1; }
        else if (strcmp(key, "--probesize") == 0)       { p.probesize = v; have_ps  = 1; }
        else if (strcmp(key, "--analyzeduration") == 0) { p.analyzedur = v; have_ad = 1; }
        else {
            fprintf(stderr, "未知参数: %s\n", key);
            return 1;
        }
        i += 2;
    }

    if (!(have_seg && have_gop && have_fps && have_ps && have_ad)) {
        fprintf(stderr, "startup 需要 --segment --gop --fps --probesize --analyzeduration 全部参数\n");
        return 1;
    }

    Result r = compute(&p);

    printf("SegmentSec: %.3f\n", p.segment);
    printf("Gop: %.0f\n", p.gop);
    printf("Fps: %.3f\n", p.fps);
    printf("ProbesizeKB: %.0f\n", p.probesize);
    printf("AnalyzedurationMs: %.0f\n", p.analyzedur);
    printf("---\n");
    print_result(&r);
    return 0;
}

static int cmd_optimize(void)
{
    const double fps = 25.0;
    Params def = { 4.0,  50.0, fps, 5000.0, 5000.0 };  /* 默认参数组 */
    Params low = { 1.0,  25.0, fps,   32.0,  200.0 };  /* 低延迟参数组 */
    Result rd = compute(&def);
    Result rl = compute(&low);
    double reduction_ms = rd.first_frame_ms - rl.first_frame_ms;
    double pct          = reduction_ms / rd.first_frame_ms * 100.0;
    int    pass         = (rl.first_frame_ms < rd.first_frame_ms) && (pct > 0.0);

    printf("DefaultSegmentSec: %.3f\n", def.segment);
    printf("DefaultGop: %.0f\n", def.gop);
    printf("DefaultFps: %.3f\n", def.fps);
    printf("DefaultProbesizeKB: %.0f\n", def.probesize);
    printf("DefaultAnalyzedurationMs: %.0f\n", def.analyzedur);
    printf("DefaultFirstFrameMs: %.1f\n", rd.first_frame_ms);
    printf("LowLatencySegmentSec: %.3f\n", low.segment);
    printf("LowLatencyGop: %.0f\n", low.gop);
    printf("LowLatencyFps: %.3f\n", low.fps);
    printf("LowLatencyProbesizeKB: %.0f\n", low.probesize);
    printf("LowLatencyAnalyzedurationMs: %.0f\n", low.analyzedur);
    printf("LowLatencyFirstFrameMs: %.1f\n", rl.first_frame_ms);
    printf("ReductionMs: %.1f\n", reduction_ms);
    printf("ReductionPct: %.1f\n", pct);
    printf("%s\n", pass ? "PASS" : "FAIL");
    return pass ? 0 : 2;
}

static void usage(void)
{
    fprintf(stderr,
            "usage:\n"
            "  latency_tool startup --segment <sec> --gop <frames> --fps <fps>\n"
            "                       --probesize <KB> --analyzeduration <ms>\n"
            "  latency_tool optimize\n");
}

int main(int argc, char **argv)
{
    if (argc < 2) {
        usage();
        return 1;
    }
    if (strcmp(argv[1], "startup") == 0) {
        return cmd_startup(argc, argv);
    }
    if (strcmp(argv[1], "optimize") == 0) {
        if (argc != 2) {
            fprintf(stderr, "optimize 不接受任何参数\n");
            return 1;
        }
        return cmd_optimize();
    }
    fprintf(stderr, "未知子命令: %s\n", argv[1]);
    usage();
    return 1;
}
