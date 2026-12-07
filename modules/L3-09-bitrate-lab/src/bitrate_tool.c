/*
 * bitrate_tool.c —— L3-09 码率控制（CBR/VBR/ABR/发送方预估）
 *
 * 素材依据：article/001（WebRTC 发送方码率预估实现解析）、article/002（码率控制基本概念）。
 *
 * 功能：
 *   用一份「到达时间 / 丢包序列」驱动的确定性模型，演示发送方码率预估
 *   （WebRTC GCC 思想的简化版）的三个核心环节：
 *     1) 基于到达延迟趋势（Trendline）的过载检测（overuse detector）；
 *     2) 基于丢包率的码率下调；
 *     3) AIMD 码率调整（过载乘性减，欠载乘性增），输出 increase/hold/decrease 决策；
 *   以及发送端整形用的令牌桶（token bucket）模拟。
 *
 * 子命令：
 *   estimate --trace <overload|stable|underuse>
 *       用内置确定性网络轨迹跑估计算法，逐窗口打印估计码率(kbps)与决策，
 *       最后打印 FinalKbps / Decision。
 *   token --rate <kbps> --burst <ms> --duration <ms>
 *       令牌桶整形模拟，打印发送包数 / 发送字节数 / 实际平均码率。
 *   selfcheck
 *       内置断言（overload 应最终 decrease、underuse 应 increase、
 *       stable 应 hold、令牌桶平均码率≈目标码率），全过打印 PASS。
 *
 * 退出码：
 *   0  成功
 *   1  参数错误
 *   2  自检失败
 *
 * 说明：
 *   轨迹数据（每包单向延迟 owd 与丢包标志）硬编码在下方，不含任何随机量，
 *   因此同一子命令的输出可完全复现。
 */
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

/* ==================== 模型常量 ==================== */

#define INITIAL_KBPS    300.0    /* 估计码率初值(kbps) */
#define MIN_KBPS        100.0    /* 码率下限 */
#define MAX_KBPS        3000.0   /* 码率上限 */
#define OVERUSE_SLOPE   0.02     /* 延迟梯度斜率过载阈值 */
#define UNDERUSE_SLOPE  (-0.02)  /* 延迟梯度斜率欠载阈值 */
#define LOSS_THRESHOLD  0.10     /* 窗口丢包率下调阈值(>10% 触发乘性减) */
#define DECREASE_FACTOR 0.85     /* 过载/丢包乘性减因子（article/001：0.85） */
#define INCREASE_FACTOR 1.08     /* 欠载乘性增因子（article/001：每秒至多 +8%） */
#define SEND_INTERVAL_MS 20.0    /* 内置轨迹的固定发包间隔(ms) */
#define WINDOW_PACKETS  4        /* 每个评估窗口包含的包数 */
#define PACKET_BYTES    1200     /* 每包字节数 */
#define PACKET_BITS     (PACKET_BYTES * 8)

enum { DEC_HOLD = 0, DEC_INCREASE = 1, DEC_DECREASE = 2 };
static const char *DEC_NAME[3] = { "hold", "increase", "decrease" };

/* ==================== 内置确定性网络轨迹 ==================== */

typedef struct {
    const char *name;
    int         n;      /* 包数 */
    const double *owd;  /* 每包单向延迟(ms)：arrival = send + owd */
    const int   *lost;  /* 每包丢包标志 */
} Trace;

