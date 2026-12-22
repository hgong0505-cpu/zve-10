#ifndef ASTRA_RAMLIVE_VDF_OBS_H
#define ASTRA_RAMLIVE_VDF_OBS_H

/*
 * 1. StdOsd::send_update (+0x122a4a) 保持 100% 透传推进 vdf_if_port 1->2/0，根除 -9999 死锁；
 * 2. 四入口 (+0x190f7c/+0x1910c0/+0x1001c0/+0x10047a) 拦截非 ASTRA 菜单图层；
 * 3. H13-A: 排除 cmd=0x4049 占用 RL_DISP_CMD_PRE / seq<=25 / is_disp_cmd(120)，仅对实发包按 <=8 条记日志。
 */

#ifdef ZVE10_RAMLIVE

#include <stdint.h>
#include <stddef.h>
#include <stdio.h>
#include <string.h>
#include "astra_ramlive_r21_tx.h"

typedef uintptr_t (*rl_vdf_stdosd_upd_fn_t)(void *self, const void *recs, int count);
typedef uintptr_t (*rl_vdf_stdosd_mute_fn_t)(void *self, uint32_t mute);
typedef uintptr_t (*rl_vdf_sel_scr_fn_t)(void *self, const uint32_t *req, uint32_t *out_sids,
                                         uint32_t *out_flgs, uint32_t *out_cnt);
typedef int       (*rl_vdf_draw_lyr_fn_t)(void *ws_mgr, void *layer);
typedef uintptr_t (*rl_appfw_panel_rev_fn_t)(const uint32_t *arg0, uint32_t *out_err);
typedef uintptr_t (*rl_appfw_disp_cmd_fn_t)(uintptr_t qid, const uint8_t *pkt, uint32_t len,
                                            uintptr_t a3, uintptr_t a4, uintptr_t a5);

static rl_vdf_stdosd_upd_fn_t  g_rl_orig_stdosd_upd = NULL;
static rl_vdf_stdosd_mute_fn_t g_rl_orig_stdosd_mute = NULL;
static rl_vdf_sel_scr_fn_t     g_rl_orig_sel_scr = NULL;
static rl_vdf_draw_lyr_fn_t    g_rl_orig_draw_lyr = NULL, g_rl_orig_draw_lyr2 = NULL;
static rl_vdf_draw_lyr_fn_t    g_rl_orig_alcor_lyr = NULL, g_rl_orig_alcor_lyr2 = NULL;
static rl_appfw_panel_rev_fn_t g_rl_orig_panel_rev = NULL;
static rl_appfw_disp_cmd_fn_t  g_rl_orig_disp_cmd = NULL;
static uintptr_t         g_rl_vdf_ob5_base = 0u;
static volatile uint32_t g_rl_vdf_upd_cnt = 0u, g_rl_vdf_mute_cnt = 0u, g_rl_vdf_sel_cnt = 0u;
static volatile uint32_t g_rl_vdf_rev_cnt = 0u, g_rl_vdf_cmd_cnt = 0u, g_rl_vdf_disp_log_cnt = 0u;
static volatile uint32_t g_rl_vdf_pre_cnt = 0u, g_rl_vdf_skip0_cnt = 0u, g_rl_vdf_last_scr = 0xffffffffu;
static uint32_t g_rl_vdf_prev_pause = 0xffffffffu, g_rl_vdf_prev_phys0 = 0xffffffffu;
static uint32_t g_rl_vdf_prev_flg0 = 0xffffffffu, g_rl_vdf_prev_sid0 = 0xffffffffu, g_rl_vdf_prev_hash0 = 0u;
static int      g_rl_vdf_prev_count = -1;

static inline void rl_vdf_obs_on_pcm_open(uint32_t cur_scr, uint32_t next_scr)
{
    __atomic_store_n(&g_rl_vdf_last_scr, next_scr, __ATOMIC_RELEASE);
    __atomic_store_n(&g_rl_vdf_pcm_burst, 3u, __ATOMIC_RELEASE);
    __atomic_store_n(&g_rl_ge_need_present, 4u, __ATOMIC_RELEASE);
    __atomic_store_n(&g_rl_r58_touch_wake_ms, g5_msec_now() + 1200ULL, __ATOMIC_RELEASE);
    if (rl_r75_should_kick_sht_sync(cur_scr, next_scr)) rl_r44_kick_shutter_sync();
}

