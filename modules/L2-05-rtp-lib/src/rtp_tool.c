/*
 * rtp_tool.c —— RFC 3550 RTP 固定头打包 / 解析工具
 *
 * 素材依据：article/025（视音频数据处理：UDP-RTP 协议解析）、
 *           article/044（[Video and Audio Data Processing] UDP-RTP 协议解析）
 *
 * 功能：
 *   build  按 RFC 3550 组装一个 RTP 包：12 字节固定头 + 负载，写入 .bin 文件。
 *   parse  读取一个 .bin 文件，解析 RTP 固定头各字段，并给出负载的十六进制与
 *          ASCII 预览。
 *
 * RTP 固定头（12 字节）字段布局：
 *   byte0     V(2) P(1) X(1) CC(4)   -> 版本 / 填充 / 扩展 / CSRC 计数
 *   byte1     M(1) PT(7)             -> 标记位 / 负载类型
 *   bytes2-3  sequence number        -> 大端
 *   bytes4-7  timestamp              -> 大端
 *   bytes8-11 SSRC                   -> 大端
 *
 * 用法：
 *   rtp_tool build <pt> <seq> <timestamp> <ssrc> <payload|0xHEX> <out.bin>
 *   rtp_tool build <pt> <seq> <timestamp> <ssrc> -hex <b0> <b1> ... <out.bin>
 *   rtp_tool parse <in.bin>
 *
 *   数值参数支持十进制或 0x 十六进制前缀（如 0x12345678）。
 *   负载参数：以 0x 开头按连续十六进制解析，否则按 ASCII 字符串写入原样字节。
 *
 * 退出码：
 *   0  成功
 *   1  参数 / 文件错误
 *   2  格式错误（版本号 != 2，或长度不足以容纳固定头）
 */
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <stdint.h>

static void put_u16(unsigned char *p, uint16_t v)
{
    p[0] = (unsigned char)((v >> 8) & 0xff);
    p[1] = (unsigned char)(v & 0xff);
}

static void put_u32(unsigned char *p, uint32_t v)
{
    p[0] = (unsigned char)((v >> 24) & 0xff);
    p[1] = (unsigned char)((v >> 16) & 0xff);
    p[2] = (unsigned char)((v >> 8) & 0xff);
    p[3] = (unsigned char)(v & 0xff);
}

static uint16_t get_u16(const unsigned char *p)
{
    return (uint16_t)(((uint16_t)p[0] << 8) | (uint16_t)p[1]);
}

static uint32_t get_u32(const unsigned char *p)
{
    return ((uint32_t)p[0] << 24) | ((uint32_t)p[1] << 16) |
           ((uint32_t)p[2] << 8) | (uint32_t)p[3];
}

static int hexval(int c)
{
    if (c >= '0' && c <= '9') return c - '0';
    if (c >= 'a' && c <= 'f') return c - 'a' + 10;
    if (c >= 'A' && c <= 'F') return c - 'A' + 10;
    return -1;
}

/* 解析负载参数：0x 前缀按连续十六进制，否则按 ASCII 字符串原样写入 */
static unsigned char *parse_payload(const char *spec, long *out_len)
{
    if (spec[0] == '0' && (spec[1] == 'x' || spec[1] == 'X')) {
        const char *s = spec + 2;
        size_t n = strlen(s);
        if (n == 0 || (n % 2) != 0) return NULL;
        size_t bytes = n / 2;
        unsigned char *buf = (unsigned char *)malloc(bytes);
        if (!buf) return NULL;
        for (size_t i = 0; i < bytes; i++) {
            int hi = hexval((unsigned char)s[i * 2]);
            int lo = hexval((unsigned char)s[i * 2 + 1]);
            if (hi < 0 || lo < 0) { free(buf); return NULL; }
            buf[i] = (unsigned char)((hi << 4) | lo);
        }
        *out_len = (long)bytes;
        return buf;
    }

    size_t n = strlen(spec);
    unsigned char *buf = (unsigned char *)malloc(n ? n : 1);
    if (!buf) return NULL;
    memcpy(buf, spec, n);
    *out_len = (long)n;
    return buf;
}

