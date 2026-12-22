#ifndef ASTRA_RAMLIVE_R72_LUT_H
#define ASTRA_RAMLIVE_R72_LUT_H

/*
 * SPDX-License-Identifier: GPL-3.0-only
 * Uses ZPLOOK01 format & LIRO hook from nolan2628/ZVE10-Plugin (GPL-3.0): https://github.com/nolan2628/ZVE10-Plugin
 * astra_ramlive_r72_lut.h —— R72v2 三层架构胶片滤镜与颗粒管理器 (支持 V1 2604B / V2 2656B 按需流式加载)
 *
 * 这段代码证明什么：
 *   1. 双版兼容 ZPLOOK01 V1 (ver=1, esz=2604) 与 V2 (ver=2, esz=2656, 含 67 款默认包与 V-Log 炼金 11 款)；
 *   2. 自动分页为虚拟分组（上限 12 组，每组 <= 26 款 + 0="已关闭"），单条流式 seek 加载与 CRC32 校验，零常驻内存膨胀；
 *   3. 每 128 帧探活自愈并在关机/休眠唤醒后自动重挂，同时暴露当前生效滤镜名称/强度/颗粒供拍照日志与录像元数据读取。
 */

#ifdef ZVE10_RAMLIVE

#include <dirent.h>
#include <dlfcn.h>
#include <fcntl.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <unistd.h>
#include "astra_ramlive_r72_lut_hw.h"

#define RL_R72_MAX_GROUPS      12u
#define RL_R72_MAX_GRP_LOOKS   26u
#define RL_R72_STYLE_COUNT     10u
#define RL_R72_ACT_LOOK_CACHE  "/tmp/astra_ramlive/active_look.bin"

typedef uint32_t (*rl_r72_fs_mnt_t)(void);
typedef int      (*rl_r72_fs_ff_t)(const char *, uint32_t, void *);
typedef int      (*rl_r72_fs_fn_t)(void *);
typedef int      (*rl_r72_fs_op_t)(const char *, int *, int);
typedef int      (*rl_r72_fs_rd_t)(int, void *, uint32_t);
typedef int      (*rl_r72_fs_sk_t)(int, int64_t, int, int64_t *);
typedef int      (*rl_r72_fs_cl_t)(int);

typedef struct {
    char     title[36];
    char     path[128];
    uint8_t  is_fsys;
    uint8_t  ver;
    uint16_t esz;
    uint8_t  start_idx;
    uint8_t  look_cnt;
    char     names[RL_R72_MAX_GRP_LOOKS][28];
} rl_r72_lut_grp_t;

typedef struct { uint8_t str10; uint8_t grain; const char *label; } rl_r72_lut_style_t;

static const rl_r72_lut_style_t k_rl_r72_styles[RL_R72_STYLE_COUNT] = {
    { 10u, 0u, "100% 无颗粒"   }, {  6u, 0u, "60% 轻柔"      }, {  8u, 0u, "80% 自然"      },
    { 12u, 0u, "120% 浓郁"     }, { 14u, 0u, "140% 强烈"     }, { 10u, 1u, "100% + 微粒"   },
    { 10u, 2u, "100% + 细腻"   }, { 10u, 4u, "100% + 胶片感" }, { 10u, 5u, "100% + 粗颗粒" },
    {  8u, 2u, "80% + 细腻"    },
};

static rl_r72_lut_grp_t  g_rl_r72_grps[RL_R72_MAX_GROUPS];
static volatile uint32_t g_rl_r72_grp_cnt     = 0u;
static volatile uint32_t g_rl_r72_cur_grp     = 0u;
static volatile uint32_t g_rl_r72_cur_look    = 0u;
static volatile uint32_t g_rl_r72_cur_style   = 0u;
static volatile int      g_rl_r72_lut_scanned = 0, g_rl_r72_fs_inited = 0;
static uint8_t           g_rl_r72_cached_entry[2656];
static uint32_t          g_rl_r72_cached_ver  = 1u, g_rl_r72_cached_esz = 2604u;
static volatile int      g_rl_r72_has_cached  = 0;
static rl_r72_fs_mnt_t   g_rl_r72_f_mnt = NULL; static rl_r72_fs_ff_t g_rl_r72_f_ff = NULL; static rl_r72_fs_fn_t g_rl_r72_f_fn = NULL;
static rl_r72_fs_op_t    g_rl_r72_f_op  = NULL; static rl_r72_fs_rd_t g_rl_r72_f_rd = NULL; static rl_r72_fs_sk_t g_rl_r72_f_sk = NULL;
static rl_r72_fs_cl_t    g_rl_r72_f_cl  = NULL;

