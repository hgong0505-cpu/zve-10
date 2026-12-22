#ifndef ASTRA_RAMLIVE_R22_VDF_H
#define ASTRA_RAMLIVE_R22_VDF_H

/*
 * 这段代码证明什么：
 *   1. 在纯内存态 (ZVE10_RAMLIVE) 下挂接 appFw.so 中三处均具零 PC 相对 8B 前言的 VDF 核心函数：
 *      - vdf_set_yuv_mute (+0x02b2cae0)：观测全部 36 处调用；当热启自四代 USB MSC 态而新 .bss
 *        缓存 g_yuv_mute_state (+0x082b4290) 初始为 0 时，清除缓存检查位 in[2] 防止走
 *        [SKIP] vdf_set_yuv_mute off 跳过首次 VDF 0x0301 UNMUTE；并在 sequence_mode_transition
 *        切入 STILL/MOVIE (2/3) 结束却未曾发送真实 0x0301 OFF 时经原生跳板补发一次强制解静音；
 *      - vdf_set_path (+0x02b2c68c)：观测路径切换并在热切后首次切入 STILL/MOVIE EE 前清零
 *        g_vdf_path (+0x082b42a8)，避免 0x02b2c896: beq 跳过首次 VDF 0x0400 (0->1) 路径重建；
 *      - vdf_send_unified (+0x02b3a0ac)：零改动透传观测全库 17/17 处 VDF 0x2001 下行命令
 *        （含 0x0301/0x0302/0x0303/0x0305/0x0306/0x030b/0x0311/0x0312/0x0400/0x0401），彻底消除盲区。
 */

#ifdef ZVE10_RAMLIVE

#include <stdint.h>
#include <stddef.h>
#include <string.h>

typedef void (*rl_r22_yuv_mute_fn_t)(const uint8_t *in_6b, uint32_t *out_err);
typedef void (*rl_r22_vdf_path_fn_t)(const uint32_t *in_3u32, uint32_t *out_err);
typedef int  (*rl_r22_vdf_uni_fn_t)(const void *buf, uint32_t len, uint32_t ctx,
                                    uint32_t qid, uint32_t flag);

static uintptr_t            g_rl_r22_app_base      = 0u;
static rl_r22_yuv_mute_fn_t g_rl_r22_orig_yuv_mute = NULL;
static rl_r22_vdf_path_fn_t g_rl_r22_orig_vdf_path = NULL;
static rl_r22_vdf_uni_fn_t  g_rl_r22_orig_vdf_uni  = NULL;

static volatile uint32_t g_rl_r22_mute_cnt        = 0u;
static volatile uint32_t g_rl_r22_unmute_tx_cnt   = 0u;
static volatile uint32_t g_rl_r22_mt_unmute_mark  = 0u;
static volatile uint32_t g_rl_r22_post_unmute_cnt = 0u;
static volatile uint32_t g_rl_r22_path_cnt         = 0u;
static volatile uint32_t g_rl_r22_need_ee_rebuild  = 1u;
static volatile uint32_t g_rl_r22_uni_all_cnt      = 0u;
static volatile uint32_t g_rl_r22_0309_rearmed     = 0u;

static inline void rl_r22_arm_ee_rebuild(void)
{
    __atomic_store_n(&g_rl_r22_need_ee_rebuild, 1u, __ATOMIC_RELEASE);
}

static inline void rl_r22_on_str_wake(void)
{
    __atomic_store_n(&g_rl_r22_unmute_tx_cnt, 0u, __ATOMIC_RELEASE);
    __atomic_store_n(&g_rl_r22_0309_rearmed, 0u, __ATOMIC_RELEASE);
    __atomic_store_n(&g_rl_r22_need_ee_rebuild, 1u, __ATOMIC_RELEASE);
}
static volatile uint32_t g_rl_r22_uni_crit_cnt    = 0u;

static inline uint16_t rl_r22_u16le(const uint8_t *p, size_t off)
{
    return (uint16_t)p[off] | ((uint16_t)p[off + 1u] << 8);
}

static inline int rl_r22_is_crit_vdf_cmd(uint16_t cmd)
{
    return (cmd == 0x0301u || cmd == 0x0302u || cmd == 0x0303u ||
            cmd == 0x0305u || cmd == 0x0306u || cmd == 0x030bu ||
            cmd == 0x0311u || cmd == 0x0312u || cmd == 0x0400u ||
            cmd == 0x0401u);
}

