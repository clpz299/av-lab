/*
 * aec_demo.c —— L2-16 Speex 回声消除代码分析（NLMS 自适应回声消除）
 *
 * 素材依据：article/003（Speex 回声消除代码分析）
 *
 * 功能：
 *   用 NLMS（归一化最小均方）自适应 FIR 滤波器实现一个回声消除（AEC）内核，
 *   在确定性合成的“远端参考 + 房间回声 + 近端噪声”数据上定量验证消回声效果。
 *
 *   合成数据（全部固定种子、跨运行一致）：
 *     x[n]   远端参考信号，白噪声，n = 0..N-1（N = 8192）；
 *     h[k]   房间冲激响应，指数衰减随机系数 h[k] = u * exp(-k/8)，长度 = filter_len；
 *     mic[n] 麦克风信号 = (x*h)[n] + v[n]，(x*h) 为线性卷积（回声），v[n] 为极小的近端噪声。
 *
 *   NLMS 迭代（逐样本）：
 *     y_hat[n] = sum_k h_hat[k] * x[n-k]
 *     e[n]     = mic[n] - y_hat[n]
 *     h_hat[k] += mu * e[n] * x[n-k] / (eps + sum_j x[n-j]^2)
 *
 *   ERLE（Echo Return Loss Enhancement，回声返回损耗增益）：
 *     跳过收敛前 1/4，取后 3/4 段计算
 *     ERLE = 10 * log10( sum(mic^2) / sum(e^2) )   [dB]
 *
 * 用法：
 *   aec_demo [filter_len] [mu]     默认 filter_len=64, mu=0.5
 *
 * 退出码：
 *   0  成功
 *   1  参数错误（负数/0/非数值）
 *   2  算法未收敛（ERLE_dB <= 0，理论不应发生）
 */

#include <stdio.h>
#include <stdlib.h>
#include <errno.h>
#include <math.h>

#define N_SAMPLES   8192        /* 远端参考信号长度 */
#define SEED        12345       /* 固定随机种子，保证确定性 */
#define NLMS_EPS    1e-6        /* NLMS 归一化分母保护项 */
#define NEAREND_AMP 1e-3        /* 近端噪声幅度（极小） */
#define CONV_THRESH 10.0        /* Converged 判据：ERLE_dB > 10 */

/* 均匀分布于 [-1, 1] 的伪随机数 */
static double frand(void)
{
    return (double)rand() / (double)RAND_MAX * 2.0 - 1.0;
}

/* 带前导零的参考信号取值：索引越界（n<0 或 n>=N）视为 0 */
static double x_at(const double *x, int n)
{
    return (n >= 0 && n < N_SAMPLES) ? x[n] : 0.0;
}

int main(int argc, char **argv)
{
    long   filter_len = 64;
    double mu         = 0.5;

    if (argc > 3) {
        fprintf(stderr, "用法: aec_demo [filter_len] [mu]\n");
        return 1;
    }

    /* ---- 解析 filter_len ---- */
    if (argc >= 2) {
        char *endp = NULL;
        errno = 0;
        long v = strtol(argv[1], &endp, 10);
        if (errno != 0 || endp == argv[1] || *endp != '\0' || v <= 0) {
            fprintf(stderr, "错误：filter_len 必须为正整数（收到 \"%s\"）\n", argv[1]);
            return 1;
        }
        filter_len = v;
    }

    /* ---- 解析 mu ---- */
    if (argc >= 3) {
        char *endp = NULL;
        errno = 0;
        double v = strtod(argv[2], &endp);
        if (errno != 0 || endp == argv[2] || *endp != '\0' || v <= 0.0) {
            fprintf(stderr, "错误：mu 必须为正数（收到 \"%s\"）\n", argv[2]);
            return 1;
        }
        mu = v;
    }

    const int L = (int)filter_len;

    /* ---- 分配缓冲区 ---- */
    double *x     = (double *)malloc(sizeof(double) * N_SAMPLES);
    double *h     = (double *)malloc(sizeof(double) * (size_t)L);
    double *v     = (double *)malloc(sizeof(double) * N_SAMPLES);
    double *mic   = (double *)malloc(sizeof(double) * N_SAMPLES);
    double *e     = (double *)malloc(sizeof(double) * N_SAMPLES);
    double *h_hat = (double *)calloc((size_t)L, sizeof(double));
    if (!x || !h || !v || !mic || !e || !h_hat) {
        fprintf(stderr, "错误：内存分配失败\n");
        free(x); free(h); free(v); free(mic); free(e); free(h_hat);
        return 1;
    }

    /* ---- 1) 生成远端参考信号 x[n] 与近端噪声 v[n] ---- */
    srand(SEED);
    for (int n = 0; n < N_SAMPLES; n++) x[n] = frand();
    for (int n = 0; n < N_SAMPLES; n++) v[n] = NEAREND_AMP * frand();

    /* ---- 2) 生成房间冲激响应 h[k] = rand * exp(-k/8) ---- */
    for (int k = 0; k < L; k++) h[k] = frand() * exp(-(double)k / 8.0);

    /* ---- 3) 合成麦克风信号 mic[n] = (x*h)[n] + v[n]（线性卷积回声 + 近端噪声）---- */
    for (int n = 0; n < N_SAMPLES; n++) {
        double echo = 0.0;
        for (int k = 0; k < L; k++)
            echo += h[k] * x_at(x, n - k);
        mic[n] = echo + v[n];
    }

    /* ---- 4) NLMS 自适应迭代 ---- */
    for (int n = 0; n < N_SAMPLES; n++) {
        /* 估计回声 y_hat 与残差 e */
        double y_hat = 0.0;
        for (int k = 0; k < L; k++)
            y_hat += h_hat[k] * x_at(x, n - k);
        double err = mic[n] - y_hat;
        e[n] = err;

        /* 归一化用参考信号总功率 */
        double norm = NLMS_EPS;
        for (int k = 0; k < L; k++) {
            double xs = x_at(x, n - k);
            norm += xs * xs;
        }

        /* 系数更新 h_hat += mu * e * x / norm */
        for (int k = 0; k < L; k++)
            h_hat[k] += mu * err * x_at(x, n - k) / norm;
    }

    /* ---- 5) 计算 ERLE（跳过收敛前 1/4，取后 3/4 段）---- */
    int    start   = N_SAMPLES / 4;
    double sum_mic = 0.0, sum_e = 0.0;
    for (int n = start; n < N_SAMPLES; n++) {
        sum_mic += mic[n] * mic[n];
        sum_e   += e[n] * e[n];
    }
    double erle = 10.0 * log10(sum_mic / sum_e);

    /* ---- 6) 输出 ---- */
    printf("FilterLen: %d\n", L);
    printf("Mu: %.2f\n", mu);
    printf("Samples: %d\n", N_SAMPLES);
    printf("ERLE_dB: %.2f\n", erle);
    printf("Converged: %s\n", (erle > CONV_THRESH) ? "yes" : "no");
    printf("OK\n");

    int rc = (erle <= 0.0) ? 2 : 0;

    free(x); free(h); free(v); free(mic); free(e); free(h_hat);
    return rc;
}
