/*
 * downloader.c —— L2-15 视频下载 SDK：分片下载调度 + 断点续传 + 合并校验
 *
 * 素材依据：article 中「视频下载器 / 分片下载 / 断点续传」相关篇目（详见模块 README）。
 *
 * 说明（可测优先的降级设计）：
 *   本工具聚焦「分片调度、断点续传、合并校验」三项核心算法，真实网络传输
 *   （如 HTTP Range 分片拉取）在此以「本地文件随机读」抽象，便于零依赖、可复现地
 *   验证调度与校验逻辑本身。把网络层替换为真实 HTTP 客户端时，本文件的调度骨架不变。
 *
 * 用法：
 *   downloader <input_file> <out_dir> [chunk_size]
 *   chunk_size 默认 65536 字节。
 *
 * 行为：
 *   1. 打开 input_file，按 chunk_size 切成 N 个分片（最后一片可能更小）；
 *   2. 对每个分片 k，目标文件 <out_dir>/part_%04d.bin：
 *        - 若已存在且大小正确，记为 RESUMED（跳过拷贝，体现断点续传）；
 *        - 否则从源文件读取该区间写入分片文件，记为 DOWNLOADED；
 *   3. 全部完成后按顺序把所有分片拼接成 <out_dir>/merged.bin；
 *   4. 计算源文件与 merged.bin 的 CRC32（CRC-32/ISO-HDLC：多项式 0xEDB88320，
 *      初值 0xFFFFFFFF，结果取反）并输出是否一致；
 *   5. 退出前释放全部资源。
 *
 * 退出码：
 *   0  成功且 CRC 一致
 *   1  参数 / 文件错误（参数不对、打不开输入、无法创建目录 / 文件）
 *   2  校验失败（CRC32Match 为 no 时的兜底）
 */
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <stdint.h>

#define WIN32_LEAN_AND_MEAN
#define NOMINMAX
#include <windows.h>

#define DEFAULT_CHUNK_SIZE 65536L
#define PATH_BUF_SIZE      1024

/* ---------- 目录创建：逐级创建，兼容绝对 / 相对路径 ---------- */
static int ensure_dir(const char *path)
{
    char buf[PATH_BUF_SIZE];
    size_t len = strlen(path);
    if (len == 0 || len >= sizeof(buf)) return -1;
    memcpy(buf, path, len + 1);

    size_t start = 1;
    if (len >= 2 && buf[1] == ':') start = 3; /* 跳过 "D:\" / "D:/"，避免把盘符当目录 */

    for (char *p = buf + start; *p != '\0'; p++) {
        if (*p == '/' || *p == '\\') {
            char sep = *p;
            *p = '\0';
            if (buf[0] != '\0' && !CreateDirectoryA(buf, NULL)) {
                DWORD err = GetLastError();
                if (err != ERROR_ALREADY_EXISTS) { *p = sep; return -1; }
            }
            *p = sep;
        }
    }
    if (!CreateDirectoryA(buf, NULL)) {
        DWORD err = GetLastError();
        if (err != ERROR_ALREADY_EXISTS) return -1;
    }
    return 0;
}

/* ---------- 文件大小查询：成功返回 0，失败返回 -1 ---------- */
static int file_size(const char *path, long *out)
{
    FILE *fp = fopen(path, "rb");
    if (!fp) return -1;
    if (fseek(fp, 0, SEEK_END) != 0) { fclose(fp); return -1; }
    long size = ftell(fp);
    fclose(fp);
    if (size < 0) return -1;
    *out = size;
    return 0;
}

/* ---------- CRC32（CRC-32/ISO-HDLC）查表 ---------- */
static uint32_t g_crc_table[256];

static void crc32_init(void)
{
    for (uint32_t i = 0; i < 256; i++) {
        uint32_t c = i;
        for (int k = 0; k < 8; k++)
            c = (c & 1u) ? (0xEDB88320u ^ (c >> 1)) : (c >> 1);
        g_crc_table[i] = c;
    }
}

/* 计算整个文件的 CRC32：成功返回 0，失败返回 -1 */
static int crc32_file(const char *path, uint32_t *out)
{
    FILE *fp = fopen(path, "rb");
    if (!fp) return -1;

    uint32_t crc = 0xFFFFFFFFu;
    unsigned char buf[65536];
    size_t n;
    while ((n = fread(buf, 1, sizeof(buf), fp)) > 0) {
        for (size_t i = 0; i < n; i++)
            crc = g_crc_table[(crc ^ buf[i]) & 0xffu] ^ (crc >> 8);
    }
    int read_err = ferror(fp);
    fclose(fp);
    if (read_err) return -1;

    *out = crc ^ 0xFFFFFFFFu;
    return 0;
}

