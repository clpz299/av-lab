/*
 * h264_parser.c —— H.264 Annex-B 码流 SPS/PPS 字段级解析器
 *
 * 素材依据：article/022（H.264 视频码流解析）、article/042（H.264 分析器）
 *
 * 功能：
 *   扫描 Annex-B 起始码（00 00 01 / 00 00 00 01）分离 NALU，
 *   定位 SPS(type 7) / PPS(type 8)，
 *   用 Exp-Golomb 位读取解析 SPS：profile_idc、level_idc、chroma_format_idc、
 *   pic_width_in_mbs_minus1、pic_height_in_map_units_minus1、frame_mbs_only_flag、
 *   frame_cropping 相关偏移，并据色度格式与裁剪量计算出真实 Width/Height；
 *   若 SPS 携带 VUI timing_info，则计算 FPS，否则输出 fps=unknown。
 *
 * 用法：
 *   h264_parser <annexb.h264>
 *
 * 退出码：
 *   0  成功解析到 SPS 并输出字段
 *   1  参数/文件错误
 *   2  未发现 Annex-B 起始码，或未找到 SPS
 *
 * 说明：
 *   本工具在 L1-05 的 NALU 列表工具（h264_nalu）之上，进一步做“字段级”解析，
 *   回答“这段裸流的分辨率/帧率/profile 到底是多少”，不依赖容器与外部库。
 */
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

/* ---------------- 位读取（RBSP，按比特顺序，MSB 优先） ---------------- */
typedef struct {
    const unsigned char *data;
    size_t size;
    size_t byte_pos;
    int    bit_pos;   /* 0..7，当前字节内从高位起的位偏移 */
    int    err;
} BitReader;

static int br_read_bit(BitReader *br)
{
    if (br->byte_pos >= br->size) { br->err = 1; return 0; }
    int b = (br->data[br->byte_pos] >> (7 - br->bit_pos)) & 1;
    if (++br->bit_pos == 8) { br->bit_pos = 0; br->byte_pos++; }
    return b;
}

static unsigned br_read_bits(BitReader *br, int n)
{
    unsigned v = 0;
    for (int i = 0; i < n; i++) v = (v << 1) | (unsigned)br_read_bit(br);
    return v;
}

/* 无符号 Exp-Golomb：ue(v) */
static unsigned br_read_ue(BitReader *br)
{
    int zeros = 0;
    while (br_read_bit(br) == 0) {
        if (br->err) return 0;
        if (++zeros > 31) { br->err = 1; return 0; }
    }
    unsigned v = 0;
    for (int i = 0; i < zeros; i++) v = (v << 1) | (unsigned)br_read_bit(br);
    return ((1u << zeros) - 1u) + v;
}

/* 有符号 Exp-Golomb：se(v) */
static int br_read_se(BitReader *br)
{
    unsigned ue = br_read_ue(br);
    int k = (int)((ue + 1u) / 2u);
    return (ue & 1u) ? k : -k;
}

/* ---------------- RBSP 去 emulation-prevention（00 00 03 -> 00 00） ---------------- */
static size_t ebsp_to_rbsp(const unsigned char *src, size_t n, unsigned char *dst)
{
    size_t j = 0, zeros = 0;
    for (size_t i = 0; i < n; i++) {
        unsigned char b = src[i];
        if (zeros >= 2 && b == 0x03) { zeros = 0; continue; } /* 丢弃防竞争字节 */
        dst[j++] = b;
        if (b == 0) zeros++; else zeros = 0;
    }
    return j;
}

/* 跳过 scaling_list（只需推进比特位） */
static void skip_scaling_list(BitReader *br, int size)
{
    int last_scale = 8, next_scale = 8;
    for (int j = 0; j < size; j++) {
        if (next_scale != 0) {
            int delta = br_read_se(br);
            next_scale = (last_scale + delta + 256) % 256;
        }
        last_scale = (next_scale == 0) ? last_scale : next_scale;
    }
}

static const char *profile_name(int p)
{
    switch (p) {
        case 66:  return "Baseline";
        case 77:  return "Main";
        case 88:  return "Extended";
        case 100: return "High";
        case 110: return "High10";
        case 122: return "High422";
        case 244: return "High444";
        case 44:  return "CAVLC444";
        case 83:  return "ScalableBaseline";
        case 86:  return "ScalableHigh";
        case 118: return "MultiviewHigh";
        case 128: return "StereoHigh";
        case 138: return "MultiviewDepthHigh";
        case 139: return "EnhancedMultiviewDepthHigh";
        case 134: return "MFCHigh";
        case 135: return "MFCDepthHigh";
        default:  return "Unknown";
    }
}

