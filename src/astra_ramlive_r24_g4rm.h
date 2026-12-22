#ifndef ASTRA_RAMLIVE_R24_G4RM_H
#define ASTRA_RAMLIVE_R24_G4RM_H

/*
 * astra_ramlive_r24_g4rm.h —— R24f 四代 RM 退场后残留 GPU 提交与 /dev/dmpgles2 硬件锁封口模块
 *
 * 判据（这段代码证明什么）：
 *   1. 经真机 R24e 日志 (L0922..L0943) 与 libObj.so 反汇编实证：插 SD 卡切入 USB 界面 (scr=0x21f) 时，
 *      四代残留线程 tid=398 (Appframework) 唤醒进入 libObj+0x7d3982 -> 0x774130(rm_submit) ->
 *      0x775d10(rm_rqueue_enqueue) -> 0x775670(ioctl /dev/dmpgles2 0xc0048211 加锁)，
 *      随后解引用已回收 RM 池 0x0b83300c 触发 SIGSEGV 并由 crash_handler pthread_exit(NULL) 退出，
 *      跳过 0x7756e0 (0xc0048212 解锁) 导致内核全局 /dev/dmpgles2 硬件锁永久泄露，
 *      数毫秒后五代主 UI 线程在 drawFramebuffer 内核态永久死锁，表现为空有 USB 画面、按键触控全失效。
 *   2. 经 libObj.so 全量调用点审计：0x774130 全部 11 个调用点均忽略 r0 并正常释放命令缓冲返回；
 *      0x775670 (25 处) 与 0x7756e0 (28 处) 均严格位于四代 RM (0x7757b0..0x777212) 内部；
 *      且全部共享同一 dmpgles2 fd 全局槽 libObj+0x013eed7c。
 *   3. 仅在 libObj:rm_exit(0x774111) 返回后，按 8B 签名校验对这 4 个入口做纯内存 COW 覆写
 *      `movs r0, #0; bx lr` (00 20 70 47) 并将 libObj+0x013eed7c 置 -1，磁盘 /usr/lib/libObj.so 零修改，
 *      从根源杜绝四代残留线程再碰已释放 RM 池或锁定/误解五代 /dev/dmpgles2 硬件锁。
 */
#ifdef ZVE10_RAMLIVE

static int ramlive_r24f_patch_ret0(uintptr_t g4base, uint32_t off,
                                   const uint8_t exp8[8], const char *tag)
{
    static const uint8_t ret0_4[4] = { 0x00u, 0x20u, 0x70u, 0x47u }; /* movs r0, #0; bx lr */
    uintptr_t va = g4base + off;
    const uint8_t *cur = (const uint8_t *)va;
    if (memcmp(cur, ret0_4, 4u) == 0 && memcmp(cur + 4u, exp8 + 4u, 4u) == 0) {
        return 1; /* 幂等已打补丁 */
    }
    if (memcmp(cur, exp8, 8u) != 0) {
        logf_("RL_R24_G4RM_MUTE: WARN %s (+0x%x) 8B 签名不匹配，跳过", tag, off);
        return -1;
    }
    uintptr_t page = va & ~(uintptr_t)0xfffu;
    if (mprotect((void *)page, 4096u, PROT_READ | PROT_WRITE | PROT_EXEC) != 0) {
        logf_("RL_R24_G4RM_MUTE: WARN %s mprotect(RWX) 失败 errno=%d", tag, errno);
        return -2;
    }
    memcpy((void *)va, ret0_4, 4u);
    __builtin___clear_cache((char *)va, (char *)(va + 4u));
    (void)mprotect((void *)page, 4096u, PROT_READ | PROT_EXEC);
    return (memcmp(cur, ret0_4, 4u) == 0) ? 0 : -3;
}

