#ifndef ASTRA_RAMLIVE_R80_AVCAM_PATCH_H
#define ASTRA_RAMLIVE_R80_AVCAM_PATCH_H

/*
 * SPDX-License-Identifier: GPL-3.0-only
 * Derived from nolan2628/ZVE10-Plugin (GPL-3.0): https://github.com/nolan2628/ZVE10-Plugin
 * astra_ramlive_r80_avcam_patch.h —— R80 纯内存 AWB 白平衡优先级优化与可配置 RAW 位深补丁 (12/14-bit)
 *
 * 这段代码证明什么：
 *   1. AWB 优化补丁 (PA 0x03B27174, 38B 锚点窗口经本机 nflasha3.bin 核验)：
 *      将白色优先改为 mov.w r5,#97 (4f f0 61 05)、氛围优先改为 mov.w r5,#255/-1 (4f f0 ff 05)，标准分支原厂不动；
 *   2. RAW 位深补丁严格遵循上游 Issue #116 全 5 项防偏色铁律：
 *      - 默认关闭 (mode=0，纯原厂零写入)；
 *      - 静音快门 0x44/0x4e (0x6390B26C) 与路径 B 前置分支 (0x6390B3C6) 恒保持原厂字节，严禁对 12-bit 静音强置 14-bit；
 *      - 路径 B 主分支 (0x6390B3D0) 仅当 r5==0x68 (已改为 14-bit 的 idx2) 时跳 0x6390B3A6 置位；
 *      - 保留 v1.0.7 旧变体指纹以支持任意状态干净回滚；提供 0=原厂 / 1=机械连拍14-bit / 2=机械全12-bit(高速) 三档。
 */

#ifdef ZVE10_RAMLIVE

#include <stdint.h>
#include <stddef.h>
#include <string.h>

#define RL_R80_AVCAM_PA          0x035C6000u
#define RL_R80_PA_OFF            0x60000000u
#define RL_R80_AWB_WIN_PA        (0x63B27174u - RL_R80_PA_OFF)
#define RL_R80_RAW_OBJ_PA        (0x6426B384u - RL_R80_PA_OFF)
#define RL_R80_RAW_VPTR_EXP      0x64588E88u
#define RL_R80_RAW_SRC_PA        (0x63E779A8u - RL_R80_PA_OFF)

enum {
    RL_R80_RAW_STOCK       = 0, /* 原厂默认: 机械单拍14b / 连拍12b / 静音12b */
    RL_R80_RAW_BURST_14B   = 1, /* 机械连拍/包围升级 14-bit (静音恒保持原厂 12-bit) */
    RL_R80_RAW_MECH_ALL12B = 2, /* 机械单拍与连拍全 12-bit (更小体积/更深缓存) */
    RL_R80_RAW_MODE_COUNT  = 3
};

static volatile uint32_t g_rl_r80_awb_opt    = 0u;
static volatile uint32_t g_rl_r80_raw14_mode = RL_R80_RAW_STOCK;
static volatile int      g_rl_r80_awb_hw     = 0;
static volatile int      g_rl_r80_raw_hw     = 0;

static inline uint32_t rl_r80_rd32(const uint8_t *p)
{
    return (uint32_t)p[0] | ((uint32_t)p[1] << 8) | ((uint32_t)p[2] << 16) | ((uint32_t)p[3] << 24);
}

static int rl_r80_verify_oril(void)
{
    uint32_t h0[3] = {0}, hb[2] = {0};
    return (rl_r38_phys_rw(RL_R80_AVCAM_PA, h0, 12u, 0) == 0 &&
            rl_r38_phys_rw(RL_R80_AVCAM_PA + 0xB8u, hb, 8u, 0) == 0 &&
            h0[0] == 0xEA00000Au && h0[1] == 0x4C49524Fu && h0[2] == 4u &&
            hb[0] == 0x64560700u && hb[1] == 0x000D7A20u) ? 1 : 0;
}

static int rl_r80_wr_vfy(uint32_t pa, const uint8_t *want, size_t len)
{
    uint8_t cur[40];
    if (len > sizeof(cur) || rl_r38_phys_rw(pa, cur, len, 0) != 0) return -1;
    if (memcmp(cur, want, len) == 0) return 0;
    if (rl_r38_phys_rw(pa, (void *)(uintptr_t)want, len, 1) != 0) return -2;
    return (rl_r38_phys_rw(pa, cur, len, 0) == 0 && memcmp(cur, want, len) == 0) ? 0 : -3;
}

