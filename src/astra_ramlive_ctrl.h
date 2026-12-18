#ifndef ASTRA_RAMLIVE_CTRL_H
#define ASTRA_RAMLIVE_CTRL_H

/*
 * astra_ramlive_ctrl.h —— ZV-E10 纯内存态热切分阶段总控状态机与唯一导出入口
 *
 * 判据（这段代码证明什么）：
 *   1. 为 appFwBoot_ramlive.so 提供唯一导出符号 astra_ramlive_trigger()（不导出 Application_System_Init，
 *      避免与宿主 libObj.so 符号表冲突），由 libJit_ramlive.so 一次性触发并在 <5ms 内返回；
 *   2. 支持分阶段受控推进（Stage 1 体检+MWF COW+MS_BIND / Stage 2 16MB 栈装载 6 库与 2730 构造 /
 *      Stage 3 显式授权热切点屏 / Stage 9 Stage 2 前纯内存还原），状态仅写 /tmp/astra_ramlive/status
 *      与 /log/astra/ramlive.log，全程 0 字节写入 /usr、/setting、WBI1。
 */
#ifdef ZVE10_RAMLIVE

#include "astra_ramlive_ops.h"
#include "astra_ramlive_handoff.h"
#include "astra_ramlive_autostart.h"

#define RAMLIVE_DIR          "/tmp/astra_ramlive"
#define RAMLIVE_STAGE_PATH   RAMLIVE_DIR "/stage"
#define RAMLIVE_STATUS_PATH  RAMLIVE_DIR "/status"

static void astra_ramlive_write_status(const char *fmt, ...)
{
    (void)mkdir(RAMLIVE_DIR, 0755);
    char buf[512];
    va_list ap;
    va_start(ap, fmt);
    int n = vsnprintf(buf, sizeof(buf), fmt, ap);
    va_end(ap);
    if (n <= 0) return;
    if ((size_t)n >= sizeof(buf)) n = (int)(sizeof(buf) - 1u);
    int fd = open(RAMLIVE_STATUS_PATH ".tmp", O_WRONLY | O_CREAT | O_TRUNC, 0644);
    if (fd >= 0) {
        (void)write(fd, buf, (size_t)n);
        close(fd);
        (void)rename(RAMLIVE_STATUS_PATH ".tmp", RAMLIVE_STATUS_PATH);
    }
    logf_("RAMLIVE_STATUS: %s", buf);
}

static void ramlive_probe_libobj_ro(void)
{
    void *hObj = dlopen(G4_LIBDIR "libObj.so", RTLD_NOLOAD | RTLD_LAZY);
    uintptr_t base = get_module_base_maps("libObj.so");
    g_hLibObj_real = hObj;
    g_libobj_base_real = base;
    void *cur_getter = (base > 0x10000u) ? *(void *volatile *)(base + G4_LIBOBJ_GETTER_VAR_OFF) : NULL;
    logf_("RAMLIVE_LIBOBJ_RO: hObj=%p base=%p pGetterVar(+0x%x)=%p (只读未覆写)",
          hObj, (void *)base, (unsigned)G4_LIBOBJ_GETTER_VAR_OFF, cur_getter);
}

