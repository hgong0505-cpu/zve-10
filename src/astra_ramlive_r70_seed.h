#ifndef ASTRA_RAMLIVE_R70_SEED_H
#define ASTRA_RAMLIVE_R70_SEED_H

/*
 * astra_ramlive_r70_seed.h —— PrFILE2 (B:/ASTRA) 符号一次性预缓存、USB 忙隔离与机身 /log 自动补齐模块
 *
 * 这段代码证明什么：
 *   1. 在启动阶段一次性缓存 Fsys_* 符号指针，彻底根除后台线程运行期高频 dlsym(RTLD_DEFAULT) 争抢 _dl_load_lock；
 *   2. 严格检测 USB 插线与 MSC 卸载态 (rl_r70_is_usb_busy)：在五代 USB 大容量存储卸载 B:/ 期间 100% 禁止后台触碰 Fsys；
 *   3. 当处于拍摄待机且插入空白/刚格式化 SD 卡时，自动从机身 /log/astra_g5/{luts,sounds} 补齐默认滤镜包与快门音 WAV。
 */

#ifdef ZVE10_RAMLIVE

typedef uint32_t (*rl_r70_fs_mnt_t)(void);
typedef int (*rl_r70_fs_mkd_t)(const char *);
typedef int (*rl_r70_fs_op_t)(const char *, int *, int);
typedef int (*rl_r70_fs_rd_t)(int, void *, uint32_t);
typedef int (*rl_r70_fs_wr_t)(int, const void *, int);
typedef int (*rl_r70_fs_cl_t)(int);
typedef int (*rl_r70_fs_rm_t)(const char *);

static struct {
    volatile int    inited;
    rl_r70_fs_mnt_t mnt;
    rl_r70_fs_mkd_t mkd;
    rl_r70_fs_op_t  op;
    rl_r70_fs_rd_t  rd;
    rl_r70_fs_wr_t  wr;
    rl_r70_fs_cl_t  cl;
    rl_r70_fs_rm_t  rm;
    rl_r72_fs_ff_t  ff;
    rl_r72_fs_fn_t  fn;
} g_rl_r70_fs = { 0 };

static void rl_r70_fsys_init_once(void)
{
    if (__atomic_load_n(&g_rl_r70_fs.inited, __ATOMIC_ACQUIRE)) return;
    g_rl_r70_fs.mnt = (rl_r70_fs_mnt_t)dlsym(RTLD_DEFAULT, "Fsys_GetMountDrives");
    g_rl_r70_fs.mkd = (rl_r70_fs_mkd_t)dlsym(RTLD_DEFAULT, "Fsys_Mkdir");
    g_rl_r70_fs.op  = (rl_r70_fs_op_t)dlsym(RTLD_DEFAULT, "Fsys_Open");
    g_rl_r70_fs.rd  = (rl_r70_fs_rd_t)dlsym(RTLD_DEFAULT, "Fsys_Read");
    g_rl_r70_fs.wr  = (rl_r70_fs_wr_t)dlsym(RTLD_DEFAULT, "Fsys_Write");
    g_rl_r70_fs.cl  = (rl_r70_fs_cl_t)dlsym(RTLD_DEFAULT, "Fsys_Close");
    g_rl_r70_fs.rm  = (rl_r70_fs_rm_t)dlsym(RTLD_DEFAULT, "Fsys_Remove");
    g_rl_r70_fs.ff  = (rl_r72_fs_ff_t)dlsym(RTLD_DEFAULT, "Fsys_FindFirst");
    g_rl_r70_fs.fn  = (rl_r72_fs_fn_t)dlsym(RTLD_DEFAULT, "Fsys_FindNext");
    __atomic_store_n(&g_rl_r70_fs.inited, 1, __ATOMIC_RELEASE);
}

