/*
 * srtp_tool.c —— SRTP/DTLS 安全传输的密码学内核（零第三方依赖，全部自行实现）
 *
 * 素材依据：article/018（WebRTC 传输安全机制第二话：深入显出 SRTP 协议），
 *           以及 RFC 3711（SRTP）、RFC 2202（HMAC-SHA1 测试向量）、
 *           RFC 3174（SHA-1）、FIPS-197（AES）。
 *
 * 子命令：
 *   aes  <hex_plaintext_block16> <hex_key16>    AES-128 单分组(ECB)加密，打印 16 字节密文 hex
 *   hmac <hex_key> <ascii_message>              HMAC-SHA1，打印 20 字节 hex
 *   kdf  <hex_master_key16> <hex_master_salt14> <label>
 *                                               按 RFC 3711 §4.3 用 AES-CM 做 PRF，
 *                                               派生长度由 label 决定，打印结果 hex
 *   demo                                        内置标准测试向量自检，全部通过打印 OK
 *
 * 退出码：
 *   0  成功
 *   1  参数错误
 *   2  自检 / 验证失败
 *
 * 本文件只实现“加密方向”的 AES：AES-CM 是流密码（加解密同为与密钥流异或），
 * 密钥导出（PRF）也只用 AES 加密，因此无需实现 AES 解密。SHA-1/HMAC 用于完整性。
 */
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <stdint.h>

/* ==================== 十六进制工具 ==================== */

static int hexval(int c)
{
    if (c >= '0' && c <= '9') return c - '0';
    if (c >= 'a' && c <= 'f') return c - 'a' + 10;
    if (c >= 'A' && c <= 'F') return c - 'A' + 10;
    return -1;
}

/* 解析连续 hex 字符串到 out；成功返回字节数，失败返回 -1 */
static int hex_decode(const char *s, unsigned char *out, size_t cap)
{
    size_t n = strlen(s);
    if (n == 0 || (n % 2) != 0) return -1;
    size_t bytes = n / 2;
    if (bytes > cap) return -1;
    for (size_t i = 0; i < bytes; i++) {
        int hi = hexval((unsigned char)s[2 * i]);
        int lo = hexval((unsigned char)s[2 * i + 1]);
        if (hi < 0 || lo < 0) return -1;
        out[i] = (unsigned char)((hi << 4) | lo);
    }
    return (int)bytes;
}

/* 以小写 hex 打印 n 个字节并换行 */
static void hex_print(const unsigned char *b, size_t n)
{
    static const char hx[] = "0123456789abcdef";
    for (size_t i = 0; i < n; i++) {
        putchar(hx[(b[i] >> 4) & 0xf]);
        putchar(hx[b[i] & 0xf]);
    }
    putchar('\n');
}

/* ==================== AES-128（仅加密方向） ==================== */

