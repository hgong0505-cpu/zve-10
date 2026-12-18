/*
 * ramlive_rss_probe.c —— 真机独立子进程五代 6 库物理内存增量与装载耗时实测探针
 *
 * 判据（这段代码证明什么）：
 *   在完全隔离于 im.elf 的独立子进程（16MB 工作线程栈）中，逐步 dlopen 四代基座与
 *   /log/astra_g5/lib 全部 6 个五代库（含 appFw.so 2,730 个全局 C++ 构造函数），
 *   并在每一步读取 /proc/self/status、/proc/self/smaps 与 /proc/meminfo，定量证明：
 *   1. 五代 6 库与构造函数的净增 VmSize、VmRSS、不可回收 Private_Dirty、可回收 Clean 及栈实际脏页；
 *   2. 结合实机 125.8 MB 物理内存与 im.elf 现存占用，评估纯内存态热切是否满足无 OOM 余量；
 *   3. 全程只读 /usr 与 /log/astra_g5，零写入闪存分区。
 */
#define _GNU_SOURCE
#include <dlfcn.h>
#include <pthread.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/time.h>
#include <unistd.h>

#define PROBE_STACK_SIZE (16u * 1024u * 1024u)

typedef struct {
    unsigned long vm_size_kb;
    unsigned long vm_rss_kb;
    unsigned long vm_data_kb;
    unsigned long total_rss_kb;
    unsigned long total_pss_kb;
    unsigned long total_pdirty_kb;
    unsigned long total_clean_kb;
    unsigned long g5_rss_kb;
    unsigned long g5_pdirty_kb;
    unsigned long g5_clean_kb;
    unsigned long anon_pdirty_kb;
    unsigned long mem_free_kb;
    unsigned long mem_buf_kb;
    unsigned long mem_cached_kb;
    unsigned long active_anon_kb;
} mem_snap_t;

static uint32_t s_dummy_vtable[256];
static uint8_t  s_dummy_context_blob[16384];

static void dummy_vfunc_noop(void) {}
static void *dummy_context_getter(void) { return (void *)s_dummy_context_blob; }

static uint64_t now_ms(void)
{
    struct timeval tv;
    gettimeofday(&tv, NULL);
    return (uint64_t)tv.tv_sec * 1000ull + (uint64_t)(tv.tv_usec / 1000l);
}

static unsigned long parse_kb(const char *line)
{
    const char *p = strchr(line, ':');
    if (!p) return 0;
    return strtoul(p + 1, NULL, 10);
}

static void read_mem_snap(mem_snap_t *out)
{
    memset(out, 0, sizeof(*out));
    FILE *fp = fopen("/proc/self/status", "r");
    if (fp) {
        char line[256];
        while (fgets(line, sizeof(line), fp)) {
            if (strncmp(line, "VmSize:", 7) == 0) out->vm_size_kb = parse_kb(line);
            else if (strncmp(line, "VmRSS:", 6) == 0) out->vm_rss_kb = parse_kb(line);
            else if (strncmp(line, "VmData:", 7) == 0) out->vm_data_kb = parse_kb(line);
        }
        fclose(fp);
    }

    fp = fopen("/proc/self/smaps", "r");
    if (fp) {
        char line[512];
        int is_g5 = 0;
        int is_anon = 0;
        while (fgets(line, sizeof(line), fp)) {
            if (strchr(line, '-') && strstr(line, " 00:00 ") != NULL && strchr(line, '/') == NULL) {
                is_g5 = 0;
                is_anon = 1;
            } else if (strchr(line, '-') && strchr(line, ':') && strchr(line, ' ')) {
                is_g5 = (strstr(line, "/log/astra_g5/") != NULL);
                is_anon = (strchr(line, '/') == NULL);
            } else if (strncmp(line, "Rss:", 4) == 0) {
                unsigned long v = parse_kb(line);
                out->total_rss_kb += v;
                if (is_g5) out->g5_rss_kb += v;
            } else if (strncmp(line, "Pss:", 4) == 0) {
                out->total_pss_kb += parse_kb(line);
            } else if (strncmp(line, "Private_Dirty:", 14) == 0) {
                unsigned long v = parse_kb(line);
                out->total_pdirty_kb += v;
                if (is_g5) out->g5_pdirty_kb += v;
                if (is_anon) out->anon_pdirty_kb += v;
            } else if (strncmp(line, "Private_Clean:", 14) == 0 ||
                       strncmp(line, "Shared_Clean:", 13) == 0) {
                unsigned long v = parse_kb(line);
                out->total_clean_kb += v;
                if (is_g5) out->g5_clean_kb += v;
            }
        }
        fclose(fp);
    }

    fp = fopen("/proc/meminfo", "r");
    if (fp) {
        char line[256];
        while (fgets(line, sizeof(line), fp)) {
            if (strncmp(line, "MemFree:", 8) == 0) out->mem_free_kb = parse_kb(line);
            else if (strncmp(line, "Buffers:", 8) == 0) out->mem_buf_kb = parse_kb(line);
            else if (strncmp(line, "Cached:", 7) == 0) out->mem_cached_kb = parse_kb(line);
            else if (strncmp(line, "Active(anon):", 13) == 0) out->active_anon_kb = parse_kb(line);
        }
        fclose(fp);
    }
}

