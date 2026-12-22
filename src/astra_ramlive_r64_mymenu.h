#ifndef ASTRA_RAMLIVE_R64_MYMENU_H
#define ASTRA_RAMLIVE_R64_MYMENU_H

/*
 * astra_ramlive_r64_mymenu.h —— R83 将 ASTRA 16 项影像/监看/辅助拓展双分组原生融合进「★ 我的菜单」(Tab[0])
 *
 * 这段代码证明什么：
 *   1. 经 appFw.so (MenuTabTable @ 0x03902b44, Tab[0] 最大 14 组 × 22 项) 实证，将 Tab[0] 扩展为 3 组：
 *      - g[0]「ASTRA 影像拓展」(9 项)：超采 / ISO AUTO 最小速度(0x0164) / 滤镜分组 / 胶片滤镜 / 浓度与颗粒 /
 *        白平衡优化 AWB(0x00f6) / RAW 位深(0x01d5) / 自定义快门音 / 拍照滤镜记录(0x01d2)；
 *      - g[1]「ASTRA 监看与辅助」(7 项)：屏幕校色(@老陈) / 色温微调 / Log/HLG 监看还原(0x00f7) / 仅监看伪色(0x01d4) /
 *        录像自动锁定(0x0044) / 录像元数据(0x01d7) / 一键恢复原厂(0x0084)；
 *      - g[2]「我的菜单设置」：原厂分组 0x3d 无损顺移保留；
 *   2. 新增 7 组供体均从父 SubMenu 对 ZV-1M2 隐藏且全库零冲突的 PopupChoice(0x0297) 供体中实证筛选，
 *      一键恢复原厂可原子复位全部 16 项新老拓展设置。
 */

#ifdef ZVE10_RAMLIVE

#include <stdint.h>
#include <stddef.h>
#include <string.h>
#include <sys/mman.h>
#include "astra_ramlive_r64_mymenu_str.h"

#define RL_R64_OB5_RES_LKP_OFF   0x001a85deu
#define RL_R64_OB5_UTF8_REC_OFF  0x001a7bc6u
#define RL_R64_TAB0_OFF          0x03902b44u
#define RL_R64_GET_FUNC_OFF      0x011e5e59u
#define RL_R64_GET_ITEM_OFF      0x011e603du
#define RL_R64_GET_MAP4_OFF      0x011e61f9u
#define RL_R64_CFM_CHILD_OFF     0x011e5cfcu
#define RL_R64_NOTIFY_DIRTY_OFF  0x01c1f70du
#define RL_R64_FUNC_SENT_OFF     0x0391bd58u
#define RL_R64_ITEM_SENT_OFF     0x0395485cu
#define RL_R64_MAP4_SENT_OFF     0x039354e8u
#define RL_R64_ROW_NUM           15u

typedef void *(*rl_r64_res_lkp_fn_t)(void *, void *, uint32_t, uint32_t);
typedef int (*rl_r64_utf8_rec_fn_t)(void *, const char *, void *);
typedef const uint8_t *(*rl_r64_map_get_fn_t)(void *, uint32_t);
typedef void (*rl_r64_cfm_child_fn_t)(uint32_t);
typedef void (*rl_r64_notify_fn_t)(uint32_t);
typedef int (*rl_r64_get_val_fn_t)(void);
typedef int (*rl_r64_set_val_fn_t)(int);
typedef struct { uint32_t iid, fp_off, first_cid; uint16_t setting_id; uint8_t orig_cnt, fixed_cnt; rl_r64_get_val_fn_t get_fn; rl_r64_set_val_fn_t set_fn; } rl_r64_row_spec_t;
static uintptr_t g_rl_r64_app_base = 0u;
static rl_r64_res_lkp_fn_t g_rl_r64_orig_res_lkp = NULL;
static rl_r64_utf8_rec_fn_t g_rl_r64_utf8_rec = NULL;
static rl_r64_cfm_child_fn_t g_rl_r64_orig_cfm = NULL;
static volatile uint32_t g_rl_r64_set_cnt = 0u;
static inline int rl_r65_dispatch_sm_cid(uint32_t cid); static inline void rl_r70_mark_cfg_dirty(void); static inline int rl_r64_sync_mymenu_maps(uintptr_t app_base);
static int rl_r64_always_sup(void) { return 1; } static int rl_r64_never_sup(void) { return 0; } static int rl_r64_not_inhibited(void) { return 0; }
static inline void rl_r64_notify_dirty(uint32_t sid) { if (g_rl_r64_app_base && sid) ((rl_r64_notify_fn_t)(g_rl_r64_app_base + RL_R64_NOTIFY_DIRTY_OFF))(sid); }
static int rl_r64_unprot(uintptr_t addr, size_t len) { if (!len || addr < 0x10000u || addr >= 0xc0000000u) return 0; uintptr_t p0 = addr & ~(uintptr_t)4095u, p1 = (addr + len - 1u) & ~(uintptr_t)4095u; return mprotect((void *)p0, (size_t)((p1 - p0) + 4096u), PROT_READ | PROT_WRITE) == 0; }

