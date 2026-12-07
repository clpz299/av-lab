/*
 * seg_cache.c —— L2-13 边下边播：本地代理的分片预取 + 有界缓存淘汰模拟器
 *
 * 素材依据：article/008（流媒体协议介绍，HLS 段）
 *
 * 功能：
 *   解析 HLS 的 media playlist（.m3u8），取出 #EXT-X-TARGETDURATION、
 *   每条 #EXTINF 及其紧随的分片 URI；
 *   用「有界缓存 + 前向预取」的确定性模型模拟“边下边播”：
 *     1) 开始播放前先预取前 capacity 个分片；
 *     2) 播放第 i 个分片：命中缓存记 HIT，否则记 MISS 并立即获取；
 *     3) 播完后预取第 i+capacity 个分片（若存在），并淘汰缓存中最早的分片
 *        以维持容量上限，淘汰一次 Evictions++；
 *   输出各分片的命中情况与汇总统计（Hits/Misses/Evictions/HitRatio）。
 *
 * 用法：
 *   seg_cache <media.m3u8> [cache_capacity]     默认 cache_capacity = 2
 *
 * 退出码：
 *   0  成功（含 OK 汇总行）
 *   1  参数/文件错误（参数个数不对、缓存容量非法、打不开文件）
 *   2  播放列表非法（首行非 #EXTM3U 或没有任何分片）
 *
 * 说明：
 *   本工具不真正下载分片，只做“调度”层面的确定性模拟，
 *   用来回答“给定分片数与缓存容量，播放过程中会不会卡（MISS）、要换出多少次”。
 */
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#define SEG_URI_MAX 4096
#define LINE_MAX    (SEG_URI_MAX + 64)

typedef struct {
    char   uri[SEG_URI_MAX];
    double dur;
} Segment;

/* 线性查表：缓存内是否已有该分片下标 */
static int cache_contains(const int *c, int n, int idx)
{
    for (int k = 0; k < n; k++)
        if (c[k] == idx) return 1;
    return 0;
}

int main(int argc, char **argv)
{
    if (argc != 2 && argc != 3) {
        fprintf(stderr, "usage: seg_cache <media.m3u8> [cache_capacity]\n");
        return 1;
    }

    const char *path = argv[1];

    long capacity = 2;                              /* 默认缓存容量 */
    if (argc == 3) {
        char *end = NULL;
        long v = strtol(argv[2], &end, 10);
        if (end == argv[2] || *end != '\0' || v < 1) {
            fprintf(stderr, "invalid cache_capacity: %s (expect integer >= 1)\n", argv[2]);
            return 1;
        }
        capacity = v;
    }

    FILE *fp = fopen(path, "rb");
    if (!fp) {
        fprintf(stderr, "open failed: %s\n", path);
        return 1;
    }

    Segment *segs  = NULL;
    long     nseg  = 0;
    long     seg_cap = 0;
    long     target_duration = 0;
    int      have_pending = 0;
    double   pending_dur  = 0.0;
    int      first_nonempty = 1;
    int      illegal = 0;

    char line[LINE_MAX];
    while (fgets(line, sizeof line, fp)) {
        /* 去掉行尾 \r\n（Windows/Unix 换行都兼容） */
        size_t len = strlen(line);
        while (len > 0 && (line[len - 1] == '\n' || line[len - 1] == '\r'))
            line[--len] = '\0';

        /* 首个非空行必须是 #EXTM3U，否则视为非法播放列表 */
        if (first_nonempty) {
            const char *p = line;
            while (*p == ' ' || *p == '\t') p++;
            if (*p == '\0') continue;               /* 允许开头有空行/空行 */
            first_nonempty = 0;
            if (strncmp(p, "#EXTM3U", 7) != 0) { illegal = 1; break; }
            continue;
        }

        if (line[0] == '\0') continue;              /* 空行 */

        if (line[0] == '#') {
            if (strncmp(line, "#EXT-X-TARGETDURATION:", 22) == 0) {
                target_duration = strtol(line + 22, NULL, 10);
            } else if (strncmp(line, "#EXTINF:", 8) == 0) {
                pending_dur  = strtod(line + 8, NULL);
                have_pending = 1;
            }
            /* 其它标签（#EXT-X-ENDLIST / #EXT-X-VERSION / #EXT-X-MEDIA-SEQUENCE ...）一律忽略 */
            continue;
        }

        /* 非 # 行：分片 URI，紧跟在它前面的 #EXTINF 给出时长 */
        if (nseg == seg_cap) {
            long ncap = seg_cap ? seg_cap * 2 : 16;
            Segment *ns = (Segment *)realloc(segs, (size_t)ncap * sizeof(Segment));
            if (!ns) {
                fprintf(stderr, "out of memory\n");
                free(segs);
                fclose(fp);
                return 1;
            }
            segs = ns;
            seg_cap = ncap;
        }
        snprintf(segs[nseg].uri, sizeof segs[nseg].uri, "%s", line);
        segs[nseg].dur = have_pending ? pending_dur : 0.0;
        nseg++;
        have_pending = 0;
    }
    fclose(fp);

    if (illegal || nseg == 0) {
        fprintf(stderr,
                "ERROR: not a valid HLS media playlist "
                "(missing #EXTM3U or no segments): %s\n", path);
        free(segs);
        return 2;
    }

    double total = 0.0;
    for (long i = 0; i < nseg; i++) total += segs[i].dur;

    /* 缓存足够大时不会超过分片总数，按 min(capacity, nseg) 分配即可 */
    long alloc = (capacity < nseg) ? capacity : nseg;
    if (alloc < 1) alloc = 1;
    int *cache = (int *)malloc(sizeof(int) * (size_t)(alloc + 2));
    if (!cache) {
        fprintf(stderr, "out of memory\n");
        free(segs);
        return 1;
    }

    int csize = 0;
    for (long i = 0; i < capacity && i < nseg; i++)   /* 起播前预取前 capacity 个 */
        cache[csize++] = (int)i;

    long hits = 0, misses = 0, evictions = 0;

    printf("Playlist: %s\n", path);
    printf("Segments: %ld\n", nseg);
    printf("TargetDuration: %ld\n", target_duration);
    printf("TotalDuration: %.3f\n", total);
    printf("Capacity: %ld\n", capacity);
    printf("---\n");

    for (long i = 0; i < nseg; i++) {
        int resident = cache_contains(cache, csize, (int)i);
        if (resident) {
            hits++;
        } else {
            misses++;                               /* 未命中：立即获取该分片 */
            cache[csize++] = (int)i;
        }
        printf("Seg#%ld %s dur=%.3f %s\n",
               i, segs[i].uri, segs[i].dur, resident ? "HIT" : "MISS");

        long pf = i + capacity;                     /* 回填：预取第 i+capacity 个 */
        if (pf < nseg)
            cache[csize++] = (int)pf;

        while (csize > capacity) {                  /* 淘汰最早分片，维持容量上限 */
            for (int k = 0; k < csize - 1; k++)
                cache[k] = cache[k + 1];
            csize--;
            evictions++;
        }
    }

    printf("Evictions: %ld\n", evictions);
    printf("Hits: %ld\n", hits);
    printf("Misses: %ld\n", misses);
    printf("HitRatio: %.3f\n", (double)hits / (double)nseg);
    printf("OK\n");

    free(cache);
    free(segs);
    return 0;
}
