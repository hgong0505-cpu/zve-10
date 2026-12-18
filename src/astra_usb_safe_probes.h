#ifndef ASTRA_USB_SAFE_PROBES_H
#define ASTRA_USB_SAFE_PROBES_H

/*
 * 这段代码证明什么：
 *   提供防砖门禁专用的只读硬件/资产探测与 Fail-Closed 持久化原语（从 astra_usb_safe_gate.h 拆出以保持单文件 <=300 行）：
 *   1. 原子写整并回读校验 astra_safe_write_int_checked；
 *   2. 离线救援探测：SD 卡 ASTRA_OFF（Linux VFS + 宿主 libInfraFsys PrFILE 盘符）与物理救援键（MENU/PLAY/DELETE 优先 GetPhyKeyStatus）；
 *   3. 双通道 USB 探测（Linux sysfs/UDC 精确状态匹配 + libUsbControl::GetJackStatus）与 ELF32 ARM 头校验。
 */

#include <dirent.h>
#include <dlfcn.h>
#include <errno.h>
#include <fcntl.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/stat.h>
#include <unistd.h>

#ifdef ZVE10_USB_SAFE_EXTERNAL

/* Fail-Closed 原子写整并回读校验：临时文件 -> fsync -> rename -> fsync(dir) -> readback */
static int astra_safe_write_int_checked(const char *path, int val)
{
    char tmp[160];
    snprintf(tmp, sizeof(tmp), "%s.tmp", path);
    char b[24];
    int n = snprintf(b, sizeof(b), "%d\n", val);
    int fd = open(tmp, O_WRONLY | O_CREAT | O_TRUNC, 0644);
    if (fd < 0) return -1;
    ssize_t w = write(fd, b, (size_t)n);
    int fs = (w == n) ? fsync(fd) : -1;
    close(fd);
    if (w != n || fs != 0 || rename(tmp, path) != 0) {
        (void)unlink(tmp);
        return -1;
    }
    int dfd = open(STATE_DIR, O_RDONLY | O_DIRECTORY);
    if (dfd >= 0) { (void)fsync(dfd); close(dfd); }
    sync();
    return (read_int(path, val ^ 0x55aa) == val) ? 0 : -1;
}

static void astra_safe_mark_tripped(const char *reason)
{
    int fd = open(ASTRA_TRIPPED_PATH, O_WRONLY | O_CREAT | O_TRUNC, 0644);
    if (fd >= 0) {
        char buf[160];
        int n = snprintf(buf, sizeof(buf), "%s\n", reason ? reason : "tripped");
        if (n > 0) (void)write(fd, buf, (size_t)n);
        (void)fsync(fd);
        close(fd);
    }
    sync();
}

/* 门禁 1a 辅助：多路径检测 SD 卡离线救援开关 ASTRA_OFF（Linux VFS + 真机私有 libInfraFsys PrFILE 盘符） */
static int astra_safe_sd_off_present(void)
{
    static const char *const paths[] = {
        "/mnt/sd/ASTRA_OFF", "/mnt/sdcard/ASTRA_OFF",
        "/media/sd/ASTRA_OFF", "/media/sdcard/ASTRA_OFF",
    };
    for (unsigned i = 0; i < (unsigned)(sizeof(paths) / sizeof(paths[0])); i++) {
        if (access(paths[i], F_OK) == 0) return 1;
    }
    /*
     * 判据（这段代码证明什么）：
     *   实机 / 为只读 ext2 ro 且 SD 卡由宿主 libInfraFsys.so (PrFILE) 挂载为盘符 A:\ 等；
     *   仅在宿主已加载 libInfraFsys.so 且 Fsys_GetMountDrives() 报告已挂载盘符时探测 <DRV>:\ASTRA_OFF。
     */
    void *hFsys = dlopen(G4_HOST_LIBDIR "libInfraFsys.so", RTLD_NOLOAD | RTLD_LAZY);
    if (!hFsys) hFsys = dlopen("libInfraFsys.so", RTLD_NOLOAD | RTLD_LAZY);
    if (hFsys) {
        typedef uint32_t (*fsys_drives_fn_t)(void);
        typedef int (*fsys_stat_fn_t)(const char *path, void *out_stat);
        fsys_drives_fn_t fn_drives = (fsys_drives_fn_t)dlsym(hFsys, "Fsys_GetMountDrives");
        fsys_stat_fn_t   fn_stat   = (fsys_stat_fn_t)dlsym(hFsys, "Fsys_Stat");
        if (fn_drives && fn_stat) {
            uint32_t mask = fn_drives();
            for (unsigned i = 0; i < 26u && mask != 0u; i++) {
                if ((mask & (1u << i)) == 0u) continue;
                char drv = (char)('A' + i);
                char p1[32], p2[32];
                uint8_t st_buf[128];
                snprintf(p1, sizeof(p1), "%c:\\ASTRA_OFF", drv);
                snprintf(p2, sizeof(p2), "%c:/ASTRA_OFF", drv);
                memset(st_buf, 0, sizeof(st_buf));
                if (fn_stat(p1, st_buf) == 0 || fn_stat(p2, st_buf) == 0) {
                    logf_("SAFE_GATE[SD_PRFILE]: 检测到 PrFILE 离线开关 %c:\\ASTRA_OFF", drv);
                    return 1;
                }
            }
        }
    }
    return 0;
}

