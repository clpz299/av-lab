/*
 * hevc_parser.c —— HEVC/H.265 Annex-B 码流分析器（NAL 拆分 + SPS 字段级解析）
 *
 * 素材依据：L2-01（H.264 码流解析）；本模块把同一套“起始码拆分 + 位流解析”思路
 *           迁移到 HEVC，并处理 H.265 相对 H.264 的关键差异。
 *
 * 功能：
 *   1) 扫描 Annex-B 起始码（00 00 01 / 00 00 00 01）分离 NAL 单元；
 *   2) 读 2 字节 NAL 头，解析 nal_unit_type 并给出类型名
 *      （VPS(32)/SPS(33)/PPS(34)/IDR_W_RADL(19)/IDR_N_LP(20)/TRAIL_R(1) 等）；
 *   3) 定位首个 SPS，用 Exp-Golomb 位读取解析：
 *      sps_video_parameter_set_id、sps_max_sub_layers_minus1、
 *      profile_tier_level(general_profile_idc/tier/level_idc)、
 *      chroma_format_idc、pic_width/height_in_luma_samples、
 *      conformance_window 偏移、log2_min_luma_coding_block_size_minus3 与
 *      log2_diff_max_min_luma_coding_block_size；
 *      据 conformance window 与色度采样反算出真实显示宽高，并给出 CTU/log2 尺寸。
 *
 * 用法：
 *   hevc_parser info  <file.h265>   打印 NAL 统计与 SPS 宽高/CTU（英文键值）
 *   hevc_parser nal   <file.h265>   逐 NAL 列出类型名与长度
 *   hevc_parser check <file.h265>   自检：VPS/SPS/PPS 存在且宽高有效
 *
 * 退出码：
 *   0  成功（info/nal 正常；check 通过）
 *   1  参数/文件错误
 *   2  未发现起始码、未找到 SPS，或 check 失败
 *
 * 说明：
 *   本工具不依赖容器与任何第三方库，直接回答“这段 HEVC 裸流的 NAL 构成、
 *   分辨率与 CTU 尺寸是多少”。stdout 仅输出 ASCII 键值，便于脚本断言。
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

/* 读 n<=32 位并按 MSB 优先拼成无符号值 */
static unsigned br_read_bits(BitReader *br, int n)
{
    unsigned v = 0;
    for (int i = 0; i < n; i++) v = (v << 1) | (unsigned)br_read_bit(br);
    return v;
}

