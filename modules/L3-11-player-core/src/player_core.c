/*
 * player_core.c —— L3-11 跨平台播放器内核（可测内核，零第三方依赖）
 *
 * 素材依据：article/009（音视频同步原理及实现）、article/029（音视频同步算法）。
 *
 * 定位：
 *   这是 L2-11「音视频同步播放器」的内核化 / 跨平台化升级：
 *   把播放器内核切成「与解码器、渲染后端完全解耦」的三块可复用抽象——
 *     1) 有界帧队列（ring buffer）：feed / dequeue，满时丢最旧帧（丢帧策略），
 *        空时返回「无帧」；用于在解码与渲染之间做背压与缓冲。
 *     2) 基于 PTS 的主时钟 + A/V 同步：以音频为主时钟，视频帧按 PTS 与主时钟
 *        比较，分类为 等待(早) / 准时 / 追赶(略晚) / 丢帧(太晚) 四种决策。
 *     3) 播放状态机：IDLE -> BUFFERING -> PLAYING <-> PAUSED -> EOS，含转移合法性。
 *   解码器 / 渲染器被抽象为函数指针回调（pc_backend_t），
 *   真实实现（FFmpeg 解码 + OpenGL ES 渲染）见 platform/ 下的脚手架（默认不参与构建）。
 *
 * 子命令：
 *   selftest
 *       内置确定性断言：队列吞吐 / 丢帧、同步等待与追赶逻辑、状态机转移、EOS 判定、
 *       以及「回调式解码器 + 渲染器」的解耦管线；全部通过打印 PASS。
 *   sync --fps <n> --audio-ppm <n> --video-ppm <n> --frames <n> [--threshold <ms>]
 *       打印同步决策统计（英文 ASCII 键值，如 Waited/Advanced/Dropped）。
 *
 * 退出码：
 *   0  成功
 *   1  参数 / 用法错误
 *   2  自检失败
 *
 * stdout 约定：仅输出英文 / ASCII 键值，中文只出现在本注释里。
 */
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <stdint.h>

/* ============================================================
 * 1) 基础类型
 * ============================================================ */

typedef enum {
    PC_IDLE = 0,
    PC_BUFFERING,
    PC_PLAYING,
    PC_PAUSED,
    PC_EOS
} pc_state_t;

static const char *pc_state_name(pc_state_t s)
{
    switch (s) {
    case PC_IDLE:      return "IDLE";
    case PC_BUFFERING: return "BUFFERING";
    case PC_PLAYING:   return "PLAYING";
    case PC_PAUSED:    return "PAUSED";
    case PC_EOS:       return "EOS";
    }
    return "UNKNOWN";
}

/* 一帧 / 一个包：内核只关心 pts、是否关键帧、序号 */
typedef struct {
    int64_t pts_ms;
    int     is_key;
    int     seq;
} pc_frame_t;

typedef struct {
    int64_t pts_ms;
    int     is_key;
    int     seq;
} pc_packet_t;

/* ============================================================
 * 2) 有界帧队列（ring buffer，满时丢最旧）
 * ============================================================ */

typedef struct {
    pc_frame_t *buf;
    int         cap;    /* 容量上限 */
    int         head;   /* 队首下标 */
    int         count;  /* 当前帧数 */
    long        drops;  /* 因满而丢弃的最旧帧累计数 */
} pc_queue_t;

static int pc_queue_init(pc_queue_t *q, int cap)
{
    if (cap <= 0) return -1;
    q->buf = (pc_frame_t *)malloc(sizeof(pc_frame_t) * (size_t)cap);
    if (!q->buf) return -1;
    q->cap = cap;
    q->head = 0;
    q->count = 0;
    q->drops = 0;
    return 0;
}

static void pc_queue_free(pc_queue_t *q)
{
    free(q->buf);
    q->buf = NULL;
    q->cap = 0;
    q->head = 0;
    q->count = 0;
}

static int pc_queue_count(const pc_queue_t *q) { return q->count; }
static int pc_queue_empty(const pc_queue_t *q) { return q->count == 0; }
static int pc_queue_full(const pc_queue_t *q)  { return q->count == q->cap; }

/* feed：入队。队列已满时丢最旧帧以腾位置（有界延迟策略）。
   返回 1 表示本次入队丢弃了一帧最旧帧，0 表示无丢弃。 */
static int pc_queue_push(pc_queue_t *q, pc_frame_t f)
{
    int dropped = 0;
    if (q->count == q->cap) {
        q->head = (q->head + 1) % q->cap;  /* 丢最旧：队首前移 */
        q->count--;
        q->drops++;
        dropped = 1;
    }
    int tail = (q->head + q->count) % q->cap;
    q->buf[tail] = f;
    q->count++;
    return dropped;
}

