#ifndef ASTRA_USB_SAFE_GATE_H
#define ASTRA_USB_SAFE_GATE_H

/*
 * 六重防砖门禁与外置 /log/astra_g5 内存态绑定总控 (纯 USB 零 Pico 方案 v2)
 *
 * 判据（这段代码证明什么）：
 *   1. 在触发任何四代 libObj/RM 钩子、断言覆写与五代 dlopen 前完成六重 Fail-Closed 门禁，
 *      任一门禁命中或熔断计数器无法可靠持久化回读，均 100% 零污染直接回退 fallback_g4()。
 *   2. 探测原语拆分至 astra_usb_safe_probes.h，本文件负责资产清单校验、MS_BIND 与六重门禁决策。
 */

#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/mount.h>
#include <sys/stat.h>
#include <unistd.h>

/* 四代 libObj.so 偏移宏：启用 ZVE10_FW_20260605 时切换为 30110_06.2026060501 实机反汇编偏移 */
#ifdef ZVE10_FW_20260605
#define G4_LIBOBJ_GETTER_VAR_OFF         0x0148a708u
#define G4_LIBOBJ_PTP_OFF                0x014924f8u
#define G4_LIBOBJ_PIN_OFF                0x01492524u
#define G4_LIBOBJ_GOT_PTHREAD_CREATE_OFF 0x013d92f8u
#else
#define G4_LIBOBJ_GETTER_VAR_OFF         0x0148a6bcu
#define G4_LIBOBJ_PTP_OFF                0x014924b0u
#define G4_LIBOBJ_PIN_OFF                0x014924dcu
#define G4_LIBOBJ_GOT_PTHREAD_CREATE_OFF 0x013d92b0u
#endif

#ifdef ZVE10_USB_SAFE_EXTERNAL

#define ASTRA_SAFE_MAX_FAIL    2
#define G4_HOST_LIBDIR         "/usr/lib/"
#define G5_EXT_LIBDIR          "/log/astra_g5/lib/"
#define G5_EXT_SHARE_DIR       "/log/astra_g5/share/app"
#define G5_EXT_MANIFEST_PATH   "/log/astra_g5/.manifest_ok"
#define ASTRA_ENABLE_PATH      "/setting/astra/enable"
#define ASTRA_TRYONCE_PATH     "/setting/astra/try_once"
#define ASTRA_ALLOW_USB_PATH   "/setting/astra/allow_usb_boot"
#define ASTRA_TRIPPED_PATH     "/setting/astra/auto_tripped"

static void logf_(const char *fmt, ...);
static int  read_int(const char *path, int dflt);
static void write_int(const char *path, int v);
static uintptr_t get_module_base_maps(const char *name);

#include "astra_usb_safe_probes.h"

/* 门禁 5：ELF32 ARM 头校验 + .manifest_ok 精确体积清单核验（阻断截断/半传库） */
static int astra_safe_assets_ready(char *missing_buf, size_t buf_sz)
{
    static const struct { const char *path; off_t min_sz; } libs[] = {
        { G5_EXT_LIBDIR "libOb5.so",          3000000 },
        { G5_EXT_LIBDIR "libmp5.so",          2000000 },
        { G5_EXT_LIBDIR "libObjShim.so",         4096 },
        { G5_EXT_LIBDIR "AdjChkConfig.so",      40000 },
        { G5_EXT_LIBDIR "libappFwBoot_g5.so",    4096 },
        { G5_EXT_LIBDIR "appFw.so",          50000000 },
    };
    for (unsigned i = 0; i < (unsigned)(sizeof(libs) / sizeof(libs[0])); i++) {
        if (!astra_safe_check_arm32_elf(libs[i].path, libs[i].min_sz)) {
            snprintf(missing_buf, buf_sz, "外置库缺失或ELF截断损坏: %s", libs[i].path);
            return 0;
        }
    }
    struct stat st;
    if (stat(G5_EXT_SHARE_DIR "/global.xdb", &st) != 0 || st.st_size <= 0 ||
        stat(G5_EXT_SHARE_DIR "/fontlist.dat", &st) != 0 || st.st_size <= 0) {
        snprintf(missing_buf, buf_sz, "外置 UI 资产缺失: global.xdb / fontlist.dat");
        return 0;
    }
    FILE *mf = fopen(G5_EXT_MANIFEST_PATH, "r");
    if (mf) {
        char line[160];
        while (fgets(line, sizeof(line), mf)) {
            char *sp = strchr(line, ' ');
            if (!sp || sp == line || (size_t)(sp - line) >= 96u) continue;
            *sp = '\0';
            unsigned long exp_sz = strtoul(sp + 1, NULL, 10);
            if (exp_sz > 0) {
                char full[192];
                snprintf(full, sizeof(full), G5_EXT_LIBDIR "%s", line);
                if (stat(full, &st) != 0 || (unsigned long)st.st_size != exp_sz) {
                    fclose(mf);
                    snprintf(missing_buf, buf_sz, "清单尺寸不符: %s (exp=%lu)", line, exp_sz);
                    return 0;
                }
            }
        }
        fclose(mf);
    }
    return 1;
}

