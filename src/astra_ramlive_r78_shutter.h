#ifndef ASTRA_RAMLIVE_R78_SHUTTER_H
#define ASTRA_RAMLIVE_R78_SHUTTER_H
/*
 * astra_ramlive_r78_shutter.h —— R78v5 机械/电子快门硬件联动 + AF释放优先 + 单拍 S2 防早撤保护 + 16档音量缩放 (<= 300 行)
 * 证明：1) 拍照取景(0x3003)下按需去重下发 0x4105/0x4099/0x40e3 + 0x3034 + 0x4081；
 *       2) 单拍模式物理机械快门需 ~150..320ms 帘幕充电后才回 0x1007，延迟过早抬起的 S2/S1 st=0 直至 0x1007 消除 0x202e 漏拍。
 */
#ifdef ZVE10_RAMLIVE

#include <stdint.h>
#include <stddef.h>
#include <string.h>

#define RL_R78_SILENT_OFF      0x074359ccu
#define RL_R78_SHT_TYPE2_OFF   0x07435a2cu
#define RL_R78_EFCS_OFF        0x07435a4cu
#define RL_R78_REL_WOLENS_OFF  0x07435a5cu
#define RL_R78_REL_WOCARD_OFF  0x07435a6cu
#define RL_R78_REL_INNER_OFF   0x07431618u
#define RL_R78_LENS_MNT_OFF    0x0742a0f4u
#define RL_R78_VOL_SET_OFF     0x07437a3cu
#define RL_R78_AF_S_PRI_OFF    0x07436488u /* model 0x538: 0=AF,1=Release,2=Balanced */
#define RL_R78_AF_C_PRI_OFF    0x07436498u /* model 0x539: 0=AF,1=Release,2=Balanced */
static uintptr_t         g_rl_r78_app_base = 0u;
static volatile uint32_t g_rl_r78_ready = 0u, g_rl_r78_def_inited = 0u, g_rl_r78_af_inited = 0u, g_rl_r78_applied_cfg = 0xffffffffu;
static volatile uint32_t g_rl_r78_hw_sent_sig = 0xffffffffu, g_rl_r78_loaded_vol = 0xffffffffu;
static volatile uint32_t g_rl_r78_want_vol_reload = 0u, g_rl_r78_liro_lens_mnt = 0xffu, g_rl_r78_card_present = 1u;
static volatile uint64_t g_rl_r78_card_chk_ms = 0ULL, g_rl_r78_s2_hold_ms = 0ULL;
static volatile uint32_t g_rl_r78_def_s2 = 0u, g_rl_r78_def_s1 = 0u, g_rl_r78_hold_log_cnt = 0u;
static volatile uint32_t g_rl_r78_blk_log_cnt = 0u, g_rl_r78_hw_log_cnt = 0u, g_rl_r78_wake_restore = 0u, g_rl_r78_shadow_valid = 0u;
static uint32_t          g_rl_r78_shadow_vals[8] = { 1u, 0u, 0u, 1u, 0u, 4u, 1u, 1u };
static volatile uint32_t g_rl_r40_s2_held, g_rl_h22_r78_mask;
static void rl_r40_wake_worker(uint32_t do_sht, uint32_t do_vol_rel);
static void rl_r40_fire_phys_s2_snd(void);
static int  g5_inject_raw_infra_event(uint32_t raw_code, int32_t status, uint32_t prev_status);
static void rl_h17_ensure_appfw_594_cb(void);

static inline uint32_t rl_r78_read_u32(uint32_t off, uint32_t def_v)
{ uintptr_t b = g_rl_r78_app_base; return b ? *(const volatile uint32_t *)(b + off) : def_v; }
static inline void rl_r78_write_pair(uintptr_t b, uint32_t off, uint32_t v)
{ *(volatile uint32_t *)(b + off) = v; *(volatile uint32_t *)(b + off + 4u) = v; }
static inline int rl_r78_models_ready(void)
{
    if (__atomic_load_n(&g_rl_r78_ready, __ATOMIC_ACQUIRE) != 0u) return 1;
    uintptr_t b = g_rl_r78_app_base;
    return (b && *(const volatile uint32_t *)(b + RL_R78_REL_INNER_OFF) != 0u) ? 1 : 0;
}
/* 0x0105 静音模式(0开/1关) 与 0x0396 音量(+0x07437a3c: raw=0..15 -> UI 15..0) */
static inline uint32_t rl_r78_is_silent_mode_on(void)
{ return rl_r78_models_ready() ? ((rl_r78_read_u32(RL_R78_SILENT_OFF, 1u) == 0u) ? 1u : 0u) : 0u; }
static inline uint32_t rl_r78_get_menu_volume(void)
{ uint32_t raw = rl_r78_models_ready() ? rl_r78_read_u32(RL_R78_VOL_SET_OFF, 4u) : 4u; return (raw <= 15u) ? (15u - raw) : 11u; }