static const uint8_t AES_SBOX[256] = {
    0x63,0x7c,0x77,0x7b,0xf2,0x6b,0x6f,0xc5,0x30,0x01,0x67,0x2b,0xfe,0xd7,0xab,0x76,
    0xca,0x82,0xc9,0x7d,0xfa,0x59,0x47,0xf0,0xad,0xd4,0xa2,0xaf,0x9c,0xa4,0x72,0xc0,
    0xb7,0xfd,0x93,0x26,0x36,0x3f,0xf7,0xcc,0x34,0xa5,0xe5,0xf1,0x71,0xd8,0x31,0x15,
    0x04,0xc7,0x23,0xc3,0x18,0x96,0x05,0x9a,0x07,0x12,0x80,0xe2,0xeb,0x27,0xb2,0x75,
    0x09,0x83,0x2c,0x1a,0x1b,0x6e,0x5a,0xa0,0x52,0x3b,0xd6,0xb3,0x29,0xe3,0x2f,0x84,
    0x53,0xd1,0x00,0xed,0x20,0xfc,0xb1,0x5b,0x6a,0xcb,0xbe,0x39,0x4a,0x4c,0x58,0xcf,
    0xd0,0xef,0xaa,0xfb,0x43,0x4d,0x33,0x85,0x45,0xf9,0x02,0x7f,0x50,0x3c,0x9f,0xa8,
    0x51,0xa3,0x40,0x8f,0x92,0x9d,0x38,0xf5,0xbc,0xb6,0xda,0x21,0x10,0xff,0xf3,0xd2,
    0xcd,0x0c,0x13,0xec,0x5f,0x97,0x44,0x17,0xc4,0xa7,0x7e,0x3d,0x64,0x5d,0x19,0x73,
    0x60,0x81,0x4f,0xdc,0x22,0x2a,0x90,0x88,0x46,0xee,0xb8,0x14,0xde,0x5e,0x0b,0xdb,
    0xe0,0x32,0x3a,0x0a,0x49,0x06,0x24,0x5c,0xc2,0xd3,0xac,0x62,0x91,0x95,0xe4,0x79,
    0xe7,0xc8,0x37,0x6d,0x8d,0xd5,0x4e,0xa9,0x6c,0x56,0xf4,0xea,0x65,0x7a,0xae,0x08,
    0xba,0x78,0x25,0x2e,0x1c,0xa6,0xb4,0xc6,0xe8,0xdd,0x74,0x1f,0x4b,0xbd,0x8b,0x8a,
    0x70,0x3e,0xb5,0x66,0x48,0x03,0xf6,0x0e,0x61,0x35,0x57,0xb9,0x86,0xc1,0x1d,0x9e,
    0xe1,0xf8,0x98,0x11,0x69,0xd9,0x8e,0x94,0x9b,0x1e,0x87,0xe9,0xce,0x55,0x28,0xdf,
    0x8c,0xa1,0x89,0x0d,0xbf,0xe6,0x42,0x68,0x41,0x99,0x2d,0x0f,0xb0,0x54,0xbb,0x16
};

/* GF(2^8) 乘 2（不可约多项式 0x11b） */
static uint8_t xtime(uint8_t x)
{
    return (uint8_t)((x << 1) ^ (((x >> 7) & 1) ? 0x1b : 0x00));
}

/* AES-128 密钥扩展：16 字节密钥 -> 11 组轮密钥，共 176 字节 */
static void aes128_expand(const uint8_t key[16], uint8_t rk[176])
{
    memcpy(rk, key, 16);
    uint8_t rcon = 0x01;
    for (int i = 4; i < 44; i++) {
        uint8_t t[4];
        memcpy(t, rk + (i - 1) * 4, 4);
        if (i % 4 == 0) {
            /* RotWord + SubWord + Rcon */
            uint8_t first = t[0];
            t[0] = (uint8_t)(AES_SBOX[t[1]] ^ rcon);
            t[1] = AES_SBOX[t[2]];
            t[2] = AES_SBOX[t[3]];
            t[3] = AES_SBOX[first];
            rcon = xtime(rcon);
        }
        for (int j = 0; j < 4; j++)
            rk[i * 4 + j] = (uint8_t)(rk[(i - 4) * 4 + j] ^ t[j]);
    }
}

/* AES-128 单分组加密（状态为列优先：s[r + 4*c]） */
static void aes128_encrypt_block(const uint8_t rk[176], const uint8_t in[16], uint8_t out[16])
{
    uint8_t s[16];
    memcpy(s, in, 16);

    for (int i = 0; i < 16; i++) s[i] ^= rk[i];      /* AddRoundKey(round 0) */

    for (int round = 1; round <= 10; round++) {
        for (int i = 0; i < 16; i++) s[i] = AES_SBOX[s[i]];   /* SubBytes */

        uint8_t t[16];                                        /* ShiftRows：第 r 行左移 r */
        for (int r = 0; r < 4; r++)
            for (int c = 0; c < 4; c++)
                t[r + 4 * c] = s[r + 4 * ((c + r) % 4)];
        memcpy(s, t, 16);

        if (round != 10) {                                    /* MixColumns */
            for (int c = 0; c < 4; c++) {
                uint8_t a0 = s[4 * c + 0], a1 = s[4 * c + 1];
                uint8_t a2 = s[4 * c + 2], a3 = s[4 * c + 3];
                uint8_t b0 = (uint8_t)(xtime(a0) ^ (xtime(a1) ^ a1) ^ a2 ^ a3);
                uint8_t b1 = (uint8_t)(a0 ^ xtime(a1) ^ (xtime(a2) ^ a2) ^ a3);
                uint8_t b2 = (uint8_t)(a0 ^ a1 ^ xtime(a2) ^ (xtime(a3) ^ a3));
                uint8_t b3 = (uint8_t)((xtime(a0) ^ a0) ^ a1 ^ a2 ^ xtime(a3));
                s[4 * c + 0] = b0; s[4 * c + 1] = b1;
                s[4 * c + 2] = b2; s[4 * c + 3] = b3;
            }
        }

        for (int i = 0; i < 16; i++) s[i] ^= rk[round * 16 + i];  /* AddRoundKey */
    }
    memcpy(out, s, 16);
}