static int cmd_build(int argc, char **argv)
{
    if (argc < 8) {
        fprintf(stderr,
                "usage: rtp_tool build <pt> <seq> <timestamp> <ssrc> "
                "<payload|0xHEX> <out.bin>\n"
                "       rtp_tool build <pt> <seq> <timestamp> <ssrc> "
                "-hex <b0> <b1> ... <out.bin>\n");
        return 1;
    }

    unsigned long pt   = strtoul(argv[2], NULL, 0);
    unsigned long seq  = strtoul(argv[3], NULL, 0);
    unsigned long ts   = strtoul(argv[4], NULL, 0);
    unsigned long ssrc = strtoul(argv[5], NULL, 0);
    if (pt > 127 || seq > 0xffffUL || ts > 0xffffffffUL || ssrc > 0xffffffffUL) {
        fprintf(stderr, "ERROR: value out of range\n");
        return 1;
    }

    unsigned char *payload = NULL;
    long plen = 0;

    if (strcmp(argv[6], "-hex") == 0) {
        long ntokens = (long)argc - 7 - 1; /* 除最后的 out.bin 以外的字节 token 数 */
        if (ntokens < 0) {
            fprintf(stderr, "ERROR: -hex needs byte tokens before <out.bin>\n");
            return 1;
        }
        payload = (unsigned char *)malloc(ntokens ? (size_t)ntokens : 1);
        if (!payload) { fprintf(stderr, "out of memory\n"); return 1; }
        for (long i = 0; i < ntokens; i++) {
            char *end = NULL;
            long v = strtol(argv[7 + i], &end, 16);
            if (!end || *end != '\0' || v < 0 || v > 0xff) {
                fprintf(stderr, "ERROR: bad hex byte '%s'\n", argv[7 + i]);
                free(payload);
                return 1;
            }
            payload[i] = (unsigned char)v;
        }
        plen = ntokens;
    } else {
        if (argc != 8) {
            fprintf(stderr,
                    "usage: rtp_tool build <pt> <seq> <timestamp> <ssrc> "
                    "<payload|0xHEX> <out.bin>\n");
            return 1;
        }
        payload = parse_payload(argv[6], &plen);
        if (!payload) {
            fprintf(stderr, "ERROR: bad payload spec '%s'\n", argv[6]);
            return 1;
        }
    }

    const char *outpath = argv[argc - 1];

    unsigned char header[12];
    header[0] = 0x80;                        /* V=2 P=0 X=0 CC=0 */
    header[1] = (unsigned char)(pt & 0x7f);  /* M=0 PT */
    put_u16(header + 2, (uint16_t)seq);
    put_u32(header + 4, (uint32_t)ts);
    put_u32(header + 8, (uint32_t)ssrc);

    FILE *fp = fopen(outpath, "wb");
    if (!fp) {
        fprintf(stderr, "open for write failed: %s\n", outpath);
        free(payload);
        return 1;
    }
    if (fwrite(header, 1, 12, fp) != 12 ||
        (plen > 0 && fwrite(payload, 1, (size_t)plen, fp) != (size_t)plen)) {
        fprintf(stderr, "write failed: %s\n", outpath);
        fclose(fp);
        free(payload);
        return 1;
    }
    fclose(fp);

    printf("BUILD: version=2 padding=0 extension=0 cc=0 marker=0 "
           "payload_type=%lu seq=%lu timestamp=%lu ssrc=%lu "
           "header_len=12 payload_len=%ld bytes_written=%ld\n",
           pt, seq, ts, ssrc, plen, plen + 12);
    free(payload);
    return 0;
}

static int cmd_parse(int argc, char **argv)
{
    if (argc != 3) {
        fprintf(stderr, "usage: rtp_tool parse <in.bin>\n");
        return 1;
    }

    FILE *fp = fopen(argv[2], "rb");
    if (!fp) {
        fprintf(stderr, "open failed: %s\n", argv[2]);
        return 1;
    }
    if (fseek(fp, 0, SEEK_END) != 0) { fclose(fp); return 1; }
    long size = ftell(fp);
    if (fseek(fp, 0, SEEK_SET) != 0) { fclose(fp); return 1; }
    if (size < 0) { fclose(fp); return 1; }

    unsigned char *buf = NULL;
    if (size > 0) {
        buf = (unsigned char *)malloc((size_t)size);
        if (!buf) { fprintf(stderr, "out of memory\n"); fclose(fp); return 1; }
        if (fread(buf, 1, (size_t)size, fp) != (size_t)size) {
            fprintf(stderr, "read failed: %s\n", argv[2]);
            free(buf);
            fclose(fp);
            return 1;
        }
    }
    fclose(fp);

    if (size < 12) {
        fprintf(stderr, "ERROR: malformed RTP packet, %ld bytes < 12 header bytes\n", size);
        free(buf);
        return 2;
    }

    int version   = (buf[0] >> 6) & 0x03;
    if (version != 2) {
        fprintf(stderr, "ERROR: malformed RTP packet, version=%d (expected 2)\n", version);
        free(buf);
        return 2;
    }

    int padding   = (buf[0] >> 5) & 0x01;
    int extension = (buf[0] >> 4) & 0x01;
    int cc        = buf[0] & 0x0f;
    int marker    = (buf[1] >> 7) & 0x01;
    unsigned int payload_type = (unsigned int)(buf[1] & 0x7f);
    unsigned int seq    = get_u16(buf + 2);
    uint32_t timestamp  = get_u32(buf + 4);
    uint32_t ssrc       = get_u32(buf + 8);

    long header_len = 12 + (long)cc * 4;
    long payload_len = size - header_len;
    if (payload_len < 0) payload_len = 0;

    printf("RTP: version=%d padding=%d extension=%d cc=%d marker=%d "
           "payload_type=%u seq=%u timestamp=%u ssrc=%u "
           "header_len=%ld payload_len=%ld\n",
           version, padding, extension, cc, marker,
           payload_type, seq, timestamp, ssrc, header_len, payload_len);

    printf("payload_hex: ");
    for (long i = 0; i < payload_len; i++) {
        printf("%02x%s", buf[header_len + i], (i + 1 < payload_len) ? " " : "");
    }
    printf("\n");

    printf("payload_ascii: ");
    for (long i = 0; i < payload_len; i++) {
        unsigned char c = buf[header_len + i];
        putchar((c >= 32 && c <= 126) ? c : '.');
    }
    printf("\n");

    free(buf);
    return 0;
}

int main(int argc, char **argv)
{
    if (argc < 2) {
        fprintf(stderr,
                "usage: rtp_tool <build|parse> ...\n"
                "  rtp_tool build <pt> <seq> <timestamp> <ssrc> "
                "<payload|0xHEX> <out.bin>\n"
                "  rtp_tool parse <in.bin>\n");
        return 1;
    }

    if (strcmp(argv[1], "build") == 0) return cmd_build(argc, argv);
    if (strcmp(argv[1], "parse") == 0) return cmd_parse(argc, argv);

    fprintf(stderr, "unknown subcommand: %s\n", argv[1]);
    return 1;
}