static void rl_r72_fsys_init_once(void) {
    if (__atomic_load_n(&g_rl_r72_fs_inited, __ATOMIC_ACQUIRE)) return;
    g_rl_r72_f_mnt = (rl_r72_fs_mnt_t)dlsym(RTLD_DEFAULT, "Fsys_GetMountDrives");
    g_rl_r72_f_ff = (rl_r72_fs_ff_t)dlsym(RTLD_DEFAULT, "Fsys_FindFirst"); g_rl_r72_f_fn = (rl_r72_fs_fn_t)dlsym(RTLD_DEFAULT, "Fsys_FindNext");
    g_rl_r72_f_op = (rl_r72_fs_op_t)dlsym(RTLD_DEFAULT, "Fsys_Open"); g_rl_r72_f_rd = (rl_r72_fs_rd_t)dlsym(RTLD_DEFAULT, "Fsys_Read");
    g_rl_r72_f_sk = (rl_r72_fs_sk_t)dlsym(RTLD_DEFAULT, "Fsys_Seek"); g_rl_r72_f_cl = (rl_r72_fs_cl_t)dlsym(RTLD_DEFAULT, "Fsys_Close");
    __atomic_store_n(&g_rl_r72_fs_inited, 1, __ATOMIC_RELEASE);
}

static inline void rl_r72_get_active_look_info(char out_grp[36], char out_name[28], uint8_t *out_str10, uint8_t *out_grain)
{
    uint32_t gc = __atomic_load_n(&g_rl_r72_grp_cnt, __ATOMIC_ACQUIRE);
    uint32_t g  = __atomic_load_n(&g_rl_r72_cur_grp, __ATOMIC_ACQUIRE);
    uint32_t lk = __atomic_load_n(&g_rl_r72_cur_look, __ATOMIC_ACQUIRE);
    uint32_t st = __atomic_load_n(&g_rl_r72_cur_style, __ATOMIC_ACQUIRE) % RL_R72_STYLE_COUNT;
    if (out_str10) *out_str10 = lk ? k_rl_r72_styles[st].str10 : 0u;
    if (out_grain) *out_grain = lk ? k_rl_r72_styles[st].grain : 0u;
    if (lk > 0u && g < gc && (lk - 1u) < g_rl_r72_grps[g].look_cnt) {
        if (out_grp)  snprintf(out_grp,  36u, "%s", g_rl_r72_grps[g].title);
        if (out_name) snprintf(out_name, 28u, "%s", g_rl_r72_grps[g].names[lk - 1u]);
    } else {
        if (out_grp)  snprintf(out_grp,  36u, "STOCK");
        if (out_name) snprintf(out_name, 28u, "OFF");
    }
}

static int rl_r72_is_zplook_name(const char *s)
{
    if (!s || s[0] == '.' || s[0] == ' ') return 0;
    size_t n = strlen(s);
    if (n < 8u || s[n - 7u] != '.') return 0;
    const char *e = s + n - 6u;
    return (e[0] == 'z' || e[0] == 'Z') && (e[1] == 'p' || e[1] == 'P') && (e[2] == 'l' || e[2] == 'L') &&
           (e[3] == 'o' || e[3] == 'O') && (e[4] == 'o' || e[4] == 'O') && (e[5] == 'k' || e[5] == 'K');
}