static int astra_safe_bind_share_app(void)
{
    if (mount(G5_EXT_SHARE_DIR, "/usr/share/app", NULL, MS_BIND, NULL) != 0) {
        logf_("SAFE_GATE[BIND]: mount MS_BIND %s -> /usr/share/app 失败 errno=%d",
              G5_EXT_SHARE_DIR, errno);
        return -1;
    }
    logf_("SAFE_GATE[BIND]: 内存态绑定成功 %s -> /usr/share/app (物理 /usr 零改动)", G5_EXT_SHARE_DIR);
    return 0;
}

static void astra_safe_unbind_share_app(void)
{
    (void)umount2("/usr/share/app", MNT_DETACH);
}

static int astra_safe_gate_allow_boot(char *deny_reason, size_t reason_sz)
{
    if (access(DISABLE_PATH, F_OK) == 0) {
        snprintf(deny_reason, reason_sz, "门禁1a命中: disable 标志存在");
        return 0;
    }
    if (astra_safe_sd_off_present()) {
        snprintf(deny_reason, reason_sz, "门禁1a命中: 检测到 SD 卡 ASTRA_OFF 离线救援开关");
        return 0;
    }
    const char *held_key = NULL;
    if (astra_safe_probe_rescue_key(&held_key)) {
        snprintf(deny_reason, reason_sz, "门禁1b命中: 开机按住机身救援键 %s，纯净回落原厂四代", held_key);
        return 0;
    }
    if (access(ASTRA_ALLOW_USB_PATH, F_OK) != 0 && astra_safe_probe_usb_jack()) {
        snprintf(deny_reason, reason_sz, "门禁2命中: 开机检测到 USB 线已接入，强制进入原厂四代救援模式");
        return 0;
    }
    int has_enable  = (access(ASTRA_ENABLE_PATH, F_OK) == 0);
    int has_tryonce = (access(ASTRA_TRYONCE_PATH, F_OK) == 0);
    if (!has_enable && !has_tryonce) {
        snprintf(deny_reason, reason_sz, "门禁3命中: 未持有 enable/try_once 令牌，保持原厂四代默认安全态");
        return 0;
    }
    int fails = read_int(FAILCNT_PATH, 0);
    if (fails >= ASTRA_SAFE_MAX_FAIL) {
        snprintf(deny_reason, reason_sz, "门禁4命中: 启动失败熔断计数=%d (>=%d)，硬降级回原厂四代",
                 fails, ASTRA_SAFE_MAX_FAIL);
        return 0;
    }
    char miss[160] = {0};
    if (!astra_safe_assets_ready(miss, sizeof(miss))) {
        snprintf(deny_reason, reason_sz, "门禁5命中: %s", miss);
        return 0;
    }
    /* Fail-Closed 熔断持久化：若无法可靠递增并回读 fail_v2，严禁进入五代 */
    if (astra_safe_write_int_checked(FAILCNT_PATH, fails + 1) != 0) {
        snprintf(deny_reason, reason_sz, "门禁4b命中: fail_v2 持久化回读失败，Fail-Closed 拒进五代");
        return 0;
    }
    if (has_tryonce && !has_enable) {
        int urc = unlink(ASTRA_TRYONCE_PATH);
        sync();
        logf_("SAFE_GATE[TRYONCE]: 已消费一次性试跑令牌 (unlink=%d)，下次重启将自动恢复原厂四代", urc);
    }
    logf_("SAFE_GATE[FUSE]: fail_v2=%d 已原子落盘回读确认 (需稳定出帧满 20s 才清零)", fails + 1);
    if (astra_safe_bind_share_app() != 0) {
        snprintf(deny_reason, reason_sz, "门禁5b命中: MS_BIND 绑定 /usr/share/app 失败");
        return 0;
    }
    return 1;
}

#endif /* ZVE10_USB_SAFE_EXTERNAL */

#endif /* ASTRA_USB_SAFE_GATE_H */