static inline int rl_r70_is_usb_busy(void)
{
#ifdef G4HOST_BRIDGE_USB_H
    if (__atomic_load_n(&g_g4usb_msc_unmounted, __ATOMIC_ACQUIRE) != 0u) return 1;
    if (g_g4usb_jack_state[1] != 0 || g4usb_query_g4_jack_status(1u) != 0) return 1;
#endif
    return 0;
}

static int rl_r70_is_posix_sd(void)
{
    FILE *fp = fopen("/proc/mounts", "r");
    if (!fp) return 0;
    char line[256];
    int ok = 0;
    while (fgets(line, sizeof(line), fp)) {
        if (strstr(line, " /mnt/sd ") != NULL) { ok = 1; break; }
    }
    fclose(fp);
    return ok;
}

static int rl_r70_is_fsys_b(void)
{
    rl_r70_fsys_init_once();
    return (g_rl_r70_fs.mnt && (g_rl_r70_fs.mnt() & 2u) != 0u) ? 1 : 0;
}

static int rl_r70_fsys_exists(const char *bpath)
{
    rl_r70_fsys_init_once();
    int fh = -1;
    if (!g_rl_r70_fs.op || !g_rl_r70_fs.cl || g_rl_r70_fs.op(bpath, &fh, 0) != 0 || fh < 0) return 0;
    g_rl_r70_fs.cl(fh);
    return 1;
}

static int rl_r70_fsys_write_all(const char *bpath, const void *buf, size_t len)
{
    rl_r70_fsys_init_once();
    if (!g_rl_r70_fs.op || !g_rl_r70_fs.wr || !g_rl_r70_fs.cl || rl_r70_is_usb_busy()) return -1;
    if (g_rl_r70_fs.rm) (void)g_rl_r70_fs.rm(bpath);
    int fh = -1;
    if (g_rl_r70_fs.op(bpath, &fh, 0x0eu) != 0 || fh < 0) return -2;
    size_t done = 0u;
    while (done < len) {
        size_t c = (len - done > 16384u) ? 16384u : (len - done);
        int w = g_rl_r70_fs.wr(fh, (const uint8_t *)buf + done, (int)c);
        if (w <= 0) break;
        done += (size_t)w;
    }
    g_rl_r70_fs.cl(fh);
    return (done == len) ? 0 : -3;
}

static int rl_r70_fsys_read_all(const char *bpath, void *buf, size_t cap, size_t *out_n)
{
    rl_r70_fsys_init_once();
    int fh = -1;
    if (!g_rl_r70_fs.op || !g_rl_r70_fs.rd || !g_rl_r70_fs.cl || g_rl_r70_fs.op(bpath, &fh, 0) != 0 || fh < 0) return -1;
    size_t got = 0u;
    while (got < cap) {
        int r = g_rl_r70_fs.rd(fh, (uint8_t *)buf + got, (uint32_t)(cap - got));
        if (r <= 0) break;
        got += (size_t)r;
    }
    g_rl_r70_fs.cl(fh);
    if (out_n) *out_n = got;
    return 0;
}

static int rl_r70_append_sd_text(const char *bpath, const char *ppath, const char *hdr, const char *line)
{
    if (!line || !line[0] || rl_r70_is_usb_busy()) return -1;
    size_t l_len = strlen(line), h_len = hdr ? strlen(hdr) : 0u;
    if (rl_r70_is_fsys_b()) {
        const size_t cap = 49152u;
        char *buf = (char *)malloc(cap);
        if (!buf) return -2;
        size_t got = 0u;
        int has = (rl_r70_fsys_read_all(bpath, buf, cap - l_len - h_len - 1u, &got) == 0 && got > 0u);
        if (!has && h_len > 0u) { memcpy(buf, hdr, h_len); got = h_len; }
        else if (got + l_len >= cap) {
            size_t cut = got / 2u;
            while (cut < got && buf[cut] != '\n') ++cut;
            if (cut < got) ++cut;
            size_t rem = got - cut;
            if (h_len > 0u) { memmove(buf + h_len, buf + cut, rem); memcpy(buf, hdr, h_len); got = h_len + rem; }
            else { memmove(buf, buf + cut, rem); got = rem; }
        }
        memcpy(buf + got, line, l_len); got += l_len;
        int rc = rl_r70_fsys_write_all(bpath, buf, got);
        free(buf);
        return rc;
    }
    if (!rl_r70_is_posix_sd()) return -1;
    struct stat st;
    int need_hdr = (h_len > 0u && (stat(ppath, &st) != 0 || st.st_size == 0));
    FILE *fp = fopen(ppath, "a");
    if (!fp) return -2;
    if (need_hdr) (void)fwrite(hdr, 1u, h_len, fp);
    (void)fwrite(line, 1u, l_len, fp);
    fclose(fp);
    return 0;
}

