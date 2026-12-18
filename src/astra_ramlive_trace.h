#ifndef ASTRA_RAMLIVE_TRACE_H
#define ASTRA_RAMLIVE_TRACE_H

/*
 * astra_ramlive_trace.h —— ZV-E10 纯内存态第 7 轮五代主线程 GOT 观测钩子（<= 300 行）
 *
 * 判据（这段代码证明什么）：
 *   1. 仅在 ZVE10_RAMLIVE 编译，零改动 appFwBoot_usb_safe.so；记录主线程 SYS_gettid，
 *      挂接已核实的 10 处 GOT（libappFwBoot_g5 7 步 + libOb5 osal_snd_sync_msg/direct/rcv_msg_tmo）；
 *   2. 辅助线程零日志零 fsync 直接透传；主线程跳过高频时钟查询 qid=0x00910042 第 3 次后的日志，
 *      同时无锁记录 g_rl_inflight 在途状态并由 +2s 心跳转储，2 秒内锁定阻塞 qid 与 libOb5 偏移。
 */
#ifdef ZVE10_RAMLIVE

typedef uintptr_t (*rl_fn4_t)(uintptr_t, uintptr_t, uintptr_t, uintptr_t);

typedef struct {
    volatile uint32_t active, seq, op, qid, w0, w1, off;
    volatile int32_t  tmo;
    volatile uint64_t t0_ms;
} rl_osal_inflight_t;

static volatile long      g_astra_tid    = 0;
static uintptr_t          g_rl_g5_base   = 0;
static uintptr_t          g_rl_ob5_base  = 0;
static volatile uint32_t  g_rl_trace_unhooked = 0;
static volatile uint32_t  g_rl_main_step = 0, g_rl_osal_seq = 0;
static volatile uint32_t  g_rl_cnt_smsg  = 0, g_rl_cnt_sdir = 0, g_rl_cnt_rcv = 0, g_rl_cnt_clk = 0;
static rl_osal_inflight_t g_rl_inflight  = {0};
static volatile uint32_t  g_rl_last_op   = 0, g_rl_last_seq = 0, g_rl_last_qid = 0, g_rl_last_off = 0, g_rl_last_rc = 0;
static rl_fn4_t           g_rl_orig_step[7] = {0};
static rl_fn4_t           g_rl_orig_osal[3] = {0}; /* 0=snd_sync_msg, 1=snd_sync_direct, 2=rcv_msg_tmo */

static inline int rl_ptr_ok(uintptr_t p)  { return (p >= 0x10000u && p < 0xc0000000u && (p & 3u) == 0u); }
static inline int rl_cstr_ok(uintptr_t p) { return (p >= 0x10000u && p < 0xc0000000u); }

#include "astra_ramlive_wait.h"

static unsigned long rl_ob5_off(uintptr_t lr)
{
    uintptr_t p = lr & ~(uintptr_t)1u;
    if (g_rl_ob5_base && p >= g_rl_ob5_base && p < g_rl_ob5_base + 0x500000u)
        return (unsigned long)(p - g_rl_ob5_base);
    return (unsigned long)lr;
}

static inline int rl_is_main_tracing(void)
{
    long mt = __atomic_load_n(&g_astra_tid, __ATOMIC_ACQUIRE);
    if (!mt || __atomic_load_n(&g_real_drawfb_done_cnt, __ATOMIC_RELAXED) >= 3u) return 0;
    return ((long)syscall(SYS_gettid) == mt);
}

static const char *rl_op_name(uint32_t op)
{
    static const char *const k[] = { "none", "snd_sync_msg", "snd_sync_dir", "rcv_msg_tmo" };
    return (op <= 3u) ? k[op] : "none";
}

static void rl_inflight_enter(uint32_t op, uint32_t seq, uint32_t qid,
                              uint32_t w0, uint32_t w1, int32_t tmo, uint32_t off)
{
    g_rl_inflight.seq = seq; g_rl_inflight.op = op;   g_rl_inflight.qid = qid;
    g_rl_inflight.w0  = w0;  g_rl_inflight.w1 = w1;   g_rl_inflight.tmo = tmo;
    g_rl_inflight.off = off; g_rl_inflight.t0_ms = g5_msec_now();
    __atomic_store_n(&g_rl_inflight.active, 1u, __ATOMIC_RELEASE);
}