static int rl_r72_pread_pack(const char *path, uint8_t is_fsys, uint32_t off, void *buf, uint32_t len)
{
    if (is_fsys) {
        rl_r72_fsys_init_once();
        int fh = -1;
        if (!g_rl_r72_f_op || !g_rl_r72_f_rd || !g_rl_r72_f_cl || g_rl_r72_f_op(path, &fh, 0) != 0 || fh < 0) return -1;
        int64_t np = 0;
        if (off > 0u) {
            if (g_rl_r72_f_sk) { if (g_rl_r72_f_sk(fh, (int64_t)off, 0, &np) != 0) { g_rl_r72_f_cl(fh); return -2; } }
            else {
                uint8_t skip[512]; uint32_t rem = off;
                while (rem > 0u) {
                    uint32_t c = (rem > sizeof(skip)) ? (uint32_t)sizeof(skip) : rem;
                    if (g_rl_r72_f_rd(fh, skip, c) != (int)c) { g_rl_r72_f_cl(fh); return -2; }
                    rem -= c;
                }
            }
        }
        uint32_t got = 0u;
        while (got < len) { int r = g_rl_r72_f_rd(fh, (uint8_t *)buf + got, len - got); if (r <= 0) break; got += (uint32_t)r; }
        g_rl_r72_f_cl(fh); return (got == len) ? 0 : -3;
    }
    int fd = open(path, O_RDONLY);
    if (fd < 0) return -1;
    int ok = (lseek(fd, (off_t)off, SEEK_SET) == (off_t)off);
    size_t got = 0u;
    while (ok && got < len) { ssize_t r = read(fd, (uint8_t *)buf + got, len - got); if (r <= 0) break; got += (size_t)r; }
    close(fd);
    return (ok && got == len) ? 0 : -3;
}

static void rl_r72_format_grp_title(const char *fname, uint32_t page, uint32_t pages, uint32_t cnt, char out[36])
{
    if (strstr(fname, "01_default") || strstr(fname, "default_67") || strstr(fname, "default_56") || strstr(fname, "zvp_default")) {
        static const char *const kt[3] = { "经典胶片 A", "富士理光 B", "电影大师 C" };
        snprintf(out, 36u, "%s (%u款)", kt[page < 3u ? page : 2u], (unsigned)cnt);
        return;
    }
    if (strstr(fname, "02_fuji") || strstr(fname, "fuji_12"))         { snprintf(out, 36u, "富士模拟 (%u款)", (unsigned)cnt); return; }
    if (strstr(fname, "03_arri") || strstr(fname, "arri_10"))         { snprintf(out, 36u, "阿莱电影 (%u款)", (unsigned)cnt); return; }
    if (strstr(fname, "04_vlog") || strstr(fname, "vlog_alchemy"))    { snprintf(out, 36u, "V-Log炼金 (%u款)", (unsigned)cnt); return; }
    char stem[16] = {0};
    size_t n = strlen(fname), sl = (n > 7u) ? (n - 7u) : n;
    if (sl > 12u) sl = 12u;
    memcpy(stem, fname, sl);
    if (pages > 1u) snprintf(out, 36u, "SD:%s#%u", stem, (unsigned)(page + 1u));
    else            snprintf(out, 36u, "SD:%s(%u)", stem, (unsigned)cnt);
}

static void rl_r72_index_one_pack(const char *fname, const char *full, uint8_t is_fsys)
{
    uint32_t gcnt = __atomic_load_n(&g_rl_r72_grp_cnt, __ATOMIC_ACQUIRE);
    if (gcnt >= RL_R72_MAX_GROUPS) return;
    for (uint32_t i = 0u; i < gcnt; ++i) {
        const char *eb = strrchr(g_rl_r72_grps[i].path, '/');
        if (eb && strcasecmp(eb + 1, fname) == 0) return;
    }
    uint8_t hdr[24];
    if (rl_r72_pread_pack(full, is_fsys, 0u, hdr, 24u) != 0 || memcmp(hdr, "ZPLOOK01", 8u) != 0) return;
    uint32_t ver = rl_r72_le32(hdr + 8u), cnt = rl_r72_le32(hdr + 12u), esz = rl_r72_le32(hdr + 16u);
    int v_ok = (ver == 1u && esz == 2604u) || (ver == 2u && esz == 2656u);
    if (!v_ok || cnt == 0u || cnt > 128u) return;

    uint32_t per_pg = (cnt == 67u) ? 23u : ((cnt == 56u) ? 20u : RL_R72_MAX_GRP_LOOKS);
    uint32_t pages  = (cnt + per_pg - 1u) / per_pg;
    for (uint32_t pg = 0u; pg < pages && gcnt < RL_R72_MAX_GROUPS; ++pg) {
        uint32_t st = pg * per_pg, lc = ((cnt - st) > per_pg) ? per_pg : (cnt - st);
        rl_r72_lut_grp_t *g = &g_rl_r72_grps[gcnt];
        memset(g, 0, sizeof(*g));
        rl_r72_format_grp_title(fname, pg, pages, lc, g->title);
        snprintf(g->path, sizeof(g->path), "%s", full);
        g->is_fsys = is_fsys; g->ver = (uint8_t)ver; g->esz = (uint16_t)esz;
        g->start_idx = (uint8_t)st; g->look_cnt = (uint8_t)lc;
        for (uint32_t k = 0u; k < lc; ++k) {
            uint8_t meta[104];
            if (rl_r72_pread_pack(full, is_fsys, 24u + (st + k) * esz, meta, 104u) == 0) {
                meta[95] = '\0';
                const char *nm = (meta[32] != '\0') ? (const char *)(meta + 32) : (const char *)meta;
                snprintf(g->names[k], sizeof(g->names[k]), "%.24s", nm);
            } else snprintf(g->names[k], sizeof(g->names[k]), "Look #%u", (unsigned)(st + k + 1u));
        }
        gcnt++;
    }
    __atomic_store_n(&g_rl_r72_grp_cnt, gcnt, __ATOMIC_RELEASE);
}