static inline int rl_vdf_allow_lyr(void *layer)
{
    if (__atomic_load_n(&g_rl_r38_panel_open, __ATOMIC_ACQUIRE) != 0u &&
        layer != __atomic_load_n(&g_rl_r38_active_lyr, __ATOMIC_ACQUIRE)) return 0;
    __atomic_add_fetch(&g_rl_osd_blit_cnt, 1u, __ATOMIC_RELAXED);
    return 1;
}
static int rl_vdf_hook_draw_layer(void *w, void *l)  { return (!rl_vdf_allow_lyr(l)) ? 1 : (g_rl_orig_draw_lyr   ? g_rl_orig_draw_lyr(w, l)   : 1); }
static int rl_vdf_hook_draw_layer2(void *w, void *l) { return (!rl_vdf_allow_lyr(l)) ? 1 : (g_rl_orig_draw_lyr2  ? g_rl_orig_draw_lyr2(w, l)  : 1); }
static int rl_vdf_hook_alcor_layer(void *w, void *l) { return (!rl_vdf_allow_lyr(l)) ? 1 : (g_rl_orig_alcor_lyr  ? g_rl_orig_alcor_lyr(w, l)  : 0); }
static int rl_vdf_hook_alcor_layer2(void *w, void *l){ return (!rl_vdf_allow_lyr(l)) ? 1 : (g_rl_orig_alcor_lyr2 ? g_rl_orig_alcor_lyr2(w, l) : 0); }

/* 经 libOb5:BitmapImpl 虚表 (0x34b578) 核证：+0x04=inner_info(+0x24=phys), +0x08=va_pixels */
static inline uint32_t rl_vdf_sample_bitmap_hash(uint32_t bitmap, uint32_t phys, uint16_t w, uint16_t h,
                                                 uintptr_t *out_va)
{
    if (out_va) *out_va = 0u;
    if (bitmap < 0x10000u || (bitmap & 3u) != 0u || w == 0u || h == 0u) return 0u;
    uintptr_t ob5 = g_rl_vdf_ob5_base;
    uintptr_t vptr = *(const uintptr_t *)(uintptr_t)bitmap;
    if (!ob5 || vptr < ob5 || vptr >= ob5 + 0x400000u) return 0u;
    uintptr_t info = *(const uintptr_t *)(uintptr_t)(bitmap + 4u);
    if (info < 0x10000u || (info & 3u) != 0u) return 0u;
    if (*(const uint32_t *)(info + 0x24u) != phys) return 0u;
    uintptr_t va_pix = *(const uintptr_t *)(uintptr_t)(bitmap + 8u);
    if (va_pix < 0x10000u || (va_pix & 3u) != 0u) return 0u;
    if (out_va) *out_va = va_pix;

    uint32_t total_words = ((uint32_t)w * (uint32_t)h) / 2u;
    if (total_words < 64u) total_words = 64u;
    uint32_t step = (total_words / 64u) ? (total_words / 64u) : 1u, hash = 2166136261u;
    const uint32_t *p = (const uint32_t *)va_pix;
    for (uint32_t i = 0u; i < 64u; i++) hash = (hash ^ p[i * step]) * 16777619u;
    return hash;
}