/* ========================================================================= */
/* 1. vdf_set_yuv_mute (+0x02b2cae0): 观测 + 解除 .bss 初始 0 误跳过         */
/* ========================================================================= */
static void rl_r22_hook_vdf_yuv_mute(const uint8_t *in_6b, uint32_t *out_err)
{
    if (!g_rl_r22_orig_yuv_mute) {
        if (out_err) *out_err = 0u;
        return;
    }
    if (!in_6b) {
        g_rl_r22_orig_yuv_mute(in_6b, out_err);
        return;
    }

    uintptr_t lr_raw = (uintptr_t)__builtin_return_address(0);
    uintptr_t lr_off = (g_rl_r22_app_base && lr_raw >= g_rl_r22_app_base)
        ? (lr_raw - g_rl_r22_app_base) : lr_raw;

    volatile uint8_t *p_st = g_rl_r22_app_base
        ? (volatile uint8_t *)(g_rl_r22_app_base + 0x082b4290u) : NULL;
    uint8_t pre_st = p_st ? *p_st : 0xffu;

    uint8_t adj[6];
    memcpy(adj, in_6b, 6u);
    int forced = 0;
    if (adj[0] == 0u && adj[2] != 0u && pre_st == 0u &&
        __atomic_load_n(&g_rl_r22_unmute_tx_cnt, __ATOMIC_ACQUIRE) == 0u) {
        adj[2] = 0u; /* 仅首次热启解静音前绕过 .bss=0 误跳过，保留回放缩放平移 cache=1 快路径 */
        forced = 1;
    }

    int will_send_unmute = (adj[0] == 0u && (adj[2] == 0u || pre_st != 0u));
    g_rl_r22_orig_yuv_mute(adj, out_err);
    if (will_send_unmute) {
        __sync_add_and_fetch(&g_rl_r22_unmute_tx_cnt, 1u);
    }

    uint8_t post_st = p_st ? *p_st : 0xffu;
    uint32_t err_v  = out_err ? *out_err : 0xffffffffu;
    uint32_t seq    = __sync_add_and_fetch(&g_rl_r22_mute_cnt, 1u);
    if (seq <= 24u || forced) {
        logf_("RL_R22_YUV_MUTE #%u: in=(mute=%u b1=%u cache=%u->%u lcd=%u hdmi=%u) st=%u->%u forced=%d err=0x%x lr=+0x%x",
              seq, (unsigned)in_6b[0], (unsigned)in_6b[1], (unsigned)in_6b[2], (unsigned)adj[2],
              (unsigned)in_6b[4], (unsigned)in_6b[5], (unsigned)pre_st, (unsigned)post_st,
              forced, err_v, (unsigned)lr_off);
    }
}

static inline void rl_r22_on_mode_trans_enter(void)
{
    rl_r38_ui_on_mode_change();
    uint32_t cur = __atomic_load_n(&g_rl_r22_unmute_tx_cnt, __ATOMIC_ACQUIRE);
    __atomic_store_n(&g_rl_r22_mt_unmute_mark, cur, __ATOMIC_RELEASE);
}

static inline void rl_r22_on_mode_trans_done(void *self, uint32_t mt_seq)
{
    if (!self || !g_rl_r22_orig_yuv_mute) return;
    uint32_t new_md  = *(const volatile uint32_t *)((const uint8_t *)self + 0xf560u);
    uint32_t prev_md = *(const volatile uint32_t *)((const uint8_t *)self + 0xf564u);
    if (new_md >= 1u && new_md <= 9u) {
        __atomic_store_n(&g_rl_r39_sys_mode, new_md, __ATOMIC_RELEASE);
        if (new_md == 2u) __atomic_store_n(&g_rl_r44_last_elec, 0xffffffffu, __ATOMIC_RELEASE);
    }
    g5_rearm_tp_hw("mode_trans");
    if (new_md != 2u && new_md != 3u) {
        if (new_md == 4u) rl_r22_arm_ee_rebuild();
        return;
    }
    volatile uint8_t *p_path = g_rl_r22_app_base ? (volatile uint8_t *)(g_rl_r22_app_base + 0x082b42a8u) : NULL;
    volatile uint8_t *p_st   = g_rl_r22_app_base ? (volatile uint8_t *)(g_rl_r22_app_base + 0x082b4290u) : NULL;
    uint32_t path_err = 0u; int rebuilt = 0;
    if (p_path && *p_path != 1u && g_rl_r22_orig_vdf_path) {
        uint32_t preq[3] = { new_md, 0u, 1u }; *p_path = 0u;
        g_rl_r22_orig_vdf_path(preq, &path_err); rebuilt = 1;
    }
    uint32_t mark = __atomic_load_n(&g_rl_r22_mt_unmute_mark, __ATOMIC_ACQUIRE);
    uint32_t now  = __atomic_load_n(&g_rl_r22_unmute_tx_cnt, __ATOMIC_ACQUIRE);
    int need_b1 = (prev_md == 4u || rebuilt), need_b0 = (need_b1 || now <= mark || (p_st && *p_st != 0u));
    if (!need_b1 && !need_b0) return;
    uint32_t err1 = 0u, err0 = 0xffffffffu;
    if (need_b1) { uint8_t r1[6] = { 0u, 1u, 0u, 0u, 1u, 1u }; g_rl_r22_orig_yuv_mute(r1, &err1); }
    if (need_b0) {
        uint8_t r0[6] = { 0u, 0u, 0u, 0u, 1u, 1u };
        g_rl_r22_orig_yuv_mute(r0, &err0);
        __sync_add_and_fetch(&g_rl_r22_unmute_tx_cnt, 1u);
    }
    uint32_t pseq = __sync_add_and_fetch(&g_rl_r22_post_unmute_cnt, 1u);
    if (pseq <= 32u)
        logf_("RL_R22_POST_MT_UNMUTE #%u (mt=#%u): mode=(%u->%u) b1=%d(0x%x) b0=0x%x rpath=%d(0x%x)",
              pseq, mt_seq, prev_md, new_md, need_b1, err1, err0, rebuilt, path_err);
}

