#ifndef ASTRA_RAMLIVE_R40_CAL_H
#define ASTRA_RAMLIVE_R40_CAL_H

/*
 * SPDX-License-Identifier: GPL-3.0-only
 * Derived from nolan2628/ZVE10-Plugin (GPL-3.0): https://github.com/nolan2628/ZVE10-Plugin
 * astra_ramlive_r40_cal.h —— R82 纯 RAM 机背屏幕校色 (@老陈) + 10 曲线监看还原 + 仅监看伪色统一管线
 *
 * 这段代码证明什么：
 *   1. 升级预设 2 为社区高口碑「@老陈」校色曲线并补齐 RGB 增益亮度归一化 (avg_gain/luma_norm)；
 *   2. 融合 r82_monitor 10 种仅监看 Log/HLG/Cine 还原 (#141 不抬黑) 与曝光辅助伪色 (#119 +64 标尺/点 0 原厂黑)，
 *      按 UserCal * MonitorGamut * OrigMtxA 统一写入 VPH Slot0 与 16 源模板；
 *   3. 合入上游 #70 (a9ab2da) 冷启动三段补刷 (+1.2s / +3.0s / +6.0s) 与 80ms 短稳态补刷，根治开机被 VPH 晚初始化覆盖。
 */

#ifdef ZVE10_RAMLIVE

#include <stdint.h>
#include <stddef.h>
#include <string.h>
#include "astra_ramlive_r82_monitor.h"

enum {
    RL_R40_CAL_OFF     = 0,
    RL_R40_CAL_D65     = 1,
    RL_R40_CAL_LAOCHEN = 2,
    RL_R40_CAL_COOL    = 3,
    RL_R40_CAL_HICON   = 4,
    RL_R40_CAL_LOWSAT  = 5,
    RL_R40_CAL_COUNT   = 6
};

typedef struct { int8_t temp, tint, sat, contrast, gamma, gain_r, gain_g, gain_b; } rl_r40_cal_prm_t;
typedef struct { uint16_t mtx_a[9]; uint16_t lut_ch[3][33]; } rl_r40_cal_hw_t;
typedef struct { uint32_t mtx_pa, lut_pa; } rl_r40_vph_pair_t;

static const rl_r40_cal_prm_t g_rl_r40_cal_presets[RL_R40_CAL_COUNT] = {
    {  0,  0,   0,  0,   0, 0, 0, 0 }, /* 0: 原厂默认 */
    {  6,  2,   0,  2,   0, 0, 0, 0 }, /* 1: D65 标准 */
    { -1, -3,  -3, -2, -15, 0, 1, 0 }, /* 2: @老陈    */
    { -8,  0,   4,  6,   2, 0, 0, 0 }, /* 3: 冷白监看 */
    {  2,  0,   6, 12,   5, 0, 0, 0 }, /* 4: 户外高对比 */
    {  0,  0, -14,  2,   0, 0, 0, 0 }, /* 5: 低饱和   */
};

static const rl_r40_vph_pair_t g_rl_r40_vph_srcs[16] = {
    {0x044BC9F4u,0x044B93C0u}, {0x044BCA64u,0x044BFE4Au}, {0x044BCAD4u,0x044BFF4Au}, {0x044BCB44u,0x044C004Au},
    {0x044BF364u,0x044B94C2u}, {0x044BF3D4u,0x044C014Au}, {0x044BFCFAu,0x044C024Au}, {0x044BFD6Au,0x044C034Au},
    {0x044BFDDAu,0x044C044Au}, {0x044C054Au,0x044C07EAu}, {0x044C05BAu,0x044B9726u}, {0x044BDE9Cu,0x044C08EAu},
    {0x044C062Au,0x044C09EAu}, {0x044C069Au,0x044C0AEAu}, {0x044C070Au,0x044C0BEAu}, {0x044C077Au,0x044C0CEAu},
};

