#ifndef ASTRA_RAMLIVE_R35_H
#define ASTRA_RAMLIVE_R35_H

/*
 * 这段代码证明什么：
 *   1. 旁路 appFw+0x02b288f4 / 0x02b2b530 (adf_set/get_mic_directivity)，消除录像启停 3~4s UIPC 阻塞；
 *   2. 纯内存指令改写：
 *      - appFw+0x0054dc08 (movs r1,#6 -> #1, 60Hz 触控拖动零延迟)；
 *      - appFw+0x0054dd30 (cmp.w sb,#2; beq -> b #0x54dd88; nop, 在保留 0x54dd20 sb 初始化的前提下
 *        旁路 ZV-1M2 边角防误触斜角裁切，根治菜单右上角胶囊与取景边角图标首点丢事件)；
 *      - appFw+0x0074e718 (cmp r0,#2 -> #0, 1 行拖拽滚屏)；
 *   3. 拦截 +0x54dba6 抬手冗余 Move，菜单与边缘栏保持防剥离稳态半径，取景画布与回放缩放启用低死区跟手追踪。
 */

#ifdef ZVE10_RAMLIVE

#include <stdint.h>
#include <stddef.h>
#include <string.h>
#include <errno.h>
#include <sys/mman.h>

#define RL_R35_SET_MIC_DIR_OFF   0x02b288f4u
#define RL_R35_GET_MIC_DIR_OFF   0x02b2b530u
#define RL_R35_TMOVE_DECIM_OFF   0x0054dc08u
#define RL_R35_TDOWN_OFF         0x0054dcacu
#define RL_R35_TDOWN_CORNER_OFF  0x0054dd30u
#define RL_R35_MGRP_REL_OFF      0x0074e718u
#define RL_R35_GOT_TEV_OFF       0x0072a138u
#define RL_R35_GOT_KEV_OFF       0x0072a2c8u
#define RL_R35_RECT_TBL_OFF      0x03d53ad0u
#define RL_R35_TBL3_OFF          0x03d53ab0u
#define RL_R35_RECT_MODE_OFF     0x03d53c28u
#define RL_R35_MODEL_2CE_OFF     0x07432a90u
#define RL_R35_MODEL_1191_OFF    0x07480344u

typedef int  (*rl_r35_tdown_fn_t)(int slot, int x, int y);
typedef void (*rl_r35_got_tev_fn_t)(void *, uint32_t, uint32_t, uint32_t, uint32_t, uint32_t, uint32_t, uint32_t, uint32_t, uint32_t);
typedef void (*rl_r35_got_kev_fn_t)(void *self, uint32_t key_ev);

static uintptr_t           g_rl_r35_app_base    = 0u;
static rl_r35_tdown_fn_t   g_rl_r35_orig_tdown  = NULL;
static rl_r35_got_tev_fn_t g_rl_r35_orig_tev    = NULL;
static rl_r35_got_kev_fn_t g_rl_r35_orig_kev    = NULL;
static volatile uint32_t   g_rl_r35_set_mic_cnt = 0u, g_rl_r35_get_mic_cnt = 0u;
static volatile uint32_t   g_rl_r35_tdown_drop_cnt = 0u, g_rl_r35_tab_assist_cnt = 0u;
static volatile uint32_t   g_rl_r35_menu_ev_cnt = 0u, g_rl_r35_dedup_cnt = 0u;
static volatile uint32_t   g_rl_r35_last_l1_wid = 0u;
static volatile uint64_t   g_rl_r59_last_l1_ms  = 0ULL;
static volatile int        g_rl_r35_rect_checked = 0;
static uint8_t             g_rl_r35_slot_down[16], g_rl_r35_slot_tablock[16], g_rl_r35_tap_drag[16], g_rl_r54_slot_sw[16];
static int16_t             g_rl_r35_tab_py[16], g_rl_r35_tap_px[16], g_rl_r35_tap_py[16];

