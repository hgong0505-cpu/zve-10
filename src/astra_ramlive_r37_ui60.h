#ifndef ASTRA_RAMLIVE_R37_UI60_H
#define ASTRA_RAMLIVE_R37_UI60_H

/*
 * 这段代码证明什么：
 *   1. 彻底移除旧版对 +0x007a8040 与 6 个竖屏方向 setter 的强制横屏跳转，交还五代原生自动竖屏布局切换；
 *   2. 屏幕 60Hz 刷新率解锁：将帧门限改写为 9900/9901us，并在 GOT[osal_rcv_msg_tmo] 挂载 16.67ms 锁相环；
 *   3. 静态菜单与 ASTRA 面板无限休眠修复：反汇编 appFw+0x54f486 证实 IDLE(rc=2) 传入 tmout_ms=-1 (0xffffffff)，
 *      有符号比较 eff_ms > 2 对 -1 恒假导致无限阻塞；修为 (eff_ms < 0 || eff_ms > 2) 并在面板开启空闲期保底 16ms 唤醒。
 */

#ifdef ZVE10_RAMLIVE

#include <stdint.h>
#include <stddef.h>
#include <string.h>
#include <time.h>
#include <dlfcn.h>
#include <sys/mman.h>

#define RL_R37_UI_TICK_CHK_OFF   0x0054fa56u
#define RL_R37_UI_TICK_CMP_OFF   0x0054fa5au
#define RL_R37_UI_TICK_UPD_OFF   0x0054fad4u
#define RL_R37_UI_TICK_RST_OFF   0x0054fae6u
#define RL_R37_UI_RCV_LR_MIN_OFF 0x0054f494u
#define RL_R37_UI_RCV_LR_MAX_OFF 0x0054f4a2u
#define RL_R37_GOT_RCV_TMO_OFF   0x0377ae68u
#define RL_R40_CHK_UPD_OFF       0x0054f2cau
#define RL_R37_FRAME_NS_60HZ     16666667ULL

typedef int      (*rl_r37_rcv_tmo_fn_t)(uintptr_t qid, void **pmsg, int32_t tmout_ms, uintptr_t a3);
typedef uint32_t (*rl_r40_chk_upd_fn_t)(void *ge);

static uintptr_t             g_rl_r37_app_base       = 0u;
static rl_r37_rcv_tmo_fn_t   g_rl_r37_orig_rcv_tmo   = NULL;
static rl_r40_chk_upd_fn_t   g_rl_r40_orig_chk_upd   = NULL;
static volatile uint32_t     g_rl_r37_pll_log_cnt    = 0u;
static volatile uint32_t     g_rl_r40_pend_flush_cnt = 0u;
static volatile uint64_t     g_rl_h17_str_wake_ms    = 0ULL, g_rl_h17_wake_chk_log_ms = 0ULL;
static volatile uint32_t     g_rl_h17_wake_chk_cnt   = 0u;
static volatile uint64_t     g_rl_r79_wake_fb_due_ms;
static void                  rl_r79_wake_fb_poll(void);

static int rl_r37_is_native_menu_scr(void)
{
    uint32_t scr = __atomic_load_n(&g_rl_vdf_last_scr, __ATOMIC_RELAXED);
    return ((scr >= 0x26bu && scr <= 0x2bau) || (scr >= 0x2c0u && scr <= 0x2ebu) ||
            scr == 0x2efu || (scr >= 0x2f1u && scr <= 0x301u) || scr == 0xcfu);
}