static void rl_inflight_leave(uint32_t op, uint32_t seq, uint32_t qid, uint32_t off, uint32_t rc)
{
    g_rl_last_op = op; g_rl_last_seq = seq; g_rl_last_qid = qid; g_rl_last_off = off; g_rl_last_rc = rc;
    __atomic_store_n(&g_rl_inflight.active, 0u, __ATOMIC_RELEASE);
}

static uintptr_t rl_wrap_step(uint32_t idx, const char *name, int a_is_str,
                              uintptr_t a, uintptr_t b, uintptr_t c, uintptr_t d)
{
    rl_fn4_t fn = g_rl_orig_step[idx - 1u];
    if (!rl_is_main_tracing()) return fn ? fn(a, b, c, d) : 0;
    __atomic_store_n(&g_rl_main_step, idx, __ATOMIC_RELEASE);
    uint64_t t0 = g5_msec_now();
    if (a_is_str) {
        logf_("RL_MAIN %u/7: -> %s(\"%s\") ktid=%ld", idx, name,
              rl_cstr_ok(a) ? (const char *)a : "NULL", (long)g_astra_tid);
    } else {
        logf_("RL_MAIN %u/7: -> %s(a=0x%lx b=0x%lx) ktid=%ld", idx, name,
              (unsigned long)a, (unsigned long)b, (long)g_astra_tid);
    }
    uintptr_t r = fn ? fn(a, b, c, d) : 0;
    __atomic_store_n(&g_rl_main_step, 10u + idx, __ATOMIC_RELEASE);
    logf_("RL_MAIN %u/7: <- %s ret=0x%lx elapsed=%llums", idx, name,
          (unsigned long)r, (unsigned long long)(g5_msec_now() - t0));
    return r;
}

static uintptr_t rl_wrap_s1(uintptr_t a, uintptr_t b, uintptr_t c, uintptr_t d) { return rl_wrap_step(1u, "uxengine_init2", 0, a, b, c, d); }
static uintptr_t rl_wrap_s2(uintptr_t a, uintptr_t b, uintptr_t c, uintptr_t d) { return rl_wrap_step(2u, "initializeArena", 0, a, b, c, d); }
static uintptr_t rl_wrap_s3(uintptr_t a, uintptr_t b, uintptr_t c, uintptr_t d) { return rl_wrap_step(3u, "sys_setCurrentDirectory", 1, a, b, c, d); }
static uintptr_t rl_wrap_s4(uintptr_t a, uintptr_t b, uintptr_t c, uintptr_t d) { return rl_wrap_step(4u, "getAreaCheckExtensionManager", 0, a, b, c, d); }
static uintptr_t rl_wrap_s5(uintptr_t a, uintptr_t b, uintptr_t c, uintptr_t d) { return rl_wrap_step(5u, "GraphicsEngine::sys_getInstance", 0, a, b, c, d); }
static uintptr_t rl_wrap_s6(uintptr_t a, uintptr_t b, uintptr_t c, uintptr_t d) { return rl_wrap_step(6u, "ResourceManager::setDatabase", 1, a, b, c, d); }
static uintptr_t rl_wrap_s7(uintptr_t a, uintptr_t b, uintptr_t c, uintptr_t d) { return rl_wrap_step(7u, "sys_setFontNameWithNamespace", 0, a, b, c, d); }

