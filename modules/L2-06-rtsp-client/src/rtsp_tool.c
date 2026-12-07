/*
 * rtsp_tool.c —— RTSP(RFC 2326) 请求报文构造与报文解析
 *
 * 素材依据：article/037（RTSP 协议学习）、article/045（RTSP 协议实例分析）
 *
 * 功能：
 *   req   ：按方法构造一条格式正确的 RTSP 请求报文（起始行 + 公共头 + 方法相关头 + 空行）；
 *   parse ：自动判别请求 / 响应，逐行统计头部并抽取 CSeq / Content-Type / Content-Length，
 *           命中 application/sdp 时进一步统计 SDP 行数。
 *
 * 用法：
 *   rtsp_tool req <METHOD> <url> [cseq]
 *   rtsp_tool parse <file>
 *
 * 退出码：
 *   0  成功
 *   1  参数 / 文件错误
 *   2  报文畸形（不含 RTSP/1.0 起始行）
 *
 * 说明：
 *   本工具只处理 RTSP 的「文本报文层」，不建立 TCP 连接、不发送 / 接收字节，
 *   回答“一条 RTSP 请求长什么样、一段抓包报文里有哪些字段”。
 */
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#define RTSP_UA "av-lab-rtsp-tool"

static long parse_long(const char *s)
{
    char *end = NULL;
    long v = strtol(s, &end, 10);
    if (end == s) return 0;
    return v;
}

/* ---------------- req：构造请求报文 ---------------- */
static int build_request(const char *method, const char *url, long cseq)
{
    printf("%s %s RTSP/1.0\r\n", method, url);
    printf("CSeq: %ld\r\n", cseq);
    printf("User-Agent: %s\r\n", RTSP_UA);

    if (strcmp(method, "DESCRIBE") == 0)
        printf("Accept: application/sdp\r\n");
    else if (strcmp(method, "SETUP") == 0)
        printf("Transport: RTP/AVP;unicast;client_port=8000-8001\r\n");
    else if (strcmp(method, "PLAY") == 0) {
        printf("Session: 12345678\r\n");
        printf("Range: npt=0.000-\r\n");
    } else if (strcmp(method, "TEARDOWN") == 0)
        printf("Session: 12345678\r\n");
    /* OPTIONS 无强制额外头 */

    printf("\r\n");
    return 0;
}

/* ---------------- parse：报文解析 ---------------- */
static int mem_contains(const char *hay, size_t n, const char *needle)
{
    size_t m = strlen(needle);
    if (m == 0) return 1;
    if (n < m) return 0;
    for (size_t i = 0; i + m <= n; i++)
        if (memcmp(hay + i, needle, m) == 0) return 1;
    return 0;
}

static int ci_starts(const char *s, size_t n, const char *pre)
{
    size_t m = strlen(pre);
    if (n < m) return 0;
    for (size_t i = 0; i < m; i++) {
        char a = s[i], b = pre[i];
        if (a >= 'A' && a <= 'Z') a = (char)(a + 32);
        if (b >= 'A' && b <= 'Z') b = (char)(b + 32);
        if (a != b) return 0;
    }
    return 1;
}

static int ci_contains(const char *hay, const char *needle)
{
    size_t hn = strlen(hay), nn = strlen(needle);
    if (nn == 0) return 1;
    if (hn < nn) return 0;
    for (size_t i = 0; i + nn <= hn; i++) {
        size_t j = 0;
        for (; j < nn; j++) {
            char a = hay[i + j], b = needle[j];
            if (a >= 'A' && a <= 'Z') a = (char)(a + 32);
            if (b >= 'A' && b <= 'Z') b = (char)(b + 32);
            if (a != b) break;
        }
        if (j == nn) return 1;
    }
    return 0;
}

/* 统计正文中的非空行数（SDP 行数） */
static size_t count_lines(const char *s, size_t n)
{
    size_t lines = 0, i = 0;
    while (i < n) {
        size_t start = i, j = i;
        while (j < n && s[j] != '\n') j++;
        size_t k = start, e = j;
        while (k < e && (s[k] == ' ' || s[k] == '\t' || s[k] == '\r')) k++;
        while (e > k && (s[e - 1] == ' ' || s[e - 1] == '\t' || s[e - 1] == '\r')) e--;
        if (e > k) lines++;
        i = (j < n) ? j + 1 : n;
    }
    return lines;
}