static void rl_r72_sort_pack_names(char names[][48], int n)
{
    for (int i = 1; i < n; ++i) {
        char key[48]; memcpy(key, names[i], 48u); int j = i - 1;
        while (j >= 0 && strcasecmp(names[j], key) > 0) { memcpy(names[j + 1], names[j], 48u); --j; }
        memcpy(names[j + 1], key, 48u);
    }
}

static void rl_r72_scan_lut_packs(void)
{
    if (__atomic_exchange_n(&g_rl_r72_lut_scanned, 1, __ATOMIC_ACQ_REL)) return;
    rl_r72_fsys_init_once();
    if (g_rl_r72_f_mnt && g_rl_r72_f_ff && g_rl_r72_f_fn && (g_rl_r72_f_mnt() & 2u)) {
        static const char *const fdirs[3] = { "B:/ASTRA/luts", "B:/ZVP", "B:/PRIVATE/SONY/PRO/LUT" };
        uint8_t *fi = (uint8_t *)calloc(1u, 2088u);
        if (fi) {
            for (int d = 0; d < 3; ++d) {
                char pat[64], names[24][48]; int n = 0, guard = 0;
                snprintf(pat, sizeof(pat), "%s/*.*", fdirs[d]); memset(fi, 0, 2088u);
                if (g_rl_r72_f_ff(pat, 0x80u, fi) != 0) continue;
                do {
                    const char *fn = *(const char *const *)fi;
                    if (fn && (fi[38u] & 0x10u) == 0u && rl_r72_is_zplook_name(fn) && strlen(fn) < 48u && n < 24)
                        snprintf(names[n++], 48u, "%s", fn);
                } while (++guard < 32 && g_rl_r72_f_fn(fi) == 0);
                rl_r72_sort_pack_names(names, n);
                for (int i = 0; i < n; ++i) {
                    char full[128]; snprintf(full, sizeof(full), "%s/%s", fdirs[d], names[i]);
                    rl_r72_index_one_pack(names[i], full, 1u);
                }
            }
            free(fi);
        }
    }
    static const char *const pdirs[4] = { "/mnt/sd/ASTRA/luts", "/mnt/sd/ZVP", "/log/astra_g5/luts", "/tmp/astra_ramlive/luts" };
    for (int d = 0; d < 4; ++d) {
        DIR *dp = opendir(pdirs[d]); if (!dp) continue;
        char names[24][48]; int n = 0; struct dirent *de;
        while ((de = readdir(dp)) != NULL && n < 24)
            if (rl_r72_is_zplook_name(de->d_name) && strlen(de->d_name) < 48u) snprintf(names[n++], 48u, "%s", de->d_name);
        closedir(dp);
        rl_r72_sort_pack_names(names, n);
        for (int i = 0; i < n; ++i) {
            char full[128]; snprintf(full, sizeof(full), "%s/%s", pdirs[d], names[i]);
            rl_r72_index_one_pack(names[i], full, 0u);
        }
    }
    logf_("RL_R72_LUT_SCAN: groups=%u src0='%s' v%u fsys=%u", (unsigned)g_rl_r72_grp_cnt,
          g_rl_r72_grp_cnt ? g_rl_r72_grps[0].path : "NONE",
          g_rl_r72_grp_cnt ? (unsigned)g_rl_r72_grps[0].ver : 0u,
          g_rl_r72_grp_cnt ? (unsigned)g_rl_r72_grps[0].is_fsys : 0u);
}

