#ifndef ASTRA_RAMLIVE_R30_REC_H
#define ASTRA_RAMLIVE_R30_REC_H

/*
 * astra_ramlive_r30_rec.h —— ZV-E10 纯内存态录像错误回调监测与 R32 装配入口
 *
 * 判据（这段代码证明什么）：
 *   1. R30 20 枚瞬态诊断探针已于 ramlive.r30_diag.log 与 r32 实测日志完整取证并定位双根因
 *      (AudioInfo 0x18->0x40 步长失配 + Fsys_Combine 空桩)，现退役已完成取证的高频 I/O/blog 探针；
 *   2. 保留 NotifyMovieEncError / NotifyMovieRecError / CbMovieWriter 3 枚低开销错误监测，
 *      并将 appFwBoot_ramlive.so 体积与 VA 页跨度稳定压在 102 页基线以内；单文件 < 300 行。
 */
#ifdef ZVE10_RAMLIVE

#include "astra_ramlive_r31_dmmrec.h"

typedef void (*rl_r30_notify_enc_err_fn_t)(int a0, uint32_t a1, uint32_t a2);
typedef void (*rl_r30_notify_rec_err_fn_t)(int a0, uint32_t a1, uint32_t a2);
typedef void (*rl_r30_mw_cb_fn_t)(int a0, uint32_t a1, uint32_t a2, const void *a3, uint32_t a4);
typedef void (*rl_r34_pb_cb_fn_t)(uint32_t ev, void *payload);

static uintptr_t                   g_rl_r30_mp5_base      = 0u;
static rl_r30_notify_enc_err_fn_t  g_rl_r30_orig_enc_err  = NULL;
static rl_r30_notify_rec_err_fn_t  g_rl_r30_orig_rec_err  = NULL;
static rl_r30_mw_cb_fn_t           g_rl_r30_orig_mw_cb    = NULL;
static rl_r34_pb_cb_fn_t           g_rl_r34_orig_pb_cb    = NULL;
static volatile uint32_t           g_rl_r30_mw_cb_cnt     = 0u;
static volatile uint32_t           g_rl_r34_pb_cb_cnt     = 0u;

static inline unsigned long rl_r30_mp5_off(uintptr_t addr)
{
    uintptr_t b = g_rl_r30_mp5_base;
    if (b && addr >= b && addr < b + 0x00400000ul) return (unsigned long)(addr - b);
    return (unsigned long)addr;
}

static void rl_r30_hook_enc_err(int a0, uint32_t a1, uint32_t a2)
{
    logf_("RL_R30_ENC_ERR: a0=0x%x a1=0x%x a2=0x%x lr=+0x%lx",
          (unsigned)a0, a1, a2, rl_r30_mp5_off((uintptr_t)__builtin_return_address(0)));
    if (g_rl_r30_orig_enc_err) g_rl_r30_orig_enc_err(a0, a1, a2);
}

static void rl_r30_hook_rec_err(int a0, uint32_t a1, uint32_t a2)
{
    logf_("RL_R30_REC_ERR: a0=0x%x a1=0x%x a2=0x%x lr=+0x%lx",
          (unsigned)a0, a1, a2, rl_r30_mp5_off((uintptr_t)__builtin_return_address(0)));
    if (g_rl_r30_orig_rec_err) g_rl_r30_orig_rec_err(a0, a1, a2);
}

static void rl_r30_hook_mw_cb(int a0, uint32_t a1, uint32_t a2, const void *a3, uint32_t a4)
{
    uint32_t seq = __sync_add_and_fetch(&g_rl_r30_mw_cb_cnt, 1u);
    if (seq <= 20u) {
        logf_("RL_R30_MW_CB #%u: a0=0x%x evt=0x%x a2=0x%x p3=%p a4=0x%x lr=+0x%lx",
              seq, (unsigned)a0, a1, a2, a3, a4, rl_r30_mp5_off((uintptr_t)__builtin_return_address(0)));
    }
    if (g_rl_r30_orig_mw_cb) g_rl_r30_orig_mw_cb(a0, a1, a2, a3, a4);
}

static void rl_r34_hook_pb_cb(uint32_t ev, void *payload)
{
    uint32_t seq = __sync_add_and_fetch(&g_rl_r34_pb_cb_cnt, 1u);
    uintptr_t b = g_rl_r30_mp5_base;
    if (b && seq <= 120u) {
        uint32_t err = (payload && ((uintptr_t)payload >= 0x10000u && (uintptr_t)payload < 0xc0000000u))
                     ? *(const uint32_t *)((const uint8_t *)payload + 0x0cu) : 0xffffffffu;
        uint32_t st  = *(const volatile uint32_t *)(b + 0x00b076ecu); /* MoviePlayer::s_state */
        uint8_t  vpi = *(const volatile uint8_t  *)(b + 0x00b076e8u); /* sb_videoPiStart */
        uint8_t  h2s = *(const volatile uint8_t  *)(b + 0x00b0910au); /* sb_hideToShowFrame */
        uint8_t  dsc = *(const volatile uint8_t  *)(b + 0x00b0910cu); /* sb_decStartCmp */
        uint32_t plo = 0u, phi = 0u;
        uintptr_t wl = *(const volatile uintptr_t *)(b + 0x00b29408u);
        uintptr_t wh = *(const volatile uintptr_t *)(b + 0x00b2914cu);
        if (wl >= 0x10000u && wl < 0xc0000000u && (wl & 3u) == 0u) plo = *(const volatile uint32_t *)wl;
        if (wh >= 0x10000u && wh < 0xc0000000u && (wh & 3u) == 0u) phi = *(const volatile uint32_t *)wh;
        logf_("RL_R34_PB_CB #%u: ev=0x%x err=0x%x st=%u vpi=%u h2s=%u dsc=%u pts=%u:%u",
              seq, ev, err, st, (unsigned)vpi, (unsigned)h2s, (unsigned)dsc, phi, plo);
    }
    if (g_rl_r34_orig_pb_cb) g_rl_r34_orig_pb_cb(ev, payload);
}

static void rl_r30_install_rec_diag(uintptr_t mp5_base)
{
    if (!mp5_base) return;
    g_rl_r30_mp5_base = mp5_base;

    g_rl_r30_orig_enc_err = (rl_r30_notify_enc_err_fn_t)make_thumb_trampoline_8(
        mp5_base + 0x000df6ecu, (void *)rl_r30_hook_enc_err, "mp5:NotifyMovieEncError");
    g_rl_r30_orig_rec_err = (rl_r30_notify_rec_err_fn_t)make_thumb_trampoline_8(
        mp5_base + 0x000df8f0u, (void *)rl_r30_hook_rec_err, "mp5:NotifyMovieRecError");
    g_rl_r30_orig_mw_cb = (rl_r30_mw_cb_fn_t)make_thumb_trampoline_8(
        mp5_base + 0x000dfb74u, (void *)rl_r30_hook_mw_cb, "mp5:CbMovieWriter");
    g_rl_r34_orig_pb_cb = (rl_r34_pb_cb_fn_t)make_thumb_trampoline_8(
        mp5_base + 0x000f409cu, (void *)rl_r34_hook_pb_cb, "mp5:MoviePlayer::CallbackPointForCodec");

    rl_r31_install_dmmrec(mp5_base);
    logf_("RL_R30_DIAG_INIT: mp5=%p hooks=4 (incl. R34 pb_cb)", (void *)mp5_base);
}

#endif /* ZVE10_RAMLIVE */
#endif /* ASTRA_RAMLIVE_R30_REC_H */