static inline int rl_r35_is_menu_scr(uint32_t scr)
{
    return (scr == 0x27fu || scr == 0x280u || scr == 0x281u);
}

static inline int rl_r35_is_l1_tab_wid(uint32_t scr, uint32_t wid)
{
    if (scr == 0x27fu) return ((wid >= 0x16u && wid <= 0x20u) || (wid >= 0x2cu && wid <= 0x33u));
    if (scr == 0x280u) return (wid >= 0x3cu && wid <= 0x43u);
    if (scr == 0x281u) return (wid >= 0x3au && wid <= 0x41u);
    return 0;
}

static void rl_r35_set_mic_directivity_noop(const void *in_req, uint32_t *out_err)
{
    (void)in_req;
    if (rl_ptr_ok((uintptr_t)out_err)) *out_err = 0u;
    uint32_t seq = __sync_add_and_fetch(&g_rl_r35_set_mic_cnt, 1u);
    if (seq <= 8u) {
        uintptr_t lr = (uintptr_t)__builtin_return_address(0) & ~(uintptr_t)1u;
        unsigned long off = (g_rl_r35_app_base && lr >= g_rl_r35_app_base)
                          ? (unsigned long)(lr - g_rl_r35_app_base) : 0ul;
        logf_("RL_R35_SET_MIC_NOOP #%u: lr=+0x%lx", seq, off);
    }
}

static void rl_r35_get_mic_directivity_noop(const void *in_req, uint32_t *out_rsp)
{
    (void)in_req;
    if (rl_ptr_ok((uintptr_t)out_rsp)) {
        out_rsp[0] = 0u; out_rsp[1] = 0u; ((uint8_t *)out_rsp)[8] = 0u;
    }
    uint32_t seq = __sync_add_and_fetch(&g_rl_r35_get_mic_cnt, 1u);
    if (seq <= 6u) logf_("RL_R35_GET_MIC_NOOP #%u: out=%p", seq, (void *)out_rsp);
}

static int rl_r35_hook_touch_down(int slot, int x, int y)
{
    if (g_rl_r35_app_base && !__atomic_exchange_n(&g_rl_r35_rect_checked, 1, __ATOMIC_ACQ_REL)) {
        int32_t *rt = (int32_t *)(g_rl_r35_app_base + RL_R35_RECT_TBL_OFF);
        const int32_t *t3 = (const int32_t *)(g_rl_r35_app_base + RL_R35_TBL3_OFF);
        uint32_t mode = *(const volatile uint32_t *)(g_rl_r35_app_base + RL_R35_RECT_MODE_OFF);
        logf_("RL_R35_RECT_RAW: mode=%u rect=[%d,%d,%d,%d] dz=(%d,%d) t3=[%d,%d,%d,%d]",
              mode, (int)rt[0], (int)rt[1], (int)rt[2], (int)rt[3], (int)rt[4], (int)rt[5],
              (int)t3[0], (int)t3[1], (int)t3[2], (int)t3[3]);
        if (rt[0] > 8 || rt[1] < 630 || rt[2] > 8 || rt[3] < 470 || rt[4] != 0 || rt[5] != 0) {
            rt[0] = 0; rt[1] = 639; rt[2] = 0; rt[3] = 479; rt[4] = 0; rt[5] = 0;
            logf_("RL_R35_RECT_FIX: 已净化 rect_tbl=[0,639,0,479] dz=(0,0) (RAM-only)");
        }
    }
    int rc = g_rl_r35_orig_tdown ? g_rl_r35_orig_tdown(slot, x, y) : 0;
    if (rc == 0 && __sync_add_and_fetch(&g_rl_r35_tdown_drop_cnt, 1u) <= 16u) {
        logf_("RL_R35_TDOWN_DROP: slot=%d raw=(%d,%d)", slot, x, y);
    }
    return rc;
}

