#ifndef ASTRA_RAMLIVE_R32_AIF_SHIM_H
#define ASTRA_RAMLIVE_R32_AIF_SHIM_H

/*
 * astra_ramlive_r32_aif_shim.h —— ZV-E10 Gen4-AVBBC <-> Gen5-libmp5 AudioInfo 步长转译层
 *
 * 判据（这段代码证明什么）：
 *   1. 反汇编实证 Gen4 libmpr.so (SetEncodeBufferInfoForCodec @ 0x415876) 与 AVBBC DSP 写入的
 *      MovieEncodeTable::AudioInfo 步长为 0x18 (24 B)：+0x00 InfoType(u8, 7=EOS)、
 *      +0x08 dts_lo(u32)、+0x0c dts_hi(u32)、+0x10 esAddr(u32)、+0x14 esSize(u32)；
 *      而 Gen5 libmp5.so (GetAudioInfoReadList @ 0x211ea0/0x211ee4, lsl #6) 与
 *      vector<AudioInfo>::operator[] (@ 0x102e38) 按 0x40 (64 B) 读取，尾部 40 B (+0x18..+0x3f)
 *      为 Gen5 新增 PIN_AUDIO_META_INFO（KlvConverter @ 0x162b4a 检查 byte[+0x19]==1 判无有效 KLV）。
 *   2. 全二进制扫描证实 libmp5.so 中仅 GetAudioInfoReadList (0x211cf4) 读取静态 VA 槽
 *      s_AudioInfoVa_v0 (mp5+0xb29154) 与 s_AudioInfoVa_v1 (mp5+0xb29370)，且零直接 BL 调用。
 *   3. 本模块在 Codec::EncOpen / EncOpen2 / EncOpenVoiceMemo 完成后将 s_AudioInfoVa 重定向到
 *      64 B 影子环，并在 GetAudioInfoReadList 前按 WP 增量将真实 24 B DMM 环条目转译至 64 B
 *      影子环（+0x18 填 0x000001ffu 抑制无效 KLV），同时保持传给 AVBBC 的真实 PA 与全部
 *      VideoInfo(0x54 B)/MetaInfo(0x500 B)/RP/WP 零扰动；单文件 < 300 行。
 */
#ifdef ZVE10_RAMLIVE

#define RL_R32_AIF_MAX_CNT    0x600u
#define RL_R32_AIF_G4_STRIDE  0x18u
#define RL_R32_AIF_G5_STRIDE  0x40u
#define RL_R32_VA_SLOT_V0     0x00b29154u
#define RL_R32_VA_SLOT_V1     0x00b29370u

typedef int (*rl_r32_enc_open_fn_t)(void *p, int ctype, int fmt, uint32_t v3, int view_id, void *payload);
typedef int (*rl_r32_enc_open2_fn_t)(void *p2, int ct0, int fmt0, int ct1, int fmt1, void *payload);
typedef int (*rl_r32_enc_open_vm_fn_t)(void *p, int ctype, int fmt, uint32_t v3, int view_id, void *payload, long v6);
typedef int (*rl_r32_get_aif_fn_t)(uint32_t view_id, uint32_t user_id, void *out_vec, uint32_t is_lpcm);

typedef struct {
    uint32_t active;
    uint32_t real_aif_va;
    uint32_t aif_cnt;
    uint32_t rp_va;
    uint32_t wp_va;
    uint32_t vpi_va;
    uint32_t meta_va;
    uint32_t sync_wp;
    uint32_t log_cnt;
    uint32_t vinfo_logged;
} rl_r32_view_t;

static uintptr_t               g_rl_r32_mp5_base     = 0u;
static rl_r32_enc_open_fn_t    g_rl_r32_orig_eopen   = NULL;
static rl_r32_enc_open2_fn_t   g_rl_r32_orig_eopen2  = NULL;
static rl_r32_enc_open_vm_fn_t g_rl_r32_orig_eopenvm = NULL;
static rl_r32_get_aif_fn_t     g_rl_r32_orig_getaif  = NULL;
static pthread_mutex_t         g_rl_r32_mu           = PTHREAD_MUTEX_INITIALIZER;
static rl_r32_view_t           g_rl_r32_v[2];
static uint8_t                *g_rl_r32_shadow[2]    = { NULL, NULL };
static uint32_t                g_rl_r32_shadow_cap[2]= { 0u, 0u };

static inline uint32_t rl_r32_r32(const void *base, size_t off)
{
    if (!base || (uintptr_t)base < 0x10000u) return 0u;
    return *(const uint32_t *)((const uint8_t *)base + off);
}

