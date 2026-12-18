#ifndef ASTRA_RAMLIVE_R28_MOVIEREC_H
#define ASTRA_RAMLIVE_R28_MOVIEREC_H

/*
 * astra_ramlive_r28_movierec.h —— R28 录像参数单卡纠偏与 EnterRec->RecStart->RecStop 全链观测
 *
 * 这段代码证明什么：
 *   1. 反汇编 appFw.so (+0x02b8af3c..0x02b8af96) 与 libmp5.so (CheckMovieRecParam +0x000d4708) 证实：
 *      - g4host_bridge_media.h 将 0x02b8af5e (bne -> nop) 后落入 r1==2 双卡同录分支，导致单卡
 *        ZV-E10 (r1=0, mediaId[1]=0xffffffff) 产出 simulRec(+0x0c)=1, isolate(+0x38)=1, +0x28=0；
 *      - CheckMovieRecParam 首条判据 (err 0x401) 要求 simulRec==0 或 (+0x28-1U)<3，致 +0x0c=1,+0x28=0
 *        在 SetEnterRecInfo 与 SetRecStartInfo 双双返回 rc=3 (EnterRec->rc=2, RecStart->rc=3)；
 *   2. Hook appFw GOT[mpr::SetMovieRecParam] (0x0377b654)：按单卡真实布局清零双卡标志
 *      (+0x00 relayRec, +0x0c simulRec, +0x24 allowRecord, +0x28, +0x38 isolate)，调用实机
 *      libmp5:_ZN3mpr18CheckMovieRecParamERNS_13movieRecParamE (+0x000d4709) 复核通过并放行全链观测。
 */
#ifdef ZVE10_RAMLIVE

#include <stdint.h>
#include <stddef.h>
#include <string.h>

typedef int      (*rl_r28_set_mrp_fn_t)(const void *param);
typedef int      (*rl_r28_chk_mrp_fn_t)(void *param);
typedef int      (*rl_r28_prep_rec_fn_t)(const void *in_p, void *out_p);
typedef int      (*rl_r28_rec_in_fn_t)(const void *in_p);
typedef uint32_t (*rl_r28_get_dmm_fn_t)(uint32_t *info);
typedef int      (*rl_r28_alloc_dmm_fn_t)(int mode_id, uint32_t *out_flags, void *buf_tbl);
typedef int      (*rl_r28_slot_info_fn_t)(void *info);
typedef int      (*rl_r28_set_start_fn_t)(const void *in_p, void *info);
typedef int      (*rl_r28_get_path_fn_t)(void *mrp, uint32_t *slots, uint32_t nslots,
                                         uint32_t v4, void *seq_info, uint32_t v6);
typedef void     (*rl_r28_enq_open_fn_t)(void *info);
typedef void     (*rl_r28_enq_start_fn_t)(void *info, uint32_t idx, void *seq_info);

static rl_r28_set_mrp_fn_t   g_rl_r28_orig_set_mrp   = NULL;
static rl_r28_chk_mrp_fn_t   g_rl_r28_chk_mrp        = NULL;
static rl_r28_prep_rec_fn_t  g_rl_r28_orig_prep_rec  = NULL;
static rl_r28_rec_in_fn_t    g_rl_r28_orig_rec_start = NULL;
static rl_r28_rec_in_fn_t    g_rl_r28_orig_rec_stop  = NULL;
static rl_r28_rec_in_fn_t    g_rl_r28_orig_exit_rec  = NULL;
static rl_r28_get_dmm_fn_t   g_rl_r28_orig_get_dmm   = NULL;
static rl_r28_alloc_dmm_fn_t g_rl_r28_orig_alloc_dmm = NULL;
static rl_r28_slot_info_fn_t g_rl_r28_orig_get_slot  = NULL;
static rl_r28_set_start_fn_t g_rl_r28_orig_set_start = NULL;
static rl_r28_get_path_fn_t  g_rl_r28_orig_get_path  = NULL;
static rl_r28_enq_open_fn_t  g_rl_r28_orig_enq_open  = NULL;
static rl_r28_enq_start_fn_t g_rl_r28_orig_enq_start = NULL;

static volatile uint32_t g_rl_r28_set_cnt   = 0u;
static volatile uint32_t g_rl_r28_prep_cnt  = 0u;
static volatile uint32_t g_rl_r28_start_cnt = 0u;
static volatile uint32_t g_rl_r28_stop_cnt  = 0u;
static volatile uint32_t g_rl_r28_exit_cnt  = 0u;
static volatile uint32_t g_rl_r28_dmm_cnt   = 0u;
static volatile uint32_t g_rl_r28_alc_cnt   = 0u;
static volatile uint32_t g_rl_r28_slt_cnt   = 0u;
static volatile uint32_t g_rl_r28_path_cnt  = 0u;
static volatile uint32_t g_rl_r28_enq_cnt   = 0u;