/* dequeue：出队。空时返回 0，不修改 *out。 */
static int pc_queue_pop(pc_queue_t *q, pc_frame_t *out)
{
    if (q->count == 0) return 0;
    *out = q->buf[q->head];
    q->head = (q->head + 1) % q->cap;
    q->count--;
    return 1;
}

/* ============================================================
 * 3) 解码器 / 渲染器抽象（函数指针回调，可脱离 FFmpeg/GL 独立测试）
 * ============================================================ */

typedef struct pc_backend {
    void *user;   /* 后端私有上下文 */

    /* 解码：把包解成帧。返回 0=成功；1=流结束(EOF)；<0=错误。 */
    int (*decode)(void *user, const pc_packet_t *pkt, pc_frame_t *out);

    /* 渲染：显示一帧。返回 0=成功；<0=错误。 */
    int (*render)(void *user, const pc_frame_t *f);
} pc_backend_t;

/* ============================================================
 * 4) 主时钟 + A/V 同步决策
 *
 *   以音频为主时钟。对每个视频帧计算 diff = video_pts - master_clock：
 *     diff >  threshold                     -> WAITED    （视频太早，等待音频时钟追上）
 *     -threshold <= diff <= threshold       -> ONTIME    （准时，直接显示并把主时钟推进到 pts）
 *     -catchup   <= diff <  -threshold      -> ADVANCED  （略晚，追赶：立即显示不再等待）
 *     diff <  -catchup                      -> DROPPED   （太晚，丢帧追赶）
 *   其中 catchup = 2 * threshold 为可追赶窗口上限。
 * ============================================================ */

typedef enum {
    PC_SYNC_ONTIME = 0,
    PC_SYNC_WAITED,
    PC_SYNC_ADVANCED,
    PC_SYNC_DROPPED
} pc_sync_action_t;

static pc_sync_action_t pc_sync_classify(double diff_ms, double thr_ms, double catchup_ms)
{
    if (diff_ms > thr_ms)         return PC_SYNC_WAITED;
    if (diff_ms >= -thr_ms)       return PC_SYNC_ONTIME;
    if (diff_ms >= -catchup_ms)   return PC_SYNC_ADVANCED;
    return PC_SYNC_DROPPED;
}

/* ============================================================
 * 5) 播放状态机（含转移合法性）
 * ============================================================ */

static int pc_state_can_transition(pc_state_t from, pc_state_t to)
{
    if (from == to) return 0;               /* 同态不算转移 */
    switch (from) {
    case PC_IDLE:      return (to == PC_BUFFERING);
    case PC_BUFFERING: return (to == PC_PLAYING || to == PC_EOS || to == PC_IDLE);
    case PC_PLAYING:   return (to == PC_PAUSED || to == PC_EOS || to == PC_BUFFERING);
    case PC_PAUSED:    return (to == PC_PLAYING || to == PC_EOS || to == PC_IDLE);
    case PC_EOS:       return (to == PC_IDLE);           /* 结束仅允许复位重播 */
    }
    return 0;
}

/* ============================================================
 * 6) selftest —— 内置确定性断言
 * ============================================================ */

/* 用于“回调式管线”演示的桩后端：产出 total 帧，全部渲染 */
typedef struct {
    int produced;
    int total;
    int rendered;
} stub_ctx_t;

static int stub_decode(void *user, const pc_packet_t *pkt, pc_frame_t *out)
{
    stub_ctx_t *c = (stub_ctx_t *)user;
    (void)pkt;
    if (c->produced >= c->total) return 1;          /* EOF */
    out->pts_ms = (int64_t)c->produced * 40;        /* 标称 25fps */
    out->is_key = (c->produced == 0);
    out->seq    = c->produced;
    c->produced++;
    return 0;
}

static int stub_render(void *user, const pc_frame_t *f)
{
    stub_ctx_t *c = (stub_ctx_t *)user;
    (void)f;
    c->rendered++;
    return 0;
}

