#ifndef ASTRA_RAMLIVE_OPS_H
#define ASTRA_RAMLIVE_OPS_H

/*
 * astra_ramlive_ops.h —— 纯内存态热切底层原语（从 astra_ramlive_ctrl.h 拆出以保持单文件 <=300 行）
 *
 * 判据（这段代码证明什么）：
 *   提供零写入 /usr、/setting、WBI1 的 4 项纯内存态原子原语：
 *   1. ramlive_log_mem(): 采集宿主 im.elf 实时 VmSize/VmRSS/Threads 与系统可用物理内存；
 *   2. ramlive_verify_assets(): 校验 /log/astra_g5 全部 6 库 ARM32 ELF 头与 .manifest_ok 尺寸；
 *   3. ramlive_patch_mwf_cow(): 经 8B 前言校验对 libMWF.so+0x2d2ac 执行可逆内存 COW 补丁与清 I-Cache；
 *   4. ramlive_bind_share(): 幂等执行纯内存态 mount(MS_BIND) / umount2(/usr/share/app)。
 */
#ifdef ZVE10_RAMLIVE

#include <sys/mount.h>

#define RAMLIVE_G5_LIBDIR    "/log/astra_g5/lib/"
#define RAMLIVE_G5_SHARE     "/log/astra_g5/share/app"
#define RAMLIVE_MANIFEST     "/log/astra_g5/.manifest_ok"
#define RAMLIVE_MWF_SIG_OFF  0x0002d2a8u
#define RAMLIVE_MWF_PAT_OFF  0x0002d2acu

static volatile int g_ramlive_mwf_patched = 0;
static volatile int g_ramlive_bind_active = 0;

static unsigned long ramlive_parse_kb(const char *line)
{
    const char *p = strchr(line, ':');
    return p ? strtoul(p + 1, NULL, 10) : 0ul;
}

static void ramlive_log_mem(const char *tag)
{
    unsigned long vm = 0, rss = 0, thr = 0, mf = 0, mb = 0, mc = 0;
    FILE *fp = fopen("/proc/self/status", "r");
    if (fp) {
        char line[256];
        while (fgets(line, sizeof(line), fp)) {
            if (strncmp(line, "VmSize:", 7) == 0) vm = ramlive_parse_kb(line);
            else if (strncmp(line, "VmRSS:", 6) == 0) rss = ramlive_parse_kb(line);
            else if (strncmp(line, "Threads:", 8) == 0) thr = ramlive_parse_kb(line);
        }
        fclose(fp);
    }
    fp = fopen("/proc/meminfo", "r");
    if (fp) {
        char line[256];
        while (fgets(line, sizeof(line), fp)) {
            if (strncmp(line, "MemFree:", 8) == 0) mf = ramlive_parse_kb(line);
            else if (strncmp(line, "Buffers:", 8) == 0) mb = ramlive_parse_kb(line);
            else if (strncmp(line, "Cached:", 7) == 0) mc = ramlive_parse_kb(line);
        }
        fclose(fp);
    }
    logf_("RAMLIVE_MEM[%s]: pid=%d VmSize=%lu kB VmRSS=%lu kB Threads=%lu SysAvail=%lu kB",
          tag, (int)getpid(), vm, rss, thr, mf + mb + mc);
}