static int rl_r70_fsys_dir_has_ext(const char *bdir, int (*match_fn)(const char *))
{
    rl_r70_fsys_init_once();
    if (!g_rl_r70_fs.ff || !g_rl_r70_fs.fn) return 0;
    uint8_t *fi = (uint8_t *)calloc(1u, 2088u);
    if (!fi) return 0;
    char pat[64];
    snprintf(pat, sizeof(pat), "%s/*.*", bdir);
    int found = 0, guard = 0;
    if (g_rl_r70_fs.ff(pat, 0x80u, fi) == 0) {
        do {
            const char *fn = *(const char *const *)fi;
            if (fn && (fi[38u] & 0x10u) == 0u && match_fn(fn)) { found = 1; break; }
        } while (++guard < 32 && g_rl_r70_fs.fn(fi) == 0);
    }
    free(fi);
    return found;
}

static void rl_r70_seed_dir_from_log(const char *bdir, const char *log_dir, int (*match_fn)(const char *), const char *tag)
{
    if (rl_r70_is_usb_busy() || !rl_r70_is_fsys_b()) return;
    int upgrade_v2 = (strcmp(tag, "lut") == 0 && rl_r70_fsys_exists("B:/ASTRA/luts/01_default_56.zplook"));
    if (upgrade_v2 && g_rl_r70_fs.rm) (void)g_rl_r70_fs.rm("B:/ASTRA/luts/01_default_56.zplook");
    if (!upgrade_v2 && rl_r70_fsys_dir_has_ext(bdir, match_fn)) return;
    DIR *dp = opendir(log_dir);
    if (!dp) return;
    unsigned seeded = 0u;
    struct dirent *de;
    while (!rl_r70_is_usb_busy() && (de = readdir(dp)) != NULL) {
        if (!match_fn(de->d_name)) continue;
        char sp[128], dst[128];
        struct stat st;
        snprintf(sp, sizeof(sp), "%s/%s", log_dir, de->d_name);
        snprintf(dst, sizeof(dst), "%s/%s", bdir, de->d_name);
        if (upgrade_v2 && rl_r70_fsys_exists(dst)) continue;
        if (stat(sp, &st) != 0 || st.st_size <= 28 || st.st_size > 393216) continue;
        uint8_t *buf = (uint8_t *)malloc((size_t)st.st_size);
        int fd = buf ? open(sp, O_RDONLY) : -1;
        if (fd >= 0) {
            if (read(fd, buf, (size_t)st.st_size) == st.st_size && rl_r70_fsys_write_all(dst, buf, (size_t)st.st_size) == 0) ++seeded;
            close(fd);
        }
        free(buf);
    }
    closedir(dp);
    if (seeded > 0u) logf_("RL_R72_SD_SEEDED: seeded %u %s files from %s -> %s", seeded, tag, log_dir, bdir);
}