/* 默认机械快门(st2=0,efcs=0) + AF-S/AF-C 释放优先(1)，避免暗景未合焦拒拍 0x202e；若 H22 已恢复用户保存值则尊重用户 */
static inline void rl_r78_ensure_defaults(void)
{
    uintptr_t b = g_rl_r78_app_base;
    if (!b || __atomic_load_n(&g_rl_r78_ready, __ATOMIC_ACQUIRE) == 0u ||
        __atomic_load_n(&g_rl_r78_def_inited, __ATOMIC_ACQUIRE) != 0u) return;
    if (__sync_bool_compare_and_swap(&g_rl_r78_def_inited, 0u, 1u)) {
        uint32_t m = __atomic_load_n(&g_rl_h22_r78_mask, __ATOMIC_ACQUIRE);
        if ((m & 1u) == 0u) rl_r78_write_pair(b, RL_R78_SHT_TYPE2_OFF, 0u);
        if ((m & 2u) == 0u) rl_r78_write_pair(b, RL_R78_EFCS_OFF, 0u);
        if (__sync_bool_compare_and_swap(&g_rl_r78_af_inited, 0u, 1u)) {
            if ((m & 4u) == 0u) rl_r78_write_pair(b, RL_R78_AF_S_PRI_OFF, 1u);
            if ((m & 8u) == 0u) rl_r78_write_pair(b, RL_R78_AF_C_PRI_OFF, 1u);
        }
    }
}
static inline void rl_r78_get_af_pri(uint8_t *out_s, uint8_t *out_c)
{
    uintptr_t b = g_rl_r78_app_base;
    uint32_t s = 1u, c = 1u;
    if (b) {
        if (__sync_bool_compare_and_swap(&g_rl_r78_af_inited, 0u, 1u)) {
            uint32_t m = __atomic_load_n(&g_rl_h22_r78_mask, __ATOMIC_ACQUIRE);
            if ((m & 4u) == 0u) rl_r78_write_pair(b, RL_R78_AF_S_PRI_OFF, 1u);
            if ((m & 8u) == 0u) rl_r78_write_pair(b, RL_R78_AF_C_PRI_OFF, 1u);
            s = rl_r78_read_u32(RL_R78_AF_S_PRI_OFF, 1u); c = rl_r78_read_u32(RL_R78_AF_C_PRI_OFF, 1u);
            g_rl_r78_shadow_vals[6] = s; g_rl_r78_shadow_vals[7] = c;
        } else if (__atomic_load_n(&g_rl_r78_wake_restore, __ATOMIC_ACQUIRE) != 0u && g_rl_r78_shadow_valid) {
            s = g_rl_r78_shadow_vals[6]; c = g_rl_r78_shadow_vals[7];
            rl_r78_write_pair(b, RL_R78_AF_S_PRI_OFF, s); rl_r78_write_pair(b, RL_R78_AF_C_PRI_OFF, c);
        } else {
            s = rl_r78_read_u32(RL_R78_AF_S_PRI_OFF, 1u); c = rl_r78_read_u32(RL_R78_AF_C_PRI_OFF, 1u);
        }
    }
    if (out_s) *out_s = (s <= 2u) ? (uint8_t)s : 1u;
    if (out_c) *out_c = (c <= 2u) ? (uint8_t)c : 1u;
}
static inline uint32_t rl_r78_get_shutter_hw_cfg(uint8_t *out_05, uint8_t *out_99, uint8_t *out_e3)
{
    uint8_t w05 = 0u, w99 = 0u, we3 = 0u;
    uint32_t sil = 0u;
    if (rl_r78_models_ready()) {
        rl_r78_ensure_defaults();
        sil = rl_r78_is_silent_mode_on();
        uint32_t st2 = rl_r78_read_u32(RL_R78_SHT_TYPE2_OFF, 0u), efcs = rl_r78_read_u32(RL_R78_EFCS_OFF, 0u);
        if (sil != 0u || st2 == 1u) { w05 = 2u; w99 = 0u; we3 = 1u; }
        else                        { w05 = 0u; w99 = (efcs == 0u) ? 0u : 1u; we3 = 0u; }
    }
    if (out_05) *out_05 = w05;
    if (out_99) *out_99 = w99;
    if (out_e3) *out_e3 = we3;
    return (sil << 24) | ((uint32_t)w05 << 16) | ((uint32_t)w99 << 8) | (uint32_t)we3;
}

