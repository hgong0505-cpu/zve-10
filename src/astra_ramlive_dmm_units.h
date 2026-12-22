#ifndef ASTRA_RAMLIVE_DMM_UNITS_H
#define ASTRA_RAMLIVE_DMM_UNITS_H

/*
 * astra_ramlive_dmm_units.h —— ZV-E10 纯内存态 [4.5/5] 四代直连 DMM 残留独占句柄释放模块
 *
 * 判据（这段代码证明什么）：
 *   1. 经第 11/12/18b 轮真机 +20s SIGUSR2 栈回溯、实机 /proc/udm/dmm_units(2) 与 appFw.so 反汇编实证：
 *      - screen_reader 后 0x060e154 申请 2 槽 0x000002d1 (0x10000 B, Extent 00de/00df, client=0029610c)；
 *      - model_start (0x1d11988) 申请 1 槽 0x000003f0 (0x18800 B, Extent 0175, client=01076110)；
 *      - sequence_mode_transition -> common_preparation_sequence_of_face_registration (0x02a85280)
 *        以 timeout=-1 申请 0x000001d9 (0x64000 B, 00bc)、0x000001da (0x0c800 B, 00bd)、
 *        0x000001db (0x0d100 B, 00be)，三者均被四代 client=01386100 独占 (alloc=1, open=0, rdv=0，
 *        零内核映射)，致 sid=0x22 永久死锁于 appFw+0x02b74154、sequence_start_ee 0 次执行；
 *   2. 经内核 dmm.ko (dmm_ctrl_FreeUnitHdlr @ 0x5b98) 逐指令核验：cmd=4, mode=(open>0?2:0) 不校验
 *      client QID、无 BUG()；本模块以 open()+4KB read() 读取 /proc/udm/dmm_units，
 *      严格白名单校验 type+size+alloc==1+rdv==0 后释放，搭配 2000ms 有限超时收包，零写闪存。
 */
#ifdef ZVE10_RAMLIVE

#define RAMLIVE_DMM_QID         0x0061003cu
#define RAMLIVE_DMM_MSG_SZ      0x18u
#define RAMLIVE_DMM_UNITS_PROC  "/proc/udm/dmm_units"
#define RAMLIVE_DMM_TYPE_02D1   0x000002d1u
#define RAMLIVE_DMM_SIZE_02D1   0x00010000u
#define RAMLIVE_DMM_TYPE_03F0   0x000003f0u
#define RAMLIVE_DMM_SIZE_03F0   0x00018800u
#define RAMLIVE_DMM_TYPE_01D9   0x000001d9u
#define RAMLIVE_DMM_SIZE_01D9   0x00064000u
#define RAMLIVE_DMM_TYPE_01DA   0x000001dau
#define RAMLIVE_DMM_SIZE_01DA   0x0000c800u
#define RAMLIVE_DMM_TYPE_01DB   0x000001dbu
#define RAMLIVE_DMM_SIZE_01DB   0x0000d100u
#define RAMLIVE_DMM_TYPE_214E17 0x00214e17u
#define RAMLIVE_DMM_SIZE_214E17 0x00000a00u
#define RAMLIVE_DMM_MAX_MATCH   12

static inline int rl_dmm_unit_is_target(uint32_t type, uint32_t size)
{
    if (type == RAMLIVE_DMM_TYPE_02D1 && size == RAMLIVE_DMM_SIZE_02D1) return 1;
    if (type == RAMLIVE_DMM_TYPE_03F0 && size == RAMLIVE_DMM_SIZE_03F0) return 1;
    if (type == RAMLIVE_DMM_TYPE_01D9 && size == RAMLIVE_DMM_SIZE_01D9) return 1;
    if (type == RAMLIVE_DMM_TYPE_01DA && size == RAMLIVE_DMM_SIZE_01DA) return 1;
    if (type == RAMLIVE_DMM_TYPE_01DB && size == RAMLIVE_DMM_SIZE_01DB) return 1;
    if (type == RAMLIVE_DMM_TYPE_214E17 && size == RAMLIVE_DMM_SIZE_214E17) return 1;
    return 0;
}

static inline int rl_dmm_unit_is_single_slot(uint32_t type)
{
    return (type == RAMLIVE_DMM_TYPE_03F0 || type == RAMLIVE_DMM_TYPE_01D9 ||
            type == RAMLIVE_DMM_TYPE_01DA || type == RAMLIVE_DMM_TYPE_01DB ||
            type == RAMLIVE_DMM_TYPE_214E17);
}

typedef uint32_t (*rl_osal_subsys_fn_t)(void);
typedef int (*rl_osal_dyn_id_fn_t)(uint32_t flag, uint32_t subsys, uintptr_t arg);
typedef int (*rl_osal_snd_msg_fn_t)(uint32_t qid, void *msg);
typedef int (*rl_osal_rcv_tmo_fn_t)(uint32_t qid, void **out_msg, int32_t tmo_ms);