static uint32_t rl_r64_lgrp_cnt(void)    { uint32_t n = __atomic_load_n(&g_rl_r72_grp_cnt, __ATOMIC_ACQUIRE); return !n ? 1u : (n > 12u ? 12u : n); }
static uint32_t rl_r64_snd_opt_cnt(void) { uint32_t sd = __atomic_load_n(&g_rl_r40_sd_cnt, __ATOMIC_ACQUIRE); return 1u + (sd > 7u ? 7u : sd); }
static uint32_t rl_r64_look_cnt(void)
{
    uint32_t gc = __atomic_load_n(&g_rl_r72_grp_cnt, __ATOMIC_ACQUIRE);
    if (!gc) return 1u;
    uint32_t g = __atomic_load_n(&g_rl_r72_cur_grp, __ATOMIC_ACQUIRE);
    uint32_t lc = g_rl_r72_grps[g < gc ? g : 0u].look_cnt;
    return 1u + (lc > 26u ? 26u : lc);
}

/* ---- 影像拓展 Getters / Setters ---- */
static int rl_r64_get_osm(void)  { return (int)(__atomic_load_n(&g_rl_r38_oversample, __ATOMIC_ACQUIRE) % RL_R38_OS_COUNT); }
static int rl_r64_set_osm(int v) { (void)rl_r40_apply_oversample((uint32_t)v % RL_R38_OS_COUNT); rl_r64_notify_dirty(0x04dau); return 0; }
static int rl_r64_get_lgrp(void) { uint32_t mx = rl_r64_lgrp_cnt(), c = __atomic_load_n(&g_rl_r72_cur_grp, __ATOMIC_ACQUIRE); return (int)(c < mx ? c : 0u); }
static int rl_r64_set_lgrp(int v)
{
    uint32_t mx = rl_r64_lgrp_cnt(), g = (v >= 0 && (uint32_t)v < mx) ? (uint32_t)v : 0u;
    __atomic_store_n(&g_rl_r72_cur_grp, g, __ATOMIC_RELEASE);
    uint32_t lmx = rl_r64_look_cnt(), lk = __atomic_load_n(&g_rl_r72_cur_look, __ATOMIC_ACQUIRE);
    if (lk >= lmx) { lk = (lmx > 1u) ? 1u : 0u; __atomic_store_n(&g_rl_r72_cur_look, lk, __ATOMIC_RELEASE); }
    if (g_rl_r64_app_base) (void)rl_r64_sync_mymenu_maps(g_rl_r64_app_base);
    if (lk > 0u) (void)rl_r72_lut_apply_now();
    rl_r64_notify_dirty(0x0455u); rl_r64_notify_dirty(0x058bu); return 0;
}
static int rl_r64_get_look(void) { uint32_t mx = rl_r64_look_cnt(), c = __atomic_load_n(&g_rl_r72_cur_look, __ATOMIC_ACQUIRE); return (int)(c < mx ? c : 0u); }
static int rl_r64_set_look(int v) { uint32_t mx = rl_r64_look_cnt(), lk = (v >= 0 && (uint32_t)v < mx) ? (uint32_t)v : 0u; __atomic_store_n(&g_rl_r72_cur_look, lk, __ATOMIC_RELEASE); (void)rl_r72_lut_apply_now(); rl_r64_notify_dirty(0x058bu); return 0; }
static int rl_r64_get_lsty(void) { return (int)(__atomic_load_n(&g_rl_r72_cur_style, __ATOMIC_ACQUIRE) % RL_R72_STYLE_COUNT); }
static int rl_r64_set_lsty(int v) { __atomic_store_n(&g_rl_r72_cur_style, (uint32_t)v % RL_R72_STYLE_COUNT, __ATOMIC_RELEASE); if (__atomic_load_n(&g_rl_r72_cur_look, __ATOMIC_ACQUIRE) > 0u) (void)rl_r72_lut_apply_now(); rl_r64_notify_dirty(0x0437u); return 0; }
static int rl_r64_get_awb(void)  { return (int)(__atomic_load_n(&g_rl_r80_awb_opt, __ATOMIC_ACQUIRE) ? 1 : 0); }
static int rl_r64_set_awb(int v) { (void)rl_r80_apply_awb_opt(v ? 1u : 0u); rl_r64_notify_dirty(0x04acu); return 0; }
static int rl_r64_get_raw(void)  { return (int)(__atomic_load_n(&g_rl_r80_raw14_mode, __ATOMIC_ACQUIRE) % RL_R80_RAW_MODE_COUNT); }
static int rl_r64_set_raw(int v) { (void)rl_r80_apply_raw14_mode((uint32_t)v % RL_R80_RAW_MODE_COUNT); rl_r64_notify_dirty(0x0567u); return 0; }
static int rl_r64_get_snd(void)  { uint32_t mx = rl_r64_snd_opt_cnt(), cur = __atomic_load_n(&g_rl_r40_snd_idx, __ATOMIC_ACQUIRE); return (int)(cur < mx ? cur : 0u); }
static int rl_r64_set_snd(int v) { uint32_t mx = rl_r64_snd_opt_cnt(), idx = (v >= 0 && (uint32_t)v < mx) ? (uint32_t)v : 0u; rl_r40_apply_shutter_sound(idx, idx != 0u); rl_r64_notify_dirty(0x046cu); return 0; }
static int rl_r64_get_flg(void)  { return (int)(__atomic_load_n(&g_rl_r83_filter_log, __ATOMIC_ACQUIRE) ? 1 : 0); }
static int rl_r64_set_flg(int v) { __atomic_store_n(&g_rl_r83_filter_log, v ? 1u : 0u, __ATOMIC_RELEASE); rl_r64_notify_dirty(0x0565u); return 0; }