static volatile uint32_t g_rl_r40_cal_preset     = RL_R40_CAL_OFF;
static volatile int32_t  g_rl_r40_cal_temp       = 0;
static volatile int32_t  g_rl_r40_cal_rc         = 0;
static volatile uint32_t g_rl_r40_settle_pend    = 0u;
static volatile uint64_t g_rl_r40_settle_due_ms  = 0ULL;
static volatile uint32_t g_rl_r40_boot_stage     = 0u; /* #70 冷启动三段补刷: 1->2->3->0 */
static volatile uint64_t g_rl_r40_boot_due_ms    = 0ULL;
static int               g_rl_r40_cal_cap        = 0;
static int               g_rl_r40_src_probed     = 0;
static int               g_rl_r40_was_active     = 0;
static int               g_rl_r40_src_patched    = 0;
static uint8_t           g_rl_r40_src_ok[16];
static rl_r40_cal_hw_t   g_rl_r40_slot0_orig, g_rl_r40_slot0_exp;
static rl_r40_cal_hw_t   g_rl_r40_src_orig[16], g_rl_r40_src_exp[16];

static inline int32_t rl_r40_clamp_p(int32_t v) { return v < -30 ? -30 : (v > 30 ? 30 : v); }
static inline int32_t rl_r40_round(double v) { return rl_r82_rnd(v); }
static inline double  rl_r40_exp(double x) { return rl_r82_exp(x); }
static inline double  rl_r40_pow(double b, double e) { return rl_r82_pow(b, e); }

static void rl_r40_build_cal_hw(const rl_r40_cal_hw_t *base, rl_r40_cal_prm_t p,
                                uint32_t mon_lut, uint32_t fc_on, rl_r40_cal_hw_t *out)
{
    if (fc_on) {
        rl_r82_build_falsecolor(base->lut_ch, mon_lut, out->mtx_a, out->lut_ch);
        return;
    }
    int ma = (mon_lut > RL_R82_MON_OFF && mon_lut < RL_R82_MON_COUNT);
    int all_z = (!p.temp && !p.tint && !p.sat && !p.contrast && !p.gamma && !p.gain_r && !p.gain_g && !p.gain_b);
    if (all_z && !ma) { *out = *base; return; }

    double g_exp = (!all_z && p.gamma) ? rl_r40_pow(2.0, -(double)p.gamma * 0.015) : 1.0;
    double ck = (double)p.contrast * 0.035;
    if (!ma && !p.gamma && !p.contrast) {
        memcpy(out->lut_ch, base->lut_ch, sizeof(out->lut_ch));
    } else {
        for (uint32_t ch = 0u; ch < 3u; ++ch) {
            uint16_t prev_q = 0u;
            for (uint32_t i = 0u; i < 33u; ++i) {
                double u = (double)i / 32.0;
                if (ma) u = rl_r82_mon_picture(mon_lut, u);
                double y = ma ? rl_r82_sample_lut(base->lut_ch[ch], u) : rl_r82_c01((double)(base->lut_ch[ch][i] & 2047u) / 2047.0);
                if (!all_z) {
                    if (p.gamma) y = rl_r40_pow(y, g_exp);
                    if (ck > 0.0)      y += ck * 4.0 * y * (1.0 - y) * (y - 0.5);
                    else if (ck < 0.0) { double bl = -(double)p.contrast / 45.0; y = y * (1.0 - bl) + 0.5 * bl; }
                }
                int32_t q = rl_r40_round(rl_r82_c01(y) * 2047.0);
                uint16_t uq = (uint16_t)(q < 0 ? 0 : (q > 2047 ? 2047 : q));
                if (i > 0u && uq < prev_q) uq = prev_q;
                out->lut_ch[ch][i] = prev_q = uq;
            }
        }
    }

    double ur[3][3], mm[3][3], cm[3][3], om[3][3];
    if (all_z) {
        for (int r = 0; r < 3; ++r) for (int c = 0; c < 3; ++c) ur[r][c] = (r == c) ? 1.0 : 0.0;
    } else {
        double gr = 1.0 + (double)p.gain_r * 0.012, gg = 1.0 + (double)p.gain_g * 0.012, gb = 1.0 + (double)p.gain_b * 0.012;
        double wr = gr * (1.0 + (double)p.temp * 0.011 + (double)p.tint * 0.004);
        double wg = gg * (1.0 - (double)p.tint * 0.010);
        double wb = gb * (1.0 - (double)p.temp * 0.011 + (double)p.tint * 0.004);
        if (wr < 0.25) wr = 0.25; if (wg < 0.25) wg = 0.25; if (wb < 0.25) wb = 0.25;
        double ln = 0.299 * wr + 0.587 * wg + 0.114 * wb, ag = 0.299 * gr + 0.587 * gg + 0.114 * gb;
        if (ln > 0.01) { double cr = ag / ln; wr *= cr; wg *= cr; wb *= cr; }
        double sat = 1.0 + (double)p.sat * 0.025;
        const double lw[3] = {0.299, 0.587, 0.114}, gn[3] = {wr, wg, wb};
        for (int r = 0; r < 3; ++r) for (int c = 0; c < 3; ++c) ur[r][c] = gn[r] * ((1.0 - sat) * lw[c] + (r == c ? sat : 0.0));
    }
    rl_r82_get_gamut_mtx(ma ? mon_lut : RL_R82_MON_OFF, mm);
    for (int r = 0; r < 3; ++r) for (int c = 0; c < 3; ++c) {
        cm[r][c] = ur[r][0]*mm[0][c] + ur[r][1]*mm[1][c] + ur[r][2]*mm[2][c];
        uint16_t raw = base->mtx_a[c * 3 + r] & 0x7FFu;
        om[r][c] = (double)((raw & 0x400u) ? ((int32_t)raw - 2048) : (int32_t)raw) / 512.0;
    }
    for (int r = 0; r < 3; ++r) for (int c = 0; c < 3; ++c) {
        double acc = cm[r][0]*om[0][c] + cm[r][1]*om[1][c] + cm[r][2]*om[2][c];
        int32_t q = rl_r40_round(acc * 512.0);
        out->mtx_a[c * 3 + r] = (uint16_t)((uint32_t)(q < -1024 ? -1024 : (q > 1023 ? 1023 : q)) & 0x7FFu);
    }
}

