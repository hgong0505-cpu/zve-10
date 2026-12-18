/*
 * viewUnified4_astra_shim.c —— ZV-E10 按需视图库 viewUnified4.so 符号级 C1/Fn 分流与防砖引导层
 *
 * 判据（这段代码证明什么）：
 *   1. 原厂 viewUnified4.so 全分区零 DT_NEEDED 依赖、WBI1 零驻留，冷/暖开机全程零执行，天然杜绝开机重启环；
 *   2. 导出全部 83 个 View*ToInstance 符号：idx=28 (ViewFnMenuToInstance) 与非触发项 100% 直通原厂四代；
 *   3. 仅在命中专属 C1 绑定视图（默认 idx=51 ViewPictureProfileToInstance，可由 /log/astra_state/c1_v4_idx 覆盖）
 *      时调用 appFwBoot_ramlive.so::astra_ramlive_trigger()，门禁拦截时自动回退原厂四代对应视图。
 */
#define _GNU_SOURCE
#include <dlfcn.h>
#include <fcntl.h>
#include <stdint.h>
#include <stdio.h>
#include <string.h>
#include <sys/stat.h>
#include <unistd.h>

#ifndef RTLD_NODELETE
#define RTLD_NODELETE 0x01000
#endif

#ifndef V4_SELF_PATH
#define V4_SELF_PATH       "/usr/lib/viewUnified4.so"
#define V4_ORIG_PATH       "/usr/lib/viewUnified4_orig.so"
#define V4_BACKUP_FALLBACK "/log/astra_backup/factory/viewUnified4.so"
#define V4_BOOTER_PATH     "/log/astra_g5/lib/appFwBoot_ramlive.so"
#define V4_C1_IDX_CFG_PATH "/log/astra_state/c1_v4_idx"
#define V4_RAMLIVE_DIR     "/tmp/astra_ramlive"
#define V4_TMPFS_DIR       "/tmp_network"
#endif

#define V4_STAGE_PATH      V4_RAMLIVE_DIR "/stage"
#define V4_STAY_G4_PATH    V4_RAMLIVE_DIR "/stay_g4"
#define V4_INTERCEPT_PATH  V4_RAMLIVE_DIR "/intercept_view"
#define V4_SHIM_LOG_PATH   V4_RAMLIVE_DIR "/v4_shim.log"
#define V4_TMPFS_S4_PATH   V4_TMPFS_DIR   "/s4"
#define V4_TMPFS_C1_PATH   V4_TMPFS_DIR   "/c1"

#define V4_SYMBOL_COUNT    83u
#define V4_FN_MENU_IDX     28u
#define V4_DEFAULT_C1_IDX  51u /* ViewPictureProfileToInstance (图片配置文件) */

typedef void *(*v4_factory_fn_t)(void *, void *, void *, void *);
typedef int   (*v4_trigger_fn_t)(void);