/* ==================== 1. AWB 白平衡优先级优化补丁 ==================== */
static int rl_r80_apply_awb_opt(uint32_t enable)
{
    static const uint8_t k_win_stock[38] = {
        0x99u,0xF8u,0x21u,0x30u, 0x01u,0x2Bu,0x06u,0xD0u, 0x02u,0x2Bu,0x09u,0xD1u,
        0x94u,0xF8u,0x30u,0x59u, 0x94u,0xF8u,0x32u,0xA9u, 0x07u,0xE0u,
        0x94u,0xF8u,0x31u,0x59u, 0x94u,0xF8u,0x33u,0xA9u, 0x02u,0xE0u,
        0x4Fu,0xF0u,0x00u,0x0Au, 0x55u,0x46u
    };
    static const uint8_t k_w_pat[4] = { 0x4Fu, 0xF0u, 0x61u, 0x05u }; /* mov.w r5, #97  */
    static const uint8_t k_a_pat[4] = { 0x4Fu, 0xF0u, 0xFFu, 0x05u }; /* mov.w r5, #255 (-1) */
    uint32_t en = enable ? 1u : 0u;
    __atomic_store_n(&g_rl_r80_awb_opt, en, __ATOMIC_RELEASE);
    if (!en && !g_rl_r80_awb_hw) return 0;
    if (!rl_r80_verify_oril()) { logf_("RL_R80_AWB_ERR: ORIL mismatch"); return -2; }
    uint8_t cur[38];
    if (rl_r38_phys_rw(RL_R80_AWB_WIN_PA, cur, 38u, 0) != 0 ||
        memcmp(cur, k_win_stock, 12u) != 0 || memcmp(cur + 16u, k_win_stock + 16u, 6u) != 0 ||
        memcmp(cur + 26u, k_win_stock + 26u, 12u) != 0) {
        logf_("RL_R80_AWB_ERR: anchor mismatch"); return -3;
    }
    int w_ok = (memcmp(cur + 12u, k_win_stock + 12u, 4u) == 0 || memcmp(cur + 12u, k_w_pat, 4u) == 0);
    int a_ok = (memcmp(cur + 22u, k_win_stock + 22u, 4u) == 0 || memcmp(cur + 22u, k_a_pat, 4u) == 0);
    if (!w_ok || !a_ok) { logf_("RL_R80_AWB_ERR: unknown site bytes"); return -3; }

    const uint8_t *want_w = en ? k_w_pat : (k_win_stock + 12u);
    const uint8_t *want_a = en ? k_a_pat : (k_win_stock + 22u);
    if (rl_r80_wr_vfy(RL_R80_AWB_WIN_PA + 12u, want_w, 4u) != 0) return -4;
    if (rl_r80_wr_vfy(RL_R80_AWB_WIN_PA + 22u, want_a, 4u) != 0) {
        (void)rl_r38_phys_rw(RL_R80_AWB_WIN_PA + 12u, cur + 12u, 4u, 1);
        return -4;
    }
    g_rl_r80_awb_hw = (int)en;
    logf_("RL_R80_AWB_PATCH: en=%u (%s)", en, en ? "ambience=-1 white=+97" : "stock");
    return 0;
}

/* ==================== 2. 可配置 RAW 位深补丁 (Issue #116 修复版) ==================== */
typedef struct {
    uint32_t pa;
    uint8_t  len, vcnt, choice;
    uint8_t  stock[36];
    uint8_t  var[3][36];
} rl_r80_raw_site_t;

static uint32_t rl_r80_resolve_sgc_idx2(void)
{
    uint32_t vptr = 0u, acc_va = 0u;
    if (rl_r38_phys_rw(RL_R80_RAW_OBJ_PA, &vptr, 4u, 0) != 0 ||
        rl_r38_phys_rw(RL_R80_RAW_OBJ_PA + 0x284u, &acc_va, 4u, 0) != 0 ||
        vptr != RL_R80_RAW_VPTR_EXP || acc_va < 0x635C6000u || acc_va >= 0x646430ACu) return 0u;
    uint8_t acc[0x18];
    if (rl_r38_phys_rw(acc_va - RL_R80_PA_OFF, acc, sizeof(acc), 0) != 0) return 0u;
    uint32_t cnt = rl_r80_rd32(acc + 4u), ent = rl_r80_rd32(acc + 0x10u);
    if (cnt != 23u || ent < 0x635C6000u || ent >= 0x646430ACu) return 0u;
    return (ent - RL_R80_PA_OFF) + 2u * 0x30u;
}