static uintptr_t rl_trace_sync_common(uint32_t op, rl_fn4_t fn, uintptr_t lr,
                                      uintptr_t a, uintptr_t b, uintptr_t c, uintptr_t d)
{
    uint32_t seq = __sync_add_and_fetch(&g_rl_osal_seq, 1u);
    if (op == 1u) __sync_add_and_fetch(&g_rl_cnt_smsg, 1u);
    else          __sync_add_and_fetch(&g_rl_cnt_sdir, 1u);

    uint32_t w0 = 0, w1 = 0, w2 = 0, w3 = 0;
    if (rl_ptr_ok(b)) {
        const uint32_t *w = (const uint32_t *)b;
        w0 = w[0]; w1 = w[1]; w2 = w[2]; w3 = w[3];
    }
    unsigned long off = rl_ob5_off(lr);
    uint64_t t0 = g5_msec_now();
    rl_inflight_enter(op, seq, (uint32_t)a, w0, w1, 0, (uint32_t)off);

    int log_it = (seq <= 60u);
    if (op == 2u && a == 0x00910042u) {
        log_it = (__sync_add_and_fetch(&g_rl_cnt_clk, 1u) <= 2u);
    } else if (op == 1u && a == 0x014c0424u && (w0 & 0xffffu) >= 9u && seq > 16u) {
        log_it = 0; /* 抑制高频 ma_malloc(9)/ma_free(10) 逐行 fsync，保留 findbyname(7)/findbyphys(8) 可见 */
    }
    if (log_it) {
        logf_("RL_OSAL #%u -> ob5:osal_%s(qid=0x%08lx msg=0x%lx) off=0x%06lx w=[%08x %08x %08x %08x]",
              seq, rl_op_name(op), (unsigned long)a, (unsigned long)b, off, w0, w1, w2, w3);
    }
    uintptr_t r = fn ? fn(a, b, c, d) : 0;
    rl_inflight_leave(op, seq, (uint32_t)a, (uint32_t)off, (uint32_t)r);
    if (log_it) {
        logf_("RL_OSAL #%u <- ob5:osal_%s ret=0x%lx elapsed=%llums",
              seq, rl_op_name(op), (unsigned long)r, (unsigned long long)(g5_msec_now() - t0));
    }
    return r;
}

static uintptr_t rl_trace_snd_sync_msg(uintptr_t a, uintptr_t b, uintptr_t c, uintptr_t d)
{
    uintptr_t lr = (uintptr_t)__builtin_return_address(0);
    if (!rl_is_main_tracing()) return g_rl_orig_osal[0] ? g_rl_orig_osal[0](a, b, c, d) : 0;
    return rl_trace_sync_common(1u, g_rl_orig_osal[0], lr, a, b, c, d);
}

static uintptr_t rl_trace_snd_sync_dir(uintptr_t a, uintptr_t b, uintptr_t c, uintptr_t d)
{
    uintptr_t lr = (uintptr_t)__builtin_return_address(0);
    if (!rl_is_main_tracing()) return g_rl_orig_osal[1] ? g_rl_orig_osal[1](a, b, c, d) : 0;
    return rl_trace_sync_common(2u, g_rl_orig_osal[1], lr, a, b, c, d);
}

static uintptr_t rl_trace_rcv_msg_tmo(uintptr_t a, uintptr_t b, uintptr_t c, uintptr_t d)
{
    uintptr_t lr = (uintptr_t)__builtin_return_address(0);
    if (!rl_is_main_tracing()) return g_rl_orig_osal[2] ? g_rl_orig_osal[2](a, b, c, d) : 0;
    uint32_t seq = __sync_add_and_fetch(&g_rl_osal_seq, 1u);
    __sync_add_and_fetch(&g_rl_cnt_rcv, 1u);
    unsigned long off = rl_ob5_off(lr);
    int32_t tmo = (int32_t)c;
    uint64_t t0 = g5_msec_now();
    rl_inflight_enter(3u, seq, (uint32_t)a, 0u, 0u, tmo, (uint32_t)off);

    int log_it = (seq <= 120u);
    if (log_it) {
        logf_("RL_OSAL #%u -> ob5:osal_rcv_msg_tmo(qid=0x%08lx out=0x%lx tmo=%d) off=0x%06lx",
              seq, (unsigned long)a, (unsigned long)b, (int)tmo, off);
    }
    uintptr_t r = g_rl_orig_osal[2] ? g_rl_orig_osal[2](a, b, c, d) : 0;
    rl_inflight_leave(3u, seq, (uint32_t)a, (uint32_t)off, (uint32_t)r);
    if (log_it) {
        uintptr_t mp = (r == 0 && rl_ptr_ok(b)) ? *(const uintptr_t *)b : 0u;
        uint32_t w0 = rl_ptr_ok(mp) ? ((const uint32_t *)mp)[0] : 0u;
        logf_("RL_OSAL #%u <- ob5:osal_rcv_msg_tmo ret=0x%lx msg=0x%lx w0=0x%08x elapsed=%llums",
              seq, (unsigned long)r, (unsigned long)mp, w0, (unsigned long long)(g5_msec_now() - t0));
    }
    return r;
}

