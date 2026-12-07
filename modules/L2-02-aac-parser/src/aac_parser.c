/*
 * aac_parser.c —— ADTS 封装 AAC 音频码流解析工具（ADTS 头部解构）
 *
 * 素材依据：article/023（视音频数据处理：AAC 音频码流解析）
 *
 * 功能：
 *   扫描 ADTS 帧同步字（syncword 12 bit = 0xFFF），逐帧解析 ADTS 头部字段：
 *   MPEG 版本、layer、protection_absent(CRC)、profile(→ 音频对象类型)、
 *   sampling_frequency_index(→ 采样率查表)、channel_configuration、
 *   frame_length、number_of_raw_data_blocks_in_frame；
 *   统计帧数、总采样数（每帧 1024*(raw_data_blocks+1)）与时长。
 *
 * 用法：
 *   aac_parser <input.aac>
 *
 * 退出码：
 *   0  成功解析到至少一个 ADTS 帧
 *   1  参数/文件错误
 *   2  未发现 ADTS 同步字（输入不是 ADTS 无头裸流）
 *
 * 说明：
 *   本工具在 L1-09「ADTS vs ASC」认知之上做“字段级”解析，回答
 *   “这段 AAC 裸流的 profile / 采样率 / 声道数 / 时长到底是多少”，
 *   不依赖容器与外部库。
 */
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

static const char *profile_name(int p)
{
    switch (p) {
        case 0:  return "Main";
        case 1:  return "LC";
        case 2:  return "SSR";
        case 3:  return "LTP";
        default: return "Unknown";
    }
}

/* 采样率索引 -> Hz；13/14 保留，15 需从显式位置读取（本工具不处理） */
static int sample_rate_of(int index)
{
    static const int tbl[13] = {
        96000, 88200, 64000, 48000, 44100, 32000, 24000,
        22050, 16000, 12000, 11025, 8000,  7350
    };
    if (index >= 0 && index < 13) return tbl[index];
    return 0;
}

int main(int argc, char **argv)
{
    if (argc != 2) {
        fprintf(stderr, "usage: aac_parser <input.aac>\n");
        return 1;
    }

    FILE *fp = fopen(argv[1], "rb");
    if (!fp) { fprintf(stderr, "open failed: %s\n", argv[1]); return 1; }
    if (fseek(fp, 0, SEEK_END) != 0) { fclose(fp); return 1; }
    long size = ftell(fp);
    if (fseek(fp, 0, SEEK_SET) != 0) { fclose(fp); return 1; }
    if (size <= 0) {
        fprintf(stderr, "empty file: %s\n", argv[1]);
        fclose(fp);
        return 1;
    }

    unsigned char *buf = (unsigned char *)malloc((size_t)size);
    if (!buf) { fprintf(stderr, "out of memory\n"); fclose(fp); return 1; }
    if (fread(buf, 1, (size_t)size, fp) != (size_t)size) {
        fprintf(stderr, "read failed: %s\n", argv[1]);
        free(buf);
        fclose(fp);
        return 1;
    }
    fclose(fp);

    long pos = 0;
    long frames = 0;
    long long total_samples = 0;
    long sync_errors = 0;

    int have_first = 0;
    int first_profile = 0, first_sf = 0, first_ch = 0;
    long first_frame_len = 0;

    while (pos + 7 <= size) {
        /* 同步字：12 bit 全 1 —— 首字节 0xFF 且次字节高 4 位为 0xF */
        if (buf[pos] != 0xFF || (buf[pos + 1] & 0xF0) != 0xF0) {
            pos++;
            sync_errors++;
            continue;
        }

        int mpeg1             = (buf[pos + 1] >> 3) & 1; /* 0=MPEG-4, 1=MPEG-2 */
        int layer             = (buf[pos + 1] >> 1) & 3; /* 恒为 0 */
        int protection_absent =  buf[pos + 1]       & 1; /* 1=无 CRC */
        int profile           = (buf[pos + 2] >> 6) & 3;
        int sf_index          = (buf[pos + 2] >> 2) & 0xF;
        int channel_config    = ((buf[pos + 2] & 0x01) << 2) |
                                ((buf[pos + 3] >> 6) & 0x03);
        int num_rdb           = buf[pos + 6] & 3;

        long frame_len = ((long)(buf[pos + 3] & 0x03) << 11) |
                         ((long)buf[pos + 4] << 3) |
                         ((long)(buf[pos + 5] >> 5) & 0x07);

        /* 头长 7 字节；prot 位为 0 时头部末尾再有 2 字节 CRC */
        int header_len = protection_absent ? 7 : 9;

        /* 非法帧（层非 0、帧长越界、帧长小于头长）→ 回退一格重找同步字 */
        if (layer != 0 || frame_len < header_len ||
            pos + (size_t)frame_len > (size_t)size) {
            pos++;
            sync_errors++;
            continue;
        }

        if (!have_first) {
            have_first = 1;
            first_profile  = profile;
            first_sf       = sf_index;
            first_ch       = channel_config;
            first_frame_len = frame_len;
        }
        (void)mpeg1; /* 版本(MPEG-2/4)不影响时长与采样率，仅示意已解析 */

        frames++;
        total_samples += 1024LL * (num_rdb + 1);
        pos += frame_len;
    }

    if (frames == 0) {
        fprintf(stderr,
                "ERROR: no ADTS syncword (0xFFF) found in %s\n"
                "       输入可能不是 ADTS 裸流（如 MP4 内为 ASC 存储），\n"
                "       请先用 -f adts 导出 AAC ADTS 裸流。\n",
                argv[1]);
        free(buf);
        return 2;
    }

    int rate = sample_rate_of(first_sf);

    printf("AAC: profile=%s sample_rate=%d channels=%d frame_length=%ld (first frame)\n",
           profile_name(first_profile), rate, first_ch, first_frame_len);

    double dur = (rate > 0) ? (double)total_samples / (double)rate : 0.0;
    printf("Frames: %ld TotalSamples: %lld Duration: %.3fs\n",
           frames, total_samples, dur);
    printf("SyncErrors: %ld\n", sync_errors);

    free(buf);
    return 0;
}