/* 跳过 n 位（不累加值，避免超过 32 位时移位溢出；用于 profile_tier_level 的定长区） */
static void br_skip_bits(BitReader *br, int n)
{
    for (int i = 0; i < n && !br->err; i++) (void)br_read_bit(br);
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

/* ---------------- NAL 类型名 ---------------- */
static const char *nal_type_name(int t)
{
    switch (t) {
        case 0:  return "TRAIL_N";
        case 1:  return "TRAIL_R";
        case 2:  return "TSA_N";
        case 3:  return "TSA_R";
        case 4:  return "STSA_N";
        case 5:  return "STSA_R";
        case 6:  return "RADL_N";
        case 7:  return "RADL_R";
        case 8:  return "RASL_N";
        case 9:  return "RASL_R";
        case 16: return "BLA_W_LP";
        case 17: return "BLA_W_RADL";
        case 18: return "BLA_N_LP";
        case 19: return "IDR_W_RADL";
        case 20: return "IDR_N_LP";
        case 21: return "CRA_NUT";
        case 32: return "VPS_NUT";
        case 33: return "SPS_NUT";
        case 34: return "PPS_NUT";
        case 35: return "AUD_NUT";
        case 36: return "EOS_NUT";
        case 37: return "EOB_NUT";
        case 38: return "FD_NUT";
        case 39: return "PREFIX_SEI_NUT";
        case 40: return "SUFFIX_SEI_NUT";
        default: return "UNKNOWN";
    }
}

static const char *profile_name(int p)
{
    switch (p) {
        case 1: return "Main";
        case 2: return "Main10";
        case 3: return "MainStillPicture";
        case 4: return "RangeExtensions";
        case 5: return "HighThroughput";
        case 9: return "ScreenContentCoding";
        default: return "Unknown";
    }
}

/* ---------------- SPS 结构 ---------------- */
typedef struct {
    int profile_space;
    int tier_flag;
    int profile_idc;
    int level_idc;

    int      chroma_format_idc;
    int      separate_colour_plane_flag;
    unsigned pic_width_in_luma_samples;
    unsigned pic_height_in_luma_samples;

    int      conf_win_flag;
    unsigned conf_win_left, conf_win_right, conf_win_top, conf_win_bottom;

    int log2_min_luma_coding_block_size;
    int log2_diff_max_min_luma_coding_block_size;
    int log2_ctb_size;
    int ctb_size;

    unsigned sps_id;
    int width, height;   /* 反算后的显示宽高 */
} HevcSps;

static int parse_sps(const unsigned char *rbsp, size_t n, HevcSps *s)
{
    BitReader br = { rbsp, n, 0, 0, 0 };
    memset(s, 0, sizeof(*s));

    /* --- SPS 头部 --- */
    br_skip_bits(&br, 4);                          /* sps_video_parameter_set_id */
    int max_sub_layers_minus1 = (int)br_read_bits(&br, 3);  /* sps_max_sub_layers_minus1 */
    br_read_bit(&br);                              /* sps_temporal_id_nesting_flag */

    /* --- profile_tier_level( profilePresentFlag=1, max_sub_layers_minus1 ) --- */
    s->profile_space = (int)br_read_bits(&br, 2);  /* general_profile_space */
    s->tier_flag     = br_read_bit(&br);           /* general_tier_flag */
    s->profile_idc   = (int)br_read_bits(&br, 5);  /* general_profile_idc */
    br_skip_bits(&br, 32);                         /* general_profile_compatibility_flag[32] */
    br_skip_bits(&br, 4);                          /* progressive/interlaced/non_packed/frame_only */
    br_skip_bits(&br, 43);                         /* general_constraint_flags（H.265 定长 43 位） */
    br_skip_bits(&br, 1);                          /* general_inbld_flag / reserved_zero_bit */
    s->level_idc = (int)br_read_bits(&br, 8);      /* general_level_idc */

    /* 子层 profile_tier_level: 先 flag 表，再补零到 8，再逐子层跳定长 */
    {
        int sub_profile_present[8] = {0};
        int sub_level_present[8]   = {0};
        for (int i = 0; i < max_sub_layers_minus1 && i < 8; i++) {
            sub_profile_present[i] = br_read_bit(&br);
            sub_level_present[i]   = br_read_bit(&br);
        }
        if (max_sub_layers_minus1 > 0)
            for (int i = max_sub_layers_minus1; i < 8; i++)
                br_skip_bits(&br, 2);              /* reserved_zero_2bits */
        for (int i = 0; i < max_sub_layers_minus1 && i < 8; i++) {
            if (sub_profile_present[i]) br_skip_bits(&br, 88);  /* sub_layer profile 定长 88 位 */
            if (sub_level_present[i])   br_skip_bits(&br, 8);   /* sub_layer_level_idc */
        }
    }

    if (br.err) return 0;

    /* --- SPS 主体字段 --- */
    s->sps_id             = br_read_ue(&br);       /* sps_seq_parameter_set_id */
    s->chroma_format_idc  = (int)br_read_ue(&br);  /* chroma_format_idc */
    if (s->chroma_format_idc == 3)
        s->separate_colour_plane_flag = br_read_bit(&br);

    s->pic_width_in_luma_samples  = br_read_ue(&br);
    s->pic_height_in_luma_samples = br_read_ue(&br);

    s->conf_win_flag = br_read_bit(&br);           /* conformance_window_flag */
    if (s->conf_win_flag) {
        s->conf_win_left   = br_read_ue(&br);
        s->conf_win_right  = br_read_ue(&br);
        s->conf_win_top    = br_read_ue(&br);
        s->conf_win_bottom = br_read_ue(&br);
    }

    br_read_ue(&br);                               /* bit_depth_luma_minus8 */
    br_read_ue(&br);                               /* bit_depth_chroma_minus8 */
    br_read_ue(&br);                               /* log2_max_pic_order_cnt_lsb_minus4 */

    /* sps_sub_layer_ordering_info */
    {
        int ordering_present = br_read_bit(&br);   /* sps_sub_layer_ordering_info_present_flag */
        int start = ordering_present ? 0 : max_sub_layers_minus1;
        for (int i = start; i <= max_sub_layers_minus1; i++) {
            br_read_ue(&br);                       /* sps_max_dec_pic_buffering_minus1 */
            br_read_ue(&br);                       /* sps_max_num_reorder_pics */
            br_read_ue(&br);                       /* sps_max_latency_increase_plus1 */
        }
    }

    /* 编码块（CTU）尺寸 */
    int log2_min_cb_minus3 = (int)br_read_ue(&br); /* log2_min_luma_coding_block_size_minus3 */
    int log2_diff          = (int)br_read_ue(&br); /* log2_diff_max_min_luma_coding_block_size */
    s->log2_min_luma_coding_block_size        = log2_min_cb_minus3 + 3;
    s->log2_diff_max_min_luma_coding_block_size = log2_diff;
    s->log2_ctb_size = s->log2_min_luma_coding_block_size + log2_diff;
    s->ctb_size      = 1 << s->log2_ctb_size;

    if (br.err) return 0;

    /* --- 反算真实显示宽高：SubWidthC/SubHeightC 取决于色度采样格式 --- */
    int sub_w = 1, sub_h = 1;
    if (s->chroma_format_idc == 1) { sub_w = 2; sub_h = 2; }      /* 4:2:0 */
    else if (s->chroma_format_idc == 2) { sub_w = 2; sub_h = 1; } /* 4:2:2 */

    s->width  = (int)s->pic_width_in_luma_samples;
    s->height = (int)s->pic_height_in_luma_samples;
    if (s->conf_win_flag) {
        s->width  -= sub_w * (int)(s->conf_win_left + s->conf_win_right);
        s->height -= sub_h * (int)(s->conf_win_top + s->conf_win_bottom);
    }
    return 1;
}

/* ---------------- 文件读取 ---------------- */
static unsigned char *read_file(const char *path, long *out_size)
{
    FILE *fp = fopen(path, "rb");
    if (!fp) return NULL;
    if (fseek(fp, 0, SEEK_END) != 0) { fclose(fp); return NULL; }
    long size = ftell(fp);
    if (size <= 0) { fclose(fp); return NULL; }
    if (fseek(fp, 0, SEEK_SET) != 0) { fclose(fp); return NULL; }

    unsigned char *buf = (unsigned char *)malloc((size_t)size);
    if (!buf) { fclose(fp); return NULL; }
    if (fread(buf, 1, (size_t)size, fp) != (size_t)size) {
        free(buf); fclose(fp); return NULL;
    }
    fclose(fp);
    *out_size = size;
    return buf;
}

/* 扫描起始码，返回起始码中“01”所在的字节下标数组；nsc=个数 */
static long *scan_start_codes(const unsigned char *buf, long size, long *nsc)
{
    long *sc = (long *)malloc(sizeof(long) * ((size_t)size / 3 + 2));
    if (!sc) return NULL;
    long k = 0;
    for (long i = 2; i < size; i++)
        if (buf[i] == 1 && buf[i - 1] == 0 && buf[i - 2] == 0)
            sc[k++] = i;
    *nsc = k;
    return sc;
}

/* 计算第 k 个 NAL 的载荷区间 [*pstart, *pend)（已去掉起始码与尾部零字节） */
static void nal_bounds(const unsigned char *buf, long size, const long *sc, long nsc,
                       long k, long *pstart, long *pend)
{
    long start = sc[k] + 1;                         /* 跳过 01 */
    long end   = (k + 1 < nsc) ? (sc[k + 1] - 2) : size;
    while (end > start && buf[end - 1] == 0) end--; /* 去尾部 trailing zero */
    *pstart = start;
    *pend   = end;
}

int main(int argc, char **argv)
{
    if (argc != 3) {
        fprintf(stderr, "usage: hevc_parser <info|nal|check> <file.h265>\n");
        return 1;
    }
    const char *cmd  = argv[1];
    const char *path = argv[2];
    int want_info  = (strcmp(cmd, "info")  == 0);
    int want_nal   = (strcmp(cmd, "nal")   == 0);
    int want_check = (strcmp(cmd, "check") == 0);
    if (!want_info && !want_nal && !want_check) {
        fprintf(stderr, "unknown subcommand: %s (expect info|nal|check)\n", cmd);
        return 1;
    }

    long size = 0;
    unsigned char *buf = read_file(path, &size);
    if (!buf) {
        fprintf(stderr, "open/read failed or empty file: %s\n", path);
        return 1;
    }

    long nsc = 0;
    long *sc = scan_start_codes(buf, size, &nsc);
    if (!sc) { fprintf(stderr, "out of memory\n"); free(buf); return 1; }
    if (nsc == 0) {
        fprintf(stderr,
                "ERROR: no Annex-B start code found in %s\n"
                "       输入可能是长度前缀（hvcC/AVCC）格式的裸流，"
                "请先用 -bsf:v hevc_mp4toannexb 转换。\n",
                path);
        free(sc); free(buf);
        return 2;
    }

    if (want_nal) {
        long idx = 0;
        for (long k = 0; k < nsc; k++) {
            long start, end;
            nal_bounds(buf, size, sc, nsc, k, &start, &end);
            if (end <= start) continue;
            int type = (buf[start] >> 1) & 0x3f;   /* 2 字节 NAL 头：type 占 6 位 */
            printf("Nal#%ld Type=%d(%s) Len=%ld\n",
                   idx, type, nal_type_name(type), end - start);
            idx++;
        }
        free(sc); free(buf);
        return 0;
    }

    /* ---- info / check：统计 NAL 并解析首个 SPS ---- */
    long nalu_total = 0, n_vps = 0, n_sps = 0, n_pps = 0, n_idr = 0, n_trail = 0;
    const unsigned char *sps_payload = NULL;
    size_t sps_len = 0;

    for (long k = 0; k < nsc; k++) {
        long start, end;
        nal_bounds(buf, size, sc, nsc, k, &start, &end);
        if (end <= start) continue;
        nalu_total++;
        int type = (buf[start] >> 1) & 0x3f;
        if (type == 32) n_vps++;
        else if (type == 33) { n_sps++; if (!sps_payload) { sps_payload = buf + start + 2; sps_len = (size_t)(end - start - 2); } }
        else if (type == 34) n_pps++;
        else if (type == 19 || type == 20) n_idr++;
        else if (type == 0 || type == 1) n_trail++;
    }

    if (!sps_payload) {
        fprintf(stderr, "ERROR: no SPS (nal_unit_type=33) found in %s\n", path);
        free(sc); free(buf);
        return 2;
    }

    /* SPS 头（2 字节 NAL header）已剥离，载荷为 RBSP-with-emulation；去防竞争后解析 */
    unsigned char *rbsp = (unsigned char *)malloc(sps_len + 1);
    if (!rbsp) { fprintf(stderr, "out of memory\n"); free(sc); free(buf); return 1; }
    size_t rbsp_len = ebsp_to_rbsp(sps_payload, sps_len, rbsp);

    HevcSps s;
    if (!parse_sps(rbsp, rbsp_len, &s)) {
        fprintf(stderr, "ERROR: failed to parse SPS\n");
        free(rbsp); free(sc); free(buf);
        return 2;
    }
    free(rbsp);

    if (want_check) {
        int ok = 1;
        if (n_vps < 1) ok = 0;
        if (n_sps < 1) ok = 0;
        if (n_pps < 1) ok = 0;
        if (s.width <= 0 || s.height <= 0) ok = 0;
        printf("Check:VPS=%s\n",    n_vps >= 1 ? "OK" : "MISSING");
        printf("Check:SPS=%s\n",    n_sps >= 1 ? "OK" : "MISSING");
        printf("Check:PPS=%s\n",    n_pps >= 1 ? "OK" : "MISSING");
        printf("Check:Width=%d\n",  s.width);
        printf("Check:Height=%d\n", s.height);
        printf("Check:%s\n", ok ? "OK" : "FAIL");
        free(sc); free(buf);
        return ok ? 0 : 2;
    }

    /* info：英文/ASCII 键值，便于脚本正则匹配 */
    printf("Stream: HEVC Annex-B\n");
    printf("TotalNAL:%ld\n", nalu_total);
    printf("NalVPS:%ld\n", n_vps);
    printf("NalSPS:%ld\n", n_sps);
    printf("NalPPS:%ld\n", n_pps);
    printf("NalIDR:%ld\n", n_idr);
    printf("NalTRAIL:%ld\n", n_trail);
    printf("Width:%d\n", s.width);
    printf("Height:%d\n", s.height);
    printf("CodedWidth:%u\n", s.pic_width_in_luma_samples);
    printf("CodedHeight:%u\n", s.pic_height_in_luma_samples);
    printf("CTUSize:%d\n", s.ctb_size);
    printf("CTULog2:%d\n", s.log2_ctb_size);
    printf("MinCBLog2:%d\n", s.log2_min_luma_coding_block_size);
    printf("DiffMaxMinCBLog2:%d\n", s.log2_diff_max_min_luma_coding_block_size);
    printf("ProfileIdc:%d\n", s.profile_idc);
    printf("Profile:%s\n", profile_name(s.profile_idc));
    printf("Tier:%d\n", s.tier_flag);
    printf("LevelIdc:%d\n", s.level_idc);
    printf("Level:%d.%d\n", s.level_idc / 30, (s.level_idc % 30) / 3);
    printf("ChromaFormatIdc:%d\n", s.chroma_format_idc);
    printf("ConfWindowFlag:%d\n", s.conf_win_flag);
    printf("ConfWindow:left=%u right=%u top=%u bottom=%u\n",
           s.conf_win_left, s.conf_win_right, s.conf_win_top, s.conf_win_bottom);
    printf("SPSId:%u\n", s.sps_id);

    free(sc);
    free(buf);
    return 0;
}