/* 过载：延迟梯度持续上升（队列堆积），应判 overuse -> decrease */
static const double overload_owd[20] = {
    20, 24, 28, 32, 36, 40, 44, 48, 52, 56,
    60, 64, 68, 72, 76, 80, 84, 88, 92, 96
};
/* 欠载：延迟梯度持续下降（队列排空），应判 underuse -> increase */
static const double underuse_owd[20] = {
    80, 77, 74, 71, 68, 65, 62, 59, 56, 53,
    50, 47, 44, 41, 38, 35, 32, 29, 26, 23
};
/* 稳定：延迟在小幅内往复抖动，梯度≈0，应判 normal -> hold */
static const double stable_owd[20] = {
    30, 30.5, 30, 30.5, 30, 30.5, 30, 30.5, 30, 30.5,
    30, 30.5, 30, 30.5, 30, 30.5, 30, 30.5, 30, 30.5
};
/* 三条内置轨迹均无丢包（丢包控制逻辑仍每窗口计算，只是不触发） */
static const int no_loss[20] = { 0 };

static const Trace TRACES[] = {
    { "overload", 20, overload_owd, no_loss },
    { "stable",   20, stable_owd,   no_loss },
    { "underuse", 20, underuse_owd, no_loss },
};
#define TRACE_COUNT ((int)(sizeof(TRACES) / sizeof(TRACES[0])))

static const Trace *find_trace(const char *name)
{
    for (int i = 0; i < TRACE_COUNT; i++)
        if (strcmp(TRACES[i].name, name) == 0) return &TRACES[i];
    return NULL;
}

/* ==================== Trendline 估计 + AIMD 码率控制 ==================== */

/* 最小二乘拟合直线斜率：slope = Cov(x,y)/Var(x)（对 x 平移不变） */
static double trend_slope(const double *x, const double *y, int n)
{
    if (n < 2) return 0.0;
    double sx = 0.0, sy = 0.0, sxx = 0.0, sxy = 0.0;
    for (int i = 0; i < n; i++) {
        sx  += x[i];
        sy  += y[i];
        sxx += x[i] * x[i];
        sxy += x[i] * y[i];
    }
    double denom = (double)n * sxx - sx * sx;
    if (denom == 0.0) return 0.0;
    return ((double)n * sxy - sx * sy) / denom;
}

/* 依据延迟梯度斜率与窗口丢包率给出决策 */
static int decide(double slope, double loss_rate)
{
    if (loss_rate > LOSS_THRESHOLD) return DEC_DECREASE; /* 丢包优先下调 */
    if (slope > OVERUSE_SLOPE)      return DEC_DECREASE; /* 延迟上升 -> 过载 */
    if (slope < UNDERUSE_SLOPE)     return DEC_INCREASE; /* 延迟下降 -> 欠载 */
    return DEC_HOLD;                                     /* 正常 */
}

/*
 * 跑一条轨迹：逐包做到达时间滤波（Trendline），按 WINDOW_PACKETS 个包为一个
 * 窗口做最小二乘拟合，得到延迟梯度斜率；结合窗口丢包率做 AIMD 调整。
 * verbose=1 时打印逐窗口结果与最终汇总。
 * 返回最后一次决策。
 */
static int run_estimate(const Trace *tr, int verbose)
{
    double rate     = INITIAL_KBPS;
    double smoothed = 0.0;   /* 平滑后的延迟梯度 delta */
    double acc      = 0.0;   /* 累计延迟（趋势线纵轴） */
    double prev_arrival = 0.0, prev_send = 0.0;
    int    have_prev = 0;

    double wx[WINDOW_PACKETS], wy[WINDOW_PACKETS]; /* 窗口内 (到达时间, 累计延迟) */
    int    wn = 0, wlost = 0, window_no = 0;
    int    last_dec = DEC_HOLD;

    if (verbose) {
        printf("Trace: %s\n", tr->name);
        printf("InitKbps: %d\n", (int)(rate + 0.5));
    }

    for (int i = 0; i < tr->n; i++) {
        double send    = SEND_INTERVAL_MS * (double)i;
        double arrival = send + tr->owd[i];
        double delta   = 0.0;
        if (have_prev)
            delta = (arrival - prev_arrival) - (send - prev_send);
        prev_arrival = arrival;
        prev_send    = send;
        have_prev    = 1;

        smoothed = 0.9 * smoothed + 0.1 * delta;   /* Trendline 平滑 */
        acc += smoothed;

        wx[wn] = arrival;
        wy[wn] = acc;
        if (tr->lost[i]) wlost++;
        wn++;

        if (wn == WINDOW_PACKETS) {
            double slope     = trend_slope(wx, wy, wn);
            double loss_rate = (double)wlost / (double)wn;
            int    dec       = decide(slope, loss_rate);

            if (dec == DEC_DECREASE)      rate *= DECREASE_FACTOR;
            else if (dec == DEC_INCREASE) rate *= INCREASE_FACTOR;
            if (rate < MIN_KBPS) rate = MIN_KBPS;
            if (rate > MAX_KBPS) rate = MAX_KBPS;

            window_no++;
            last_dec = dec;
            if (verbose)
                printf("Window:%d EstKbps:%d Decision:%s\n",
                       window_no, (int)(rate + 0.5), DEC_NAME[dec]);
            wn = 0;
            wlost = 0;
        }
    }

    if (verbose) {
        printf("FinalKbps:%d\n", (int)(rate + 0.5));
        printf("Decision:%s\n", DEC_NAME[last_dec]);
    }
    return last_dec;
}