static inline int rl_r28_ptr_ok(uintptr_t p)
{
    return (p >= 0x10000u && p < 0xc0000000u && (p & 3u) == 0u);
}

static inline uint32_t rl_r28_rd32(const uint8_t *p)
{
    uint32_t v = 0u;
    memcpy(&v, p, sizeof(v));
    return v;
}

static int rl_r28_wrap_set_movie_rec_param(const void *param)
{
    uint32_t seq = __sync_add_and_fetch(&g_rl_r28_set_cnt, 1u);
    uintptr_t paddr = (uintptr_t)param;
    if (paddr < 0x10000u || paddr >= 0xc0000000u) {
        return g_rl_r28_orig_set_mrp ? g_rl_r28_orig_set_mrp(param) : -1;
    }

    uint8_t copy[0x190] __attribute__((aligned(8)));
    memset(copy, 0, sizeof(copy));
    memcpy(copy, param, 0x185u);

    uint32_t id0 = rl_r28_rd32(copy + 0x04u);
    uint32_t id1 = rl_r28_rd32(copy + 0x08u);
    uint32_t f28 = rl_r28_rd32(copy + 0x28u);
    uint32_t cap = rl_r28_rd32(copy + 0x3cu);
    uint32_t vc  = rl_r28_rd32(copy + 0x128u);
    uint32_t sz  = rl_r28_rd32(copy + 0x12cu);
    uint32_t fps = rl_r28_rd32(copy + 0x130u);
    uint32_t pvc = rl_r28_rd32(copy + 0x13cu);
    uint32_t psz = rl_r28_rd32(copy + 0x140u);

    int chk_pre = g_rl_r28_chk_mrp ? g_rl_r28_chk_mrp(copy) : -99;
    int fixed = 0;

    if (id1 == 0xffffffffu || id1 == 0u || id1 == id0) {
        if (copy[0x00u] != 0u || copy[0x0cu] != 0u || copy[0x24u] != 0u ||
            f28 != 0u || copy[0x38u] != 0u) {
            copy[0x00u] = 0u; /* relayRec */
            copy[0x0cu] = 0u; /* simulRec */
            copy[0x24u] = 0u; /* allowRecord */
            memset(copy + 0x28u, 0, 4u);
            copy[0x38u] = 0u; /* isolate */
            fixed |= 1;
        }
    }

    int chk_mid = g_rl_r28_chk_mrp ? g_rl_r28_chk_mrp(copy) : chk_pre;
    if (chk_mid != 0 && copy[0x40u] != 0u && (pvc == 5u || psz == 0xffu)) {
        copy[0x40u] = 0u;
        fixed |= 2;
        chk_mid = g_rl_r28_chk_mrp ? g_rl_r28_chk_mrp(copy) : chk_mid;
    }
    if (chk_mid != 0 && copy[0x156u] != 0u &&
        (rl_r28_rd32(copy + 0x158u) == 0xcu ||
         rl_r28_rd32(copy + 0x15cu) == 0xffu ||
         rl_r28_rd32(copy + 0x160u) == 0xcu)) {
        copy[0x156u] = 0u;
        fixed |= 4;
        chk_mid = g_rl_r28_chk_mrp ? g_rl_r28_chk_mrp(copy) : chk_mid;
    }

    int rc = g_rl_r28_orig_set_mrp ? g_rl_r28_orig_set_mrp(copy) : -1;
    if (seq <= 24u || chk_pre != 0 || chk_mid != 0 || rc != 0) {
        const uint8_t *orig_b = (const uint8_t *)param;
        logf_("RL_R28_SET_MRP #%u: id=(0x%x,0x%x) raw(rel=%u,sim=%u,allow=%u,f28=%u,iso=%u,cap=%u,px=%u,sub=%u) fmt=(%u,%u,%u) px=(%u,%u) chk=%d->%d fix=0x%x rc=%d",
              seq, id0, id1, (unsigned)orig_b[0], (unsigned)orig_b[0x0cu],
              (unsigned)orig_b[0x24u], f28, (unsigned)orig_b[0x38u], cap,
              (unsigned)orig_b[0x40u], (unsigned)orig_b[0x156u],
              vc, sz, fps, pvc, psz, chk_pre, chk_mid, fixed, rc);
    }
    return rc;
}