static uint32_t rl_r40_hook_check_needs_update(void *ge)
{
    if (!ge) return 0u;
    uint32_t rc = (*((const volatile uint8_t *)ge + 0x890u) != 0u)
                ? 0u /* 等价覆盖原函数 +10B 处 cbnz r6, #0x54f308 (movs r0,#0; pop) */
                : (g_rl_r40_orig_chk_upd ? g_rl_r40_orig_chk_upd(ge) : 0u);
    uint64_t wms = __atomic_load_n(&g_rl_h17_str_wake_ms, __ATOMIC_ACQUIRE);
    if (wms != 0ULL) {
        uint64_t now = g5_msec_now();
        if (now >= wms + 35000ULL) {
            __atomic_store_n(&g_rl_h17_str_wake_ms, 0ULL, __ATOMIC_RELEASE);
        } else if (rc != 0u && now >= __atomic_load_n(&g_rl_h17_wake_chk_log_ms, __ATOMIC_RELAXED) + 2000ULL) {
            __atomic_store_n(&g_rl_h17_wake_chk_log_ms, now, __ATOMIC_RELAXED);
            uint32_t wn = __sync_add_and_fetch(&g_rl_h17_wake_chk_cnt, 1u);
            if (wn <= 16u) {
                logf_("RL_H17_WAKE_UI_CHK #%u: dt=%ums scr=0x%x rc=%u f890=%u f1ae=%u sup1b0=%d t870=%d pend=%u",
                      wn, (unsigned)(now - wms), __atomic_load_n(&g_rl_vdf_last_scr, __ATOMIC_RELAXED), rc,
                      (unsigned)*((const volatile uint8_t *)ge + 0x890u),
                      (unsigned)*((const volatile uint8_t *)ge + 0x856u),
                      (int)*(const volatile int32_t *)((const uint8_t *)ge + 0x858u),
                      (int)*(const volatile int32_t *)((const uint8_t *)ge + 0x870u),
                      __atomic_load_n(&g_rl_ge_need_present, __ATOMIC_RELAXED));
            }
        }
    }
    uint32_t open = __atomic_load_n(&g_rl_r38_panel_open, __ATOMIC_ACQUIRE);
    uint32_t vis  = __atomic_load_n(&g_rl_r38_comp_vis, __ATOMIC_ACQUIRE);
    uint32_t pend = __atomic_load_n(&g_rl_ge_need_present, __ATOMIC_ACQUIRE);
    __atomic_store_n(&g_rl_r40_pend_forced, 0u, __ATOMIC_RELEASE);
    if (pend != 0u) {
        (void)__sync_bool_compare_and_swap(&g_rl_ge_need_present, pend, pend - 1u);
        *((volatile uint8_t *)ge + 0x856u) = 1u;
        __atomic_store_n(&g_rl_vdf_force_once, 1u, __ATOMIC_RELEASE);
        if (__atomic_load_n(&g_rl_r38_force_frames, __ATOMIC_RELAXED) == 0u) {
            __atomic_store_n(&g_rl_r38_force_frames, 1u, __ATOMIC_RELEASE);
        }
        if (rc != 0u) {
            __atomic_store_n(&g_rl_r40_pend_forced, 1u, __ATOMIC_RELEASE);
            uint32_t n = __sync_add_and_fetch(&g_rl_r40_pend_flush_cnt, 1u);
            if (n <= 24u) {
                logf_("RL_R40_PEND_FLUSH #%u: rc=%u->0 pend=%u ge=%p", n, rc, pend, ge);
            }
            rc = 0u; /* appFw+0x54faa4 仅 r8==0 时执行 drawFramebuffer，原 rc=1 仍跳过绘制 */
        }
    }
    if (open != 0u) {
        __atomic_store_n(&g_rl_h13_drain_active, 0u, __ATOMIC_RELEASE);
        if (__atomic_load_n(&g_rl_r38_ui_dirty, __ATOMIC_ACQUIRE) != 0u || vis < 2u ||
            __atomic_load_n(&g_rl_r38_need_dfb, __ATOMIC_ACQUIRE) != 0u) {
            __atomic_store_n(&g_rl_r40_pend_forced, 0u, __ATOMIC_RELEASE);
            return 0u;
        }
        return rc;
    }
    if (__atomic_load_n(&g_rl_r38_closing_draw, __ATOMIC_ACQUIRE) != 0u) {
        __atomic_store_n(&g_rl_h13_drain_active, 0u, __ATOMIC_RELEASE);
        __atomic_store_n(&g_rl_r40_pend_forced, 0u, __ATOMIC_RELEASE);
        return 0u;
    }
    if (rc == 0u && pend == 0u && !rl_r37_is_native_menu_scr() &&
        __atomic_load_n(&g_rl_h13_drain_done, __ATOMIC_ACQUIRE) == 0u &&
        __atomic_load_n(&g_rl_last_drawfb_dt_ms, __ATOMIC_ACQUIRE) >= 18u) {
        uint64_t now_ms = g5_msec_now();
        uint64_t end_ms = __atomic_load_n(&g_rl_last_drawfb_end_ms, __ATOMIC_ACQUIRE);
        uint32_t skips  = __atomic_load_n(&g_rl_h13_drain_skips, __ATOMIC_ACQUIRE);
        if (end_ms != 0ULL && now_ms >= end_ms && (now_ms - end_ms) < 10ULL && skips < 6u) {
            __atomic_store_n(&g_rl_h13_drain_skips, skips + 1u, __ATOMIC_RELEASE);
            __atomic_store_n(&g_rl_h13_drain_active, 1u, __ATOMIC_RELEASE);
            return 2u;
        }
        __atomic_store_n(&g_rl_h13_drain_active, 0u, __ATOMIC_RELEASE);
        __atomic_store_n(&g_rl_h13_drain_done, 1u, __ATOMIC_RELEASE);
    } else if (__atomic_load_n(&g_rl_h13_drain_active, __ATOMIC_ACQUIRE) != 0u) {
        __atomic_store_n(&g_rl_h13_drain_active, 0u, __ATOMIC_RELEASE);
    }
    return rc;
}

