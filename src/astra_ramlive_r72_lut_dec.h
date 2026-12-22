#ifndef ASTRA_RAMLIVE_R72_LUT_DEC_H
#define ASTRA_RAMLIVE_R72_LUT_DEC_H

/*
 * SPDX-License-Identifier: GPL-3.0-only
 * Derived from nolan2628/ZVE10-Plugin (GPL-3.0): https://github.com/nolan2628/ZVE10-Plugin
 * astra_ramlive_r72_lut_dec.h —— R72v2 ZPLOOK01 V1/V2 解码器、fda70db 多色温 r_cross 自适应与 #127 高光防闪烁钳位
 *
 * 这段代码证明什么：
 *   1. 支持 V1 (2604B) 与 V2 (2656B, EXT_DYN_CHROMA)，无扩展时按对角饱和度均值缩放交叉项斜率 r_cross (保底 0.75)；
 *   2. 完整实现上游 Issue #127 (8d17421) sanitize_lut3d_hw_bounds_and_ec：iy=0 dy>=-2、iy=4 中性白点钳回 [-8,0]
 *      (3x3 中心域 [-10,0]) 并把抬升的高光压暗零误差折算回 EC_Gamma (Y>192)，根除强滤镜高光闪烁/横线。
 */

#ifdef ZVE10_RAMLIVE

#include <stddef.h>
#include <stdint.h>
#include <string.h>
#include "astra_ramlive_r72_lut_blob.h"

#define RL_R72_CH_ALL4      0x0Fu
#define RL_R72_FLG_MAT_MUL  0x02u
#define RL_R72_FLG_DYN_CHR  0x04u
#define RL_R72_EXT_DYN_CHR  0x01u

static const int16_t k_rl_r72_id_mat[9]  = { 1024, 0, 0, 0, 1024, 0, 0, 0, 1024 };
static const int16_t k_rl_r72_st_coef[8] = { -30, -45, -107, 11, 95, 90, 141, 89 };
static const int16_t k_rl_r72_dyn_d1[8]  = { -20, 21, -33, 26, 1, -22, -5, -3 };
static const int16_t k_rl_r72_dyn_d2[8]  = { -34, 22, -11, -18, 20, -33, 6, -11 };
static const int16_t k_rl_r72_dyn_ref[8] = { -59, -5, -76, 2, 129, 99, 121, 124 };
static const int16_t k_rl_r72_corr65[8]  = { -32, -32, -32, -32, 128, 128, 128, 128 };

static inline uint32_t rl_r72_le32(const uint8_t *p) { return (uint32_t)p[0] | ((uint32_t)p[1] << 8) | ((uint32_t)p[2] << 16) | ((uint32_t)p[3] << 24); }
static inline int16_t  rl_r72_le16s(const uint8_t *p) { return (int16_t)((uint16_t)p[0] | ((uint16_t)p[1] << 8)); }
static inline int8_t   rl_r72_sext7(uint32_t v) { uint32_t b = v & 0x7Fu; return (b & 0x40u) ? (int8_t)(b | 0xFFFFFF80u) : (int8_t)b; }
static inline uint32_t rl_r72_pack_lut(int32_t dy, int32_t cb, int32_t cr) { return (((uint32_t)dy & 0x7Fu) << 16) | (((uint32_t)cb & 0x7Fu) << 8) | ((uint32_t)cr & 0x7Fu); }
static inline int32_t  rl_r72_asr8(int32_t v) { return (v >= 0) ? (v >> 8) : -(((-v) + 255) >> 8); }
static inline double   rl_r72_clampd(double v, double lo, double hi) { return (v < lo) ? lo : ((v > hi) ? hi : v); }
static inline int32_t  rl_r72_clampi(int32_t v, int32_t lo, int32_t hi) { return (v < lo) ? lo : ((v > hi) ? hi : v); }

static double rl_r72_tanh(double x)
{
    if (x >= 16.0) return 1.0;
    if (x <= -16.0) return -1.0;
    double ax = (x < 0.0) ? -x : x, e2 = rl_r40_exp(-2.0 * ax), t = (1.0 - e2) / (1.0 + e2);
    return (x < 0.0) ? -t : t;
}

