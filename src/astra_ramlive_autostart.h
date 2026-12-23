#ifndef ASTRA_RAMLIVE_AUTOSTART_H
#define ASTRA_RAMLIVE_AUTOSTART_H

/*
 * astra_ramlive_autostart.h —— ZV-E10 WBI1 零冲突机内固化自启动六重防砖门禁与健康清零器
 *
 * 判据（这段代码证明什么）：
 *   1. 状态持久化全部落于独立 /log/astra_state 分区（0 字节触碰 /setting 标定分区与 WBI1 引导头）；
 *   2. 在触碰任何 MWF COW、MS_BIND 或五代库装载前执行同步六重 Fail-Closed 门禁：
 *      - 会话锁 (/tmp/astra_ramlive/stay_g4) 与持久化禁用锁 (/log/astra_state/disable)；
 *      - SD 卡离线开关 ASTRA_OFF / ASTRA_RESET（同时覆盖 POSIX 路径与宿主 libInfraFsys PrFILE 盘符）；
 *      - 物理按键硬件直查 GetPhyKeyStatus：单按 MENU/PLAY/DELETE + C1 锁定本轮留四代；
 *        同时按住 PLAY+DELETE + C1 免电脑一键清零意外熔断计数器 fail_v2；
 *      - UDC Host 数据枚举检测：插电脑 USB 自动留四代维护，纯充电宝供电不误拦外拍；
 *      - 五代资产预检 + fail_v2 (<2) 原子递增回读校验，并在五代真实出帧满 20s 后自动清零。
 */
#ifdef ZVE10_RAMLIVE

#ifndef AUTO_STATE_DIR
#define AUTO_STATE_DIR         "/log/astra_state"
#endif
#define AUTO_FAILCNT_PATH      AUTO_STATE_DIR "/fail_v2"
#define AUTO_DISABLE_PATH      AUTO_STATE_DIR "/disable"
#define AUTO_ALLOW_USB_PATH    AUTO_STATE_DIR "/allow_usb_boot"
#define AUTO_TRIPPED_PATH      AUTO_STATE_DIR "/tripped_reason"
#ifndef AUTO_RAMLIVE_BASE
#define AUTO_RAMLIVE_BASE      "/tmp/astra_ramlive"
#endif
#define RAMLIVE_STAY_G4_PATH   AUTO_RAMLIVE_BASE "/stay_g4"
#define RAMLIVE_INTERCEPT_PATH AUTO_RAMLIVE_BASE "/intercept_view"
#define AUTO_MAX_FAIL          2

static int rl_autostart_write_int_checked(const char *path, int val)
{
    (void)mkdir(AUTO_STATE_DIR, 0755);
    char tmp[160], b[24];
    snprintf(tmp, sizeof(tmp), "%s.tmp", path);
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
    int dfd = open(AUTO_STATE_DIR, O_RDONLY | O_DIRECTORY);
    if (dfd >= 0) { (void)fsync(dfd); close(dfd); }
    return (read_int(path, val ^ 0x55aa) == val) ? 0 : -1;
}

static void rl_autostart_touch_flag(const char *path, const char *msg)
{
    int fd = open(path, O_WRONLY | O_CREAT | O_TRUNC, 0644);
    if (fd >= 0) {
        if (msg && msg[0]) { ssize_t wr = write(fd, msg, strlen(msg)); (void)wr; }
        close(fd);
    }
}

static int rl_autostart_sd_file_present(const char *fname)
{
    static const char *const prefixes[4] = { "/mnt/sd", "/mnt/sdcard", "/media/sd", "/media/sdcard" };
    char p[128];
    for (unsigned i = 0; i < 4u; i++) {
        snprintf(p, sizeof(p), "%s/%s", prefixes[i], fname);
        if (access(p, F_OK) == 0) return 1;
    }
    void *hFsys = dlopen(G4_LIBDIR "libInfraFsys.so", RTLD_NOLOAD | RTLD_LAZY);
    if (!hFsys) hFsys = dlopen("libInfraFsys.so", RTLD_NOLOAD | RTLD_LAZY);
    if (hFsys) {
        typedef uint32_t (*fsys_drives_fn_t)(void);
        typedef int (*fsys_stat_fn_t)(const char *, void *);
        fsys_drives_fn_t fn_drives = (fsys_drives_fn_t)dlsym(hFsys, "Fsys_GetMountDrives");
        fsys_stat_fn_t   fn_stat   = (fsys_stat_fn_t)dlsym(hFsys, "Fsys_Stat");
        if (fn_drives && fn_stat) {
            uint32_t mask = fn_drives();
            uint8_t st_buf[128];
            for (unsigned i = 0; i < 26u && mask != 0u; i++) {
                if ((mask & (1u << i)) == 0u) continue;
                char p1[48], p2[48];
                snprintf(p1, sizeof(p1), "%c:\\%s", (char)('A' + i), fname);
                snprintf(p2, sizeof(p2), "%c:/%s", (char)('A' + i), fname);
                memset(st_buf, 0, sizeof(st_buf));
                if (fn_stat(p1, st_buf) == 0 || fn_stat(p2, st_buf) == 0) return 1;
            }
        }
    }
    return 0;
}

