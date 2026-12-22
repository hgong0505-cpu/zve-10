#ifndef ASTRA_RAMLIVE_R21_TX_H
#define ASTRA_RAMLIVE_R21_TX_H

/*
 * 这段代码证明什么：
 *   1. R21: 在 appFw:disp_cmd_send (+0x02b516a4) 发送路径中，对 0x4074 (1796B->1695B)
 *      删除 0x412e 多出的 +0x63c 字节左移对齐 171 个 Gen4 子包，并将单发 0x412e (10B->9B) 截断；
 *   2. R23-Fix1 (单拍全机械双帘改前帘电子快门 EFCS):
 *      - 在 0x4074 重排缓冲（经 tag 0x4105@0x569 / 0x4099@0x32b / 0x40e3@0x4b2 校验）与单发路径中，
 *        将 ZV-1M2 硬编码的 0x4105 (ShutterType: 1=Mech) 适配为 0 (Auto)，
 *        经 rl_r78_get_shutter_hw_cfg 统一适配 0x4105/0x4099(0=EFCS ON,1=EFCS OFF)/0x40e3 快门硬件三元组；
 *   3. R23-Fix2 (连拍崩溃硬复位修复):
 *      - 追踪 0x400e / 0x4074@0x52 的 drive_mode；当 0x401b (SET_CAP_MODE, len=16) 下发
 *        ZV-1M2 连拍枚举 cap_mode=0x21 (Hi+/Hi) 或 0x1a (Lo) 时，按 ZV-E10 libObj.so 协议
 *        重映射为 cap_mode=0x01 (普通连拍)，规避 AV-CAM.BIN 10 处致命分叉与 FATAL trap；
 *   4. R23 零盲区观测：扩展 31 条成像/驱动/连拍/包围/快门 TX 命令（600 条配额）及 0x4074 子字段转储。
 */

#ifdef ZVE10_RAMLIVE

#include <stdint.h>
#include <stddef.h>
#include <string.h>

static volatile uint32_t g_rl_r21_img_log_cnt   = 0u;
static volatile uint32_t g_rl_r21_4074_cnt      = 0u;
static volatile uint32_t g_rl_r21_412e_cnt      = 0u;
static volatile uint32_t g_rl_r23_401b_fix_cnt  = 0u;
static volatile uint32_t g_rl_r23_shut_fix_cnt  = 0u;

static inline uint16_t rl_r21_u16le(const uint8_t *p, size_t off)
{
    return (uint16_t)p[off] | ((uint16_t)p[off + 1u] << 8);
}

static inline uint32_t rl_r21_u32le(const uint8_t *p, size_t off)
{
    return (uint32_t)p[off] | ((uint32_t)p[off + 1u] << 8) |
           ((uint32_t)p[off + 2u] << 16) | ((uint32_t)p[off + 3u] << 24);
}

#include "astra_ramlive_r37_video.h"

static inline int rl_r21_is_imaging_tx_cmd(uint8_t sub, uint16_t cmd)
{
    if (sub == 0u) return (cmd == 0x3006u);
    if (sub != 5u) return 0;
    switch (cmd) {
        case 0x4004u: case 0x400eu: case 0x4016u: case 0x4017u:
        case 0x4019u: case 0x401au: case 0x401bu: case 0x401cu:
        case 0x401du: case 0x401eu: case 0x4023u: case 0x402au:
        case 0x4031u: case 0x4032u: case 0x4038u: case 0x4042u:
        case 0x4043u: case 0x4044u: case 0x4045u: case 0x4049u:
        case 0x406bu: case 0x406cu: case 0x4073u: case 0x4074u: case 0x408bu:
        case 0x4099u: case 0x40e0u: case 0x40e3u: case 0x4104u:
        case 0x4105u: case 0x412eu: case 0x412fu:
            return 1;
        default:
            return 0;
    }
}