static void ramlive_r24f_mute_g4_rm(uintptr_t g4base)
{
    if (!g4base) return;
    static const uint8_t sig_sub[8] = { 0x2du, 0xe9u, 0xf0u, 0x41u, 0x00u, 0xafu, 0x05u, 0x46u };
    static const uint8_t sig_enq[8] = { 0x2du, 0xe9u, 0xf0u, 0x4fu, 0x8fu, 0xb0u, 0x00u, 0xafu };
    static const uint8_t sig_lk[8]  = { 0xf0u, 0xb5u, 0x83u, 0xb0u, 0x13u, 0x4cu, 0x14u, 0x4du };
    static const uint8_t sig_ulk[8] = { 0x90u, 0xb5u, 0x83u, 0xb0u, 0x00u, 0xafu, 0x07u, 0xf1u };

    int r_sub = ramlive_r24f_patch_ret0(g4base, 0x00774130u, sig_sub, "rm_submit");
    int r_enq = ramlive_r24f_patch_ret0(g4base, 0x00775d10u, sig_enq, "rm_rqueue_enqueue");
    int r_lk  = ramlive_r24f_patch_ret0(g4base, 0x00775670u, sig_lk,  "rm_hw_lock_8211");
    int r_ulk = ramlive_r24f_patch_ret0(g4base, 0x007756e0u, sig_ulk, "rm_hw_unlock_8212");

    int old_fd = -99;
    if (r_lk >= 0 && r_ulk >= 0) {
        volatile int *pfd = (volatile int *)(g4base + 0x013eed7cu);
        old_fd = *pfd;
        if (old_fd >= 0) *pfd = -1;
    }
    logf_("RL_R24_G4RM_MUTE: post-rm_exit COW 封口 sub=%d enq=%d lk=%d ulk=%d old_g4_dmpgles2_fd=%d->%d",
          r_sub, r_enq, r_lk, r_ulk, old_fd, (old_fd >= 0 && r_lk >= 0 && r_ulk >= 0) ? -1 : old_fd);
}

/*
 * 判据（这段代码证明什么）：
 *   经 /proc/klog 实证：Stage 3 热切间歇性 WARMBOOT 100% 源自 osal_uipc.ko msgq.c:1871 kernel BUG()
 *   ("0x1706048 Already free", check_dynamic_sem_id <- osal_wai_sem_tmo)，调用栈为四代残留线程
 *   Appframework (tid=398) 唤醒进入 libObj+0x8a6bc4 -> 0x619755 -> 0x64440c -> 0x6f932c -> 0x6f6e04 ->
 *   0x6fb0f0(vdf_if_port_send_break) 对 grm_term 已释放的动态信号量 *(libObj+0x145dbbc) 调 osal_wai_sem_tmo。
 *   1. 在 uxengine_sus 前先 COW 封口 0x8a6bc4(Appframework 绘制入口) 与 0x6f932c(GRM 更新入口) 并等待 20ms，
 *      消除与 uxengine_sus/grm_term 并发竞态；
 *   2. 在 grm_term 返回后 COW 封口全部 4 个 vdf_if_port_send_* 与 2 个 GRM 信号量回调，
 *      彻底杜绝四代残留线程访问已释放 GRM 信号量触发内核 BUG()，磁盘 /usr/lib/libObj.so 零写入。
 */
static void ramlive_r33_mute_g4_appfw_draw(uintptr_t g4base)
{
    if (!g4base) return;
    static const uint8_t sig_draw[8] = { 0x2du, 0xe9u, 0xf0u, 0x41u, 0x04u, 0x46u, 0x21u, 0x4du };
    static const uint8_t sig_upd[8]  = { 0xb0u, 0xb5u, 0x00u, 0xafu, 0x04u, 0x46u, 0xfbu, 0xf7u };
    int r_draw = ramlive_r24f_patch_ret0(g4base, 0x008a6bc4u, sig_draw, "appfw_draw");
    int r_upd  = ramlive_r24f_patch_ret0(g4base, 0x006f932cu, sig_upd,  "grm_update");
    usleep(20000);
    logf_("RL_R33_G4DRAW_MUTE: pre-uxengine_sus COW 封口 draw=%d upd=%d (drain 20ms)", r_draw, r_upd);
}