static void *ramlive_stage_worker(void *arg)
{
    int req_stage = (int)(intptr_t)arg;
    ramlive_log_mem("entry");
    ramlive_probe_libobj_ro();

    if (req_stage == 9) {
        if (g_ramlive_hApp || g_ramlive_hOb5) {
            astra_ramlive_write_status("FAIL | F_REVERT_AFTER_LOAD: 五代库已装载，请开关机恢复原厂");
            __atomic_store_n(&g_ramlive_state, RAMLIVE_ST_S2_DONE, __ATOMIC_RELEASE);
            return NULL;
        }
        int r1 = ramlive_bind_share(1);
        int r2 = ramlive_patch_mwf_cow(1);
        if (r1 == 0 && r2 == 0) {
            astra_ramlive_write_status("PASS | STAGE9_REVERT_OK mwf=orig bind=0");
            __atomic_store_n(&g_ramlive_state, RAMLIVE_ST_IDLE, __ATOMIC_RELEASE);
        } else {
            astra_ramlive_write_status("FAIL | F_REVERT: bind=%d mwf=%d", r1, r2);
            __atomic_store_n(&g_ramlive_state, RAMLIVE_ST_FAILED, __ATOMIC_RELEASE);
        }
        return NULL;
    }

    char err[160] = {0};
    if (!ramlive_verify_assets(err, sizeof(err))) {
        (void)unlink(RAMLIVE_INTERCEPT_PATH);
        astra_ramlive_write_status("FAIL | %s", err);
        __atomic_store_n(&g_ramlive_state, RAMLIVE_ST_FAILED, __ATOMIC_RELEASE);
        return NULL;
    }
    if (ramlive_patch_mwf_cow(0) != 0) {
        (void)unlink(RAMLIVE_INTERCEPT_PATH);
        astra_ramlive_write_status("FAIL | F_MWF_COW_PATCH");
        __atomic_store_n(&g_ramlive_state, RAMLIVE_ST_FAILED, __ATOMIC_RELEASE);
        return NULL;
    }
    if (ramlive_bind_share(0) != 0) {
        (void)ramlive_patch_mwf_cow(1);
        (void)unlink(RAMLIVE_INTERCEPT_PATH);
        astra_ramlive_write_status("FAIL | F_MS_BIND_SHARE");
        __atomic_store_n(&g_ramlive_state, RAMLIVE_ST_FAILED, __ATOMIC_RELEASE);
        return NULL;
    }
    ramlive_log_mem("after_stage1");
    if (req_stage == 1) {
        astra_ramlive_write_status("PASS | STAGE1_PROBE_OK pid=%d libObj=%p mwf=cow_00bf bind=1",
                                   (int)getpid(), (void *)g_libobj_base_real);
        __atomic_store_n(&g_ramlive_state, RAMLIVE_ST_S1_DONE, __ATOMIC_RELEASE);
        return NULL;
    }

    /*
     * 判据（这段代码证明什么）：
     *   仅在首次进入 ramlive_stage_worker（Stage 2/4）时注册一次 crash_logger()，
     *   避免 Stage 3 并发 189+ 线程运行时重复调用 sigaction()/sigaltstack() 覆写 g_old[] 并竞态触发无日志复位。
     */
    static volatile int g_rl_crash_logger_once = 0;
    if (__atomic_exchange_n(&g_rl_crash_logger_once, 1, __ATOMIC_ACQ_REL) == 0) {
        install_crash_logger();
        logf_("RAMLIVE_CRASH_LOGGER: installed once (stage=%d pid=%d)", req_stage, (int)getpid());
    } else {
        logf_("RAMLIVE_CRASH_LOGGER: skipped duplicate install (stage=%d pid=%d)", req_stage, (int)getpid());
    }

    if (req_stage == 4) {
        /* 机内自启动 Phase 2：在四代存活静默态下预先完成 6 个五代库装载与 2,730 个全局构造，压缩后续 RM 停靠真空期至 <120ms */
        g_ramlive_target_stage = 2;
        astra_ramlive_write_status("RUNNING | AUTO_STAGE2_LOAD_START pid=%d", (int)getpid());
        (void)astra_thread(NULL);
        if (__atomic_load_n(&g_ramlive_state, __ATOMIC_ACQUIRE) != RAMLIVE_ST_S2_DONE) {
            (void)ramlive_bind_share(1);
            (void)ramlive_patch_mwf_cow(1);
            (void)unlink(RAMLIVE_INTERCEPT_PATH);
            __atomic_store_n(&g_ramlive_state, RAMLIVE_ST_FAILED, __ATOMIC_RELEASE);
            astra_ramlive_write_status("FAIL | F_AUTO_STAGE2_ABORT");
            return NULL;
        }
        usleep(120000); /* 留出 120ms 让触发 dlopen 的四代 UI 线程彻底返回主取景静止态 */
        req_stage = 3;
    }

    g_ramlive_target_stage = req_stage;
    if (req_stage == 3) {
        /* 仅当原厂 pGetterVar 为空时才安装 Context 桩；运行中的 WBI1 im.elf 保留原厂非空 Context */
        if (g_libobj_base_real > 0x10000u &&
            *(void *volatile *)(g_libobj_base_real + G4_LIBOBJ_GETTER_VAR_OFF) == NULL) {
            init_libobj_context_stub();
        }
        void *pAssert = dlsym(RTLD_DEFAULT, "__assert_fail");
        if (pAssert) patch_function_noop(pAssert, "__assert_fail");
        void *pAbort = dlsym(RTLD_DEFAULT, "abort");
        if (pAbort) patch_function_noop(pAbort, "abort");
        __atomic_store_n(&g_ramlive_state, RAMLIVE_ST_S3_ACTIVE, __ATOMIC_RELEASE);
        astra_ramlive_write_status("RUNNING | STAGE3_HANDOFF_START pid=%d", (int)getpid());
    } else {
        astra_ramlive_write_status("RUNNING | STAGE2_LOAD_START pid=%d", (int)getpid());
    }

    (void)astra_thread(NULL);

    (void)unlink(RAMLIVE_INTERCEPT_PATH);
    int st_after = __atomic_load_n(&g_ramlive_state, __ATOMIC_ACQUIRE);
    if (req_stage == 2 && st_after == RAMLIVE_ST_RUNNING) {
        __atomic_store_n(&g_ramlive_state, RAMLIVE_ST_FAILED, __ATOMIC_RELEASE);
        astra_ramlive_write_status("FAIL | F_STAGE2_ABORT");
    } else if (req_stage == 3) {
        __atomic_store_n(&g_ramlive_state, RAMLIVE_ST_FAILED, __ATOMIC_RELEASE);
        astra_ramlive_write_status("FAIL | F_STAGE3_RETURNED");
    }
    return NULL;
}

