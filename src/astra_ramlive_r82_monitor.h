#ifndef ASTRA_RAMLIVE_R82_MONITOR_H
#define ASTRA_RAMLIVE_R82_MONITOR_H

/*
 * SPDX-License-Identifier: GPL-3.0-only
 * Derived from nolan2628/ZVE10-Plugin (GPL-3.0): https://github.com/nolan2628/ZVE10-Plugin
 * astra_ramlive_r82_monitor.h —— R82 10 种仅监看 Log/HLG/Cine 还原曲线与曝光辅助伪色引擎
 *
 * 这段代码证明什么：
 *   1. 严格遵循上游 PR #141 (92f6601)：监看还原画面 1D LUT 保持 v1.0.7 直接映射（S-Log3 换算 c=1023u），
 *      绝不施加 +64 面板标尺，根除 HLG3/S-Log3 监看黑位发灰起雾；
 *   2. 严格遵循上游 PR #119 (94681ae) 与 37bd58f：仅监看伪色使用 +64 面板标尺 (u*2047-128)/876 换算 IRE，
 *      HLG 切换 BT.2020 亮度权重，LUT 点 0 保持原厂黑防止黑边变紫，默认阈值 2/10/35/55/97/99，
 *      并支持从 SD 卡 B:/ASTRA/FCOLOR.TXT / FALSECOLOR.TXT / B:/ZVP/FALSECOLOR.TXT 加载自定义肤色容差与橙色过曝区；
 *   3. 零外部 libm 依赖，纯 RAM 仅作用于机背 LCD VPH，不影响成片与 HDMI。
 */

#ifdef ZVE10_RAMLIVE

#include <stdint.h>
#include <stddef.h>
#include <string.h>

enum {
    RL_R82_MON_OFF = 0, RL_R82_MON_SLOG3_CINE = 1, RL_R82_MON_SLOG3 = 2, RL_R82_MON_SLOG2 = 3,
    RL_R82_MON_HLG = 4, RL_R82_MON_CINE1 = 5, RL_R82_MON_CINE2 = 6, RL_R82_MON_CINE3 = 7,
    RL_R82_MON_CINE4 = 8, RL_R82_MON_ITU709_800 = 9, RL_R82_MON_COUNT = 10
};

typedef struct {
    double below_black, black, skin_low, skin_high, near_clip, clip;
    double skin, skin_tol_stops, skin_hot;
} rl_r82_fc_cfg_t;

static volatile uint32_t g_rl_r82_mon_lut     = RL_R82_MON_OFF;
static volatile uint32_t g_rl_r82_false_color = 0u;
static rl_r82_fc_cfg_t   g_rl_r82_fc_cfg      = { 2.0, 10.0, 35.0, 55.0, 97.0, 99.0, 0.0, 1.0 / 3.0, 0.0 };
static volatile int      g_rl_r82_fc_loaded   = 0;

static inline double rl_r82_c01(double v) { return (v < 0.0) ? 0.0 : ((v > 1.0) ? 1.0 : v); }
static inline int32_t rl_r82_rnd(double v) { return (v >= 0.0) ? (int32_t)(v + 0.5) : (int32_t)(v - 0.5); }

static double rl_r82_exp(double x)
{
    const double ln2 = 0.69314718055994530942;
    if (x < -20.0) return 0.0;
    if (x > 20.0) x = 20.0;
    int32_t k = rl_r82_rnd(x / ln2);
    double r = x - (double)k * ln2, term = 1.0, sum = 1.0;
    for (int n = 1; n <= 12; ++n) { term *= r / (double)n; sum += term; }
    while (k > 0) { sum *= 2.0; k--; }
    while (k < 0) { sum *= 0.5; k++; }
    return sum;
}