static inline uint16_t rl_r32_r16(const void *base, size_t off)
{
    if (!base || (uintptr_t)base < 0x10000u) return 0u;
    return *(const uint16_t *)((const uint8_t *)base + off);
}

typedef struct {
    uint32_t aif_va;
    uint32_t aif_cnt;
    uint32_t rp_va;
    uint32_t wp_va;
    uint32_t vpi_va;
    uint32_t meta_va;
} rl_r32_snap_t;

static void rl_r32_capture_snap(const void *enc_open_p, rl_r32_snap_t *out)
{
    memset(out, 0, sizeof(*out));
    if (!enc_open_p || (uintptr_t)enc_open_p < 0x10000u) return;
    out->meta_va = rl_r32_r32(enc_open_p, 0x10u);
    out->vpi_va  = rl_r32_r32(enc_open_p, 0x18u);
    out->aif_va  = rl_r32_r32(enc_open_p, 0x20u);
    out->aif_cnt = (uint32_t)rl_r32_r16(enc_open_p, 0x24u);
    out->rp_va   = rl_r32_r32(enc_open_p, 0x28u);
    out->wp_va   = rl_r32_r32(enc_open_p, 0x2cu);
}

static void rl_r32_activate_view(uint32_t v, const rl_r32_snap_t *sn)
{
    if (v >= 2u || !g_rl_r32_mp5_base) return;
    uintptr_t slot_off = (v == 0u) ? RL_R32_VA_SLOT_V0 : RL_R32_VA_SLOT_V1;
    volatile uint32_t *va_slot = (volatile uint32_t *)(g_rl_r32_mp5_base + slot_off);

    pthread_mutex_lock(&g_rl_r32_mu);
    memset(&g_rl_r32_v[v], 0, sizeof(g_rl_r32_v[v]));
    uint32_t cur_slot = *va_slot;
    if (sn->aif_va >= 0x10000u && sn->aif_cnt > 0u && sn->aif_cnt <= RL_R32_AIF_MAX_CNT &&
        sn->rp_va >= 0x10000u && sn->wp_va >= 0x10000u && cur_slot == sn->aif_va) {
        if (!g_rl_r32_shadow[v] || g_rl_r32_shadow_cap[v] < sn->aif_cnt) {
            uint32_t cap = RL_R32_AIF_MAX_CNT;
            uint8_t *buf = (uint8_t *)malloc((size_t)cap * (size_t)RL_R32_AIF_G5_STRIDE);
            if (!buf) {
                logf_("RL_R32_AIF_OOM: v=%u cap=%u", v, cap);
                pthread_mutex_unlock(&g_rl_r32_mu);
                return;
            }
            g_rl_r32_shadow[v] = buf;
            g_rl_r32_shadow_cap[v] = cap;
        }
        uint8_t *sh = g_rl_r32_shadow[v];
        memset(sh, 0, sn->aif_cnt * RL_R32_AIF_G5_STRIDE);
        for (uint32_t i = 0u; i < sn->aif_cnt; ++i) {
            uint8_t *e = sh + i * RL_R32_AIF_G5_STRIDE;
            e[0x18u] = 0xffu;
            e[0x19u] = 0x01u;
        }
        __sync_synchronize();
        *va_slot = (uint32_t)(uintptr_t)sh;
        g_rl_r32_v[v].active      = 1u;
        g_rl_r32_v[v].real_aif_va = sn->aif_va;
        g_rl_r32_v[v].aif_cnt     = sn->aif_cnt;
        g_rl_r32_v[v].rp_va       = sn->rp_va;
        g_rl_r32_v[v].wp_va       = sn->wp_va;
        g_rl_r32_v[v].vpi_va      = sn->vpi_va;
        g_rl_r32_v[v].meta_va     = sn->meta_va;
        logf_("RL_R32_AIF_SHADOW: v=%u real_va=0x%x sh=%p cnt=%u rp=0x%x wp=0x%x",
              v, sn->aif_va, (void *)sh, sn->aif_cnt, sn->rp_va, sn->wp_va);
    } else {
        logf_("RL_R32_AIF_SKIP: v=%u aif=0x%x slot=0x%x cnt=%u rp=0x%x wp=0x%x",
              v, sn->aif_va, cur_slot, sn->aif_cnt, sn->rp_va, sn->wp_va);
    }
    pthread_mutex_unlock(&g_rl_r32_mu);
}

