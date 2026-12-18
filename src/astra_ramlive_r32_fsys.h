#ifndef ASTRA_RAMLIVE_R32_FSYS_H
#define ASTRA_RAMLIVE_R32_FSYS_H

/*
 * astra_ramlive_r32_fsys.h —— ZV-E10 Gen5 libmp5 Fsys_Combine 真合并桥接 + mcmn_log_record_string 越界读防护
 *
 * 判据（这段代码证明什么）：
 *   1. 真机实测证实 libmp5 停录调用 Fsys_Combine 合并 .RSV/.BIN/.MP4，桥接四代 pf2_combine 完成 exFAT 零拷贝簇链合并；
 *   2. RL000009f3 崩溃日志与反汇编实证：四代 libInfraMediaCommon.so:mcmn_log_record_string(+0x1ccd4) 对第 4 参数执行
 *      定长 memcpy(sp+4, str, 44) 而非 strncpy；当 MPR filequeue (tid=1479) 调用 Fsys_FindFirst("B:/AVF_ESCP")
 *      且短路径字符串紧邻映射页尾 (0x0d0ffff4->0x0d100000) 时触发越界读取 SIGSEGV 导致拍照永久卡写入；
 *      挂接 libInfraFsys.so GOT[mcmn_log_record_string](+0x6fd64) 经 64B 零填充栈缓冲安全截断后转发，彻底根除该崩溃。
 */
#ifdef ZVE10_RAMLIVE

typedef void (*rl_r57_mcmn_str_fn_t)(uint32_t cat, uint32_t sub, uint32_t code, const char *str);
static rl_r57_mcmn_str_fn_t g_rl_r57_orig_mcmn_str = NULL;

static void rl_r57_wrap_mcmn_log_str(uint32_t cat, uint32_t sub, uint32_t code, const char *str)
{
    char safe[64];
    memset(safe, 0, sizeof(safe));
    if (str && (uintptr_t)str >= 0x10000u && (uintptr_t)str < 0xc0000000u) {
        for (size_t i = 0u; i < 44u && str[i] != '\0'; ++i) safe[i] = str[i];
    }
    if (g_rl_r57_orig_mcmn_str) g_rl_r57_orig_mcmn_str(cat, sub, code, safe);
}

typedef int  (*rl_r32_get_drv_fn_t)(const char *path, void **out_drv);
typedef int  (*rl_r32_same_drv_fn_t)(void *drv, const char *path2);
typedef int  (*rl_r32_lock_mtx_fn_t)(const char *dev_path);
typedef void (*rl_r32_unlock_mtx_fn_t)(int mtx_id);
typedef int  (*rl_r32_mk_pi_fn_t)(void *drv, const char *path, void *out_pi);
typedef void (*rl_r32_set_ctx_fn_t)(void *ctx);
typedef int  (*rl_r32_pf2_comb_fn_t)(const char *dst_c, const char *src_c);
typedef int  (*rl_r32_pf2_err_fn_t)(void);
typedef int  (*rl_r32_getdev_fn_t)(void *drv, void *out_dev);

typedef struct {
    int                    resolved;
    int                    ok;
    rl_r32_get_drv_fn_t    get_drv;
    rl_r32_same_drv_fn_t   same_drv;
    rl_r32_lock_mtx_fn_t   lock_mtx;
    rl_r32_unlock_mtx_fn_t unlock_mtx;
    rl_r32_mk_pi_fn_t      mk_pi;
    rl_r32_set_ctx_fn_t    set_ctx;
    rl_r32_pf2_comb_fn_t   pf2_comb;
    rl_r32_pf2_err_fn_t    pf2_err;
    rl_r32_getdev_fn_t     getdev;
} rl_r32_fsys_api_t;

static rl_r32_fsys_api_t g_rl_r32_fsys = {0};

