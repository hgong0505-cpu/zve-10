/*
 * jit_ramlive_loader.c —— Jiritsu 单次内存态载入器 (libJit_ramlive.so)
 *
 * 判据（这段代码证明什么）：
 *   1. 由 libJiritsu.so::adj_cmd_set_file2 在 im.elf 进程内 dlopen("/tmp/jiritsu/libJit.so", RTLD_LAZY)
 *      触发构造函数，并紧接着被 libJiritsu.so 调用 dlclose() 卸载；
 *   2. 构造函数先校验并原子消费一次性激活令牌 /tmp/astra_ramlive/arm（防误触发/重试重入），
 *      再 dlopen("/log/astra_g5/lib/appFwBoot_ramlive.so", RTLD_LAZY | RTLD_LOCAL) 且故意不 dlclose，
 *      使引导器及其独立工作线程常驻 im.elf，本载入器则在 <5ms 内安全返回供 Jiritsu 卸载；
 *   3. 全程 0 字节写入 /usr、/setting、WBI1，日志仅落盘 /tmp/astra_ramlive/jit_loader.log。
 */
#define _GNU_SOURCE
#include <dlfcn.h>
#include <errno.h>
#include <fcntl.h>
#include <stddef.h>
#include <stdint.h>
#include <stdio.h>
#include <string.h>
#include <sys/stat.h>
#include <unistd.h>

#define RAMLIVE_DIR        "/tmp/astra_ramlive"
#define RAMLIVE_ARM_PATH   RAMLIVE_DIR "/arm"
#define RAMLIVE_JIT_LOG    RAMLIVE_DIR "/jit_loader.log"
#define RAMLIVE_BOOTER_SO  "/log/astra_g5/lib/appFwBoot_ramlive.so"
#define RAMLIVE_ENTRY_SYM  "astra_ramlive_trigger"

static void jit_log_msg(const char *msg)
{
    (void)mkdir(RAMLIVE_DIR, 0755);
    int fd = open(RAMLIVE_JIT_LOG, O_WRONLY | O_CREAT | O_APPEND, 0644);
    if (fd >= 0) {
        size_t len = strlen(msg);
        (void)write(fd, msg, len);
        close(fd);
    }
}

__attribute__((constructor))
static void jit_ramlive_ctor(void)
{
    /* 一次性激活门禁：仅当 /tmp/astra_ramlive/arm 存在且成功 unlink 时放行 */
    if (unlink(RAMLIVE_ARM_PATH) != 0) {
        jit_log_msg("JIT_DENY: no arm token\n");
        return;
    }

    char buf[320];
    snprintf(buf, sizeof(buf), "JIT_ARMED: pid=%d loading %s\n", (int)getpid(), RAMLIVE_BOOTER_SO);
    jit_log_msg(buf);

    /* 故意保留 handle 不 dlclose，确保 appFwBoot_ramlive.so 在 libJit.so 被 Jiritsu dlclose 后常驻 */
    void *h = dlopen(RAMLIVE_BOOTER_SO, RTLD_LAZY | RTLD_LOCAL);
    if (!h) {
        const char *err = dlerror();
        snprintf(buf, sizeof(buf), "JIT_FAIL: dlopen err=%s\n", err ? err : "unknown");
        jit_log_msg(buf);
        return;
    }

    typedef int (*trigger_fn_t)(void);
    trigger_fn_t fn = (trigger_fn_t)dlsym(h, RAMLIVE_ENTRY_SYM);
    if (!fn) {
        const char *err = dlerror();
        snprintf(buf, sizeof(buf), "JIT_FAIL: dlsym(%s) err=%s\n", RAMLIVE_ENTRY_SYM, err ? err : "unknown");
        jit_log_msg(buf);
        return;
    }

    int rc = fn();
    snprintf(buf, sizeof(buf), "JIT_OK: %s() rc=%d\n", RAMLIVE_ENTRY_SYM, rc);
    jit_log_msg(buf);
}