static int rl_r32_hook_enc_open(void *p, int ctype, int fmt, uint32_t v3, int view_id, void *payload)
{
    rl_r32_snap_t sn;
    rl_r32_capture_snap(p, &sn);
    int rc = g_rl_r32_orig_eopen ? g_rl_r32_orig_eopen(p, ctype, fmt, v3, view_id, payload) : -1;
    logf_("RL_R32_ENCOPEN: p=%p(v=0x%x/0x%x,a=0x%x/0x%x,m=0x%x,vpi=0x%x,aif=0x%x) ct=%d fmt=%d v3=0x%x vw=%d -> rc=%d",
          p, rl_r32_r32(p, 0x00u), rl_r32_r32(p, 0x04u),
          rl_r32_r32(p, 0x08u), rl_r32_r32(p, 0x0cu),
          rl_r32_r32(p, 0x10u), rl_r32_r32(p, 0x18u), rl_r32_r32(p, 0x20u),
          ctype, fmt, v3, view_id, rc);
    if (rc == 0) rl_r32_activate_view((view_id == 1) ? 1u : 0u, &sn);
    return rc;
}

static int rl_r32_hook_enc_open2(void *p2, int ct0, int fmt0, int ct1, int fmt1, void *payload)
{
    rl_r32_snap_t sn0, sn1;
    rl_r32_capture_snap(p2, &sn0);
    rl_r32_capture_snap(p2 ? (const uint8_t *)p2 + 0x5cu : NULL, &sn1);
    int rc = g_rl_r32_orig_eopen2 ? g_rl_r32_orig_eopen2(p2, ct0, fmt0, ct1, fmt1, payload) : -1;
    logf_("RL_R32_ENCOPEN2: p2=%p ct=(%d,%d) fmt=(%d,%d) -> rc=%d", p2, ct0, ct1, fmt0, fmt1, rc);
    if (rc == 0) {
        rl_r32_activate_view(0u, &sn0);
        rl_r32_activate_view(1u, &sn1);
    }
    return rc;
}

static int rl_r32_hook_enc_open_vm(void *p, int ctype, int fmt, uint32_t v3, int view_id, void *payload, long v6)
{
    rl_r32_snap_t sn;
    rl_r32_capture_snap(p, &sn);
    int rc = g_rl_r32_orig_eopenvm ? g_rl_r32_orig_eopenvm(p, ctype, fmt, v3, view_id, payload, v6) : -1;
    logf_("RL_R32_ENCOPEN_VM: p=%p ct=%d fmt=%d vw=%d -> rc=%d", p, ctype, fmt, view_id, rc);
    if (rc == 0) rl_r32_activate_view((view_id == 1) ? 1u : 0u, &sn);
    return rc;
}

