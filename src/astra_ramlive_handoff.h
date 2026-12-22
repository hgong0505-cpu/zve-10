#ifndef ASTRA_RAMLIVE_HANDOFF_H
#define ASTRA_RAMLIVE_HANDOFF_H

/*
 * astra_ramlive_handoff.h —— WBI1 存活态 im.elf 专用四代逆序热切停靠与阻塞抓栈模块
 *
 * 判据（这段代码证明什么）：
 *   1. 经 libIMDB_fw_37204.so 原厂表（#35 infra_input -> #46 grm -> #49 uxengine -> #51 infra_tp）
 *      与 libObj.so 反汇编实证，存活态热切必须严格按逆序执行：
 *      [1] 采集 pInfraTp + infra_tp_sus(0) + 退役四代输入线程 + libmpr 保护 + callback 隔离桩；
 *      [2] libObj:uxengine_sus(0x6272b3) 挂起四代 WidgetSystem 与 ResourceManager；
 *      [3] libObj:grm_term(0x6f923d) 在 RM 存活前提下释放 SenserIf/vdf_if/RsrcAcsr/Bitmap；
 *      [4] libObj:rm_exit(0x774111) 最后拆解 IMD-RM、rqueue 与 /dev/dmpgles2；
 *   2. 对 grm_term/uxengine_sus 挂接 3s 诊断看门狗：若发生阻塞，读取 /proc/self/task/<tid>/wchan
 *      并发送 SIGUSR2 触发非致命抓栈落盘 /log/astra/ramlive.log，确保零盲猜可定位。
 */
#ifdef ZVE10_RAMLIVE

#include "astra_ramlive_dmm.h"
#include "astra_ramlive_dmm_units.h"
#include "astra_ramlive_r24_g4rm.h"

typedef struct {
    long        target_tid;
    const char *step_name;
    volatile int done;
} ramlive_watch_ctx_t;

static void *ramlive_call_watcher(void *arg)
{
    ramlive_watch_ctx_t *w = (ramlive_watch_ctx_t *)arg;
    for (int i = 0; i < 60; i++) {
        if (__atomic_load_n(&w->done, __ATOMIC_ACQUIRE)) return NULL;
        usleep(50000); /* 60 * 50ms = 3.0s */
    }
    if (__atomic_load_n(&w->done, __ATOMIC_ACQUIRE)) return NULL;

    char wpath[96], wchan[96] = "unknown";
    snprintf(wpath, sizeof(wpath), "/proc/self/task/%ld/wchan", w->target_tid);
    int fd = open(wpath, O_RDONLY);
    if (fd >= 0) {
        ssize_t n = read(fd, wchan, sizeof(wchan) - 1u);
        close(fd);
        if (n > 0) {
            wchan[n] = '\0';
            while (n > 0 && (wchan[n - 1] == '\n' || wchan[n - 1] == '\r')) wchan[--n] = '\0';
        }
    }
    logf_("RAMLIVE_WATCHDOG: %s 超过 3000ms 未返回 (tid=%ld wchan=%s)，发送 SIGUSR2 抓取实时调用栈...",
          w->step_name, w->target_tid, wchan);
    astra_ramlive_write_status("FAIL | F_HANDOFF_STALL:%s:wchan=%s", w->step_name, wchan);
    (void)syscall(SYS_tgkill, (long)getpid(), w->target_tid, (long)SIGUSR2);
    return NULL;
}

static void ramlive_start_watch(ramlive_watch_ctx_t *w, const char *name, pthread_t *th_out)
{
    w->target_tid = (long)syscall(SYS_gettid);
    w->step_name  = name;
    __atomic_store_n(&w->done, 0, __ATOMIC_RELEASE);
    pthread_attr_t at;
    pthread_attr_init(&at);
    pthread_attr_setstacksize(&at, 64u * 1024u);
    if (pthread_create(th_out, &at, ramlive_call_watcher, w) != 0) {
        *th_out = (pthread_t)0;
    }
    pthread_attr_destroy(&at);
}