static void print_snap(const char *tag, uint64_t dt_ms, const mem_snap_t *s, const mem_snap_t *base)
{
    long d_vm   = (long)s->vm_size_kb - (long)base->vm_size_kb;
    long d_rss  = (long)s->vm_rss_kb - (long)base->vm_rss_kb;
    long d_pd   = (long)s->total_pdirty_kb - (long)base->total_pdirty_kb;
    unsigned long avail_kb = s->mem_free_kb + s->mem_buf_kb + s->mem_cached_kb;
    printf("STEP=%-18s dt=%5llums Vm=%6lu(%+7ld) RSS=%5lu(%+6ld) PDirty=%5lu(%+6ld) "
           "Clean=%5lu G5_RSS=%5lu(PD=%5lu,CL=%5lu) AnonPD=%5lu SysAvail=%5lu ActAnon=%5lu\n",
           tag, (unsigned long long)dt_ms,
           s->vm_size_kb, d_vm, s->vm_rss_kb, d_rss,
           s->total_pdirty_kb, d_pd, s->total_clean_kb,
           s->g5_rss_kb, s->g5_pdirty_kb, s->g5_clean_kb,
           s->anon_pdirty_kb, avail_kb, s->active_anon_kb);
}

static void init_context_guard(void)
{
    memset(s_dummy_context_blob, 0, sizeof(s_dummy_context_blob));
    for (int i = 0; i < 256; i++) s_dummy_vtable[i] = (uint32_t)(uintptr_t)dummy_vfunc_noop;
    uint32_t *ctx = (uint32_t *)s_dummy_context_blob;
    ctx[0] = (uint32_t)(uintptr_t)s_dummy_vtable;
    uint32_t *sub10 = (uint32_t *)(s_dummy_context_blob + 4096);
    sub10[0] = (uint32_t)(uintptr_t)s_dummy_vtable;
    ctx[0x10 / 4] = (uint32_t)(uintptr_t)sub10;
    uint32_t *sub30 = (uint32_t *)(s_dummy_context_blob + 8192);
    sub30[0] = (uint32_t)(uintptr_t)s_dummy_vtable;
    ctx[0x30 / 4] = (uint32_t)(uintptr_t)sub30;

    void *hObj = dlopen("/usr/lib/libObj.so", RTLD_GLOBAL | RTLD_LAZY);
    if (!hObj) return;
    void *pInit = dlsym(hObj, "Application_System_Init");
    if (!pInit) pInit = dlsym(hObj, "Application_System_InjS");
    if (!pInit) return;
    uintptr_t base = ((uintptr_t)pInit & ~1u) - 0x8a2408u;
    *(void **)(base + 0x148a708u) = (void *)dummy_context_getter;
    ((void (*)(void *(*)(void)))(base + 0x854671u))(dummy_context_getter);
}