static void ramlive_install_main_tracer(void *hBootG5, void *hOb5, void *pMain)
{
    static const struct { uintptr_t off; const char *sym; rl_fn4_t wrap; const char *lbl; int from_boot; } g5_tbl[7] = {
        { 0x00009a8cu, "uxengine_init2",                                                rl_wrap_s1, "rl_g5 GOT[uxengine_init2]", 0 },
        { 0x00009a94u, "_Z15initializeArenav",                                          rl_wrap_s2, "rl_g5 GOT[initializeArena]", 1 },
        { 0x00009a70u, "_ZN2ux4core6Kernel23sys_setCurrentDirectoryEPKc",               rl_wrap_s3, "rl_g5 GOT[setCurrentDirectory]", 0 },
        { 0x00009aa4u, "_ZN2ux6gfxeng14GraphicsEngine28getAreaCheckExtensionManagerFU", rl_wrap_s4, "rl_g5 GOT[getAreaCheckMgr]", 0 },
        { 0x00009a54u, "_ZN2ux6gfxeng14GraphicsEngine15sys_getInstanceFU",              rl_wrap_s5, "rl_g5 GOT[GraphicsEngine::sys_getInstance]", 0 },
        { 0x00009a98u, "_ZN2ux6resmgr15ResourceManager11setDatabaseEPLB",               rl_wrap_s6, "rl_g5 GOT[setDatabase]", 0 },
        { 0x00009a48u, "_ZN2ux6resmgr15ResourceManager28sys_setFontNameWithNamespaceFS",rl_wrap_s7, "rl_g5 GOT[setFont]", 0 },
    };
    static const struct { uintptr_t off; const char *sym; rl_fn4_t wrap; const char *lbl; } ob5_tbl[3] = {
        { 0x00355978u, "osal_snd_sync_msg",    rl_trace_snd_sync_msg, "rl_ob5 GOT[osal_snd_sync_msg]" },
        { 0x00354f14u, "osal_snd_sync_direct", rl_trace_snd_sync_dir, "rl_ob5 GOT[osal_snd_sync_direct]" },
        { 0x00355198u, "osal_rcv_msg_tmo",     rl_trace_rcv_msg_tmo,  "rl_ob5 GOT[osal_rcv_msg_tmo]" },
    };

    int cnt = 0;
    uintptr_t g5base = 0, ob5base = 0;
    Dl_info info = {0};
    if (pMain && dladdr(pMain, &info) && info.dli_fbase) {
        g5base = (uintptr_t)info.dli_fbase;
        g_rl_g5_base = g5base;
        for (unsigned i = 0; i < 7u; i++) {
            void *h = g5_tbl[i].from_boot ? (hBootG5 ? hBootG5 : RTLD_DEFAULT) : (hOb5 ? hOb5 : RTLD_DEFAULT);
            g_rl_orig_step[i] = (rl_fn4_t)dlsym(h, g5_tbl[i].sym);
            if (g_rl_orig_step[i]) {
                hook_got_slot(g5base, g5_tbl[i].off, (void *)g5_tbl[i].wrap, g5_tbl[i].lbl);
                cnt++;
            } else {
                logf_("RAMLIVE_TRACE_WARN: 缺失符号 %s", g5_tbl[i].sym);
            }
        }
    }
    memset(&info, 0, sizeof(info));
    if (g_pGetWS && dladdr((void *)g_pGetWS, &info) && info.dli_fbase) ob5base = (uintptr_t)info.dli_fbase;
    else ob5base = get_module_base_maps("libOb5.so");
    if (ob5base) {
        g_rl_ob5_base = ob5base;
        for (unsigned i = 0; i < 3u; i++) {
            g_rl_orig_osal[i] = (rl_fn4_t)dlsym(RTLD_DEFAULT, ob5_tbl[i].sym);
            if (g_rl_orig_osal[i]) {
                hook_got_slot(ob5base, ob5_tbl[i].off, (void *)ob5_tbl[i].wrap, ob5_tbl[i].lbl);
                cnt++;
            } else {
                logf_("RAMLIVE_TRACE_WARN: 缺失符号 %s", ob5_tbl[i].sym);
            }
        }
    }
    logf_("RAMLIVE_TRACE_INIT: installed=%d/10 g5base=0x%lx ob5base=0x%lx ktid=%ld",
          cnt, (unsigned long)g5base, (unsigned long)ob5base, (long)g_astra_tid);
    ramlive_install_future_wait_guard();
}

