/*
 * viewUnified2_astra_shim.c —— ZV-E10 开机常驻视图库 viewUnified2.so (C1 键监听) 零桩透传与触发层
 *
 * 判据（这段代码证明什么）：
 *   1. 原厂 /usr/lib/viewUnified2.so (14,284,732 B) 在 WBI1 快照中零驻留，每次开机进入四代时由 libObj.so
 *      动态加载并调用 initializeViewConfig，关机休眠前调用 terminateViewConfig 后卸载，不依赖 USB 链路；
 *   2. 借助 DT_NEEDED=/usr/lib/viewUnified2_orig.so 由真机 ld-2.11.2.so 原生零桩透传全部 2,385 个导出符号；
 *   3. 开机不按 C1 时严格保持原厂四代（绝不免按键自启动），仅在监听线程观测到物理 C1(0x0066) 的 0->1 按下边沿时
 *      才触发 Stage 4 进入五代菜单；若未进五代直接关机，terminateViewConfig 同步 join 干净回收线程。
 */
#define _GNU_SOURCE
#include <dlfcn.h>
#include <fcntl.h>
#include <pthread.h>
#include <stdint.h>
#include <stdio.h>
#include <string.h>
#include <sys/stat.h>
#include <unistd.h>

#ifndef V2_SELF_PATH
#define V2_SELF_PATH       "/usr/lib/viewUnified2.so"
#define V2_ORIG_PATH       "/usr/lib/viewUnified2_orig.so"
#define V2_BACKUP_FALLBACK "/log/astra_backup/factory/viewUnified2.so"
#define V2_BOOTER_PATH     "/log/astra_g5/lib/appFwBoot_ramlive.so"
#define V2_G4_LIBOBJ_PATH  "/usr/lib/libObj.so"
#define V2_RAMLIVE_DIR     "/tmp/astra_ramlive"
#endif
#ifndef V2_POLL_SLICE_US
#define V2_POLL_SLICE_US   10000u
#define V2_POLL_SLICES     4u
#endif

#define V2_C1_KEYCODE      0x0066
#define V2_STAGE_PATH      V2_RAMLIVE_DIR "/stage"
#define V2_STAY_G4_PATH    V2_RAMLIVE_DIR "/stay_g4"
#define V2_INTERCEPT_PATH  V2_RAMLIVE_DIR "/intercept_view"
#define V2_SHIM_LOG_PATH   V2_RAMLIVE_DIR "/v2_shim.log"

typedef uintptr_t (*v2_lifecycle_fn_t)(uintptr_t, uintptr_t, uintptr_t, uintptr_t);
typedef int       (*v2_trigger_fn_t)(void);
typedef void     *(*v2_get_inst_fn_t)(void);
typedef int       (*v2_get_phy_fn_t)(void *, int, void *);
typedef int       (*v2_get_ev_st_fn_t)(void *, int, int, void *);

static pthread_mutex_t   g_v2_mtx         = PTHREAD_MUTEX_INITIALIZER;
static pthread_t         g_v2_thr;
static int               g_v2_thr_running = 0;
static volatile int      g_v2_stop        = 0;
static volatile int      g_v2_launched    = 0;
static v2_lifecycle_fn_t g_v2_orig_init   = NULL;
static v2_lifecycle_fn_t g_v2_orig_term   = NULL;
static v2_trigger_fn_t   g_v2_boot_fn     = NULL;
static v2_get_inst_fn_t  g_v2_in_inst     = NULL;
static v2_get_phy_fn_t   g_v2_in_phy      = NULL;
static v2_get_ev_st_fn_t g_v2_in_ev       = NULL;

__attribute__((visibility("default")))
uintptr_t initializeViewConfig(uintptr_t a0, uintptr_t a1, uintptr_t a2, uintptr_t a3);
__attribute__((visibility("default")))
uintptr_t terminateViewConfig(uintptr_t a0, uintptr_t a1, uintptr_t a2, uintptr_t a3);

