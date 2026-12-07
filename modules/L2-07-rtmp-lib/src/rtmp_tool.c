/*
 * rtmp_tool.c —— RTMP 握手指报文生成/校验 + AMF0 编码/解码工具
 *
 * 素材依据：article/049（RTMP 协议详解）
 *
 * 功能：
 *   c0c1        生成客户端握手前半部分 C0(1 字节 0x03) + C1(1536 字节) 写入文件；
 *   check       校验一个 S0S1S2 服务端握手指（1 + 1536 + 1536 = 3073 字节）；
 *   amf-connect 把 connect 命令编码为 AMF0 序列（"connect" / 1.0 / 对象 {app,tcUrl}）写入文件；
 *   amf-dump    逐条解码 AMF0 顶层值并打印。
 *
 * RTMP 握手（article/049 第 3、5、6 节）：
 *   C0/S0  1 字节版本号，RTMP 正式版本为 3；
 *   C1/S1  1536 字节：time(4) + zero(4) + random(1528)；
 *   C2/S2  1536 字节：对端 C1/S1 的回显。
 *
 * AMF0（Action Message Format 0）用于 RTMP 命令消息：
 *   0x00 number(8 字节 IEEE754 大端)
 *   0x01 boolean(1 字节)
 *   0x02 string(2 字节大端长度 + UTF-8)
 *   0x03 object(以 00 00 09 结尾的属性序列)
 *   0x05 null
 *
 * 用法：
 *   rtmp_tool c0c1 <out.bin>
 *   rtmp_tool check <file>
 *   rtmp_tool amf-connect <app> <tcUrl> <out.bin>
 *   rtmp_tool amf-dump <file>
 *
 * 退出码：
 *   0  成功
 *   1  参数 / 文件错误
 *   2  格式错误（握手长度或版本不符，或 AMF0 编码非法）
 */
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <stdint.h>

/* ---------------- 大端写入 ---------------- */
static void put_u16_be(unsigned char *p, uint16_t v)
{
    p[0] = (unsigned char)((v >> 8) & 0xff);
    p[1] = (unsigned char)(v & 0xff);
}

static void put_u32_be(unsigned char *p, uint32_t v)
{
    p[0] = (unsigned char)((v >> 24) & 0xff);
    p[1] = (unsigned char)((v >> 16) & 0xff);
    p[2] = (unsigned char)((v >> 8) & 0xff);
    p[3] = (unsigned char)(v & 0xff);
}

static void put_u64_be(unsigned char *p, uint64_t v)
{
    for (int i = 0; i < 8; i++)
        p[i] = (unsigned char)((v >> (56 - i * 8)) & 0xff);
}

static uint16_t get_u16_be(const unsigned char *p)
{
    return (uint16_t)(((uint16_t)p[0] << 8) | (uint16_t)p[1]);
}

static double get_double_be(const unsigned char *p)
{
    uint64_t bits = 0;
    for (int i = 0; i < 8; i++)
        bits = (bits << 8) | (uint64_t)p[i];
    double d;
    memcpy(&d, &bits, sizeof(d));
    return d;
}

/* ---------------- 文件读取 ---------------- */
static unsigned char *read_file(const char *path, long *out_size)
{
    FILE *fp = fopen(path, "rb");
    if (!fp) return NULL;
    if (fseek(fp, 0, SEEK_END) != 0) { fclose(fp); return NULL; }
    long size = ftell(fp);
    if (size < 0) { fclose(fp); return NULL; }
    if (fseek(fp, 0, SEEK_SET) != 0) { fclose(fp); return NULL; }

    unsigned char *buf = (unsigned char *)malloc((size_t)size ? (size_t)size : 1);
    if (!buf) { fclose(fp); return NULL; }
    if (size > 0 && fread(buf, 1, (size_t)size, fp) != (size_t)size) {
        free(buf);
        fclose(fp);
        return NULL;
    }
    fclose(fp);
    *out_size = size;
    return buf;
}

