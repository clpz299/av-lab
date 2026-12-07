/*
 * flv_parser.c —— FLV 封装格式解析器
 *
 * 素材依据：article/024（视音频数据处理：FLV 封装格式解析）
 *
 * 功能：
 *   读取一个 FLV 文件（FLV Header + 若干 Tag），解析 9 字节文件头
 *   （signature / version / flags / dataOffset），再逐个遍历 Tag：
 *   每个 Tag 前置 4 字节 PreviousTagSize，随后是 11 字节 Tag 头
 *   （TagType / DataSize / Timestamp / TimestampExtended / StreamID），
 *   之后是 DataSize 字节数据和结尾 4 字节 PreviousTagSize(=11+DataSize)。
 *   汇总音频/视频/脚本 Tag 计数、Tag 总数、时间戳范围，
 *   并从首个视频/音频 Tag 的数据首字节取出编解码信息。
 *
 * 用法：
 *   flv_parser <file.flv>
 *
 * 退出码：
 *   0  成功解析
 *   1  参数/文件错误
 *   2  文件头的 signature 不是 "FLV"
 *
 * 说明：
 *   FLV Tag 头字段均为大端（Big-Endian）。Timestamp 低 24 位在
 *   Tag 头第 5~7 字节，高 8 位为紧随其后的 TimestampExtended 字节，
 *   合并得到 32 位毫秒时间戳。视频 Tag 数据首字节的高 4 位是
 *   FrameType、低 4 位是 CodecID（7=AVC/H.264）；音频 Tag 数据首字节
 *   的高 4 位是 SoundFormat（10=AAC）。
 */
#include <stdio.h>
#include <stdlib.h>

/* 读取 3 字节大端整数 */
static unsigned read_u24be(const unsigned char *p)
{
    return ((unsigned)p[0] << 16) | ((unsigned)p[1] << 8) | (unsigned)p[2];
}

/* 读取 4 字节大端整数 */
static unsigned read_u32be(const unsigned char *p)
{
    return ((unsigned)p[0] << 24) | ((unsigned)p[1] << 16) |
           ((unsigned)p[2] << 8)  | (unsigned)p[3];
}

int main(int argc, char **argv)
{
    if (argc != 2) {
        fprintf(stderr, "usage: flv_parser <file.flv>\n");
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
    if (size < 9) {
        fprintf(stderr, "too small to be FLV: %s\n", argv[1]);
        fclose(fp);
        return 1;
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

    /* ---------- FLV Header（9 字节）---------- */
    if (!(buf[0] == 'F' && buf[1] == 'L' && buf[2] == 'V')) {
        fprintf(stderr, "ERROR: not an FLV file (signature mismatch): %s\n", argv[1]);
        free(buf);
        return 2;
    }
    int version    = buf[3];
    int flags      = buf[4];
    int has_audio  = (flags & 0x01) ? 1 : 0;   /* bit0 */
    int has_video  = (flags & 0x04) ? 1 : 0;   /* bit2 */
    unsigned data_offset = read_u32be(buf + 5);

    printf("FLV: signature=FLV version=%d hasAudio=%d hasVideo=%d dataOffset=%u\n",
           version, has_audio, has_video, data_offset);

    /* ---------- 逐个遍历 Tag ---------- */
    long pos = (long)data_offset;
    unsigned total = 0, n_audio = 0, n_video = 0, n_script = 0;
    unsigned min_ts = 0, max_ts = 0;
    int have_ts = 0;
    int vcodec = -1, acodec = -1;

    while (pos + 4 <= size) {
        /* 每个 Tag 前置的 4 字节 PreviousTagSize */
        pos += 4;
        if (pos + 11 > size) break;

        int tag_type = buf[pos];
        unsigned data_size  = read_u24be(buf + pos + 1);
        unsigned ts_lo      = read_u24be(buf + pos + 4);
        unsigned ts_ext     = buf[pos + 7];
        unsigned full_ts    = (ts_ext << 24) | ts_lo;
        /* stream id = buf[pos+8..10]，恒为 0，忽略 */
        long data_pos = pos + 11;

        if (data_pos + (long)data_size > size) break;  /* 数据被截断 */

        total++;
        if (!have_ts) { min_ts = max_ts = full_ts; have_ts = 1; }
        else {
            if (full_ts < min_ts) min_ts = full_ts;
            if (full_ts > max_ts) max_ts = full_ts;
        }

        if (tag_type == 8) {
            n_audio++;
            if (acodec < 0 && data_size >= 1)
                acodec = (buf[data_pos] >> 4) & 0x0F;   /* SoundFormat */
        } else if (tag_type == 9) {
            n_video++;
            if (vcodec < 0 && data_size >= 1)
                vcodec = buf[data_pos] & 0x0F;          /* CodecID(低4位) */
        } else if (tag_type == 18) {
            n_script++;
        }

        pos = data_pos + (long)data_size;
    }

    if (!have_ts) { min_ts = 0; max_ts = 0; }

    printf("Tags: total=%u audio=%u video=%u script=%u min_ts=%u max_ts=%u\n",
           total, n_audio, n_video, n_script, min_ts, max_ts);
    printf("VideoCodec=%d AudioFormat=%d\n", vcodec, acodec);

    free(buf);
    return 0;
}