static void astra_v2_log(const char *tag, const char *detail, int val)
{
    (void)mkdir(V2_RAMLIVE_DIR, 0755);
    char buf[256];
    int n = snprintf(buf, sizeof(buf), "[v2_shim pid=%d] %s: %s (%d)\n",
                     (int)getpid(), tag, detail ? detail : "ok", val);
    if (n <= 0) return;
    if ((size_t)n >= sizeof(buf)) n = (int)(sizeof(buf) - 1u);
    int fd = open(V2_SHIM_LOG_PATH, O_WRONLY | O_CREAT | O_APPEND, 0644);
    if (fd >= 0) {
        ssize_t wr = write(fd, buf, (size_t)n);
        (void)wr;
        close(fd);
    }
}

static v2_lifecycle_fn_t astra_v2_resolve_orig(const char *sym, const void *self_fn)
{
    dlerror();
    v2_lifecycle_fn_t fn = (v2_lifecycle_fn_t)dlsym(RTLD_NEXT, sym);
    if (fn && (const void *)fn != self_fn) return fn;
    int opened_new = 0;
    void *h = dlopen(V2_ORIG_PATH, RTLD_LAZY | RTLD_NOLOAD);
    if (!h) {
        h = dlopen(V2_ORIG_PATH, RTLD_LAZY | RTLD_LOCAL);
        if (!h) h = dlopen(V2_BACKUP_FALLBACK, RTLD_LAZY | RTLD_LOCAL);
        opened_new = (h != NULL);
    }
    if (h) {
        fn = (v2_lifecycle_fn_t)dlsym(h, sym);
        if (!opened_new) dlclose(h);
    }
    return (fn && (const void *)fn != self_fn) ? fn : NULL;
}

static int astra_v2_read_c1(void)
{
    if (!g_v2_in_inst || (!g_v2_in_phy && !g_v2_in_ev)) {
        void *h = dlopen(V2_G4_LIBOBJ_PATH, RTLD_NOLOAD | RTLD_LAZY);
        if (!h) h = dlopen("libObj.so", RTLD_NOLOAD | RTLD_LAZY);
        if (!h) return -1;
        g_v2_in_inst = (v2_get_inst_fn_t)dlsym(h, "_ZN10InfraInput11GetInstanceEv");
        g_v2_in_phy  = (v2_get_phy_fn_t)dlsym(h, "_ZN10InfraInput15GetPhyKeyStatusEiP21_InfraInputPhyKeyData");
        g_v2_in_ev   = (v2_get_ev_st_fn_t)dlsym(h, "_ZN10InfraInput14GetEventStatusEiiP16_InfraInputEvent");
        dlclose(h);
        if (!g_v2_in_inst || (!g_v2_in_phy && !g_v2_in_ev)) return -1;
    }
    void *pIn = g_v2_in_inst();
    if ((uintptr_t)pIn <= 0x10000u) return -1;
    if (g_v2_in_phy) {
        uint32_t phy[4] = {0};
        if (g_v2_in_phy(pIn, V2_C1_KEYCODE, phy) == 1 && phy[2] == 1u) return 1;
    }
    if (g_v2_in_ev) {
        uint32_t ev[6] = {0};
        if (g_v2_in_ev(pIn, 0, V2_C1_KEYCODE, ev) == 1 && ev[0] == (uint32_t)V2_C1_KEYCODE && ev[2] == 1u) return 1;
    }
    return 0;
}

static int astra_v2_on_c1_edge(void)
{
    if (__atomic_load_n(&g_v2_launched, __ATOMIC_ACQUIRE)) return 1;
    if (access(V2_STAY_G4_PATH, F_OK) == 0) return 1;
    if (access(V2_BOOTER_PATH, R_OK) != 0) {
        astra_v2_log("BOOT_MISS", V2_BOOTER_PATH, -2);
        return 0;
    }
    (void)mkdir(V2_RAMLIVE_DIR, 0755);
    int fd = open(V2_STAGE_PATH ".tmp", O_WRONLY | O_CREAT | O_TRUNC, 0644);
    if (fd >= 0) {
        ssize_t wr = write(fd, "4\n", 2u);
        (void)wr;
        close(fd);
        (void)rename(V2_STAGE_PATH ".tmp", V2_STAGE_PATH);
    }
    v2_trigger_fn_t fn_trig = g_v2_boot_fn;
    if (!fn_trig) {
        dlerror();
        void *hb = dlopen(V2_BOOTER_PATH, RTLD_LAZY | RTLD_LOCAL);
        if (!hb) {
            astra_v2_log("BOOT_DL_ERR", dlerror(), -3);
            return 0;
        }
        fn_trig = (v2_trigger_fn_t)dlsym(hb, "astra_ramlive_trigger");
        if (!fn_trig) {
            astra_v2_log("BOOT_SYM_ERR", dlerror(), -4);
            return 0;
        }
        g_v2_boot_fn = fn_trig;
    }
    void *self_pin = dlopen(V2_SELF_PATH, RTLD_LAZY);
    int rc = fn_trig();
    astra_v2_log("C1_TRIG", "astra_ramlive_trigger", rc);
    if (rc == 0) {
        __atomic_store_n(&g_v2_launched, 1, __ATOMIC_RELEASE);
        return 1;
    }
    if (self_pin) dlclose(self_pin);
    return (access(V2_STAY_G4_PATH, F_OK) == 0) ? 1 : 0;
}

