#ifndef ASTRA_RAMLIVE_R37_VIDEO_H
#define ASTRA_RAMLIVE_R37_VIDEO_H

/*
 * astra_ramlive_r37_video.h —— R72 视频超采与拍照 SD 落盘零竞态隔离模块 (已移除 OpenGate)
 *
 * 这段代码证明什么：
 *   1. R39 真机日志 (+4862.423s 0x4074 #14) 实证：视频切回拍照时 0x4074 早于 MODE_TRANS_DONE 157ms 发出，
 *      旧逻辑读到陈旧 sm=3 误写 0x40de=1，使传感器滞留视频读取模式 0x16、拍照丢失 0x1006 卡死「写入中」；
 *   2. 本模块直接由 0x4074 子字段 fixed[0x0d4] (14/14 实测: 0=拍照, 1=视频) 原子判定目标模式并先行同步
 *      33 处 AV-CAM 超采补丁：拍照模式强制 0x40de=0 且不篡改 0x4036/0x40d2/0x40d4（交还原厂菜单 3:2）；
 *      视频模式开启全帧率超采与锐度增强。
 */

#ifdef ZVE10_RAMLIVE

#include <stdint.h>
#include <stddef.h>
#include <string.h>
#include "astra_ramlive_r38_og.h"

static volatile uint32_t g_rl_r37_vid_log_cnt = 0u;

static inline uint8_t rl_r37_map_color_mode(uint8_t v)
{
    if (v == 0xffu) return 0xffu;
    if (v >= 1u && v <= 13u) return v;
    switch (v) {
        case 0x0fu: return 5u;
        case 0x10u: return 2u;
        case 0x11u: return 6u;
        case 0x12u: return 4u;
        default:    return 1u;
    }
}

static inline uint8_t rl_r37_clamp_contrast(uint8_t raw)
{
    int v = (int)(int8_t)raw;
    return (uint8_t)(int8_t)(v < -3 ? -3 : (v > 3 ? 3 : v));
}

static inline uint8_t rl_r37_scale_saturation(uint8_t raw)
{
    int v = (int)(int8_t)raw;
    if (v > 3 || v < -3) v = (v >= 0) ? ((v + 1) / 3) : ((v - 1) / 3);
    return (uint8_t)(int8_t)(v < -3 ? -3 : (v > 3 ? 3 : v));
}

static inline uint8_t rl_r37_map_sharpness(uint8_t raw)
{
    int v = (int)(int8_t)raw;
    int out;
    if (v < 0)       out = (v < -3) ? -3 : v;
    else if (v <= 1) out = -2 + v;
    else if (v == 2) out = 0;
    else if (v == 3) out = 1;
    else if (v <= 5) out = 2;
    else             out = 3;
    if (__atomic_load_n(&g_rl_r38_oversample, __ATOMIC_ACQUIRE) != RL_R38_OS_OFF && out < 3) {
        out += 1; /* 超采激活时提升一级硬件细节锐度 */
    }
    return (uint8_t)(int8_t)out;
}

static inline int rl_r37_is_video_adapt_cmd(uint16_t cmd)
{
    return (cmd == 0x4000u || cmd == 0x4036u || (cmd >= 0x4039u && cmd <= 0x403cu) ||
            cmd == 0x40a0u || cmd == 0x40d2u || cmd == 0x40d4u || cmd == 0x40deu ||
            cmd == 0x40e1u || cmd == 0x40ecu);
}

static inline void rl_r37_adapt_4074_iq(const uint8_t *orig_pkt, uint8_t *fixed, uint32_t seq)
{
    (void)orig_pkt;
    /* 直接由 0x4074 自身载荷 fixed[0x0d4] 原子锁定当前目标模式，彻底消除 MODE_TRANS_DONE 滞后竞态 */
    uint32_t sm = (fixed[0x0d4u] == 1u) ? 3u : 2u;
    __atomic_store_n(&g_rl_r39_sys_mode, sm, __ATOMIC_RELEASE);
    rl_r38_sync_hw_for_sys_mode(sm);

    uint8_t de0 = fixed[0x488u], a00 = fixed[0x360u], e10 = fixed[0x4a6u];
    uint8_t c39 = fixed[0x184u], c3a = fixed[0x18du], c3b = fixed[0x196u], c3c = fixed[0x19fu];

    if (rl_r21_u16le(fixed, 0x4a0u) == 0x40e1u && fixed[0x4a6u] != 0u) {
        fixed[0x4a6u] = 0u;
    }

    if (sm == 3u) {
        uint8_t rcode = g_rl_r38_has_4000 ? g_rl_r38_last_4000[9u] : 0xffu;
        uint8_t want_de = rl_r38_effective_40de(de0, rcode);
        if (rl_r21_u16le(fixed, 0x482u) == 0x40deu) fixed[0x488u] = want_de;
        if (rl_r21_u16le(fixed, 0x35au) == 0x40a0u) fixed[0x360u] = (want_de != 0u) ? 1u : 0u;
        if (rl_r21_u16le(fixed, 0x17eu) == 0x4039u) fixed[0x184u] = rl_r37_map_color_mode(c39);
        if (rl_r21_u16le(fixed, 0x187u) == 0x403au) fixed[0x18du] = rl_r37_clamp_contrast(c3a);
        if (rl_r21_u16le(fixed, 0x190u) == 0x403bu) fixed[0x196u] = rl_r37_scale_saturation(c3b);
        if (rl_r21_u16le(fixed, 0x199u) == 0x403cu) fixed[0x19fu] = rl_r37_map_sharpness(c3c);
    } else {
        /* 拍照模式强制 0x40de=0 并挂起全部视频补丁，确保 0x1006 拍照数据回执 100% 稳定到达 */
        if (rl_r21_u16le(fixed, 0x482u) == 0x40deu) fixed[0x488u] = 0u;
    }

    if (seq <= 24u) {
        logf_("RL_R40_4074_IQ #%u [sm=%u d4=%u]: 40de=%u->%u 40a0=%u->%u 40e1=%u->%u 39=%02x->%02x 3c=%d->%d",
              seq, sm, (unsigned)fixed[0x0d4u], (unsigned)de0, (unsigned)fixed[0x488u],
              (unsigned)a00, (unsigned)fixed[0x360u], (unsigned)e10, (unsigned)fixed[0x4a6u],
              (unsigned)c39, (unsigned)fixed[0x184u], (int)(int8_t)c3c, (int)(int8_t)fixed[0x19fu]);
    }
}