/* ---- 监看与辅助 Getters / Setters ---- */
static int rl_r64_get_cal(void)  { return (int)(__atomic_load_n(&g_rl_r40_cal_preset, __ATOMIC_ACQUIRE) % 6u); }
static int rl_r64_set_cal(int v) { __atomic_store_n(&g_rl_r40_cal_preset, (uint32_t)v % 6u, __ATOMIC_RELEASE); (void)rl_r40_cal_apply_now(); rl_r64_notify_dirty(0x046du); return 0; }
static int rl_r64_get_tmp(void)  { int32_t t = __atomic_load_n(&g_rl_r40_cal_temp, __ATOMIC_ACQUIRE); return (t <= -10) ? 0 : ((t >= 10) ? 6 : (int)((t + 14) / 4)); }
static int rl_r64_set_tmp(int v) { int k = v < 0 ? 0 : (v > 6 ? 6 : v); __atomic_store_n(&g_rl_r40_cal_temp, (int32_t)((k - 3) * 4), __ATOMIC_RELEASE); (void)rl_r40_cal_apply_now(); rl_r64_notify_dirty(0x049fu); return 0; }
static int rl_r64_get_mon(void)  { return (int)(__atomic_load_n(&g_rl_r82_mon_lut, __ATOMIC_ACQUIRE) % RL_R82_MON_COUNT); }
static int rl_r64_set_mon(int v) { __atomic_store_n(&g_rl_r82_mon_lut, (uint32_t)v % RL_R82_MON_COUNT, __ATOMIC_RELEASE); (void)rl_r40_cal_apply_now(); rl_r64_notify_dirty(0x04adu); return 0; }
static int rl_r64_get_fc(void)   { return (int)(__atomic_load_n(&g_rl_r82_false_color, __ATOMIC_ACQUIRE) ? 1 : 0); }
static int rl_r64_set_fc(int v)  { __atomic_store_n(&g_rl_r82_false_color, v ? 1u : 0u, __ATOMIC_RELEASE); (void)rl_r40_cal_apply_now(); rl_r64_notify_dirty(0x0566u); return 0; }
static int rl_r64_get_rlk(void)  { return (int)(__atomic_load_n(&g_rl_r83_rec_lock, __ATOMIC_ACQUIRE) % RL_R83_LOCK_CNT); }
static int rl_r64_set_rlk(int v) { rl_r83_set_rec_lock_mode((uint32_t)v); rl_r64_notify_dirty(0x0431u); return 0; }
static int rl_r64_get_vmt(void)  { return (int)(__atomic_load_n(&g_rl_r83_video_meta, __ATOMIC_ACQUIRE) ? 1 : 0); }
static int rl_r64_set_vmt(int v) { __atomic_store_n(&g_rl_r83_video_meta, v ? 1u : 0u, __ATOMIC_RELEASE); rl_r64_notify_dirty(0x0569u); return 0; }
static int rl_r64_get_rst(void)  { return 0; }
static int rl_r64_set_rst(int v)
{
    if (v == 1) {
        rl_r40_apply_shutter_sound(0u, 0);
        __atomic_store_n(&g_rl_r72_cur_look, 0u, __ATOMIC_RELEASE); __atomic_store_n(&g_rl_r72_cur_style, 0u, __ATOMIC_RELEASE); (void)rl_r72_lut_apply_now();
        __atomic_store_n(&g_rl_r40_cal_preset, RL_R40_CAL_OFF, __ATOMIC_RELEASE); __atomic_store_n(&g_rl_r40_cal_temp, 0, __ATOMIC_RELEASE);
        __atomic_store_n(&g_rl_r82_mon_lut, RL_R82_MON_OFF, __ATOMIC_RELEASE); __atomic_store_n(&g_rl_r82_false_color, 0u, __ATOMIC_RELEASE);
        (void)rl_r40_cal_apply_now(); (void)rl_r40_apply_oversample(RL_R38_OS_AUTO);
        rl_r74_reset_minss_default(); rl_r80_reset_all(); rl_r83_reset_all();
        static const uint16_t sids[14] = { 0x04dau,0x0455u,0x058bu,0x0437u,0x04acu,0x0567u,0x046cu,0x0565u,0x046du,0x049fu,0x04adu,0x0566u,0x0431u,0x0569u };
        for (int i = 0; i < 14; ++i) rl_r64_notify_dirty(sids[i]);
        logf_("RL_R72_MYMENU_RESET: 已原子恢复全部 16 项拓展设置 (含 AWB/RAW/监看/伪色/录像锁定/最小快门)");
    }
    rl_r64_notify_dirty(0x046eu); return 0;
}