typedef struct {
    int profile_idc;
    int level_idc;
    int chroma_format_idc;
    int separate_colour_plane_flag;

    int pic_width_in_mbs_minus1;
    int pic_height_in_map_units_minus1;
    int frame_mbs_only_flag;

    int      frame_cropping_flag;
    unsigned crop_left, crop_right, crop_top, crop_bottom;

    int      timing_info_present;
    unsigned num_units_in_tick;
    unsigned time_scale;
    int      fixed_frame_rate_flag;

    int width, height;      /* 计算后的显示宽高 */
    int coded_width, coded_height;
    double fps;
    int fps_known;
} Sps;

static int parse_sps(const unsigned char *rbsp, size_t n, Sps *s)
{
    BitReader br = { rbsp, n, 0, 0, 0 };
    memset(s, 0, sizeof(*s));

    s->profile_idc = (int)br_read_bits(&br, 8);
    br_read_bits(&br, 8);                          /* constraint flags + reserved */
    s->level_idc   = (int)br_read_bits(&br, 8);
    br_read_ue(&br);                               /* seq_parameter_set_id */

    s->chroma_format_idc = 1;                      /* 默认 4:2:0 */
    switch (s->profile_idc) {
        case 100: case 110: case 122: case 244: case 44:
        case 83:  case 86:  case 118: case 128: case 138:
        case 139: case 134: case 135:
            s->chroma_format_idc = (int)br_read_ue(&br);
            if (s->chroma_format_idc == 3)
                s->separate_colour_plane_flag = br_read_bit(&br);
            br_read_ue(&br);                       /* bit_depth_luma_minus8 */
            br_read_ue(&br);                       /* bit_depth_chroma_minus8 */
            br_read_bit(&br);                      /* qpprime_y_zero_transform_bypass_flag */
            if (br_read_bit(&br)) {                /* seq_scaling_matrix_present_flag */
                int cnt = (s->chroma_format_idc != 3) ? 8 : 12;
                for (int i = 0; i < cnt; i++) {
                    if (br_read_bit(&br))
                        skip_scaling_list(&br, (i < 6) ? 16 : 64);
                }
            }
            break;
        default:
            break;
    }

    br_read_ue(&br);                               /* log2_max_frame_num_minus4 */
    int poc_type = (int)br_read_ue(&br);           /* pic_order_cnt_type */
    if (poc_type == 0) {
        br_read_ue(&br);                           /* log2_max_pic_order_cnt_lsb_minus4 */
    } else if (poc_type == 1) {
        br_read_bit(&br);                          /* delta_pic_order_always_zero_flag */
        br_read_se(&br);                           /* offset_for_non_ref_pic */
        br_read_se(&br);                           /* offset_for_top_to_bottom_field */
        unsigned num = br_read_ue(&br);
        if (num > 256) { br.err = 1; }
        for (unsigned i = 0; i < num && !br.err; i++)
            br_read_se(&br);                       /* offset_for_ref_frame[i] */
    }
    br_read_ue(&br);                               /* max_num_ref_frames */
    br_read_bit(&br);                              /* gaps_in_frame_num_value_allowed_flag */

    s->pic_width_in_mbs_minus1         = (int)br_read_ue(&br);
    s->pic_height_in_map_units_minus1  = (int)br_read_ue(&br);
    s->frame_mbs_only_flag             = br_read_bit(&br);
    if (!s->frame_mbs_only_flag)
        br_read_bit(&br);                          /* mb_adaptive_frame_field_flag */
    br_read_bit(&br);                              /* direct_8x8_inference_flag */

    s->frame_cropping_flag = br_read_bit(&br);
    if (s->frame_cropping_flag) {
        s->crop_left   = br_read_ue(&br);
        s->crop_right  = br_read_ue(&br);
        s->crop_top    = br_read_ue(&br);
        s->crop_bottom = br_read_ue(&br);
    }

    if (br_read_bit(&br)) {                         /* vui_parameters_present_flag */
        if (br_read_bit(&br)) {                     /* aspect_ratio_info_present_flag */
            unsigned idc = br_read_bits(&br, 8);    /* aspect_ratio_idc */
            if (idc == 255) { br_read_bits(&br, 16); br_read_bits(&br, 16); }
        }
        if (br_read_bit(&br))                       /* overscan_info_present_flag */
            br_read_bit(&br);
        if (br_read_bit(&br)) {                     /* video_signal_type_present_flag */
            br_read_bits(&br, 3);                   /* video_format */
            br_read_bit(&br);                       /* video_full_range_flag */
            if (br_read_bit(&br)) {                 /* colour_description_present_flag */
                br_read_bits(&br, 8);
                br_read_bits(&br, 8);
                br_read_bits(&br, 8);
            }
        }
        if (br_read_bit(&br)) {                     /* chroma_loc_info_present_flag */
            br_read_ue(&br);
            br_read_ue(&br);
        }
        if (br_read_bit(&br)) {                     /* timing_info_present_flag */
            s->timing_info_present  = 1;
            s->num_units_in_tick    = br_read_bits(&br, 32);
            s->time_scale           = br_read_bits(&br, 32);
            s->fixed_frame_rate_flag = br_read_bit(&br);
        }
    }

    if (br.err) return 0;

    /* 计算宽高：按色度格式与 frame_mbs_only 决定裁剪单位 */
    int sub_w = 1, sub_h = 1;
    switch (s->chroma_format_idc) {
        case 1: sub_w = 2; sub_h = 2; break;   /* 4:2:0 */
        case 2: sub_w = 2; sub_h = 1; break;   /* 4:2:2 */
        default: break;                        /* 0=mono, 3=4:4:4 */
    }

    s->coded_width  = (s->pic_width_in_mbs_minus1 + 1) * 16;
    s->coded_height = (2 - s->frame_mbs_only_flag) *
                      (s->pic_height_in_map_units_minus1 + 1) * 16;

    int crop_unit_x, crop_unit_y;
    if (s->chroma_format_idc == 0 || s->separate_colour_plane_flag) {
        crop_unit_x = 1;
        crop_unit_y = 2 - s->frame_mbs_only_flag;
    } else {
        crop_unit_x = sub_w;
        crop_unit_y = sub_h * (2 - s->frame_mbs_only_flag);
    }

    s->width  = s->coded_width;
    s->height = s->coded_height;
    if (s->frame_cropping_flag) {
        s->width  -= crop_unit_x * (int)(s->crop_left + s->crop_right);
        s->height -= crop_unit_y * (int)(s->crop_top + s->crop_bottom);
    }

    if (s->timing_info_present && s->num_units_in_tick > 0) {
        s->fps = (double)s->time_scale / (2.0 * (double)s->num_units_in_tick);
        s->fps_known = 1;
    }
    return 1;
}