static uint32_t rl_r72_crc32(const void *data, size_t len)
{
    const uint8_t *p = (const uint8_t *)data; uint32_t c = ~0u;
    for (size_t i = 0u; i < len; ++i) {
        c ^= p[i];
        for (uint32_t j = 0u; j < 8u; ++j) c = (c >> 1) ^ ((0u - (c & 1u)) & 0xEDB88320u);
    }
    return ~c;
}

static int rl_r72_is_monochrome(const char *id, const int16_t pm[9])
{
    if (id && (strstr(id, "mono") || strstr(id, "sepia") || strstr(id, "acros") || strstr(id, "achromic") ||
               strstr(id, "-bw") || strstr(id, "_bw") || strstr(id, "-se"))) return 1;
    int32_t md = 0;
    for (int c = 0; c < 3; ++c) {
        int32_t r0 = pm[c], r1 = pm[3 + c], r2 = pm[6 + c];
        int32_t d0 = (r0 > r1) ? (r0 - r1) : (r1 - r0), d1 = (r0 > r2) ? (r0 - r2) : (r2 - r0), d2 = (r1 > r2) ? (r1 - r2) : (r2 - r1);
        if (d0 > md) md = d0; if (d1 > md) md = d1; if (d2 > md) md = d2;
    }
    return (md <= 48) ? 1 : 0;
}

static void rl_r72_fill_stock_bank(rl_r72_color_bank_t *b)
{
    memset(b, 0, sizeof(*b));
    b->ch_mask = RL_R72_CH_ALL4; b->flags = RL_R72_FLG_MAT_MUL | RL_R72_FLG_DYN_CHR;
    memcpy(b->photo_mat3x3, k_rl_r72_id_mat, 18u);  memcpy(b->live_mat3x3, k_rl_r72_id_mat, 18u);
    memcpy(b->photo_coef8,  k_rl_r72_st_coef, 16u); memcpy(b->live_coef8,  k_rl_r72_st_coef, 16u);
    b->lut_blend_y = 32u; b->lut_blend_c = 32u; b->lut_mode_flag = 1u;
    memcpy(b->ec_rec_sub0.y, g_rl_r72_ec_sub0, 96u * 4u); memcpy(b->ec_rec_sub1.y, g_rl_r72_ec_sub1, 96u * 4u);
    for (uint32_t i = 0u; i < 9u; ++i) {
        b->ec_rec_sub0.exps[i] = g_rl_r72_ec_sub0[96u + i]; b->ec_rec_sub1.exps[i] = g_rl_r72_ec_sub1[96u + i];
    }
    b->ec_rec_sub0.bit_depth = 12u; b->ec_rec_sub0.flag1 = 1u; b->ec_rec_sub0.flag2 = 1u;
    b->ec_rec_sub1.bit_depth = 12u; b->ec_rec_sub1.flag1 = 0u; b->ec_rec_sub1.flag2 = 1u;
    memcpy(b->dyn_d1, k_rl_r72_dyn_d1, 16u); memcpy(b->dyn_d2, k_rl_r72_dyn_d2, 16u);
    memcpy(b->dyn_ref_offset, k_rl_r72_dyn_ref, 16u); b->dyn_sat_mul_q10 = 1024u;
}

static void rl_r72_apply_curve_adj(uint32_t y[96], int8_t c_adj, int8_t h_adj, int8_t d_adj, uint8_t fade)
{
    if (!c_adj && !h_adj && !d_adj && !fade) return;
    double cw = (double)c_adj * 0.055, hw = (double)h_adj * 0.055, dw = (double)d_adj * 0.065, fl = (double)fade * 0.015;
    uint32_t prv = 0u;
    for (uint32_t i = 0u; i < 96u; ++i) {
        double u = rl_r72_clampd((double)y[i] / 65500.0, 0.0, 1.0), v = u, sc = v * v * (3.0 - 2.0 * v);
        if (c_adj > 0) v += (sc - v) * cw * 1.4;
        else if (c_adj < 0) v += (sc - v) * (4.0 * v * (1.0 - v)) * cw * 1.4;
        if (h_adj) v += (u * u) * (1.0 - u) * hw;
        if (d_adj) v += ((1.0 - u) * (1.0 - u)) * u * dw;
        if (fade)  v = fl + v * (1.0 - fl);
        int32_t q = rl_r40_round(rl_r72_clampd(v, 0.0, 1.0) * 65500.0);
        uint32_t uq = (uint32_t)(q < 0 ? 0 : (q > 65500 ? 65500 : q));
        if (i > 0u && uq < prv) uq = prv;
        y[i] = prv = uq;
    }
}

