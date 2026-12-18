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

#endif /* ZVE10_RAMLIVE */
#endif /* ASTRA_RAMLIVE_R24_G4RM_H */