static double rl_r82_pow(double base, double ex)
{
    const double ln2 = 0.69314718055994530942;
    if (base <= 0.0) return 0.0;
    if (base == 1.0 || ex == 0.0) return 1.0;
    if (ex == 1.0) return base;
    int32_t e = 0;
    while (base >= 1.4142135623730951) { base *= 0.5; e++; }
    while (base <  0.7071067811865475) { base *= 2.0; e--; }
    double u = (base - 1.0) / (base + 1.0), u2 = u * u, p = u, s = 0.0;
    for (int n = 1; n <= 15; n += 2) { s += p / (double)n; p *= u2; }
    return rl_r82_exp(ex * (2.0 * s + (double)e * ln2));
}

static double rl_r82_rec709_oetf(double lin)
{
    if (lin <= 0.0) return 0.0;
    double m = (lin <= 0.25) ? lin : (0.25 + 0.75 * ((lin - 0.25) / ((lin - 0.25) + 0.75)));
    return (m < 0.018) ? rl_r82_c01(4.5 * m) : rl_r82_c01(1.099 * rl_r82_pow(m, 0.45) - 0.099);
}

static double rl_r82_slog3_lin(double x)
{
    double c = 64.0 + 876.0 * rl_r82_c01(x);
    if (c >= 171.2102946929) return rl_r82_pow(10.0, (c - 420.0) / 261.5) * 0.19 - 0.01;
    return (c - 95.0) * 0.01125 / (171.2102946929 - 95.0);
}

static double rl_r82_slog2_lin(double x)
{
    x = rl_r82_c01(x);
    if (x >= 0.030001222851889303)
        return (rl_r82_pow(10.0, (x - 0.616596 - 0.03) / 0.432699) - 0.037584) / 0.9;
    return ((x - 0.030001222851889303) / 3.53881278538813) / 0.9;
}

static double rl_r82_hlg_lin(double x)
{
    x = rl_r82_c01(x);
    if (x <= 0.5) return (x * x) / 3.0;
    return (rl_r82_exp((x - 0.55991073) / 0.17883277) + 0.28466892) / 12.0;
}

static double rl_r82_eval_mon_1d(uint32_t mode, double x)
{
    x = rl_r82_c01(x);
    switch (mode) {
    case RL_R82_MON_SLOG3_CINE:
    case RL_R82_MON_SLOG3:      return rl_r82_rec709_oetf(rl_r82_slog3_lin(x));
    case RL_R82_MON_SLOG2:      return rl_r82_rec709_oetf(rl_r82_slog2_lin(x));
    case RL_R82_MON_HLG:        return rl_r82_rec709_oetf(rl_r82_hlg_lin(x) * 1.6);
    case RL_R82_MON_CINE1:      return rl_r82_c01(rl_r82_pow(x, 0.90));
    case RL_R82_MON_CINE2:      return rl_r82_c01(rl_r82_pow(x, 0.95));
    case RL_R82_MON_CINE3:      return rl_r82_c01(rl_r82_pow(x, 1.05));
    case RL_R82_MON_CINE4:      return rl_r82_c01(rl_r82_pow(x, 1.10));
    case RL_R82_MON_ITU709_800: return rl_r82_c01(rl_r82_pow(x, 1.08));
    default:                    return x;
    }
}

/* PR #141 (92f6601): 监看还原保持直接映射，绝不加 +64 面板偏置导致黑位抬高发灰 */
static inline double rl_r82_mon_picture(uint32_t mode, double u)
{
    if (mode == RL_R82_MON_SLOG3 || mode == RL_R82_MON_SLOG3_CINE)
        u = (1023.0 * u - 64.0) / 876.0;
    return rl_r82_eval_mon_1d(mode, u);
}

static double rl_r82_sample_lut(const uint16_t pts[33], double u)
{
    u = rl_r82_c01(u);
    double pos = u * 32.0;
    uint32_t i0 = (uint32_t)pos;
    if (i0 >= 32u) return rl_r82_c01((double)(pts[32] & 2047u) / 2047.0);
    double f = pos - (double)i0;
    double y0 = (double)(pts[i0] & 2047u) / 2047.0, y1 = (double)(pts[i0 + 1u] & 2047u) / 2047.0;
    return rl_r82_c01(y0 + f * (y1 - y0));
}