static int rl_r28_wrap_prepare_rec_start(const void *in_p, void *out_p)
{
    uint32_t seq = __sync_add_and_fetch(&g_rl_r28_prep_cnt, 1u);
    uint32_t cap = rl_r28_ptr_ok((uintptr_t)in_p) ? rl_r28_rd32((const uint8_t *)in_p + 4u) : 0u;
    uint32_t num = rl_r28_ptr_ok((uintptr_t)in_p) ? rl_r28_rd32((const uint8_t *)in_p + 8u) : 0u;
    uint32_t id0 = rl_r28_ptr_ok((uintptr_t)in_p) ? rl_r28_rd32((const uint8_t *)in_p + 12u) : 0u;
    int rc = g_rl_r28_orig_prep_rec ? g_rl_r28_orig_prep_rec(in_p, out_p) : -1;
    if (seq <= 32u || rc != 0) {
        logf_("RL_R28_PREP_START #%u: cap=0x%x num=%u id0=0x%x -> rc=%d", seq, cap, num, id0, rc);
    }
    return rc;
}

static int rl_r28_wrap_rec_start(const void *in_p)
{
    uint32_t seq = __sync_add_and_fetch(&g_rl_r28_start_cnt, 1u);
    uint32_t num = rl_r28_ptr_ok((uintptr_t)in_p) ? rl_r28_rd32((const uint8_t *)in_p + 8u) : 0u;
    uint32_t id0 = rl_r28_ptr_ok((uintptr_t)in_p) ? rl_r28_rd32((const uint8_t *)in_p + 12u) : 0u;
    uint32_t id1 = rl_r28_ptr_ok((uintptr_t)in_p) ? rl_r28_rd32((const uint8_t *)in_p + 16u) : 0u;
    int rc = g_rl_r28_orig_rec_start ? g_rl_r28_orig_rec_start(in_p) : -1;
    if (seq <= 32u || rc != 0) {
        logf_("RL_R28_REC_START #%u: num=%u id=(0x%x,0x%x) -> rc=%d", seq, num, id0, id1, rc);
    }
    return rc;
}

static int rl_r28_wrap_rec_stop(const void *in_p)
{
    uint32_t seq = __sync_add_and_fetch(&g_rl_r28_stop_cnt, 1u);
    uint32_t num = rl_r28_ptr_ok((uintptr_t)in_p) ? rl_r28_rd32((const uint8_t *)in_p + 8u) : 0u;
    int rc = g_rl_r28_orig_rec_stop ? g_rl_r28_orig_rec_stop(in_p) : -1;
    if (seq <= 32u || rc != 0) logf_("RL_R28_REC_STOP #%u: num=%u -> rc=%d", seq, num, rc);
    return rc;
}

static int rl_r28_wrap_exit_rec(const void *in_p)
{
    uint32_t seq = __sync_add_and_fetch(&g_rl_r28_exit_cnt, 1u);
    int rc = g_rl_r28_orig_exit_rec ? g_rl_r28_orig_exit_rec(in_p) : -1;
    if (seq <= 24u || rc != 0) logf_("RL_R28_EXIT_REC #%u -> rc=%d", seq, rc);
    return rc;
}

static uint32_t rl_r28_wrap_get_dmm_mode_id(uint32_t *info)
{
    uint32_t mode = g_rl_r28_orig_get_dmm ? g_rl_r28_orig_get_dmm(info) : 0u;
    uint32_t seq = __sync_add_and_fetch(&g_rl_r28_dmm_cnt, 1u);
    if (seq <= 32u && rl_r28_ptr_ok((uintptr_t)info)) {
        const uint8_t *b = (const uint8_t *)info;
        logf_("RL_R28_DMM_MODE #%u: n=%u sub=%u px=%u vc=0x%x -> dmmModeId=0x%x",
              seq, info[0], (unsigned)b[0x1aeu], (unsigned)b[0x98u], info[0x61u], mode);
    }
    return mode;
}

static int rl_r28_wrap_alloc_dmm_mem(int mode_id, uint32_t *out_flags, void *buf_tbl)
{
    uint32_t seq = __sync_add_and_fetch(&g_rl_r28_alc_cnt, 1u);
    int rc = g_rl_r28_orig_alloc_dmm ? g_rl_r28_orig_alloc_dmm(mode_id, out_flags, buf_tbl) : 0;
    if (seq <= 32u || rc == 0) {
        logf_("RL_R28_ALLOC_DMM #%u: mode=0x%x flags=0x%x -> rc=%d",
              seq, (unsigned)mode_id, out_flags ? *out_flags : 0u, rc);
    }
    return rc;
}