static uintptr_t rl_vdf_hook_stdosd_update(void *self, const void *recs, int count)
{
    uint32_t seq   = __sync_add_and_fetch(&g_rl_vdf_upd_cnt, 1u);
    uint32_t pause = self ? *(const uint32_t *)((const uint8_t *)self + 0x64u) : 0xffffffffu;
    uint32_t force = self ? *(const uint32_t *)((const uint8_t *)self + 0x60u) : 0xffffffffu;
    uint32_t sentn = self ? *(const uint32_t *)((const uint8_t *)self + 0x58u) : 0xffffffffu;
    uint16_t w0 = 0u, h0 = 0u;
    uint32_t fmt0 = 0u, flg0 = 0u, phys0 = 0u, sid0 = 0u, bmp0 = 0u, hash0 = 0u;
    uintptr_t va0 = 0u;
    uint32_t phys1 = 0u, flg1 = 0u, sid1 = 0u;

    if (recs && count > 0) {
        const uint8_t *r0 = (const uint8_t *)recs;
        h0 = *(const uint16_t *)(r0 + 0x04u); w0 = *(const uint16_t *)(r0 + 0x06u); fmt0 = *(const uint32_t *)(r0 + 0x0cu);
        flg0 = *(const uint32_t *)(r0 + 0x10u); phys0 = *(const uint32_t *)(r0 + 0x14u); sid0 = *(const uint32_t *)(r0 + 0x18u); bmp0 = *(const uint32_t *)(r0 + 0x1cu);
        if (count >= 2) { const uint8_t *r1 = r0 + 32u; flg1 = *(const uint32_t *)(r1 + 0x10u); phys1 = *(const uint32_t *)(r1 + 0x14u); sid1 = *(const uint32_t *)(r1 + 0x18u); }
    }
    if (__atomic_exchange_n(&g_rl_vdf_force_once, 0u, __ATOMIC_ACQ_REL) != 0u && self) { *(uint32_t *)((uint8_t *)self + 0x60u) = 1u; force = 1u; }
    uint32_t scr_cur = __atomic_load_n(&g_rl_vdf_last_scr, __ATOMIC_RELAXED);
    int comp = rl_r38_ui_composite_stdosd(self, recs, count, bmp0, w0, h0, fmt0, scr_cur);
    int eff_cnt = (comp && count > 1) ? 1 : count;
    uint32_t burst = __atomic_load_n(&g_rl_vdf_pcm_burst, __ATOMIC_ACQUIRE);
    int meta_chg = (pause != g_rl_vdf_prev_pause || eff_cnt != g_rl_vdf_prev_count ||
                    flg0 != g_rl_vdf_prev_flg0 || sid0 != g_rl_vdf_prev_sid0);
    int want_hash = (seq <= 10u || burst > 0u || meta_chg || (seq % 3000u) == 0u);
    if (want_hash && bmp0) hash0 = rl_vdf_sample_bitmap_hash(bmp0, phys0, w0, h0, &va0);
    int hash_chg = (want_hash && hash0 != g_rl_vdf_prev_hash0);

    uint64_t t0 = g5_msec_now();
    uintptr_t rc = g_rl_orig_stdosd_upd ? g_rl_orig_stdosd_upd(self, recs, eff_cnt) : 0u;
    rl_r20_perf_on_vdf_upd(); rl_r77_on_stdosd_upd(self);
    uint32_t dt = (uint32_t)(g5_msec_now() - t0);
    uint32_t sentn_post = self ? *(const uint32_t *)((const uint8_t *)self + 0x58u) : 0xffffffffu;
    if (sentn_post > 0u && !__atomic_load_n(&g_rl_r38_panel_open, __ATOMIC_RELAXED) &&
        !__atomic_load_n(&g_rl_r38_closing_draw, __ATOMIC_RELAXED)) __atomic_store_n(&g_rl_ge_need_present, 0u, __ATOMIC_RELEASE);
    if (sentn_post == 0u) __sync_add_and_fetch(&g_rl_vdf_skip0_cnt, 1u);

    if (seq <= 10u || burst > 0u || meta_chg || hash_chg || (seq % 3000u) == 0u) {
        if (burst > 0u) __atomic_sub_fetch(&g_rl_vdf_pcm_burst, 1u, __ATOMIC_RELAXED);
        g_rl_vdf_prev_pause = pause; g_rl_vdf_prev_count = eff_cnt; g_rl_vdf_prev_phys0 = phys0;
        g_rl_vdf_prev_flg0  = flg0;  g_rl_vdf_prev_sid0  = sid0;
        if (want_hash) g_rl_vdf_prev_hash0 = hash0;

        uint32_t scr = __atomic_load_n(&g_rl_vdf_last_scr, __ATOMIC_RELAXED);
        uint32_t sk0 = __atomic_load_n(&g_rl_vdf_skip0_cnt, __ATOMIC_RELAXED);
        if (count >= 2) {
            logf_("RL_VDF_UPD #%u [scr=0x%x]: cnt=%d pause=%u force=%u sent=%u->%u sk0=%u dt=%ums r0=(%ux%u fmt=0x%x flg=0x%x phys=0x%08x sid=%u va=0x%lx h=0x%08x) r1=(flg=0x%x phys=0x%08x sid=%u)",
                  seq, scr, eff_cnt, pause, force, sentn, sentn_post, sk0, dt, (unsigned)w0, (unsigned)h0,
                  fmt0, flg0, phys0, sid0, (unsigned long)va0, hash0, flg1, phys1, sid1);
        } else {
            logf_("RL_VDF_UPD #%u [scr=0x%x]: cnt=%d pause=%u force=%u sent=%u->%u sk0=%u dt=%ums r0=(%ux%u fmt=0x%x flg=0x%x phys=0x%08x sid=%u va=0x%lx h=0x%08x)",
                  seq, scr, eff_cnt, pause, force, sentn, sentn_post, sk0, dt, (unsigned)w0, (unsigned)h0,
                  fmt0, flg0, phys0, sid0, (unsigned long)va0, hash0);
        }
    }
    return rc;
}