static int rl_r40_cal_rw_at(uint32_t mtx_pa, uint32_t lut_pa, rl_r40_cal_hw_t *p, int wr)
{
    if (rl_r38_phys_rw(mtx_pa + 0x2Au, p->mtx_a, 18u, wr) != 0) return -1;
    for (uint32_t ch = 0u; ch < 3u; ++ch)
        if (rl_r38_phys_rw(lut_pa + ch * 0x50u, p->lut_ch[ch], 66u, wr) != 0) return -1;
    return 0;
}

static int rl_r40_trigger_slot0(const rl_r40_cal_hw_t *exp)
{
    int rc = rl_r40_cal_rw_at(0x044BE732u, 0x044C0EECu, (rl_r40_cal_hw_t *)(uintptr_t)exp, 1);
    if (rc == 0) {
        uint32_t slot = 0u; uint8_t dirty = 1u;
        (void)rl_r38_phys_rw(0x0441BB6Cu, &slot, 4u, 1);
        (void)rl_r38_phys_rw(0x0441BB68u, &dirty, 1u, 1);
    }
    return rc;
}

static int rl_r40_cal_ensure_factory(void)
{
    if (!g_rl_r40_cal_cap) {
        rl_r40_cal_hw_t s0;
        if (rl_r40_cal_rw_at(0x044BE732u, 0x044C0EECu, &s0, 0) != 0 ||
            s0.lut_ch[0][32] < 1024u || s0.lut_ch[1][32] < 1024u || s0.lut_ch[2][32] < 1024u) return -2;
        g_rl_r40_slot0_orig = s0;
        g_rl_r40_cal_cap = 1;
    }
    if (!g_rl_r40_src_probed) {
        uint32_t ok_n = 0u;
        for (uint32_t i = 0u; i < 16u; ++i) {
            rl_r40_cal_hw_t sn;
            int id_ok = (rl_r40_cal_rw_at(g_rl_r40_vph_srcs[i].mtx_pa, g_rl_r40_vph_srcs[i].lut_pa, &sn, 0) == 0);
            for (int k = 0; id_ok && k < 9; ++k) if (sn.mtx_a[k] != ((k % 4 == 0) ? 512u : 0u)) id_ok = 0;
            for (int c = 0; id_ok && c < 3; ++c)
                if (sn.lut_ch[c][0] != 0u || sn.lut_ch[c][16] == 0u || sn.lut_ch[c][32] < 1024u) id_ok = 0;
            g_rl_r40_src_ok[i] = (uint8_t)id_ok;
            if (id_ok) { g_rl_r40_src_orig[i] = sn; g_rl_r40_src_exp[i] = sn; ok_n++; }
        }
        if (ok_n > 0u) g_rl_r40_src_probed = 1;
        logf_("RL_R40_CAL_CAPTURE: slot0_ok=1 vph_srcs=%u/16", ok_n);
    }
    return 0;
}