static void rl_autostart_probe_keys(const char **out_rescue, int *out_reset_fuse)
{
    *out_rescue = NULL;
    *out_reset_fuse = 0;
    void *h = dlopen(G4_LIBDIR "libObj.so", RTLD_NOLOAD | RTLD_LAZY);
    if (!h) return;
    typedef void *(*get_inst_fn_t)(void);
    typedef int (*get_phy_fn_t)(void *, int, void *);
    typedef int (*get_ev_st_fn_t)(void *, int, int, void *);
    get_inst_fn_t fn_inst = (get_inst_fn_t)dlsym(h, "_ZN10InfraInput11GetInstanceEv");
    if (!fn_inst) return;
    void *pIn = fn_inst();
    if ((uintptr_t)pIn <= 0x10000u) return;

    static const uint32_t codes[3] = { 0x01abu, 0x01f7u, 0x01f8u }; /* MENU, PLAY, DELETE */
    static const char *const names[3] = { "MENU", "PLAY", "DELETE" };
    int pressed[3] = { 0, 0, 0 };

    get_phy_fn_t fn_phy = (get_phy_fn_t)dlsym(h, "_ZN10InfraInput15GetPhyKeyStatusEiP21_InfraInputPhyKeyData");
    get_ev_st_fn_t fn_ev = (get_ev_st_fn_t)dlsym(h, "_ZN10InfraInput14GetEventStatusEiiP16_InfraInputEvent");
    for (unsigned i = 0; i < 3u; i++) {
        if (fn_phy) {
            uint32_t phy[4] = {0};
            if (fn_phy(pIn, (int)codes[i], phy) == 1 && phy[2] == 1u) pressed[i] = 1;
        }
        if (!pressed[i] && fn_ev) {
            uint32_t ev[6] = {0};
            if (fn_ev(pIn, 0, (int)codes[i], ev) == 1 && ev[0] == codes[i] && ev[2] == 1u) pressed[i] = 1;
        }
    }
    if (!pressed[0] && pressed[1] && pressed[2]) {
        *out_reset_fuse = 1;
        return;
    }
    for (unsigned i = 0; i < 3u; i++) {
        if (pressed[i]) {
            *out_rescue = names[i];
            return;
        }
    }
}

static int rl_autostart_udc_attached(const char *raw)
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
    return (strcmp(tok, "configured") == 0 || strcmp(tok, "CONFIGURED") == 0 ||
            strcmp(tok, "addressed") == 0 || strcmp(tok, "default") == 0 ||
            strcmp(tok, "attached") == 0 || strcmp(tok, "ATTACHED") == 0) ? 1 : 0;
}

static int rl_autostart_probe_usb_host(void)
{
    void *hu = dlopen(G4_LIBDIR "libUsbControl.so", RTLD_NOLOAD | RTLD_LAZY);
    if (hu) {
        typedef void *(*usb_inst_fn_t)(void);
        typedef int   (*usb_jack_fn_t)(void *, uint32_t);
        usb_inst_fn_t fn_inst = (usb_inst_fn_t)dlsym(hu, "_ZN10UsbControl11GetInstanceEv");
        usb_jack_fn_t fn_jack = (usb_jack_fn_t)dlsym(hu, "_ZN10UsbControl13GetJackStatusEj");
        void *ctrl = fn_inst ? fn_inst() : NULL;
        if (ctrl && fn_jack && fn_jack(ctrl, 1u) == 0) {
            return 0;
        }
    }
    static const char *const files[2] = {
        "/sys/class/android_usb/android0/state",
        "/sys/class/udc/musb-hdrc/state",
    };
    for (unsigned i = 0; i < 2u; i++) {
        int fd = open(files[i], O_RDONLY);
        if (fd < 0) continue;
        char b[32] = {0};
        ssize_t n = read(fd, b, sizeof(b) - 1u);
        close(fd);
        if (n > 0 && rl_autostart_udc_attached(b)) return 1;
    }
    DIR *d = opendir("/sys/class/udc");
    if (d) {
        struct dirent *de;
        while ((de = readdir(d)) != NULL) {
            if (de->d_name[0] == '.') continue;
            char p[320], b[32] = {0};
            snprintf(p, sizeof(p), "/sys/class/udc/%s/state", de->d_name);
            int fd = open(p, O_RDONLY);
            if (fd >= 0) {
                ssize_t n = read(fd, b, sizeof(b) - 1u);
                close(fd);
                if (n > 0 && rl_autostart_udc_attached(b)) { closedir(d); return 1; }
            }
        }
        closedir(d);
    }
    return 0;
}