static void rl_r32_fsys_resolve(void)
{
    if (g_rl_r32_fsys.resolved) return;
    g_rl_r32_fsys.resolved = 1;
    void *h = dlopen("/usr/lib/libInfraFsys.so", RTLD_NOLOAD | RTLD_LAZY);
    if (!h) h = dlopen("libInfraFsys.so", RTLD_NOLOAD | RTLD_LAZY);
    if (!h) h = RTLD_DEFAULT;
    g_rl_r32_fsys.get_drv    = (rl_r32_get_drv_fn_t)dlsym(h, "fsys_GetDriveInfoFromPath");
    g_rl_r32_fsys.same_drv   = (rl_r32_same_drv_fn_t)dlsym(h, "fsys_CheckSameDriveFromPath");
    g_rl_r32_fsys.lock_mtx   = (rl_r32_lock_mtx_fn_t)dlsym(h, "fsys_GetDeviceMutexId");
    g_rl_r32_fsys.unlock_mtx = (rl_r32_unlock_mtx_fn_t)dlsym(h, "fsysDep_UnlockDevice");
    g_rl_r32_fsys.mk_pi      = (rl_r32_mk_pi_fn_t)dlsym(h, "fsys_CreatePathInfo");
    g_rl_r32_fsys.set_ctx    = (rl_r32_set_ctx_fn_t)dlsym(h, "fsysDep_SetContext");
    g_rl_r32_fsys.pf2_comb   = (rl_r32_pf2_comb_fn_t)dlsym(h, "pf2_combine");
    g_rl_r32_fsys.pf2_err    = (rl_r32_pf2_err_fn_t)dlsym(h, "pf2_errnum");
    g_rl_r32_fsys.getdev     = (rl_r32_getdev_fn_t)dlsym(h, "PrFILE_getdev");
    g_rl_r32_fsys.ok = (g_rl_r32_fsys.get_drv && g_rl_r32_fsys.same_drv &&
                        g_rl_r32_fsys.lock_mtx && g_rl_r32_fsys.unlock_mtx &&
                        g_rl_r32_fsys.mk_pi && g_rl_r32_fsys.set_ctx &&
                        g_rl_r32_fsys.pf2_comb) ? 1 : 0;
    logf_("RL_R32_FSYS_RES: ok=%d pf2=%p drv=%p mtx=%p ctx=%p",
          g_rl_r32_fsys.ok, (void *)g_rl_r32_fsys.pf2_comb,
          (void *)g_rl_r32_fsys.get_drv, (void *)g_rl_r32_fsys.lock_mtx,
          (void *)g_rl_r32_fsys.set_ctx);
}