static void ramlive_dump_trace_snap(unsigned elapsed_s)
{
    long mt = __atomic_load_n(&g_astra_tid, __ATOMIC_ACQUIRE);
    char wchan[64] = "unknown";
    if (mt > 0) {
        char wp[64];
        snprintf(wp, sizeof(wp), "/proc/self/task/%ld/wchan", mt);
        int fd = open(wp, O_RDONLY);
        if (fd >= 0) {
            ssize_t n = read(fd, wchan, sizeof(wchan) - 1u);
            close(fd);
            if (n > 0) {
                wchan[n] = '\0';
                while (n > 0 && (wchan[n - 1] == '\n' || wchan[n - 1] == '\r')) wchan[--n] = '\0';
            }
        }
    }
    uint32_t act = __atomic_load_n(&g_rl_inflight.active, __ATOMIC_ACQUIRE);
    uint64_t age = act ? (g5_msec_now() - g_rl_inflight.t0_ms) : 0ULL;
    logf_("RL_TRACE_SNAP [+%us]: ktid=%ld wchan=%s step=%u cnt(smsg=%u sdir=%u rcv=%u clk=%u) "
          "inflight(act=%u op=%s seq=%u qid=0x%08x off=0x%06x w0=0x%08x w1=0x%08x tmo=%d age=%llums) "
          "last(op=%s seq=%u qid=0x%08x off=0x%06x rc=0x%x)",
          elapsed_s, mt, wchan, (unsigned)__atomic_load_n(&g_rl_main_step, __ATOMIC_ACQUIRE),
          (unsigned)g_rl_cnt_smsg, (unsigned)g_rl_cnt_sdir, (unsigned)g_rl_cnt_rcv, (unsigned)g_rl_cnt_clk,
          (unsigned)act, rl_op_name(g_rl_inflight.op), (unsigned)g_rl_inflight.seq,
          (unsigned)g_rl_inflight.qid, (unsigned)g_rl_inflight.off,
          (unsigned)g_rl_inflight.w0, (unsigned)g_rl_inflight.w1, (int)g_rl_inflight.tmo,
          (unsigned long long)age,
          rl_op_name(g_rl_last_op), (unsigned)g_rl_last_seq,
          (unsigned)g_rl_last_qid, (unsigned)g_rl_last_off, (unsigned)g_rl_last_rc);
}

static inline void rl_trace_try_unhook_post_boot(uint32_t done_cnt)
{
    if (done_cnt < 4u || __atomic_exchange_n(&g_rl_trace_unhooked, 1u, __ATOMIC_ACQ_REL) != 0u) return;
    static const uintptr_t g5_offs[7] = { 0x00009a8cu, 0x00009a94u, 0x00009a70u, 0x00009aa4u, 0x00009a54u, 0x00009a98u, 0x00009a48u };
    static const uintptr_t ob5_offs[3] = { 0x00355978u, 0x00354f14u, 0x00355198u };
    int rest = 0;
    if (g_rl_g5_base) {
        for (unsigned i = 0; i < 7u; ++i) {
            if (g_rl_orig_step[i]) { hook_got_slot(g_rl_g5_base, g5_offs[i], (void *)g_rl_orig_step[i], "unhook_g5_step"); ++rest; }
        }
    }
    if (g_rl_ob5_base) {
        for (unsigned i = 0; i < 3u; ++i) {
            if (g_rl_orig_osal[i]) { hook_got_slot(g_rl_ob5_base, ob5_offs[i], (void *)g_rl_orig_osal[i], "unhook_ob5_osal"); ++rest; }
        }
    }
    logf_("RL_R69_TRACE_SELF_UNHOOK: restored=%d/10 (steady-state zero IPC overhead)", rest);
}

#endif /* ZVE10_RAMLIVE */
#endif /* ASTRA_RAMLIVE_TRACE_H */