static void ramlive_r33_mute_g4_grm_vdf(uintptr_t g4base)
{
    if (!g4base) return;
    static const uint8_t sig_brk[8] = { 0x80u, 0xb5u, 0x86u, 0xb0u, 0x17u, 0x49u, 0x00u, 0xafu };
    static const uint8_t sig_s3[8]  = { 0x80u, 0xb5u, 0x86u, 0xb0u, 0x17u, 0x49u, 0x00u, 0xafu };
    static const uint8_t sig_s7[8]  = { 0x90u, 0xb5u, 0x87u, 0xb0u, 0x18u, 0x49u, 0x00u, 0xafu };
    static const uint8_t sig_s5[8]  = { 0xb0u, 0xb5u, 0x0cu, 0x46u, 0x86u, 0xb0u, 0x1cu, 0x49u };
    static const uint8_t sig_cb1[8] = { 0x98u, 0xb5u, 0x01u, 0x20u, 0x16u, 0x4cu, 0x00u, 0xafu };
    static const uint8_t sig_cb2[8] = { 0x98u, 0xb5u, 0x01u, 0x20u, 0x14u, 0x4cu, 0x16u, 0x21u };
    int r0 = ramlive_r24f_patch_ret0(g4base, 0x006fb0f0u, sig_brk, "vdf_send_break");
    int r1 = ramlive_r24f_patch_ret0(g4base, 0x006fb178u, sig_s3,  "vdf_send_3");
    int r2 = ramlive_r24f_patch_ret0(g4base, 0x006fb200u, sig_s7,  "vdf_send_7");
    int r3 = ramlive_r24f_patch_ret0(g4base, 0x006fb28cu, sig_s5,  "vdf_send_5");
    int r4 = ramlive_r24f_patch_ret0(g4base, 0x006f53d0u, sig_cb1, "grm_sem_cb1");
    int r5 = ramlive_r24f_patch_ret0(g4base, 0x006f5458u, sig_cb2, "grm_sem_cb2");
    logf_("RL_R33_G4GRM_MUTE: post-grm_term COW 封口 brk=%d s3=%d s7=%d s5=%d cb1=%d cb2=%d",
          r0, r1, r2, r3, r4, r5);
}

/*
 * H17v5: 封口四代退场后残留于 libIMDB_fw_37204.so 的 UXEngine STR 回调，
 *   并将四代 InfraInput(+0x8c2394/+0x8c2358)、InfraTp(+0x8b9e54/+0x8b9dfc) 及
 *   GRM(+0x686068/+0x6860f4 -> libOb5 eglSuspendDMP +0x134420 / eglResumeDMP +0x134360, ioctl 0x8208/0x8209)
 *   原位桥接至五代 libOb5，根除 STR 唤醒首帧 GPU 28.4s 超时与按键/触控失灵。
 */
static uintptr_t         g_rl_h17_ob5_base = 0u, g_rl_h17_app_base = 0u;
static volatile uint32_t g_rl_h17_ob5_egl_ok = 0u, g_rl_h17_ob5_fbrm_ok = 0u, g_rl_h17_str_log_cnt = 0u;
static volatile uint32_t g_rl_h17_gpu_suspended = 0u, g_rl_h17_in_drawfb = 0u, g_rl_h17_fbrm_suspended = 0u;

static uint32_t rl_h17_get_vdf_port_state(uintptr_t ob5)
{
    static const uint8_t sig_gp[8] = { 0xf8u, 0xb5u, 0x00u, 0xafu, 0x10u, 0x4cu, 0x11u, 0x4bu };
    if (!ob5 || memcmp((const void *)(ob5 + 0x0011f6e0u), sig_gp, 8u) != 0) return 99u;
    void *port = ((void *(*)(void))((ob5 + 0x0011f6e0u) | 1u))();
    return port ? *(const volatile uint32_t *)((uintptr_t)port + 0x58u) : 99u;
}

static int rl_h17_call_ob5_u32(uint32_t off, uint32_t a0, const char *tag)
{
    uintptr_t ob5 = __atomic_load_n(&g_rl_h17_ob5_base, __ATOMIC_ACQUIRE);
    int rc = 0;
    if (ob5) rc = ((int (*)(uint32_t))((ob5 + off) | 1u))(a0);
    if (__sync_add_and_fetch(&g_rl_h17_str_log_cnt, 1u) <= 48u)
        logf_("RL_H17_IMDB_STR [%s]: ob5=0x%lx a0=%u -> rc=%d", tag, (unsigned long)ob5, a0, rc);
    return rc;
}

static int rl_h17_imdb_in_sus(uint32_t a0) { return rl_h17_call_ob5_u32(0x002080f8u, a0, "in_sus"); }
static int rl_h17_imdb_tp_sus(uint32_t a0) { return rl_h17_call_ob5_u32(0x00201318u, a0, "tp_sus"); }
static int rl_h17_imdb_in_res(uint32_t a0)
{
    __atomic_store_n(&g_rl_r58_touch_wake_ms, g5_msec_now() + 6000ULL, __ATOMIC_RELEASE);
    __atomic_store_n(&g_rl_ge_need_present, 4u, __ATOMIC_RELEASE);
    return rl_h17_call_ob5_u32(0x002080bcu, a0, "in_res");
}
static int rl_h17_imdb_tp_res(uint32_t a0)
{
    int rc = rl_h17_call_ob5_u32(0x002012c0u, a0, "tp_res");
    g5_rearm_tp_hw("imdb_tp_res");
    return rc;
}

