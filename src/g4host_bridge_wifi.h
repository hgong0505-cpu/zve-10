#ifndef G4HOST_BRIDGE_WIFI_H
#define G4HOST_BRIDGE_WIFI_H

/*
 * 模块 7：Wi-Fi 跨代桥接层 (修复 libObjShim.so 对 GOConnectionManager 关键接口返回 0/NULL 的空桩缺陷)
 *
 * 判据（这段代码证明什么）：
 *   经 appFw.so (.rel.plt)、Gen4 libGOConnectionManager.so (0xa41a / 0xa610) 与 libNetCommon.so (0x144bd) 反汇编实证：
 *   1. GOConnectionManager::GetMacAddress(char *buf, uint32_t len) 返回 bool (1=成功, 0=失败)；
 *      libObjShim.so 原空桩恒返 0 导致上层在无线初始化阶段判定取 MAC 失败。
 *   2. GOConnectionManager::GetBSSID() 返回 const char *；libObjShim.so 原空桩恒返 NULL。
 *   3. 在 p2p0/wlan0 尚未拉起前，四代原生通过 NetCommonLibrary_::DeviceDescUtil::GetMacAddressWifiStr
 *      或出厂只读 Backup ID 0x00a50000 (6B) 获取真实无线 MAC；本模块补齐该多级只读回退链。
 */

#include <dlfcn.h>
#include <fcntl.h>
#include <stdint.h>
#include <stdio.h>
#include <string.h>
#include <sys/ioctl.h>
#include <sys/socket.h>
#include <unistd.h>
#include <net/if.h>