static int rl_autostart_gate_allow(char *deny_reason, size_t reason_sz)
{
    if (access(RAMLIVE_STAY_G4_PATH, F_OK) == 0) {
        snprintf(deny_reason, reason_sz, "GATE0_STAY_G4: 本次开机已锁定原厂四代模式");
        return 0;
    }
    const char *rescue_key = NULL;
    int reset_fuse = 0;
    rl_autostart_probe_keys(&rescue_key, &reset_fuse);
    if (rescue_key) {
        rl_autostart_touch_flag(RAMLIVE_STAY_G4_PATH, rescue_key);
        snprintf(deny_reason, reason_sz, "GATE1C_RESCUE_KEY: 检测到按住救援键 %s，本轮锁定原厂四代", rescue_key);
        return 0;
    }
    if (reset_fuse || rl_autostart_sd_file_present("ASTRA_RESET")) {
        (void)rl_autostart_write_int_checked(AUTO_FAILCNT_PATH, 0);
        (void)unlink(AUTO_TRIPPED_PATH);
        (void)unlink(AUTO_STATE_DIR "/g5_backup.bin");
        logf_("RL_AUTO_GATE: 检测到免电脑复位信号 (key_combo=%d)，已清零 fail_v2=0 并清空 H22 菜单记忆", reset_fuse);
    }
    if (access(AUTO_DISABLE_PATH, F_OK) == 0) {
        rl_autostart_touch_flag(RAMLIVE_STAY_G4_PATH, "disable");
        snprintf(deny_reason, reason_sz, "GATE1A_DISABLED: %s 存在", AUTO_DISABLE_PATH);
        return 0;
    }
    if (rl_autostart_sd_file_present("ASTRA_OFF")) {
        rl_autostart_touch_flag(RAMLIVE_STAY_G4_PATH, "sd_off");
        snprintf(deny_reason, reason_sz, "GATE1B_SD_OFF: 检测到 SD 卡 ASTRA_OFF 离线开关");
        return 0;
    }
    if (access(AUTO_ALLOW_USB_PATH, F_OK) != 0 && rl_autostart_probe_usb_host()) {
        snprintf(deny_reason, reason_sz, "GATE2_USB_HOST: 检测到电脑 USB 已连接，保持原厂四代以便维护");
        return 0;
    }
    char asset_err[160] = {0};
    if (!ramlive_verify_assets(asset_err, sizeof(asset_err))) {
        snprintf(deny_reason, reason_sz, "GATE3_ASSETS: %s", asset_err);
        return 0;
    }
    int fails = read_int(AUTO_FAILCNT_PATH, 0);
    if (fails >= AUTO_MAX_FAIL) {
        snprintf(deny_reason, reason_sz, "GATE4_AUTO_FUSE: fail_v2=%d (>=%d)，按住 PLAY+DELETE 按 C1 可免电脑复位",
                 fails, AUTO_MAX_FAIL);
        return 0;
    }
    if (rl_autostart_write_int_checked(AUTO_FAILCNT_PATH, fails + 1) != 0) {
        snprintf(deny_reason, reason_sz, "GATE4B_FS_FAIL: fail_v2 持久化回读校验失败，Fail-Closed 留四代");
        return 0;
    }
    logf_("RL_AUTO_GATE: 六重防砖门禁全通过，fail_v2=%d->%d 已原子落盘", fails, fails + 1);
    return 1;
}

static void rl_autostart_mark_healthy(uint32_t drawfb_cnt)
{
    static volatile int s_cleared = 0;
    if (__atomic_exchange_n(&s_cleared, 1, __ATOMIC_ACQ_REL) != 0) return;
    if (access(AUTO_FAILCNT_PATH, F_OK) == 0 && read_int(AUTO_FAILCNT_PATH, 0) != 0) {
        int rc = rl_autostart_write_int_checked(AUTO_FAILCNT_PATH, 0);
        (void)unlink(AUTO_TRIPPED_PATH);
        logf_("RL_AUTO_HEALTHY: 五代稳定出帧 (%u 帧)，fail_v2 已安全清零 (rc=%d)", drawfb_cnt, rc);
    }
}

#endif /* ZVE10_RAMLIVE */
#endif /* ASTRA_RAMLIVE_AUTOSTART_H */
