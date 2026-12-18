#ifndef ASTRA_RAMLIVE_DMM_H
#define ASTRA_RAMLIVE_DMM_H

/*
 * astra_ramlive_dmm.h —— ZV-E10 纯内存态 [4.5/5] 四代 grm_ma 残留 DMM 内存区精准释放模块
 *
 * 判据（这段代码证明什么）：
 *   1. 经第 7/9 轮真机实测与 /proc/udm/ma_memspace_info、dmm_units 及 grm_ma.ko/libOb5.so 反汇编实证：
 *      四代 grm_term 中 FbPool::term 为空实现，致 2 槽 0x0004092e (0x96000) OSD 帧缓冲（Extent 0033/0034）
 *      与 mpMemoryHeap/mpMemoryHeap2/mpTextHeap（合计 0x7a0000 占满 Extent 0030）在 rm_exit 后仍以 refs=1 残留，
 *      直接阻塞五代 uxengine_init2 与 initializeArena；而独立 Extent 002f 的 gl_common (0x02000000) 仍含 chunk=70
 *      且 libOb5:dmp_allocator_lib_injS 通过 ma_findbyname 零毫秒复用，必须保留不关闭；
 *   2. 本模块在 rm_exit 后实时解析 /proc/udm/ma_memspace_info（含 chunk 字段），仅对白名单匹配的 5 项四代条目：
 *      - 若 type==monolithic 且 chunk==1，先发送原生 cmd=10 (ma_free_impl, out_rc@+0x10) 清零 chunk，
 *        防止直接关闭触发 ma_destroy_mspace_wrapper+0x24 (0x09ec) __bug_noarg 保护复位；
 *      - 再按 refs 次数发送原生 cmd=2 (ma_dmm_close_impl, out_rc@+0x08) 至 qid=0x014c0424，全程零写闪存。
 */
#ifdef ZVE10_RAMLIVE

#define RAMLIVE_MA_QID      0x014c0424u
#define RAMLIVE_MA_MSG_SZ   0x2cu
#define RAMLIVE_MA_PROC     "/proc/udm/ma_memspace_info"
#define RAMLIVE_MA_MAX_ENT  16

typedef int (*rl_osal_valloc_wait_fn_t)(uint32_t qid, void **out_msg, uint32_t sz, uint32_t flag);
typedef int (*rl_osal_snd_sync_fn_t)(uint32_t qid, void *msg);
typedef int (*rl_osal_free_msg_fn_t)(uint32_t qid, void *msg);

typedef struct {
    uint32_t ptr;
    uint32_t uhdl;
    uint32_t phys;
    uint32_t size;
    int      refs;
    int      chunk;
    int      has_ptr;
    char     name[32];
    char     type[16];
} rl_ma_entry_t;

static void rl_trim_copy(char *dst, size_t dst_sz, const char *src)
{
    while (*src == ' ' || *src == '\t') src++;
    size_t n = 0;
    while (src[n] && src[n] != '\r' && src[n] != '\n' && n + 1u < dst_sz) {
        dst[n] = src[n];
        n++;
    }
    while (n > 0 && (dst[n - 1] == ' ' || dst[n - 1] == '\t')) n--;
    dst[n] = '\0';
}

static int rl_parse_ma_memspace_info(rl_ma_entry_t *out, int max_ent)
{
    int fd = open(RAMLIVE_MA_PROC, O_RDONLY);
    if (fd < 0) return -1;
    char buf[8192];
    size_t total = 0;
    while (total + 1u < sizeof(buf)) {
        ssize_t r = read(fd, buf + total, sizeof(buf) - 1u - total);
        if (r <= 0) break;
        total += (size_t)r;
    }
    close(fd);
    buf[total] = '\0';

    int cnt = 0;
    rl_ma_entry_t cur;
    memset(&cur, 0, sizeof(cur));
    char *p = buf;
    while (*p) {
        char *eol = strchr(p, '\n');
        if (eol) *eol = '\0';
        char *s = p;
        while (*s == ' ' || *s == '\t') s++;
        if (strncmp(s, "[Memspace info]", 15) == 0) {
            if (cur.has_ptr && cnt < max_ent) out[cnt++] = cur;
            memset(&cur, 0, sizeof(cur));
        } else if (strncmp(s, "ptr:", 4) == 0) {
            cur.ptr = (uint32_t)strtoul(s + 4, NULL, 0);
            cur.has_ptr = (cur.ptr != 0u);
        } else if (strncmp(s, "name:", 5) == 0) {
            rl_trim_copy(cur.name, sizeof(cur.name), s + 5);
        } else if (strncmp(s, "refs:", 5) == 0) {
            cur.refs = (int)strtol(s + 5, NULL, 10);
        } else if (strncmp(s, "uhdl:", 5) == 0) {
            cur.uhdl = (uint32_t)strtoul(s + 5, NULL, 0);
        } else if (strncmp(s, "phys:", 5) == 0) {
            cur.phys = (uint32_t)strtoul(s + 5, NULL, 0);
        } else if (strncmp(s, "size:", 5) == 0) {
            cur.size = (uint32_t)strtoul(s + 5, NULL, 0);
        } else if (strncmp(s, "chunk:", 6) == 0) {
            cur.chunk = (int)strtol(s + 6, NULL, 10);
        } else if (strncmp(s, "type:", 5) == 0) {
            rl_trim_copy(cur.type, sizeof(cur.type), s + 5);
        }
        if (!eol) break;
        p = eol + 1;
    }
    if (cur.has_ptr && cnt < max_ent) out[cnt++] = cur;
    return cnt;
}