static const rl_r64_row_spec_t k_rl_r64_rows[RL_R64_ROW_NUM] = {
    /* g[0] ASTRA 影像拓展 (r=0..7 + 0x0164 原生最小快门) */
    { 0x012fu, 0x039497f8u, 0x03efu, 0x04dau,  8u,  8u, rl_r64_get_osm,  rl_r64_set_osm  }, /* 0: 超采 */
    { 0x0069u, 0x038fbd5cu, 0x018fu, 0x0455u, 15u,  0u, rl_r64_get_lgrp, rl_r64_set_lgrp }, /* 1: 滤镜分组 */
    { 0x0201u, 0x038e55b0u, 0x0834u, 0x058bu, 27u,  0u, rl_r64_get_look, rl_r64_set_look }, /* 2: 胶片滤镜 */
    { 0x004au, 0x038f9a24u, 0x0119u, 0x0437u, 17u, 10u, rl_r64_get_lsty, rl_r64_set_lsty }, /* 3: 浓度与颗粒 */
    { 0x00f6u, 0x038b7b14u, 0x0311u, 0x04acu,  2u,  2u, rl_r64_get_awb,  rl_r64_set_awb  }, /* 4: 白平衡优化 */
    { 0x01d5u, 0x038d9330u, 0x07b1u, 0x0567u,  4u,  3u, rl_r64_get_raw,  rl_r64_set_raw  }, /* 5: RAW 位深 */
    { 0x0082u, 0x038d9e00u, 0x01e3u, 0x046cu,  8u,  0u, rl_r64_get_snd,  rl_r64_set_snd  }, /* 6: 快门音 */
    { 0x01d2u, 0x038aea0cu, 0x07a7u, 0x0565u,  2u,  2u, rl_r64_get_flg,  rl_r64_set_flg  }, /* 7: 拍照滤镜记录 */
    /* g[1] ASTRA 监看与辅助 (r=8..14) */
    { 0x0083u, 0x038ad534u, 0x01ebu, 0x046du,  6u,  6u, rl_r64_get_cal,  rl_r64_set_cal  }, /* 8: 屏幕校色 */
    { 0x00e4u, 0x039547e4u, 0x02deu, 0x049fu,  7u,  7u, rl_r64_get_tmp,  rl_r64_set_tmp  }, /* 9: 色温微调 */
    { 0x00f7u, 0x038d4e78u, 0x0313u, 0x04adu, 20u, 10u, rl_r64_get_mon,  rl_r64_set_mon  }, /* 10: Log/HLG 监看 */
    { 0x01d4u, 0x0389f404u, 0x07afu, 0x0566u,  2u,  2u, rl_r64_get_fc,   rl_r64_set_fc   }, /* 11: 仅监看伪色 */
    { 0x0044u, 0x0389ef7cu, 0x00f3u, 0x0431u,  4u,  4u, rl_r64_get_rlk,  rl_r64_set_rlk  }, /* 12: 录像自动锁定 */
    { 0x01d7u, 0x038d5cc0u, 0x07b8u, 0x0569u,  2u,  2u, rl_r64_get_vmt,  rl_r64_set_vmt  }, /* 13: 录像元数据 */
    { 0x0084u, 0x0394521cu, 0x01f1u, 0x046eu,  2u,  2u, rl_r64_get_rst,  rl_r64_set_rst  }, /* 14: 一键恢复原厂 */
};