/* ---------------- c0c1：生成 C0 + C1 ---------------- */
static int cmd_c0c1(int argc, char **argv)
{
    if (argc != 3) {
        fprintf(stderr, "usage: rtmp_tool c0c1 <out.bin>\n");
        return 1;
    }

    unsigned char buf[1 + 1536];
    buf[0] = 0x03;                        /* C0：RTMP 版本号 3 */
    put_u32_be(buf + 1, 0u);              /* C1 time = 0 */
    put_u32_be(buf + 1 + 4, 0u);          /* C1 zero = 0 */

    /* C1 random(1528)：确定性伪随机，保证同一平台可复现 */
    uint32_t s = 0x12345678u;
    for (int i = 8; i < 1536; i++) {
        s = s * 1103515245u + 12345u;
        buf[1 + i] = (unsigned char)((s >> 16) & 0xff);
    }

    FILE *fp = fopen(argv[2], "wb");
    if (!fp) {
        fprintf(stderr, "open for write failed: %s\n", argv[2]);
        return 1;
    }
    if (fwrite(buf, 1, sizeof(buf), fp) != sizeof(buf)) {
        fprintf(stderr, "write failed: %s\n", argv[2]);
        fclose(fp);
        return 1;
    }
    fclose(fp);

    printf("RTMP: c0=03 c1_len=1536 total=1537\n");
    return 0;
}

/* ---------------- check：校验 S0S1S2 ---------------- */
static int cmd_check(int argc, char **argv)
{
    if (argc != 3) {
        fprintf(stderr, "usage: rtmp_tool check <file>\n");
        return 1;
    }

    long size = 0;
    unsigned char *buf = read_file(argv[2], &size);
    if (!buf) {
        fprintf(stderr, "open failed: %s\n", argv[2]);
        return 1;
    }

    if (size != 1 + 1536 + 1536) {
        fprintf(stderr, "ERROR: malformed handshake, %ld bytes (expected 3073)\n", size);
        free(buf);
        return 2;
    }
    if (buf[0] != 0x03) {
        fprintf(stderr, "ERROR: bad S0 version=0x%02x (expected 0x03)\n", buf[0]);
        free(buf);
        return 2;
    }

    printf("RTMP: s0=03 s1_len=1536 s2_len=1536 ok=1\n");
    free(buf);
    return 0;
}

/* ---------------- AMF0 编码 ---------------- */
/* 返回写入的字节数；容量不足返回 -1 */
static long enc_string(unsigned char *p, long cap, const char *s)
{
    size_t n = strlen(s);
    if (n > 0xffffu || cap < (long)(3 + n)) return -1;
    p[0] = 0x02;
    put_u16_be(p + 1, (uint16_t)n);
    memcpy(p + 3, s, n);
    return (long)(3 + n);
}

static long enc_number(unsigned char *p, double d)
{
    uint64_t bits;
    memcpy(&bits, &d, sizeof(bits));
    p[0] = 0x00;
    put_u64_be(p + 1, bits);
    return 9;
}

static int cmd_amf_connect(int argc, char **argv)
{
    if (argc != 5) {
        fprintf(stderr, "usage: rtmp_tool amf-connect <app> <tcUrl> <out.bin>\n");
        return 1;
    }
    const char *app   = argv[2];
    const char *tcurl = argv[3];

    /* 先做长度估算：connect + number + object(app,tcUrl) */
    size_t cap = 3 + strlen("connect") + 9 + 1 +
                 (2 + 3) + (3 + strlen(app)) +
                 (2 + 5) + (3 + strlen(tcurl)) + 3;
    unsigned char *buf = (unsigned char *)malloc(cap);
    if (!buf) { fprintf(stderr, "out of memory\n"); return 1; }

    long n = 0;
    long r;

    r = enc_string(buf + n, (long)cap - n, "connect");
    if (r < 0) { free(buf); fprintf(stderr, "encode failed\n"); return 1; }
    n += r;

    n += enc_number(buf + n, 1.0);

    buf[n++] = 0x03;                                     /* object 起始 */

    put_u16_be(buf + n, 3); n += 2;                      /* key: app */
    memcpy(buf + n, "app", 3); n += 3;
    r = enc_string(buf + n, (long)cap - n, app);
    if (r < 0) { free(buf); fprintf(stderr, "encode failed\n"); return 1; }
    n += r;

    put_u16_be(buf + n, 5); n += 2;                      /* key: tcUrl */
    memcpy(buf + n, "tcUrl", 5); n += 5;
    r = enc_string(buf + n, (long)cap - n, tcurl);
    if (r < 0) { free(buf); fprintf(stderr, "encode failed\n"); return 1; }
    n += r;

    buf[n++] = 0x00;                                     /* object end */
    buf[n++] = 0x00;
    buf[n++] = 0x09;

    FILE *fp = fopen(argv[4], "wb");
    if (!fp) {
        fprintf(stderr, "open for write failed: %s\n", argv[4]);
        free(buf);
        return 1;
    }
    if (fwrite(buf, 1, (size_t)n, fp) != (size_t)n) {
        fprintf(stderr, "write failed: %s\n", argv[4]);
        fclose(fp);
        free(buf);
        return 1;
    }
    fclose(fp);

    printf("AMF: len=%ld hex=0x%lx\n", n, (unsigned long)n);
    free(buf);
    return 0;
}