static void rl_r35_hook_post_mouse_move(void *ws, uint8_t id, int16_t x, int16_t y, const uint64_t *tm)
{
    uintptr_t lr = (uintptr_t)__builtin_return_address(0) & ~(uintptr_t)1u;
    uintptr_t lr_off = (g_rl_r35_app_base && lr >= g_rl_r35_app_base) ? (lr - g_rl_r35_app_base) : 0u;
    int is_tup = (lr_off == 0x0054dba6u);
    uint32_t scr = __atomic_load_n(&g_rl_vdf_last_scr, __ATOMIC_RELAXED);
    int is_menu = rl_r35_is_menu_scr(scr);
    const int16_t x_lim = 53;
    int16_t adj_x = x, adj_y = y;

    if (id < 16u && g_rl_r54_slot_sw[id]) return;
    if (id < 16u) { g_rl_r75_slot_mx[id] = x; g_rl_r75_slot_my[id] = y; if (!g_rl_r35_slot_down[id]) { g_rl_r17_last_mx = x; g_rl_r17_last_my = y; } }
    rl_r75_prep_ws_touch(ws, id, scr, (id < 16u) ? (int)g_rl_r35_slot_down[id] : 1);
    if (id < 16u && !g_rl_r35_slot_down[id]) {
        if (is_menu && x >= 0 && x <= x_lim && y >= 46 && y <= 424) {
            int tidx = (y < 48) ? 0 : (((int)y - 48) / 47);
            if (tidx > 7) tidx = 7;
            g_rl_r35_slot_tablock[id] = 1u;
            adj_x = 28; adj_y = (int16_t)(69 + tidx * 47);
            g_rl_r35_tab_py[id] = adj_y;
            if (__sync_add_and_fetch(&g_rl_r35_tab_assist_cnt, 1u) <= 24u)
                logf_("RL_R35_TAB_ASSIST [scr=0x%x]: (%d,%d)->(%d,%d)", scr, (int)x, (int)y, (int)adj_x, (int)adj_y);
        } else { g_rl_r35_slot_tablock[id] = 0u; }
        g_rl_r35_tap_px[id] = adj_x; g_rl_r35_tap_py[id] = adj_y; g_rl_r35_tap_drag[id] = 0u;
    } else if (id < 16u) {
        if (is_tup && (!g_rl_r35_tap_drag[id] || g_rl_r35_slot_tablock[id])) return;
        if (g_rl_r35_slot_tablock[id]) {
            if (x <= (int16_t)(x_lim + 12)) return;
            g_rl_r35_slot_tablock[id] = 0u;
        }
        if (!g_rl_r35_tap_drag[id]) {
            int dx = (int)adj_x - (int)g_rl_r35_tap_px[id], dy = (int)adj_y - (int)g_rl_r35_tap_py[id];
            int mt = (id >= 1u) || (g_rl_r35_slot_down[0] && g_rl_r35_slot_down[1]);
            if (!mt && rl_r75_should_suppress_move(id, dx * dx + dy * dy, is_menu)) return;
            g_rl_r35_tap_drag[id] = 1u;
        }
    }
    __atomic_store_n(&g_rl_r58_touch_wake_ms, g5_msec_now() + 650ULL, __ATOMIC_RELEASE);
    rl_r17_hook_post_mouse_move(ws, id, adj_x, adj_y, tm);
}

