/*
 * stun_tool.c —— RFC 5389 STUN 消息构造 / 解析 / 指纹计算工具
 *
 * 素材依据：protocol/UDP-rfc3489.txt.pdf（STUN 原始 RFC 3489）、
 *           article/050（STUN 原理理解）、article/007（webrtc 建立连接之 ICE 框架）
 *
 * 功能（离线确定性，不做真实网络收发）：
 *   build      构造一个 Binding Request（MessageType 0x0001），含属性
 *              USERNAME(0x0006)、XOR-MAPPED-ADDRESS(0x0020)、FINGERPRINT(0x8028)；
 *              把整包以十六进制大写无分隔打印，并给出各字段摘要。
 *   parse      解析给定十六进制 STUN 消息，打印消息头各字段与逐条属性；
 *              对 XOR-MAPPED-ADDRESS 还原真实 IPv4:port。
 *   fingerprint 计算并打印包内 CRC32 与 XOR 0x5354554E 得到的 FINGERPRINT，
 *              并与包内（若存在）FINGERPRINT 属性值比对。
 *
 * STUN 消息头（20 字节）：
 *   bytes0-1   Message Type     （大端 16 bit）
 *   bytes2-3   Message Length   （大端 16 bit，仅统计属性部分，不含 20 字节头）
 *   bytes4-7   Magic Cookie     （固定 0x2112A442）
 *   bytes8-19  Transaction ID   （96 bit）
 *
 * 属性为 TLV 结构：Type(2) + Length(2) + Value，Value 需补齐到 4 字节边界
 * （padding 不计入 Length）。
 *
 * 用法：
 *   stun_tool build <username> <mapped_ip> <mapped_port>
 *   stun_tool parse <hexstring>
 *   stun_tool fingerprint <hexstring>
 *
 * 退出码：
 *   0  成功
 *   1  参数 / 格式错误（十六进制非法、IPv4 / 端口非法等）
 *   2  协议错误（Magic Cookie 不符、长度非法）
 */
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <stdint.h>

#define STUN_HEADER_LEN 20
#define STUN_MAGIC      0x2112A442u
#define FINGERPRINT_XOR 0x5354554Eu

/* ---------------- 字节序辅助 ---------------- */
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

/* ---------------- CRC32（RFC 5389 FINGERPRINT 用） ----------------
 * 反射多项式 0xEDB88320，初值 0xFFFFFFFF，结果按位取反。 */
static uint32_t crc32_buf(const unsigned char *p, size_t n)
{
    uint32_t crc = 0xFFFFFFFFu;
    for (size_t i = 0; i < n; i++) {
        crc ^= p[i];
        for (int b = 0; b < 8; b++) {
            uint32_t mask = (uint32_t)0 - (crc & 1u);
            crc = (crc >> 1) ^ (0xEDB88320u & mask);
        }
    }
    return crc ^ 0xFFFFFFFFu;
}

/* ---------------- 十六进制辅助 ---------------- */
static int hexval(int c)
{
    if (c >= '0' && c <= '9') return c - '0';
    if (c >= 'a' && c <= 'f') return c - 'a' + 10;
    if (c >= 'A' && c <= 'F') return c - 'A' + 10;
    return -1;
}

/* 解析十六进制串为字节数组（允许可选的 0x 前缀）；非法返回 NULL */
static unsigned char *parse_hex(const char *s, size_t *out_len)
{
    if (s[0] == '0' && (s[1] == 'x' || s[1] == 'X')) s += 2;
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
    *out_len = bytes;
    return buf;
}

static void print_hex_upper(const unsigned char *p, size_t n)
{
    static const char digits[] = "0123456789ABCDEF";
    for (size_t i = 0; i < n; i++) {
        putchar(digits[(p[i] >> 4) & 0x0f]);
        putchar(digits[p[i] & 0x0f]);
    }
}

/* ---------------- 名称查表 ---------------- */
static const char *type_name(uint16_t t)
{
    switch (t) {
    case 0x0001: return "BindingRequest";
    case 0x0101: return "BindingSuccessResponse";
    case 0x0111: return "BindingErrorResponse";
    case 0x0002: return "SharedSecretRequest";
    case 0x0102: return "SharedSecretSuccessResponse";
    case 0x0112: return "SharedSecretErrorResponse";
    default:     return "Unknown";
    }
}