static rl_r40_chk_upd_fn_t rl_r40_install_chk_upd_tramp(uintptr_t va, void *hook_fn)
{
    uintptr_t addr = va & ~(uintptr_t)1u;
    if ((addr & 3u) != 2u) return NULL;
    uint8_t *pool = (uint8_t *)mmap(NULL, 4096u, PROT_READ | PROT_WRITE | PROT_EXEC,
                                    MAP_PRIVATE | MAP_ANONYMOUS, -1, 0);
    if (pool == MAP_FAILED) return NULL;
    memcpy(pool, (const void *)addr, 10u);
    pool[10] = 0x00u; pool[11] = 0xbfu;
    uint16_t *t16 = (uint16_t *)(pool + 12u);
    t16[0] = 0xF8DFu; t16[1] = 0xF000u;
    *(uint32_t *)(pool + 16u) = (uint32_t)(addr + 12u + 1u);
    __builtin___clear_cache((char *)pool, (char *)(pool + 20u));
    (void)mprotect((void *)pool, 4096u, PROT_READ | PROT_EXEC);

    uintptr_t page = addr & ~(uintptr_t)4095u;
    if (mprotect((void *)page, 8192u, PROT_READ | PROT_WRITE | PROT_EXEC) != 0) {
        munmap(pool, 4096u);
        return NULL;
    }
    uint16_t *p16 = (uint16_t *)addr;
    p16[0] = 0xBF00u; p16[1] = 0xF8DFu; p16[2] = 0xF000u;
    uint32_t to = (uint32_t)(uintptr_t)hook_fn;
    memcpy((void *)(addr + 6u), &to, 4u);
    p16[5] = 0xBF00u;
    __builtin___clear_cache((char *)addr, (char *)(addr + 12u));
    return (rl_r40_chk_upd_fn_t)(pool + 1u);
}