static void rl_r35_hook_post_mouse_press(void *ws, uint8_t id, uint8_t btn, const uint64_t *tm)
{
    int16_t mx = (id < 16u) ? g_rl_r75_slot_mx[id] : (int16_t)g_rl_r17_last_mx, my = (id < 16u) ? g_rl_r75_slot_my[id] : (int16_t)g_rl_r17_last_my;
    uint64_t now = g5_msec_now();
    uint32_t scr = __atomic_load_n(&g_rl_vdf_last_scr, __ATOMIC_RELAXED);
    rl_r75_prep_ws_touch(ws, id, scr, 1);
    if (id < 16u) {
        g_rl_r35_slot_down[id] = 1u;
        g_rl_r35_tap_px[id] = mx;
        g_rl_r35_tap_py[id] = my;
        g_rl_r35_tap_drag[id] = 0u;
        g_rl_r75_press_ms[id] = now;
    }
    __atomic_store_n(&g_rl_r35_last_l1_wid, 0u, __ATOMIC_RELEASE);
    __atomic_store_n(&g_rl_r58_touch_wake_ms, now + 650ULL, __ATOMIC_RELEASE);
    if (rl_r54_ui_on_touch_press(mx, my, rl_r35_is_menu_scr(scr))) {
        if (id < 16u) g_rl_r54_slot_sw[id] = 1u;
        return;
    }
    if (id < 16u) g_rl_r54_slot_sw[id] = 0u;
    real_appfw_post_mouse_press(ws, id, btn, tm);
}

static void rl_r35_hook_post_mouse_release(void *ws, uint8_t id, uint8_t btn, const uint64_t *tm)
{
    int sw = (id < 16u) ? (int)g_rl_r54_slot_sw[id] : 0;
    __atomic_store_n(&g_rl_r58_touch_wake_ms, g5_msec_now() + 650ULL, __ATOMIC_RELEASE);
    if (!sw) real_appfw_post_mouse_release(ws, id, btn, tm);
    if (id < 16u) { g_rl_r35_slot_down[id] = 0u; g_rl_r35_slot_tablock[id] = 0u; g_rl_r35_tap_drag[id] = 0u; g_rl_r54_slot_sw[id] = 0u; }
    __atomic_store_n(&g_rl_r35_last_l1_wid, 0u, __ATOMIC_RELEASE);
}

static void rl_r35_hook_got_touch_event(void *self, uint32_t ev, uint32_t wid, uint32_t sub_id,
                                        uint32_t s0, uint32_t s1, uint32_t s2,
                                        uint32_t s3, uint32_t s4, uint32_t s5)
{
    uint32_t scr = __atomic_load_n(&g_rl_vdf_last_scr, __ATOMIC_RELAXED);
    int is_menu = rl_r35_is_menu_scr(scr);
    if (is_menu && ev == 0x03010000u && rl_r35_is_l1_tab_wid(scr, wid)) {
        uint64_t now = g5_msec_now();
        if (__atomic_load_n(&g_rl_r35_last_l1_wid, __ATOMIC_ACQUIRE) == wid &&
            (now - __atomic_load_n(&g_rl_r59_last_l1_ms, __ATOMIC_ACQUIRE)) < 65ULL) {
            if (__sync_add_and_fetch(&g_rl_r35_dedup_cnt, 1u) <= 12u)
                logf_("RL_R36_TAB_DEDUP [scr=0x%x]: wid=0x%x", scr, wid);
            return;
        }
        __atomic_store_n(&g_rl_r35_last_l1_wid, wid, __ATOMIC_RELEASE);
        __atomic_store_n(&g_rl_r59_last_l1_ms, now, __ATOMIC_RELEASE);
    }
    if (g_rl_r35_orig_tev) g_rl_r35_orig_tev(self, ev, wid, sub_id, s0, s1, s2, s3, s4, s5);
    if (is_menu && __sync_add_and_fetch(&g_rl_r35_menu_ev_cnt, 1u) <= 24u) {
        uint32_t m2ce = g_rl_r35_app_base ? *(const volatile uint32_t *)(g_rl_r35_app_base + RL_R35_MODEL_2CE_OFF) : 99u;
        logf_("RL_R35_MENU_TEV [scr=0x%x]: ev=0x%08x wid=0x%x xy=(%d,%d) m2ce=%u",
              scr, ev, wid, (int)g_rl_r17_last_mx, (int)g_rl_r17_last_my, m2ce);
    }
}

