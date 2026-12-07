/*
 * reverb_demo.c —— Schroeder 混响算法实现（并联梳状 + 串联全通）
 *
 * 素材依据：article/004、article/030（房间声学原理与 Schroeder 混响算法实现）
 *
 * 功能：
 *   用经典的 Schroeder 结构对单位冲激响应做混响：
 *     - 4 个并联反馈梳状滤波器（comb）：y[n] = x[n] + g * y[n-D]；
 *     - 4 路梳状输出求和后，串联 2 级全通滤波器（allpass），
 *       全通采用单延迟线等价形式：
 *         w[n] = v[n] + a * w[n-D];  y[n] = -a * w[n] + w[n-D];
 *       其传递函数 H(z) = (z^-D - a) / (1 - a z^-D) 为全通。
 *   对 delta 冲激得到混响冲激响应 h[n]，再由 Schroeder 反向积分
 *   EDC(t) = 10*log10(∫_t^∞ h^2 / ∫_0^∞ h^2) 估计 RT60：
 *   对 -5dB~-35dB 段线性拟合外推得到下降 60dB 所需时间。
 *
 * 用法：
 *   reverb_demo [room_size] [decay]
 *     room_size 默认 1（梳状/全通延迟按此缩放，房间越大混响越长）
 *     decay     默认 0.8（梳状反馈增益 g = decay，须 < 1 以保证稳定）
 *
 * 退出码：
 *   0  成功（打印 RT60_s / TailEnergyRatio 等）
 *   1  参数错误
 *   2  混响异常（RT60<=0 或尾音能量为 0）
 *
 * 说明：
 *   采样率固定 44100。冲激响应长度 N 取「最长梳状延迟的 20 个周期」，
 *   既保证 -5dB~-35dB 拟合段都能落在响应内，又保证后 1/4 段仍有可测的
 *   混响尾音（若取 3s 而 RT60 仅约 1s，尾段能量早已衰减为 0）。
 *   结果确定性：无随机数，固定参数下输出完全可复现。
 */
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <math.h>

#define SAMPLE_RATE 44100
#define AP_GAIN     0.5          /* 全通增益（固定） */
#define TAIL_PERIODS 20          /* 响应长度 = TAIL_PERIODS * 最长梳状延迟 */

/* Schroeder 经典梳状延迟（样本数，room_size=1 时） */
static const int COMB_BASE[4] = { 1116, 1188, 1277, 1356 };
/* Schroeder 经典全通延迟（样本数，room_size=1 时） */
static const int AP_BASE[2]   = { 556, 441 };

static void usage(void)
{
    fprintf(stderr, "usage: reverb_demo [room_size] [decay]\n"
                    "  room_size  默认 1（>0）\n"
                    "  decay      默认 0.8（梳状反馈增益，0<decay<1）\n");
}