/* ==================== SHA-1 ==================== */

typedef struct {
    uint32_t h[5];
    uint64_t len;      /* 已处理消息的比特数 */
    uint8_t  buf[64];
    size_t   buflen;
} sha1_ctx;

static uint32_t rol32(uint32_t x, int n)
{
    return (uint32_t)((x << n) | (x >> (32 - n)));
}

static void sha1_init(sha1_ctx *c)
{
    c->h[0] = 0x67452301u;
    c->h[1] = 0xEFCDAB89u;
    c->h[2] = 0x98BADCFEu;
    c->h[3] = 0x10325476u;
    c->h[4] = 0xC3D2E1F0u;
    c->len = 0;
    c->buflen = 0;
}

static void sha1_block(sha1_ctx *c, const uint8_t *p)
{
    uint32_t w[80];
    for (int i = 0; i < 16; i++)
        w[i] = ((uint32_t)p[4 * i] << 24) | ((uint32_t)p[4 * i + 1] << 16) |
               ((uint32_t)p[4 * i + 2] << 8) | (uint32_t)p[4 * i + 3];
    for (int i = 16; i < 80; i++)
        w[i] = rol32(w[i - 3] ^ w[i - 8] ^ w[i - 14] ^ w[i - 16], 1);

    uint32_t a = c->h[0], b = c->h[1], cc = c->h[2], d = c->h[3], e = c->h[4];
    for (int i = 0; i < 80; i++) {
        uint32_t f, k;
        if (i < 20)      { f = (b & cc) | ((~b) & d);          k = 0x5A827999u; }
        else if (i < 40) { f = b ^ cc ^ d;                     k = 0x6ED9EBA1u; }
        else if (i < 60) { f = (b & cc) | (b & d) | (cc & d);  k = 0x8F1BBCDCu; }
        else             { f = b ^ cc ^ d;                     k = 0xCA62C1D6u; }
        uint32_t tmp = rol32(a, 5) + f + e + k + w[i];
        e = d; d = cc; cc = rol32(b, 30); b = a; a = tmp;
    }
    c->h[0] += a; c->h[1] += b; c->h[2] += cc; c->h[3] += d; c->h[4] += e;
}

static void sha1_update(sha1_ctx *c, const uint8_t *data, size_t len)
{
    c->len += (uint64_t)len * 8;
    while (len > 0) {
        size_t n = 64 - c->buflen;
        if (n > len) n = len;
        memcpy(c->buf + c->buflen, data, n);
        c->buflen += n;
        data += n;
        len -= n;
        if (c->buflen == 64) {
            sha1_block(c, c->buf);
            c->buflen = 0;
        }
    }
}

static void sha1_final(sha1_ctx *c, uint8_t out[20])
{
    uint64_t bitlen = c->len;
    const uint8_t pad = 0x80;
    const uint8_t zero = 0x00;
    sha1_update(c, &pad, 1);
    while (c->buflen != 56)
        sha1_update(c, &zero, 1);
    uint8_t lenb[8];
    for (int i = 0; i < 8; i++)
        lenb[i] = (uint8_t)(bitlen >> (56 - 8 * i));
    sha1_update(c, lenb, 8);
    for (int i = 0; i < 5; i++) {
        out[4 * i + 0] = (uint8_t)(c->h[i] >> 24);
        out[4 * i + 1] = (uint8_t)(c->h[i] >> 16);
        out[4 * i + 2] = (uint8_t)(c->h[i] >> 8);
        out[4 * i + 3] = (uint8_t)(c->h[i]);
    }
}