static int rl_r28_wrap_get_start_slot(void *info)
{
    uint32_t seq = __sync_add_and_fetch(&g_rl_r28_slt_cnt, 1u);
    int rc = g_rl_r28_orig_get_slot ? g_rl_r28_orig_get_slot(info) : -1;
    if (seq <= 32u || rc != 0) {
        uint32_t valid = rl_r28_ptr_ok((uintptr_t)info) ? ((uint32_t *)info)[0x7cu] : 0u;
        logf_("RL_R28_START_SLOT #%u: valid=%u -> rc=%d", seq, valid, rc);
    }
    return rc;
}

static int rl_r28_wrap_set_rec_start_info(const void *in_p, void *info)
{
    int rc = g_rl_r28_orig_set_start ? g_rl_r28_orig_set_start(in_p, info) : -1;
    if (rc != 0) logf_("RL_R28_SET_START_INFO: in=%p info=%p -> rc=%d", in_p, info, rc);
    return rc;
}

static int rl_r28_wrap_get_path_umid(void *mrp, uint32_t *slots, uint32_t nslots,
                                     uint32_t v4, void *seq_info, uint32_t v6)
{
    int rc = g_rl_r28_orig_get_path ? g_rl_r28_orig_get_path(mrp, slots, nslots, v4, seq_info, v6) : -1;
    uint32_t seq = __sync_add_and_fetch(&g_rl_r28_path_cnt, 1u);
    if (seq <= 24u || rc != 0) {
        logf_("RL_R28_PATH_UMID #%u: nslots=%u s0=%u v6=%u -> rc=%d",
              seq, nslots, (slots && nslots) ? slots[0] : 0xffffffffu, v6, rc);
    }
    return rc;
}

static void rl_r28_wrap_enq_open(void *info)
{
    uint32_t seq = __sync_add_and_fetch(&g_rl_r28_enq_cnt, 1u);
    if (seq <= 48u) logf_("RL_R28_ENQ_ENC_OPEN #%u: info=%p", seq, info);
    if (g_rl_r28_orig_enq_open) g_rl_r28_orig_enq_open(info);
}

static void rl_r28_wrap_enq_start(void *info, uint32_t idx, void *seq_info)
{
    uint32_t seq = __sync_add_and_fetch(&g_rl_r28_enq_cnt, 1u);
    if (seq <= 48u) logf_("RL_R28_ENQ_ENC_START #%u: info=%p idx=%u", seq, info, idx);
    if (g_rl_r28_orig_enq_start) g_rl_r28_orig_enq_start(info, idx, seq_info);
}

typedef struct {
    uint8_t is_app;
    uintptr_t fn_off;
    uintptr_t got_off;
    void **orig_slot;
    void *wrap_fn;
    const char *label;
    uint8_t sig[8];
} rl_r28_hook_spec_t;

