/*
 * denoise_demo.c —— 频域语音降噪算法实现（谱减法 spectral subtraction）
 *
 * 功能：
 *   1) 合成一段“干净语音”：若干正弦分量之和（300/900/1800 Hz），长度 N = 2 * 44100；
 *   2) 叠加固定种子生成的白噪声得到 noisy = clean + noise（噪声量级由 noise_db 控制）；
 *   3) 对 noisy 做 STFT（Hann 窗、窗长 fft_size、50% 跳步），逐帧用自带 radix-2 FFT；
 *   4) 在幅度谱上做谱减：|S| = max(|Y| - alpha * |N|, beta * |Y|)，保留原相位；
 *   5) IFFT 后按 Hann 窗 overlap-add 重建去噪信号；
 *   6) 分别计算 noisy / 去噪输出的 SNR，给出 SNR 提升（Improvement）。
 *
 * 噪声估计：白噪声频谱平坦，而干净信号最高只有 1800 Hz，
 *   因此用噪声段（高频纯噪区，> 2500 Hz）的平均幅度谱作为“已知噪声底”，
 *   避免用帧均值估计时把恒定音调一起减掉。
 *
 * 用法：
 *   denoise_demo [fft_size] [noise_db]
 *   默认 fft_size = 512，noise_db = 5。
 *
 * 退出码：
 *   0  成功
 *   1  参数错误（fft_size 非 2 的幂 / <= 0 等）
 *   2  降噪异常（Improvement_dB <= 0）
 *
 * 说明：
 *   单文件 C11，无第三方依赖，自带迭代式 radix-2 FFT/IFFT，结果确定性（固定 srand 种子）。
 */
#define _USE_MATH_DEFINES
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <math.h>

typedef struct { double re, im; } cplx;

/* ---------------- 迭代式 radix-2 FFT / IFFT ----------------
 * n 必须为 2 的幂。inverse != 0 时做逆变换（并除以 n）。 */
static void fft(cplx *a, int n, int inverse)
{
    /* 位反转置换 */
    for (int i = 1, j = 0; i < n; i++) {
        int bit = n >> 1;
        for (; j & bit; bit >>= 1) j ^= bit;
        j ^= bit;
        if (i < j) { cplx t = a[i]; a[i] = a[j]; a[j] = t; }
    }
    /* 蝶形运算 */
    for (int len = 2; len <= n; len <<= 1) {
        double ang = (inverse ? 2.0 : -2.0) * M_PI / (double)len;
        cplx wl = { cos(ang), sin(ang) };
        int half = len >> 1;
        for (int i = 0; i < n; i += len) {
            cplx w = { 1.0, 0.0 };
            for (int k = 0; k < half; k++) {
                cplx u = a[i + k];
                cplx v = a[i + k + half];
                cplx t;
                t.re = v.re * w.re - v.im * w.im;
                t.im = v.re * w.im + v.im * w.re;
                a[i + k].re        = u.re + t.re;
                a[i + k].im        = u.im + t.im;
                a[i + k + half].re = u.re - t.re;
                a[i + k + half].im = u.im - t.im;
                /* w *= wl */
                double nre = w.re * wl.re - w.im * wl.im;
                double nim = w.re * wl.im + w.im * wl.re;
                w.re = nre; w.im = nim;
            }
        }
    }
    if (inverse) {
        for (int i = 0; i < n; i++) { a[i].re /= n; a[i].im /= n; }
    }
}

static int is_pow2(int v) { return v > 0 && (v & (v - 1)) == 0; }

/* 计算 SNR(dB) = 10 * log10( sum(ref^2) / sum((x-ref)^2) ) */
static double snr_db(const double *ref, const double *x, int n)
{
    double ps = 0.0, pe = 1e-20;
    for (int i = 0; i < n; i++) {
        ps += ref[i] * ref[i];
        double e = x[i] - ref[i];
        pe += e * e;
    }
    return 10.0 * log10(ps / pe);
}

