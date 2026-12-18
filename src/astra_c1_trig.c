/*
 * astra_c1_trig.c —— ZV-E10 四代物理 C1 键 (0x0066) 脱钩异步引导加载模块 (/log/astra_g5/c1.so)
 *
 * 判据（这段代码证明什么）：
 *   1. 本库位于 /log/astra_g5/c1.so，不在 WBI1 休眠快照中；每次相机拨 OFF->ON (WBI1 WARMBOOT) 后首次按下
 *      物理 C1 (0x0066) 由 libObj.so 代码洞穴在独立 pthread 中 dlopen 并调用 c1_go()；
 *   2. 进程周期首次进入时 (g_c1_session_inited: 0->1) 自动清除持久 FAT 分区 /tmp/astra_ramlive 上次开机残留的
 *      stay_g4 / intercept_view 锁，并用纯 RAM tmpfs (/tmp_network/s4 与 /tmp_network/c1) 管理本轮会话状态；
 *   3. 调用 appFwBoot_ramlive.so:astra_ramlive_trigger() 执行六重防砖门禁与五代热接管：若门禁判定本轮锁定留四代
 *      （如按住 MENU/PLAY/DELETE + C1 或 SD 卡 ASTRA_OFF），写入 /tmp_network/s4 让后续 C1 零开销透传原厂功能。
 */
#define _GNU_SOURCE
#include <dlfcn.h>
#include <errno.h>
#include <fcntl.h>
#include <stdint.h>
#include <stdio.h>
#include <string.h>
#include <sys/stat.h>
#include <unistd.h>

#ifndef C1_RAMLIVE_DIR
#define C1_RAMLIVE_DIR   "/tmp/astra_ramlive"
#define C1_TMPFS_DIR     "/tmp_network"
#define C1_BOOTER_PATH   "/log/astra_g5/lib/appFwBoot_ramlive.so"
#endif

#define C1_STAGE_PATH    C1_RAMLIVE_DIR "/stage"
#define C1_STAY_G4_PATH  C1_RAMLIVE_DIR "/stay_g4"
#define C1_INTERCEPT     C1_RAMLIVE_DIR "/intercept_view"
#define C1_LOG_PATH      C1_RAMLIVE_DIR "/c1_trig.log"
#define C1_TMPFS_STAY    C1_TMPFS_DIR "/s4"
#define C1_TMPFS_BUSY    C1_TMPFS_DIR "/c1"

typedef int (*c1_trigger_fn_t)(void);

static volatile int    g_c1_session_inited = 0;
static volatile int    g_c1_launched       = 0;
static c1_trigger_fn_t g_c1_boot_fn        = NULL;

static void astra_c1_log(const char *tag, const char *detail, int val)
{
    (void)mkdir(C1_RAMLIVE_DIR, 0755);
    char buf[256];
    int n = snprintf(buf, sizeof(buf), "[c1_trig pid=%d] %s: %s (%d)\n",
                     (int)getpid(), tag, detail ? detail : "ok", val);
    if (n <= 0) return;
    if ((size_t)n >= sizeof(buf)) n = (int)(sizeof(buf) - 1u);
    int fd = open(C1_LOG_PATH, O_WRONLY | O_CREAT | O_APPEND, 0644);
    if (fd >= 0) {
        ssize_t wr = write(fd, buf, (size_t)n);
        (void)wr;
        close(fd);
    }
}

static void astra_c1_touch(const char *path, const char *txt)
{
    int fd = open(path, O_WRONLY | O_CREAT | O_TRUNC, 0644);
    if (fd >= 0) {
        if (txt && txt[0]) {
            ssize_t wr = write(fd, txt, strlen(txt));
            (void)wr;
        }
        close(fd);
    }
}

__attribute__((visibility("default")))
int c1_go(void)
{
    if (!__atomic_exchange_n(&g_c1_session_inited, 1, __ATOMIC_ACQ_REL)) {
        /* 清除持久 /tmp (nflasha10) 上一轮开关机可能遗留的会话标志 */
        (void)unlink(C1_STAY_G4_PATH);
        (void)unlink(C1_INTERCEPT);
        (void)unlink(C1_TMPFS_STAY);
        (void)unlink(C1_LOG_PATH);
        astra_c1_log("SESSION", "warmboot_clean_ok", 0);
    }

    if (__atomic_load_n(&g_c1_launched, __ATOMIC_ACQUIRE)) return 0;
    if (access(C1_TMPFS_STAY, F_OK) == 0) return 2;

    (void)mkdir(C1_TMPFS_DIR, 0755);
    int lock_fd = open(C1_TMPFS_BUSY, O_WRONLY | O_CREAT | O_EXCL, 0644);
    if (lock_fd < 0) {
        if (errno != EEXIST) astra_c1_log("LOCK_ERR", C1_TMPFS_BUSY, errno);
        return 1;
    }
    close(lock_fd);

    if (access(C1_BOOTER_PATH, R_OK) != 0) {
        astra_c1_log("BOOT_MISS", C1_BOOTER_PATH, -2);
        (void)unlink(C1_TMPFS_BUSY);
        return -2;
    }

    (void)mkdir(C1_RAMLIVE_DIR, 0755);
    astra_c1_touch(C1_STAGE_PATH ".tmp", "4\n");
    (void)rename(C1_STAGE_PATH ".tmp", C1_STAGE_PATH);

    c1_trigger_fn_t fn_trig = g_c1_boot_fn;
    if (!fn_trig) {
        dlerror();
        void *hb = dlopen(C1_BOOTER_PATH, RTLD_LAZY | RTLD_LOCAL);
        if (!hb) {
            astra_c1_log("BOOT_DL_ERR", dlerror(), -3);
            (void)unlink(C1_TMPFS_BUSY);
            return -3;
        }
        fn_trig = (c1_trigger_fn_t)dlsym(hb, "astra_ramlive_trigger");
        if (!fn_trig) {
            astra_c1_log("BOOT_SYM_ERR", dlerror(), -4);
            (void)unlink(C1_TMPFS_BUSY);
            return -4;
        }
        g_c1_boot_fn = fn_trig;
    }

    int rc = fn_trig();
    astra_c1_log("C1_FIRE", "astra_ramlive_trigger", rc);
    if (rc == 0) {
        __atomic_store_n(&g_c1_launched, 1, __ATOMIC_RELEASE);
        /* 保持 C1_TMPFS_BUSY 存在，防止五代切换窗口内重复按 C1 并发重入 */
        return 0;
    }

    if (access(C1_STAY_G4_PATH, F_OK) == 0) {
        /* 本轮开机被救援键/ASTRA_OFF/disable 锁定留四代：置 RAM tmpfs s4 让后续 C1 原生透传 */
        astra_c1_touch(C1_TMPFS_STAY, "1");
    }
    (void)unlink(C1_TMPFS_BUSY);
    return rc;
}
