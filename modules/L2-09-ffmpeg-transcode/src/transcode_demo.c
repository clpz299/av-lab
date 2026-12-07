/*
 * transcode_demo.c —— L2-09 FFmpeg API 全链路（demux -> decode -> encode -> mux）
 *
 * 素材依据：article/（FFmpeg 编解码与 API 系列）、av-lab L1-06/L1-07/L1-09
 *
 * 功能：
 *   用 FFmpeg 现代 API（avcodec_send_packet / avcodec_receive_frame 等）完成一次
 *   真正意义上的“全链路转码”：
 *     avformat_open_input  demux
 *       -> decode（libavcodec 解码器）
 *       -> encode（libavcodec 编码器，音视频各自转码）
 *       -> av_interleaved_write_frame  mux 到输出文件
 *
 *   与命令行 `ffmpeg -i in.mp4 -c:v ... -c:a ... out.mp4` 等价，但每一步都显式可控，
 *   是理解 FFmpeg 内部流水线的最佳落点，也是后续 L2-10（AVFilter）、L2-11（同步播放）
 *   的内核基础。
 *
 * 用法：
 *   transcode_demo <input> <output>
 *   例：transcode_demo in.mp4 out.mp4
 *
 * 退出码：
 *   0  成功
 *   1  参数/环境错误（找不到流、打不开编解码器等）
 *   2  FFmpeg 运行时错误（读帧/写帧/编码失败）
 *
 * 环境依赖：
 *   需要 FFmpeg 开发库（libavformat/libavcodec/libavutil/libswscale/libswresample）
 *   的头文件与导入库。本仓库便携工具链为静态 GPL 发行包，不含开发头/导入库，
 *   故本模块默认不参与编译与测试；配置好开发库后由 CMake 自动启用。
 *   详见本目录 README.md。
 */
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include <libavformat/avformat.h>
#include <libavcodec/avcodec.h>
#include <libavutil/avutil.h>
#include <libavutil/opt.h>
#include <libavutil/imgutils.h>
#include <libswscale/swscale.h>

static int g_fail = 0;

static void die(const char *msg)
{
    fprintf(stderr, "[transcode_demo] ERROR: %s\n", msg);
}

/* 打开解码器：从输入流参数构造解码上下文 */
static int open_decoder(AVFormatContext *ifmt, int stream_index,
                        AVCodecContext **out_dec)
{
    AVStream *st = ifmt->streams[stream_index];
    const AVCodec *codec = avcodec_find_decoder(st->codecpar->codec_id);
    if (!codec) {
        die("decoder not found");
        return -1;
    }
    AVCodecContext *dec = avcodec_alloc_context3(codec);
    if (!dec) {
        die("avcodec_alloc_context3(decoder) failed");
        return -1;
    }
    if (avcodec_parameters_to_context(dec, st->codecpar) < 0) {
        die("avcodec_parameters_to_context(decoder) failed");
        avcodec_free_context(&dec);
        return -1;
    }
    dec->pkt_timebase = st->time_base;
    if (avcodec_open2(dec, codec, NULL) < 0) {
        die("avcodec_open2(decoder) failed");
        avcodec_free_context(&dec);
        return -1;
    }
    *out_dec = dec;
    return 0;
}

/*
 * 打开编码器：默认选用与源同族的编码器（H.264 -> libx264，AAC -> aac），
 * 仅演示“显式重编码”的骨架；真实项目中可在此替换为任意目标编解码参数。
 */
static int open_encoder(AVFormatContext *ofmt, AVCodecContext *dec,
                        AVCodecContext **out_enc, AVStream **out_st)
{
    AVCodecID enc_id = dec->codec_id;
    const AVCodec *enc = avcodec_find_encoder(enc_id);
    if (!enc) {
        die("encoder not found for source codec");
        return -1;
    }
    AVCodecContext *c = avcodec_alloc_context3(enc);
    if (!c) {
        die("avcodec_alloc_context3(encoder) failed");
        return -1;
    }

    /* 音视频分别拷贝关键参数 */
    if (dec->codec_type == AVMEDIA_TYPE_VIDEO) {
        c->width      = dec->width;
        c->height     = dec->height;
        c->pix_fmt    = dec->pix_fmt;
        c->time_base  = dec->time_base;
        c->framerate  = dec->framerate;
        c->gop_size   = 12;
        c->max_b_frames = 2;
    } else {
        c->sample_rate    = dec->sample_rate;
        c->ch_layout      = dec->ch_layout;
        c->sample_fmt     = dec->sample_fmt;
        c->time_base      = dec->time_base;
    }

    if (ofmt->oformat->flags & AVFMT_GLOBALHEADER)
        c->flags |= AV_CODEC_FLAG_GLOBAL_HEADER;

    if (avcodec_open2(c, enc, NULL) < 0) {
        die("avcodec_open2(encoder) failed");
        avcodec_free_context(&c);
        return -1;
    }

    AVStream *st = avformat_new_stream(ofmt, NULL);
    if (!st) {
        die("avformat_new_stream failed");
        avcodec_free_context(&c);
        return -1;
    }
    if (avcodec_parameters_from_context(st->codecpar, c) < 0) {
        die("avcodec_parameters_from_context failed");
        avcodec_free_context(&c);
        return -1;
    }
    st->time_base = c->time_base;

    *out_enc = c;
    *out_st  = st;
    return 0;
}