/* 门禁 1b：纯机身免工具逃生——开机按住 MENU/PLAY/DELETE 任一键（优先硬件直查 GetPhyKeyStatus，回退 GetEventStatus） */
static int astra_safe_probe_rescue_key(const char **out_name)
{
    void *h = dlopen(G4_HOST_LIBDIR "libObj.so", RTLD_NOLOAD | RTLD_LAZY);
    if (!h) return 0;
    typedef void *(*get_inst_fn_t)(void);
    typedef int (*get_phy_fn_t)(void *, int, void *);
    typedef int (*get_ev_st_fn_t)(void *, int, int, void *);
    get_inst_fn_t fn_inst = (get_inst_fn_t)dlsym(h, "_ZN10InfraInput11GetInstanceEv");
    if (!fn_inst) return 0;
    void *pIn = fn_inst();
    if ((uintptr_t)pIn <= 0x10000u) return 0;

    static const struct { uint32_t code; const char *name; } keys[] = {
        { 0x01abu, "MENU" }, { 0x01f7u, "PLAY" }, { 0x01f8u, "DELETE" },
    };
    /*
     * 判据（这段代码证明什么）：
     *   2026060501 libObj.so @ 0x8c199c 反汇编与实机 /proc/udm/input 实证：
     *   GetPhyKeyStatus(this, key_code, out16) 不依赖 cb_id=0 回调注册，直查硬件键态并返回 out16[2]
     *   (按下=1，错误哨兵=0x7ffffffe/0x7fffffff)；在 Application_System_Init 早期也可生效。
     */
    get_phy_fn_t fn_phy = (get_phy_fn_t)dlsym(h, "_ZN10InfraInput15GetPhyKeyStatusEiP21_InfraInputPhyKeyData");
    if (fn_phy) {
        for (unsigned i = 0; i < (unsigned)(sizeof(keys) / sizeof(keys[0])); i++) {
            uint32_t phy[4] = {0};
            int rc = fn_phy(pIn, (int)keys[i].code, phy);
            if (rc == 1 && phy[2] == 1u) {
                logf_("SAFE_GATE[PHY_KEY]: GetPhyKeyStatus(0x%x=%s) -> pressed", keys[i].code, keys[i].name);
                if (out_name) *out_name = keys[i].name;
                return 1;
            }
        }
    }
    get_ev_st_fn_t fn_get = (get_ev_st_fn_t)dlsym(h, "_ZN10InfraInput14GetEventStatusEiiP16_InfraInputEvent");
    if (fn_get) {
        for (unsigned i = 0; i < (unsigned)(sizeof(keys) / sizeof(keys[0])); i++) {
            uint32_t ev[6] = {0};
            int rc = fn_get(pIn, 0, (int)keys[i].code, ev);
            if (rc == 1 && ev[0] == keys[i].code && ev[2] == 1u) {
                if (out_name) *out_name = keys[i].name;
                return 1;
            }
        }
    }
    return 0;
}

/* 精确判定 sysfs/UDC USB 状态：严格排除 "not attached" 子串误报，并覆盖早期枚举态 default/addressed/suspended */
static int astra_safe_udc_state_attached(const char *raw)
{
    if (!raw) return 0;
    while (*raw == ' ' || *raw == '\t') raw++;
    char tok[32];
    size_t len = 0;
    while (raw[len] && raw[len] != '\r' && raw[len] != '\n' && len + 1u < sizeof(tok)) {
        tok[len] = raw[len];
        len++;
    }
    while (len > 0u && (tok[len - 1u] == ' ' || tok[len - 1u] == '\t')) len--;
    tok[len] = '\0';
    if (strcmp(tok, "not attached") == 0 || strcmp(tok, "DISCONNECTED") == 0 || strcmp(tok, "0") == 0) {
        return 0;
    }
    return (strcmp(tok, "configured") == 0 || strcmp(tok, "CONFIGURED") == 0 ||
            strcmp(tok, "attached") == 0 || strcmp(tok, "ATTACHED") == 0 ||
            strcmp(tok, "powered") == 0 || strcmp(tok, "default") == 0 ||
            strcmp(tok, "addressed") == 0 || strcmp(tok, "suspended") == 0 ||
            strcmp(tok, "1") == 0) ? 1 : 0;
}