static void rl_r35_hook_got_key_event(void *self, uint32_t key_ev)
{
    if (__atomic_load_n(&g_rl_r38_panel_open, __ATOMIC_ACQUIRE) != 0u &&
        (key_ev & 0xff000000u) == 0x02000000u &&
        key_ev != 0x020f0004u && key_ev != 0x020f0005u &&
        g5_msec_now() > __atomic_load_n(&g_rl_r54_pass_kev_until_ms, __ATOMIC_ACQUIRE)) {
        return; /* 拓展页右表激活期间隔离方向/OK/拨轮事件，左栏态或退出时按时间窗精确放行 */
    }
    if (key_ev == 0x020f0007u || key_ev == 0x02060000u || key_ev == 0x02060001u) __atomic_store_n(&g_rl_r40_s2_held, 0u, __ATOMIC_RELEASE);
    if (key_ev == 0x02070000u) {
        uint32_t scr = __atomic_load_n(&g_rl_vdf_last_scr, __ATOMIC_RELAXED);
        __atomic_store_n(&g_rl_r40_s2_held, 1u, __ATOMIC_RELEASE);
        if (rl_r78_on_phys_s2_press(rl_r35_is_menu_scr(scr), scr)) return;
    }
    if (g_rl_r35_orig_kev) g_rl_r35_orig_kev(self, key_ev);
}

static int rl_r35_patch_bytes(uintptr_t va, const uint8_t *exp_b, const uint8_t *new_b, size_t n, const char *tag)
{
    if (memcmp((const void *)va, exp_b, n) != 0) {
        logf_("RL_R35_PATCH WARN: %s @ 0x%lx sig mismatch", tag, (unsigned long)va);
        return 0;
    }
    uintptr_t page = va & ~(uintptr_t)4095u;
    size_t len = ((va + n) > (page + 4096u)) ? 8192u : 4096u;
    if (mprotect((void *)page, len, PROT_READ | PROT_WRITE | PROT_EXEC) != 0) return 0;
    memcpy((void *)va, new_b, n);
    __builtin___clear_cache((char *)va, (char *)(va + n));
    (void)mprotect((void *)page, len, PROT_READ | PROT_EXEC);
    return (memcmp((const void *)va, new_b, n) == 0) ? 1 : 0;
}