static inline void rl_r78_apply_shutter_hw_now(const char *why)
{
    uint8_t w05 = 0u, w99 = 0u, we3 = 0u;
    uint32_t pack = rl_r78_get_shutter_hw_cfg(&w05, &w99, &we3);
    __atomic_store_n(&g_rl_r23_silent_mode, (uint32_t)we3, __ATOMIC_RELEASE);
    __atomic_store_n(&g_rl_r78_applied_cfg, pack, __ATOMIC_RELEASE);
    if (!g_rl_r44_send_disp9) return;
    uint32_t lv = __atomic_load_n(&g_rl_r78_still_lv, __ATOMIC_ACQUIRE) ? 1u : 0u;
    uint8_t want_cur = (we3 == 0u) ? w99 : 0u;
    uint32_t sig = ((pack & 0x00ffffffu) << 4) | (lv << 2) | (want_cur & 3u);
    if (__atomic_load_n(&g_rl_r78_hw_sent_sig, __ATOMIC_ACQUIRE) == sig &&
        (!lv || __atomic_load_n(&g_rl_r78_lv_curtain, __ATOMIC_ACQUIRE) == (uint32_t)want_cur)) return;
    if (we3 != 0u) { rl_r44_send_one_disp9(0x4099u, 0u); rl_r44_send_one_disp9(0x4105u, w05); rl_r44_send_one_disp9(0x40e3u, 1u); }
    else           { rl_r44_send_one_disp9(0x40e3u, 0u); rl_r44_send_one_disp9(0x4105u, w05); rl_r44_send_one_disp9(0x4099u, w99); }
    uint32_t sent_3034 = 0u, sent_4081 = 0u;
    if (lv != 0u) {
        if (__atomic_load_n(&g_rl_r78_lv_curtain, __ATOMIC_ACQUIRE) != (uint32_t)want_cur) {
            (void)rl_r44_send_lv_3034(want_cur);
            __atomic_store_n(&g_rl_r78_lv_curtain, (uint32_t)want_cur, __ATOMIC_RELEASE);
            sent_3034 = 1u;
        }
        (void)rl_r44_send_commit_4081();
        sent_4081 = 1u;
    }
    __atomic_store_n(&g_rl_r78_hw_sent_sig, sig, __ATOMIC_RELEASE);
    uint32_t n = __sync_add_and_fetch(&g_rl_r78_hw_log_cnt, 1u);
    if (n <= 64u) {
        logf_("RL_R78_SHT_HW #%u [%s]: sil_on=%u st2=%u efcs_raw=%u -> (05=%u,99=%u,e3=%u) lv=%u c3034=%u c4081=%u",
              n, why ? why : "?", rl_r78_is_silent_mode_on(),
              rl_r78_read_u32(RL_R78_SHT_TYPE2_OFF, 0u), rl_r78_read_u32(RL_R78_EFCS_OFF, 0u),
              (unsigned)w05, (unsigned)w99, (unsigned)we3, lv, sent_3034, sent_4081);
    }
}