/* 解码一帧并立刻送入编码器，再取出编码包写入输出 */
static int transcode_frame(AVCodecContext *dec, AVCodecContext *enc,
                           AVStream *in_st, AVStream *out_st,
                           AVFormatContext *ofmt, AVPacket *pkt)
{
    int ret = avcodec_send_packet(dec, pkt);
    if (ret < 0) {
        die("avcodec_send_packet failed");
        return -1;
    }

    AVFrame *frame = av_frame_alloc();
    if (!frame) { die("av_frame_alloc failed"); return -1; }

    while ((ret = avcodec_receive_frame(dec, frame)) == 0) {
        if ((ret = avcodec_send_frame(enc, frame)) < 0) {
            die("avcodec_send_frame failed");
            av_frame_free(&frame);
            return -1;
        }
        AVPacket *out_pkt = av_packet_alloc();
        if (!out_pkt) { die("av_packet_alloc failed"); av_frame_free(&frame); return -1; }

        while ((ret = avcodec_receive_packet(enc, out_pkt)) == 0) {
            av_packet_rescale_ts(out_pkt, enc->time_base, out_st->time_base);
            out_pkt->stream_index = out_st->index;
            if ((ret = av_interleaved_write_frame(ofmt, out_pkt)) < 0) {
                die("av_interleaved_write_frame failed");
                av_packet_free(&out_pkt);
                av_frame_free(&frame);
                return -1;
            }
        }
        av_packet_free(&out_pkt);
        if (ret != AVERROR(EAGAIN) && ret != AVERROR_EOF) {
            av_frame_free(&frame);
            return -1;
        }
        av_frame_unref(frame);
    }
    av_frame_free(&frame);

    if (ret != AVERROR(EAGAIN) && ret != AVERROR_EOF) {
        die("avcodec_receive_frame failed");
        return -1;
    }
    return 0;
}

int main(int argc, char **argv)
{
    if (argc != 3) {
        fprintf(stderr, "usage: transcode_demo <input> <output>\n");
        return 1;
    }
    const char *in_path  = argv[1];
    const char *out_path = argv[2];

    AVFormatContext *ifmt = NULL;
    if (avformat_open_input(&ifmt, in_path, NULL, NULL) < 0) {
        die("avformat_open_input failed");
        return 1;
    }
    if (avformat_find_stream_info(ifmt, NULL) < 0) {
        die("avformat_find_stream_info failed");
        avformat_close_input(&ifmt);
        return 1;
    }

    int v_idx = av_find_best_stream(ifmt, AVMEDIA_TYPE_VIDEO, -1, -1, NULL, 0);
    int a_idx = av_find_best_stream(ifmt, AVMEDIA_TYPE_AUDIO, -1, -1, NULL, 0);
    if (v_idx < 0 && a_idx < 0) {
        die("no audio/video stream found");
        avformat_close_input(&ifmt);
        return 1;
    }

    /* 解码器 */
    AVCodecContext *v_dec = NULL, *a_dec = NULL;
    if (v_idx >= 0 && open_decoder(ifmt, v_idx, &v_dec) < 0) {
        avformat_close_input(&ifmt);
        return 1;
    }
    if (a_idx >= 0 && open_decoder(ifmt, a_idx, &a_dec) < 0) {
        if (v_dec) avcodec_free_context(&v_dec);
        avformat_close_input(&ifmt);
        return 1;
    }

    /* 输出上下文 */
    AVFormatContext *ofmt = NULL;
    if (avformat_alloc_output_context2(&ofmt, NULL, NULL, out_path) < 0 || !ofmt) {
        die("avformat_alloc_output_context2 failed");
        goto cleanup;
    }

    /* 编码器 + 输出流 */
    AVCodecContext *v_enc = NULL, *a_enc = NULL;
    AVStream *v_ost = NULL, *a_ost = NULL;
    if (v_dec && open_encoder(ofmt, v_dec, &v_enc, &v_ost) < 0) goto cleanup;
    if (a_dec && open_encoder(ofmt, a_dec, &a_enc, &a_ost) < 0) goto cleanup;

    if (!(ofmt->oformat->flags & AVFMT_NOFILE)) {
        if (avio_open(&ofmt->pb, out_path, AVIO_FLAG_WRITE) < 0) {
            die("avio_open failed");
            goto cleanup;
        }
    }
    if (avformat_write_header(ofmt, NULL) < 0) {
        die("avformat_write_header failed");
        goto cleanup;
    }

    /* 读帧主循环 */
    AVPacket *pkt = av_packet_alloc();
    while (av_read_frame(ifmt, pkt) >= 0) {
        if (pkt->stream_index == v_idx && v_dec) {
            if (transcode_frame(v_dec, v_enc, ifmt->streams[v_idx], v_ost, ofmt, pkt) < 0) {
                av_packet_unref(pkt);
                g_fail = 2;
                break;
            }
        } else if (pkt->stream_index == a_idx && a_dec) {
            if (transcode_frame(a_dec, a_enc, ifmt->streams[a_idx], a_ost, ofmt, pkt) < 0) {
                av_packet_unref(pkt);
                g_fail = 2;
                break;
            }
        }
        av_packet_unref(pkt);
    }
    av_packet_free(&pkt);

    /* flush：送 NULL 让编解码器吐出剩余帧 */
    if (!g_fail) {
        if (v_dec) transcode_frame(v_dec, v_enc, ifmt->streams[v_idx], v_ost, ofmt, NULL);
        if (a_dec) transcode_frame(a_dec, a_enc, ifmt->streams[a_idx], a_ost, ofmt, NULL);
        av_write_trailer(ofmt);
        printf("OK: transcoded '%s' -> '%s'\n", in_path, out_path);
    }

cleanup:
    if (v_enc) avcodec_free_context(&v_enc);
    if (a_enc) avcodec_free_context(&a_enc);
    if (v_dec) avcodec_free_context(&v_dec);
    if (a_dec) avcodec_free_context(&a_dec);
    if (ofmt) {
        if (ofmt->pb) avio_closep(&ofmt->pb);
        avformat_free_context(ofmt);
    }
    avformat_close_input(&ifmt);

    return g_fail;
}