/* ==================== 令牌桶整形模拟 ==================== */

/*
 * 令牌桶：以 rate 速率注入令牌，桶容量 = burst 时长的令牌量；桶满即丢令牌。
 * 数据源以 2*rate 的速率产生数据（保证始终有积压），每包 PACKET_BITS 位，
 * 令牌足够才发送。起始桶满（允许一次突发），长程发送速率被限定到 rate。
 * avg_kbps = 发送比特数 / 时长(ms)（bit/ms 数值即 kbps）。
 */
static void run_token(double rate_kbps, double burst_ms, double duration_ms,
                      long *sent_bytes_out, double *avg_kbps_out, int verbose)
{
    double rate_bps   = rate_kbps * 1000.0;
    double cap_bits   = rate_bps * (burst_ms / 1000.0);  /* = rate_kbps * burst_ms */
    double demand_bps = rate_bps * 2.0;
    double packet_bits = (double)PACKET_BITS;
    double tokens  = cap_bits;   /* 起始满桶 */
    double backlog = 0.0;
    long   sent_bytes = 0;

    for (double t = 0.0; t < duration_ms; t += 1.0) {    /* 1ms 步进 */
        tokens += rate_bps * 0.001;
        if (tokens > cap_bits) tokens = cap_bits;
        backlog += demand_bps * 0.001;

        while (tokens >= packet_bits && backlog >= packet_bits) {
            tokens  -= packet_bits;
            backlog -= packet_bits;
            sent_bytes += PACKET_BYTES;
        }
    }

    double avg = ((double)sent_bytes * 8.0) / duration_ms;
    *sent_bytes_out = sent_bytes;
    *avg_kbps_out   = avg;

    if (verbose) {
        printf("TargetKbps:%d\n", (int)(rate_kbps + 0.5));
        printf("BurstMs:%d\n", (int)(burst_ms + 0.5));
        printf("DurationMs:%d\n", (int)(duration_ms + 0.5));
        printf("Packets:%ld\n", sent_bytes / PACKET_BYTES);
        printf("SentKB:%.3f\n", (double)sent_bytes / 1024.0);
        printf("AvgKbps:%.3f\n", avg);
    }
}

/* ==================== 子命令 ==================== */

static int usage(void)
{
    fprintf(stderr,
        "usage:\n"
        "  bitrate_tool estimate --trace <overload|stable|underuse>\n"
        "  bitrate_tool token --rate <kbps> --burst <ms> --duration <ms>\n"
        "  bitrate_tool selfcheck\n");
    return 1;
}

static int parse_double(const char *s, double *out)
{
    char *end = NULL;
    double v = strtod(s, &end);
    if (end == s || *end != '\0') return -1;
    *out = v;
    return 0;
}