/* 2. vdf_set_path (+0x02b2c68c): 观测 + 休眠/回放后切 EE 强制下发 VDF 0x0400 */
static void rl_r22_hook_vdf_path(const uint32_t *in_3u32, uint32_t *out_err)
{
    if (!g_rl_r22_orig_vdf_path) { if (out_err) *out_err = 0u; return; }
    if (!in_3u32) { g_rl_r22_orig_vdf_path(in_3u32, out_err); return; }
    volatile uint8_t *p_path = g_rl_r22_app_base ? (volatile uint8_t *)(g_rl_r22_app_base + 0x082b42a8u) : NULL;
    uint8_t pre_p = p_path ? *p_path : 0xffu;
    int forced = 0;
    if (in_3u32[0] == 4u) {
        rl_r22_arm_ee_rebuild();
    } else if (p_path && (in_3u32[0] == 2u || in_3u32[0] == 3u) &&
               __atomic_exchange_n(&g_rl_r22_need_ee_rebuild, 0u, __ATOMIC_ACQ_REL) != 0u && pre_p == 1u) {
        *p_path = 0u;
        forced = 1;
    }

    g_rl_r22_orig_vdf_path(in_3u32, out_err);
    uint8_t post_p = p_path ? *p_path : 0xffu;
    uint32_t err_v = out_err ? *out_err : 0xffffffffu;
    uint32_t seq   = __sync_add_and_fetch(&g_rl_r22_path_cnt, 1u);
    if (seq <= 48u || forced) {
        logf_("RL_R22_VDF_PATH #%u: in=(%u,%u,%u) g_path=%u->%u forced=%d err=0x%x",
              seq, in_3u32[0], in_3u32[1], in_3u32[2],
              (unsigned)pre_p, (unsigned)post_p, forced, err_v);
    }
}