static int rl_r37_wrap_osal_rcv_msg_tmo(uintptr_t qid, void **pmsg, int32_t tmout_ms, uintptr_t a3)
{
    uintptr_t lr = (uintptr_t)__builtin_return_address(0) & ~(uintptr_t)1u;
    int32_t eff_ms = tmout_ms;
    uintptr_t base = g_rl_r37_app_base;
    int h13_draining = 0;

    if (base && lr >= base + RL_R37_UI_RCV_LR_MIN_OFF && lr <= base + RL_R37_UI_RCV_LR_MAX_OFF) {
        uint32_t open = __atomic_load_n(&g_rl_r38_panel_open, __ATOMIC_ACQUIRE);
        if (__atomic_exchange_n(&g_rl_h13_drain_active, 0u, __ATOMIC_ACQ_REL) != 0u) {
            h13_draining = 1;
            eff_ms = 0;
        } else if (__atomic_load_n(&g_rl_ge_need_present, __ATOMIC_ACQUIRE) != 0u ||
            (open != 0u &&
             (__atomic_load_n(&g_rl_r38_ui_dirty, __ATOMIC_ACQUIRE) != 0u ||
              __atomic_load_n(&g_rl_r38_need_dfb, __ATOMIC_ACQUIRE) != 0u ||
              __atomic_load_n(&g_rl_r38_comp_vis, __ATOMIC_ACQUIRE) < 2u)) ||
            __atomic_load_n(&g_rl_r38_closing_draw, __ATOMIC_ACQUIRE) != 0u) {
            if (eff_ms < 0 || eff_ms > 2) eff_ms = 2;
        } else if (g5_msec_now() < __atomic_load_n(&g_rl_r58_touch_wake_ms, __ATOMIC_ACQUIRE) &&
                   (eff_ms < 0 || eff_ms > 8)) {
            eff_ms = 8;
        } else if (__atomic_load_n(&g_rl_r79_wake_fb_due_ms, __ATOMIC_ACQUIRE) != 0ULL &&
                   (eff_ms < 0 || eff_ms > 25)) {
            eff_ms = 25;
        } else if (open != 0u && (eff_ms < 0 || eff_ms > 16)) {
            eff_ms = 16;
        } else if (eff_ms < 0) {
            uint32_t scr = __atomic_load_n(&g_rl_vdf_last_scr, __ATOMIC_RELAXED);
            if (__atomic_load_n(&g_rl_vdf_pcm_burst, __ATOMIC_ACQUIRE) != 0u ||
                scr == 0x2bbu || scr == 0x2f0u || scr == 0x2ecu) eff_ms = 16;
        } else if (tmout_ms > 0 && tmout_ms <= 30) {
            static uint64_t s_next_ns = 0ULL;
            struct timespec ts = {0, 0};
            if (clock_gettime(CLOCK_MONOTONIC, &ts) == 0) {
                uint64_t now_ns = (uint64_t)ts.tv_sec * 1000000000ULL + (uint64_t)ts.tv_nsec;
                if (s_next_ns == 0ULL || now_ns + 2000000ULL >= s_next_ns) {
                    s_next_ns += RL_R37_FRAME_NS_60HZ;
                    if (s_next_ns < now_ns + 1000000ULL || s_next_ns > now_ns + 33333334ULL) {
                        s_next_ns = now_ns + RL_R37_FRAME_NS_60HZ;
                    }
                }
                uint64_t rem_ns = (s_next_ns > now_ns) ? (s_next_ns - now_ns) : 2000000ULL;
                eff_ms = (int32_t)((rem_ns + 500000ULL) / 1000000ULL);
                if (eff_ms < 1) eff_ms = 1;
                else if (eff_ms > 16) eff_ms = 16;
                uint32_t n = __sync_add_and_fetch(&g_rl_r37_pll_log_cnt, 1u);
                if (n <= 8u) {
                    logf_("RL_R37_60HZ_PLL #%u: qid=0x%lx tmo=%d->%d rem_us=%llu",
                          n, (unsigned long)qid, (int)tmout_ms, (int)eff_ms,
                          (unsigned long long)(rem_ns / 1000ULL));
                }
            }
        }
    }
    int rcv_rc = g_rl_r37_orig_rcv_tmo ? g_rl_r37_orig_rcv_tmo(qid, pmsg, eff_ms, a3) : -1;
    if (h13_draining) {
        if (rcv_rc != 0) {
            __atomic_store_n(&g_rl_h13_drain_done, 1u, __ATOMIC_RELEASE);
        } else {
            uint32_t dm = __sync_add_and_fetch(&g_rl_h13_drain_msgs, 1u);
            if (dm == 1u || (dm % 200u) == 0u) {
                logf_("RL_H13_DRAIN_STAT: coalesced_msgs=%u last_dfb=%ums",
                      (unsigned)dm, (unsigned)__atomic_load_n(&g_rl_last_drawfb_dt_ms, __ATOMIC_RELAXED));
            }
        }
    }
    if (base && lr >= base + RL_R37_UI_RCV_LR_MIN_OFF && lr <= base + RL_R37_UI_RCV_LR_MAX_OFF) rl_r79_wake_fb_poll();
    return rcv_rc;
}