#ifdef __cplusplus
extern "C" {
#endif

#define G4WIFI_APPFW_GOT_GET_MAC    0x0377ac88u
#define G4WIFI_APPFW_GOT_GET_BSSID  0x0377ae48u

static char g4wifi_cached_mac[24] = "";

static int g4wifi_valid_mac_str(const char *s)
{
    if (!s || strlen(s) < 17u) return 0;
    if (strcmp(s, "00:00:00:00:00:00") == 0) return 0;
    return (s[2] == ':' && s[5] == ':' && s[8] == ':' && s[11] == ':' && s[14] == ':') ? 1 : 0;
}

static int g4wifi_read_sysfs_mac(const char *ifname, char *out, size_t cap)
{
    char path[96];
    snprintf(path, sizeof(path), "/sys/class/net/%s/address", ifname);
    int fd = open(path, O_RDONLY);
    if (fd < 0) return 0;
    char tmp[32] = {0};
    ssize_t n = read(fd, tmp, sizeof(tmp) - 1u);
    close(fd);
    if (n < 17) return 0;
    while (n > 0 && (tmp[n - 1] == '\n' || tmp[n - 1] == '\r' || tmp[n - 1] == ' ')) {
        tmp[--n] = '\0';
    }
    if (!g4wifi_valid_mac_str(tmp)) return 0;
    snprintf(out, cap, "%s", tmp);
    return 1;
}

static int g4wifi_read_ioctl_mac(const char *ifname, char *out, size_t cap)
{
    int s = socket(AF_INET, SOCK_DGRAM, 0);
    if (s < 0) return 0;
    struct ifreq ifr;
    memset(&ifr, 0, sizeof(ifr));
    snprintf(ifr.ifr_name, sizeof(ifr.ifr_name), "%s", ifname);
    int ok = 0;
    if (ioctl(s, SIOCGIFHWADDR, &ifr) == 0) {
        const uint8_t *m = (const uint8_t *)ifr.ifr_hwaddr.sa_data;
        if ((m[0] | m[1] | m[2] | m[3] | m[4] | m[5]) != 0u) {
            snprintf(out, cap, "%02x:%02x:%02x:%02x:%02x:%02x",
                     m[0], m[1], m[2], m[3], m[4], m[5]);
            ok = 1;
        }
    }
    close(s);
    return ok;
}

static int g4wifi_read_factory_mac(char *out, size_t cap)
{
    typedef int (*get_wifi_mac_str_fn_t)(char *buf, uint32_t len);
    typedef int (*backup_read_2_fn_t)(uint32_t id, void *buf);

    void *h_nc = dlopen("libNetCommon.so", RTLD_NOLOAD | RTLD_LAZY);
    if (!h_nc) h_nc = dlopen("/usr/lib/libNetCommon.so", RTLD_LAZY | RTLD_GLOBAL);
    if (h_nc) {
        get_wifi_mac_str_fn_t fn = (get_wifi_mac_str_fn_t)dlsym(
            h_nc, "_ZN17NetCommonLibrary_14DeviceDescUtil20GetMacAddressWifiStrEPcj");
        if (fn) {
            char tmp[32] = {0};
            if (fn(tmp, (uint32_t)sizeof(tmp)) == 0 && g4wifi_valid_mac_str(tmp)) {
                snprintf(out, cap, "%s", tmp);
                return 1;
            }
        }
    }

    backup_read_2_fn_t bk_read = (backup_read_2_fn_t)dlsym(RTLD_DEFAULT, "Backup_read");
    if (bk_read) {
        uint8_t m[8] = {0};
        if (bk_read(0x00a50000u, m) >= 6 &&
            (m[0] | m[1] | m[2] | m[3] | m[4] | m[5]) != 0u) {
            snprintf(out, cap, "%02x:%02x:%02x:%02x:%02x:%02x",
                     m[0], m[1], m[2], m[3], m[4], m[5]);
            return 1;
        }
    }
    return 0;
}

static int g4wifi_resolve_mac(char *out, size_t cap)
{
    static const char *const ifaces[] = { "p2p0", "wlan0", "wl0", "ra0", "eth0" };
    for (unsigned i = 0; i < sizeof(ifaces) / sizeof(ifaces[0]); i++) {
        if (g4wifi_read_sysfs_mac(ifaces[i], out, cap) ||
            g4wifi_read_ioctl_mac(ifaces[i], out, cap)) {
            return 1;
        }
    }
    void *h_wlan = dlopen("libWlanControlCommon.so", RTLD_NOLOAD | RTLD_LAZY);
    if (h_wlan) {
        const uint8_t *sym_mac = (const uint8_t *)dlsym(h_wlan, "mac_addr");
        if (sym_mac && (sym_mac[0] | sym_mac[1] | sym_mac[2] | sym_mac[3] | sym_mac[4] | sym_mac[5]) != 0u) {
            snprintf(out, cap, "%02x:%02x:%02x:%02x:%02x:%02x",
                     sym_mac[0], sym_mac[1], sym_mac[2], sym_mac[3], sym_mac[4], sym_mac[5]);
            return 1;
        }
    }
    return g4wifi_read_factory_mac(out, cap);
}

static int g4wifi_hook_gcm_get_mac(void *self, char *out_buf, uint32_t buf_len)
{
    (void)self;
    if (!out_buf || buf_len == 0u) return 0;
    char mac[24] = {0};
    if (!g4wifi_resolve_mac(mac, sizeof(mac))) {
        if (g4wifi_cached_mac[0] != '\0') {
            snprintf(mac, sizeof(mac), "%s", g4wifi_cached_mac);
        } else {
            out_buf[0] = '\0';
            logf_("[G4WIFI] GOConnectionManager::GetMacAddress 未探测到无线接口或出厂 MAC");
            return 0;
        }
    } else {
        snprintf(g4wifi_cached_mac, sizeof(g4wifi_cached_mac), "%s", mac);
    }
    snprintf(out_buf, (size_t)buf_len, "%s", mac);
    logf_("[G4WIFI] GOConnectionManager::GetMacAddress -> '%s' (true)", out_buf);
    return 1;
}

static const char *g4wifi_hook_gcm_get_bssid(void *self)
{
    (void)self;
    if (g4wifi_cached_mac[0] == '\0') {
        (void)g4wifi_resolve_mac(g4wifi_cached_mac, sizeof(g4wifi_cached_mac));
    }
    return g4wifi_cached_mac;
}

static inline void init_bridge_wifi(uintptr_t app_base)
{
    if (!app_base) return;
    hook_got_slot(app_base, G4WIFI_APPFW_GOT_GET_MAC, (void *)g4wifi_hook_gcm_get_mac,
                  "appFw.so GOT[GOConnectionManager::GetMacAddress]");
    hook_got_slot(app_base, G4WIFI_APPFW_GOT_GET_BSSID, (void *)g4wifi_hook_gcm_get_bssid,
                  "appFw.so GOT[GOConnectionManager::GetBSSID]");
    logf_("[G4WIFI] Wi-Fi GOConnectionManager GetMacAddress/GetBSSID 桥接钩子已就绪");
}

#ifdef __cplusplus
}
#endif

#endif /* G4HOST_BRIDGE_WIFI_H */