static inline void rl_r40_on_str_wake(void) { g_rl_r40_was_active = 0; g_rl_r40_src_patched = 0; }

static inline int rl_r40_any_vph_active(void)
{
    return (__atomic_load_n(&g_rl_r40_cal_preset, __ATOMIC_ACQUIRE) != RL_R40_CAL_OFF ||
            __atomic_load_n(&g_rl_r40_cal_temp, __ATOMIC_ACQUIRE) != 0 ||
            __atomic_load_n(&g_rl_r82_mon_lut, __ATOMIC_ACQUIRE) != RL_R82_MON_OFF ||
            __atomic_load_n(&g_rl_r82_false_color, __ATOMIC_ACQUIRE) != 0u) ? 1 : 0;
}

static int rl_r40_cal_apply_now(void)
{
    uint32_t idx = __atomic_load_n(&g_rl_r40_cal_preset, __ATOMIC_ACQUIRE);
    int32_t  t_adj = __atomic_load_n(&g_rl_r40_cal_temp, __ATOMIC_ACQUIRE);
    uint32_t mlut = __atomic_load_n(&g_rl_r82_mon_lut, __ATOMIC_ACQUIRE) % RL_R82_MON_COUNT;
    uint32_t fc = __atomic_load_n(&g_rl_r82_false_color, __ATOMIC_ACQUIRE) ? 1u : 0u;
    int active = (idx != RL_R40_CAL_OFF || t_adj != 0 || mlut != RL_R82_MON_OFF || fc != 0u);
    if (!active && !g_rl_r40_was_active) return 0;
    int rc = rl_r40_cal_ensure_factory();
    if (rc != 0) { __atomic_store_n(&g_rl_r40_cal_rc, rc, __ATOMIC_RELEASE); return rc; }

    rl_r40_cal_prm_t p = g_rl_r40_cal_presets[(idx < RL_R40_CAL_COUNT) ? idx : 0u];
    p.temp = (int8_t)rl_r40_clamp_p((int32_t)p.temp + t_adj);

    uint32_t sel = 16u;
    (void)rl_r38_phys_rw(0x0441FD50u, &sel, 4u, 0);
    const rl_r40_cal_hw_t *base = (sel < 16u && g_rl_r40_src_ok[sel]) ? &g_rl_r40_src_orig[sel] : &g_rl_r40_slot0_orig;
    if (active) rl_r40_build_cal_hw(base, p, mlut, fc, &g_rl_r40_slot0_exp);
    else        g_rl_r40_slot0_exp = *base;

    rc = rl_r40_trigger_slot0(&g_rl_r40_slot0_exp);
    uint32_t ok_src = 0u;
    for (uint32_t i = 0u; i < 16u; ++i) {
        if (!g_rl_r40_src_ok[i]) continue;
        rl_r40_cal_hw_t pay;
        if (active) rl_r40_build_cal_hw(&g_rl_r40_src_orig[i], p, mlut, fc, &pay);
        else        pay = g_rl_r40_src_orig[i];
        if (g_rl_r40_was_active && g_rl_r40_src_patched == active &&
            memcmp(&g_rl_r40_src_exp[i], &pay, sizeof(pay)) == 0) { ok_src++; continue; }
        if (rl_r40_cal_rw_at(g_rl_r40_vph_srcs[i].mtx_pa, g_rl_r40_vph_srcs[i].lut_pa, &pay, 1) == 0) {
            g_rl_r40_src_exp[i] = pay; ok_src++;
        }
    }
    g_rl_r40_src_patched = (active && ok_src > 0u) ? 1 : 0;
    if (rc == 0) {
        int first_act = (!g_rl_r40_was_active && active);
        g_rl_r40_was_active = active;
        uint64_t now = g5_msec_now();
        __atomic_store_n(&g_rl_r40_settle_due_ms, now + 80ULL, __ATOMIC_RELAXED);
        __atomic_store_n(&g_rl_r40_settle_pend, 1u, __ATOMIC_RELEASE);
        if (first_act) {
            __atomic_store_n(&g_rl_r40_boot_due_ms, now + 1200ULL, __ATOMIC_RELAXED);
            __atomic_store_n(&g_rl_r40_boot_stage, 1u, __ATOMIC_RELEASE);
        } else if (!active) {
            __atomic_store_n(&g_rl_r40_boot_stage, 0u, __ATOMIC_RELEASE);
        }
    }
    __atomic_store_n(&g_rl_r40_cal_rc, rc, __ATOMIC_RELEASE);
    logf_("RL_R40_CAL_APPLY: preset=%u temp=%d mon=%u fc=%u active=%d sel=%u srcs=%u rc=%d",
          idx, (int)t_adj, mlut, fc, active, sel, ok_src, rc);
    return rc;
}