static int rl_dmm_is_g4_target(const rl_ma_entry_t *e)
{
    if (!e->has_ptr || e->ptr < 0x40000000u || e->refs < 1 || e->refs > 8) return 0;
    if (strcmp(e->name, "[NULL]") == 0 && e->size == 0x00096000u && strcmp(e->type, "monolithic") == 0) return 1;
    if (strcmp(e->name, "mpMemoryHeap") == 0  && e->size == 0x00400000u) return 1;
    if (strcmp(e->name, "mpMemoryHeap2") == 0 && e->size == 0x001a0000u) return 1;
    if (strcmp(e->name, "mpTextHeap") == 0    && e->size == 0x00200000u) return 1;
    /* gl_common (0x02000000, Extent 002f) 保留供 libOb5:dmp_allocator_lib_injS 零毫秒复用 */
    return 0;
}

static int rl_dmm_free_mono(rl_osal_valloc_wait_fn_t pValloc,
                            rl_osal_snd_sync_fn_t pSndSync,
                            rl_osal_free_msg_fn_t pFree,
                            uint32_t kptr, uint32_t phys, int32_t *out_ma_rc)
{
    void *msg = NULL;
    int vrc = pValloc(RAMLIVE_MA_QID, &msg, RAMLIVE_MA_MSG_SZ, 1u);
    if (vrc != 0 || !msg) return (vrc != 0) ? vrc : -10;

    memset(msg, 0, RAMLIVE_MA_MSG_SZ);
    *(uint32_t *)((uintptr_t)msg - 4u)  = RAMLIVE_MA_QID;
    *(uint16_t *)((uintptr_t)msg + 0u)  = 10u; /* cmd=10: ma_free_impl (r0=msg+4, r1=msg+0x10) */
    *(uint32_t *)((uintptr_t)msg + 4u)  = kptr;
    *(uint32_t *)((uintptr_t)msg + 8u)  = phys;
    *(int32_t  *)((uintptr_t)msg + 16u) = -1;

    int src = pSndSync(RAMLIVE_MA_QID, msg);
    int32_t ma_rc = *(const int32_t *)((uintptr_t)msg + 16u);
    (void)pFree(RAMLIVE_MA_QID, msg);
    if (out_ma_rc) *out_ma_rc = ma_rc;
    return (src != 0) ? src : (int)ma_rc;
}

static int rl_dmm_close_once(rl_osal_valloc_wait_fn_t pValloc,
                             rl_osal_snd_sync_fn_t pSndSync,
                             rl_osal_free_msg_fn_t pFree,
                             uint32_t kptr, int32_t *out_ma_rc)
{
    void *msg = NULL;
    int vrc = pValloc(RAMLIVE_MA_QID, &msg, RAMLIVE_MA_MSG_SZ, 1u);
    if (vrc != 0 || !msg) return (vrc != 0) ? vrc : -10;

    memset(msg, 0, RAMLIVE_MA_MSG_SZ);
    *(uint32_t *)((uintptr_t)msg - 4u) = RAMLIVE_MA_QID;
    *(uint16_t *)((uintptr_t)msg + 0u) = 2u; /* cmd=2: ma_dmm_close_impl */
    *(uint32_t *)((uintptr_t)msg + 4u) = kptr;
    *(int32_t  *)((uintptr_t)msg + 8u) = -1;

    int src = pSndSync(RAMLIVE_MA_QID, msg);
    int32_t ma_rc = *(const int32_t *)((uintptr_t)msg + 8u);
    (void)pFree(RAMLIVE_MA_QID, msg);
    if (out_ma_rc) *out_ma_rc = ma_rc;
    return (src != 0) ? src : (int)ma_rc;
}