static const char *attr_name(uint16_t t)
{
    switch (t) {
    case 0x0001: return "MAPPED-ADDRESS";
    case 0x0006: return "USERNAME";
    case 0x0008: return "MESSAGE-INTEGRITY";
    case 0x0009: return "ERROR-CODE";
    case 0x000A: return "UNKNOWN-ATTRIBUTES";
    case 0x0014: return "REALM";
    case 0x0015: return "NONCE";
    case 0x0020: return "XOR-MAPPED-ADDRESS";
    case 0x8022: return "SOFTWARE";
    case 0x8023: return "ALTERNATE-SERVER";
    case 0x8028: return "FINGERPRINT";
    default:     return "UNKNOWN";
    }
}

/* ---------------- 确定性 Transaction ID ---------------- */
static uint32_t fnv1a_bytes(uint32_t h, const unsigned char *p, size_t n)
{
    for (size_t i = 0; i < n; i++) {
        h ^= p[i];
        h *= 16777619u;
    }
    return h;
}

/* 由用户名 / IP / 端口确定性地派生 12 字节 Transaction ID（离线可复现） */
static void derive_txid(const char *username, const char *ip, uint16_t port,
                        unsigned char out[12])
{
    uint32_t h = 2166136261u;
    h = fnv1a_bytes(h, (const unsigned char *)username, strlen(username));
    h = fnv1a_bytes(h, (const unsigned char *)ip, strlen(ip));
    unsigned char pb[2];
    pb[0] = (unsigned char)(port >> 8);
    pb[1] = (unsigned char)(port & 0xff);
    h = fnv1a_bytes(h, pb, 2);
    for (int k = 0; k < 3; k++) {
        h = fnv1a_bytes(h, pb, 2) ^ (uint32_t)(k * 0x9E3779B9u + 0x85EBCA6Bu);
        put_u32(out + k * 4, h);
    }
}

/* ---------------- IPv4 解析 ---------------- */
static int parse_ipv4(const char *s, unsigned char out[4])
{
    unsigned int a = 0, b = 0, c = 0, d = 0;
    char tail = '\0';
    if (sscanf(s, "%u.%u.%u.%u%c", &a, &b, &c, &d, &tail) != 4) return -1;
    if (a > 255 || b > 255 || c > 255 || d > 255) return -1;
    out[0] = (unsigned char)a;
    out[1] = (unsigned char)b;
    out[2] = (unsigned char)c;
    out[3] = (unsigned char)d;
    return 0;
}

/* ---------------- build ---------------- */
static int cmd_build(int argc, char **argv)
{
    if (argc != 5) {
        fprintf(stderr, "usage: stun_tool build <username> <mapped_ip> <mapped_port>\n");
        return 1;
    }

    const char *username = argv[2];
    const char *ips      = argv[3];

    if (username[0] == '\0') {
        fprintf(stderr, "ERROR: empty username\n");
        return 1;
    }

    unsigned char ip[4];
    if (parse_ipv4(ips, ip) != 0) {
        fprintf(stderr, "ERROR: bad IPv4 address '%s'\n", ips);
        return 1;
    }

    char *endp = NULL;
    unsigned long port_ul = strtoul(argv[4], &endp, 10);
    if (!endp || *endp != '\0' || port_ul > 65535UL) {
        fprintf(stderr, "ERROR: bad port '%s'\n", argv[4]);
        return 1;
    }
    uint16_t port = (uint16_t)port_ul;

    size_t ulen = strlen(username);
    if (ulen > 700) {
        fprintf(stderr, "ERROR: username too long\n");
        return 1;
    }

    /* 属性块长度（含 padding），padding 只补齐到 4 字节边界，不计入 Length */
    size_t uname_pad   = (4 - (ulen % 4)) % 4;
    size_t uname_block = 4 + ulen + uname_pad;
    size_t xor_block   = 4 + 8;
    size_t fp_block    = 4 + 4;
    size_t attrs_total = uname_block + xor_block + fp_block;
    size_t total       = STUN_HEADER_LEN + attrs_total;

    unsigned char *buf = (unsigned char *)malloc(total);
    if (!buf) { fprintf(stderr, "out of memory\n"); return 1; }

    /* 消息头 */
    put_u16(buf + 0, 0x0001);                    /* Binding Request */
    put_u16(buf + 2, (uint16_t)attrs_total);     /* Message Length（仅属性部分） */
    put_u32(buf + 4, STUN_MAGIC);                /* Magic Cookie */
    derive_txid(username, ips, port, buf + 8);   /* Transaction ID */

    size_t off = STUN_HEADER_LEN;

    /* USERNAME(0x0006) */
    put_u16(buf + off, 0x0006);
    put_u16(buf + off + 2, (uint16_t)ulen);
    memcpy(buf + off + 4, username, ulen);
    memset(buf + off + 4 + ulen, 0, uname_pad);
    off += uname_block;

    /* XOR-MAPPED-ADDRESS(0x0020)：port ^ (magic>>16)，IPv4 ^ magic cookie */
    put_u16(buf + off, 0x0020);
    put_u16(buf + off + 2, 8);
    buf[off + 4] = 0x00;                         /* 保留 */
    buf[off + 5] = 0x01;                         /* Family = IPv4 */
    put_u16(buf + off + 6, (uint16_t)(port ^ (uint16_t)(STUN_MAGIC >> 16)));
    uint32_t addr = ((uint32_t)ip[0] << 24) | ((uint32_t)ip[1] << 16) |
                    ((uint32_t)ip[2] << 8) | (uint32_t)ip[3];
    put_u32(buf + off + 8, addr ^ STUN_MAGIC);
    off += xor_block;

    /* FINGERPRINT(0x8028)：占位后按 RFC 对 [0, fp_off) 求 CRC32 再异或 */
    size_t fp_off = off;
    put_u16(buf + off, 0x8028);
    put_u16(buf + off + 2, 4);
    uint32_t crc = crc32_buf(buf, fp_off);
    uint32_t fp  = crc ^ FINGERPRINT_XOR;
    put_u32(buf + fp_off + 4, fp);

    /* 打印整包（十六进制大写无分隔）与字段摘要 */
    printf("Hex: ");
    print_hex_upper(buf, total);
    printf("\n");
    printf("MessageType: 0x%04X (%s)\n", (unsigned)0x0001u, type_name(0x0001));
    printf("MessageLength: %u\n", (unsigned)attrs_total);
    printf("MagicCookie: 0x%08X\n", (unsigned)STUN_MAGIC);
    printf("TransactionID: ");
    print_hex_upper(buf + 8, 12);
    printf("\n");
    printf("Attr: USERNAME len=%u\n", (unsigned)ulen);
    printf("Attr: XOR-MAPPED-ADDRESS len=8\n");
    printf("XORMappedAddress: %u.%u.%u.%u:%u\n",
           (unsigned)ip[0], (unsigned)ip[1], (unsigned)ip[2], (unsigned)ip[3],
           (unsigned)port);
    printf("Attr: FINGERPRINT len=4\n");
    printf("Fingerprint: 0x%08X\n", (unsigned)fp);
    printf("OK\n");

    free(buf);
    return 0;
}