static int ramlive_check_arm32_elf(const char *path, off_t min_sz)
{
    struct stat st;
    if (stat(path, &st) != 0 || st.st_size < min_sz) return 0;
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

static int ramlive_verify_assets(char *err_buf, size_t err_sz)
{
    static const struct { const char *path; off_t min_sz; } libs[] = {
        { RAMLIVE_G5_LIBDIR "libOb5.so",          3000000 },
        { RAMLIVE_G5_LIBDIR "libmp5.so",          2000000 },
        { RAMLIVE_G5_LIBDIR "libObjShim.so",         4096 },
        { RAMLIVE_G5_LIBDIR "AdjChkConfig.so",      40000 },
        { RAMLIVE_G5_LIBDIR "libappFwBoot_g5.so",    4096 },
        { RAMLIVE_G5_LIBDIR "appFw.so",          50000000 },
    };
    for (unsigned i = 0; i < (unsigned)(sizeof(libs) / sizeof(libs[0])); i++) {
        if (!ramlive_check_arm32_elf(libs[i].path, libs[i].min_sz)) {
            snprintf(err_buf, err_sz, "F_ASSET_ELF:%s", libs[i].path);
            return 0;
        }
    }
    struct stat st;
    if (stat(RAMLIVE_G5_SHARE "/global.xdb", &st) != 0 || st.st_size <= 0 ||
        stat(RAMLIVE_G5_SHARE "/fontlist.dat", &st) != 0 || st.st_size <= 0) {
        snprintf(err_buf, err_sz, "F_ASSET_SHARE:global.xdb/fontlist.dat");
        return 0;
    }
    FILE *mf = fopen(RAMLIVE_MANIFEST, "r");
    if (!mf) {
        snprintf(err_buf, err_sz, "F_NO_MANIFEST");
        return 0;
    }
    char line[160];
    while (fgets(line, sizeof(line), mf)) {
        char *sp = strchr(line, ' ');
        if (!sp || sp == line || (size_t)(sp - line) >= 96u) continue;
        *sp = '\0';
        unsigned long exp_sz = strtoul(sp + 1, NULL, 10);
        if (exp_sz > 0) {
            char full[192];
            snprintf(full, sizeof(full), RAMLIVE_G5_LIBDIR "%s", line);
            if (stat(full, &st) != 0 || (unsigned long)st.st_size != exp_sz) {
                fclose(mf);
                snprintf(err_buf, err_sz, "F_MANIFEST_SZ:%s", line);
                return 0;
            }
        }
    }
    fclose(mf);
    return 1;
}

static int ramlive_patch_mwf_cow(int revert)
{
    uintptr_t mwf_base = get_module_base_maps("libMWF.so");
    if (!mwf_base) {
        logf_("RAMLIVE_MWF_PATCH: 未找到 libMWF.so 基址");
        return -1;
    }
    /* 2026060501 libMWF.so +0x2d2a8 8B 实证签名: 0c ed 06 46 [a0 b1 -> 00 bf] 19 49 */
    static const uint8_t sig_orig[8] = { 0x0cu, 0xedu, 0x06u, 0x46u, 0xa0u, 0xb1u, 0x19u, 0x49u };
    static const uint8_t sig_pat[8]  = { 0x0cu, 0xedu, 0x06u, 0x46u, 0x00u, 0xbfu, 0x19u, 0x49u };
    const uint8_t *cur = (const uint8_t *)(mwf_base + RAMLIVE_MWF_SIG_OFF);
    int is_orig = (memcmp(cur, sig_orig, 8u) == 0);
    int is_pat  = (memcmp(cur, sig_pat, 8u) == 0);
    if (!is_orig && !is_pat) {
        logf_("RAMLIVE_MWF_PATCH: 8B 签名不匹配 @0x%lx (%02x %02x %02x %02x %02x %02x %02x %02x)",
              (unsigned long)(mwf_base + RAMLIVE_MWF_SIG_OFF),
              cur[0], cur[1], cur[2], cur[3], cur[4], cur[5], cur[6], cur[7]);
        return -2;
    }
    if ((!revert && is_pat) || (revert && is_orig)) {
        g_ramlive_mwf_patched = is_pat;
        logf_("RAMLIVE_MWF_PATCH: 幂等命中 (revert=%d, state=%s)", revert, is_pat ? "patched" : "orig");
        return 0;
    }
    uintptr_t patch_va = mwf_base + RAMLIVE_MWF_PAT_OFF;
    uintptr_t page = patch_va & ~(uintptr_t)0xfffu;
    if (mprotect((void *)page, 4096u, PROT_READ | PROT_WRITE | PROT_EXEC) != 0) {
        logf_("RAMLIVE_MWF_PATCH: mprotect(RWX) 失败 errno=%d", errno);
        return -3;
    }
    uint8_t *dst = (uint8_t *)patch_va;
    dst[0] = revert ? 0xa0u : 0x00u;
    dst[1] = revert ? 0xb1u : 0xbfu;
    __builtin___clear_cache((char *)dst, (char *)(dst + 4));
    (void)mprotect((void *)page, 4096u, PROT_READ | PROT_EXEC);
    int ok = (memcmp(cur, revert ? sig_orig : sig_pat, 8u) == 0);
    g_ramlive_mwf_patched = (!revert && ok) ? 1 : 0;
    logf_("RAMLIVE_MWF_PATCH: COW %s @0x%lx ok=%d (磁盘零修改)",
          revert ? "还原(a0 b1)" : "补丁(00 bf)", (unsigned long)patch_va, ok);
    return ok ? 0 : -4;
}

static int ramlive_is_share_bound(void)
{
    FILE *fp = fopen("/proc/mounts", "r");
    if (!fp) return 0;
    char line[384];
    int found = 0;
    while (fgets(line, sizeof(line), fp)) {
        if (strstr(line, " /usr/share/app ") != NULL) {
            found = 1;
            break;
        }
    }
    fclose(fp);
    return found;
}

static int ramlive_bind_share(int revert)
{
    int bound = ramlive_is_share_bound();
    if (revert) {
        if (bound && umount2("/usr/share/app", MNT_DETACH) != 0) {
            logf_("RAMLIVE_MS_BIND: umount2 失败 errno=%d", errno);
            return -1;
        }
        g_ramlive_bind_active = 0;
        logf_("RAMLIVE_MS_BIND: 已解绑 /usr/share/app (was_bound=%d)", bound);
        return 0;
    }
    if (!bound) {
        if (mount(RAMLIVE_G5_SHARE, "/usr/share/app", NULL, MS_BIND, NULL) != 0) {
            logf_("RAMLIVE_MS_BIND: mount 失败 errno=%d", errno);
            return -1;
        }
    }
    struct stat st;
    if (stat("/usr/share/app/global.xdb", &st) != 0 || st.st_size <= 0) {
        logf_("RAMLIVE_MS_BIND: 绑定后 global.xdb 不可读");
        return -2;
    }
    g_ramlive_bind_active = 1;
    logf_("RAMLIVE_MS_BIND: 纯内存绑定就绪 %s -> /usr/share/app (already=%d, global.xdb=%ld B)",
          RAMLIVE_G5_SHARE, bound, (long)st.st_size);
    return 0;
}

#endif /* ZVE10_RAMLIVE */
#endif /* ASTRA_RAMLIVE_OPS_H */