/* ==================== HMAC-SHA1 ==================== */

static void hmac_sha1(const uint8_t *key, size_t keylen,
                      const uint8_t *msg, size_t msglen, uint8_t out[20])
{
    uint8_t k[64];
    memset(k, 0, sizeof(k));
    if (keylen > 64) {
        uint8_t kh[20];
        sha1_ctx c;
        sha1_init(&c);
        sha1_update(&c, key, keylen);
        sha1_final(&c, kh);
        memcpy(k, kh, 20);
    } else {
        memcpy(k, key, keylen);
    }

    uint8_t ipad[64], opad[64];
    for (int i = 0; i < 64; i++) {
        ipad[i] = (uint8_t)(k[i] ^ 0x36);
        opad[i] = (uint8_t)(k[i] ^ 0x5c);
    }

    uint8_t inner[20];
    sha1_ctx c;
    sha1_init(&c);
    sha1_update(&c, ipad, 64);
    sha1_update(&c, msg, msglen);
    sha1_final(&c, inner);

    sha1_init(&c);
    sha1_update(&c, opad, 64);
    sha1_update(&c, inner, 20);
    sha1_final(&c, out);
}

/* ==================== AES-CM（分段整数计数器模式） ==================== */

/*
 * RFC 3711 §4.1.1：counter block = session_salt(112bit) || block_index(16bit)。
 * 这里按题目约定把 16 位块索引从 counter_start 开始，逐块 AES-ECB 加密得到密钥流，
 * 与 buf 就地异或。加密与解密是同一操作（流密码）。
 */
static void aes_cm_xor(const uint8_t key[16], const uint8_t salt[14], uint16_t counter_start,
                       uint8_t *buf, size_t len)
{
    uint8_t rk[176];
    aes128_expand(key, rk);
    uint16_t ctr = counter_start;
    size_t off = 0;
    while (off < len) {
        uint8_t block[16], ks[16];
        memcpy(block, salt, 14);
        block[14] = (uint8_t)(ctr >> 8);
        block[15] = (uint8_t)(ctr & 0xff);
        aes128_encrypt_block(rk, block, ks);
        size_t n = len - off;
        if (n > 16) n = 16;
        for (size_t i = 0; i < n; i++)
            buf[off + i] ^= ks[i];
        off += n;
        ctr++;
    }
}

/* ==================== SRTP KDF（RFC 3711 §4.3） ==================== */

/*
 * x = key_id XOR master_salt（右对齐）。key_derivation_rate 缺省为 0，故 r=0，
 * key_id = <label> || 0...0，即 label 落在 14 字节 salt 的第 7 字节（bit 48..55）。
 * PRF = AES-CM(key=master_key, IV = x*2^16)，取最左 outlen 字节。
 */
static void srtp_kdf(const uint8_t master_key[16], const uint8_t master_salt[14],
                     uint8_t label, uint8_t *out, size_t outlen)
{
    uint8_t x[14];
    memcpy(x, master_salt, 14);
    x[7] ^= label;

    uint8_t rk[176];
    aes128_expand(master_key, rk);
    uint16_t ctr = 0;
    size_t off = 0;
    while (off < outlen) {
        uint8_t block[16], ks[16];
        memcpy(block, x, 14);
        block[14] = (uint8_t)(ctr >> 8);
        block[15] = (uint8_t)(ctr & 0xff);
        aes128_encrypt_block(rk, block, ks);
        size_t n = outlen - off;
        if (n > 16) n = 16;
        memcpy(out + off, ks, n);
        off += n;
        ctr++;
    }
}