static int rl_h17_imdb_grm_sus(void)
{
    __atomic_store_n(&g_rl_h17_gpu_suspended, 1u, __ATOMIC_RELEASE);
    for (unsigned w = 0u; w < 100u && __atomic_load_n(&g_rl_h17_in_drawfb, __ATOMIC_ACQUIRE) != 0u; ++w)
        usleep(2000);
    uintptr_t ob5 = __atomic_load_n(&g_rl_h17_ob5_base, __ATOMIC_ACQUIRE);
    int egl_rc = -1, fb_did = 0;
    uint32_t pst = rl_h17_get_vdf_port_state(ob5);
    if (pst == 1u) { (void)rl_r77_heal_vdf_port("orphan_s1"); pst = rl_h17_get_vdf_port_state(ob5); }
    for (unsigned w = 0u; w < 80u && pst != 0u && pst != 99u; ++w) {
        usleep(2000);
        pst = rl_h17_get_vdf_port_state(ob5);
    }
    uint64_t t0 = g5_msec_now();
    if (ob5 && __atomic_load_n(&g_rl_h17_ob5_egl_ok, __ATOMIC_ACQUIRE) != 0u)
        egl_rc = ((int (*)(void))((ob5 + 0x00134420u) | 1u))();
    if (ob5 && __atomic_load_n(&g_rl_h17_ob5_fbrm_ok, __ATOMIC_ACQUIRE) != 0u && pst == 0u) {
        ((void (*)(void))((ob5 + 0x0011f2c6u) | 1u))();
        __atomic_store_n(&g_rl_h17_fbrm_suspended, 1u, __ATOMIC_RELEASE);
        fb_did = 1;
    }
    uint32_t dt = (uint32_t)(g5_msec_now() - t0);
    if (__sync_add_and_fetch(&g_rl_h17_str_log_cnt, 1u) <= 48u)
        logf_("RL_H17_IMDB_STR [grm_sus]: ob5=0x%lx egl_rc=%d fb=%d pst=%u dt=%ums indfb=%u",
              (unsigned long)ob5, egl_rc, fb_did, pst, dt, __atomic_load_n(&g_rl_h17_in_drawfb, __ATOMIC_ACQUIRE));
    return 0;
}

static int rl_h17_imdb_grm_res(void)
{
    uintptr_t ob5 = __atomic_load_n(&g_rl_h17_ob5_base, __ATOMIC_ACQUIRE);
    int egl_rc = -1, fb_did = 0;
    uint64_t t0 = g5_msec_now();
    if (__atomic_exchange_n(&g_rl_h17_fbrm_suspended, 0u, __ATOMIC_ACQ_REL) != 0u &&
        ob5 && __atomic_load_n(&g_rl_h17_ob5_fbrm_ok, __ATOMIC_ACQUIRE) != 0u) {
        ((void (*)(void))((ob5 + 0x0011f2a4u) | 1u))();
        fb_did = 1;
    }
    if (ob5 && __atomic_load_n(&g_rl_h17_ob5_egl_ok, __ATOMIC_ACQUIRE) != 0u)
        egl_rc = ((int (*)(void))((ob5 + 0x00134360u) | 1u))();
    uint32_t dt = (uint32_t)(g5_msec_now() - t0);
    __atomic_store_n(&g_rl_h17_gpu_suspended, 0u, __ATOMIC_RELEASE);
    __atomic_store_n(&g_rl_ge_need_present, 4u, __ATOMIC_RELEASE);
    if (__sync_add_and_fetch(&g_rl_h17_str_log_cnt, 1u) <= 48u)
        logf_("RL_H17_IMDB_STR [grm_res]: ob5=0x%lx fb=%d egl_rc=%d dt=%ums", (unsigned long)ob5, fb_did, egl_rc, dt);
    return 0;
}