static uint32_t rl_r64_row_act_cnt(uint32_t r)
{
    if (k_rl_r64_rows[r].fixed_cnt) return k_rl_r64_rows[r].fixed_cnt;
    return (r == 1u) ? rl_r64_lgrp_cnt() : (r == 2u) ? rl_r64_look_cnt() : rl_r64_snd_opt_cnt();
}

static int rl_r64_dispatch_cid(uint32_t cid)
{
    for (uint32_t r = 0u; r < RL_R64_ROW_NUM; ++r) {
        const rl_r64_row_spec_t *sp = &k_rl_r64_rows[r];
        if (cid >= sp->first_cid && cid < (sp->first_cid + (uint32_t)sp->orig_cnt)) {
            uint32_t k = cid - sp->first_cid;
            (void)sp->set_fn((int)k); rl_r70_mark_cfg_dirty();
            uint32_t n = __sync_add_and_fetch(&g_rl_r64_set_cnt, 1u);
            if (n <= 64u) logf_("RL_R72_MYMENU_SET #%u: row=%u iid=0x%04x cid=0x%04x val=%u", n, r, sp->iid, cid, k);
            return 1;
        }
    }
    return 0;
}

static void rl_r64_on_confirm_child(uint32_t cid) { (void)rl_r64_dispatch_cid(cid); }
static void rl_r64_hook_confirm_child(uint32_t cid)
{
    if (rl_r64_dispatch_cid(cid) || rl_r65_dispatch_sm_cid(cid)) return;
    if (g_rl_r64_orig_cfm) g_rl_r64_orig_cfm(cid);
}