static inline void rl_r28_install_movierec(uintptr_t app_base, uintptr_t mp5_base)
{
    int hooked = 0;
    if (mp5_base) {
        static const uint8_t sig_chk[8] = {0x90u, 0xb5u, 0x8du, 0xb0u, 0x00u, 0xafu, 0x04u, 0x46u};
        if (memcmp((const void *)(mp5_base + 0x000d4708u), sig_chk, 8u) == 0) {
            g_rl_r28_chk_mrp = (rl_r28_chk_mrp_fn_t)(mp5_base + 0x000d4709u);
        }
        const rl_r28_hook_spec_t specs[] = {
            {0u, 0x000d52d8u, 0x00282d18u, (void **)&g_rl_r28_orig_get_dmm,   (void *)rl_r28_wrap_get_dmm_mode_id,     "libmp5 GOT[GetDmmModeId]",           {0xb0u, 0xb5u, 0x8au, 0xb0u, 0x00u, 0xafu, 0x05u, 0x46u}},
            {0u, 0x002387f8u, 0x00283224u, (void **)&g_rl_r28_orig_alloc_dmm, (void *)rl_r28_wrap_alloc_dmm_mem,      "libmp5 GOT[AllocDmmMemory]",         {0x2du, 0xe9u, 0xf8u, 0x43u, 0x04u, 0x46u, 0x1au, 0x4eu}},
            {0u, 0x000dd2d8u, 0x00283a14u, (void **)&g_rl_r28_orig_get_slot,  (void *)rl_r28_wrap_get_start_slot,     "libmp5 GOT[GetStartSlotId]",         {0x2du, 0xe9u, 0xf0u, 0x4fu, 0xbbu, 0xb0u, 0x00u, 0xafu}},
            {0u, 0x000d49acu, 0x002856d8u, (void **)&g_rl_r28_orig_set_start, (void *)rl_r28_wrap_set_rec_start_info, "libmp5 GOT[SetRecStartInfo]",        {0x2du, 0xe9u, 0xf0u, 0x47u, 0xe8u, 0xb0u, 0x00u, 0xafu}},
            {0u, 0x000d4d68u, 0x002848f8u, (void **)&g_rl_r28_orig_get_path,  (void *)rl_r28_wrap_get_path_umid,      "libmp5 GOT[GetFilePathAndClipUmid]", {0x2du, 0xe9u, 0xf0u, 0x4fu, 0xb7u, 0xb0u, 0x00u, 0xafu}},
            {0u, 0x000e041cu, 0x00284d2cu, (void **)&g_rl_r28_orig_enq_open,  (void *)rl_r28_wrap_enq_open,           "libmp5 GOT[EnqueueExecEncOpen]",     {0xf0u, 0xb5u, 0xadu, 0xf5u, 0x08u, 0x4du, 0xc5u, 0xb0u}},
            {0u, 0x000e029cu, 0x00282c48u, (void **)&g_rl_r28_orig_enq_start, (void *)rl_r28_wrap_enq_start,          "libmp5 GOT[EnqueueExecEncStart]",    {0x2du, 0xe9u, 0xf0u, 0x41u, 0xadu, 0xf5u, 0x08u, 0x4du}},
            {1u, 0x000eb110u, 0x0377b654u, (void **)&g_rl_r28_orig_set_mrp,   (void *)rl_r28_wrap_set_movie_rec_param,"appFw GOT[mpr::SetMovieRecParam]",    {0xf0u, 0xb5u, 0xadu, 0xf5u, 0x0du, 0x7du, 0x00u, 0xafu}},
            {1u, 0x000dcc0cu, 0x0377b4f8u, (void **)&g_rl_r28_orig_prep_rec,  (void *)rl_r28_wrap_prepare_rec_start,  "appFw GOT[mpr::PrepareRecStart]",     {0x2du, 0xe9u, 0xf0u, 0x4fu, 0x8fu, 0xb0u, 0x05u, 0x46u}},
            {1u, 0x000e057cu, 0x0377b598u, (void **)&g_rl_r28_orig_rec_start, (void *)rl_r28_wrap_rec_start,          "appFw GOT[mpr::RecStart]",           {0x2du, 0xe9u, 0xf0u, 0x4fu, 0x9fu, 0xb0u, 0x38u, 0x21u}},
            {1u, 0x000dff9cu, 0x0377b0a0u, (void **)&g_rl_r28_orig_rec_stop,  (void *)rl_r28_wrap_rec_stop,           "appFw GOT[mpr::RecStop]",            {0x2du, 0xe9u, 0xf0u, 0x4fu, 0x9du, 0xb0u, 0x1cu, 0x21u}},
            {1u, 0x000df478u, 0x0377b394u, (void **)&g_rl_r28_orig_exit_rec,  (void *)rl_r28_wrap_exit_rec,           "appFw GOT[mpr::ExitRec]",            {0x2du, 0xe9u, 0xf0u, 0x4fu, 0x91u, 0xb0u, 0x08u, 0x21u}},
        };
        for (size_t i = 0; i < sizeof(specs) / sizeof(specs[0]); ++i) {
            uintptr_t host = specs[i].is_app ? app_base : mp5_base;
            if (!host) continue;
            if (memcmp((const void *)(mp5_base + specs[i].fn_off), specs[i].sig, 8u) == 0) {
                *specs[i].orig_slot = (void *)(mp5_base + specs[i].fn_off + 1u);
                hook_got_slot(host, specs[i].got_off, specs[i].wrap_fn, specs[i].label);
                hooked++;
            } else {
                logf_("RL_R28_WARN: skip %s (prologue mismatch)", specs[i].label);
            }
        }
    }
    logf_("RL_R28_MOVIEREC_INIT: app=0x%lx mp5=0x%lx chk=%d hooked=%d",
          (unsigned long)app_base, (unsigned long)mp5_base, g_rl_r28_chk_mrp ? 1 : 0, hooked);
}

#endif /* ZVE10_RAMLIVE */
#endif /* ASTRA_RAMLIVE_R28_MOVIEREC_H */
