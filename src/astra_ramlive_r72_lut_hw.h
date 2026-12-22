#ifndef ASTRA_RAMLIVE_R72_LUT_HW_H
#define ASTRA_RAMLIVE_R72_LUT_HW_H

/*
 * SPDX-License-Identifier: GPL-3.0-only
 * Derived from nolan2628/ZVE10-Plugin (GPL-3.0): https://github.com/nolan2628/ZVE10-Plugin
 * astra_ramlive_r72_lut_hw.h —— R72v2 LIRO 硬件钩子部署 (7004B)、Ping-Pong SHM 发布与 YAP 胶片颗粒驱动
 *
 * 这段代码证明什么：
 *   1. 在零修改 /usr 与 /setting 前提下，校验 LIRO VTable A(7)/B(17) 与 EC_Dir(72) 原厂基线，
 *      部署最新 7004B 钩子至 PA 0x04724000 并建立 16KiB 共享内存 (含 #80 零表冲洗 / #125 防 DMA 风暴 / 16 槽 LRU)；
 *   2. 同步上游 8d17421 修复：YAP 颗粒校验改为 11 通道 tone 结构一致性校验，消除风格切换后颗粒无法复位的问题。
 */

#ifdef ZVE10_RAMLIVE

#include <stddef.h>
#include <stdint.h>
#include <stdlib.h>
#include <string.h>
#include "astra_ramlive_r72_lut_dec.h"
#include "astra_ramlive_r72_lut_code.h"

#define RL_R72_YAP_BASE_PA    0x044AAAA6u
#define RL_R72_YAP_BLK_SZ     0x190u

typedef struct { uint16_t apgain; uint8_t apc_mask[4]; uint8_t yld_base; } rl_r72_yap_cfg_t;

static const rl_r72_yap_cfg_t k_rl_r72_yap[5] = {
    { 100u, { 0x08u, 0x10u, 0x08u, 0x10u }, 144u }, { 140u, { 0x10u, 0x18u, 0x10u, 0x18u }, 156u },
    { 180u, { 0x14u, 0x20u, 0x14u, 0x20u }, 168u }, { 220u, { 0x18u, 0x24u, 0x18u, 0x24u }, 176u },
    { 256u, { 0x1Eu, 0x2Au, 0x1Eu, 0x2Au }, 192u },
};

static volatile int     g_rl_r72_hook_ok   = 0;
static volatile uint8_t g_rl_r72_cur_grain = 0u;

static int rl_r72_phys_wr_vfy(uint32_t pa, const void *buf, size_t len)
{
    if (rl_r38_phys_rw(pa, (void *)(uintptr_t)buf, len, 1) != 0) return -1;
    uint8_t stk[256], *rb = (len <= sizeof(stk)) ? stk : (uint8_t *)malloc(len);
    if (!rb) return -2;
    int ok = (rl_r38_phys_rw(pa, rb, len, 0) == 0 && memcmp(rb, buf, len) == 0) ? 0 : -3;
    if (rb != stk) free(rb);
    return ok;
}

static inline int rl_r72_phys_wr32(uint32_t pa, uint32_t v) { return rl_r72_phys_wr_vfy(pa, &v, 4u); }
static inline int rl_r72_phys_rd32(uint32_t pa, uint32_t *out) { return rl_r38_phys_rw(pa, out, 4u, 0); }