static void rl_r80_fill_raw_sites(rl_r80_raw_site_t s[10], uint32_t live_pa, uint32_t mode)
{
    memset(s, 0, sizeof(rl_r80_raw_site_t) * 10u);
    int burst14 = (mode == RL_R80_RAW_BURST_14B), single12 = (mode == RL_R80_RAW_MECH_ALL12B);
    static const uint8_t u32_pat[4]  = { 0xE8u, 0x05u, 0x00u, 0x00u };
    static const uint8_t h3a6_st[8]  = { 0x01u,0x23u, 0xC4u,0xF8u,0xD0u,0x39u, 0x70u,0xBDu };
    static const uint8_t h3a6_pt[8]  = { 0x01u,0x23u, 0xC4u,0xF8u,0xD0u,0x39u, 0xE2u,0xE7u };
    static const uint8_t s348_st[4]  = { 0xC4u,0xF8u,0xD0u,0x39u };
    static const uint8_t s348_pt[4]  = { 0x00u,0xBFu,0x00u,0xBFu };
    static const uint8_t pA_st[8]    = { 0x68u,0x23u,0x02u,0xE0u,0x01u,0x23u,0x00u,0xE0u };
    static const uint8_t pA_pt[8]    = { 0x68u,0x23u,0xC4u,0xF8u,0x04u,0x35u,0x1Bu,0xE0u };
    static const uint8_t pB_st[24]   = {
        0x9Du,0x42u,0x30u,0xD0u, 0x9Fu,0xF6u,0x20u,0xFCu, 0x29u,0x46u, 0x1Fu,0xF0u,0x21u,0xF1u,
        0x00u,0x28u,0x29u,0xD0u, 0x28u,0x46u, 0xC4u,0xF8u,0x04u,0x55u
    };
    static const uint8_t pB_pt[24]   = {
        0x9Fu,0xF6u,0x22u,0xFCu, 0x29u,0x46u, 0x1Fu,0xF0u,0x23u,0xF1u, 0x60u,0xB3u,
        0x28u,0x46u, 0xC4u,0xF8u,0x04u,0x55u, 0x68u,0x2Du, 0xDFu,0xD0u, 0x00u,0xBFu
    };
    static const uint8_t pB_old[24]  = {
        0x9Du,0x42u,0x30u,0xD0u, 0x9Fu,0xF6u,0x20u,0xFCu, 0x29u,0x46u, 0x1Fu,0xF0u,0x21u,0xF1u,
        0x00u,0x28u,0x29u,0xD0u, 0xC4u,0xF8u,0x04u,0x55u, 0xDEu,0xE7u
    };
    static const uint8_t sil_st[36]  = {
        0x01u,0x9Bu, 0xC4u,0xF8u,0x04u,0x35u, 0x09u,0x4Bu, 0xEBu,0x58u, 0x93u,0xF8u,0x86u,0x30u,
        0x0Bu,0xB1u, 0xC4u,0xF8u,0x04u,0x35u, 0xD4u,0xF8u,0x04u,0x05u, 0xC4u,0xF7u,0x14u,0xFBu,
        0xC4u,0xF8u,0x88u,0x07u, 0x3Eu,0xBDu, 0x00u,0xBFu
    };
    static const uint8_t sil_old[36] = {
        0x01u,0x9Bu, 0xC4u,0xF8u,0x04u,0x35u, 0x44u,0x2Bu, 0x01u,0xD0u, 0x4Eu,0x2Bu, 0x02u,0xD1u,
        0x01u,0x23u, 0xC4u,0xF8u,0xD0u,0x39u, 0xD4u,0xF8u,0x04u,0x05u, 0xC4u,0xF7u,0x14u,0xFBu,
        0xC4u,0xF8u,0x88u,0x07u, 0x3Eu,0xBDu, 0x00u,0xBFu
    };
    /* #0/#1 rodata idx2, #2/#3 live SGC idx2 */
    s[0].pa = RL_R80_RAW_SRC_PA + 0x15u; s[0].len = 1u; s[0].stock[0] = 0x0Cu; s[0].var[0][0] = 0x0Eu; s[0].vcnt = 1u; s[0].choice = burst14 ? 1u : 0u;
    s[1].pa = RL_R80_RAW_SRC_PA + 0x1Cu; s[1].len = 4u; memcpy(s[1].var[0], u32_pat, 4u); s[1].vcnt = 1u; s[1].choice = burst14 ? 1u : 0u;
    s[2].pa = live_pa + 0x1Bu; s[2].len = 1u; s[2].stock[0] = 0x0Cu; s[2].var[0][0] = 0x0Eu; s[2].vcnt = 1u; s[2].choice = burst14 ? 1u : 0u;
    s[3].pa = live_pa + 0x28u; s[3].len = 4u; memcpy(s[3].var[0], u32_pat, 4u); s[3].vcnt = 1u; s[3].choice = burst14 ? 1u : 0u;
    /* #4 helper 0x6390b3a6, #5 single 0x6390b348, #6 pathA 0x6390b366 */
    s[4].pa = 0x6390B3A6u - RL_R80_PA_OFF; s[4].len = 8u; memcpy(s[4].stock, h3a6_st, 8u); memcpy(s[4].var[0], h3a6_pt, 8u); s[4].vcnt = 1u; s[4].choice = burst14 ? 1u : 0u;
    s[5].pa = 0x6390B348u - RL_R80_PA_OFF; s[5].len = 4u; memcpy(s[5].stock, s348_st, 4u); memcpy(s[5].var[0], s348_pt, 4u); s[5].vcnt = 1u; s[5].choice = single12 ? 1u : 0u;
    s[6].pa = 0x6390B366u - RL_R80_PA_OFF; s[6].len = 8u; memcpy(s[6].stock, pA_st, 8u);   memcpy(s[6].var[0], pA_pt, 8u);   s[6].vcnt = 1u; s[6].choice = burst14 ? 1u : 0u;
    /* #7 pathB 0x6390b3d0 (仅 r5==0x68 置位), #8 pathB_pre 0x6390b3c6 (恒原厂), #9 silent 0x6390b26c (恒原厂) */
    s[7].pa = 0x6390B3D0u - RL_R80_PA_OFF; s[7].len = 24u; memcpy(s[7].stock, pB_st, 24u); memcpy(s[7].var[0], pB_pt, 24u); memcpy(s[7].var[1], pB_old, 24u); s[7].vcnt = 2u; s[7].choice = burst14 ? 1u : 0u;
    s[8].pa = 0x6390B3C6u - RL_R80_PA_OFF; s[8].len = 2u; s[8].stock[0] = 0x36u; s[8].stock[1] = 0xD1u; s[8].var[0][0] = 0xEEu; s[8].var[0][1] = 0xE7u; s[8].vcnt = 1u; s[8].choice = 0u;
    s[9].pa = 0x6390B26Cu - RL_R80_PA_OFF; s[9].len = 36u; memcpy(s[9].stock, sil_st, 36u);
    for (int k = 0; k < 3; ++k) memcpy(s[9].var[k], sil_old, 36u);
    s[9].var[1][12] = 0x02u; s[9].var[1][13] = 0xE0u; s[9].var[2][8] = 0x00u; s[9].var[2][9] = 0xE0u;
    s[9].vcnt = 3u; s[9].choice = 0u;
}

