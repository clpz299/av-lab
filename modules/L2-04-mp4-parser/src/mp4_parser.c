/*
 * mp4_parser.c —— ISO-BMFF (MP4) box 结构递归解析器
 *
 * 素材依据：article/026（如何生成 mp4 文件，MP4 的 box/原子结构）
 *
 * 功能：
 *   递归遍历 MP4 的 box（原子）树，逐行打印「缩进 + 类型 + 大小」；
 *   并汇总关键元数据：ftyp 品牌、mvhd 时间刻度/时长、每条 trak 的 handler
 *   与编解码格式（stsd 首个 sample entry 类型）。
 *
 * 用法：
 *   mp4_parser <input.mp4>
 *
 * 退出码：
 *   0  成功解析出 box 树
 *   1  参数/文件错误（缺参数、打不开文件）
 *   2  不是合法的 box 流（首 box 非法、box 越界或 size 字段异常）
 */
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <stdint.h>

#define MAX_TRACKS 64

typedef struct {
    char handler[5];   /* hdlr.handler_type：vide / soun / ... */
    int  has_handler;
    char codec[5];     /* stsd 首个 sample entry 类型：avc1 / mp4a / ... */
    int  has_codec;
} TrackInfo;

typedef struct {
    char     brand[5];      /* ftyp.major_brand */
    int      has_brand;

    int      has_mvhd;
    uint64_t timescale;
    uint64_t duration;

    int       trak_count;
    TrackInfo tracks[MAX_TRACKS];
    int       cur_trak;     /* 当前所在 trak 的下标，-1 表示不在 track 内 */
} Mp4Ctx;

static uint32_t rd_u32(const unsigned char *p)
{
    return ((uint32_t)p[0] << 24) | ((uint32_t)p[1] << 16) |
           ((uint32_t)p[2] << 8)  | (uint32_t)p[3];
}

static uint64_t rd_u64(const unsigned char *p)
{
    return ((uint64_t)rd_u32(p) << 32) | rd_u32(p + 4);
}

/* 需要向下递归的容器 box */
static int is_container(const char *t)
{
    static const char *c[] = {
        "moov", "trak", "mdia", "minf", "stbl",
        "edts", "dinf", "udta", "mvex", NULL
    };
    for (int i = 0; c[i]; i++) {
        if (memcmp(t, c[i], 4) == 0) return 1;
    }
    return 0;
}

static void parse_mvhd(const unsigned char *p, size_t avail, Mp4Ctx *ctx)
{
    if (avail < 4) return;
    int version = p[0];
    const unsigned char *q = p + 4;     /* 跳过 version(1) + flags(3) */
    size_t rem = avail - 4;

    if (version == 1) {
        /* creation(8) + modification(8) + timescale(4) + duration(8) */
        if (rem < 28) return;
        ctx->timescale = rd_u32(q + 16);
        ctx->duration  = rd_u64(q + 20);
    } else {
        /* creation(4) + modification(4) + timescale(4) + duration(4) */
        if (rem < 16) return;
        ctx->timescale = rd_u32(q + 8);
        ctx->duration  = rd_u32(q + 12);
    }
    ctx->has_mvhd = 1;
}