/* label 名 -> (label 字节, 派生长度) */
static int kdf_lookup(const char *name, uint8_t *label, size_t *len)
{
    if (strcmp(name, "cipher_key") == 0 || strcmp(name, "session_enc_key") == 0) {
        *label = 0x00; *len = 16; return 0;
    }
    if (strcmp(name, "auth_key") == 0 || strcmp(name, "session_auth_key") == 0) {
        *label = 0x01; *len = 20; return 0;
    }
    if (strcmp(name, "cipher_salt") == 0 || strcmp(name, "session_salt") == 0) {
        *label = 0x02; *len = 14; return 0;
    }
    return -1;
}

/* ==================== 子命令 ==================== */

static int usage(void)
{
    fprintf(stderr,
        "usage:\n"
        "  srtp_tool aes  <hex_plaintext_block16> <hex_key16>\n"
        "  srtp_tool hmac <hex_key> <ascii_message>\n"
        "  srtp_tool kdf  <hex_master_key16> <hex_master_salt14> <label>\n"
        "  srtp_tool demo\n"
        "labels: cipher_key(=session_enc_key,16) auth_key(=session_auth_key,20) "
        "cipher_salt(=session_salt,14)\n");
    return 1;
}

static int cmd_aes(int argc, char **argv)
{
    if (argc < 4) return usage();
    uint8_t pt[16], key[16], out[16];
    if (hex_decode(argv[2], pt, 16) != 16) {
        fprintf(stderr, "error: plaintext 必须是 16 字节 hex\n");
        return 1;
    }
    if (hex_decode(argv[3], key, 16) != 16) {
        fprintf(stderr, "error: key 必须是 16 字节 hex\n");
        return 1;
    }
    uint8_t rk[176];
    aes128_expand(key, rk);
    aes128_encrypt_block(rk, pt, out);
    hex_print(out, 16);
    return 0;
}

static int cmd_hmac(int argc, char **argv)
{
    if (argc < 4) return usage();
    uint8_t key[4096];
    int klen = hex_decode(argv[2], key, sizeof(key));
    if (klen < 0) {
        fprintf(stderr, "error: key 必须是偶数长度的 hex\n");
        return 1;
    }
    const uint8_t *msg = (const uint8_t *)argv[3];
    uint8_t mac[20];
    hmac_sha1(key, (size_t)klen, msg, strlen(argv[3]), mac);
    hex_print(mac, 20);
    return 0;
}

static int cmd_kdf(int argc, char **argv)
{
    if (argc < 5) return usage();
    uint8_t mk[16], ms[14];
    if (hex_decode(argv[2], mk, 16) != 16) {
        fprintf(stderr, "error: master_key 必须是 16 字节 hex\n");
        return 1;
    }
    if (hex_decode(argv[3], ms, 14) != 14) {
        fprintf(stderr, "error: master_salt 必须是 14 字节 hex\n");
        return 1;
    }
    uint8_t label;
    size_t len;
    if (kdf_lookup(argv[4], &label, &len) != 0) {
        fprintf(stderr, "error: 未知 label '%s'\n", argv[4]);
        return 1;
    }
    uint8_t out[32];
    srtp_kdf(mk, ms, label, out, len);
    hex_print(out, len);
    return 0;
}