static int selftest_queue(void)
{
    pc_queue_t q;
    if (pc_queue_init(&q, 3) != 0) return 0;

    /* 入队 5 帧到容量 3 的队列：应丢 2 帧最旧，最后留下 seq=2,3,4 */
    for (int i = 0; i < 5; i++) {
        pc_frame_t f = { (int64_t)i * 40, i == 0, i };
        pc_queue_push(&q, f);
    }
    int ok = 1;
    ok &= (pc_queue_count(&q) == 3);
    ok &= (pc_queue_full(&q) == 1);   /* 已填满 */
    ok &= (q.drops == 2);

    /* 空队列出队应失败 */
    pc_queue_t empty;
    ok &= (pc_queue_init(&empty, 2) == 0);
    pc_frame_t tmp;
    ok &= (pc_queue_pop(&empty, &tmp) == 0);
    pc_queue_free(&empty);

    /* 顺序与内容：应为 seq 2,3,4 */
    for (int expect = 2; expect <= 4; expect++) {
        pc_frame_t got;
        if (pc_queue_pop(&q, &got) != 1) { ok = 0; break; }
        if (got.seq != expect) ok = 0;
    }
    ok &= (pc_queue_empty(&q) == 1);
    ok &= (pc_queue_pop(&q, &tmp) == 0);   /* 排空后出队失败 */

    pc_queue_free(&q);
    return ok;
}

static int selftest_sync(void)
{
    const double thr = 40.0, catchup = 80.0;
    int ok = 1;
    ok &= (pc_sync_classify( 60.0, thr, catchup) == PC_SYNC_WAITED);
    ok &= (pc_sync_classify(  0.0, thr, catchup) == PC_SYNC_ONTIME);
    ok &= (pc_sync_classify( 39.0, thr, catchup) == PC_SYNC_ONTIME);
    ok &= (pc_sync_classify(-60.0, thr, catchup) == PC_SYNC_ADVANCED);
    ok &= (pc_sync_classify(-200.0, thr, catchup) == PC_SYNC_DROPPED);
    return ok;
}

static int selftest_state(void)
{
    int ok = 1;
    ok &= (strcmp(pc_state_name(PC_EOS), "EOS") == 0);       /* 状态名可读 */
    ok &=  pc_state_can_transition(PC_IDLE, PC_BUFFERING);
    ok &= !pc_state_can_transition(PC_IDLE, PC_PLAYING);     /* 非法：必须先缓冲 */
    ok &=  pc_state_can_transition(PC_BUFFERING, PC_PLAYING);
    ok &=  pc_state_can_transition(PC_PLAYING, PC_PAUSED);
    ok &=  pc_state_can_transition(PC_PAUSED, PC_PLAYING);
    ok &=  pc_state_can_transition(PC_PLAYING, PC_EOS);
    ok &= !pc_state_can_transition(PC_EOS, PC_PLAYING);      /* 非法：EOS 不能再回 PLAYING */
    ok &=  pc_state_can_transition(PC_EOS, PC_IDLE);         /* 允许复位重播 */
    ok &= !pc_state_can_transition(PC_PLAYING, PC_PLAYING);  /* 非法：同态 */
    return ok;
}

static int selftest_pipeline(void)
{
    /* 用回调式桩解码器 / 渲染器跑一条“解码 -> 有界队列 -> 渲染 -> EOS”的管线，
       验证内核可脱离 FFmpeg / OpenGL 独立工作。 */
    pc_queue_t q;
    if (pc_queue_init(&q, 4) != 0) return 0;

    stub_ctx_t ctx = { 0, 10, 0 };
    pc_backend_t be;
    be.user = &ctx;
    be.decode = stub_decode;
    be.render = stub_render;

    pc_state_t st = PC_IDLE;
    if (!pc_state_can_transition(st, PC_BUFFERING)) { pc_queue_free(&q); return 0; }
    st = PC_BUFFERING;
    if (!pc_state_can_transition(st, PC_PLAYING)) { pc_queue_free(&q); return 0; }
    st = PC_PLAYING;

    pc_packet_t pkt = { 0, 0, 0 };
    int eof = 0;
    int guard = 0;
    while (st != PC_EOS && guard++ < 1000) {
        if (!eof) {
            pc_frame_t f;
            int rc = be.decode(be.user, &pkt, &f);
            if (rc == 0) {
                pc_queue_push(&q, f);
            } else {
                eof = 1;
            }
        }
        pc_frame_t disp;
        if (pc_queue_pop(&q, &disp)) {
            be.render(be.user, &disp);
        } else if (eof) {
            if (pc_state_can_transition(st, PC_EOS)) st = PC_EOS;   /* EOS 判定：源结束且队列排空 */
        }
    }

    int ok = (st == PC_EOS) && (ctx.rendered == 10) && (q.drops == 0);
    pc_queue_free(&q);
    return ok;
}

static int cmd_selftest(void)
{
    struct {
        const char *name;
        int (*fn)(void);
    } tests[] = {
        { "queue",    selftest_queue },
        { "sync",     selftest_sync },
        { "state",    selftest_state },
        { "pipeline", selftest_pipeline },
    };
    size_t n = sizeof(tests) / sizeof(tests[0]);
    int all = 1;
    for (size_t i = 0; i < n; i++) {
        int pass = tests[i].fn();
        printf("%s: %s\n", tests[i].name, pass ? "PASS" : "FAIL");
        all &= pass;
    }
    if (all) {
        printf("PASS\n");
        return 0;
    }
    return 2;
}