static uintptr_t rl_vdf_hook_stdosd_mute(void *self, uint32_t mute)
{
    uint32_t seq = __sync_add_and_fetch(&g_rl_vdf_mute_cnt, 1u);
    uint32_t scr = __atomic_load_n(&g_rl_vdf_last_scr, __ATOMIC_RELAXED);
    logf_("RL_VDF_MUTE #%u [scr=0x%x]: self=%p mute=%u", seq, scr, self, mute);
    return g_rl_orig_stdosd_mute ? g_rl_orig_stdosd_mute(self, mute) : 0u;
}

static uintptr_t rl_vdf_hook_panel_reverse(const uint32_t *arg0, uint32_t *out_err)
{
    uint32_t seq = __sync_add_and_fetch(&g_rl_vdf_rev_cnt, 1u);
    uint32_t pat = (arg0 != NULL) ? *arg0 : 0xffffffffu;
    uint32_t scr = __atomic_load_n(&g_rl_vdf_last_scr, __ATOMIC_RELAXED);
    logf_("RL_VDF_PANEL_REV #%u [scr=0x%x]: pattern=%u (0=NORMAL 2=FLIP180)", seq, scr, pat);
    uintptr_t rc = g_rl_orig_panel_rev ? g_rl_orig_panel_rev(arg0, out_err) : 0u;
    g5_rearm_tp_hw("panel_rev");
    return rc;
}