static inline int rl_r21_want_img_log(uint8_t sub, uint16_t cmd)
{
    static volatile uint32_t s_4049_cnt = 0u;
    if (!rl_r21_is_imaging_tx_cmd(sub, cmd)) return 0;
    if (sub == 5u && cmd == 0x4049u && __sync_add_and_fetch(&s_4049_cnt, 1u) > 8u) return 0;
    return (__sync_add_and_fetch(&g_rl_r21_img_log_cnt, 1u) <= 600u);
}

static inline int rl_r47_is_own_sht_pkt(const uint8_t *pkt, uint32_t len)
{
    return (pkt && len >= 8u && ((rl_r21_u32le(pkt, 4u) & 0xfffff000u) == 0x80007000u));
}

static inline int rl_r21_needs_adapt(uint8_t sub, uint16_t cmd)
{
    if (sub != 5u) return 0;
    return (cmd == 0x4049u || cmd == 0x4073u || cmd == 0x4074u || cmd == 0x412eu || cmd == 0x400eu ||
            cmd == 0x4044u || cmd == 0x401bu || cmd == 0x4099u || cmd == 0x40e3u ||
            cmd == 0x4105u || rl_r37_is_video_adapt_cmd(cmd));
}

typedef uintptr_t (*rl_r21_disp_send_fn_t)(uintptr_t qid, const uint8_t *pkt, uint32_t len,
                                           uintptr_t a3, uintptr_t a4, uintptr_t a5);

static inline void rl_r23_adapt_4074_fields(uint8_t *fixed, uint32_t seq, uint32_t scr)
{
    uint16_t t_0e = rl_r21_u16le(fixed, 0x04cu), t_73 = rl_r21_u16le(fixed, 0x2d8u);
    uint16_t t_99 = rl_r21_u16le(fixed, 0x32bu), t_e3 = rl_r21_u16le(fixed, 0x4b2u), t_05 = rl_r21_u16le(fixed, 0x569u);

    uint8_t dm0e = fixed[0x052u], sp0e = fixed[0x053u];
    uint32_t cnt0e = rl_r21_u32le(fixed, 0x054u);
    if (t_0e == 0x400eu) __atomic_store_n(&g_rl_r23_drive_mode, (uint32_t)dm0e, __ATOMIC_RELEASE);

    uint8_t orig_e3 = (t_e3 == 0x40e3u) ? fixed[0x4b8u] : 0u, orig_05 = fixed[0x56fu], orig_99 = fixed[0x331u];
    uint8_t o73s = fixed[0x2deu], o73c = fixed[0x2dfu], w73s = 1u, w73c = 1u;
    if (t_e3 == 0x40e3u) __atomic_store_n(&g_rl_r47_app_e3, orig_e3 ? 1u : 0u, __ATOMIC_RELEASE);
    if (t_05 == 0x4105u) __atomic_store_n(&g_rl_r47_app_05, (uint32_t)orig_05, __ATOMIC_RELEASE);

    uint8_t w05 = 0u, w99 = 1u, sil_e3 = 0u;
    (void)rl_r78_get_shutter_hw_cfg(&w05, &w99, &sil_e3);
    rl_r78_get_af_pri(&w73s, &w73c);
    if (t_73 == 0x4073u) { fixed[0x2deu] = w73s; fixed[0x2dfu] = w73c; }
    if (t_e3 == 0x40e3u) { fixed[0x4b8u] = sil_e3; __atomic_store_n(&g_rl_r23_silent_mode, (uint32_t)sil_e3, __ATOMIC_RELEASE); }
    if (t_05 == 0x4105u) fixed[0x56fu] = w05;
    if (t_99 == 0x4099u) fixed[0x331u] = w99;

    if (seq <= 16u) {
        logf_("RL_R23_4074_CAP #%u [scr=0x%x]: tags=(%04x,%04x,%04x,%04x,%04x) "
              "dm0e=(%u,%u,%u) mf=(%02x,%02x,%02x,%02x) c1c=(%02x,%02x) d1d=(%02x,%02x,%02x) "
              "e1e=%02x s32=(%02x,%02x) sil=%u efcs99=(%u->%u) sht05=(%u->%u) p73=(%u->%u,%u->%u)",
              seq, scr, t_0e, t_73, t_99, t_e3, t_05,
              (unsigned)dm0e, (unsigned)sp0e, (unsigned)cnt0e,
              (unsigned)fixed[0x098u], (unsigned)fixed[0x0a1u],
              (unsigned)fixed[0x0b3u], (unsigned)fixed[0x0bcu],
              (unsigned)fixed[0x0c5u], (unsigned)fixed[0x0c6u],
              (unsigned)fixed[0x0d3u], (unsigned)fixed[0x0d4u], (unsigned)fixed[0x0d5u],
              (unsigned)fixed[0x0deu], (unsigned)fixed[0x162u], (unsigned)fixed[0x163u],
              (unsigned)sil_e3, (unsigned)orig_99, (unsigned)fixed[0x331u],
              (unsigned)orig_05, (unsigned)fixed[0x56fu],
              (unsigned)o73s, (unsigned)fixed[0x2deu], (unsigned)o73c, (unsigned)fixed[0x2dfu]);
    }
}