static int cmd_estimate(int argc, char **argv)
{
    const char *trace = NULL;
    for (int i = 2; i < argc; i++) {
        if (strcmp(argv[i], "--trace") == 0 && i + 1 < argc) {
            trace = argv[++i];
        } else {
            fprintf(stderr, "unknown option: %s\n", argv[i]);
            return 1;
        }
    }
    if (!trace) {
        fprintf(stderr, "usage: bitrate_tool estimate --trace <overload|stable|underuse>\n");
        return 1;
    }
    const Trace *tr = find_trace(trace);
    if (!tr) {
        fprintf(stderr, "error: unknown trace '%s' (expect overload|stable|underuse)\n", trace);
        return 1;
    }
    run_estimate(tr, 1);
    return 0;
}

static int cmd_token(int argc, char **argv)
{
    double rate = -1.0, burst = -1.0, duration = -1.0;
    for (int i = 2; i < argc; i++) {
        if (strcmp(argv[i], "--rate") == 0 && i + 1 < argc) {
            if (parse_double(argv[++i], &rate) != 0) {
                fprintf(stderr, "invalid --rate: %s\n", argv[i]);
                return 1;
            }
        } else if (strcmp(argv[i], "--burst") == 0 && i + 1 < argc) {
            if (parse_double(argv[++i], &burst) != 0) {
                fprintf(stderr, "invalid --burst: %s\n", argv[i]);
                return 1;
            }
        } else if (strcmp(argv[i], "--duration") == 0 && i + 1 < argc) {
            if (parse_double(argv[++i], &duration) != 0) {
                fprintf(stderr, "invalid --duration: %s\n", argv[i]);
                return 1;
            }
        } else {
            fprintf(stderr, "unknown option: %s\n", argv[i]);
            return 1;
        }
    }
    if (rate <= 0.0 || burst <= 0.0 || duration <= 0.0) {
        fprintf(stderr, "usage: bitrate_tool token --rate <kbps> --burst <ms> --duration <ms>\n");
        return 1;
    }
    long   sent = 0;
    double avg = 0.0;
    run_token(rate, burst, duration, &sent, &avg, 1);
    return 0;
}

/* 内置断言：三条轨迹的期望决策 + 令牌桶平均码率≈目标码率 */
static int cmd_selfcheck(void)
{
    int ok = 1;

    int d_over = run_estimate(find_trace("overload"), 0);
    int c1 = (d_over == DEC_DECREASE);
    printf("overload_decrease: %s\n", c1 ? "PASS" : "FAIL");
    ok &= c1;

    int d_under = run_estimate(find_trace("underuse"), 0);
    int c2 = (d_under == DEC_INCREASE);
    printf("underuse_increase: %s\n", c2 ? "PASS" : "FAIL");
    ok &= c2;

    int d_stable = run_estimate(find_trace("stable"), 0);
    int c3 = (d_stable == DEC_HOLD);
    printf("stable_hold: %s\n", c3 ? "PASS" : "FAIL");
    ok &= c3;

    long   sent = 0;
    double avg = 0.0;
    run_token(500.0, 100.0, 2000.0, &sent, &avg, 0);
    double diff = avg - 500.0;
    if (diff < 0.0) diff = -diff;
    int c4 = (diff <= 0.10 * 500.0);          /* ±10% */
    printf("token_avg_rate: %s\n", c4 ? "PASS" : "FAIL");
    ok &= c4;

    if (ok) {
        printf("PASS\n");
        return 0;
    }
    return 2;
}

int main(int argc, char **argv)
{
    if (argc < 2) return usage();
    if (strcmp(argv[1], "estimate") == 0)  return cmd_estimate(argc, argv);
    if (strcmp(argv[1], "token") == 0)     return cmd_token(argc, argv);
    if (strcmp(argv[1], "selfcheck") == 0) return cmd_selfcheck();
    return usage();
}