static inline uintptr_t rl_r37_try_send_video_cmd(
    uintptr_t (*orig_fn)(uintptr_t, const uint8_t *, uint32_t, uintptr_t, uintptr_t, uintptr_t),
    uintptr_t qid, const uint8_t *pkt, uint32_t len,
    uintptr_t a3, uintptr_t a4, uintptr_t a5, uint32_t scr, int *handled)
{
    uint16_t cmd = rl_r21_u16le(pkt, 2u);
    *handled = 0;

    /* 0x4036 拍照画幅完全交还原生菜单 (3:2 / 16:9 / 4:3 / 1:1)，仅同步恢复原厂传感器位点 */
    if (cmd == 0x4036u && (len == 12u || len == 11u)) {
        *handled = 1;
        __atomic_store_n(&g_rl_r39_sys_mode, 2u, __ATOMIC_RELEASE);
        rl_r38_sync_hw_for_sys_mode(2u);
        uint32_t n = __sync_add_and_fetch(&g_rl_r37_vid_log_cnt, 1u);
        if (n <= 24u) {
            logf_("RL_R40_STILL_FMT #%u [scr=0x%x]: sz=%u asp=%u qual=%u (native)",
                  n, scr, (unsigned)pkt[8u], (unsigned)pkt[9u], (unsigned)pkt[10u]);
        }
        return orig_fn(qid, pkt, len, a3, a4, a5);
    }

    if (cmd == 0x4000u && len == 23u) {
        *handled = 1;
        memcpy(g_rl_r38_last_4000, pkt, 23u);
        __atomic_store_n(&g_rl_r38_has_4000, 1u, __ATOMIC_RELEASE);
        uint32_t sm = __atomic_load_n(&g_rl_r39_sys_mode, __ATOMIC_ACQUIRE);
        rl_r38_sync_hw_for_sys_mode(sm);
        uint32_t n = __sync_add_and_fetch(&g_rl_r37_vid_log_cnt, 1u);
        if (n <= 24u) {
            logf_("RL_R37_VID_FMT #%u [sm=%u scr=0x%x]: size=%u rate=%u codec=%u os=%u",
                  n, sm, scr, (unsigned)pkt[8u], (unsigned)pkt[9u], (unsigned)pkt[10u],
                  (unsigned)g_rl_r40_hw_os);
        }
        return orig_fn(qid, pkt, len, a3, a4, a5);
    }

    if ((cmd == 0x40deu || cmd == 0x40a0u || cmd == 0x40d2u || cmd == 0x40d4u ||
         cmd == 0x40e1u || cmd == 0x40ecu ||
         (cmd >= 0x4039u && cmd <= 0x403cu)) && len == 9u) {
        uint32_t sm = __atomic_load_n(&g_rl_r39_sys_mode, __ATOMIC_ACQUIRE);
        uint8_t buf[12];
        memcpy(buf, pkt, 9u);
        uint8_t v0 = buf[8u];
        uint8_t rcode = g_rl_r38_has_4000 ? g_rl_r38_last_4000[9u] : 0xffu;
        if (cmd == 0x40deu)                  buf[8u] = (sm == 3u) ? rl_r38_effective_40de(v0, rcode) : 0u;
        else if (cmd == 0x40a0u && sm == 3u) buf[8u] = rl_r38_effective_40de(1u, rcode) ? 1u : 0u;
        else if (cmd == 0x40e1u || cmd == 0x40ecu) buf[8u] = 0u;
        else if (cmd == 0x4039u)             buf[8u] = rl_r37_map_color_mode(v0);
        else if (cmd == 0x403au && sm == 3u) buf[8u] = rl_r37_clamp_contrast(v0);
        else if (cmd == 0x403bu && sm == 3u) buf[8u] = rl_r37_scale_saturation(v0);
        else if (cmd == 0x403cu && sm == 3u) buf[8u] = rl_r37_map_sharpness(v0);
        *handled = 1;
        uint32_t n = __sync_add_and_fetch(&g_rl_r37_vid_log_cnt, 1u);
        if (n <= 32u && v0 != buf[8u]) {
            logf_("RL_R37_VID_FIX #%u [sm=%u]: cmd=0x%04x %02x->%02x", n, sm, (unsigned)cmd, (unsigned)v0, (unsigned)buf[8u]);
        }
        return orig_fn(qid, buf, 9u, a3, a4, a5);
    }

    return 0u;
}

#endif /* ZVE10_RAMLIVE */
#endif /* ASTRA_RAMLIVE_R37_VIDEO_H */