static int parse_file(const char *path)
{
    FILE *fp = fopen(path, "rb");
    if (!fp) { fprintf(stderr, "open failed: %s\n", path); return 1; }
    if (fseek(fp, 0, SEEK_END) != 0) { fclose(fp); return 1; }
    long fsz = ftell(fp);
    if (fsz < 0) { fclose(fp); fprintf(stderr, "read failed: %s\n", path); return 1; }
    if (fseek(fp, 0, SEEK_SET) != 0) { fclose(fp); return 1; }

    char *buf = (char *)malloc((size_t)fsz + 1);
    if (!buf) { fclose(fp); fprintf(stderr, "out of memory\n"); return 1; }
    size_t n = fread(buf, 1, (size_t)fsz, fp);
    fclose(fp);
    buf[n] = '\0';

    size_t off = 0;
    if (n >= 3 && (unsigned char)buf[0] == 0xEF &&
        (unsigned char)buf[1] == 0xBB && (unsigned char)buf[2] == 0xBF)
        off = 3;                                   /* 跳过 UTF-8 BOM */

    if (!mem_contains(buf + off, n - off, "RTSP/1.0")) {
        fprintf(stderr, "ERROR: malformed message (no RTSP/1.0 line): %s\n", path);
        free(buf);
        return 2;
    }

    const char *p   = buf + off;
    const char *end = buf + n;

    /* 第一行（起始行） */
    const char *nl = p;
    while (nl < end && *nl != '\n') nl++;
    const char *le = nl;
    while (le > p && (le[-1] == '\r' || le[-1] == ' ' || le[-1] == '\t')) le--;
    const char *ls = p;
    while (ls < le && (*ls == ' ' || *ls == '\t')) ls++;
    size_t llen = (size_t)(le - ls);

    char method[32] = "";
    char status[16] = "";
    const char *type;

    if (ci_starts(ls, llen, "RTSP/1.0")) {
        type = "response";
        const char *q = ls + 8;                    /* 跳过 "RTSP/1.0" */
        while (q < le && (*q == ' ' || *q == '\t')) q++;
        size_t si = 0;
        while (q < le && *q >= '0' && *q <= '9' && si < sizeof(status) - 1)
            status[si++] = *q++;
        status[si] = '\0';
    } else {
        type = "request";
        size_t i = 0;
        while (i < llen && ls[i] != ' ' && ls[i] != '\t' && i < sizeof(method) - 1) {
            method[i] = ls[i];
            i++;
        }
        method[i] = '\0';
    }

    /* 头部（起始行之后到空行为止） */
    long headers = 0;
    long cseq = 0;
    long content_length = -1;
    char ctype[128] = "";

    const char *hp = (nl < end) ? nl + 1 : end;
    while (hp < end) {
        const char *hnl = hp;
        while (hnl < end && *hnl != '\n') hnl++;
        const char *he = hnl;
        while (he > hp && (he[-1] == '\r' || he[-1] == ' ' || he[-1] == '\t')) he--;
        size_t hlen = (size_t)(he - hp);

        if (hlen == 0) {                           /* 空行 -> 正文开始 */
            hp = (hnl < end) ? hnl + 1 : end;
            break;
        }
        headers++;

        if (ci_starts(hp, hlen, "CSeq:")) {
            const char *v = hp + 5;
            while (v < he && (*v == ' ' || *v == '\t')) v++;
            cseq = parse_long(v);
        } else if (ci_starts(hp, hlen, "Content-Type:")) {
            const char *v = hp + 13;
            while (v < he && (*v == ' ' || *v == '\t')) v++;
            size_t vl = (size_t)(he - v);
            if (vl >= sizeof(ctype)) vl = sizeof(ctype) - 1;
            memcpy(ctype, v, vl);
            ctype[vl] = '\0';
        } else if (ci_starts(hp, hlen, "Content-Length:")) {
            const char *v = hp + 15;
            while (v < he && (*v == ' ' || *v == '\t')) v++;
            content_length = parse_long(v);
        }
        hp = (hnl < end) ? hnl + 1 : end;
    }

    const char *body = hp;
    long actual_body = (long)(end - body);
    long body_len = (content_length >= 0) ? content_length : actual_body;

    int sdp = ci_contains(ctype, "application/sdp");

    printf("RTSP: type=%s method=%s status=%s cseq=%ld headers=%ld body_len=%ld sdp=%s\n",
           type,
           method[0] ? method : "-",
           status[0] ? status : "-",
           cseq, headers, body_len,
           sdp ? "yes" : "no");

    if (sdp)
        printf("SDP: %lu lines\n", (unsigned long)count_lines(body, (size_t)actual_body));

    free(buf);
    return 0;
}

int main(int argc, char **argv)
{
    if (argc < 2) {
        fprintf(stderr,
                "usage:\n"
                "  rtsp_tool req <METHOD> <url> [cseq]\n"
                "  rtsp_tool parse <file>\n");
        return 1;
    }

    if (strcmp(argv[1], "req") == 0) {
        if (argc < 4) {
            fprintf(stderr, "usage: rtsp_tool req <METHOD> <url> [cseq]\n");
            return 1;
        }
        long cseq = 1;
        if (argc >= 5) {
            char *endp = NULL;
            cseq = strtol(argv[4], &endp, 10);
            if (endp == argv[4]) { fprintf(stderr, "invalid cseq: %s\n", argv[4]); return 1; }
        }
        return build_request(argv[2], argv[3], cseq);
    }

    if (strcmp(argv[1], "parse") == 0) {
        if (argc != 3) {
            fprintf(stderr, "usage: rtsp_tool parse <file>\n");
            return 1;
        }
        return parse_file(argv[2]);
    }

    fprintf(stderr, "unknown subcommand: %s\n", argv[1]);
    return 1;
}