static void rl_r72_transfer_iy4_ec(uint32_t y[96], int32_t dy3, int32_t dy4_old, int32_t dy4_new)
{
    double s0 = 64.0 + (double)(dy4_old - dy3), s1 = 64.0 + (double)(dy4_new - dy3);
    if (s0 <= 1.0 || s1 <= s0) return;
    double ratio = s0 / s1, y192 = 192.0 * 65500.0 / 255.0;
    for (uint32_t i = 0u; i < 96u; ++i) {
        double v = (double)y[i];
        if (v > y192) {
            int32_t q = rl_r40_round(y192 + (v - y192) * ratio);
            if (q < 0) q = 0; else if (q > 65500) q = 65500;
            if (i > 0u && (uint32_t)q < y[i - 1u]) q = (int32_t)y[i - 1u];
            y[i] = (uint32_t)q;
        }
    }
}

static void rl_r72_sanitize_lut3d_bounds(rl_r72_color_bank_t *b)
{
    uint32_t *lut = b->lut3d_hw;
    uint16_t i3 = g_rl_r72_lut3d_perm[3u * 81u + 4u * 9u + 4u], i4 = g_rl_r72_lut3d_perm[4u * 81u + 4u * 9u + 4u];
    int32_t dy3 = (i3 < 405u) ? (int32_t)rl_r72_sext7(lut[i3] >> 16) : 0;
    int32_t dy4 = (i4 < 405u) ? (int32_t)rl_r72_sext7(lut[i4] >> 16) : 0;
    int32_t sh4 = (dy4 < -8) ? (-8 - dy4) : 0;
    if (sh4 > 0 && (b->ch_mask & 4u)) {
        rl_r72_transfer_iy4_ec(b->ec_rec_sub0.y, dy3, dy4, -8);
        rl_r72_transfer_iy4_ec(b->ec_rec_sub1.y, dy3, dy4, -8);
    }
    for (uint32_t cb = 0u; cb < 9u; ++cb) {
        for (uint32_t cr = 0u; cr < 9u; ++cr) {
            uint16_t k0 = g_rl_r72_lut3d_perm[cb * 9u + cr];
            if (k0 < 405u) {
                uint32_t w = lut[k0]; int32_t dy = rl_r72_sext7(w >> 16);
                if (dy < -2) lut[k0] = rl_r72_pack_lut(-2, rl_r72_sext7(w >> 8), rl_r72_sext7(w));
            }
            uint16_t k4 = g_rl_r72_lut3d_perm[4u * 81u + cb * 9u + cr];
            if (k4 < 405u) {
                uint32_t w = lut[k4]; int32_t dy = rl_r72_sext7(w >> 16), nd = dy + sh4;
                if (nd > 0) nd = 0;
                if (cb >= 3u && cb <= 5u && cr >= 3u && cr <= 5u) {
                    int32_t fl = (cb == 4u && cr == 4u) ? -8 : -10;
                    if (nd < fl) nd = fl;
                }
                if (nd != dy) lut[k4] = rl_r72_pack_lut(nd, rl_r72_sext7(w >> 8), rl_r72_sext7(w));
            }
        }
    }
}