static int rl_r80_site_known(const rl_r80_raw_site_t *s, const uint8_t *cur)
{
    if (memcmp(cur, s->stock, s->len) == 0) return 1;
    for (uint8_t k = 0u; k < s->vcnt; ++k) if (memcmp(cur, s->var[k], s->len) == 0) return 1;
    return 0;
}

static int rl_r80_apply_raw14_mode(uint32_t mode)
{
    if (mode >= RL_R80_RAW_MODE_COUNT) mode = RL_R80_RAW_STOCK;
    __atomic_store_n(&g_rl_r80_raw14_mode, mode, __ATOMIC_RELEASE);
    if (mode == RL_R80_RAW_STOCK && !g_rl_r80_raw_hw) return 0;
    if (!rl_r80_verify_oril()) { logf_("RL_R80_RAW_ERR: ORIL mismatch"); return -2; }
    uint32_t live_pa = rl_r80_resolve_sgc_idx2();
    if (!live_pa) { logf_("RL_R80_RAW_ERR: SGC idx2 resolve failed"); return -2; }
    rl_r80_raw_site_t sites[10];
    rl_r80_fill_raw_sites(sites, live_pa, mode);
    uint8_t prior[10][36];
    for (int i = 0; i < 10; ++i) {
        if (rl_r38_phys_rw(sites[i].pa, prior[i], sites[i].len, 0) != 0 || !rl_r80_site_known(&sites[i], prior[i])) {
            logf_("RL_R80_RAW_ERR: preflight mismatch site=%d pa=0x%08x", i, sites[i].pa);
            return -3;
        }
    }
    for (int i = 0; i < 10; ++i) {
        const uint8_t *want = sites[i].choice ? sites[i].var[sites[i].choice - 1u] : sites[i].stock;
        if (rl_r80_wr_vfy(sites[i].pa, want, sites[i].len) != 0) {
            for (int k = 0; k < i; ++k) (void)rl_r38_phys_rw(sites[k].pa, prior[k], sites[k].len, 1);
            logf_("RL_R80_RAW_ERR: write fail site=%d -> rolled back", i);
            return -4;
        }
    }
    g_rl_r80_raw_hw = (mode != RL_R80_RAW_STOCK) ? 1 : 0;
    logf_("RL_R80_RAW_PATCH: mode=%u (%s, silent=12b-stock)", mode,
          mode == RL_R80_RAW_BURST_14B ? "burst14b" : (mode == RL_R80_RAW_MECH_ALL12B ? "mech12b" : "stock"));
    return 0;
}

static inline void rl_r80_reset_all(void)
{
    (void)rl_r80_apply_awb_opt(0u);
    (void)rl_r80_apply_raw14_mode(RL_R80_RAW_STOCK);
}

#endif /* ZVE10_RAMLIVE */
#endif /* ASTRA_RAMLIVE_R80_AVCAM_PATCH_H */