/* ---------------- AMF0 解码 ---------------- */
static const char *amf_type_name(unsigned char t)
{
    switch (t) {
        case 0x00: return "number";
        case 0x01: return "bool";
        case 0x02: return "string";
        case 0x03: return "object";
        case 0x05: return "null";
        default:   return "unknown";
    }
}

/* 打印一个 AMF0 值到 stdout；成功返回 0，非法返回 -1 */
static int dump_value(const unsigned char *b, long n, long *pos)
{
    if (*pos >= n) return -1;
    unsigned char t = b[(*pos)++];
    switch (t) {
        case 0x00: {                                  /* number */
            if (*pos + 8 > n) return -1;
            double d = get_double_be(b + *pos);
            *pos += 8;
            printf("%g", d);
            return 0;
        }
        case 0x01: {                                  /* boolean */
            if (*pos + 1 > n) return -1;
            printf("%s", b[(*pos)++] ? "true" : "false");
            return 0;
        }
        case 0x02: {                                  /* string */
            if (*pos + 2 > n) return -1;
            unsigned len = get_u16_be(b + *pos);
            *pos += 2;
            if (*pos + (long)len > n) return -1;
            printf("%.*s", (int)len, (const char *)(b + *pos));
            *pos += len;
            return 0;
        }
        case 0x03: {                                  /* object */
            int first = 1;
            for (;;) {
                if (*pos + 2 > n) return -1;
                unsigned klen = get_u16_be(b + *pos);
                *pos += 2;
                if (klen == 0) {                      /* 对象结束标记 */
                    if (*pos >= n) return -1;
                    unsigned char marker = b[(*pos)++];
                    if (marker != 0x09) return -1;
                    break;
                }
                if (*pos + (long)klen > n) return -1;
                if (!first) printf(" ");
                first = 0;
                printf("%.*s=", (int)klen, (const char *)(b + *pos));
                *pos += klen;
                if (dump_value(b, n, pos) != 0) return -1;
            }
            return 0;
        }
        case 0x05:                                    /* null */
            printf("null");
            return 0;
        default:
            return -1;
    }
}

static int cmd_amf_dump(int argc, char **argv)
{
    if (argc != 3) {
        fprintf(stderr, "usage: rtmp_tool amf-dump <file>\n");
        return 1;
    }

    long size = 0;
    unsigned char *buf = read_file(argv[2], &size);
    if (!buf) {
        fprintf(stderr, "open failed: %s\n", argv[2]);
        return 1;
    }

    long pos = 0;
    int idx = 0;
    while (pos < size) {
        unsigned char t = buf[pos];
        printf("AMF: %d type=%s value=", idx, amf_type_name(t));
        if (dump_value(buf, size, &pos) != 0) {
            printf("\n");
            fprintf(stderr, "ERROR: malformed AMF0 value at index %d\n", idx);
            free(buf);
            return 2;
        }
        printf("\n");
        idx++;
    }

    free(buf);
    return 0;
}

int main(int argc, char **argv)
{
    if (argc < 2) {
        fprintf(stderr,
                "usage: rtmp_tool <c0c1|check|amf-connect|amf-dump> ...\n"
                "  rtmp_tool c0c1 <out.bin>\n"
                "  rtmp_tool check <file>\n"
                "  rtmp_tool amf-connect <app> <tcUrl> <out.bin>\n"
                "  rtmp_tool amf-dump <file>\n");
        return 1;
    }

    if (strcmp(argv[1], "c0c1") == 0)        return cmd_c0c1(argc, argv);
    if (strcmp(argv[1], "check") == 0)       return cmd_check(argc, argv);
    if (strcmp(argv[1], "amf-connect") == 0) return cmd_amf_connect(argc, argv);
    if (strcmp(argv[1], "amf-dump") == 0)    return cmd_amf_dump(argc, argv);

    fprintf(stderr, "unknown subcommand: %s\n", argv[1]);
    return 1;
}