/* 门禁 2 辅助：Linux sysfs USB/VBUS 状态兜底探测 */
static int astra_safe_probe_usb_sysfs(void)
{
    static const char *const files[] = {
        "/sys/class/android_usb/android0/state",
        "/sys/class/udc/musb-hdrc/state",
        "/sys/class/power_supply/usb/online",
        "/sys/class/power_supply/USB/online",
    };
    for (unsigned i = 0; i < (unsigned)(sizeof(files) / sizeof(files[0])); i++) {
        int fd = open(files[i], O_RDONLY);
        if (fd < 0) continue;
        char b[32] = {0};
        ssize_t n = read(fd, b, sizeof(b) - 1u);
        close(fd);
        if (n > 0 && astra_safe_udc_state_attached(b)) {
            logf_("SAFE_GATE[USB_SYSFS]: %s='%s' -> 判定 USB 已接入", files[i], b);
            return 1;
        }
    }
    DIR *d = opendir("/sys/class/udc");
    if (d) {
        struct dirent *de;
        while ((de = readdir(d)) != NULL) {
            if (de->d_name[0] == '.') continue;
            char p[128], b[32] = {0};
            snprintf(p, sizeof(p), "/sys/class/udc/%s/state", de->d_name);
            int fd = open(p, O_RDONLY);
            if (fd >= 0) {
                ssize_t n = read(fd, b, sizeof(b) - 1u);
                close(fd);
                if (n > 0 && astra_safe_udc_state_attached(b)) {
                    closedir(d);
                    logf_("SAFE_GATE[USB_UDC]: %s='%s' -> 判定 USB 已接入", p, b);
                    return 1;
                }
            }
        }
        closedir(d);
    }
    return 0;
}

/* 门禁 2：双通道 USB 插线检测 (sysfs + libUsbControl 前言校验) */
static int astra_safe_probe_usb_jack(void)
{
    if (astra_safe_probe_usb_sysfs()) return 1;
    uintptr_t usb_base = get_module_base_maps("libUsbControl.so");
    if (!usb_base) {
        void *h = dlopen(G4_HOST_LIBDIR "libUsbControl.so", RTLD_NOLOAD | RTLD_LAZY);
        if (h) usb_base = get_module_base_maps("libUsbControl.so");
    }
    if (!usb_base) return 0;

    static const uint8_t sig_get_inst[8] = { 0x13u, 0x48u, 0x98u, 0xb5u, 0x78u, 0x44u, 0x00u, 0xafu };
    static const uint8_t sig_get_jack[8] = { 0xb0u, 0xb5u, 0x82u, 0xb0u, 0x04u, 0x46u, 0x00u, 0xafu };
    if (memcmp((const void *)(usb_base + 0x00011a6cu), sig_get_inst, 8) != 0 ||
        memcmp((const void *)(usb_base + 0x00012900u), sig_get_jack, 8) != 0) {
        return 0;
    }
    /*
     * 判据（这段代码证明什么）：
     *   经本机 2026060501 libUsbControl.so @ 0x12900 反汇编实证：
     *   _ZN10UsbControl13GetJackStatusEj 为 2 参成员函数 (void *this, uint32_t jack_type)，
     *   状态值直接通过 r0 返回（1=USB_JACK 读 [this+0xd0]，3=CHARGER 读 [this+0xd4]），无第 3 个输出指针参数。
     */
    typedef void *(*usb_get_inst_fn_t)(void);
    typedef int   (*usb_get_jack_fn_t)(void *self, uint32_t jack_type);
    void *ctrl = ((usb_get_inst_fn_t)(usb_base + 0x00011a6du))();
    if (!ctrl) return 0;
    int st_usb = ((usb_get_jack_fn_t)(usb_base + 0x00012901u))(ctrl, 1u);
    int st_chg = ((usb_get_jack_fn_t)(usb_base + 0x00012901u))(ctrl, 3u);
    logf_("SAFE_GATE[USB]: GetJackStatus(usb=1)->%d (chg=3)->%d", st_usb, st_chg);
    return (st_usb != 0 || st_chg != 0) ? 1 : 0;
}

static int astra_safe_check_arm32_elf(const char *path, off_t min_size)
{
    struct stat st;
    if (stat(path, &st) != 0 || st.st_size < min_size) return 0;
    int fd = open(path, O_RDONLY);
    if (fd < 0) return 0;
    uint8_t hdr[20] = {0};
    ssize_t n = read(fd, hdr, sizeof(hdr));
    close(fd);
    if (n < 20) return 0;
    uint16_t em = (uint16_t)hdr[18] | ((uint16_t)hdr[19] << 8);
    return (hdr[0] == 0x7fu && hdr[1] == 'E' && hdr[2] == 'L' && hdr[3] == 'F' &&
            hdr[4] == 1u && em == 40u) ? 1 : 0;
}

#endif /* ZVE10_USB_SAFE_EXTERNAL */

#endif /* ASTRA_USB_SAFE_PROBES_H */