/* ============================================================
 * 7) sync 子命令 —— 确定性同步决策统计
 * ============================================================ */

/* 在 argv 中查找 --key（支持 "--key value" 与 "--key=value" 两种写法） */
static const char *opt_get(int argc, char **argv, const char *key)
{
    size_t kl = strlen(key);
    for (int i = 1; i < argc; i++) {
        if (strncmp(argv[i], key, kl) != 0) continue;
        if (argv[i][kl] == '=') return argv[i] + kl + 1;
        if (argv[i][kl] == '\0' && i + 1 < argc) return argv[i + 1];
    }
    return NULL;
}

static int opt_int(int argc, char **argv, const char *key, long dflt, long *out)
{
    const char *s = opt_get(argc, argv, key);
    if (!s) { *out = dflt; return 0; }
    char *end = NULL;
    long v = strtol(s, &end, 10);
    if (end == s || *end != '\0') return -1;
    *out = v;
    return 0;
}

static int cmd_sync(int argc, char **argv)
{
    long fps = 0, audio_ppm = 0, video_ppm = 0, frames = 0, thr_ms = 40;
    if (opt_int(argc, argv, "--fps",       0, &fps)       != 0 || fps <= 0) return -1;
    if (opt_int(argc, argv, "--audio-ppm", 0, &audio_ppm) != 0) return -1;
    if (opt_int(argc, argv, "--video-ppm", 0, &video_ppm) != 0) return -1;
    if (opt_int(argc, argv, "--frames",    0, &frames)    != 0 || frames < 0) return -1;
    if (opt_int(argc, argv, "--threshold", 40, &thr_ms)   != 0 || thr_ms <= 0) return -1;

    const double fi          = 1000.0 / (double)fps;   /* 标称帧间隔 ms */
    const double audio_rate  = 1.0 + (double)audio_ppm / 1e6;
    const double video_rate  = 1.0 + (double)video_ppm / 1e6;
    const double thr         = (double)thr_ms;
    const double catchup     = 2.0 * thr;

    long ontime = 0, waited = 0, advanced = 0, dropped = 0;
    double wait_ms = 0.0;
    double real = 0.0;   /* 墙钟（真实播放）时间 ms */
    double mc   = 0.0;   /* 主时钟 ms（由音频时钟折算） */

    for (long i = 0; i < frames; i++) {
        double vp   = (double)i * fi * video_rate;   /* 视频帧 PTS */
        double diff = vp - mc;

        switch (pc_sync_classify(diff, thr, catchup)) {
        case PC_SYNC_WAITED:
            waited++;
            wait_ms += diff;
            real += diff / audio_rate;               /* 等待：让主时钟追上 vp */
            mc = vp;
            break;
        case PC_SYNC_ONTIME:   ontime++;   break;
        case PC_SYNC_ADVANCED: advanced++; break;    /* 略晚：立即显示，不等待 */
        case PC_SYNC_DROPPED:  dropped++;  break;    /* 太晚：丢帧 */
        }

        real += fi;                                  /* 每帧占用一个标称帧间隔的墙钟 */
        mc = real * audio_rate;
    }

    printf("sync: fps=%ld audio_ppm=%ld video_ppm=%ld frames=%ld threshold_ms=%ld catchup_ms=%ld\n",
           fps, audio_ppm, video_ppm, frames, thr_ms, (long)catchup);
    printf("Frames: %ld\n", frames);
    printf("OnTime: %ld\n", ontime);
    printf("Waited: %ld\n", waited);
    printf("Advanced: %ld\n", advanced);
    printf("Dropped: %ld\n", dropped);
    printf("WaitMs: %.1f\n", wait_ms);
    printf("FinalClockMs: %.1f\n", mc);
    return 0;
}

/* ============================================================
 * 入口
 * ============================================================ */

static int usage(void)
{
    fprintf(stderr,
        "usage:\n"
        "  player_core selftest\n"
        "  player_core sync --fps <n> --audio-ppm <n> --video-ppm <n> --frames <n> "
        "[--threshold <ms>]\n");
    return 1;
}

int main(int argc, char **argv)
{
    if (argc < 2) return usage();
    if (strcmp(argv[1], "selftest") == 0) return cmd_selftest();
    if (strcmp(argv[1], "sync") == 0) {
        int rc = cmd_sync(argc, argv);
        if (rc != 0) {
            fprintf(stderr, "error: sync 参数非法（需 --fps/--audio-ppm/--video-ppm/--frames）\n");
            return 1;
        }
        return 0;
    }
    return usage();
}