static void rl_r82_get_gamut_mtx(uint32_t mode, double out_m[3][3])
{
    static const double km_sl3c[3][3] = {{1.8468,-0.5259,-0.3208},{-0.1444,1.2512,-0.1068},{0.0009,-0.1320,1.1311}};
    static const double km_sl3[3][3]  = {{1.7634,-0.4910,-0.2724},{-0.1506,1.2528,-0.1022},{-0.0110,-0.1059,1.1169}};
    static const double km_sl2[3][3]  = {{1.8270,-0.5500,-0.2770},{-0.1320,1.2400,-0.1080},{-0.0150,-0.1250,1.1400}};
    static const double km_hlg[3][3]  = {{1.6605,-0.5876,-0.0728},{-0.1246,1.1329,-0.0083},{-0.0182,-0.1006,1.1187}};
    const double (*src)[3] = NULL;
    double a = 0.0;
    if (mode == RL_R82_MON_SLOG3_CINE) { src = km_sl3c; a = 0.65; }
    else if (mode == RL_R82_MON_SLOG3) { src = km_sl3;  a = 0.68; }
    else if (mode == RL_R82_MON_SLOG2) { src = km_sl2;  a = 0.65; }
    else if (mode == RL_R82_MON_HLG)   { src = km_hlg;  a = 0.55; }
    for (int r = 0; r < 3; ++r) {
        double rs = 0.0;
        for (int c = 0; c < 3; ++c) {
            double id = (r == c) ? 1.0 : 0.0;
            out_m[r][c] = src ? (id + a * (src[r][c] - id)) : id;
            rs += out_m[r][c];
        }
        if (rs > 0.01) for (int c = 0; c < 3; ++c) out_m[r][c] /= rs;
    }
}

static double rl_r82_fc_lin(uint32_t m, double x)
{
    if (m == RL_R82_MON_SLOG3 || m == RL_R82_MON_SLOG3_CINE) return rl_r82_slog3_lin(x);
    if (m == RL_R82_MON_SLOG2) return rl_r82_slog2_lin(x);
    if (m == RL_R82_MON_HLG)   return rl_r82_hlg_lin(x);
    return rl_r82_pow(rl_r82_c01(x), 2.2);
}

static double rl_r82_fc_ire(int ma, uint32_t m, double mw, double u)
{
    double r = rl_r82_c01(ma ? rl_r82_eval_mon_1d(m, u) : u);
    return rl_r82_c01(r / mw) * 100.0;
}

static double rl_r82_fc_bisect(int by_ire, int ma, uint32_t m, double mw, double tgt)
{
    double lo = 0.0, hi = 1.0;
    for (int it = 0; it < 40; ++it) {
        double mid = 0.5 * (lo + hi);
        double v = by_ire ? rl_r82_fc_ire(ma, m, mw, mid) : rl_r82_fc_lin(m, mid);
        if (v < tgt) lo = mid; else hi = mid;
    }
    return 0.5 * (lo + hi);
}