static void ramlive_stop_watch(ramlive_watch_ctx_t *w, pthread_t th)
{
    __atomic_store_n(&w->done, 1, __ATOMIC_RELEASE);
    if (th) (void)pthread_join(th, NULL);
}

static int ramlive_patch_vdf_exit_gate(uintptr_t g4base)
{
    /*
     * 判据（这段代码证明什么）：
     *   经第 2 轮真机 SIGUSR2 抓栈与 libObj.so+0x7008d4..0x700906 反汇编实证：
     *   grm_dn_vdf_if 收到 0x0a 置 [r4+4]=1 后被残留 OSD 计数门禁拦回导致 grm_term 永久阻塞；
     *   仅在 quit_pending!=0 分支将 +0x7008d8 (bl 0x6f997c) 内存 COW 改写为 movs r5,#1; b #0x700906，
     *   磁盘 /usr/lib/libObj.so 零写入且正常运行时零影响。
     */
    static const uint8_t sig_orig[8] = { 0x23u, 0x79u, 0xb3u, 0xb1u, 0xf9u, 0xf7u, 0x50u, 0xf8u };
    static const uint8_t sig_pat[8]  = { 0x23u, 0x79u, 0xb3u, 0xb1u, 0x01u, 0x25u, 0x14u, 0xe0u };
    const uint8_t *cur = (const uint8_t *)(g4base + 0x007008d4u);
    if (memcmp(cur, sig_pat, 8u) == 0) {
        logf_("RAMLIVE_HANDOFF [3/5]: libObj:vdf_exit_gate (+0x7008d8) 幂等命中已补丁");
        return 0;
    }
    if (memcmp(cur, sig_orig, 8u) != 0) {
        logf_("RAMLIVE_HANDOFF [3/5] WARN: libObj:vdf_exit_gate (+0x7008d4) 8B 前言不匹配，跳过");
        return -1;
    }
    uintptr_t patch_va = g4base + 0x007008d8u;
    uintptr_t page = patch_va & ~(uintptr_t)0xfffu;
    if (mprotect((void *)page, 4096u, PROT_READ | PROT_WRITE | PROT_EXEC) != 0) {
        logf_("RAMLIVE_HANDOFF [3/5] WARN: vdf_exit_gate mprotect(RWX) 失败 errno=%d", errno);
        return -2;
    }
    uint8_t *dst = (uint8_t *)patch_va;
    dst[0] = 0x01u; dst[1] = 0x25u; dst[2] = 0x14u; dst[3] = 0xe0u;
    __builtin___clear_cache((char *)dst, (char *)(dst + 4));
    (void)mprotect((void *)page, 4096u, PROT_READ | PROT_EXEC);
    int ok = (memcmp(cur, sig_pat, 8u) == 0);
    logf_("RAMLIVE_HANDOFF [3/5]: libObj:vdf_exit_gate COW 补丁 @0x%lx (01 25 14 e0) ok=%d (磁盘零修改)",
          (unsigned long)patch_va, ok);
    return ok ? 0 : -3;
}

/*
 * 判据（这段代码证明什么）：
 *   经 libObj.so (+0xabfda0/+0xaad694/+0xb74078) 与 appFw.so (+0x02b5e9c8) 双边反汇编实证：
 *   四代 CAMUSER_CAMLIRO_RCV_THREAD 存活时独占阻塞在 osal_rcv_msg_tmo(0x00020002, &msg, -1)
 *   并劫持 0x4049 等协处理器回包，导致五代 q=0 序列线程永久挂起。
 *   在五代启动前按原厂退出路径仅投递 1 次 8B 哨兵 {ff,00,ff,ff,0,0,0,0} 至 libObj+0xb74078，
 *   可优雅退役该接收线程并完整归还 0x00020002 队列给五代。
 */