static int rl_r72_lut_hw_ensure_ready(void)
{
    rl_r72_color_hdr_t hdr;
    memcpy(&hdr, g_rl_r72_color_blob, sizeof(hdr));
    if (hdr.hdr_magic != RL_R72_COLOR_HDR_MAGIC || hdr.proto_ver != 1u || hdr.code_size != sizeof(g_rl_r72_color_blob)) return -1;
    int all_stock = 1, all_hook = 1;
    for (uint32_t i = 0u; i < 7u; ++i) {
        uint32_t v = 0u;
        if (rl_r72_phys_rd32(RL_R72_VMA_TO_PA(g_rl_r72_cap_vas[i]), &v) != 0) return -2;
        if (v != g_rl_r72_cap_orig[i]) all_stock = 0;
        if (v != hdr.cap_thunks[i])    all_hook = 0;
        if (v != g_rl_r72_cap_orig[i] && v != hdr.cap_thunks[i]) return -3;
    }
    for (uint32_t i = 0u; i < 17u; ++i) {
        uint32_t v = 0u, th = hdr.live_thunks[g_rl_r72_live_hidx[i]];
        if (rl_r72_phys_rd32(RL_R72_VMA_TO_PA(g_rl_r72_live_vas[i]), &v) != 0) return -2;
        if (v != g_rl_r72_live_orig[i]) all_stock = 0;
        if (v != th)                    all_hook = 0;
        if (v != g_rl_r72_live_orig[i] && v != th) return -3;
    }
    if (all_hook) {
        uint32_t ch[5] = {0}, sh[2] = {0};
        if (rl_r38_phys_rw(RL_R72_COLOR_CODE_PA, ch, 20u, 0) == 0 && rl_r38_phys_rw(RL_R72_COLOR_SHM_PA, sh, 8u, 0) == 0 &&
            ch[0] == RL_R72_COLOR_HDR_MAGIC && ch[4] == sizeof(g_rl_r72_color_blob) && sh[0] == RL_R72_COLOR_MAGIC) {
            g_rl_r72_hook_ok = 1; return 0;
        }
    }
    if (!all_stock) {
        for (uint32_t i = 0u; i < 7u; ++i)  (void)rl_r72_phys_wr32(RL_R72_VMA_TO_PA(g_rl_r72_cap_vas[i]), g_rl_r72_cap_orig[i]);
        for (uint32_t i = 0u; i < 17u; ++i) (void)rl_r72_phys_wr32(RL_R72_VMA_TO_PA(g_rl_r72_live_vas[i]), g_rl_r72_live_orig[i]);
    }
    for (uint32_t i = 0u; i < 72u; ++i) {
        uint32_t ev = 0u;
        if (rl_r72_phys_rd32(RL_R72_VMA_TO_PA(RL_R72_EC_DIR_VA + i * 4u), &ev) != 0) return -2;
        if (ev != g_rl_r72_ec_dir_orig[i]) {
            if (ev >= RL_R72_COLOR_SHM_VMA && ev < RL_R72_COLOR_SHM_VMA + 0x4000u)
                (void)rl_r72_phys_wr32(RL_R72_VMA_TO_PA(RL_R72_EC_DIR_VA + i * 4u), g_rl_r72_ec_dir_orig[i]);
            else return -4;
        }
    }
    if (rl_r72_phys_wr_vfy(RL_R72_COLOR_CODE_PA, g_rl_r72_color_blob, sizeof(g_rl_r72_color_blob)) != 0) return -5;
    rl_r72_color_shm_t *shm = (rl_r72_color_shm_t *)calloc(1u, sizeof(*shm));
    if (!shm) return -6;
    shm->proto_ver = 1u;
    memcpy(shm->orig_cap_fn, g_rl_r72_cap_orig, sizeof(shm->orig_cap_fn));
    memcpy(shm->orig_live_fn, g_rl_r72_live_unq, sizeof(shm->orig_live_fn));
    memcpy(shm->orig_ec_dir, g_rl_r72_ec_dir_orig, sizeof(shm->orig_ec_dir));
    rl_r72_fill_stock_bank(&shm->banks[0]); rl_r72_fill_stock_bank(&shm->banks[1]);
    int rc = rl_r72_phys_wr_vfy(RL_R72_COLOR_SHM_PA, shm, sizeof(*shm));
    free(shm);
    if (rc == 0) rc = rl_r72_phys_wr32(RL_R72_COLOR_SHM_PA, RL_R72_COLOR_MAGIC);
    for (uint32_t i = 0u; rc == 0 && i < 7u; ++i)  rc = rl_r72_phys_wr32(RL_R72_VMA_TO_PA(g_rl_r72_cap_vas[i]), hdr.cap_thunks[i]);
    for (uint32_t i = 0u; rc == 0 && i < 17u; ++i) rc = rl_r72_phys_wr32(RL_R72_VMA_TO_PA(g_rl_r72_live_vas[i]), hdr.live_thunks[g_rl_r72_live_hidx[i]]);
    g_rl_r72_hook_ok = (rc == 0) ? 1 : 0;
    logf_("RL_R72_LUT_HOOK_INSTALL: rc=%d blob=%u code=0x%x shm=0x%x", rc, (unsigned)sizeof(g_rl_r72_color_blob), RL_R72_COLOR_CODE_PA, RL_R72_COLOR_SHM_PA);
    return rc;
}