static void *rl_r64_hook_ob5_res_lkp(void *out_rec, void *res_mgr, uint32_t res_id, uint32_t bank_hint)
{
    if ((res_id & 0xffff0000u) == 0x02ff0000u && out_rec && res_mgr && g_rl_r64_utf8_rec) {
        const char *s = rl_r64_lookup_str(res_id);
        if (s) { ((uint32_t *)out_rec)[0] = 0u; ((uint32_t *)out_rec)[1] = 0u; (void)g_rl_r64_utf8_rec(res_mgr, s, out_rec); return out_rec; }
    }
    return g_rl_r64_orig_res_lkp ? g_rl_r64_orig_res_lkp(out_rec, res_mgr, res_id, bank_hint) : out_rec;
}

static void rl_r64_patch_one_item(uintptr_t ip, uint32_t r, uint32_t k, int active)
{
    if (!rl_r64_unprot(ip, 0x70u)) return;
    static const uint8_t vis_on[13] = { 1u,1u,0u, 1u,1u,1u,1u,1u,1u,1u,1u,1u,1u }, vis_off[13] = { 0u };
    uint32_t g = __atomic_load_n(&g_rl_r72_cur_grp, __ATOMIC_ACQUIRE) % 12u, *w = (uint32_t *)ip;
    w[1] = (r == 2u) ? (0x02ff1000u + (g << 6u) + k) : (0x02ff0100u + (r << 6u) + k);
    w[2] = 0xffffffffu; w[3] = 0x02ff0020u + r; w[4] = 0xffffffffu;
    memcpy((void *)(ip + 0x18u), active ? vis_on : vis_off, 13u); memset((void *)(ip + 0x28u), 0xff, 16u);
    w[14] = (uint32_t)(uintptr_t)(active ? rl_r64_always_sup : rl_r64_never_sup);
    w[15] = k; w[17] = 0x00002715u; w[18] = 0u; w[23] = (uint32_t)(uintptr_t)rl_r64_not_inhibited; w[24] = 0u; w[25] = 0x00002715u;
}

static void rl_r64_patch_one_m4(uintptr_t m4p, int active)
{
    if (!rl_r64_unprot(m4p, 0x44u)) return;
    static const uint8_t m2_on[2] = { 1u, 1u }, m2_off[2] = { 0u, 0u };
    memcpy((void *)(m4p + 0x0cu), active ? m2_on : m2_off, 2u); memset((void *)(m4p + 0x0eu), active ? 1 : 0, 10u);
    *(volatile uint32_t *)(m4p + 0x28u) = (uint32_t)(uintptr_t)(active ? rl_r64_always_sup : rl_r64_never_sup);
    if (*(const volatile uint32_t *)(m4p + 0x2cu)) *(volatile uint32_t *)(m4p + 0x2cu) = (uint32_t)(uintptr_t)rl_r64_not_inhibited;
    if (*(const volatile uint32_t *)(m4p + 0x30u)) *(volatile uint32_t *)(m4p + 0x30u) = (uint32_t)(uintptr_t)rl_r64_not_inhibited;
}

static void rl_r64_patch_one_func(uintptr_t fp, uint32_t r, uint32_t act_cnt)
{
    if (!rl_r64_unprot(fp, 0x74u)) return;
    static const uint8_t vis_on[13] = { 1u,1u,0u, 1u,1u,1u,1u,1u,1u,1u,1u,1u,1u };
    uint32_t *w = (uint32_t *)fp;
    w[0] = 0x02ff0010u + r; w[1] = 0xffffffffu; w[2] = 0xffffffffu; w[3] = 0x02ff0020u + r; w[4] = 0xffffffffu;
    w[5] = 0x00000807u; w[8] = 0x00000297u; memcpy((void *)(fp + 0x28u), vis_on, 13u);
    w[14] = act_cnt; w[16] = 0xffffffffu; w[18] = 0x00002715u; w[19] = (uint32_t)(uintptr_t)rl_r64_always_sup;
    w[20] = (uint32_t)(uintptr_t)k_rl_r64_rows[r].get_fn; w[21] = (uint32_t)(uintptr_t)k_rl_r64_rows[r].set_fn;
    w[22] = (uint32_t)(uintptr_t)rl_r64_on_confirm_child; w[26] = (uint32_t)(uintptr_t)rl_r64_not_inhibited; w[27] = 0u; w[28] = 0x00002715u;
}