static int rl_r32_hook_fsys_combine(const char *dst_path, const char *src_path)
{
    if (!dst_path || (uintptr_t)dst_path < 0x10000u ||
        !src_path || (uintptr_t)src_path < 0x10000u) {
        return (int)0x80000030u;
    }
    rl_r32_fsys_resolve();
    if (!g_rl_r32_fsys.ok) {
        logf_("RL_R32_COMB_FAIL: unresolved api ('%s','%s')", dst_path, src_path);
        return (int)0x80000010u;
    }

    uint64_t t0 = g5_msec_now();
    void *drv = NULL;
    int rc = g_rl_r32_fsys.get_drv(dst_path, &drv);
    if (rc < 0 || !drv) {
        logf_("RL_R32_COMB_ERR: get_drv('%s') rc=0x%x", dst_path, (unsigned)rc);
        return rc < 0 ? rc : (int)0x80010002u;
    }
    rc = g_rl_r32_fsys.same_drv(drv, src_path);
    if (rc != 0) {
        logf_("RL_R32_COMB_ERR: same_drv('%s','%s') rc=0x%x", dst_path, src_path, (unsigned)rc);
        return rc;
    }

    uintptr_t db = (uintptr_t)drv;
    int mtx = g_rl_r32_fsys.lock_mtx((const char *)(db + 0x0e1cu));
    if (mtx < 0) {
        logf_("RL_R32_COMB_ERR: lock_mtx rc=0x%x", (unsigned)mtx);
        return mtx;
    }

    int prc = -1, perr = 0;
    const uint32_t *st_ptr = *(const uint32_t * const *)(db + 0x57e4u);
    uint32_t st_val = st_ptr ? *st_ptr : 0u;
    if ((st_val & 0x147u) != 0u) {
        rc = (st_val & 0x140u) ? (int)0x80010002u : (int)0x80000085u;
        goto out_unlock;
    }

    uint8_t pi_dst[0x420];
    uint8_t pi_src[0x420];
    memset(pi_dst, 0, sizeof(pi_dst));
    memset(pi_src, 0, sizeof(pi_src));
    if (!g_rl_r32_fsys.mk_pi(drv, dst_path, pi_dst) ||
        !g_rl_r32_fsys.mk_pi(drv, src_path, pi_src)) {
        rc = (int)0x80000041u;
        goto out_unlock;
    }
    const char *b0 = *(const char * const *)(pi_dst + 4u);
    const char *b1 = *(const char * const *)(pi_src + 4u);
    if (!b0 || !b0[0] || (pi_dst[2] & 4u) || !b1 || !b1[0] || (pi_src[2] & 4u)) {
        rc = (int)0x80000041u;
        goto out_unlock;
    }

    {
        typedef void (*pre_fn_t)(void *, uint32_t);
        typedef int  (*post_fn_t)(void *);
        typedef void (*ntf_fn_t)(void *, void *);
        volatile uint16_t *p_flg = (volatile uint16_t *)(db + 8u);
        pre_fn_t pre_fn = *(pre_fn_t *)(db + 0x58e0u);
        if (pre_fn && !(*p_flg & 0x10u)) {
            pre_fn(drv, 0x2b2bu);
            *p_flg = (uint16_t)(*p_flg | 0x10u);
        }

        g_rl_r32_fsys.set_ctx(*(void **)(db + 0x0250u));
        *(volatile uint8_t *)(db + 0x0254u) = 0u;
        volatile uint32_t *p_cancel = (volatile uint32_t *)(db + 0x57f4u);
        if (*p_cancel != 0u) {
            rc = (int)*p_cancel;
            *p_cancel = 0u;
            goto out_unlock;
        }

        const char *dst_c = (const char *)(pi_dst + 8u);
        const char *src_c = (const char *)(pi_src + 8u);
        prc = g_rl_r32_fsys.pf2_comb(dst_c, src_c);
        if (*p_cancel != 0u) {
            rc = (int)*p_cancel;
            *p_cancel = 0u;
            goto out_unlock;
        }
        if (prc == 0) {
            rc = 0;
            post_fn_t post_fn = *(post_fn_t *)(db + 0x58e4u);
            if (post_fn) {
                int frc = post_fn(drv);
                if (frc < 0) rc = frc;
            }
            ntf_fn_t ntf_fn = *(ntf_fn_t *)(db + 0x58dcu);
            if (rc == 0 && ntf_fn && ((*p_flg & 0x18u) == 0x10u)) {
                uint8_t dev_info[0x40];
                struct { void *dev; uint32_t a4; uint32_t a8; uint8_t fs; uint8_t pad[3]; } narg;
                memset(dev_info, 0, sizeof(dev_info));
                narg.dev = (g_rl_r32_fsys.getdev && g_rl_r32_fsys.getdev(drv, dev_info) >= 0)
                           ? (void *)dev_info : NULL;
                narg.a4 = *(const uint32_t *)(db + 0x0e14u);
                narg.a8 = *(const uint32_t *)(db + 0x0e18u);
                narg.fs = *(const uint8_t *)(db + 0x0de8u);
                narg.pad[0] = narg.pad[1] = narg.pad[2] = 0u;
                ntf_fn(drv, &narg);
                *p_flg = (uint16_t)(*p_flg & ~0x18u);
            }
        } else {
            perr = g_rl_r32_fsys.pf2_err ? g_rl_r32_fsys.pf2_err() : -1;
            rc = (int)0x80000080u;
        }
    }

out_unlock:
    g_rl_r32_fsys.unlock_mtx(mtx);
    if (rc == 0) {
        size_t dn = strlen(dst_path);
        if (dn >= 4u && dst_path[dn - 4u] == '.' &&
            (dst_path[dn - 3u] == 'M' || dst_path[dn - 3u] == 'm') &&
            (dst_path[dn - 2u] == 'P' || dst_path[dn - 2u] == 'p') &&
            dst_path[dn - 1u] == '4') {
            sync();
        }
    }
    logf_("RL_R32_FSYS_COMBINE: '%s' + '%s' -> prc=%d perr=%d rc=0x%x dt=%llums",
          dst_path, src_path, prc, perr, (unsigned)rc, (unsigned long long)(g5_msec_now() - t0));
    return rc;
}

static __attribute__((noinline)) void rl_r32_install_fsys_combine(uintptr_t mp5_base)
{
    if (mp5_base) {
        hook_got_slot(mp5_base, 0x00285c40u, (void *)rl_r32_hook_fsys_combine, "mp5 GOT[Fsys_Combine:pf2]");
    }
    g_rl_r57_orig_mcmn_str = (rl_r57_mcmn_str_fn_t)dlsym(RTLD_DEFAULT, "mcmn_log_record_string");
    uintptr_t fsys_base = get_module_base_maps("libInfraFsys.so");
    if (fsys_base && g_rl_r57_orig_mcmn_str) {
        hook_got_slot(fsys_base, 0x0006fd64u, (void *)rl_r57_wrap_mcmn_log_str, "libInfraFsys GOT[mcmn_log_record_string]");
    }
    logf_("RL_R57_FSYS_GUARD: fsys_base=0x%lx orig_mcmn_str=%p",
          (unsigned long)fsys_base, (void *)g_rl_r57_orig_mcmn_str);
}

#endif /* ZVE10_RAMLIVE */
#endif /* ASTRA_RAMLIVE_R32_FSYS_H */