__attribute__((visibility("default")))
int astra_ramlive_trigger(void)
{
    (void)mkdir(RAMLIVE_DIR, 0755);
    (void)mkdir(LOG_DIR, 0755);
    struct stat lst;
    if (stat(LOG_PATH, &lst) == 0 && lst.st_size > 256 * 1024) {
        if (g_logfd >= 0) { close(g_logfd); g_logfd = -1; }
        (void)rename(LOG_PATH, RAMLIVE_DIR "/ramlive.prev.log");
    }
    if (g_logfd < 0) {
        g_logfd = open(LOG_PATH, O_WRONLY | O_CREAT | O_APPEND, 0644);
    }
    snprintf(g_runid, sizeof(g_runid), "RL%08lx-%d", (unsigned long)time(NULL), (int)getpid());

    int req_stage = read_int(RAMLIVE_STAGE_PATH, 0);
    if (req_stage != 1 && req_stage != 2 && req_stage != 3 && req_stage != 4 && req_stage != 9) {
        astra_ramlive_write_status("FAIL | F_INVALID_STAGE:%d", req_stage);
        return -1;
    }
    int cur = __atomic_load_n(&g_ramlive_state, __ATOMIC_ACQUIRE);
    if (cur == RAMLIVE_ST_IDLE && get_module_base_maps("appFw.so") != 0u) {
        astra_ramlive_write_status("FAIL | F_DOUBLE_INJECT_NEEDS_REBOOT: appFw.so 已在当前进程驻留，请先冷重启相机");
        return 1;
    }
    if (cur == RAMLIVE_ST_RUNNING || cur == RAMLIVE_ST_S3_ACTIVE) {
        logf_("RAMLIVE_TRIGGER: 跳过并发重入 (state=%d, req=%d)", cur, req_stage);
        return 1;
    }
    if (req_stage == 4) {
        char deny[192] = {0};
        if (!rl_autostart_gate_allow(deny, sizeof(deny))) {
            (void)unlink(RAMLIVE_INTERCEPT_PATH);
            astra_ramlive_write_status("SKIP | %s", deny);
            return 2;
        }
        rl_autostart_touch_flag(RAMLIVE_INTERCEPT_PATH, "1");
    }
    if (!__atomic_compare_exchange_n(&g_ramlive_state, &cur, RAMLIVE_ST_RUNNING,
                                     0, __ATOMIC_ACQ_REL, __ATOMIC_ACQUIRE)) {
        if (req_stage == 4) (void)unlink(RAMLIVE_INTERCEPT_PATH);
        return 1;
    }
    logf_("==== astra_ramlive_trigger v2 (20260605) req_stage=%d prev_state=%d pid=%d ====",
          req_stage, cur, (int)getpid());

    pthread_attr_t at;
    pthread_t th;
    pthread_attr_init(&at);
    pthread_attr_setdetachstate(&at, PTHREAD_CREATE_DETACHED);
    pthread_attr_setstacksize(&at, (req_stage >= 2 && req_stage <= 4) ? ASTRA_STACK_SIZE : (256u * 1024u));
    int rc = pthread_create(&th, &at, ramlive_stage_worker, (void *)(intptr_t)req_stage);
    pthread_attr_destroy(&at);
    if (rc != 0) {
        if (req_stage == 4) (void)unlink(RAMLIVE_INTERCEPT_PATH);
        __atomic_store_n(&g_ramlive_state, cur, __ATOMIC_RELEASE);
        astra_ramlive_write_status("FAIL | F_PTHREAD_CREATE:%d", rc);
        return -2;
    }
    return 0;
}

#endif /* ZVE10_RAMLIVE */
#endif /* ASTRA_RAMLIVE_CTRL_H */