static void rl_h17_bind_ob5_str(uintptr_t ob5_base)
{
    if (!ob5_base) return;
    static const uint8_t s4[4]     = { 0xb0u, 0xb5u, 0x84u, 0xb0u };
    static const uint8_t s_esus[8] = { 0x22u, 0x4bu, 0x2du, 0xe9u, 0xf0u, 0x41u, 0x7bu, 0x44u };
    static const uint8_t s_eres[8] = { 0x2au, 0x4bu, 0x2du, 0xe9u, 0xf0u, 0x41u, 0x7bu, 0x44u };
    static const uint8_t s_fsus[8] = { 0x80u, 0xb5u, 0x08u, 0x21u, 0x00u, 0xafu, 0x01u, 0x20u };
    static const uint8_t s_fres[8] = { 0x80u, 0xb5u, 0x0au, 0x21u, 0x00u, 0xafu, 0x01u, 0x20u };
    if (memcmp((const void *)(ob5_base + 0x002080bcu), s4, 4u) == 0 &&
        memcmp((const void *)(ob5_base + 0x002080f8u), s4, 4u) == 0 &&
        memcmp((const void *)(ob5_base + 0x002012c0u), s4, 4u) == 0 &&
        memcmp((const void *)(ob5_base + 0x00201318u), s4, 4u) == 0) {
        uint32_t egl_ok = (memcmp((const void *)(ob5_base + 0x00134420u), s_esus, 8u) == 0 &&
                           memcmp((const void *)(ob5_base + 0x00134360u), s_eres, 8u) == 0) ? 1u : 0u;
        uint32_t fb_ok  = (memcmp((const void *)(ob5_base + 0x0011f2c6u), s_fsus, 8u) == 0 &&
                           memcmp((const void *)(ob5_base + 0x0011f2a4u), s_fres, 8u) == 0) ? 1u : 0u;
        __atomic_store_n(&g_rl_h17_ob5_egl_ok, egl_ok, __ATOMIC_RELEASE);
        __atomic_store_n(&g_rl_h17_ob5_fbrm_ok, fb_ok, __ATOMIC_RELEASE);
        __atomic_store_n(&g_rl_h17_ob5_base, ob5_base, __ATOMIC_RELEASE);
        logf_("RL_H17_OB5_STR_BIND: ob5=0x%lx in=(+0x2080f8,+0x2080bc) tp=(+0x201318,+0x2012c0) egl_ok=%u fbrm_ok=%u",
              (unsigned long)ob5_base, egl_ok, fb_ok);
    }
}

static void rl_h17_ensure_appfw_594_cb(void)
{
    uintptr_t app = __atomic_load_n(&g_rl_h17_app_base, __ATOMIC_ACQUIRE);
    if (!app) return;
    static const uint8_t sig_rb[8] = { 0x43u, 0x68u, 0xb0u, 0xb5u, 0x04u, 0x46u, 0x00u, 0xafu };
    if (memcmp((const void *)(app + 0x005482e4u), sig_rb, 8u) != 0) return;
    void *mgr = *(void *const volatile *)(app + 0x03d53a64u);
    if ((uintptr_t)mgr < 0x10000u || (uintptr_t)mgr >= 0xc0000000u || ((uintptr_t)mgr & 3u) != 0u) return;
    uint32_t cb1 = *(const volatile uint32_t *)((uintptr_t)mgr + 4u);
    uint32_t cb2 = *(const volatile uint32_t *)((uintptr_t)mgr + 8u);
    if (cb1 != 0u && cb2 == 0u) {
        int rc = ((int (*)(void *))((app + 0x005482e4u) | 1u))(mgr);
        logf_("RL_H17_WAKE_594_RESTORE: mgr=%p cb1=%u cb2=%u->%u rc=%d",
              mgr, cb1, cb2, *(const volatile uint32_t *)((uintptr_t)mgr + 8u), rc);
    }
}

static void rl_h17_bind_appfw_wake_input(uintptr_t app_base)
{
    if (!app_base) return;
    __atomic_store_n(&g_rl_h17_app_base, app_base, __ATOMIC_RELEASE);
    static const uint8_t exp8[8]   = { 0xf8u, 0xf7u, 0x26u, 0xfdu, 0xf8u, 0xf7u, 0xd6u, 0xfdu };
    static const uint8_t sig_rb[8] = { 0x43u, 0x68u, 0xb0u, 0xb5u, 0x04u, 0x46u, 0x00u, 0xafu };
    static const uint8_t bl_rb[4]  = { 0xf8u, 0xf7u, 0x88u, 0xfdu }; /* bl #0x5482e4 */
    int patched = 0;
    uintptr_t va = app_base + 0x0054f7d0u, pg = (va - 4u) & ~(uintptr_t)4095u;
    if (memcmp((const void *)(va - 4u), exp8, 8u) == 0 &&
        memcmp((const void *)(app_base + 0x005482e4u), sig_rb, 8u) == 0 &&
        mprotect((void *)pg, 8192u, PROT_READ | PROT_WRITE | PROT_EXEC) == 0) {
        memcpy((void *)va, bl_rb, 4u);
        __builtin___clear_cache((char *)va, (char *)(va + 4u));
        (void)mprotect((void *)pg, 8192u, PROT_READ | PROT_EXEC);
        patched = (memcmp((const void *)va, bl_rb, 4u) == 0) ? 1 : 0;
    }
    logf_("RL_H17_APPFW_WAKE_IN: +0x54f7d0 reg_34->reg_both(34+594)=%d", patched);
}