/* ---------------- parse ---------------- */
static int cmd_parse(int argc, char **argv)
{
    if (argc != 3) {
        fprintf(stderr, "usage: stun_tool parse <hexstring>\n");
        return 1;
    }

    size_t len = 0;
    unsigned char *buf = parse_hex(argv[2], &len);
    if (!buf) {
        fprintf(stderr, "ERROR: invalid hex string\n");
        return 1;
    }

    if (len < STUN_HEADER_LEN) {
        fprintf(stderr, "ERROR: too short (%zu bytes < %d header bytes)\n",
                len, STUN_HEADER_LEN);
        free(buf);
        return 2;
    }

    uint16_t mtype = get_u16(buf);
    uint16_t mlen  = get_u16(buf + 2);
    uint32_t magic = get_u32(buf + 4);

    if (magic != STUN_MAGIC) {
        fprintf(stderr, "ERROR: bad magic cookie 0x%08X (expected 0x%08X)\n",
                (unsigned)magic, (unsigned)STUN_MAGIC);
        free(buf);
        return 2;
    }
    if ((mlen % 4) != 0 || (size_t)STUN_HEADER_LEN + (size_t)mlen != len) {
        fprintf(stderr, "ERROR: bad message length %u (packet %zu bytes)\n",
                (unsigned)mlen, len);
        free(buf);
        return 2;
    }

    printf("MessageType: 0x%04X (%s)\n", (unsigned)mtype, type_name(mtype));
    printf("MessageLength: %u\n", (unsigned)mlen);
    printf("MagicCookie: 0x%08X\n", (unsigned)magic);
    printf("TransactionID: ");
    print_hex_upper(buf + 8, 12);
    printf("\n");

    size_t off = STUN_HEADER_LEN;
    size_t end = STUN_HEADER_LEN + (size_t)mlen;
    while (off + 4 <= end) {
        uint16_t at   = get_u16(buf + off);
        uint16_t alen = get_u16(buf + off + 2);
        size_t   vstart = off + 4;
        size_t   vpad   = (4 - (alen % 4)) % 4;

        if (vstart + alen > end) {
            fprintf(stderr, "ERROR: attribute value overruns message\n");
            free(buf);
            return 2;
        }

        printf("Attr: %s len=%u\n", attr_name(at), (unsigned)alen);

        if (at == 0x0020 && alen >= 8) {
            unsigned char fam = buf[vstart + 1];
            uint16_t xport = get_u16(buf + vstart + 2);
            uint32_t xaddr = get_u32(buf + vstart + 4);
            if (fam == 0x01) {
                uint16_t rport = (uint16_t)(xport ^ (uint16_t)(STUN_MAGIC >> 16));
                uint32_t raddr = xaddr ^ STUN_MAGIC;
                printf("XORMappedAddress: %u.%u.%u.%u:%u\n",
                       (unsigned)((raddr >> 24) & 0xff),
                       (unsigned)((raddr >> 16) & 0xff),
                       (unsigned)((raddr >> 8) & 0xff),
                       (unsigned)(raddr & 0xff),
                       (unsigned)rport);
            } else {
                printf("XORMappedAddress: unsupported family 0x%02X\n",
                       (unsigned)fam);
            }
        } else if (at == 0x8028 && alen >= 4) {
            printf("Fingerprint: 0x%08X\n", (unsigned)get_u32(buf + vstart));
        }

        off = vstart + alen + vpad;
    }

    printf("OK\n");
    free(buf);
    return 0;
}