/* appFw+0x02b3ff74: 0x2053 src[8] (或 0x204e src[0x272]) == 4 为物理无电子镜头，== 1 为电子镜头已挂载 */
static inline void rl_r78_on_liro_lens_pkt(const uint8_t *src, uint16_t cmd)
{
    if (!src) return;
    if (cmd == 0x204eu) __atomic_store_n(&g_rl_r78_liro_lens_mnt, (uint32_t)src[0x272u], __ATOMIC_RELEASE);
    else if (cmd == 0x2053u) __atomic_store_n(&g_rl_r78_liro_lens_mnt, (uint32_t)src[8u], __ATOMIC_RELEASE);
}

static inline int rl_r78_is_lens_mounted(void)
{
    uint32_t raw = __atomic_load_n(&g_rl_r78_liro_lens_mnt, __ATOMIC_ACQUIRE);
    if (raw != 0xffu) return (raw == 4u) ? 0 : 1;
    if (rl_r78_models_ready()) return (rl_r78_read_u32(RL_R78_LENS_MNT_OFF, 1u) != 0u) ? 1 : 0;
    return 1;
}

static inline int rl_r78_is_phys_card_present(int force_probe)
{
    uint64_t now = g5_msec_now();
    uint64_t prv = __atomic_load_n(&g_rl_r78_card_chk_ms, __ATOMIC_ACQUIRE);
    if (force_probe || prv == 0ULL || (now - prv) >= 220ULL) {
        uint8_t drv = 0u;
        int ok = g4media_probe_phys_card_present_in_g4(g4media_get_slot1_media_id(), NULL, 0u, &drv) ? 1 : 0;
        __atomic_store_n(&g_rl_r78_card_present, (uint32_t)ok, __ATOMIC_RELEASE);
        __atomic_store_n(&g_rl_r78_card_chk_ms, now, __ATOMIC_RELEASE);
        return ok;
    }
    return (__atomic_load_n(&g_rl_r78_card_present, __ATOMIC_ACQUIRE) != 0u) ? 1 : 0;
}

/* 返回: 0=允许释放, 1=无镜头且禁止释放, 2=无存储卡且禁止释放 */
static inline int rl_r78_check_release_block(int force_probe)
{
    if (!rl_r78_models_ready()) return 0;
    if (rl_r78_read_u32(RL_R78_REL_WOLENS_OFF, 1u) == 1u && !rl_r78_is_lens_mounted()) return 1;
    if (rl_r78_read_u32(RL_R78_REL_WOCARD_OFF, 0u) == 1u && !rl_r78_is_phys_card_present(force_probe)) return 2;
    return 0;
}

/* 物理快门全按 S2 按下边沿处理：永远返回 0 透传按键给 appFw，仅在非息屏/非菜单休眠且允许释放时触发自定义快门音 */
static volatile uint32_t g_rl_r77_panel_sleeping;
static volatile uint32_t g_rl_r79_menu_ps_active;
static inline int rl_r78_on_phys_s2_press(int in_menu, uint32_t scr)
{
    if (__atomic_load_n(&g_rl_r77_panel_sleeping, __ATOMIC_ACQUIRE) != 0u ||
        __atomic_load_n(&g_rl_r79_menu_ps_active, __ATOMIC_ACQUIRE) != 0u) return 0;
    if (in_menu || scr == 0x22u || scr == 0x2edu || scr == 0x2eeu) { rl_r40_wake_worker(0u, 2u); return 0; }
    int blk = rl_r78_check_release_block(1);
    if (blk != 0) {
        rl_r40_wake_worker(0u, 2u);
        if (__sync_add_and_fetch(&g_rl_r78_blk_log_cnt, 1u) <= 32u)
            logf_("RL_R78_S2_BLOCK: reason=%d lens_mnt=%d card=%d", blk, rl_r78_is_lens_mounted(), rl_r78_is_phys_card_present(0));
        return 0;
    }
    rl_r40_fire_phys_s2_snd();
    return 0;
}