static int ramlive_retire_g4_camliro_20002(void)
{
    uintptr_t g4base = g_libobj_base_real;
    if (!g4base) return -3;
    static const uint8_t exp_snd[8] = { 0x2du, 0xe9u, 0xf0u, 0x41u, 0x88u, 0xb0u, 0x02u, 0xafu };
    static const uint8_t exp_rcv[8] = { 0x2du, 0xe9u, 0xf0u, 0x41u, 0x88u, 0xb0u, 0x05u, 0x46u };
    const uintptr_t snd_va = g4base + 0x00b74078u;
    const uintptr_t rcv_va = g4base + 0x00abfda0u;
    if (memcmp((const void *)snd_va, exp_snd, 8u) != 0 ||
        memcmp((const void *)rcv_va, exp_rcv, 8u) != 0) {
        logf_("RL_CAMLIRO_RETIRE: WARN 8B 前言不匹配 (snd=+0xb74078 rcv=+0xabfda0)，跳过");
        return -1;
    }
    int before = real_count_threads_with_prefix("CAMUSER_CAMLIRO");
    if (before < 1) {
        logf_("RL_CAMLIRO_RETIRE: CAMUSER_CAMLIRO 线程数为 %d，无需投递哨兵", before);
        return 0;
    }
    static const uint8_t sentinel8[8] = { 0xffu, 0x00u, 0xffu, 0xffu, 0x00u, 0x00u, 0x00u, 0x00u };
    typedef int (*g4_camliro_snd_fn_t)(uint32_t qid, uint32_t sender, const void *buf, uint32_t len);
    uint64_t t0 = g5_msec_now();
    int rc = ((g4_camliro_snd_fn_t)(snd_va | 1u))(0x00020002u, 0u, sentinel8, 8u);
    int after = before;
    for (int i = 0; i < 15; i++) {
        usleep(20000);
        after = real_count_threads_with_prefix("CAMUSER_CAMLIRO");
        if (after >= 0 && after < before) break;
    }
    uint64_t dt = g5_msec_now() - t0;
    logf_("RL_CAMLIRO_RETIRE: CAMUSER_CAMLIRO %d->%d rc=%d elapsed=%llu ms (0x00020002 %s)",
          before, after, rc, (unsigned long long)dt,
          (after >= 0 && after < before) ? "freed" : "unchanged");
    return (after >= 0 && after < before) ? 0 : -2;
}