/* 仅对需要跨代适配的 sub=5 指令走独立栈帧，避免常驻开销 */
static __attribute__((noinline)) uintptr_t rl_r21_send_adapted(
    rl_r21_disp_send_fn_t orig_fn, uintptr_t qid, const uint8_t *pkt, uint32_t len,
    uintptr_t a3, uintptr_t a4, uintptr_t a5, uint32_t scr)
{
    if (!orig_fn) return 0u;
    if (!pkt || len < 4u) return orig_fn(qid, pkt, len, a3, a4, a5);

    uint8_t  sub = pkt[0];
    uint16_t cmd = rl_r21_u16le(pkt, 2u);
    if (sub != 5u) return orig_fn(qid, pkt, len, a3, a4, a5);

    if (cmd == 0x4049u) {
        uintptr_t crc = 0u;
        if (rl_h13_4049_try_coalesce(qid, pkt, len, a4, a5, scr, &crc)) return crc;
        uintptr_t rc49 = orig_fn(qid, pkt, len, a3, a4, a5);
        rl_h13_4049_commit(qid, pkt, len, a4, a5, rc49);
        return rc49;
    }
    if (cmd == 0x4074u && len == 0x704u) {
        rl_h13_4049_reset();
        uint16_t t_2e = rl_r21_u16le(pkt, 0x635u);
        uint16_t t_31 = rl_r21_u16le(pkt, 0x63fu);
        uint16_t t_6f = rl_r21_u16le(pkt, 0x699u);
        uint16_t t_04 = rl_r21_u16le(pkt, 0x013u);
        uint16_t t_2a = rl_r21_u16le(pkt, 0x12du);
        uint16_t t_38 = rl_r21_u16le(pkt, 0x173u);
        uint16_t t_6b = rl_r21_u16le(pkt, 0x290u);
        uint16_t t_6c = rl_r21_u16le(pkt, 0x299u);
        uint32_t seq  = __sync_add_and_fetch(&g_rl_r21_4074_cnt, 1u);

        if (t_2e == 0x412eu && t_31 == 0x4131u && t_6f == 0x416fu) {
            uint8_t fixed[0x6a0];
            memcpy(fixed, pkt, 0x63cu);                  /* 0x000..0x63b: 含 0x412e[0..8] */
            memcpy(fixed + 0x63cu, pkt + 0x63du, 0x63u); /* 0x63d..0x69f -> 0x63c..0x69e */
            rl_r23_adapt_4074_fields(fixed, seq, scr);
            rl_r37_adapt_4074_iq(pkt, fixed, seq);
            if (seq <= 16u) {
                logf_("RL_R21_TX_4074 #%u [scr=0x%x]: REPACK 1796->1695 (-1B@0x63c b63b=%02x b63c=%02x) "
                      "tags=(%04x,%04x,%04x,%04x,%04x) "
                      "m04=(%02x,%02x,%02x) af2a=(%02x,%02x) lk38=(%02x,%02x,%02x) im6b=%u sm6c=%u",
                      seq, scr, (unsigned)pkt[0x63bu], (unsigned)pkt[0x63cu],
                      t_04, t_2a, t_38, t_6b, t_6c,
                      (unsigned)pkt[0x019u], (unsigned)pkt[0x01au], (unsigned)pkt[0x01bu],
                      (unsigned)pkt[0x133u], (unsigned)pkt[0x134u],
                      (unsigned)pkt[0x179u], (unsigned)pkt[0x17au], (unsigned)pkt[0x17bu],
                      (unsigned)pkt[0x296u], (unsigned)pkt[0x29fu]);
            }
            uintptr_t rc74 = orig_fn(qid, fixed, 0x69fu, a3, a4, a5);
            return rc74;
        }
        if (seq <= 16u) {
            logf_("RL_R21_TX_4074 #%u [scr=0x%x]: PASSTHROUGH anchor=(%04x,%04x,%04x)",
                  seq, scr, t_2e, t_31, t_6f);
        }
        return orig_fn(qid, pkt, len, a3, a4, a5);
    }

    if (rl_r47_is_own_sht_pkt(pkt, len)) {
        return orig_fn(qid, pkt, len, a3, a4, a5);
    }

    if (cmd == 0x400eu && len >= 9u) {
        __atomic_store_n(&g_rl_r23_drive_mode, (uint32_t)pkt[8u], __ATOMIC_RELEASE);
        return orig_fn(qid, pkt, len, a3, a4, a5);
    }

    if (cmd == 0x4073u && len >= 10u) {
        uint8_t ws = 1u, wc = 1u;
        rl_r78_get_af_pri(&ws, &wc);
        if (pkt[8u] != ws || pkt[9u] != wc) {
            uint8_t fix73[12];
            memcpy(fix73, pkt, 10u);
            fix73[8u] = ws; fix73[9u] = wc;
            return orig_fn(qid, fix73, len, a3, a4, a5);
        }
        return orig_fn(qid, pkt, len, a3, a4, a5);
    }

    if (cmd == 0x4044u) {
        if (rl_r78_check_release_block(0) != 0) return 0u;
        rl_r78_on_tx_4044();
        return orig_fn(qid, pkt, len, a3, a4, a5);
    }

    if (cmd == 0x40e3u && len >= 9u) {
        __atomic_store_n(&g_rl_r47_app_e3, pkt[8u] ? 1u : 0u, __ATOMIC_RELEASE);
        uint8_t want = 0u;
        (void)rl_r78_get_shutter_hw_cfg(NULL, NULL, &want);
        if (pkt[8u] != want) {
            uint8_t fixede3[12];
            memcpy(fixede3, pkt, 9u);
            fixede3[8u] = want;
            __atomic_store_n(&g_rl_r23_silent_mode, (uint32_t)want, __ATOMIC_RELEASE);
            return orig_fn(qid, fixede3, 9u, a3, a4, a5);
        }
        __atomic_store_n(&g_rl_r23_silent_mode, (uint32_t)pkt[8u], __ATOMIC_RELEASE);
        return orig_fn(qid, pkt, len, a3, a4, a5);
    }

    if (cmd == 0x401bu && len == 16u) {
        uint8_t  cap   = pkt[8u];
        uint8_t  spd   = pkt[9u];
        uint8_t  stop  = pkt[10u];
        uint8_t  fmt   = pkt[11u];
        uint32_t burst = rl_r21_u32le(pkt, 12u);
        uint32_t dm    = __atomic_load_n(&g_rl_r23_drive_mode, __ATOMIC_ACQUIRE);
        if ((cap == 0x21u || cap == 0x1au) &&
            (dm == 1u || (stop == 0u && burst == 0u))) {
            uint8_t fixed1b[16];
            memcpy(fixed1b, pkt, 16u);
            fixed1b[8u] = 0x01u; /* ZV-E10 原生普通连拍 cap_mode=0x01 */
            uint32_t seq = __sync_add_and_fetch(&g_rl_r23_401b_fix_cnt, 1u);
            if (seq <= 32u) {
                logf_("RL_R23_401B_FIX #%u [scr=0x%x]: cap 0x%02x->0x01 dm=%u spd=%u stop=%u fmt=%u burst=%u",
                      seq, scr, (unsigned)cap, dm, (unsigned)spd,
                      (unsigned)stop, (unsigned)fmt, (unsigned)burst);
            }
            return orig_fn(qid, fixed1b, 16u, a3, a4, a5);
        }
        return orig_fn(qid, pkt, len, a3, a4, a5);
    }

    if (cmd == 0x4105u && len == 9u) {
        __atomic_store_n(&g_rl_r47_app_05, (uint32_t)pkt[8u], __ATOMIC_RELEASE);
        uint8_t want = 0u, we3 = 0u;
        (void)rl_r78_get_shutter_hw_cfg(&want, NULL, &we3);
        if (pkt[8u] != want) {
            uint8_t fixed05[12];
            memcpy(fixed05, pkt, 9u);
            fixed05[8u] = want;
            uint32_t seq = __sync_add_and_fetch(&g_rl_r23_shut_fix_cnt, 1u);
            if (seq <= 32u) logf_("RL_R23_SHUT_FIX #%u [scr=0x%x]: cmd=0x4105 %u->%u (e3=%u)", seq, scr, (unsigned)pkt[8u], (unsigned)want, (unsigned)we3);
            return orig_fn(qid, fixed05, 9u, a3, a4, a5);
        }
        return orig_fn(qid, pkt, len, a3, a4, a5);
    }

    if (cmd == 0x4099u && len == 9u) {
        uint8_t want = 1u, we3 = 0u;
        (void)rl_r78_get_shutter_hw_cfg(NULL, &want, &we3);
        if (pkt[8u] != want) {
            uint8_t fixed99[12];
            memcpy(fixed99, pkt, 9u);
            fixed99[8u] = want;
            uint32_t seq = __sync_add_and_fetch(&g_rl_r23_shut_fix_cnt, 1u);
            if (seq <= 32u) logf_("RL_R23_SHUT_FIX #%u [scr=0x%x]: cmd=0x4099 %u->%u (e3=%u)", seq, scr, (unsigned)pkt[8u], (unsigned)want, (unsigned)we3);
            return orig_fn(qid, fixed99, 9u, a3, a4, a5);
        }
        return orig_fn(qid, pkt, len, a3, a4, a5);
    }

    if (cmd == 0x412eu && len == 10u) {
        uint8_t fixed2e[12];
        memcpy(fixed2e, pkt, 9u);
        uint32_t seq = __sync_add_and_fetch(&g_rl_r21_412e_cnt, 1u);
        if (seq <= 24u) {
            logf_("RL_R21_TX_412E #%u [scr=0x%x]: TRUNC 10->9 b8=%02x drop_b9=%02x",
                  seq, scr, (unsigned)pkt[8u], (unsigned)pkt[9u]);
        }
        return orig_fn(qid, fixed2e, 9u, a3, a4, a5);
    }

    {
        int handled = 0;
        uintptr_t vrc = rl_r37_try_send_video_cmd(orig_fn, qid, pkt, len, a3, a4, a5, scr, &handled);
        if (handled) return vrc;
    }

    return orig_fn(qid, pkt, len, a3, a4, a5);
}

#endif /* ZVE10_RAMLIVE */
#endif /* ASTRA_RAMLIVE_R21_TX_H */