static int parse_pps_ids(const unsigned char *rbsp, size_t n, int *pps_id, int *sps_id)
{
    BitReader br = { rbsp, n, 0, 0, 0 };
    *pps_id = (int)br_read_ue(&br);
    *sps_id = (int)br_read_ue(&br);
    return !br.err;
}

int main(int argc, char **argv)
{
    if (argc != 2) {
        fprintf(stderr, "usage: h264_parser <annexb.h264>\n");
        return 1;
    }

    FILE *fp = fopen(argv[1], "rb");
    if (!fp) { fprintf(stderr, "open failed: %s\n", argv[1]); return 1; }
    if (fseek(fp, 0, SEEK_END) != 0) { fclose(fp); return 1; }
    long size = ftell(fp);
    if (size <= 0) {
        fprintf(stderr, "empty file: %s\n", argv[1]);
        fclose(fp);
        return 1;
    }
    if (fseek(fp, 0, SEEK_SET) != 0) { fclose(fp); return 1; }

    unsigned char *buf = (unsigned char *)malloc((size_t)size);
    if (!buf) { fprintf(stderr, "out of memory\n"); fclose(fp); return 1; }
    if (fread(buf, 1, (size_t)size, fp) != (size_t)size) {
        fprintf(stderr, "read failed: %s\n", argv[1]);
        free(buf); fclose(fp);
        return 1;
    }
    fclose(fp);

    /* 1) 扫描起始码（与 h264_nalu 相同策略） */
    long *sc = (long *)malloc(sizeof(long) * ((size_t)size / 3 + 2));
    if (!sc) { fprintf(stderr, "out of memory\n"); free(buf); return 1; }
    long nsc = 0;
    for (long i = 2; i < size; i++) {
        if (buf[i] == 1 && buf[i - 1] == 0 && buf[i - 2] == 0)
            sc[nsc++] = i;
    }
    if (nsc == 0) {
        fprintf(stderr,
                "ERROR: no Annex-B start code found in %s\n"
                "       输入可能是 AVCC/长度前缀格式，请先用 -bsf:v h264_mp4toannexb 转换。\n",
                argv[1]);
        free(sc); free(buf);
        return 2;
    }

    /* 2) 遍历 NALU，定位首个 SPS / PPS */
    const unsigned char *sps_payload = NULL; size_t sps_len = 0;
    const unsigned char *pps_payload = NULL; size_t pps_len = 0;
    long nalu_total = 0, n_sps = 0, n_pps = 0, n_idr = 0;

    for (long k = 0; k < nsc; k++) {
        long start = sc[k] + 1;
        long end   = (k + 1 < nsc) ? (sc[k + 1] - 2) : size;
        while (end > start && buf[end - 1] == 0) end--;   /* 去尾部 trailing zero */
        if (end <= start) continue;

        nalu_total++;
        int type = buf[start] & 0x1f;
        if (type == 7) { n_sps++; if (!sps_payload) { sps_payload = buf + start + 1; sps_len = (size_t)(end - start - 1); } }
        else if (type == 8) { n_pps++; if (!pps_payload) { pps_payload = buf + start + 1; pps_len = (size_t)(end - start - 1); } }
        else if (type == 5) n_idr++;
    }

    if (!sps_payload) {
        fprintf(stderr, "ERROR: no SPS (nal_unit_type=7) found in %s\n", argv[1]);
        free(sc); free(buf);
        return 2;
    }

    /* 3) 去竞争字节后解析 SPS */
    unsigned char *rbsp = (unsigned char *)malloc(sps_len + 1);
    if (!rbsp) { fprintf(stderr, "out of memory\n"); free(sc); free(buf); return 1; }
    size_t rbsp_len = ebsp_to_rbsp(sps_payload, sps_len, rbsp);

    Sps s;
    if (!parse_sps(rbsp, rbsp_len, &s)) {
        fprintf(stderr, "ERROR: failed to parse SPS\n");
        free(rbsp); free(sc); free(buf);
        return 2;
    }
    free(rbsp);

    /* 4) 输出：SPS 主行（英文键，便于脚本匹配）*/
    if (s.fps_known)
        printf("SPS: profile=%s(%d) level=%d width=%d height=%d fps=%.2f\n",
               profile_name(s.profile_idc), s.profile_idc, s.level_idc,
               s.width, s.height, s.fps);
    else
        printf("SPS: profile=%s(%d) level=%d width=%d height=%d fps=unknown\n",
               profile_name(s.profile_idc), s.profile_idc, s.level_idc,
               s.width, s.height);

    printf("Level: %d.%d\n", s.level_idc / 10, s.level_idc % 10);
    printf("Chroma: %d (%s)\n", s.chroma_format_idc,
           s.chroma_format_idc == 0 ? "mono" :
           s.chroma_format_idc == 1 ? "4:2:0" :
           s.chroma_format_idc == 2 ? "4:2:2" : "4:4:4");
    printf("Coded size: %dx%d\n", s.coded_width, s.coded_height);
    printf("Frame-Cropping: flag=%d left=%u right=%u top=%u bottom=%u\n",
           s.frame_cropping_flag, s.crop_left, s.crop_right,
           s.crop_top, s.crop_bottom);
    if (s.timing_info_present)
        printf("Timing: fixed_frame_rate=%d num_units_in_tick=%u time_scale=%u\n",
               s.fixed_frame_rate_flag, s.num_units_in_tick, s.time_scale);

    /* 5) PPS（存在才打印） */
    if (pps_payload) {
        rbsp = (unsigned char *)malloc(pps_len + 1);
        if (!rbsp) { free(sc); free(buf); return 1; }
        rbsp_len = ebsp_to_rbsp(pps_payload, pps_len, rbsp);
        int pps_id = -1, sps_id = -1;
        if (parse_pps_ids(rbsp, rbsp_len, &pps_id, &sps_id))
            printf("PPS: id=%d sps_id=%d\n", pps_id, sps_id);
        free(rbsp);
    }

    printf("Total NALUs: %ld\n", nalu_total);
    printf("SPS=%ld PPS=%ld IDR=%ld\n", n_sps, n_pps, n_idr);

    free(sc);
    free(buf);
    return 0;
}