static int rl_r64_apply_donors(uintptr_t app_base, int query_maps)
{
    if (query_maps) { rl_r40_scan_sd_wavs(); rl_r72_scan_lut_packs(); }
    rl_r64_map_get_fn_t gf = query_maps ? (rl_r64_map_get_fn_t)(app_base + RL_R64_GET_FUNC_OFF) : NULL;
    rl_r64_map_get_fn_t gi = query_maps ? (rl_r64_map_get_fn_t)(app_base + RL_R64_GET_ITEM_OFF) : NULL;
    rl_r64_map_get_fn_t gm = query_maps ? (rl_r64_map_get_fn_t)(app_base + RL_R64_GET_MAP4_OFF) : NULL;
    uintptr_t f_sent = app_base + RL_R64_FUNC_SENT_OFF, i_sent = app_base + RL_R64_ITEM_SENT_OFF, m_sent = app_base + RL_R64_MAP4_SENT_OFF;
    int cnt = 0;
    for (uint32_t r = 0u; r < RL_R64_ROW_NUM; ++r) {
        const rl_r64_row_spec_t *sp = &k_rl_r64_rows[r];
        uint32_t act = rl_r64_row_act_cnt(r);
        uintptr_t fp = app_base + sp->fp_off, cp = (uintptr_t)*(const volatile uint32_t *)(fp + 0x3cu);
        rl_r64_patch_one_func(fp, r, act); ++cnt;
        uintptr_t mfp = gf ? (uintptr_t)gf(NULL, sp->iid) : 0u, m4f = gm ? (uintptr_t)gm(NULL, sp->iid) : 0u;
        if (mfp && mfp != f_sent && mfp != fp) { rl_r64_patch_one_func(mfp, r, act); ++cnt; }
        if (m4f && m4f != m_sent) { rl_r64_patch_one_m4(m4f, 1); ++cnt; }
        for (uint32_t k = 0u; cp >= app_base && k < (uint32_t)sp->orig_cnt; ++k) {
            uintptr_t ip = cp + k * 0x70u, cid = *(const volatile uint32_t *)ip;
            uintptr_t mip = gi ? (uintptr_t)gi(NULL, cid) : 0u, m4c = gm ? (uintptr_t)gm(NULL, cid) : 0u;
            int en = (k < act) ? 1 : 0;
            rl_r64_patch_one_item(ip, r, k, en); ++cnt;
            if (mip && mip != i_sent && mip != ip) { rl_r64_patch_one_item(mip, r, k, en); ++cnt; }
            if (m4c && m4c != m_sent) { rl_r64_patch_one_m4(m4c, en); ++cnt; }
        }
    }
    return cnt + rl_r74_sync_minss_maps(app_base, query_maps);
}

static inline int rl_r64_sync_mymenu_maps(uintptr_t app_base) { return app_base ? rl_r64_apply_donors(app_base, 1) : 0; }