int main(int argc, char **argv)
{
    if (argc < 3 || argc > 4) {
        fprintf(stderr,
                "usage: downloader <input_file> <out_dir> [chunk_size]\n"
                "  chunk_size 默认 65536 字节\n");
        return 1;
    }

    const char *input_path = argv[1];
    const char *out_dir    = argv[2];

    long chunk_size = DEFAULT_CHUNK_SIZE;
    if (argc == 4) {
        char *end = NULL;
        long v = strtol(argv[3], &end, 10);
        if (!end || *end != '\0' || v <= 0) {
            fprintf(stderr, "ERROR: invalid chunk_size '%s'\n", argv[3]);
            return 1;
        }
        chunk_size = v;
    }

    /* 源文件大小 */
    long input_size = 0;
    if (file_size(input_path, &input_size) != 0) {
        fprintf(stderr, "ERROR: cannot open input file: %s\n", input_path);
        return 1;
    }

    /* 分片数 */
    long n_chunks = (input_size + chunk_size - 1) / chunk_size;

    printf("Input: %s\n", input_path);
    printf("InputSize: %ld\n", input_size);
    printf("ChunkSize: %ld\n", chunk_size);
    printf("Chunks: %ld\n", n_chunks);
    printf("---\n");

    /* 创建输出目录 */
    if (ensure_dir(out_dir) != 0) {
        fprintf(stderr, "ERROR: cannot create out_dir: %s\n", out_dir);
        return 1;
    }

    FILE *src = fopen(input_path, "rb");
    if (!src) {
        fprintf(stderr, "ERROR: cannot open input file: %s\n", input_path);
        return 1;
    }

    unsigned char *buf = (unsigned char *)malloc((size_t)chunk_size);
    if (!buf) {
        fprintf(stderr, "ERROR: out of memory\n");
        fclose(src);
        return 1;
    }

    /* ----- 分片调度：断点续传判定 + 落盘 ----- */
    int rc = 0;
    for (long k = 0; k < n_chunks; k++) {
        long offset = k * chunk_size;
        long want   = input_size - offset;
        if (want > chunk_size) want = chunk_size;

        char part_name[64];
        char part_path[PATH_BUF_SIZE];
        snprintf(part_name, sizeof(part_name), "part_%04ld.bin", k);
        snprintf(part_path, sizeof(part_path), "%s/%s", out_dir, part_name);

        /* 断点续传：分片已存在且大小正确则复用 */
        long existing = 0;
        if (file_size(part_path, &existing) == 0 && existing == want) {
            printf("Chunk#%ld bytes=%ld part=%s RESUMED\n", k, want, part_name);
            continue;
        }

        if (fseek(src, offset, SEEK_SET) != 0) {
            fprintf(stderr, "ERROR: seek failed at chunk %ld\n", k);
            rc = 1;
            break;
        }
        if (want > 0 && fread(buf, 1, (size_t)want, src) != (size_t)want) {
            fprintf(stderr, "ERROR: read failed at chunk %ld\n", k);
            rc = 1;
            break;
        }

        FILE *pf = fopen(part_path, "wb");
        if (!pf) {
            fprintf(stderr, "ERROR: cannot create part file: %s\n", part_path);
            rc = 1;
            break;
        }
        if (want > 0 && fwrite(buf, 1, (size_t)want, pf) != (size_t)want) {
            fprintf(stderr, "ERROR: write failed: %s\n", part_path);
            fclose(pf);
            rc = 1;
            break;
        }
        fclose(pf);

        printf("Chunk#%ld bytes=%ld part=%s DOWNLOADED\n", k, want, part_name);
    }

    if (rc != 0) {
        free(buf);
        fclose(src);
        return rc;
    }

    /* ----- 合并：按分片顺序拼接 ----- */
    char merged_path[PATH_BUF_SIZE];
    snprintf(merged_path, sizeof(merged_path), "%s/merged.bin", out_dir);

    FILE *mf = fopen(merged_path, "wb");
    if (!mf) {
        fprintf(stderr, "ERROR: cannot create merged file: %s\n", merged_path);
        free(buf);
        fclose(src);
        return 1;
    }

    long merged_size = 0;
    for (long k = 0; k < n_chunks && rc == 0; k++) {
        long offset = k * chunk_size;
        long want   = input_size - offset;
        if (want > chunk_size) want = chunk_size;

        char part_path[PATH_BUF_SIZE];
        snprintf(part_path, sizeof(part_path), "%s/part_%04ld.bin", out_dir, k);

        FILE *pf = fopen(part_path, "rb");
        if (!pf) {
            fprintf(stderr, "ERROR: cannot open part file: %s\n", part_path);
            rc = 1;
            break;
        }
        size_t n = (want > 0) ? fread(buf, 1, (size_t)want, pf) : 0;
        fclose(pf);
        if (n != (size_t)want) {
            fprintf(stderr, "ERROR: short read on part file: %s\n", part_path);
            rc = 1;
            break;
        }
        if (want > 0 && fwrite(buf, 1, (size_t)want, mf) != (size_t)want) {
            fprintf(stderr, "ERROR: write failed: %s\n", merged_path);
            rc = 1;
            break;
        }
        merged_size += want;
    }

    fclose(mf);
    free(buf);
    fclose(src);

    if (rc != 0) {
        return rc;
    }

    printf("Merged: %s\n", merged_path);
    printf("MergedSize: %ld\n", merged_size);

    /* ----- 校验：源文件 vs 合并文件 CRC32 ----- */
    crc32_init();
    uint32_t crc_src = 0;
    uint32_t crc_merged = 0;
    if (crc32_file(input_path, &crc_src) != 0 ||
        crc32_file(merged_path, &crc_merged) != 0) {
        fprintf(stderr, "ERROR: cannot compute CRC32\n");
        return 1;
    }

    int match = (crc_src == crc_merged);
    printf("CRC32: %08x\n", crc_src);
    printf("CRC32Match: %s\n", match ? "yes" : "no");

    if (!match) {
        fprintf(stderr,
                "ERROR: CRC32 mismatch (src=%08x merged=%08x)\n",
                crc_src, crc_merged);
        return 2;
    }

    printf("OK\n");
    return 0;
}