static uintptr_t rl_vdf_hook_disp_cmd(uintptr_t qid, const uint8_t *pkt, uint32_t len,
                                      uintptr_t a3, uintptr_t a4, uintptr_t a5)
{
    uint32_t scr = __atomic_load_n(&g_rl_vdf_last_scr, __ATOMIC_RELAXED);
    uint16_t cmd = (pkt && len >= 4u) ? ((uint16_t)pkt[2] | ((uint16_t)pkt[3] << 8)) : 0u;
    uint8_t  sub = (pkt && len >= 4u) ? pkt[0] : 0u;
    int is_4049  = (sub == 5u && cmd == 0x4049u);
    uintptr_t crc = 0u;
    if (is_4049 && rl_h13_4049_try_coalesce(qid, pkt, len, a4, a5, scr, &crc)) return crc;
    if (pkt && len >= 8u && pkt[7] == 0x80u && (pkt[5] & 0xf0u) != 0x70u)
        __atomic_store_n(&g_rl_r44_app_seq_tok, rl_r21_u32le(pkt, 4u), __ATOMIC_RELAXED);
    if (sub == 0u && (cmd == 0x3000u || cmd == 0x3001u || cmd == 0x3036u)) {
        if (cmd == 0x3000u) rl_h13_4049_reset();
        __atomic_store_n(&g_rl_r78_still_lv, 0u, __ATOMIC_RELEASE);
        __atomic_store_n(&g_rl_r78_lv_curtain, 0xffu, __ATOMIC_RELEASE);
        __atomic_store_n(&g_rl_r78_hw_sent_sig, 0xffffffffu, __ATOMIC_RELEASE);
    }
    uint32_t seq = __sync_add_and_fetch(&g_rl_vdf_cmd_cnt, 1u);
    int is_ee_cmd = (sub == 0u && (cmd == 0x3000u || cmd == 0x3001u || cmd == 0x3003u)) ||
                    (sub == 5u && cmd == 0x4081u);
    int is_disp_cmd = !is_4049 && (is_ee_cmd || cmd == 0x4032u || cmd == 0x4033u || cmd == 0x40e0u ||
                       cmd == 0x40e1u || cmd == 0x40ecu || cmd == 0x4116u ||
                       qid == 0x00030001u || qid == 0x00040193u);
    int should_log = (!is_4049 && seq <= 25u) || is_ee_cmd || rl_r21_want_img_log(sub, cmd);
    if (!should_log && is_disp_cmd) {
        uint32_t dc = __sync_add_and_fetch(&g_rl_vdf_disp_log_cnt, 1u);
        should_log = (dc <= 120u);
    }
    int want_pre = (!is_4049 && (qid == 0x00040193u || is_ee_cmd) &&
                    __sync_add_and_fetch(&g_rl_vdf_pre_cnt, 1u) <= 25u);
    char hexbuf[40] = "";
    if ((should_log || want_pre) && pkt && len >= 4u) {
        uint32_t dump_n = (len < 16u) ? len : 16u;
        size_t pos = 0u;
        for (uint32_t i = 0u; i < dump_n && pos + 3u < sizeof(hexbuf); i++)
            pos += (size_t)snprintf(hexbuf + pos, sizeof(hexbuf) - pos, "%02x", (unsigned)pkt[i]);
    }
    if (want_pre)
        logf_("RL_DISP_CMD_PRE #%u [scr=0x%x]: qid=0x%lx sub=%u cmd=0x%04x len=%u out=0x%lx/%lu raw=%s",
              seq, scr, (unsigned long)qid, (unsigned)sub, (unsigned)cmd, len, (unsigned long)a4, (unsigned long)a5, hexbuf);
    uint64_t t0 = g5_msec_now();
    if (qid == 0x00040193u && sub == 5u && cmd == 0x4044u) rl_r40_snd_on_shutter_4044();
    uintptr_t rc = 0u;
    if (g_rl_orig_disp_cmd) {
        rc = rl_r21_needs_adapt(sub, cmd)
            ? rl_r21_send_adapted(g_rl_orig_disp_cmd, qid, pkt, len, a3, a4, a5, scr)
            : g_rl_orig_disp_cmd(qid, pkt, len, a3, a4, a5);
    }
    if (sub == 0u && cmd == 0x3003u) {
        __atomic_store_n(&g_rl_r78_lv_curtain, 0xffu, __ATOMIC_RELEASE);
        __atomic_store_n(&g_rl_r78_still_lv, 1u, __ATOMIC_RELEASE);
        __atomic_store_n(&g_rl_r78_hw_sent_sig, 0xffffffffu, __ATOMIC_RELEASE);
        __atomic_store_n(&g_rl_r78_applied_cfg, 0xffffffffu, __ATOMIC_RELEASE);
    } else if (qid == 0x00030001u && sub == 5u &&
               (cmd == 0x4074u || cmd == 0x4099u || cmd == 0x40e3u || cmd == 0x4105u) &&
               !rl_r47_is_own_sht_pkt(pkt, len) && __atomic_load_n(&g_rl_r78_still_lv, __ATOMIC_ACQUIRE) != 0u) {
        __atomic_store_n(&g_rl_r78_hw_sent_sig, 0xffffffffu, __ATOMIC_RELEASE);
        __atomic_store_n(&g_rl_r78_applied_cfg, 0xffffffffu, __ATOMIC_RELEASE);
    }
    if (should_log) {
        logf_("RL_VDF_DISP_CMD #%u [scr=0x%x]: qid=0x%lx sub=%u cmd=0x%04x len=%u rc=0x%lx dt=%ums raw=%s",
              seq, scr, (unsigned long)qid, (unsigned)sub, (unsigned)cmd, len, (unsigned long)rc,
              (unsigned)(g5_msec_now() - t0), hexbuf);
    }
    return rc;
}

