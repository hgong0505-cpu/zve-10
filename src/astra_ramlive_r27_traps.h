/*
 * @file astra_ramlive_r27_traps.h
 * @brief R27 诊断捕获桩：监控 SIGTERM/SIGHUP/SIGQUIT 与四/五代 exit/kill/raise/abort/PowerOff 出口
 *
 * 判据（这段代码证明什么）：
 *   在 Stage 3 前置停靠与 Gen5 主循环窗口拦截非段错误终止路径并同步 fsync，
 *   一旦发生无 SIGSEGV 的静默退出或关机调用，可立即落盘锁定调用源模块与偏移。
 */
#ifndef ASTRA_RAMLIVE_R27_TRAPS_H
#define ASTRA_RAMLIVE_R27_TRAPS_H

#ifdef ZVE10_RAMLIVE

static void rl_r27_log_caller_sync(const char *tag, long a0, long a1, void *ret_addr)
{
    Dl_info dli = {0};
    dladdr(ret_addr, &dli);
    uintptr_t off = (dli.dli_fbase && (uintptr_t)ret_addr >= (uintptr_t)dli.dli_fbase)
        ? ((uintptr_t)ret_addr - (uintptr_t)dli.dli_fbase) : (uintptr_t)ret_addr;
    logf_("%s: a0=%ld(0x%lx) a1=%ld caller=%p (%s+0x%lx)", tag, a0, (unsigned long)a0, a1,
          ret_addr, dli.dli_fname ? dli.dli_fname : "?", (unsigned long)off);
    if (g_logfd >= 0) (void)fsync(g_logfd);
}

static void rl_r27_trap_exit(int code) { rl_r27_log_caller_sync("RL_TRAP_EXIT", code, 0, __builtin_return_address(0)); exit(code); }
static int  rl_r27_trap_kill(pid_t pid, int sig) { rl_r27_log_caller_sync("RL_TRAP_KILL", (long)pid, (long)sig, __builtin_return_address(0)); return kill(pid, sig); }
static int  rl_r27_trap_raise(int sig) { rl_r27_log_caller_sync("RL_TRAP_RAISE", (long)sig, 0, __builtin_return_address(0)); return (sig == SIGABRT) ? 0 : raise(sig); }
static void rl_r27_trap_abort(void) { rl_r27_log_caller_sync("RL_TRAP_ABORT", 0, 0, __builtin_return_address(0)); }
static void rl_r27_trap_guard_abort(void *g) { rl_r27_log_caller_sync("RL_TRAP_GUARD_ABORT", (long)(uintptr_t)g, 0, __builtin_return_address(0)); }

typedef int (*rl_r27_pwroff4_fn_t)(uintptr_t);
typedef int (*rl_r27_pwroff5_fn_t)(const void *);
static rl_r27_pwroff4_fn_t g_rl_r27_orig_pwroff4 = NULL;
static rl_r27_pwroff5_fn_t g_rl_r27_orig_pwroff5 = NULL;

static int rl_r27_trap_pwroff4(uintptr_t a0) { rl_r27_log_caller_sync("RL_TRAP_G4_POWEROFF", (long)a0, 0, __builtin_return_address(0)); return g_rl_r27_orig_pwroff4 ? g_rl_r27_orig_pwroff4(a0) : 0; }
static int rl_r27_trap_pwroff5(const void *p) { rl_r27_log_caller_sync("RL_TRAP_G5_POWEROFF", (long)(uintptr_t)p, 0, __builtin_return_address(0)); return g_rl_r27_orig_pwroff5 ? g_rl_r27_orig_pwroff5(p) : 0; }

static void rl_r27_term_sig(int sig, siginfo_t *si, void *uc)
{
    (void)uc;
    char msg[96];
    int n = snprintf(msg, sizeof(msg), "RL_TERM_SIG: sig=%d pid=%ld tid=%ld\n",
                     sig, si ? (long)si->si_pid : -1L, (long)syscall(SYS_gettid));
    if (g_logfd >= 0 && n > 0) { (void)write(g_logfd, msg, (size_t)n); (void)fsync(g_logfd); }
    _exit(128 + sig);
}

typedef struct { uintptr_t off; void *fn; const char *lbl; } rl_r27_slot_t;
static inline void rl_r27_hook_list(uintptr_t base, const rl_r27_slot_t *t, size_t n)
{
    for (size_t i = 0u; i < n; i++) hook_got_slot(base, t[i].off, t[i].fn, t[i].lbl);
}

static inline void rl_r27_install_early_traps(uintptr_t libobj_base)
{
    static const int sigs[4] = { SIGTERM, SIGHUP, SIGQUIT, SIGXCPU };
    struct sigaction sa;
    memset(&sa, 0, sizeof(sa));
    sa.sa_sigaction = rl_r27_term_sig;
    sigemptyset(&sa.sa_mask);
    sa.sa_flags = SA_SIGINFO | SA_RESETHAND;
    for (int i = 0; i < 4; i++) (void)sigaction(sigs[i], &sa, NULL);
    if (libobj_base) {
        g_rl_r27_orig_pwroff4 = (rl_r27_pwroff4_fn_t)dlsym(RTLD_DEFAULT, "_ZN5MprIf8PowerOffEm");
        static const rl_r27_slot_t g4t[5] = {
            {0x013da240u, (void *)rl_r27_trap_exit, "libObj GOT[exit]"},
            {0x013d87d8u, (void *)rl_r27_trap_kill, "libObj GOT[kill]"},
            {0x013d8650u, (void *)rl_r27_trap_raise, "libObj GOT[raise]"},
            {0x013d8e20u, (void *)rl_r27_trap_abort, "libObj GOT[abort]"},
            {0x013da224u, (void *)rl_r27_trap_pwroff4, "libObj GOT[MprIf::PowerOff]"},
        };
        rl_r27_hook_list(libobj_base, g4t, 5u);
    }
    logf_("RL_R27_TRAPS_EARLY: term_sigs=4 libobj=%p", (void *)libobj_base);
}

static inline void rl_r27_install_g5_traps(uintptr_t app_base, uintptr_t ob5_base, uintptr_t mp5_base)
{
    if (app_base) {
        g_rl_r27_orig_pwroff5 = (rl_r27_pwroff5_fn_t)dlsym(RTLD_DEFAULT, "_ZN3mpr8PowerOffERKNS_15powerOffInParamE");
        hook_got_slot(app_base, 0x0377af60u, (void *)rl_r27_trap_raise, "appFw GOT[raise]");
        hook_got_slot(app_base, 0x0377b19cu, (void *)rl_r27_trap_pwroff5, "appFw GOT[mpr::PowerOff]");
    }
    if (ob5_base) {
        static const rl_r27_slot_t ob5t[4] = {
            {0x00355300u, (void *)rl_r27_trap_abort, "libOb5 GOT[abort]"},
            {0x00355398u, (void *)rl_r27_trap_kill, "libOb5 GOT[kill]"},
            {0x00355650u, (void *)rl_r27_trap_raise, "libOb5 GOT[raise]"},
            {0x00355540u, (void *)rl_r27_trap_guard_abort, "libOb5 GOT[__cxa_guard_abort]"},
        };
        rl_r27_hook_list(ob5_base, ob5t, 4u);
    }
    if (mp5_base) hook_got_slot(mp5_base, 0x002843acu, (void *)rl_r27_trap_abort, "libmp5 GOT[abort]");
}

#endif /* ZVE10_RAMLIVE */
#endif /* ASTRA_RAMLIVE_R27_TRAPS_H */