#define V4_EXPORT_LIST(X) \
    X(0,  ViewAccessPointOldToInstance)               X(1,  ViewAccessPointToInstance) \
    X(2,  ViewAfSubShiftSensToInstance)               X(3,  ViewAfTrackingSpeedToInstance) \
    X(4,  ViewAfTranSpeedToInstance)                  X(5,  ViewAnimation360ToInstance) \
    X(6,  ViewAudioRecLevel_DToInstance)              X(7,  ViewAutoDualRecToInstance) \
    X(8,  ViewAutoSelectionToInstance)                X(9,  ViewCommonDedicatedScreenBaseToInstance) \
    X(10, ViewCommonDedicatedScreenFuncToInstance)    X(11, ViewCommonShootingSettingToInstance) \
    X(12, ViewConnectWithoutPairingToInstance)        X(13, ViewContPbGroupToInstance) \
    X(14, ViewContPriorityExpModeToInstance)          X(15, ViewCopyrightInformationToInstance) \
    X(16, ViewCustomWBToInstance)                     X(17, ViewCustomZebraToInstance) \
    X(18, ViewDgtlZoomSettingToInstance)              X(19, ViewEpoToInstance) \
    X(20, ViewEvfAdjustment_DToInstance)              X(21, ViewExtFlashCompToInstance) \
    X(22, ViewExtFlashFnSettingToInstance)            X(23, ViewExtFlashLevelToInstance) \
    X(24, ViewExtFlashMenuSettingToInstance)          X(25, ViewExtFlashPopUpSettingsToInstance) \
    X(26, ViewFinderFrameRateToInstance)              X(27, ViewFlashLevelToInstance) \
    X(28, ViewFnMenuToInstance)                       X(29, ViewFocusAreaLimitationToInstance) \
    X(30, ViewFocusArea_CToInstance)                  X(31, ViewFocusControlToInstance) \
    X(32, ViewFocusMagnificationMovieToInstance)      X(33, ViewFocusMagnificationToInstance) \
    X(34, ViewFtpImgTypeSelectionToInstance)          X(35, ViewGenKeyboardToInstance) \
    X(36, ViewGenLockSyncScreenToInstance)            X(37, ViewGpsTrackerToInstance) \
    X(38, ViewIntervalSettingToInstance)              X(39, ViewIntervalShootToInstance) \
    X(40, ViewIroiroConToInstance)                    X(41, ViewIsoAutoMinSSToInstance) \
    X(42, ViewIsoSensitivityToInstance)               X(43, ViewKeyboardToInstance) \
    X(44, ViewLensRingToInstance)                     X(45, ViewManualControlDial_DToInstance) \
    X(46, ViewManualRepairForPlayToInstance)          X(47, ViewMediaCopyToInstance) \
    X(48, ViewMotionVideoToInstance)                  X(49, ViewMultiConnectionClientToInstance) \
    X(50, ViewPictureEffectPb_CToInstance)            X(51, ViewPictureProfileToInstance) \
    X(52, ViewPlayingMedia_DToInstance)               X(53, ViewPrivacyNoticeToInstance) \
    X(54, ViewQuickNaviToInstance)                    X(55, ViewRecDriveModeToInstance) \
    X(56, ViewRecallShootSetToInstance)               X(57, ViewRemoteCameraControlMultiToInstance) \
    X(58, ViewRemoteCameraControlToInstance)          X(59, ViewRemotePcWifiDirectToInstance) \
    X(60, ViewSelectContentTypeToInstance)            X(61, ViewSelectTransferTypeToInstance) \
    X(62, ViewSelectonSmartphoneToInstance)           X(63, ViewSelfTimerOnBracketToInstance) \
    X(64, ViewSendSelected4IndexFtpToInstance)        X(65, ViewSendSelected4IndexToInstance) \
    X(66, ViewSendSelected4SingleFtpToInstance)       X(67, ViewSendSelected4SingleToInstance) \
    X(68, ViewSendToComputerToInstance)               X(69, ViewSendToSmartphoneToInstance) \
    X(70, ViewTcPresetToInstance)                     X(71, ViewTcUbResetToInstance) \
    X(72, ViewUbPresetToInstance)                     X(73, ViewUpdateRootCertificateToInstance) \
    X(74, ViewViewOnTVForConnectToInstance)           X(75, ViewViewOnTVForSinglePbToInstance) \
    X(76, ViewViewOnTVForSlideShowSettingToInstance)  X(77, ViewViewOnTVForSlideShowToInstance) \
    X(78, ViewWiredIpAddressSettingsToInstance)       X(79, ViewWlanTestToInstance) \
    X(80, ViewWpsMultiApToInstance)                   X(81, ViewZoomSpeedToInstance) \
    X(82, ViewmotionAdjustmentToInstance)

static void            *g_v4_orig_handle = NULL;
static v4_trigger_fn_t  g_v4_boot_fn     = NULL;
static v4_factory_fn_t  g_v4_orig_fns[V4_SYMBOL_COUNT];
static int              g_v4_init_state  = 0; /* 0:未初始化, 1:初始化中, 2:就绪 */
static unsigned         g_v4_c1_idx      = V4_DEFAULT_C1_IDX;
static int              g_v4_launched    = 0;
static int              g_v4_stay_g4     = 0;

static void astra_v4_touch_file(const char *path)
{
    int fd = open(path, O_WRONLY | O_CREAT | O_TRUNC, 0644);
    if (fd >= 0) close(fd);
}