static void *astra_v2_c1_thread(void *arg)
{
    (void)arg;
    int seen_released = 0;
    while (!__atomic_load_n(&g_v2_stop, __ATOMIC_ACQUIRE)) {
        if (access(V2_STAY_G4_PATH, F_OK) == 0) break;
        int st = astra_v2_read_c1();
        if (st == 0) {
            seen_released = 1;
        } else if (st == 1 && seen_released) {
            seen_released = 0;
            if (astra_v2_on_c1_edge()) break;
        }
        for (unsigned i = 0; i < V2_POLL_SLICES; i++) {
            if (__atomic_load_n(&g_v2_stop, __ATOMIC_ACQUIRE)) return NULL;
            usleep(V2_POLL_SLICE_US);
        }
    }
    return NULL;
}

static void astra_v2_stop_listener(void)
{
    pthread_t t;
    int do_join = 0;
    pthread_mutex_lock(&g_v2_mtx);
    if (g_v2_thr_running) {
        t = g_v2_thr;
        g_v2_thr_running = 0;
        if (__atomic_load_n(&g_v2_launched, __ATOMIC_ACQUIRE)) {
            pthread_detach(t);
        } else {
            __atomic_store_n(&g_v2_stop, 1, __ATOMIC_RELEASE);
            do_join = 1;
        }
    }
    pthread_mutex_unlock(&g_v2_mtx);
    if (do_join) (void)pthread_join(t, NULL);
}

__attribute__((visibility("default")))
uintptr_t initializeViewConfig(uintptr_t a0, uintptr_t a1, uintptr_t a2, uintptr_t a3)
{
    if (!__atomic_load_n(&g_v2_launched, __ATOMIC_ACQUIRE)) {
        (void)unlink(V2_STAY_G4_PATH);
        (void)unlink(V2_INTERCEPT_PATH);
        (void)unlink(V2_SHIM_LOG_PATH);
    }
    if (!g_v2_orig_init) g_v2_orig_init = astra_v2_resolve_orig("initializeViewConfig", (const void *)&initializeViewConfig);
    uintptr_t ret = g_v2_orig_init ? g_v2_orig_init(a0, a1, a2, a3) : 0u;

    pthread_mutex_lock(&g_v2_mtx);
    if (!g_v2_thr_running && !__atomic_load_n(&g_v2_launched, __ATOMIC_ACQUIRE)) {
        __atomic_store_n(&g_v2_stop, 0, __ATOMIC_RELEASE);
        pthread_attr_t at;
        pthread_attr_init(&at);
        pthread_attr_setstacksize(&at, 128u * 1024u);
        if (pthread_create(&g_v2_thr, &at, astra_v2_c1_thread, NULL) == 0) {
            g_v2_thr_running = 1;
            astra_v2_log("INIT", "c1_listener_armed", 0);
        }
        pthread_attr_destroy(&at);
    }
    pthread_mutex_unlock(&g_v2_mtx);
    return ret;
}

__attribute__((visibility("default")))
uintptr_t terminateViewConfig(uintptr_t a0, uintptr_t a1, uintptr_t a2, uintptr_t a3)
{
    astra_v2_stop_listener();
    if (!g_v2_orig_term) g_v2_orig_term = astra_v2_resolve_orig("terminateViewConfig", (const void *)&terminateViewConfig);
    return g_v2_orig_term ? g_v2_orig_term(a0, a1, a2, a3) : 0u;
}

__attribute__((destructor))
static void astra_v2_dtor(void)
{
    astra_v2_stop_listener();
}