static int rl_r72_decode_zplook_entry(const uint8_t *e, uint32_t ver, uint32_t esz,
                                      int32_t ovr_str10, uint32_t gen, rl_r72_color_bank_t *b)
{
    if (!e || (esz != 2604u && esz != 2656u) || rl_r72_crc32(e, esz - 4u) != rl_r72_le32(e + esz - 4u)) return -1;
    rl_r72_fill_stock_bank(b);
    b->generation = gen; b->ch_mask = rl_r72_le32(e + 112u); b->flags = rl_r72_le32(e + 116u);
    for (uint32_t i = 0u; i < 9u; ++i) {
        b->photo_mat3x3[i] = rl_r72_le16s(e + 120u + i * 2u); b->live_mat3x3[i] = rl_r72_le16s(e + 138u + i * 2u);
        b->ec_rec_sub0.exps[i] = e[2580u + i];                b->ec_rec_sub1.exps[i] = e[2589u + i];
    }
    for (uint32_t i = 0u; i < 8u; ++i) { b->photo_coef8[i] = rl_r72_le16s(e + 156u + i * 2u); b->live_coef8[i] = rl_r72_le16s(e + 172u + i * 2u); }
    b->lut_blend_y = e[188]; b->lut_blend_c = e[189]; b->lut_mode_flag = e[190]; b->lut_bypass_hi = e[191];
    for (uint32_t i = 0u; i < 405u; ++i) b->lut3d_hw[i] = rl_r72_le32(e + 192u + i * 4u);
    for (uint32_t i = 0u; i < 96u; ++i) { b->ec_rec_sub0.y[i] = rl_r72_le32(e + 1812u + i * 4u); b->ec_rec_sub1.y[i] = rl_r72_le32(e + 2196u + i * 4u); }
    if (rl_r72_is_monochrome((const char *)e, b->photo_mat3x3)) {
        memcpy(b->live_mat3x3, b->photo_mat3x3, 18u); memcpy(b->live_coef8, b->photo_coef8, 16u);
        b->flags &= ~RL_R72_FLG_DYN_CHR;
    } else if (b->ch_mask & 2u) {
        uint32_t ext = (ver >= 2u && esz >= 2656u) ? rl_r72_le32(e + 2600u) : 0u;
        if (ext & RL_R72_EXT_DYN_CHR) {
            for (uint32_t i = 0u; i < 8u; ++i) {
                b->dyn_d1[i] = rl_r72_le16s(e + 2604u + i * 2u); b->dyn_d2[i] = rl_r72_le16s(e + 2620u + i * 2u);
                b->dyn_ref_offset[i] = rl_r72_le16s(e + 2636u + i * 2u);
            }
        } else {
            double rdiag[4], rsum = 0.0;
            for (uint32_t i = 0u; i < 4u; ++i) { rdiag[i] = rl_r72_clampd((double)b->photo_coef8[4u + i] / (double)k_rl_r72_st_coef[4u + i], 0.25, 1.85); rsum += rdiag[i]; }
            double rcross = rl_r72_clampd(rsum * 0.25, 0.75, 1.25);
            for (uint32_t i = 0u; i < 8u; ++i) {
                double si = (i < 4u) ? rcross : rdiag[i - 4u];
                b->dyn_d1[i] = (int16_t)rl_r40_round((double)k_rl_r72_dyn_d1[i] * si);
                b->dyn_d2[i] = (int16_t)rl_r40_round((double)k_rl_r72_dyn_d2[i] * si);
                b->dyn_ref_offset[i] = (int16_t)(k_rl_r72_corr65[i] + rl_r72_asr8((int32_t)b->dyn_d1[i] * 337));
            }
        }
        b->flags |= RL_R72_FLG_DYN_CHR;
    } else b->flags &= ~RL_R72_FLG_DYN_CHR;
    int32_t str10 = (ovr_str10 > 0) ? ovr_str10 : (int32_t)e[109];
    if (str10 != 10) {
        double s = (double)str10 / 10.0;
        for (uint32_t i = 0u; i < 9u; ++i) {
            int32_t pm = rl_r40_round((double)k_rl_r72_id_mat[i] + ((double)b->photo_mat3x3[i] - (double)k_rl_r72_id_mat[i]) * s);
            int32_t lm = rl_r40_round((double)k_rl_r72_id_mat[i] + ((double)b->live_mat3x3[i]  - (double)k_rl_r72_id_mat[i]) * s);
            b->photo_mat3x3[i] = (int16_t)(pm < -4096 ? -4096 : (pm > 4096 ? 4096 : pm));
            b->live_mat3x3[i]  = (int16_t)(lm < -4096 ? -4096 : (lm > 4096 ? 4096 : lm));
        }
        for (uint32_t i = 0u; i < 8u; ++i) {
            int32_t pc = rl_r40_round((double)k_rl_r72_st_coef[i] + ((double)b->photo_coef8[i] - (double)k_rl_r72_st_coef[i]) * s);
            int32_t lc = rl_r40_round((double)k_rl_r72_st_coef[i] + ((double)b->live_coef8[i]  - (double)k_rl_r72_st_coef[i]) * s);
            int32_t lo = (i < 4u) ? -255 : 0;
            b->photo_coef8[i] = (int16_t)rl_r72_clampi(pc, lo, 255);
            b->live_coef8[i]  = (int16_t)rl_r72_clampi(lc, lo, 255);
        }
        if (b->flags & RL_R72_FLG_DYN_CHR)
            b->dyn_sat_mul_q10 = (uint16_t)rl_r72_clampi(rl_r40_round(1024.0 * s), 0, 2048);
        if (str10 < 10) {
            if (b->ch_mask & 8u) {
                uint8_t by = b->lut_blend_y ? b->lut_blend_y : 32u, bc = b->lut_blend_c ? b->lut_blend_c : 32u;
                b->lut_blend_y = (uint8_t)rl_r72_clampi(rl_r40_round((double)by * s), 1, 32);
                b->lut_blend_c = (uint8_t)rl_r72_clampi(rl_r40_round((double)bc * s), 1, 32);
            }
        } else {
            for (uint32_t i = 0u; i < 405u; ++i) {
                uint32_t w = b->lut3d_hw[i];
                double ry = (double)rl_r72_sext7(w >> 16) * s, rcb = (double)rl_r72_sext7(w >> 8) * s, rcr = (double)rl_r72_sext7(w) * s;
                double a0 = (rcb < 0.0) ? -rcb : rcb, a1 = (rcr < 0.0) ? -rcr : rcr, rm = (a0 > a1) ? a0 : a1;
                double sc = (rm > 1e-6) ? ((63.0 * rl_r72_tanh(rm / 63.0)) / rm) : 0.0;
                int32_t dy = rl_r72_clampi(rl_r40_round(63.0 * rl_r72_tanh(ry / 63.0)), -64, 63);
                int32_t cb = rl_r72_clampi(rl_r40_round(rcb * sc), -64, 63), cr = rl_r72_clampi(rl_r40_round(rcr * sc), -64, 63);
                b->lut3d_hw[i] = rl_r72_pack_lut(dy, cb, cr);
            }
        }
        for (uint32_t i = 0u; i < 96u; ++i) {
            int32_t y0 = rl_r40_round((double)g_rl_r72_ec_sub0[i] + ((double)b->ec_rec_sub0.y[i] - (double)g_rl_r72_ec_sub0[i]) * s);
            int32_t y1 = rl_r40_round((double)g_rl_r72_ec_sub1[i] + ((double)b->ec_rec_sub1.y[i] - (double)g_rl_r72_ec_sub1[i]) * s);
            y0 = y0 < 0 ? 0 : (y0 > 65500 ? 65500 : y0); y1 = y1 < 0 ? 0 : (y1 > 65500 ? 65500 : y1);
            if (i > 0u && (uint32_t)y0 < b->ec_rec_sub0.y[i - 1u]) y0 = (int32_t)b->ec_rec_sub0.y[i - 1u];
            if (i > 0u && (uint32_t)y1 < b->ec_rec_sub1.y[i - 1u]) y1 = (int32_t)b->ec_rec_sub1.y[i - 1u];
            b->ec_rec_sub0.y[i] = (uint32_t)y0; b->ec_rec_sub1.y[i] = (uint32_t)y1;
        }
    }
    rl_r72_apply_curve_adj(b->ec_rec_sub0.y, (int8_t)e[104], (int8_t)e[106], (int8_t)e[107], e[108]);
    rl_r72_apply_curve_adj(b->ec_rec_sub1.y, (int8_t)e[104], (int8_t)e[106], (int8_t)e[107], e[108]);
    if (e[104] || e[106] || e[107] || e[108]) b->ch_mask |= 4u;
    if (b->ch_mask & 8u) rl_r72_sanitize_lut3d_bounds(b);
    return 0;
}

#endif /* ZVE10_RAMLIVE */
#endif /* ASTRA_RAMLIVE_R72_LUT_DEC_H */