static void rl_r82_build_falsecolor(const uint16_t base_lut[3][33], uint32_t mon_lut,
                                    uint16_t out_mtx[9], uint16_t out_lut[3][33])
{
    static const double lw709[3] = {0.2126, 0.7152, 0.0722}, lw2020[3] = {0.2627, 0.6780, 0.0593};
    static const double cp[3] = {0.55,0.0,0.85}, cb[3] = {0.0,0.0,1.0}, cg[3] = {0.0,1.0,0.0};
    static const double co[3] = {1.0,0.5,0.0},   cy[3] = {1.0,1.0,0.0}, cr[3] = {1.0,0.0,0.0};
    const double *lw = (mon_lut == RL_R82_MON_HLG) ? lw2020 : lw709;
    for (int r = 0; r < 3; ++r)
        for (int c = 0; c < 3; ++c) {
            int32_t q = rl_r82_rnd(lw[c] * 512.0);
            out_mtx[c * 3 + r] = (uint16_t)((uint32_t)(q < -1024 ? -1024 : (q > 1023 ? 1023 : q)) & 0x7FFu);
        }
    const rl_r82_fc_cfg_t *fc = &g_rl_r82_fc_cfg;
    int ma = (mon_lut > RL_R82_MON_OFF && mon_lut < RL_R82_MON_COUNT);
    double mw = ma ? rl_r82_c01(rl_r82_eval_mon_1d(mon_lut, 1.0)) : 1.0;
    if (mw < 0.05) mw = 1.0;
    double sk_lo = fc->skin_low, sk_hi = fc->skin_high, sk_hot = 101.0;
    if (fc->skin > 0.0) {
        double l = rl_r82_fc_lin(mon_lut, rl_r82_fc_bisect(1, ma, mon_lut, mw, fc->skin));
        double f = rl_r82_pow(2.0, fc->skin_tol_stops);
        sk_lo = rl_r82_fc_ire(ma, mon_lut, mw, rl_r82_fc_bisect(0, ma, mon_lut, mw, l / f));
        sk_hi = rl_r82_fc_ire(ma, mon_lut, mw, rl_r82_fc_bisect(0, ma, mon_lut, mw, l * f));
        if (fc->skin_hot > 0.0)
            sk_hot = rl_r82_fc_ire(ma, mon_lut, mw, rl_r82_fc_bisect(0, ma, mon_lut, mw, l * rl_r82_pow(2.0, fc->skin_hot)));
    }
    for (uint32_t i = 0u; i < 33u; ++i) {
        double u = (double)i / 32.0;
        double sig = rl_r82_c01((u * 2047.0 - 128.0) / 876.0); /* PR #119 +64 面板标尺 */
        double ire = rl_r82_c01((ma ? rl_r82_eval_mon_1d(mon_lut, sig) : sig) / mw) * 100.0;
        const double *col = NULL;
        if (i == 0u) { /* 点 0 保持原厂黑，防止遮幅黑边变紫 */ }
        else if (ire < fc->below_black) col = cp;
        else if (ire < fc->black)       col = cb;
        else if (ire >= sk_lo && ire < sk_hi) col = cg;
        else if (ire >= sk_hot && ire < fc->near_clip) col = co;
        else if (ire >= fc->near_clip && ire < fc->clip) col = cy;
        else if (ire >= fc->clip)       col = cr;
        for (int ch = 0; ch < 3; ++ch) {
            double rgb = col ? col[ch] : (ma ? rl_r82_mon_picture(mon_lut, u) : u);
            int32_t q = rl_r82_rnd(rl_r82_sample_lut(base_lut[ch], rgb) * 2047.0);
            out_lut[ch][i] = (uint16_t)(q < 0 ? 0 : (q > 2047 ? 2047 : q));
        }
    }
}

static int rl_r82_parse_num(const char *s, size_t n, double *out)
{
    size_t i = 0u;
    while (i < n && (s[i] == ' ' || s[i] == '\t')) ++i;
    while (n > i && (s[n - 1u] == ' ' || s[n - 1u] == '\t')) --n;
    if (i >= n) return 0;
    double v = 0.0; int any = 0;
    while (i < n && s[i] >= '0' && s[i] <= '9') { v = v * 10.0 + (double)(s[i++] - '0'); any = 1; }
    if (i < n && s[i] == '.') {
        ++i; double sc = 0.1;
        while (i < n && s[i] >= '0' && s[i] <= '9') { v += (double)(s[i++] - '0') * sc; sc *= 0.1; any = 1; }
    }
    if (!any || i != n || v < 0.0 || v > 100.0) return 0;
    *out = v; return 1;
}