static void ramlive_g4_handoff(void)
{
    if (g_g4_handoff_done) return;
    g_g4_handoff_done = 1;
    uintptr_t g4base = g_libobj_base_real;
    if (!g4base) {
        logf_("RAMLIVE_HANDOFF: 跳过（libObj 基址未初始化）");
        return;
    }
    logf_("RAMLIVE_HANDOFF: 按 libIMDB 原厂逆序安全停靠存活态 Gen4 (libObj=%p)...", (void *)g4base);

    /* [1/5] 先停四代输入源（infra_tp_sus + 退役四代输入线程 + libmpr 免疫 + callback 隔离桩） */
    g_real_handoff_stage = "rl_1_input_retire";
    {
        void *pG4Tp = g4_resolve_libobj_singleton(g4base, "_ZN7InfraTp11GetInstanceEv", 0x014924f8u, 0x014924b0u, G4_LIBOBJ_PTP_OFF);
        if ((uintptr_t)pG4Tp > 0x10000u) {
            g_g4_tp_saved_sus  = *(const volatile uint8_t  *)((uintptr_t)pG4Tp + 0x20u);
            g_g4_tp_saved_dir0 = *(const volatile uint8_t  *)((uintptr_t)pG4Tp + 0x30u);
            g_g4_tp_saved_dir1 = *(const volatile uint8_t  *)((uintptr_t)pG4Tp + 0x31u);
            g_g4_tp_saved_sw   = *(const volatile uint8_t  *)((uintptr_t)pG4Tp + 0x32u);
            g_g4_tp_saved_raw  = *(const volatile uint8_t  *)((uintptr_t)pG4Tp + 0x35u);
            g_g4_tp_saved_s0   = *(const volatile uint32_t *)((uintptr_t)pG4Tp + 0x38u);
            g_g4_tp_saved_s1   = *(const volatile uint32_t *)((uintptr_t)pG4Tp + 0x3cu);
            g_g4_tp_saved_s2   = *(const volatile uint32_t *)((uintptr_t)pG4Tp + 0x40u);
            g_g4_tp_saved_mode = *(const volatile uint32_t *)((uintptr_t)pG4Tp + 0x44u);
            g_g4_tp_saved_valid = 1;
            logf_("RAMLIVE_HANDOFF [1/5]: 采集 pInfraTp=%p sus=%u dir=(%u,%u) mode=%u",
                  pG4Tp, (unsigned)g_g4_tp_saved_sus, (unsigned)g_g4_tp_saved_dir0,
                  (unsigned)g_g4_tp_saved_dir1, g_g4_tp_saved_mode);
        }
        static const uint8_t exp_tp_sus[8] = { 0xb0u, 0xb5u, 0x84u, 0xb0u, 0x04u, 0xafu, 0x05u, 0x46u };
        uintptr_t tp_va = g4base + 0x008b9e54u;
        if (memcmp((const void *)tp_va, exp_tp_sus, 8u) == 0) {
            uint64_t t0 = g5_msec_now();
            int rc = ((int (*)(uint32_t))(tp_va | 1u))(0u);
            logf_("RAMLIVE_HANDOFF [1/5]: libObj:infra_tp_sus(0) rc=%d elapsed=%llu ms",
                  rc, (unsigned long long)(g5_msec_now() - t0));
        }
        g4_retire_duplicate_input_threads(g4base);
        patch_libmpr_crash_guard();
        install_g4_key_intercept(g4base);
        hook_got_slot(g4base, g4_resolve_libobj_got_pthread(g4base), (void *)hook_pthread_create_tracker, "libObj.so GOT[pthread_create]");
    }

    /* [2/5] 先封口四代 Appframework 绘制与 GRM 更新入口防止竞态触发内核 BUG()，再挂起 UXEngine */
    ramlive_r33_mute_g4_appfw_draw(g4base);
    g_real_handoff_stage = "rl_2_uxengine_sus";
    {
        static const uint8_t exp_ux_sus[8] = { 0x80u, 0xb5u, 0x00u, 0xafu, 0xe3u, 0xf6u, 0x02u, 0xe0u };
        uintptr_t ux_va = g4base + 0x006272b2u;
        if (memcmp((const void *)ux_va, exp_ux_sus, 8u) == 0) {
            ramlive_watch_ctx_t w;
            pthread_t wth = (pthread_t)0;
            uint64_t t0 = g5_msec_now();
            logf_("RAMLIVE_HANDOFF [2/5]: 准备调用 libObj:uxengine_sus(0x6272b3)...");
            ramlive_start_watch(&w, "uxengine_sus", &wth);
            ((void (*)(void))(ux_va | 1u))();
            ramlive_stop_watch(&w, wth);
            logf_("RAMLIVE_HANDOFF [2/5]: libObj:uxengine_sus(0x6272b3) OK elapsed=%llu ms",
                  (unsigned long long)(g5_msec_now() - t0));
        } else {
            logf_("RAMLIVE_HANDOFF [2/5] WARN: libObj:uxengine_sus (+0x6272b2) 前言不匹配，跳过");
        }
    }

    /* [3/5] 先放行 grm_dn_vdf_if 退出门禁 (0x7008d8 4B COW)，再在 RM 存活下调用 libObj:grm_term(0x6f923d) */
    g_real_handoff_stage = "rl_3_grm_term";
    (void)ramlive_patch_vdf_exit_gate(g4base);
    {
        static const uint8_t exp_grm_term[8] = { 0x80u, 0xb5u, 0x06u, 0x21u, 0x00u, 0xafu, 0x02u, 0x20u };
        uintptr_t grm_va = g4base + 0x006f923cu;
        if (memcmp((const void *)grm_va, exp_grm_term, 8u) == 0) {
            ramlive_watch_ctx_t w;
            pthread_t wth = (pthread_t)0;
            uint64_t t0 = g5_msec_now();
            logf_("RAMLIVE_HANDOFF [3/5]: 准备在 RM 存活下调用 libObj:grm_term(0x6f923d)...");
            ramlive_start_watch(&w, "grm_term", &wth);
            int grm_rc = ((int (*)(void))(grm_va | 1u))();
            ramlive_stop_watch(&w, wth);
            logf_("RAMLIVE_HANDOFF [3/5]: libObj:grm_term(0x6f923d) rc=%d elapsed=%llu ms",
                  grm_rc, (unsigned long long)(g5_msec_now() - t0));
        } else {
            logf_("RAMLIVE_HANDOFF [3/5] WARN: libObj:grm_term (+0x6f923c) 前言不匹配，跳过");
        }
        ramlive_r33_mute_g4_grm_vdf(g4base);
    }

    /* [4/5] GRM 退出后再停靠 RM 并释放 /dev/dmpgles2 (libObj:rm_exit 0x774111) */
    g_real_handoff_stage = "rl_4_rm_exit";
    pthread_mutex_lock(&g_g4_rm_mtx);
    g_g4_rm_allow_exit = 1;
    pthread_cond_broadcast(&g_g4_rm_cv);
    pthread_mutex_unlock(&g_g4_rm_mtx);
    usleep(20000);
    {
        static const uint8_t exp_rm_exit[8] = { 0x80u, 0xb5u, 0x00u, 0xafu, 0x01u, 0xf0u, 0xe4u, 0xfbu };
        uintptr_t rm_va = g4base + 0x00774110u;
        if (memcmp((const void *)rm_va, exp_rm_exit, 8u) == 0) {
            ramlive_watch_ctx_t w;
            pthread_t wth = (pthread_t)0;
            uint64_t t0 = g5_msec_now();
            logf_("RAMLIVE_HANDOFF [4/5]: 准备调用 libObj:rm_exit(0x774111)...");
            ramlive_start_watch(&w, "rm_exit", &wth);
            int rm_rc = ((int (*)(void))(rm_va | 1u))();
            ramlive_stop_watch(&w, wth);
            logf_("RAMLIVE_HANDOFF [4/5]: libObj:rm_exit(0x774111) rc=%d elapsed=%llu ms",
                  rm_rc, (unsigned long long)(g5_msec_now() - t0));
        } else {
            logf_("RAMLIVE_HANDOFF [4/5] WARN: libObj:rm_exit (+0x774110) 前言不匹配，跳过");
        }
        ramlive_r24f_mute_g4_rm(g4base);
        ramlive_h17_mute_g4_str_callbacks(g4base);
    }

    /* [4.5/5] 释放四代残留于 grm_ma 的 5 块独占区、2 槽 0x000002d1 句柄及 ObjRemote(0x01690472/0x016a) */
    g_real_handoff_stage = "rl_4b_dmm_release";
    ramlive_release_g4_dmm_pools();
    ramlive_release_g4_direct_dmm_units();
    {
        ramlive_watch_ctx_t w; pthread_t wth = (pthread_t)0;
        ramlive_start_watch(&w, "objremote_rel", &wth);
        rl_r73_release_g4_objremote(g4base);
        ramlive_stop_watch(&w, wth);
        rl_r73_release_g4_upm_pwr(g4base);
        rl_r77_handoff_quiesce_g4_upm(g4base);
    }

    /* [5/5] 对齐 SD 卡多路径软链并完成交接 */
    (void)mkdir("/mnt", 0777);
    (void)symlink("/mnt/sd", "/mnt/sdcard");
    (void)mkdir("/media", 0777);
    (void)symlink("/mnt/sd", "/media/sdcard");
    g_real_handoff_stage = "g4_released";
    logf_("RAMLIVE_HANDOFF [5/5]: 存活态四代逆序交接全部完成，准备启动五代输入与 UI");
}

#endif /* ZVE10_RAMLIVE */
#endif /* ASTRA_RAMLIVE_HANDOFF_H */