/* ---------------- fingerprint ---------------- */
static int cmd_fingerprint(int argc, char **argv)
{
    if (argc != 3) {
        fprintf(stderr, "usage: stun_tool fingerprint <hexstring>\n");
        return 1;
    }

    size_t len = 0;
    unsigned char *buf = parse_hex(argv[2], &len);
    if (!buf) {
        fprintf(stderr, "ERROR: invalid hex string\n");
        return 1;
    }

    if (len < STUN_HEADER_LEN) {
        fprintf(stderr, "ERROR: too short (%zu bytes)\n", len);
        free(buf);
        return 2;
    }

    uint32_t magic = get_u32(buf + 4);
    if (magic != STUN_MAGIC) {
        fprintf(stderr, "ERROR: bad magic cookie 0x%08X (expected 0x%08X)\n",
                (unsigned)magic, (unsigned)STUN_MAGIC);
        free(buf);
        return 2;
    }

    uint16_t mlen = get_u16(buf + 2);
    if ((mlen % 4) != 0 || (size_t)STUN_HEADER_LEN + (size_t)mlen != len) {
        fprintf(stderr, "ERROR: bad message length %u (packet %zu bytes)\n",
                (unsigned)mlen, len);
        free(buf);
        return 2;
    }

    /* 定位 FINGERPRINT 属性：CRC32 覆盖到该属性起始处（不含） */
    size_t crc_end = len;
    int have_fp = 0;
    uint32_t attr_fp = 0;
    size_t off = STUN_HEADER_LEN;
    size_t end = STUN_HEADER_LEN + (size_t)mlen;
    while (off + 4 <= end) {
        uint16_t at   = get_u16(buf + off);
        uint16_t alen = get_u16(buf + off + 2);
        size_t   vstart = off + 4;
        size_t   vpad   = (4 - (alen % 4)) % 4;
        if (vstart + alen > end) break;
        if (at == 0x8028 && alen >= 4) {
            have_fp = 1;
            attr_fp = get_u32(buf + vstart);
            crc_end = off;
            break;
        }
        off = vstart + alen + vpad;
    }

    uint32_t crc = crc32_buf(buf, crc_end);
    uint32_t fp  = crc ^ FINGERPRINT_XOR;

    printf("CRC32: 0x%08X\n", (unsigned)crc);
    printf("Fingerprint: 0x%08X\n", (unsigned)fp);
    if (have_fp) {
        printf("AttrFingerprint: 0x%08X\n", (unsigned)attr_fp);
        printf("Match: %s\n", (attr_fp == fp) ? "yes" : "no");
    } else {
        printf("AttrFingerprint: none\n");
        printf("Match: n/a\n");
    }
    printf("OK\n");

    free(buf);
    return 0;
}

int main(int argc, char **argv)
{
    if (argc < 2) {
        fprintf(stderr,
                "usage: stun_tool <build|parse|fingerprint> ...\n"
                "  stun_tool build <username> <mapped_ip> <mapped_port>\n"
                "  stun_tool parse <hexstring>\n"
                "  stun_tool fingerprint <hexstring>\n");
        return 1;
    }

    if (strcmp(argv[1], "build") == 0)       return cmd_build(argc, argv);
    if (strcmp(argv[1], "parse") == 0)       return cmd_parse(argc, argv);
    if (strcmp(argv[1], "fingerprint") == 0) return cmd_fingerprint(argc, argv);

    fprintf(stderr, "unknown subcommand: %s\n", argv[1]);
    return 1;
}