static int rl_r82_parse_fc_txt(const char *txt, rl_r82_fc_cfg_t *out)
{
    rl_r82_fc_cfg_t c = { 2.0, 10.0, 35.0, 55.0, 97.0, 99.0, 0.0, 1.0 / 3.0, 0.0 };
    const char *p = txt;
    while (*p) {
        const char *ln = p;
        while (*p && *p != '\n' && *p != '\r') ++p;
        size_t len = (size_t)(p - ln);
        while (*p == '\n' || *p == '\r') ++p;
        size_t h = 0u; while (h < len && ln[h] != '#') ++h;
        size_t eq = 0u; while (eq < h && ln[eq] != '=') ++eq;
        if (eq >= h) continue;
        size_t ks = 0u, ke = eq;
        while (ks < ke && (ln[ks] == ' ' || ln[ks] == '\t')) ++ks;
        while (ke > ks && (ln[ke - 1u] == ' ' || ln[ke - 1u] == '\t')) --ke;
        char kbuf[24]; size_t kl = ke - ks;
        if (!kl || kl >= sizeof(kbuf)) continue;
        for (size_t i = 0u; i < kl; ++i) kbuf[i] = (ln[ks + i] >= 'A' && ln[ks + i] <= 'Z') ? (char)(ln[ks + i] + 32) : ln[ks + i];
        kbuf[kl] = '\0';
        double val = 0.0;
        if (!rl_r82_parse_num(ln + eq + 1u, h - eq - 1u, &val)) return -1;
        if (strcmp(kbuf, "below_black") == 0) c.below_black = val;
        else if (strcmp(kbuf, "black") == 0) c.black = val;
        else if (strcmp(kbuf, "skin_low") == 0) c.skin_low = val;
        else if (strcmp(kbuf, "skin_high") == 0) c.skin_high = val;
        else if (strcmp(kbuf, "near_clip") == 0) c.near_clip = val;
        else if (strcmp(kbuf, "clip") == 0) c.clip = val;
        else if (strcmp(kbuf, "skin") == 0) c.skin = val;
        else if (strcmp(kbuf, "skin_tol_stops") == 0) c.skin_tol_stops = val;
        else if (strcmp(kbuf, "skin_hot") == 0) c.skin_hot = val;
    }
    int sk_ok = (c.skin > 0.0) ? (c.black <= c.skin && c.skin <= c.near_clip && c.skin_tol_stops > 0.0 && c.skin_tol_stops <= 3.0)
                               : (c.black <= c.skin_low && c.skin_low <= c.skin_high && c.skin_high <= c.near_clip);
    int ht_ok = (c.skin_hot == 0.0) || (c.skin > 0.0 && c.skin_hot > c.skin_tol_stops && c.skin_hot <= 3.0);
    if (!(c.below_black <= c.black && sk_ok && ht_ok && c.near_clip <= c.clip)) return -1;
    *out = c; return 0;
}

static inline int rl_r82_apply_fc_txt(const char *raw, size_t len)
{
    if (!raw || !len) return -1;
    char buf[1024];
    size_t n = (len < sizeof(buf) - 1u) ? len : (sizeof(buf) - 1u);
    memcpy(buf, raw, n); buf[n] = '\0';
    rl_r82_fc_cfg_t parsed;
    if (rl_r82_parse_fc_txt(buf, &parsed) != 0) return -1;
    g_rl_r82_fc_cfg = parsed; g_rl_r82_fc_loaded = 1;
    logf_("RL_R82_FC_CFG: loaded SD false-color (skin=%.1f near=%.1f clip=%.1f)", parsed.skin, parsed.near_clip, parsed.clip);
    return 0;
}

#endif /* ZVE10_RAMLIVE */
#endif /* ASTRA_RAMLIVE_R82_MONITOR_H */