static int rl_r72_lut_hw_publish_entry(const uint8_t *e, uint32_t ver, uint32_t esz, int32_t ovr_str10, int activate)
{
    if (!activate) return g_rl_r72_hook_ok ? rl_r72_phys_wr32(RL_R72_COLOR_SHM_PA + (uint32_t)offsetof(rl_r72_color_shm_t, mode), 0u) : 0;
    int rc = rl_r72_lut_hw_ensure_ready();
    if (rc != 0) return rc;
    uint32_t cur_b = 0u, cur_g = 0u;
    if (rl_r72_phys_rd32(RL_R72_COLOR_SHM_PA + (uint32_t)offsetof(rl_r72_color_shm_t, active_bank), &cur_b) != 0 ||
        rl_r72_phys_rd32(RL_R72_COLOR_SHM_PA + (uint32_t)offsetof(rl_r72_color_shm_t, generation),  &cur_g) != 0) return -2;
    uint32_t nxt_b = (cur_b ^ 1u) & 1u, nxt_g = cur_g + 1u;
    rl_r72_color_bank_t bank;
    if (rl_r72_decode_zplook_entry(e, ver, esz, ovr_str10, nxt_g, &bank) != 0) return -7;
    uint32_t bpa = RL_R72_COLOR_SHM_PA + (uint32_t)offsetof(rl_r72_color_shm_t, banks[0]) + nxt_b * (uint32_t)sizeof(bank);
    if (rl_r72_phys_wr_vfy(bpa, &bank, sizeof(bank)) != 0) return -8;
    if (rl_r72_phys_wr32(RL_R72_COLOR_SHM_PA + (uint32_t)offsetof(rl_r72_color_shm_t, active_bank), nxt_b) != 0) return -8;
    if (rl_r72_phys_wr32(RL_R72_COLOR_SHM_PA + (uint32_t)offsetof(rl_r72_color_shm_t, generation),  nxt_g) != 0) return -8;
    return rl_r72_phys_wr32(RL_R72_COLOR_SHM_PA + (uint32_t)offsetof(rl_r72_color_shm_t, mode), 1u);
}

static int rl_r72_u16_uniform(const uint8_t *p, uint32_t cnt, int check_val, uint16_t exp)
{
    uint8_t lo = check_val ? (uint8_t)exp : p[0], hi = check_val ? (uint8_t)(exp >> 8) : p[1];
    for (uint32_t i = 0u; i < cnt; ++i) if (p[i * 2u] != lo || p[i * 2u + 1u] != hi) return 0;
    return 1;
}

static int rl_r72_apply_yap_grain(uint8_t lv)
{
    if (lv > 5u) lv = 0u;
    if (lv == 0u && g_rl_r72_cur_grain == 0u) return 0;
    uint8_t cur[RL_R72_YAP_BLK_SZ];
    if (rl_r38_phys_rw(RL_R72_YAP_BASE_PA, cur, sizeof(cur), 0) != 0) return -1;
    if (cur[0x26] != 1u || cur[0x27] != 1u || cur[0x2c] != 1u || cur[0x2d] != 1u ||
        !rl_r72_u16_uniform(cur + 0x0beu, 11u, 0, 0u) || !rl_r72_u16_uniform(cur + 0x0e4u, 11u, 0, 0u) ||
        !rl_r72_u16_uniform(cur + 0x110u, 11u, 0, 0u) || !rl_r72_u16_uniform(cur + 0x13cu, 11u, 0, 0u) ||
        !rl_r72_u16_uniform(cur + 0x15cu,  6u, 1, 1u)) return -2;
    uint8_t apg[22], apm[6] = {0,0,0,0,1,1}, cor0[22] = {2,0,2,0,2,0,3,0,4,0,4,0,5,0,6,0,8,0,12,0,12,0}, cor1[4] = {16,0,24,0}, acm[12], yld = 0x80u;
    uint16_t gv = (lv == 0u) ? 0x40u : k_rl_r72_yap[lv - 1u].apgain, av = (lv == 0u) ? 2u : 1u;
    for (int i = 0; i < 11; ++i) { apg[i * 2] = (uint8_t)gv; apg[i * 2 + 1] = (uint8_t)(gv >> 8); }
    for (int i = 0; i < 6;  ++i) { acm[i * 2] = (uint8_t)av; acm[i * 2 + 1] = 0u; }
    if (lv > 0u) {
        memcpy(apm, k_rl_r72_yap[lv - 1u].apc_mask, 4u);
        memset(cor0, 0, sizeof(cor0)); memset(cor1, 0, sizeof(cor1)); yld = k_rl_r72_yap[lv - 1u].yld_base;
    }
    const struct { uint32_t off; const void *p; size_t n; } ops[8] = {
        {0x000u, apg, 22u}, {0x028u, apm, 6u}, {0x03cu, cor0, 22u}, {0x06cu, cor1, 4u},
        {0x07cu, cor0, 22u}, {0x0a0u, cor1, 4u}, {0x0b4u, &yld, 1u}, {0x17au, acm, 12u}
    };
    for (int i = 0; i < 8; ++i)
        if (memcmp(cur + ops[i].off, ops[i].p, ops[i].n) != 0 && rl_r72_phys_wr_vfy(RL_R72_YAP_BASE_PA + ops[i].off, ops[i].p, ops[i].n) != 0) return -3;
    g_rl_r72_cur_grain = lv;
    return 0;
}

#endif /* ZVE10_RAMLIVE */
#endif /* ASTRA_RAMLIVE_R72_LUT_HW_H */