int main(int argc, char **argv)
{
    int    fft_size = 512;
    double noise_db = 5.0;

    if (argc >= 2) {
        char *end = NULL;
        long v = strtol(argv[1], &end, 10);
        if (!end || *end != '\0' || v <= 0 || !is_pow2((int)v)) {
            fprintf(stderr, "参数错误: fft_size 必须是 2 的幂且 > 0（收到 '%s'）\n", argv[1]);
            return 1;
        }
        fft_size = (int)v;
    }
    if (argc >= 3) {
        char *end = NULL;
        double v = strtod(argv[2], &end);
        if (!end || *end != '\0') {
            fprintf(stderr, "参数错误: noise_db 非法（收到 '%s'）\n", argv[2]);
            return 1;
        }
        noise_db = v;
    }
    if (fft_size < 8) {
        fprintf(stderr, "参数错误: fft_size 至少为 8（收到 %d）\n", fft_size);
        return 1;
    }

    const int    fs = 44100;
    const int    N  = 2 * fs;                 /* 88200 */
    const double A1 = 1.0, A2 = 0.6, A3 = 0.4;/* 三个谐波幅度 */

    /* ---------- 1) 合成干净信号 ---------- */
    double *clean = (double *)malloc(sizeof(double) * (size_t)N);
    if (!clean) { fprintf(stderr, "内存不足\n"); return 1; }
    double sig_pow = 0.0;
    for (int n = 0; n < N; n++) {
        double t = (double)n / (double)fs;
        clean[n] = A1 * sin(2.0 * M_PI *  300.0 * t)
                 + A2 * sin(2.0 * M_PI *  900.0 * t)
                 + A3 * sin(2.0 * M_PI * 1800.0 * t);
        sig_pow += clean[n] * clean[n];
    }
    double sig_rms = sqrt(sig_pow / N);

    /* ---------- 2) 生成白噪声并叠加 ----------
     * noise_db 视为输入信噪比(dB)：噪声 rms = 信号 rms * 10^(-noise_db/20)。*/
    double noise_std = sig_rms * pow(10.0, -noise_db / 20.0);
    double *noisy = (double *)malloc(sizeof(double) * (size_t)N);
    if (!noisy) { fprintf(stderr, "内存不足\n"); return 1; }
    srand(12345);                              /* 固定种子，结果确定性 */
    double nz_scale = noise_std * sqrt(3.0);   /* 均匀分布 [-s,s] 的 std = s/sqrt(3) */
    for (int n = 0; n < N; n++) {
        double u = (double)rand() / (double)RAND_MAX * 2.0 - 1.0; /* [-1,1] */
        noisy[n] = clean[n] + nz_scale * u;
    }

    double snr_in = snr_db(clean, noisy, N);

    /* ---------- STFT 参数 ---------- */
    const int hop = fft_size / 2;              /* 50% 重叠 */
    /* Hann 窗（周期型） */
    double *win = (double *)malloc(sizeof(double) * (size_t)fft_size);
    if (!win) { fprintf(stderr, "内存不足\n"); return 1; }
    for (int i = 0; i < fft_size; i++)
        win[i] = 0.5 * (1.0 - cos(2.0 * M_PI * i / (double)fft_size));

    /* 在信号两端补零，规避 overlap-add 边界归一化问题 */
    const int pad_l = fft_size / 2;
    const int pad_r = fft_size;
    const int M     = N + pad_l + pad_r;
    double *buf = (double *)calloc((size_t)M, sizeof(double));
    if (!buf) { fprintf(stderr, "内存不足\n"); return 1; }
    for (int n = 0; n < N; n++) buf[pad_l + n] = noisy[n];

    double *out  = (double *)calloc((size_t)M, sizeof(double));
    double *norm = (double *)calloc((size_t)M, sizeof(double));
    if (!out || !norm) { fprintf(stderr, "内存不足\n"); return 1; }

    /* ---------- 3) 噪声幅度底估计（高频纯噪区 [2500, fs/2]） ---------- */
    const double f_lo = 2500.0;                         /* 高于最高音调 1800Hz + 余量 */
    int k_lo = (int)ceil(f_lo / ((double)fs / fft_size));
    if (k_lo < 1) k_lo = 1;
    int k_hi = fft_size / 2;                            /* 含 Nyquist */
    double noise_sum = 0.0;
    long   noise_cnt = 0;

    /* 第一遍：估计噪声底 */
    cplx *X = (cplx *)malloc(sizeof(cplx) * (size_t)fft_size);
    if (!X) { fprintf(stderr, "内存不足\n"); return 1; }
    for (int s = 0; s + fft_size <= M; s += hop) {
        for (int k = 0; k < fft_size; k++) {
            X[k].re = buf[s + k] * win[k];
            X[k].im = 0.0;
        }
        fft(X, fft_size, 0);
        for (int k = k_lo; k <= k_hi; k++) {
            double mag = hypot(X[k].re, X[k].im);
            noise_sum += mag;
            noise_cnt++;
        }
    }
    double noise_floor = (noise_cnt > 0) ? noise_sum / (double)noise_cnt : 0.0;

    /* ---------- 4) 谱减 + overlap-add 重建 ---------- */
    const double alpha = 1.5;    /* 过减因子 */
    const double beta  = 0.02;   /* 谱底系数 */

    for (int s = 0; s + fft_size <= M; s += hop) {
        for (int k = 0; k < fft_size; k++) {
            X[k].re = buf[s + k] * win[k];
            X[k].im = 0.0;
        }
        fft(X, fft_size, 0);

        for (int k = 0; k < fft_size; k++) {
            double mag = hypot(X[k].re, X[k].im);
            double phase_re, phase_im;
            if (mag > 1e-20) { phase_re = X[k].re / mag; phase_im = X[k].im / mag; }
            else             { phase_re = 1.0;          phase_im = 0.0; }
            double sub = mag - alpha * noise_floor;
            double flo = beta * mag;
            double newmag = sub > flo ? sub : flo;
            if (newmag < 0.0) newmag = 0.0;
            X[k].re = newmag * phase_re;
            X[k].im = newmag * phase_im;
        }
        fft(X, fft_size, 1);

        for (int k = 0; k < fft_size; k++) {
            out[s + k]  += X[k].re * win[k];
            norm[s + k] += win[k] * win[k];
        }
    }

    /* ---------- 归一化，取回原始区间 ---------- */
    double *den = (double *)malloc(sizeof(double) * (size_t)N);
    if (!den) { fprintf(stderr, "内存不足\n"); return 1; }
    for (int n = 0; n < N; n++) {
        int idx = pad_l + n;
        den[n] = (norm[idx] > 1e-12) ? out[idx] / norm[idx] : 0.0;
    }

    double snr_out = snr_db(clean, den, N);
    double improve = snr_out - snr_in;

    /* ---------- 输出 ---------- */
    printf("SampleRate: %d\n", fs);
    printf("FFTSize: %d\n", fft_size);
    printf("NoiseDB: %g\n", noise_db);
    printf("Samples: %d\n", N);
    printf("SNR_in_dB: %.2f\n", snr_in);
    printf("SNR_out_dB: %.2f\n", snr_out);
    printf("Improvement_dB: %.2f\n", improve);
    printf("OK\n");

    free(clean); free(noisy); free(win); free(buf);
    free(out); free(norm); free(X); free(den);

    if (improve <= 0.0) return 2;
    return 0;
}