static void rl_r32_sync_view(uint32_t v)
{
    if (v >= 2u) return;
    pthread_mutex_lock(&g_rl_r32_mu);
    rl_r32_view_t *s = &g_rl_r32_v[v];
    uint8_t *sh = g_rl_r32_shadow[v];
    if (!s->active || !sh || s->aif_cnt == 0u || s->aif_cnt > g_rl_r32_shadow_cap[v]) {
        pthread_mutex_unlock(&g_rl_r32_mu);
        return;
    }
    uint32_t cur_wp = *(const volatile uint32_t *)(uintptr_t)(s->wp_va + 8u);
    uint32_t cur_rp = *(const volatile uint32_t *)(uintptr_t)(s->rp_va + 4u);
    __sync_synchronize();

    if (cur_wp < s->aif_cnt) {
        uint32_t w = s->sync_wp;
        uint32_t steps = 0u;
        while (w != cur_wp && steps < s->aif_cnt) {
            w += 1u;
            if (w >= s->aif_cnt) w = 0u;
            const volatile uint32_t *src =
                (const volatile uint32_t *)(uintptr_t)(s->real_aif_va + w * RL_R32_AIF_G4_STRIDE);
            uint32_t *dst =
                (uint32_t *)(void *)(sh + w * RL_R32_AIF_G5_STRIDE);
            uint32_t d0 = src[0], d1 = src[1], d2 = src[2];
            uint32_t d3 = src[3], d4 = src[4], d5 = src[5];
            dst[0] = d0; dst[1] = d1; dst[2] = d2;
            dst[3] = d3; dst[4] = d4; dst[5] = d5;
            dst[6] = 0x000001ffu;
            for (uint32_t k = 7u; k < 16u; ++k) dst[k] = 0u;
            if (s->log_cnt < 6u || ((d0 & 0xffu) == 7u && s->log_cnt < 10u)) {
                s->log_cnt++;
                logf_("RL_R32_AIF_XLT #%u: v=%u idx=%u wp=%u rp=%u g4=(0x%08x,0x%08x,0x%08x,0x%08x,0x%08x,0x%08x)",
                      s->log_cnt, v, w, cur_wp, cur_rp, d0, d1, d2, d3, d4, d5);
            }
            steps++;
        }
        s->sync_wp = w;
        __sync_synchronize();
    }

    if (!s->vinfo_logged && s->vpi_va >= 0x10000u) {
        uint32_t vwp = *(const volatile uint32_t *)(uintptr_t)(s->wp_va + 4u);
        uint32_t mwp = *(const volatile uint32_t *)(uintptr_t)(s->wp_va + 0x29cu);
        if (vwp != 0u || mwp != 0u) {
            uint32_t vrp = *(const volatile uint32_t *)(uintptr_t)(s->rp_va + 0u);
            uint32_t mrp = *(const volatile uint32_t *)(uintptr_t)(s->rp_va + 0x290u);
            const volatile uint32_t *v1 = (const volatile uint32_t *)(uintptr_t)(s->vpi_va + 0x54u);
            s->vinfo_logged = 1u;
            logf_("RL_R32_VM_SNAP: v=%u WP=(v=%u,a=%u,m=%u) RP=(v=%u,a=%u,m=%u) vPI1=(0x%08x,0x%08x,0x%08x,0x%08x,0x%08x,0x%08x)",
                  v, vwp, cur_wp, mwp, vrp, cur_rp, mrp, v1[0], v1[1], v1[2], v1[3], v1[4], v1[5]);
        }
    }
    pthread_mutex_unlock(&g_rl_r32_mu);
}

static int rl_r32_hook_get_aif(uint32_t view_id, uint32_t user_id, void *out_vec, uint32_t is_lpcm)
{
    rl_r32_sync_view(view_id);
    return g_rl_r32_orig_getaif ? g_rl_r32_orig_getaif(view_id, user_id, out_vec, is_lpcm) : 3;
}

static __attribute__((noinline)) void rl_r32_install_aif_shim(uintptr_t mp5_base)
{
    g_rl_r32_mp5_base = mp5_base;
    if (!mp5_base) return;
    static const uint8_t s_eopen[8]  = {0x2du, 0xe9u, 0xf0u, 0x4fu, 0x99u, 0xb0u, 0x06u, 0xafu};
    static const uint8_t s_eopen2[8] = {0x2du, 0xe9u, 0xf0u, 0x4fu, 0x9fu, 0xb0u, 0x06u, 0xafu};
    static const uint8_t s_eopenv[8] = {0x2du, 0xe9u, 0xf0u, 0x4fu, 0x99u, 0xb0u, 0x06u, 0xafu};
    static const uint8_t s_getaif[8] = {0x2du, 0xe9u, 0xf0u, 0x4fu, 0xa1u, 0xb0u, 0x00u, 0xafu};
    int n = 0;
    n += rl_r31_wrap_got(mp5_base, 0x002156f0u, 0x0028314cu, s_eopen,  (void *)rl_r32_hook_enc_open,    (void **)&g_rl_r32_orig_eopen,   "mp5 GOT[Codec::EncOpen]");
    n += rl_r31_wrap_got(mp5_base, 0x0021516cu, 0x00284878u, s_eopen2, (void *)rl_r32_hook_enc_open2,   (void **)&g_rl_r32_orig_eopen2,  "mp5 GOT[Codec::EncOpen2]");
    n += rl_r31_wrap_got(mp5_base, 0x00214e7cu, 0x00285cfcu, s_eopenv, (void *)rl_r32_hook_enc_open_vm, (void **)&g_rl_r32_orig_eopenvm, "mp5 GOT[Codec::EncOpenVoiceMemo]");
    n += rl_r31_wrap_got(mp5_base, 0x00211cf4u, 0x00282ce0u, s_getaif, (void *)rl_r32_hook_get_aif,     (void **)&g_rl_r32_orig_getaif,  "mp5 GOT[Codec::GetAudioInfoReadList]");
    logf_("RL_R32_AIF_SHIM_INIT: mp5=%p hooks=%d", (void *)mp5_base, n);
}

#endif /* ZVE10_RAMLIVE */
#endif /* ASTRA_RAMLIVE_R32_AIF_SHIM_H */