/* 拦截 libOb5:select_screen (+0x11e550)：强制保持 DDR 双缓冲孪生屏 (sid=2) */
static uintptr_t rl_vdf_hook_select_screen(void *self, const uint32_t *req, uint32_t *out_sids,
                                           uint32_t *out_flgs, uint32_t *out_cnt)
{
    uint32_t req_fix[13];
    const uint32_t *pass_req = req;
    uint32_t orig_dbl = 0xffffffffu, new_dbl = 0xffffffffu, pref = 0u;
    if (req) {
        memcpy(req_fix, req, sizeof(req_fix));
        pref     = req_fix[0];
        orig_dbl = req_fix[11];
        if (orig_dbl == 0u) req_fix[11] = 1u;
        new_dbl  = req_fix[11];
        pass_req = req_fix;
    }
    uintptr_t rc = g_rl_orig_sel_scr ? g_rl_orig_sel_scr(self, pass_req, out_sids, out_flgs, out_cnt) : 0u;
    uint32_t seq = __sync_add_and_fetch(&g_rl_vdf_sel_cnt, 1u);
    uint32_t scr = __atomic_load_n(&g_rl_vdf_last_scr, __ATOMIC_RELAXED);
    uint32_t cnt = out_cnt ? *out_cnt : 0u;
    uint32_t s0  = (out_sids && cnt >= 1u) ? out_sids[0] : 0xffffffffu;
    uint32_t s1  = (out_sids && cnt >= 2u) ? out_sids[1] : 0xffffffffu;
    if (seq <= 40u || orig_dbl != new_dbl) {
        logf_("RL_VDF_SEL_SCR #%u [scr=0x%x]: pref=0x%x dbl=%u->%u => cnt=%u sid=(%u,%u)",
              seq, scr, pref, orig_dbl, new_dbl, cnt, s0, s1);
    }
    return rc;
}