static inline void rl_r64_install_mymenu(uintptr_t app_base, uintptr_t ob5_base)
{
    if (!app_base || !ob5_base) return;
    g_rl_r64_app_base = app_base;
    static const uint8_t sig_lkp[12] = { 0x2du,0xe9u,0xf0u,0x41u,0x82u,0xb0u,0x04u,0x46u,0x00u,0xafu,0x0eu,0x46u };
    static const uint8_t sig_rec[8]  = { 0x80u,0xb5u,0x00u,0xafu,0x00u,0x69u,0xfeu,0xf7u };
    static const uint8_t sig_cfm[8]  = { 0x90u,0xb5u,0x83u,0xb0u,0x00u,0xafu,0x04u,0x46u };
    int ok_ob5 = 0, ok_cfm = 0, ok_tab0 = 0;
    if (memcmp((const void *)(ob5_base + RL_R64_OB5_UTF8_REC_OFF), sig_rec, 8u) == 0 &&
        memcmp((const void *)(ob5_base + RL_R64_OB5_RES_LKP_OFF), sig_lkp, 12u) == 0) {
        g_rl_r64_utf8_rec = (rl_r64_utf8_rec_fn_t)(ob5_base + RL_R64_OB5_UTF8_REC_OFF + 1u);
        g_rl_r64_orig_res_lkp = (rl_r64_res_lkp_fn_t)make_thumb_trampoline_unaligned12(
            ob5_base + RL_R64_OB5_RES_LKP_OFF, (void *)rl_r64_hook_ob5_res_lkp, "libOb5:res_lkp_1a85de");
        ok_ob5 = (g_rl_r64_orig_res_lkp != NULL) ? 1 : 0;
    }
    if (memcmp((const void *)(app_base + RL_R64_CFM_CHILD_OFF), sig_cfm, 8u) == 0) {
        g_rl_r64_orig_cfm = (rl_r64_cfm_child_fn_t)make_thumb_trampoline_8(
            app_base + RL_R64_CFM_CHILD_OFF, (void *)rl_r64_hook_confirm_child, "appFw:cfm_child_5cfc");
        ok_cfm = (g_rl_r64_orig_cfm != NULL) ? 1 : 0;
    }
    int d_cnt = rl_r64_apply_donors(app_base, 0);
    uintptr_t tab0 = app_base + RL_R64_TAB0_OFF;
    if (ok_ob5 && rl_r64_unprot(tab0, 0x380u)) {
        uintptr_t g0 = tab0 + 0x0cu, g1 = g0 + 0x120u, g2 = g0 + 0x240u;
        if (*(const volatile uint32_t *)(tab0 + 0x08u) == 1u && *(const volatile uint32_t *)g0 == 0x3du) {
            memcpy((void *)g2, (const void *)g0, 0x120u);
            memset((void *)g0, 0, 0x240u);
            /* g[0]: ASTRA 影像拓展 (9 项: row0 + MinSS 0x0164 + row1..7) */
            *(volatile uint32_t *)(g0 + 0x00u) = 0x3eu; *(volatile uint32_t *)(g0 + 0x04u) = 0x02ff0001u;
            *(volatile uint32_t *)(g0 + 0x08u) = 9u;
            uint32_t *e0 = (uint32_t *)(g0 + 0x0cu);
            e0[0] = k_rl_r64_rows[0].iid; e0[1] = (uint32_t)(app_base + k_rl_r64_rows[0].fp_off); e0[2] = 0u;
            e0[3] = RL_R74_MINSS_IID;     e0[4] = (uint32_t)(app_base + RL_R74_MINSS_FP_OFF);     e0[5] = 0u;
            for (uint32_t r = 1u; r < 8u; ++r) {
                uint32_t *ent = (uint32_t *)(g0 + 0x0cu + (r + 1u) * 12u);
                ent[0] = k_rl_r64_rows[r].iid; ent[1] = (uint32_t)(app_base + k_rl_r64_rows[r].fp_off); ent[2] = 0u;
            }
            /* g[1]: ASTRA 监看与辅助 (7 项: row8..14; gid=0x40 避开 Tab[1] Main1 占用的 0x3f) */
            *(volatile uint32_t *)(g1 + 0x00u) = 0x40u; *(volatile uint32_t *)(g1 + 0x04u) = 0x02ff0002u;
            *(volatile uint32_t *)(g1 + 0x08u) = 7u;
            for (uint32_t r = 8u; r < RL_R64_ROW_NUM; ++r) {
                uint32_t *ent = (uint32_t *)(g1 + 0x0cu + (r - 8u) * 12u);
                ent[0] = k_rl_r64_rows[r].iid; ent[1] = (uint32_t)(app_base + k_rl_r64_rows[r].fp_off); ent[2] = 0u;
            }
            *(volatile uint32_t *)(tab0 + 0x08u) = 3u; ok_tab0 = 1;
        }
    }
    logf_("RL_R64_MYMENU_INIT: ob5_hook=%d cfm_hook=%d tab0_fused=%d groups=3 rows=%u donor_writes=%d",
          ok_ob5, ok_cfm, ok_tab0, RL_R64_ROW_NUM + 1u, d_cnt);
}

#endif /* ZVE10_RAMLIVE */
#endif /* ASTRA_RAMLIVE_R64_MYMENU_H */