typedef struct {
    uint32_t handle;
    uint32_t type;
    uint32_t status;
    uint32_t alloc_cnt;
    uint32_t open_cnt;
    uint32_t rdv_cnt;
    uint32_t addr;
    uint32_t size;
} rl_dmm_unit_t;

static int rl_parse_hex_tok(const char **pp, uint32_t *out)
{
    const char *p = *pp;
    while (*p == ' ' || *p == '\t') p++;
    if (!*p || *p == '\r' || *p == '\n') return 0;
    const char *s = p;
    while ((*p >= '0' && *p <= '9') || (*p >= 'a' && *p <= 'f') || (*p >= 'A' && *p <= 'F')) p++;
    if (p == s || (*p != '\0' && *p != ' ' && *p != '\t' && *p != '\r' && *p != '\n')) return 0;
    *out = (uint32_t)strtoul(s, NULL, 16);
    *pp = p;
    return 1;
}

static int rl_parse_dmm_units_02d1(const char *path, rl_dmm_unit_t *out, int max_ent, size_t *out_bytes)
{
    if (out_bytes) *out_bytes = 0u;
    int fd = open(path, O_RDONLY);
    if (fd < 0) return -1;
    const size_t cap = 32768u;
    char *buf = (char *)malloc(cap);
    if (!buf) {
        close(fd);
        return -2;
    }
    /* 内核 dmm_udm_procfs_ReadUnits 要求单次 read >= 4096 B，避免 stdio 1KB 分片提前置 eof */
    size_t total = 0u;
    while (total + 4096u < cap) {
        ssize_t r = read(fd, buf + total, 4096u);
        if (r <= 0) break;
        total += (size_t)r;
    }
    close(fd);
    buf[total] = '\0';
    if (out_bytes) *out_bytes = total;

    int cnt = 0;
    char *cur = buf;
    while (*cur) {
        char *eol = strchr(cur, '\n');
        if (eol) *eol = '\0';
        const char *p = cur;
        uint32_t cols[10];
        int ok = 1;
        for (int i = 0; i < 10; i++) {
            if (!rl_parse_hex_tok(&p, &cols[i])) { ok = 0; break; }
        }
        if (ok && rl_dmm_unit_is_target(cols[1], cols[9]) && cnt < max_ent) {
            out[cnt].handle    = cols[0];
            out[cnt].type      = cols[1];
            out[cnt].status    = cols[2];
            out[cnt].alloc_cnt = cols[3];
            out[cnt].open_cnt  = cols[4];
            out[cnt].rdv_cnt   = cols[5];
            out[cnt].addr      = cols[8];
            out[cnt].size      = cols[9];
            cnt++;
        }
        if (!eol) break;
        cur = eol + 1;
    }
    free(buf);
    return cnt;
}

static int rl_dmm_free_direct_once(rl_osal_subsys_fn_t pSubsys,
                                   rl_osal_dyn_id_fn_t pDynId,
                                   rl_osal_valloc_wait_fn_t pValloc,
                                   rl_osal_snd_msg_fn_t pSnd,
                                   rl_osal_rcv_tmo_fn_t pRcv,
                                   rl_osal_free_msg_fn_t pFree,
                                   uint32_t handle, uint32_t open_cnt,
                                   uint16_t *out_stat, int16_t *out_raw)
{
    if (out_stat) *out_stat = 0xffffu;
    if (out_raw)  *out_raw  = -1;

    uint32_t reply_qid = 0u;
    uint32_t subsys = pSubsys();
    int drc = pDynId(0x2au, subsys, (uintptr_t)&reply_qid);
    if (drc != 0 || reply_qid == 0u) return (drc != 0) ? drc : -11;

    void *msg = NULL;
    int vrc = pValloc(RAMLIVE_DMM_QID, &msg, RAMLIVE_DMM_MSG_SZ, 1u);
    if (vrc != 0 || !msg) {
        (void)pDynId(0x4au, 0u, (uintptr_t)reply_qid);
        return (vrc != 0) ? vrc : -12;
    }

    memset(msg, 0, RAMLIVE_DMM_MSG_SZ);
    *(uint32_t *)((uintptr_t)msg - 4u)    = reply_qid;
    *(uint16_t *)((uintptr_t)msg + 0u)    = 4u; /* cmd=4: dmm_ctrl_FreeUnitHdlr */
    *(uint16_t *)((uintptr_t)msg + 2u)    = (uint16_t)(handle & 0xffffu);
    *(uint16_t *)((uintptr_t)msg + 0x14u) = (uint16_t)(reply_qid & 0xffffu);
    *(uint16_t *)((uintptr_t)msg + 0x16u) = (open_cnt > 0u) ? 2u : 0u; /* mode=2: Close+Free */

    int src = pSnd(RAMLIVE_DMM_QID, msg);
    if (src != 0) {
        (void)pFree(RAMLIVE_DMM_QID, msg);
        (void)pDynId(0x4au, 0u, (uintptr_t)reply_qid);
        return src;
    }

    void *rep = NULL;
    int rrc = pRcv(reply_qid, &rep, 2000);
    int rc = rrc;
    if (rrc == 0 && rep) {
        uint16_t st = *(const uint16_t *)((uintptr_t)rep + 2u);
        int16_t  rw = *(const int16_t  *)((uintptr_t)rep + 0x0au);
        if (out_stat) *out_stat = st;
        if (out_raw)  *out_raw  = rw;
        (void)pFree(reply_qid, rep);
        rc = (st == 0u && rw == 0) ? 0 : (int)rw;
    }
    (void)pDynId(0x4au, 0u, (uintptr_t)reply_qid);
    return rc;
}