static inline void rl_vdf_obs_install_ob5(uintptr_t ob5_base)
{
    if (!ob5_base) return;
    g_rl_vdf_ob5_base = ob5_base;

    static const unsigned char exp_upd12[12] = { 0x2du, 0xe9u, 0xf0u, 0x47u, 0x00u, 0xf1u, 0x08u, 0x08u, 0x00u, 0xafu, 0x04u, 0x46u };
    static const unsigned char exp_mute8[8]  = { 0xf0u, 0xb5u, 0x83u, 0xb0u, 0x00u, 0xf1u, 0x08u, 0x05u };
    static const unsigned char exp_sel8[8]   = { 0x2du, 0xe9u, 0xf0u, 0x4fu, 0x89u, 0xb0u, 0x0cu, 0x46u };
    static const unsigned char exp_dlyr8[8]  = { 0xb0u, 0xb5u, 0x04u, 0x46u, 0x00u, 0xafu, 0x08u, 0x1du };
    static const unsigned char exp_dlyr2[8]  = { 0xf8u, 0xb5u, 0x04u, 0x46u, 0x00u, 0xafu, 0x08u, 0x1du };
    static const unsigned char exp_alyr8[8]  = { 0x0bu, 0x68u, 0x2du, 0xe9u, 0xf0u, 0x41u, 0x04u, 0x46u };
    static const unsigned char exp_alyr12[12]= { 0x0bu, 0x68u, 0x2du, 0xe9u, 0xf0u, 0x41u, 0x04u, 0x46u, 0x00u, 0xafu, 0x1bu, 0x68u };
    g_rl_orig_stdosd_upd  = (rl_vdf_stdosd_upd_fn_t)install_real_tramp12_unaligned(ob5_base, 0x00122a4au, exp_upd12, (void *)rl_vdf_hook_stdosd_update, "libOb5:StdOsd::send_update");
    g_rl_orig_stdosd_mute = (rl_vdf_stdosd_mute_fn_t)install_real_tramp8(ob5_base, 0x00122820u, exp_mute8, (void *)rl_vdf_hook_stdosd_mute, "libOb5:StdOsd::send_mute");
    g_rl_orig_sel_scr     = (rl_vdf_sel_scr_fn_t)install_real_tramp8(ob5_base, 0x0011e550u, exp_sel8, (void *)rl_vdf_hook_select_screen, "libOb5:select_screen");
    g_rl_orig_draw_lyr    = (rl_vdf_draw_lyr_fn_t)install_real_tramp8(ob5_base, 0x00190f7cu, exp_dlyr8, (void *)rl_vdf_hook_draw_layer, "libOb5:Workspace::drawLayer");
    g_rl_orig_draw_lyr2   = (rl_vdf_draw_lyr_fn_t)install_real_tramp8(ob5_base, 0x001910c0u, exp_dlyr2, (void *)rl_vdf_hook_draw_layer2, "libOb5:Workspace::drawLayerDirty");
    g_rl_orig_alcor_lyr   = (rl_vdf_draw_lyr_fn_t)install_real_tramp8(ob5_base, 0x001001c0u, exp_alyr8, (void *)rl_vdf_hook_alcor_layer, "libOb5:Alcor::drawLayerDirty");
    g_rl_orig_alcor_lyr2  = (rl_vdf_draw_lyr_fn_t)install_real_tramp12_unaligned(ob5_base, 0x0010047au, exp_alyr12, (void *)rl_vdf_hook_alcor_layer2, "libOb5:Alcor::drawLayerFull");
    logf_("RL_VDF_OBS_INIT: ob5=0x%lx upd=%p sel=%p dlyr=(%p,%p) alyr=(%p,%p)",
          (unsigned long)ob5_base, (void *)g_rl_orig_stdosd_upd, (void *)g_rl_orig_sel_scr,
          (void *)g_rl_orig_draw_lyr, (void *)g_rl_orig_draw_lyr2, (void *)g_rl_orig_alcor_lyr, (void *)g_rl_orig_alcor_lyr2);
}

static inline void rl_vdf_obs_install_appfw(uintptr_t app_base)
{
    if (!app_base) return;
    static const unsigned char exp_rev8[8] = { 0x2du, 0xe9u, 0xf0u, 0x43u, 0x87u, 0xb0u, 0x04u, 0x46u };
    static const unsigned char exp_cmd8[8] = { 0x2du, 0xe9u, 0xf0u, 0x47u, 0x8eu, 0xb0u, 0x00u, 0xafu };
    g_rl_orig_panel_rev = (rl_appfw_panel_rev_fn_t)install_real_tramp8(
        app_base, 0x02b27400u, exp_rev8, (void *)rl_vdf_hook_panel_reverse, "appFw:vdf_set_panel_reverse");
    g_rl_r44_disp_cmd_raw = g_rl_orig_disp_cmd = (rl_appfw_disp_cmd_fn_t)install_real_tramp8(
        app_base, 0x02b516a4u, exp_cmd8, (void *)rl_vdf_hook_disp_cmd, "appFw:disp_cmd_send");
    logf_("RL_VDF_OBS_INIT: app_base=0x%lx panel_rev=%p disp_cmd=%p",
          (unsigned long)app_base, (void *)g_rl_orig_panel_rev, (void *)g_rl_orig_disp_cmd);
}

#endif /* ZVE10_RAMLIVE */
#endif /* ASTRA_RAMLIVE_VDF_OBS_H */