static void astra_v4_log(const char *tag, const char *detail, int val)
{
    (void)mkdir(V4_RAMLIVE_DIR, 0755);
    char buf[256];
    int n = snprintf(buf, sizeof(buf), "[v4_shim pid=%d] %s: %s (%d)\n",
                     (int)getpid(), tag, detail ? detail : "ok", val);
    if (n <= 0) return;
    if ((size_t)n >= sizeof(buf)) n = (int)(sizeof(buf) - 1u);
    int fd = open(V4_SHIM_LOG_PATH, O_WRONLY | O_CREAT | O_APPEND, 0644);
    if (fd >= 0) {
        ssize_t wr = write(fd, buf, (size_t)n);
        (void)wr;
        close(fd);
    }
}

static unsigned astra_v4_load_c1_idx(void)
{
    int fd = open(V4_C1_IDX_CFG_PATH, O_RDONLY);
    if (fd < 0) return V4_DEFAULT_C1_IDX;
    char buf[32];
    ssize_t n = read(fd, buf, sizeof(buf) - 1u);
    close(fd);
    if (n <= 0) return V4_DEFAULT_C1_IDX;
    buf[n] = '\0';
    unsigned i = 0u, val = 0u, digits = 0u;
    while (buf[i] == ' ' || buf[i] == '\t' || buf[i] == '\r' || buf[i] == '\n') i++;
    while (buf[i] >= '0' && buf[i] <= '9' && digits < 3u) {
        val = val * 10u + (unsigned)(buf[i] - '0');
        i++;
        digits++;
    }
    if (digits == 0u || val >= V4_SYMBOL_COUNT || val == V4_FN_MENU_IDX) {
        return V4_DEFAULT_C1_IDX;
    }
    return val;
}

static void astra_v4_session_init_once(void)
{
    if (__atomic_load_n(&g_v4_init_state, __ATOMIC_ACQUIRE) == 2) return;
    int expected = 0;
    if (__atomic_compare_exchange_n(&g_v4_init_state, &expected, 1, 0,
                                    __ATOMIC_ACQ_REL, __ATOMIC_ACQUIRE)) {
        void *pin = dlopen(V4_SELF_PATH, RTLD_LAZY | RTLD_NODELETE);
        if (!pin) (void)dlopen(V4_SELF_PATH, RTLD_LAZY);
        if (access(V4_TMPFS_S4_PATH, F_OK) != 0 && access(V4_TMPFS_C1_PATH, F_OK) != 0) {
            (void)unlink(V4_STAY_G4_PATH);
            (void)unlink(V4_INTERCEPT_PATH);
            (void)unlink(V4_SHIM_LOG_PATH);
        }
        g_v4_c1_idx = astra_v4_load_c1_idx();
        astra_v4_log("SESSION_INIT", "v4_pinned_split_ready", (int)g_v4_c1_idx);
        __atomic_store_n(&g_v4_init_state, 2, __ATOMIC_RELEASE);
        return;
    }
    while (__atomic_load_n(&g_v4_init_state, __ATOMIC_ACQUIRE) != 2) {
        usleep(1000);
    }
}

static v4_factory_fn_t astra_v4_resolve_orig(unsigned idx, const char *sym, uintptr_t self_addr)
{
    v4_factory_fn_t fn = __atomic_load_n(&g_v4_orig_fns[idx], __ATOMIC_ACQUIRE);
    if (fn) return fn;
    void *h = __atomic_load_n(&g_v4_orig_handle, __ATOMIC_ACQUIRE);
    if (!h) {
        dlerror();
        h = dlopen(V4_ORIG_PATH, RTLD_LAZY | RTLD_LOCAL);
        if (!h) h = dlopen(V4_BACKUP_FALLBACK, RTLD_LAZY | RTLD_LOCAL);
        if (h) {
            __atomic_store_n(&g_v4_orig_handle, h, __ATOMIC_RELEASE);
            astra_v4_log("ORIG_OK", V4_ORIG_PATH, 1);
        } else {
            astra_v4_log("ORIG_ERR", dlerror(), -1);
            return NULL;
        }
    }
    fn = (v4_factory_fn_t)dlsym(h, sym);
    if (!fn || (uintptr_t)fn == self_addr) {
        void *hb = dlopen(V4_BACKUP_FALLBACK, RTLD_LAZY | RTLD_LOCAL);
        if (hb && hb != h) {
            __atomic_store_n(&g_v4_orig_handle, hb, __ATOMIC_RELEASE);
            fn = (v4_factory_fn_t)dlsym(hb, sym);
        }
    }
    if (!fn || (uintptr_t)fn == self_addr) {
        astra_v4_log("ORIG_LOOP_GUARD", sym, -2);
        return NULL;
    }
    __atomic_store_n(&g_v4_orig_fns[idx], fn, __ATOMIC_RELEASE);
    return fn;
}