int main(int argc, char **argv)
{
    double room_size = 1.0;
    double decay     = 0.8;

    if (argc > 3) { usage(); return 1; }

    if (argc >= 2) {
        char *end = NULL;
        room_size = strtod(argv[1], &end);
        if (end == argv[1] || *end != '\0') { fprintf(stderr, "invalid room_size: %s\n", argv[1]); return 1; }
    }
    if (argc >= 3) {
        char *end = NULL;
        decay = strtod(argv[2], &end);
        if (end == argv[2] || *end != '\0') { fprintf(stderr, "invalid decay: %s\n", argv[2]); return 1; }
    }
    if (!(room_size > 0.0)) { fprintf(stderr, "room_size must be > 0\n"); return 1; }
    if (!(decay > 0.0 && decay < 1.0)) { fprintf(stderr, "decay must be in (0,1)\n"); return 1; }

    /* 按 room_size 缩放延迟（房间越大，反射路径越长 -> RT60 越长） */
    int comb_d[4], ap_d[2];
    for (int i = 0; i < 4; i++) {
        comb_d[i] = (int)((double)COMB_BASE[i] * room_size + 0.5);
        if (comb_d[i] < 1) comb_d[i] = 1;
    }
    for (int j = 0; j < 2; j++) {
        ap_d[j] = (int)((double)AP_BASE[j] * room_size + 0.5);
        if (ap_d[j] < 1) ap_d[j] = 1;
    }

    int dmax = comb_d[0];
    for (int i = 1; i < 4; i++) if (comb_d[i] > dmax) dmax = comb_d[i];
    int N = TAIL_PERIODS * dmax;            /* 冲激响应长度 */

    double *h = (double *)malloc((size_t)N * sizeof(double));
    if (!h) { fprintf(stderr, "out of memory\n"); return 2; }

    /* 各滤波器延迟线（圆弧缓冲） */
    double *comb_buf[4]; int comb_idx[4];
    double *ap_buf[2];   int ap_idx[2];
    for (int i = 0; i < 4; i++) {
        comb_buf[i] = (double *)calloc((size_t)comb_d[i], sizeof(double));
        comb_idx[i] = 0;
        if (!comb_buf[i]) { fprintf(stderr, "out of memory\n"); return 2; }
    }
    for (int j = 0; j < 2; j++) {
        ap_buf[j] = (double *)calloc((size_t)ap_d[j], sizeof(double));
        ap_idx[j] = 0;
        if (!ap_buf[j]) { fprintf(stderr, "out of memory\n"); return 2; }
    }

    /* 逐样本混响：delta 输入 -> 并联梳状求和 -> 串联两级全通 */
    for (int n = 0; n < N; n++) {
        double x = (n == 0) ? 1.0 : 0.0;

        double sum = 0.0;
        for (int i = 0; i < 4; i++) {
            double old = comb_buf[i][comb_idx[i]];   /* y[n-D] */
            double y   = x + decay * old;
            comb_buf[i][comb_idx[i]] = y;
            if (++comb_idx[i] == comb_d[i]) comb_idx[i] = 0;
            sum += y;
        }

        double v = sum;
        for (int j = 0; j < 2; j++) {
            double old = ap_buf[j][ap_idx[j]];       /* w[n-D] */
            double w   = v + AP_GAIN * old;
            ap_buf[j][ap_idx[j]] = w;
            if (++ap_idx[j] == ap_d[j]) ap_idx[j] = 0;
            v = -AP_GAIN * w + old;                  /* y[n] = -a*w[n] + w[n-D] */
        }
        h[n] = v;
    }

    /* Schroeder 反向积分能量衰减曲线 EDC(t) */
    double total = 0.0;
    for (int n = 0; n < N; n++) total += h[n] * h[n];
    if (total <= 0.0) { fprintf(stderr, "reverb error: zero energy\n"); return 2; }

    double *edc = (double *)malloc((size_t)N * sizeof(double));
    if (!edc) { fprintf(stderr, "out of memory\n"); return 2; }
    double acc = 0.0;
    for (int n = N - 1; n >= 0; n--) {
        acc += h[n] * h[n];
        edc[n] = (acc > 0.0) ? 10.0 * log10(acc / total) : -300.0;
    }

    /* 取 -5dB ~ -35dB 段；若响应内未达 -35dB 则取到末尾 */
    int i5 = -1, i35 = -1;
    for (int n = 0; n < N; n++) {
        if (i5  < 0 && edc[n] <= -5.0)  i5  = n;
        if (i35 < 0 && edc[n] <= -35.0) i35 = n;
    }
    if (i5 < 0) {
        fprintf(stderr, "reverb error: EDC never reaches -5 dB\n");
        free(edc);
        for (int i = 0; i < 4; i++) free(comb_buf[i]);
        for (int j = 0; j < 2; j++) free(ap_buf[j]);
        free(h);
        return 2;
    }
    if (i35 < 0) i35 = N - 1;
    if (i35 <= i5) {
        fprintf(stderr, "reverb error: decay segment too short\n");
        free(edc);
        for (int i = 0; i < 4; i++) free(comb_buf[i]);
        for (int j = 0; j < 2; j++) free(ap_buf[j]);
        free(h);
        return 2;
    }

    /* 对 (t, EDC) 做最小二乘线性拟合，外推 -60dB 时间即 RT60 */
    double sx = 0.0, sy = 0.0, sxx = 0.0, sxy = 0.0;
    int cnt = 0;
    for (int n = i5; n <= i35; n++) {
        double t = (double)n / (double)SAMPLE_RATE;
        sx += t; sy += edc[n]; sxx += t * t; sxy += t * edc[n];
        cnt++;
    }
    double denom = (double)cnt * sxx - sx * sx;
    double slope = (denom != 0.0) ? ((double)cnt * sxy - sx * sy) / denom : 0.0;
    double rt60  = (slope < 0.0) ? 60.0 / (-slope) : 0.0;   /* dB/s -> s */

    /* 后 1/4 段能量占比：确认存在混响尾音 */
    double tail = 0.0;
    for (int n = 3 * N / 4; n < N; n++) tail += h[n] * h[n];
    double tail_ratio = tail / total;

    if (!(rt60 > 0.0) || !(tail_ratio > 0.0)) {
        fprintf(stderr, "reverb error: RT60<=0 or tail energy=0\n");
        free(edc);
        for (int i = 0; i < 4; i++) free(comb_buf[i]);
        for (int j = 0; j < 2; j++) free(ap_buf[j]);
        free(h);
        return 2;
    }

    printf("SampleRate: %d\n", SAMPLE_RATE);
    printf("RoomSize: %g\n", room_size);
    printf("Decay: %g\n", decay);
    printf("CombDelays: %d,%d,%d,%d\n", comb_d[0], comb_d[1], comb_d[2], comb_d[3]);
    printf("AllpassDelays: %d,%d\n", ap_d[0], ap_d[1]);
    printf("ResponseLen: %d\n", N);
    printf("RT60_s: %.2f\n", rt60);
    printf("TailEnergyRatio: %.4f\n", tail_ratio);
    printf("OK\n");

    free(edc);
    for (int i = 0; i < 4; i++) free(comb_buf[i]);
    for (int j = 0; j < 2; j++) free(ap_buf[j]);
    free(h);
    return 0;
}