static void ramlive_release_g4_direct_dmm_units(void)
{
    uint64_t t0 = g5_msec_now();
    rl_osal_subsys_fn_t      pSubsys = (rl_osal_subsys_fn_t)dlsym(RTLD_DEFAULT, "osal_subsystem_id");
    rl_osal_dyn_id_fn_t      pDynId  = (rl_osal_dyn_id_fn_t)dlsym(RTLD_DEFAULT, "osal_dynamic_id");
    rl_osal_valloc_wait_fn_t pValloc = (rl_osal_valloc_wait_fn_t)dlsym(RTLD_DEFAULT, "osal_valloc_msg_wait");
    rl_osal_snd_msg_fn_t     pSnd    = (rl_osal_snd_msg_fn_t)dlsym(RTLD_DEFAULT, "osal_snd_msg");
    rl_osal_rcv_tmo_fn_t     pRcv    = (rl_osal_rcv_tmo_fn_t)dlsym(RTLD_DEFAULT, "osal_rcv_msg_tmo");
    rl_osal_free_msg_fn_t    pFree   = (rl_osal_free_msg_fn_t)dlsym(RTLD_DEFAULT, "osal_free_msg");
    if (!pSubsys || !pDynId || !pValloc || !pSnd || !pRcv || !pFree) {
        logf_("RAMLIVE_DMM_UNIT_RELEASE WARN: OSAL 符号缺失 sub=%p dyn=%p val=%p snd=%p rcv=%p free=%p",
              (void *)pSubsys, (void *)pDynId, (void *)pValloc, (void *)pSnd, (void *)pRcv, (void *)pFree);
        return;
    }

    rl_dmm_unit_t ents[RAMLIVE_DMM_MAX_MATCH];
    size_t b0 = 0u, b1 = 0u;
    int n = rl_parse_dmm_units_02d1(RAMLIVE_DMM_UNITS_PROC, ents, RAMLIVE_DMM_MAX_MATCH, &b0);
    if (n <= 0) {
        logf_("RAMLIVE_DMM_UNIT_RELEASE: %s 未发现 0x02d1/0x03f0/0x01d9..db 残留 (n=%d bytes=%u)，跳过",
              RAMLIVE_DMM_UNITS_PROC, n, (unsigned)b0);
        return;
    }

    int prev_defer = __atomic_exchange_n(&g_ramlive_defer_fsync, 1, __ATOMIC_ACQ_REL);
    int freed = 0, failed = 0;
    for (int i = 0; i < n; i++) {
        if (ents[i].alloc_cnt < 1u || ents[i].alloc_cnt > 8u ||
            ents[i].open_cnt > ents[i].alloc_cnt || ents[i].rdv_cnt != 0u ||
            !rl_dmm_unit_is_target(ents[i].type, ents[i].size)) {
            logf_("RAMLIVE_DMM_UNIT_RELEASE: 跳过异常条目 hdl=0x%04x type=0x%08x alloc=%u open=%u rdv=%u size=0x%x",
                  ents[i].handle, ents[i].type, ents[i].alloc_cnt, ents[i].open_cnt, ents[i].rdv_cnt, ents[i].size);
            failed++;
            continue;
        }
        /*
         * 经 nflasha15.bin:/kmod/dmm.ko 反汇编实证 (dmm_ctrl_FreeUnitHdlr@0x5b98, Close@0x8bc8, Free@0x8cbc)：
         * 四代非 USB 实时取景态下 0x000001db 为 alloc_cnt=2, open_cnt=1；
         * 每次 mode=2 递减 1 次 open_cnt 与 1 次 alloc_cnt，open_cnt 归零后以 mode=0 递减剩余 alloc_cnt 直至释放 Extent。
         */
        uint16_t st = 0xffffu;
        int16_t  rw = -1;
        int      rc = 0;
        uint32_t rem_open = ents[i].open_cnt;
        for (uint32_t step = 0u; step < ents[i].alloc_cnt; step++) {
            uint32_t step_open = (rem_open > 0u) ? 1u : 0u;
            rc = rl_dmm_free_direct_once(pSubsys, pDynId, pValloc, pSnd, pRcv, pFree,
                                         ents[i].handle, step_open, &st, &rw);
            if (rem_open > 0u) rem_open--;
            if (rc != 0) break;
        }
        if (rc == 0) freed++;
        else         failed++;
        logf_("RAMLIVE_DMM_UNIT_RELEASE: free hdl=0x%04x type=0x%08x addr=0x%08x size=0x%x alloc=%u open=%u -> rc=%d st=0x%x raw=%d",
              ents[i].handle, ents[i].type, ents[i].addr, ents[i].size,
              ents[i].alloc_cnt, ents[i].open_cnt, rc, (unsigned)st, (int)rw);
    }

    rl_dmm_unit_t after[RAMLIVE_DMM_MAX_MATCH];
    int rem = rl_parse_dmm_units_02d1(RAMLIVE_DMM_UNITS_PROC, after, RAMLIVE_DMM_MAX_MATCH, &b1);
    __atomic_store_n(&g_ramlive_defer_fsync, prev_defer, __ATOMIC_RELEASE);
    logf_("RAMLIVE_HANDOFF [4.5/5]: RAMLIVE_DMM_UNIT_RELEASE 完成 found=%d freed=%d fail=%d remain=%d bytes=%u->%u elapsed=%llums",
          n, freed, failed, rem, (unsigned)b0, (unsigned)b1, (unsigned long long)(g5_msec_now() - t0));
}