/* ========================================================================= */
/* 3. vdf_send_unified (+0x02b3a0ac): 全量 VDF 0x2001 透传观测（零盲区）     */
/* ========================================================================= */
static int rl_r22_hook_vdf_uni(const void *buf, uint32_t len, uint32_t ctx,
                               uint32_t qid, uint32_t flag)
{
    uintptr_t lr_raw = (uintptr_t)__builtin_return_address(0);
    int sdf_handled = 0;
    int sdf_rc = rl_r44_try_adapt_sdf_cmd(g_rl_r22_orig_vdf_uni, buf, len, ctx, qid, flag,
                                          lr_raw, g_rl_r22_app_base, &sdf_handled);
    if (sdf_handled) return sdf_rc;
    int rc = g_rl_r22_orig_vdf_uni ? g_rl_r22_orig_vdf_uni(buf, len, ctx, qid, flag) : 0;
    if (qid != 0x0059000eu) {
        rl_r45_obs_non_vdf_uni(buf, len, ctx, qid, flag, lr_raw, g_rl_r22_app_base, rc);
        return rc;
    }
    if (!buf || len < 4u) return rc;

    const uint8_t *b = (const uint8_t *)buf;
    uint16_t subsys = rl_r22_u16le(b, 0u);
    uint16_t cmd    = rl_r22_u16le(b, 2u);
    if (subsys != 0x2001u) return rc;
    if (cmd == 0x0309u && __atomic_exchange_n(&g_rl_r22_0309_rearmed, 1u, __ATOMIC_ACQ_REL) == 0u)
        g5_rearm_tp_hw("vdf_0309_boot");

    int is_crit = rl_r22_is_crit_vdf_cmd(cmd);
    uint32_t seq = is_crit ? __sync_add_and_fetch(&g_rl_r22_uni_crit_cnt, 1u)
                           : __sync_add_and_fetch(&g_rl_r22_uni_all_cnt, 1u);
    if ((is_crit && seq <= 200u) || (!is_crit && seq <= 48u)) {
        char hx[48];
        uint32_t n = (len < 20u) ? len : 20u;
        static const char hex[] = "0123456789abcdef";
        for (uint32_t i = 0u; i < n; i++) {
            hx[i * 2u]      = hex[b[i] >> 4];
            hx[i * 2u + 1u] = hex[b[i] & 0x0fu];
        }
        hx[n * 2u] = '\0';
        logf_("RL_R22_VDF_TX #%u%s: cmd=0x%04x len=%u flg=%u rc=%d raw=%s",
              seq, is_crit ? "C" : "O", (unsigned)cmd, len, flag, rc, hx);
    }
    return rc;
}

/* ========================================================================= */
/* 4. 统一安装入口                                                           */
/* ========================================================================= */
static inline void rl_r22_install_appfw(uintptr_t app_base)
{
    if (!app_base) return;
    g_rl_r22_app_base = app_base;

    static const unsigned char exp_yuv_mute[8] = {
        0xf0u, 0xb5u, 0x8bu, 0xb0u, 0x06u, 0x46u, 0x00u, 0xafu
    };
    static const unsigned char exp_vdf_path[8] = {
        0x2du, 0xe9u, 0xf0u, 0x43u, 0xa9u, 0xb0u, 0x04u, 0x46u
    };
    static const unsigned char exp_vdf_uni[8] = {
        0x2du, 0xe9u, 0xf0u, 0x43u, 0xc9u, 0xb0u, 0x02u, 0xafu
    };

    if (memcmp((const void *)(app_base + 0x02b2cae0u), exp_yuv_mute, 8u) == 0) {
        g_rl_r22_orig_yuv_mute = (rl_r22_yuv_mute_fn_t)make_thumb_trampoline_8(
            app_base + 0x02b2cae0u, (void *)rl_r22_hook_vdf_yuv_mute, "appFw:vdf_set_yuv_mute");
    } else {
        logf_("RL_R22_INIT WARN: appFw:vdf_set_yuv_mute (+0x02b2cae0) 8B 签名不匹配，跳过");
    }

    if (memcmp((const void *)(app_base + 0x02b2c68cu), exp_vdf_path, 8u) == 0) {
        g_rl_r22_orig_vdf_path = (rl_r22_vdf_path_fn_t)make_thumb_trampoline_8(
            app_base + 0x02b2c68cu, (void *)rl_r22_hook_vdf_path, "appFw:vdf_set_path");
    } else {
        logf_("RL_R22_INIT WARN: appFw:vdf_set_path (+0x02b2c68c) 8B 签名不匹配，跳过");
    }

    if (memcmp((const void *)(app_base + 0x02b3a0acu), exp_vdf_uni, 8u) == 0) {
        g_rl_r22_orig_vdf_uni = (rl_r22_vdf_uni_fn_t)make_thumb_trampoline_8(
            app_base + 0x02b3a0acu, (void *)rl_r22_hook_vdf_uni, "appFw:vdf_send_unified");
    } else {
        logf_("RL_R22_INIT WARN: appFw:vdf_send_unified (+0x02b3a0ac) 8B 签名不匹配，跳过");
    }

    uint8_t st0 = *(const volatile uint8_t *)(app_base + 0x082b4290u);
    uint8_t pt0 = *(const volatile uint8_t *)(app_base + 0x082b42a8u);
    logf_("RL_R22_INIT: yuv_mute=%p vdf_path=%p vdf_uni=%p init_st=%u init_path=%u",
          (void *)g_rl_r22_orig_yuv_mute, (void *)g_rl_r22_orig_vdf_path,
          (void *)g_rl_r22_orig_vdf_uni, (unsigned)st0, (unsigned)pt0);
}

#endif /* ZVE10_RAMLIVE */
#endif /* ASTRA_RAMLIVE_R22_VDF_H */