static int parse_boxes(const unsigned char *buf, size_t bstart, size_t bend,
                       int depth, Mp4Ctx *ctx)
{
    size_t pos = bstart;

    while (pos < bend) {
        if (bend - pos < 8) break;      /* 尾部不足一个 box 头，视为填充 */

        uint32_t size32 = rd_u32(buf + pos);
        char type[5];
        memcpy(type, buf + pos + 4, 4);
        type[4] = '\0';

        size_t   hdr   = 8;
        uint64_t bsize;
        if (size32 == 1) {              /* 64 位 largesize */
            if (bend - pos < 16) return -1;
            bsize = rd_u64(buf + pos + 8);
            hdr   = 16;
        } else if (size32 == 0) {       /* 延伸到文件/父 box 末尾 */
            bsize = (uint64_t)(bend - pos);
        } else {
            bsize = size32;
        }

        if (bsize < hdr || (uint64_t)(bend - pos) < bsize) return -1;

        for (int i = 0; i < depth; i++) fputs("  ", stdout);
        printf("%s %llu\n", type, (unsigned long long)bsize);

        size_t child_start = pos + hdr;
        size_t child_end   = pos + (size_t)bsize;

        /* 提取本 box 自身携带的信息 */
        if (memcmp(type, "ftyp", 4) == 0) {
            if (child_end - child_start >= 4) {
                memcpy(ctx->brand, buf + child_start, 4);
                ctx->brand[4] = '\0';
                ctx->has_brand = 1;
            }
        } else if (memcmp(type, "mvhd", 4) == 0) {
            parse_mvhd(buf + child_start, child_end - child_start, ctx);
        } else if (memcmp(type, "hdlr", 4) == 0) {
            /* FullBox(4) + pre_defined(4) + handler_type(4) */
            if (ctx->cur_trak >= 0 && ctx->cur_trak < MAX_TRACKS &&
                child_end - child_start >= 12) {
                TrackInfo *t = &ctx->tracks[ctx->cur_trak];
                memcpy(t->handler, buf + child_start + 8, 4);
                t->handler[4] = '\0';
                t->has_handler = 1;
            }
        } else if (memcmp(type, "stsd", 4) == 0) {
            /* FullBox(4) + entry_count(4) + 首个 sample entry: size(4)+type(4) */
            if (ctx->cur_trak >= 0 && ctx->cur_trak < MAX_TRACKS &&
                child_end - child_start >= 16) {
                TrackInfo *t = &ctx->tracks[ctx->cur_trak];
                memcpy(t->codec, buf + child_start + 12, 4);
                t->codec[4] = '\0';
                t->has_codec = 1;
            }
        }

        /* 递归子 box */
        if (memcmp(type, "trak", 4) == 0) {
            int prev = ctx->cur_trak;
            int idx  = ctx->trak_count;
            if (idx < MAX_TRACKS) {
                ctx->trak_count++;
                ctx->cur_trak = idx;
                if (parse_boxes(buf, child_start, child_end, depth + 1, ctx) != 0)
                    return -1;
                ctx->cur_trak = prev;
            } else {
                if (parse_boxes(buf, child_start, child_end, depth + 1, ctx) != 0)
                    return -1;
            }
        } else if (is_container(type)) {
            if (parse_boxes(buf, child_start, child_end, depth + 1, ctx) != 0)
                return -1;
        } else if (memcmp(type, "meta", 4) == 0) {
            /* meta 是 full-box：跳过 version/flags(4) 再进子 box */
            if (child_end - child_start >= 4) {
                if (parse_boxes(buf, child_start + 4, child_end, depth + 1, ctx) != 0)
                    return -1;
            }
        }

        pos = child_end;
    }
    return 0;
}

int main(int argc, char **argv)
{
    if (argc != 2) {
        fprintf(stderr, "usage: mp4_parser <input.mp4>\n");
        return 1;
    }

    FILE *fp = fopen(argv[1], "rb");
    if (!fp) {
        fprintf(stderr, "open failed: %s\n", argv[1]);
        return 1;
    }
    if (fseek(fp, 0, SEEK_END) != 0) { fclose(fp); return 1; }
    long size = ftell(fp);
    if (fseek(fp, 0, SEEK_SET) != 0) { fclose(fp); return 1; }
    if (size < 8) {
        fprintf(stderr, "not a valid box stream: %s\n", argv[1]);
        fclose(fp);
        return 2;
    }

    unsigned char *buf = (unsigned char *)malloc((size_t)size);
    if (!buf) {
        fprintf(stderr, "out of memory\n");
        fclose(fp);
        return 1;
    }
    if (fread(buf, 1, (size_t)size, fp) != (size_t)size) {
        fprintf(stderr, "read failed: %s\n", argv[1]);
        free(buf);
        fclose(fp);
        return 1;
    }
    fclose(fp);

    Mp4Ctx ctx;
    memset(&ctx, 0, sizeof(ctx));
    ctx.cur_trak = -1;

    if (parse_boxes(buf, 0, (size_t)size, 0, &ctx) != 0) {
        fprintf(stderr, "not a valid box stream: %s\n", argv[1]);
        free(buf);
        return 2;
    }

    printf("\n");
    printf("MP4: ftyp=%s tracks=%d\n",
           ctx.has_brand ? ctx.brand : "?", ctx.trak_count);

    if (ctx.has_mvhd) {
        printf("MVID (mvhd): timescale=%llu duration=%llu\n",
               (unsigned long long)ctx.timescale,
               (unsigned long long)ctx.duration);
    }

    for (int i = 0; i < ctx.trak_count && i < MAX_TRACKS; i++) {
        TrackInfo *t = &ctx.tracks[i];
        printf("Track%d: handler=%s codec=%s\n", i + 1,
               t->has_handler ? t->handler : "?",
               t->has_codec   ? t->codec   : "?");
    }

    free(buf);
    return 0;
}