/* H17: STR 唤醒重入 model_start(0x03f0)/EE(0x01d9..db) 前回收单槽残留句柄，根除 timeout=-1 自锁 */
static int ramlive_release_single_dmm_unit_if_held(uint32_t req_type)
{
    if (!rl_dmm_unit_is_single_slot(req_type)) return 0;
    rl_osal_subsys_fn_t      pSubsys = (rl_osal_subsys_fn_t)dlsym(RTLD_DEFAULT, "osal_subsystem_id");
    rl_osal_dyn_id_fn_t      pDynId  = (rl_osal_dyn_id_fn_t)dlsym(RTLD_DEFAULT, "osal_dynamic_id");
    rl_osal_valloc_wait_fn_t pValloc = (rl_osal_valloc_wait_fn_t)dlsym(RTLD_DEFAULT, "osal_valloc_msg_wait");
    rl_osal_snd_msg_fn_t     pSnd    = (rl_osal_snd_msg_fn_t)dlsym(RTLD_DEFAULT, "osal_snd_msg");
    rl_osal_rcv_tmo_fn_t     pRcv    = (rl_osal_rcv_tmo_fn_t)dlsym(RTLD_DEFAULT, "osal_rcv_msg_tmo");
    rl_osal_free_msg_fn_t    pFree   = (rl_osal_free_msg_fn_t)dlsym(RTLD_DEFAULT, "osal_free_msg");
    if (!pSubsys || !pDynId || !pValloc || !pSnd || !pRcv || !pFree) return 0;
    rl_dmm_unit_t ents[RAMLIVE_DMM_MAX_MATCH];
    int n = rl_parse_dmm_units_02d1(RAMLIVE_DMM_UNITS_PROC, ents, RAMLIVE_DMM_MAX_MATCH, NULL);
    int freed = 0;
    for (int i = 0; i < n; i++) {
        if (ents[i].type != req_type || ents[i].alloc_cnt < 1u || ents[i].alloc_cnt > 8u ||
            ents[i].open_cnt > ents[i].alloc_cnt || ents[i].rdv_cnt != 0u) continue;
        uint16_t st = 0xffffu; int16_t rw = -1; int rc = 0; uint32_t rem_open = ents[i].open_cnt;
        for (uint32_t s = 0u; s < ents[i].alloc_cnt; s++) {
            rc = rl_dmm_free_direct_once(pSubsys, pDynId, pValloc, pSnd, pRcv, pFree,
                                         ents[i].handle, (rem_open > 0u) ? 1u : 0u, &st, &rw);
            if (rem_open > 0u) rem_open--;
            if (rc != 0) break;
        }
        if (rc == 0) freed++;
        logf_("RAMLIVE_DMM_WAKE_RECLAIM: free hdl=0x%04x type=0x%08x addr=0x%08x alloc=%u open=%u -> rc=%d st=0x%x raw=%d",
              ents[i].handle, ents[i].type, ents[i].addr, ents[i].alloc_cnt, ents[i].open_cnt, rc, (unsigned)st, (int)rw);
    }
    return freed;
}

#endif /* ZVE10_RAMLIVE */
#endif /* ASTRA_RAMLIVE_DMM_UNITS_H */