static inline void rl_r35_install_appfw(uintptr_t app_base)
{
    if (!app_base) return;
    g_rl_r35_app_base = app_base;
    static const uint8_t sig_set_mic[16] = {
        0x2du, 0xe9u, 0xf0u, 0x47u, 0x88u, 0xb0u, 0x81u, 0x46u,
        0x02u, 0xafu, 0x8au, 0x46u, 0x07u, 0xf1u, 0x0cu, 0x00u
    };
    static const uint8_t sig_get_mic[16] = {
        0x2du, 0xe9u, 0xf0u, 0x43u, 0x8bu, 0xb0u, 0x02u, 0xafu,
        0x07u, 0xf1u, 0x18u, 0x00u, 0x0cu, 0x46u, 0xf9u, 0xf7u
    };
    static const uint8_t sig_tdown[8]  = { 0x2du, 0xe9u, 0xf0u, 0x4fu, 0x2du, 0xedu, 0x04u, 0x8bu };
    static const uint8_t sig_tev[8]    = { 0x2du, 0xe9u, 0xf0u, 0x4fu, 0x8fu, 0xb0u, 0x9bu, 0x46u };
    static const uint8_t sig_kev[8]    = { 0x2du, 0xe9u, 0xf0u, 0x47u, 0x86u, 0xb0u, 0x81u, 0x46u };
    static const uint8_t sig_decim[20] = {
        0xd8u, 0x68u, 0x59u, 0x60u, 0x06u, 0x21u, 0x01u, 0x30u, 0x9au, 0x60u,
        0xd8u, 0x60u, 0xdbu, 0xf7u, 0xd4u, 0xedu, 0x00u, 0x29u, 0x3fu, 0xd1u
    };
    static const uint8_t sig_crn8[8]   = { 0xb9u, 0xf1u, 0x02u, 0x0fu, 0x00u, 0xf0u, 0xbeu, 0x80u };
    static const uint8_t p_decim[2]    = { 0x01u, 0x21u }, e_decim[2] = { 0x06u, 0x21u };
    static const uint8_t p_crn8[8]     = { 0x2au, 0xe0u, 0x00u, 0xbfu, 0x00u, 0xbfu, 0x00u, 0xbfu }; /* b.n #0x54dd88; nop*3 */

    int ok_smic = 0, ok_gmic = 0, ok_decim = 0, ok_mgrp = 0, ok_crn = 0;
    if (memcmp((const void *)(app_base + RL_R35_SET_MIC_DIR_OFF), sig_set_mic, 16u) == 0) {
        patch_thumb_jump((void *)(app_base + RL_R35_SET_MIC_DIR_OFF), (void *)rl_r35_set_mic_directivity_noop, "appFw:adf_set_mic_dir");
        ok_smic = 1;
    }
    if (memcmp((const void *)(app_base + RL_R35_GET_MIC_DIR_OFF), sig_get_mic, 16u) == 0) {
        patch_thumb_jump((void *)(app_base + RL_R35_GET_MIC_DIR_OFF), (void *)rl_r35_get_mic_directivity_noop, "appFw:adf_get_mic_dir");
        ok_gmic = 1;
    }
    if (memcmp((const void *)(app_base + 0x0054dc04u), sig_decim, 20u) == 0) {
        ok_decim = rl_r35_patch_bytes(app_base + RL_R35_TMOVE_DECIM_OFF, e_decim, p_decim, 2u, "touch_move_60hz");
    }
    if (memcmp((const void *)(app_base + RL_R35_TDOWN_CORNER_OFF), sig_crn8, 8u) == 0) {
        ok_crn = rl_r35_patch_bytes(app_base + RL_R35_TDOWN_CORNER_OFF, sig_crn8, p_crn8, 8u, "touch_corner_bypass");
    }
    if (memcmp((const void *)(app_base + RL_R35_TDOWN_OFF), sig_tdown, 8u) == 0) {
        g_rl_r35_orig_tdown = (rl_r35_tdown_fn_t)make_thumb_trampoline_8(
            app_base + RL_R35_TDOWN_OFF, (void *)rl_r35_hook_touch_down, "appFw:touch_down");
    }
    if (memcmp((const void *)(app_base + RL_R35_GOT_TEV_OFF), sig_tev, 8u) == 0) {
        g_rl_r35_orig_tev = (rl_r35_got_tev_fn_t)make_thumb_trampoline_8(
            app_base + RL_R35_GOT_TEV_OFF, (void *)rl_r35_hook_got_touch_event, "appFw:got_touch_event");
    }
    if (memcmp((const void *)(app_base + RL_R35_GOT_KEV_OFF), sig_kev, 8u) == 0) {
        g_rl_r35_orig_kev = (rl_r35_got_kev_fn_t)make_thumb_trampoline_8(
            app_base + RL_R35_GOT_KEV_OFF, (void *)rl_r35_hook_got_key_event, "appFw:got_key_event");
    }
    if (g_pMove)  hook_got_slot(app_base, 0x0377b4a0u, (void *)rl_r35_hook_post_mouse_move,    "appFw:r35_postMove");
    if (g_pPress) hook_got_slot(app_base, 0x0377b664u, (void *)rl_r35_hook_post_mouse_press,   "appFw:r35_postPress");
    if (g_pRel)   hook_got_slot(app_base, 0x0377af4cu, (void *)rl_r35_hook_post_mouse_release, "appFw:r35_postRelease");
    logf_("RL_R35_INIT: smic=%d gmic=%d decim=%d mgrp=%d crn=%d tdown=%p tev=%p",
          ok_smic, ok_gmic, ok_decim, ok_mgrp, ok_crn, (void *)g_rl_r35_orig_tdown, (void *)g_rl_r35_orig_tev);
}

#endif /* ZVE10_RAMLIVE */
#endif /* ASTRA_RAMLIVE_R35_H */