/* 内置标准测试向量自检：全部通过返回 0 并打印 OK，任一失败返回 2 */
static int cmd_demo(void)
{
    int ok = 1;

    /* 1) AES-128 单分组加密：FIPS-197 附录 C.1 */
    {
        uint8_t k[16], p[16], want[16], got[16];
        hex_decode("000102030405060708090a0b0c0d0e0f", k, 16);
        hex_decode("00112233445566778899aabbccddeeff", p, 16);
        hex_decode("69c4e0d86a7b0430d8cdb78070b4c55a", want, 16);
        uint8_t rk[176];
        aes128_expand(k, rk);
        aes128_encrypt_block(rk, p, got);
        int pass = (memcmp(got, want, 16) == 0);
        printf("aes128_ecb: %s\n", pass ? "PASS" : "FAIL");
        ok &= pass;
    }

    /* 2) SHA-1：RFC 3174 附录 A，SHA1("abc") */
    {
        uint8_t want[20], got[20];
        hex_decode("a9993e364706816aba3e25717850c26c9cd0d89d", want, 20);
        sha1_ctx c;
        sha1_init(&c);
        sha1_update(&c, (const uint8_t *)"abc", 3);
        sha1_final(&c, got);
        int pass = (memcmp(got, want, 20) == 0);
        printf("sha1: %s\n", pass ? "PASS" : "FAIL");
        ok &= pass;
    }

    /* 3) HMAC-SHA1：RFC 2202 用例 1（key = 0b*20，data = "Hi There"） */
    {
        uint8_t key[20], want[20], got[20];
        memset(key, 0x0b, 20);
        hex_decode("b617318655057264e28bc0b6fb378c8ef146be00", want, 20);
        const char *msg = "Hi There";
        hmac_sha1(key, 20, (const uint8_t *)msg, strlen(msg), got);
        int pass = (memcmp(got, want, 20) == 0);
        printf("hmac_sha1: %s\n", pass ? "PASS" : "FAIL");
        ok &= pass;
    }

    /* 4~6) SRTP KDF：RFC 3711 附录 B.3
     *   master_key  = E1F97A0D3E018BE0D64FA32C06DE4139
     *   master_salt = 0EC675AD498AFEEBB6960B3AABE6
     */
    {
        uint8_t mk[16], ms[14], out[32], want[20];
        hex_decode("E1F97A0D3E018BE0D64FA32C06DE4139", mk, 16);
        hex_decode("0EC675AD498AFEEBB6960B3AABE6", ms, 14);

        hex_decode("C61E7A93744F39EE10734AFE3FF7A087", want, 16);
        srtp_kdf(mk, ms, 0x00, out, 16);
        int p1 = (memcmp(out, want, 16) == 0);
        printf("kdf_cipher_key: %s\n", p1 ? "PASS" : "FAIL");
        ok &= p1;

        hex_decode("30CBBC08863D8C85D49DB34A9AE1", want, 14);
        srtp_kdf(mk, ms, 0x02, out, 14);
        int p2 = (memcmp(out, want, 14) == 0);
        printf("kdf_cipher_salt: %s\n", p2 ? "PASS" : "FAIL");
        ok &= p2;

        hex_decode("CEBE321F6FF7716B6FD4AB49AF256A156D38BAA4", want, 20);
        srtp_kdf(mk, ms, 0x01, out, 20);
        int p3 = (memcmp(out, want, 20) == 0);
        printf("kdf_auth_key: %s\n", p3 ? "PASS" : "FAIL");
        ok &= p3;
    }

    /* 7) 以 B.3 派生的 session key/salt 做一次 AES-CM 加解密往返 */
    {
        uint8_t mk[16], ms[14], key[16], salt[14];
        hex_decode("E1F97A0D3E018BE0D64FA32C06DE4139", mk, 16);
        hex_decode("0EC675AD498AFEEBB6960B3AABE6", ms, 14);
        srtp_kdf(mk, ms, 0x00, key, 16);
        srtp_kdf(mk, ms, 0x02, salt, 14);

        const char *pt = "SRTP AES-CM keystream roundtrip test payload!";
        size_t n = strlen(pt);
        uint8_t ct[64], rt[64];
        memcpy(ct, pt, n);
        aes_cm_xor(key, salt, 0, ct, n);   /* 加密：ct = pt ^ keystream */
        memcpy(rt, ct, n);
        aes_cm_xor(key, salt, 0, rt, n);   /* 解密（同一密钥流异或）：rt = ct ^ keystream = pt */
        int pass = (memcmp(ct, pt, n) != 0) && (memcmp(rt, pt, n) == 0);
        printf("aes_cm_roundtrip: %s\n", pass ? "PASS" : "FAIL");
        ok &= pass;
    }

    if (ok) {
        printf("OK\n");
        return 0;
    }
    return 2;
}

int main(int argc, char **argv)
{
    if (argc < 2) return usage();
    if (strcmp(argv[1], "aes") == 0)  return cmd_aes(argc, argv);
    if (strcmp(argv[1], "hmac") == 0) return cmd_hmac(argc, argv);
    if (strcmp(argv[1], "kdf") == 0)  return cmd_kdf(argc, argv);
    if (strcmp(argv[1], "demo") == 0) return cmd_demo();
    return usage();
}