static int astra_v4_try_c1_trigger(void)
{
    if (__atomic_load_n(&g_v4_stay_g4, __ATOMIC_ACQUIRE) ||
        access(V4_TMPFS_S4_PATH, F_OK) == 0 ||
        access(V4_STAY_G4_PATH, F_OK) == 0) {
        __atomic_store_n(&g_v4_stay_g4, 1, __ATOMIC_RELEASE);
        astra_v4_touch_file(V4_TMPFS_S4_PATH);
        return 0;
    }
    if (__atomic_load_n(&g_v4_launched, __ATOMIC_ACQUIRE) ||
        access(V4_TMPFS_C1_PATH, F_OK) == 0) {
        return 1;
    }
    if (access(V4_BOOTER_PATH, R_OK) != 0) {
        astra_v4_log("BOOT_MISS", V4_BOOTER_PATH, -2);
        return 0;
    }
    (void)mkdir(V4_RAMLIVE_DIR, 0755);
    int fd = open(V4_STAGE_PATH ".tmp", O_WRONLY | O_CREAT | O_TRUNC, 0644);
    if (fd >= 0) {
        ssize_t wr = write(fd, "4\n", 2u);
        (void)wr;
        close(fd);
        (void)rename(V4_STAGE_PATH ".tmp", V4_STAGE_PATH);
    }
    v4_trigger_fn_t fn_trig = __atomic_load_n(&g_v4_boot_fn, __ATOMIC_ACQUIRE);
    if (!fn_trig) {
        dlerror();
        void *hb = dlopen(V4_BOOTER_PATH, RTLD_LAZY | RTLD_LOCAL);
        if (!hb) {
            astra_v4_log("BOOT_DL_ERR", dlerror(), -3);
            return 0;
        }
        dlerror();
        fn_trig = (v4_trigger_fn_t)dlsym(hb, "astra_ramlive_trigger");
        if (!fn_trig) {
            astra_v4_log("BOOT_SYM_ERR", dlerror(), -4);
            return 0;
        }
        __atomic_store_n(&g_v4_boot_fn, fn_trig, __ATOMIC_RELEASE);
    }
    int rc = fn_trig();
    astra_v4_log("C1_TRIG", "astra_ramlive_trigger", rc);
    if (rc == 0) {
        __atomic_store_n(&g_v4_launched, 1, __ATOMIC_RELEASE);
        astra_v4_touch_file(V4_TMPFS_C1_PATH);
        return 1;
    }
    (void)unlink(V4_INTERCEPT_PATH);
    if (access(V4_STAY_G4_PATH, F_OK) == 0) {
        __atomic_store_n(&g_v4_stay_g4, 1, __ATOMIC_RELEASE);
        astra_v4_touch_file(V4_TMPFS_S4_PATH);
    }
    return 0;
}

static void *astra_v4_dispatch(unsigned idx, const char *sym, uintptr_t self_addr,
                               void *a0, void *a1, void *a2, void *a3)
{
    astra_v4_session_init_once();
    if (idx != V4_FN_MENU_IDX && idx == g_v4_c1_idx) {
        if (astra_v4_try_c1_trigger() || access(V4_INTERCEPT_PATH, F_OK) == 0) {
            return NULL;
        }
    }
    v4_factory_fn_t fn = astra_v4_resolve_orig(idx, sym, self_addr);
    return fn ? fn(a0, a1, a2, a3) : NULL;
}

#define V4_DEFINE_STUB(idx, sym) \
    __attribute__((visibility("default"))) \
    void *sym(void *a0, void *a1, void *a2, void *a3) \
    { \
        return astra_v4_dispatch((idx), #sym, (uintptr_t)&sym, a0, a1, a2, a3); \
    }

V4_EXPORT_LIST(V4_DEFINE_STUB)