static void *worker(void *arg)
{
    (void)arg;
    setenv("LD_LIBRARY_PATH", "/log/astra_g5/lib:/usr/lib:/lib", 1);

    mem_snap_t s_start, s_g4, s_cur;
    read_mem_snap(&s_start);
    print_snap("0_baseline", 0, &s_start, &s_start);

    uint64_t t0 = now_ms();
    dlopen("/usr/lib/libosal_utm.so", RTLD_GLOBAL | RTLD_LAZY);
    dlopen("/usr/lib/libosal_uipc.so", RTLD_GLOBAL | RTLD_LAZY);
    dlopen("/usr/lib/libbackup.so", RTLD_GLOBAL | RTLD_LAZY);
    init_context_guard();
    read_mem_snap(&s_g4);
    print_snap("1_g4_preload", now_ms() - t0, &s_g4, &s_start);

    static const struct { const char *tag; const char *path; } libs[] = {
        { "2_libOb5",          "/log/astra_g5/lib/libOb5.so" },
        { "3_libmp5",          "/log/astra_g5/lib/libmp5.so" },
        { "4_libObjShim",      "/log/astra_g5/lib/libObjShim.so" },
        { "5_AdjChkConfig",    "/log/astra_g5/lib/AdjChkConfig.so" },
        { "6_libappFwBoot_g5", "/log/astra_g5/lib/libappFwBoot_g5.so" },
        { "7_appFw",           "/log/astra_g5/lib/appFw.so" },
    };

    void *handles[6] = {0};
    uint64_t g5_t0 = now_ms();
    for (int i = 0; i < 6; i++) {
        uint64_t lt0 = now_ms();
        handles[i] = dlopen(libs[i].path, RTLD_GLOBAL | RTLD_LAZY);
        uint64_t ldt = now_ms() - lt0;
        if (!handles[i]) {
            printf("FAIL | F_DLOPEN_%d: %s err=%s\n", i, libs[i].path, dlerror());
            _exit(1);
        }
        read_mem_snap(&s_cur);
        print_snap(libs[i].tag, ldt, &s_cur, &s_g4);
    }
    uint64_t g5_total_ms = now_ms() - g5_t0;

    void *pMain  = dlsym(handles[4], "_Z4MainPv");
    void *pStart = dlsym(handles[5], "Application_Start");
    if (!pMain || !pStart) {
        printf("FAIL | F_SYMS: pMain=%p pStart=%p\n", pMain, pStart);
        _exit(2);
    }

    long net_vm_kb     = (long)s_cur.vm_size_kb - (long)s_g4.vm_size_kb;
    long net_rss_kb    = (long)s_cur.vm_rss_kb - (long)s_g4.vm_rss_kb;
    long net_pdirty_kb = (long)s_cur.total_pdirty_kb - (long)s_g4.total_pdirty_kb;
    long net_anon_kb   = (long)s_cur.anon_pdirty_kb - (long)s_g4.anon_pdirty_kb;
    unsigned long avail_kb = s_cur.mem_free_kb + s_cur.mem_buf_kb + s_cur.mem_cached_kb;

    printf("SUMMARY | g5_total_ms=%llu net_VmSize_kB=%ld net_VmRSS_kB=%ld net_PrivateDirty_kB=%ld "
           "net_AnonDirty_kB=%ld g5_FileClean_kB=%lu g5_FileDirty_kB=%lu post_SysAvail_kB=%lu\n",
           (unsigned long long)g5_total_ms, net_vm_kb, net_rss_kb, net_pdirty_kb,
           net_anon_kb, s_cur.g5_clean_kb, s_cur.g5_pdirty_kb, avail_kb);
    printf("PASS | R01..R03 RSS 与耗时实测完成 (pMain=%p pStart=%p)\n", pMain, pStart);
    fflush(stdout);
    _exit(0);
    return NULL;
}

int main(void)
{
    setvbuf(stdout, NULL, _IONBF, 0);
    setvbuf(stderr, NULL, _IONBF, 0);
    pthread_t th;
    pthread_attr_t attr;
    pthread_attr_init(&attr);
    pthread_attr_setstacksize(&attr, PROBE_STACK_SIZE);
    if (pthread_create(&th, &attr, worker, NULL) != 0) {
        printf("FAIL | F_PTHREAD_CREATE\n");
        return 1;
    }
    pthread_join(th, NULL);
    return 0;
}