static int rl_r37_patch_ui_tick_60hz(uintptr_t app_base)
{
    static const uint8_t sig_chk[8] = {
        0xd0u, 0xe9u, 0x00u, 0x23u, 0x46u, 0xf2u, 0xf4u, 0x20u
    };
    static const uint8_t sig_upd[22] = {
        0x46u, 0xf2u, 0xf5u, 0x20u, 0x00u, 0x21u, 0x80u, 0x1au,
        0x61u, 0xebu, 0x03u, 0x01u, 0xc7u, 0xe9u, 0x08u, 0x01u,
        0x04u, 0xe0u, 0x46u, 0xf2u, 0xf5u, 0x22u
    };
    static const uint8_t movw_r0_9900[4] = { 0x42u, 0xf2u, 0xacu, 0x60u };
    static const uint8_t movw_r0_9901[4] = { 0x42u, 0xf2u, 0xadu, 0x60u };
    static const uint8_t movw_r2_9901[4] = { 0x42u, 0xf2u, 0xadu, 0x62u };

    if (memcmp((const void *)(app_base + RL_R37_UI_TICK_CHK_OFF), sig_chk, sizeof(sig_chk)) != 0 ||
        memcmp((const void *)(app_base + RL_R37_UI_TICK_UPD_OFF), sig_upd, sizeof(sig_upd)) != 0) {
        return 0;
    }
    uintptr_t page = (app_base + RL_R37_UI_TICK_CHK_OFF) & ~(uintptr_t)4095u;
    if (mprotect((void *)page, 8192u, PROT_READ | PROT_WRITE | PROT_EXEC) != 0) {
        return 0;
    }
    memcpy((void *)(app_base + RL_R37_UI_TICK_CMP_OFF), movw_r0_9900, 4u);
    memcpy((void *)(app_base + RL_R37_UI_TICK_UPD_OFF), movw_r0_9901, 4u);
    memcpy((void *)(app_base + RL_R37_UI_TICK_RST_OFF), movw_r2_9901, 4u);
    __builtin___clear_cache((char *)(app_base + RL_R37_UI_TICK_CMP_OFF),
                            (char *)(app_base + RL_R37_UI_TICK_RST_OFF + 4u));
    return 1;
}

static inline void rl_r37_install_ui60(uintptr_t app_base)
{
    if (!app_base) return;
    g_rl_r37_app_base = app_base;

    static const uint8_t sig_chk_upd[12] = {
        0xf8u, 0xb5u, 0x05u, 0x46u, 0x90u, 0xf8u, 0x90u, 0x68u, 0x00u, 0xafu, 0xc6u, 0xb9u
    };

    int ok_pend = 0;
    if (memcmp((const void *)(app_base + RL_R40_CHK_UPD_OFF), sig_chk_upd, 12u) == 0) {
        g_rl_r40_orig_chk_upd = rl_r40_install_chk_upd_tramp(
            app_base + RL_R40_CHK_UPD_OFF, (void *)rl_r40_hook_check_needs_update);
        ok_pend = (g_rl_r40_orig_chk_upd != NULL) ? 1 : 0;
    }

    int ok_tick = rl_r37_patch_ui_tick_60hz(app_base);
    int ok_pll  = 0;
    g_rl_r37_orig_rcv_tmo = (rl_r37_rcv_tmo_fn_t)dlsym(RTLD_DEFAULT, "osal_rcv_msg_tmo");
    if (g_rl_r37_orig_rcv_tmo && ok_tick) {
        hook_got_slot(app_base, RL_R37_GOT_RCV_TMO_OFF,
                      (void *)rl_r37_wrap_osal_rcv_msg_tmo, "appFw:GOT[osal_rcv_msg_tmo]_60hz");
        ok_pll = 1;
    }

    logf_("RL_R40_UI60_INIT: vui_native=1 pend_flush=%d tick_9900=%d pll_60hz=%d",
          ok_pend, ok_tick, ok_pll);
}

#endif /* ZVE10_RAMLIVE */
#endif /* ASTRA_RAMLIVE_R37_UI60_H */