static void ramlive_release_g4_dmm_pools(void)
{
    uint64_t t0 = g5_msec_now();
    rl_osal_valloc_wait_fn_t pValloc  = (rl_osal_valloc_wait_fn_t)dlsym(RTLD_DEFAULT, "osal_valloc_msg_wait");
    rl_osal_snd_sync_fn_t    pSndSync = (rl_osal_snd_sync_fn_t)dlsym(RTLD_DEFAULT, "osal_snd_sync_msg");
    rl_osal_free_msg_fn_t    pFree    = (rl_osal_free_msg_fn_t)dlsym(RTLD_DEFAULT, "osal_free_msg");
    if (!pValloc || !pSndSync || !pFree) {
        logf_("RAMLIVE_DMM_RELEASE WARN: OSAL 符号缺失 valloc=%p snd=%p free=%p",
              (void *)pValloc, (void *)pSndSync, (void *)pFree);
        return;
    }

    rl_ma_entry_t ents[RAMLIVE_MA_MAX_ENT];
    int n = rl_parse_ma_memspace_info(ents, RAMLIVE_MA_MAX_ENT);
    if (n <= 0) {
        logf_("RAMLIVE_DMM_RELEASE: %s 解析结果 n=%d，跳过", RAMLIVE_MA_PROC, n);
        return;
    }

    /* 合并批量明细为单次 fsync，保持 rm_exit -> _Z4MainPv 窗口 < 5ms 增量 */
    int prev_defer = __atomic_exchange_n(&g_ramlive_defer_fsync, 1, __ATOMIC_ACQ_REL);
    int matched = 0, closed = 0, failed = 0;
    for (int i = 0; i < n; i++) {
        if (!rl_dmm_is_g4_target(&ents[i])) {
            logf_("RAMLIVE_DMM_RELEASE: 保留非白名单条目 ptr=0x%08x name=%s refs=%d uhdl=0x%04x size=0x%x",
                  ents[i].ptr, ents[i].name, ents[i].refs, ents[i].uhdl, ents[i].size);
            continue;
        }
        int dup = 0;
        for (int j = 0; j < i; j++) {
            if (ents[j].ptr == ents[i].ptr) { dup = 1; break; }
        }
        if (dup) continue;
        matched++;
        int is_mono = (strcmp(ents[i].type, "monolithic") == 0);
        if (is_mono && ents[i].chunk == 1) {
            int32_t free_ma_rc = -1;
            int frc = rl_dmm_free_mono(pValloc, pSndSync, pFree, ents[i].ptr, ents[i].phys, &free_ma_rc);
            logf_("RAMLIVE_DMM_RELEASE: free_mono ptr=0x%08x phys=0x%08x chunk=%d -> rc=%d ma_rc=%d",
                  ents[i].ptr, ents[i].phys, ents[i].chunk, frc, (int)free_ma_rc);
            if (frc != 0 || free_ma_rc != 0) {
                failed++;
                continue;
            }
        } else if (is_mono && ents[i].chunk != 0) {
            logf_("RAMLIVE_DMM_RELEASE: 跳过异常 monolithic chunk=%d ptr=0x%08x", ents[i].chunk, ents[i].ptr);
            failed++;
            continue;
        }
        int ok = 1;
        int32_t last_ma_rc = 0;
        int last_rc = 0;
        for (int r = 0; r < ents[i].refs; r++) {
            last_rc = rl_dmm_close_once(pValloc, pSndSync, pFree, ents[i].ptr, &last_ma_rc);
            if (last_rc != 0) { ok = 0; break; }
        }
        if (ok) closed++;
        else    failed++;
        logf_("RAMLIVE_DMM_RELEASE: close ptr=0x%08x name=%s uhdl=0x%04x phys=0x%08x size=0x%x refs=%d chunk=%d -> rc=%d ma_rc=%d",
              ents[i].ptr, ents[i].name, ents[i].uhdl, ents[i].phys, ents[i].size,
              ents[i].refs, ents[i].chunk, last_rc, (int)last_ma_rc);
    }

    rl_ma_entry_t after[RAMLIVE_MA_MAX_ENT];
    int rem = rl_parse_ma_memspace_info(after, RAMLIVE_MA_MAX_ENT);
    __atomic_store_n(&g_ramlive_defer_fsync, prev_defer, __ATOMIC_RELEASE);
    logf_("RAMLIVE_HANDOFF [4.5/5]: RAMLIVE_DMM_RELEASE 完成 total=%d matched=%d closed=%d fail=%d remain=%d elapsed=%llums",
          n, matched, closed, failed, rem, (unsigned long long)(g5_msec_now() - t0));
}

#endif /* ZVE10_RAMLIVE */
#endif /* ASTRA_RAMLIVE_DMM_H */