static void ramlive_h17_mute_g4_str_callbacks(uintptr_t g4base)
{
    if (!g4base) return;
    static const uint8_t sig_ins[8] = { 0xb0u, 0xb5u, 0x84u, 0xb0u, 0x04u, 0xafu, 0x05u, 0x46u };
    static const uint8_t sig_tpr[8] = { 0xb0u, 0xb5u, 0x84u, 0xb0u, 0x04u, 0xafu, 0x04u, 0x46u };
    static const uint8_t sig_uxs[8] = { 0x80u, 0xb5u, 0x00u, 0xafu, 0xe3u, 0xf6u, 0x02u, 0xe0u };
    static const uint8_t sig_uxr[8] = { 0xb0u, 0xb5u, 0x00u, 0xafu, 0xffu, 0xf7u, 0x49u, 0xffu };
    static const uint8_t sig_grs[8] = { 0xb0u, 0xb5u, 0x4fu, 0xf4u, 0x80u, 0x40u, 0x1cu, 0x4cu };
    static const uint8_t sig_grr[8] = { 0xb0u, 0xb5u, 0x03u, 0x20u, 0x00u, 0xafu, 0x00u, 0x21u };
    int bi0 = 0, bi1 = 0, bt0 = 0, bt1 = 0, bg0 = 0, bg1 = 0;
    if (memcmp((const void *)(g4base + 0x008c2394u), sig_ins, 8u) == 0) { patch_thumb_jump((void *)(g4base + 0x008c2394u), (void *)rl_h17_imdb_in_sus, "libObj:infra_input_sus->ob5"); bi0 = 1; }
    if (memcmp((const void *)(g4base + 0x008c2358u), sig_ins, 8u) == 0) { patch_thumb_jump((void *)(g4base + 0x008c2358u), (void *)rl_h17_imdb_in_res, "libObj:infra_input_res->ob5"); bi1 = 1; }
    if (memcmp((const void *)(g4base + 0x008b9e54u), sig_ins, 8u) == 0) { patch_thumb_jump((void *)(g4base + 0x008b9e54u), (void *)rl_h17_imdb_tp_sus, "libObj:infra_tp_sus->ob5"); bt0 = 1; }
    if (memcmp((const void *)(g4base + 0x008b9dfcu), sig_tpr, 8u) == 0) { patch_thumb_jump((void *)(g4base + 0x008b9dfcu), (void *)rl_h17_imdb_tp_res, "libObj:infra_tp_res->ob5"); bt1 = 1; }
    if (memcmp((const void *)(g4base + 0x00686068u), sig_grs, 8u) == 0) { patch_thumb_jump((void *)(g4base + 0x00686068u), (void *)rl_h17_imdb_grm_sus, "libObj:grm_sus->ob5_egl"); bg0 = 1; }
    if (memcmp((const void *)(g4base + 0x006860f4u), sig_grr, 8u) == 0) { patch_thumb_jump((void *)(g4base + 0x006860f4u), (void *)rl_h17_imdb_grm_res, "libObj:grm_res->ob5_egl"); bg1 = 1; }
    int r2 = ramlive_r24f_patch_ret0(g4base, 0x006272b2u, sig_uxs, "uxengine_sus");
    int r3 = ramlive_r24f_patch_ret0(g4base, 0x006272cau, sig_uxr, "uxengine_res");
    logf_("RL_H17_G4STR_MUTE: bridge in=(%d,%d) tp=(%d,%d) grm_egl=(%d,%d) mute uxe=(%d,%d)",
          bi0, bi1, bt0, bt1, bg0, bg1, r2, r3);
}

#endif /* ZVE10_RAMLIVE */
#endif /* ASTRA_RAMLIVE_R24_G4RM_H */