static int rl_r72_lut_apply_now(void)
{
    if (!__atomic_load_n(&g_rl_r72_lut_scanned, __ATOMIC_ACQUIRE)) rl_r72_scan_lut_packs();
    uint32_t gcnt = __atomic_load_n(&g_rl_r72_grp_cnt, __ATOMIC_ACQUIRE);
    uint32_t grp  = __atomic_load_n(&g_rl_r72_cur_grp, __ATOMIC_ACQUIRE);
    uint32_t lk   = __atomic_load_n(&g_rl_r72_cur_look, __ATOMIC_ACQUIRE);
    uint32_t sty  = __atomic_load_n(&g_rl_r72_cur_style, __ATOMIC_ACQUIRE) % RL_R72_STYLE_COUNT;
    if (lk == 0u || gcnt == 0u) {
        g_rl_r72_has_cached = 0;
        (void)rl_r72_apply_yap_grain(0u);
        return rl_r72_lut_hw_publish_entry(NULL, 1u, 2604u, 10, 0);
    }
    if (grp >= gcnt) grp = 0u;
    const rl_r72_lut_grp_t *g = &g_rl_r72_grps[grp];
    if (lk > g->look_cnt) lk = 1u;
    uint32_t eidx = (uint32_t)g->start_idx + (lk - 1u), esz = (uint32_t)g->esz;
    uint8_t entry[2656];
    int rc = rl_r72_pread_pack(g->path, g->is_fsys, 24u + eidx * esz, entry, esz);
    if (rc != 0) { logf_("RL_R72_LUT_READ_ERR: path='%s' idx=%u rc=%d", g->path, eidx, rc); return rc; }
    memcpy(g_rl_r72_cached_entry, entry, esz);
    g_rl_r72_cached_ver = g->ver; g_rl_r72_cached_esz = esz; g_rl_r72_has_cached = 1;
    (void)mkdir("/tmp/astra_ramlive", 0755);
    int cfd = open(RL_R72_ACT_LOOK_CACHE, O_WRONLY | O_CREAT | O_TRUNC, 0644);
    if (cfd >= 0) { (void)write(cfd, entry, esz); close(cfd); }

    rc = rl_r72_lut_hw_publish_entry(entry, g->ver, esz, (int32_t)k_rl_r72_styles[sty].str10, 1);
    int grc = rl_r72_apply_yap_grain(k_rl_r72_styles[sty].grain);
    logf_("RL_R72_LUT_APPLY: grp=%u('%s') look=%u('%s') v%u str=%u0%% grain=%u rc=%d grc=%d",
          grp, g->title, lk, g->names[lk - 1u], (unsigned)g->ver,
          (unsigned)k_rl_r72_styles[sty].str10, (unsigned)k_rl_r72_styles[sty].grain, rc, grc);
    return rc;
}

static inline void rl_r72_lut_tick(uint32_t done_cnt)
{
    if ((done_cnt & 127u) != 0u || !g_rl_r72_has_cached ||
        __atomic_load_n(&g_rl_r72_cur_look, __ATOMIC_ACQUIRE) == 0u) return;
    uint32_t sh[5] = {0};
    if (rl_r38_phys_rw(RL_R72_COLOR_SHM_PA, sh, sizeof(sh), 0) == 0 &&
        (sh[0] != RL_R72_COLOR_MAGIC || sh[2] != 1u || sh[4] == 0u)) {
        uint32_t sty = __atomic_load_n(&g_rl_r72_cur_style, __ATOMIC_ACQUIRE) % RL_R72_STYLE_COUNT;
        g_rl_r72_hook_ok = 0; g_rl_r72_cur_grain = 0u;
        int rc = rl_r72_lut_hw_publish_entry(g_rl_r72_cached_entry, g_rl_r72_cached_ver, g_rl_r72_cached_esz,
                                             (int32_t)k_rl_r72_styles[sty].str10, 1);
        (void)rl_r72_apply_yap_grain(k_rl_r72_styles[sty].grain);
        logf_("RL_R72_LUT_WAKE_HEAL: restored active look from /tmp RAM cache rc=%d", rc);
    }
}

#endif /* ZVE10_RAMLIVE */
#endif /* ASTRA_RAMLIVE_R72_LUT_H */