static inline void rl_r78_sync_rel_wolens_inner(void)
{
    uintptr_t b = g_rl_r78_app_base;
    if (!b || !rl_r78_models_ready()) return;
    uint32_t raw = __atomic_load_n(&g_rl_r78_liro_lens_mnt, __ATOMIC_ACQUIRE);
    if (raw != 0xffu) {
        uint32_t wm = (raw == 4u) ? 0u : 1u;
        volatile uint32_t *pm = (volatile uint32_t *)(b + RL_R78_LENS_MNT_OFF);
        if (pm[0] != wm) { pm[0] = wm; pm[1] = wm; }
    }
    int mnt = rl_r78_is_lens_mounted();
    uint32_t wi = (!mnt && rl_r78_read_u32(RL_R78_REL_WOLENS_OFF, 1u) == 1u) ? 2u : 3u;
    volatile uint32_t *pi = (volatile uint32_t *)(b + RL_R78_REL_INNER_OFF);
    if (pi[0] != wi) { pi[0] = wi; pi[1] = wi; }
}

static inline void rl_r78_flush_s2_hold(const char *why)
{
    __atomic_store_n(&g_rl_r78_s2_hold_ms, 0ULL, __ATOMIC_RELEASE);
    uint32_t ds2 = __atomic_exchange_n(&g_rl_r78_def_s2, 0u, __ATOMIC_ACQ_REL);
    uint32_t ds1 = __atomic_exchange_n(&g_rl_r78_def_s1, 0u, __ATOMIC_ACQ_REL);
    if (!ds2 && !ds1) return;
    if (ds2) { __atomic_store_n(&g_rl_r40_s2_held, 0u, __ATOMIC_RELEASE); (void)g5_inject_raw_infra_event(0x00a7u, 0, 1u); }
    if (ds1) (void)g5_inject_raw_infra_event(0x01f1u, 0, 1u);
    if (__sync_add_and_fetch(&g_rl_r78_hold_log_cnt, 1u) <= 48u)
        logf_("RL_R78_S2_HOLD_FLUSH [%s]: ds2=%u ds1=%u", why ? why : "?", ds2, ds1);
}

static inline void rl_r78_on_tx_4044(void)
{
    uint32_t dm = __atomic_load_n(&g_rl_r23_drive_mode, __ATOMIC_ACQUIRE);
    if ((dm == 0u || dm == 1u || dm == 0xffu) && __atomic_load_n(&g_rl_r78_still_lv, __ATOMIC_ACQUIRE) != 0u)
        __atomic_store_n(&g_rl_r78_s2_hold_ms, g5_msec_now() + 950ULL, __ATOMIC_RELEASE);
}
static inline void rl_r78_on_liro_cap_ev(uint16_t cmd) { rl_r78_flush_s2_hold((cmd == 0x1007u) ? "liro_1007" : "liro_end"); }
static inline int rl_r78_filter_s1_s2_ev(uint32_t code, int32_t st, int in_menu)
{
    if (code != 0x00a7u && code != 0x01f1u) return 0;
    uint64_t now = g5_msec_now(), until = __atomic_load_n(&g_rl_r78_s2_hold_ms, __ATOMIC_ACQUIRE);
    if (st != 0) {
        if (__atomic_load_n(&g_rl_r78_def_s2, __ATOMIC_ACQUIRE) || __atomic_load_n(&g_rl_r78_def_s1, __ATOMIC_ACQUIRE))
            rl_r78_flush_s2_hold("repress");
        uint32_t dm = __atomic_load_n(&g_rl_r23_drive_mode, __ATOMIC_ACQUIRE);
        if (code == 0x00a7u && !in_menu && (dm == 0u || dm == 1u || dm == 0xffu) &&
            __atomic_load_n(&g_rl_r78_still_lv, __ATOMIC_ACQUIRE) != 0u && rl_r78_check_release_block(0) == 0)
            __atomic_store_n(&g_rl_r78_s2_hold_ms, now + 350ULL, __ATOMIC_RELEASE);
        return 0;
    }
    if (until != 0ULL && now < until) { __atomic_store_n((code == 0x00a7u) ? &g_rl_r78_def_s2 : &g_rl_r78_def_s1, 1u, __ATOMIC_RELEASE); return 1; }
    if (until != 0ULL) rl_r78_flush_s2_hold("rel_exp");
    return 0;
}

