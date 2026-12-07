/*
 * sdp_parser.c —— SDP 会话描述协议（RFC 4566）解析器
 *
 * 素材依据：article/016（WebRTC 媒体协商与 SDP 简析）、article/008（流媒体协议介绍）
 *
 * 功能：
 *   逐行解析文本形式的 SDP（每行形如 <type>=<value>），
 *   收集会话级字段 v=（版本）、o=（origin，取 username）、s=（会话名）；
 *   在每个 m= 行处切分媒体段（media section），段内解析
 *   m=<media> <port> <proto> <fmt ...> 与
 *   a=rtpmap:<pt> <codec>/<clock>[/<channels>]，
 *   并识别 a=fmtp。最终打印英文概要：全局一行 + 每个媒体段一行。
 *
 * 用法：
 *   sdp_parser <file.sdp>
 *
 * 退出码：
 *   0  成功解析
 *   1  参数/文件错误
 *   2  非 SDP（文件中无 v= 行）
 */

#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#define MAX_SECTIONS   32
#define LINE_MAX_LEN   2048
#define PTS_MAX_LEN    256
#define CODECS_MAX_LEN 512

typedef struct {
    char media[24];
    char port[32];
    char proto[64];
    char pts[PTS_MAX_LEN];
    char codecs[CODECS_MAX_LEN];
} MediaSection;

/* ---------------- 安全的字符串拷贝/拼接（避免截断类告警） ---------------- */
static void copy_str(char *dst, size_t cap, const char *src)
{
    size_t i = 0;
    if (cap == 0) return;
    for (; i + 1 < cap && src[i]; i++) dst[i] = src[i];
    dst[i] = '\0';
}

static void append_str(char *dst, size_t cap, const char *src)
{
    size_t len = strlen(dst);
    size_t i = 0;
    while (len + i + 1 < cap && src[i]) { dst[len + i] = src[i]; i++; }
    dst[len + i] = '\0';
}

/* 从 s[*pos] 起取下一条以空格/制表符分隔的 token，返回是否取到 */
static int next_token(const char *s, size_t *pos, char *out, size_t outcap)
{
    size_t i = *pos;
    while (s[i] == ' ' || s[i] == '\t') i++;
    if (s[i] == '\0') { *pos = i; return 0; }
    size_t j = 0;
    while (s[i] != '\0' && s[i] != ' ' && s[i] != '\t') {
        if (j + 1 < outcap) out[j++] = s[i];
        i++;
    }
    out[j] = '\0';
    *pos = i;
    return 1;
}

/* 解析 m=<media> <port> <proto> <fmt ...> */
static void parse_m_line(MediaSection *sec, const char *value)
{
    size_t pos = 0;
    char tok[LINE_MAX_LEN];
    int idx = 0;
    int have_pts = 0;
    while (next_token(value, &pos, tok, sizeof(tok))) {
        if (idx == 0)      copy_str(sec->media, sizeof(sec->media), tok);
        else if (idx == 1) copy_str(sec->port,  sizeof(sec->port),  tok);
        else if (idx == 2) copy_str(sec->proto, sizeof(sec->proto), tok);
        else {
            if (have_pts) append_str(sec->pts, sizeof(sec->pts), " ");
            append_str(sec->pts, sizeof(sec->pts), tok);
            have_pts = 1;
        }
        idx++;
    }
}

/* 解析 a=rtpmap:<pt> <codec>/<clock>[/<channels>]，提取 codec 名累积到段 */
static void parse_rtpmap(MediaSection *sec, const char *value)
{
    if (strncmp(value, "rtpmap:", 7) != 0) return;
    const char *p = value + 7;
    while (*p && *p != ' ' && *p != '\t') p++;   /* 跳过 payload type */
    while (*p == ' ' || *p == '\t') p++;
    if (*p == '\0') return;

    char name[64];
    size_t j = 0;
    while (*p && *p != '/' && *p != ' ' && *p != '\t' && j + 1 < sizeof(name))
        name[j++] = *p++;
    name[j] = '\0';
    if (j == 0) return;

    if (sec->codecs[0] != '\0') append_str(sec->codecs, sizeof(sec->codecs), ",");
    append_str(sec->codecs, sizeof(sec->codecs), name);
}

int main(int argc, char **argv)
{
    if (argc != 2) {
        fprintf(stderr, "usage: sdp_parser <file.sdp>\n");
        return 1;
    }

    FILE *fp = fopen(argv[1], "rb");
    if (!fp) { fprintf(stderr, "open failed: %s\n", argv[1]); return 1; }

    char version[64] = "";
    char origin[128] = "";
    char session[256] = "";
    MediaSection secs[MAX_SECTIONS];
    int nsec = 0;
    MediaSection *cur = NULL;
    int has_v = 0;

    char line[LINE_MAX_LEN];
    while (fgets(line, sizeof(line), fp)) {
        size_t len = strlen(line);
        while (len > 0 && (line[len - 1] == '\n' || line[len - 1] == '\r'))
            line[--len] = '\0';
        if (len < 2) continue;
        if (line[1] != '=') continue;

        char type = line[0];
        const char *value = line + 2;

        switch (type) {
            case 'v':
                has_v = 1;
                copy_str(version, sizeof(version), value);
                break;
            case 'o': {
                size_t pos = 0;
                char tok[LINE_MAX_LEN];
                if (next_token(value, &pos, tok, sizeof(tok)))
                    copy_str(origin, sizeof(origin), tok);   /* username */
                break;
            }
            case 's':
                copy_str(session, sizeof(session), value);
                break;
            case 'm':
                if (nsec < MAX_SECTIONS) {
                    cur = &secs[nsec];
                    memset(cur, 0, sizeof(*cur));
                    parse_m_line(cur, value);
                    nsec++;
                } else {
                    cur = NULL;
                }
                break;
            case 'a':
                if (cur) parse_rtpmap(cur, value);   /* a=fmtp 及其它 a= 行忽略 */
                break;
            default:
                break;
        }
    }
    fclose(fp);

    if (!has_v) {
        fprintf(stderr, "ERROR: not an SDP (no v= line) in %s\n", argv[1]);
        return 2;
    }

    printf("SDP: v=%s origin=%s session=%s media_sections=%d\n",
           version[0] ? version : "-",
           origin[0]  ? origin  : "-",
           session[0] ? session : "-",
           nsec);

    for (int i = 0; i < nsec; i++) {
        MediaSection *s = &secs[i];
        printf("m=%s port=%s proto=%s pts=%s codecs=%s\n",
               s->media[0] ? s->media : "-",
               s->port[0]  ? s->port  : "-",
               s->proto[0] ? s->proto : "-",
               s->pts[0]   ? s->pts   : "-",
               s->codecs[0] ? s->codecs : "-");
    }
    return 0;
}