static inline int rl_r40_slot0_matches_exp(const uint16_t mtx[9], uint16_t pt1)
{
    if (memcmp(mtx, g_rl_r40_slot0_exp.mtx_a, 18u) == 0 && pt1 == g_rl_r40_slot0_exp.lut_ch[0][1]) return 1;
    if (g_rl_r40_src_patched) {
        for (uint32_t i = 0u; i < 16u; ++i)
            if (g_rl_r40_src_ok[i] && memcmp(mtx, g_rl_r40_src_exp[i].mtx_a, 18u) == 0 &&
                pt1 == g_rl_r40_src_exp[i].lut_ch[0][1]) return 1;
    }
    return 0;
}

static inline void rl_r40_cal_tick(uint32_t done_cnt)
{
    uint64_t now = g5_msec_now();
    if (__atomic_load_n(&g_rl_r40_settle_pend, __ATOMIC_ACQUIRE) != 0u &&
        now >= __atomic_load_n(&g_rl_r40_settle_due_ms, __ATOMIC_RELAXED)) {
        __atomic_store_n(&g_rl_r40_settle_pend, 0u, __ATOMIC_RELEASE);
        (void)rl_r40_trigger_slot0(&g_rl_r40_slot0_exp);
    }
    /* 上游 #70 (a9ab2da): 冷启动 +1.2s / +3.0s / +6.0s 三段强制核验补刷 */
    uint32_t bst = __atomic_load_n(&g_rl_r40_boot_stage, __ATOMIC_ACQUIRE);
    if (bst > 0u && bst <= 3u && now >= __atomic_load_n(&g_rl_r40_boot_due_ms, __ATOMIC_RELAXED)) {
        static const uint64_t k_nxt[4] = { 0ULL, 1800ULL, 3000ULL, 0ULL };
        __atomic_store_n(&g_rl_r40_boot_stage, (bst < 3u) ? (bst + 1u) : 0u, __ATOMIC_RELEASE);
        if (bst < 3u) __atomic_store_n(&g_rl_r40_boot_due_ms, now + k_nxt[bst], __ATOMIC_RELAXED);
        if (rl_r40_any_vph_active()) (void)rl_r40_cal_apply_now();
    }
    if ((done_cnt & 63u) != 0u || !g_rl_r40_was_active || !rl_r40_any_vph_active()) return;
    uint16_t cur[9] = {0}, pt1 = 0u;
    if (rl_r38_phys_rw(0x044BE75Cu, cur, 18u, 0) == 0 &&
        rl_r38_phys_rw(0x044C0EEEu, &pt1, 2u, 0) == 0 &&
        !rl_r40_slot0_matches_exp(cur, pt1)) {
        (void)rl_r40_cal_apply_now();
    }
}

#endif /* ZVE10_RAMLIVE */
#endif /* ASTRA_RAMLIVE_R40_CAL_H */