static inline void rl_r78_on_str_wake(void)
{
    rl_r78_flush_s2_hold("str_wake");
    __atomic_store_n(&g_rl_r78_still_lv, 0u, __ATOMIC_RELEASE); __atomic_store_n(&g_rl_r78_lv_curtain, 0xffu, __ATOMIC_RELEASE);
    __atomic_store_n(&g_rl_r78_applied_cfg, 0xffffffffu, __ATOMIC_RELEASE); __atomic_store_n(&g_rl_r78_hw_sent_sig, 0xffffffffu, __ATOMIC_RELEASE);
    __atomic_store_n(&g_rl_r78_wake_restore, 1u, __ATOMIC_RELEASE);
}

static inline void rl_r78_poll_tick(uint32_t done_cnt, uint32_t scr)
{
    uint64_t hold_u = __atomic_load_n(&g_rl_r78_s2_hold_ms, __ATOMIC_ACQUIRE);
    if (hold_u != 0ULL && g5_msec_now() >= hold_u) rl_r78_flush_s2_hold("poll_tmo");
    uintptr_t b = g_rl_r78_app_base;
    if (done_cnt < 10u || !b) return;
    static const uint32_t k_offs[8] = { RL_R78_SILENT_OFF, RL_R78_SHT_TYPE2_OFF, RL_R78_EFCS_OFF, RL_R78_REL_WOLENS_OFF,
                                        RL_R78_REL_WOCARD_OFF, RL_R78_VOL_SET_OFF, RL_R78_AF_S_PRI_OFF, RL_R78_AF_C_PRI_OFF };
    if (__atomic_load_n(&g_rl_r78_ready, __ATOMIC_ACQUIRE) == 0u) __atomic_store_n(&g_rl_r78_ready, 1u, __ATOMIC_RELEASE);
    rl_r78_ensure_defaults();
    if (scr != 0x2bbu && scr != 0x2bcu && scr != 0x3f6u && scr != 0xffffffffu) {
        rl_h17_ensure_appfw_594_cb();
        if (__atomic_exchange_n(&g_rl_r78_wake_restore, 0u, __ATOMIC_ACQ_REL) != 0u && g_rl_r78_shadow_valid) {
            for (unsigned i = 0u; i < 8u; ++i) rl_r78_write_pair(b, k_offs[i], g_rl_r78_shadow_vals[i]);
            __atomic_store_n(&g_rl_r78_applied_cfg, 0xffffffffu, __ATOMIC_RELEASE);
            __atomic_store_n(&g_rl_r78_hw_sent_sig, 0xffffffffu, __ATOMIC_RELEASE);
        } else {
            for (unsigned i = 0u; i < 8u; ++i) g_rl_r78_shadow_vals[i] = *(const volatile uint32_t *)(b + k_offs[i]);
            g_rl_r78_shadow_valid = 1u;
        }
    }
    rl_r78_sync_rel_wolens_inner();
    if (rl_r78_get_shutter_hw_cfg(NULL, NULL, NULL) != __atomic_load_n(&g_rl_r78_applied_cfg, __ATOMIC_ACQUIRE)) rl_r40_wake_worker(1u, 0u);
    uint32_t vol = rl_r78_get_menu_volume(), lvol = __atomic_load_n(&g_rl_r78_loaded_vol, __ATOMIC_ACQUIRE);
    if (lvol != 0xffffffffu && vol != lvol && __atomic_load_n(&g_rl_r78_want_vol_reload, __ATOMIC_ACQUIRE) == 0u) rl_r40_wake_worker(0u, 1u);
}

static inline void rl_r78_install_shutter(uintptr_t app_base)
{
    if (!app_base) return;
    static const uint8_t s_2053[8] = { 0x2du, 0xe9u, 0xf0u, 0x47u, 0x82u, 0x46u, 0x03u, 0x7au };
    int sig_ok = (memcmp((const void *)(app_base + 0x02b3ff74u), s_2053, 8u) == 0) ? 1 : 0;
    g_rl_r78_app_base = app_base;
    logf_("RL_R78_SHUTTER_INIT: r78v5 sig2053=%d lens=+0x%x rel=+0x%x af=(+0x%x,+0x%x)",
          sig_ok, RL_R78_LENS_MNT_OFF, RL_R78_REL_INNER_OFF, RL_R78_AF_S_PRI_OFF, RL_R78_AF_C_PRI_OFF);
}

#endif /* ZVE10_RAMLIVE */
#endif /* ASTRA_RAMLIVE_R78_SHUTTER_H */