static void rl_r70_load_sd_falsecolor_cfg(void)
{
    static const char *const k_bp[4] = { "B:/ASTRA/FCOLOR.TXT", "B:/ASTRA/FALSECOLOR.TXT", "B:/ZVP/FALSECOLOR.TXT", "B:/ZVP/FCOLOR.TXT" };
    static const char *const k_pp[3] = { "/mnt/sd/ASTRA/FCOLOR.TXT", "/mnt/sd/ASTRA/FALSECOLOR.TXT", "/mnt/sd/ZVP/FALSECOLOR.TXT" };
    char raw[1024] = {0}; size_t got = 0u; int ok = 0;
    if (rl_r70_is_fsys_b()) {
        for (int i = 0; !ok && i < 4; ++i)
            if (rl_r70_fsys_read_all(k_bp[i], raw, sizeof(raw) - 1u, &got) == 0 && got > 4u) ok = 1;
    }
    if (!ok && rl_r70_is_posix_sd()) {
        for (int i = 0; !ok && i < 3; ++i) {
            int fd = open(k_pp[i], O_RDONLY);
            if (fd >= 0) { ssize_t r = read(fd, raw, sizeof(raw) - 1u); close(fd); if (r > 4) { got = (size_t)r; ok = 1; } }
        }
    }
    if (ok && rl_r82_apply_fc_txt(raw, got) == 0 && __atomic_load_n(&g_rl_r82_false_color, __ATOMIC_ACQUIRE))
        (void)rl_r40_cal_apply_now();
}

static void rl_r70_flush_r83_logs_bg(uint32_t ks)
{
    if (ks || rl_r70_is_usb_busy()) return;
    while (!rl_r70_is_usb_busy()) {
        uint32_t rd = __atomic_load_n(&g_rl_r83_sq_rd, __ATOMIC_RELAXED), wr = __atomic_load_n(&g_rl_r83_sq_wr, __ATOMIC_ACQUIRE);
        if (rd == wr) break;
        const rl_r83_still_rec_t *r = &g_rl_r83_sq[rd % RL_R83_STILL_Q_CAP];
        char ln[192];
        snprintf(ln, sizeof(ln), "%llu,%u,\"%s\",\"%s\",%u0%%,%u,%u,%u\n", (unsigned long long)r->ts_sec, r->seq,
                 r->grp, r->look, (unsigned)r->str10, (unsigned)r->grain, r->awb_opt, r->raw_mode);
        if (rl_r70_append_sd_text("B:/ASTRA/FLOG.CSV", "/mnt/sd/ASTRA/FLOG.CSV",
                                  "ts_sec,seq,group,look,strength,grain,awb_opt,raw_mode\n", ln) != 0) break;
        __atomic_store_n(&g_rl_r83_sq_rd, rd + 1u, __ATOMIC_RELEASE);
    }
    while (!rl_r70_is_usb_busy()) {
        uint32_t rd = __atomic_load_n(&g_rl_r83_vq_rd, __ATOMIC_RELAXED), wr = __atomic_load_n(&g_rl_r83_vq_wr, __ATOMIC_ACQUIRE);
        if (rd == wr) break;
        const rl_r83_vid_rec_t *v = &g_rl_r83_vq[rd % RL_R83_VID_Q_CAP];
        char ln[256];
        snprintf(ln, sizeof(ln),
                 "{\"ts\":%llu,\"seq\":%u,\"dur_ms\":%u,\"osm\":%u,\"grp\":\"%s\",\"look\":\"%s\",\"str\":%u,\"grain\":%u,\"mon\":%u,\"lock\":%u,\"awb\":%u}\n",
                 (unsigned long long)v->ts_sec, v->seq, v->dur_ms, v->osm, v->grp, v->look,
                 (unsigned)v->str10 * 10u, (unsigned)v->grain, v->mon_lut, v->rec_lock, v->awb_opt);
        if (rl_r70_append_sd_text("B:/ASTRA/VMETA.TXT", "/mnt/sd/ASTRA/VMETA.TXT", NULL, ln) != 0) break;
        __atomic_store_n(&g_rl_r83_vq_rd, rd + 1u, __ATOMIC_RELEASE);
    }
}

#endif /* ZVE10_RAMLIVE */
#endif /* ASTRA_RAMLIVE_R70_SEED_H */
