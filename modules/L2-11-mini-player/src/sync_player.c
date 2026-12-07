/*
 * sync_player.c —— L2-11 音视频同步播放器（以音频为主时钟的同步调度内核）
 *
 * 素材依据：article/009（音视频同步原理及实现）、article/029（音视频同步算法）
 *
 * 功能：
 *   读取一个“包列表”文件（每行一个包），在纯 C 中模拟播放器的同步调度内核：
 *     audio <pts_ms> <duration_ms>
 *     video <pts_ms> <duration_ms>
 *   以音频为主时钟：主时钟随音频包 pts 推进；对每个视频包，把 video_pts 与
 *   当前主时钟比对，按阈值（默认 40ms，可用第二参数覆盖）分类：
 *     on_time : |video_pts - clock| <= threshold
 *     early   : video_pts > clock + threshold   （视频来得太早，需等待）
 *     dropped : video_pts < clock - threshold   （视频来得太晚，应丢帧）
 *   最后打印英文统计行，便于脚本断言。
 *
 * 用法：
 *   sync_player compute <packet_list_file> [threshold_ms]
 *
 * 退出码：
 *   0  成功
 *   1  参数 / 文件错误
 *   2  存在畸形行
 *
 * 说明：
 *   本工具是“-可复用 SDK”里的同步组件：把 ffplay 里 get_master_clock()
 *   与 compute_target_delay() 的核心判断（diff 与 sync_threshold 比较）
 *   抽成与解码/渲染无关的纯计算内核，便于单测与复用。
 */
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <errno.h>

/* 从 *pp 处切出下一个以空白分隔的 token：就地写 '\0'，*pp 前进到其后。
   无 token 时返回 NULL。仅依赖标准 C。 */
static char *next_token(char **pp)
{
    char *s = *pp;
    while (*s == ' ' || *s == '\t' || *s == '\r' || *s == '\n') s++;
    if (*s == '\0') { *pp = s; return NULL; }
    char *start = s;
    while (*s && *s != ' ' && *s != '\t' && *s != '\r' && *s != '\n') s++;
    if (*s) { *s = '\0'; s++; }
    *pp = s;
    return start;
}

/* 解析十进制整数，成功置 *ok=1 */
static long parse_long(const char *s, int *ok)
{
    char *end = NULL;
    errno = 0;
    long v = strtol(s, &end, 10);
    if (end == s || *end != '\0' || errno != 0) {
        *ok = 0;
        return 0;
    }
    *ok = 1;
    return v;
}

int main(int argc, char **argv)
{
    if (argc < 3 || strcmp(argv[1], "compute") != 0) {
        fprintf(stderr,
                "usage: sync_player compute <packet_list_file> [threshold_ms]\n");
        return 1;
    }

    const char *path = argv[2];

    long threshold = 40;                    /* 默认同步阈值 40ms */
    if (argc >= 4) {
        int ok = 0;
        threshold = parse_long(argv[3], &ok);
        if (!ok) {
            fprintf(stderr, "invalid threshold: %s\n", argv[3]);
            return 1;
        }
    }

    FILE *fp = fopen(path, "rb");
    if (!fp) {
        fprintf(stderr, "open failed: %s\n", path);
        return 1;
    }

    long n_packets = 0, n_audio = 0, n_video = 0;
    long n_on_time = 0, n_early = 0, n_dropped = 0;

    long clock_ms = 0;                      /* 主时钟（音频为主） */
    long first_pts = 0, last_pts = 0;
    int  have_pts = 0;

    char line[512];
    long lineno = 0;
    while (fgets(line, sizeof(line), fp)) {
        lineno++;

        char *cur = line;
        char *kind = next_token(&cur);
        if (!kind)
            continue;                       /* 空行 / 纯空白行：跳过 */

        char *pts_tok = next_token(&cur);
        char *dur_tok = next_token(&cur);

        if ((strcmp(kind, "audio") != 0 && strcmp(kind, "video") != 0) ||
            !pts_tok || !dur_tok) {
            fprintf(stderr, "malformed line %ld: %s\n", lineno, kind);
            fclose(fp);
            return 2;
        }

        int ok1 = 0, ok2 = 0;
        long pts = parse_long(pts_tok, &ok1);
        (void)parse_long(dur_tok, &ok2);
        if (!ok1 || !ok2) {
            fprintf(stderr, "malformed line %ld: %s\n", lineno, kind);
            fclose(fp);
            return 2;
        }

        n_packets++;
        if (!have_pts) {
            first_pts = last_pts = pts;
            have_pts = 1;
        } else {
            if (pts < first_pts) first_pts = pts;
            if (pts > last_pts)  last_pts  = pts;
        }

        if (strcmp(kind, "audio") == 0) {
            n_audio++;
            clock_ms = pts;                 /* 主时钟以音频包 pts 推进 */
        } else {
            n_video++;
            long diff = pts - clock_ms;
            long adiff = (diff < 0) ? -diff : diff;
            if (adiff <= threshold)
                n_on_time++;
            else if (diff > threshold)
                n_early++;
            else
                n_dropped++;
        }
    }
    fclose(fp);

    printf("SYNC: packets=%ld audio=%ld video=%ld on_time=%ld early=%ld dropped=%ld threshold_ms=%ld\n",
           n_packets, n_audio, n_video, n_on_time, n_early, n_dropped, threshold);
    printf("SYNC: audio_master=1 first_pts_ms=%ld last_pts_ms=%ld\n",
           first_pts, last_pts);

    return 0;
}
