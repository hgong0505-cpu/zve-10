#ifndef ASTRA_RAMLIVE_R26_STILLREC_H
#define ASTRA_RAMLIVE_R26_STILLREC_H

/*
 * 这段代码证明什么：
 *   1. 真机 R25 日志实证：SD 卡写文件与 Gen5 DATABASE.BIN 创建/加载已完全打通
 *      (Fsys_Mkdir/Open rc=0, RepairFinished 0x1028)，但每次单拍在收到 CAMLIRO 0x1006 后，
 *      appFw.so 打印 "mpr_RecordStill J0, H0, R0:(0x0, 0x0,0x0) J1, H1, R1:(0x0, 0x0, 0x0)"
 *      并触发 libmp5::mpr::RecordStill 返回 mpr_err [0x3]；
 *   2. 交叉反汇编 Gen4 libObj.so (@ 0x0b1d3f4 & 0x0a24d88) 与 Gen5 appFw.so (@ 0x02b4f568)
 *      证明唯一根因是 CAMLIRO cmd=0x1006 拍照完成通知包的 RawInfo 尺寸差异：
 *        - 共同前缀 [0x000..0x283] (0x284 B):
 *            +0x00c: capture_id (u32)
 *            +0x024: common_info (0x90 B)
 *            +0x0b4: JpgInfo     (0xb0 B, 11x16B BufferArea 与 Gen5 完全同构)
 *            +0x164: Gen4 RawInfo (0x120 B, 18x16B BufferArea，为 Gen5 0x140 B 精确前缀)
 *        - Gen5 在 +0x284..+0x2a3 新增 0x20 B 尾部 RawInfo 扩展区 (+0x120/+0x130 可选区)，
 *          导致后续字段整体右移：
 *            Gen4 +0x284..+0x28b (8B, prop 0x100e, fmt @ +0x288) -> Gen5 +0x2a4..+0x2ab (fmt @ +0x2a8)
 *            Gen4 +0x28c..+0x29b (16B, prop 0x100f)              -> Gen5 +0x2ac..+0x2bb
 *            Gen4 +0x2a0..+0x2a7 (8B, prop 0x1012: jpg/raw id)   -> Gen5 +0x2bc..+0x2c3
 *      未适配时 Gen5 从 +0x2a8 读到 Gen4 prop 0x101b + 越界垃圾值 (!= 0/1/2)，
 *      把 slot0/slot1 kind 全留为 3 (NONE)，导致 J0/H0/R0/J1/H1/R1 全为 NULL；
 *   3. 本文件在现有 appFw:liro_rx_dispatch (+0x02b4e658) 钩子内，对 cmd=0x1006 构造 0x2d0 B
 *      栈副本并按上述精确偏移重排后透传，零新增二进制 patch 点，零影响 appFwBoot_usb_safe.so。
 */

#ifdef ZVE10_RAMLIVE

#include <stdint.h>
#include <stddef.h>
#include <string.h>

static volatile uint32_t g_rl_r26_1006_cnt = 0u;

static inline uint16_t rl_r26_u16le(const uint8_t *p, size_t off)
{
    return (uint16_t)((uint16_t)p[off] | ((uint16_t)p[off + 1u] << 8));
}

static inline uint32_t rl_r26_u32le(const uint8_t *p, size_t off)
{
    return ((uint32_t)p[off])
         | ((uint32_t)p[off + 1u] << 8)
         | ((uint32_t)p[off + 2u] << 16)
         | ((uint32_t)p[off + 3u] << 24);
}

static inline int rl_r26_repack_1006(const uint8_t *src, uint8_t dst[0x2d0])
{
    uint32_t seq     = __sync_add_and_fetch(&g_rl_r26_1006_cnt, 1u);
    uint16_t hdr_len = rl_r26_u16le(src, 0x004u);
    uint32_t cap_id  = rl_r26_u32le(src, 0x00cu);
    uint32_t g4_284  = rl_r26_u32le(src, 0x284u);
    uint32_t g4_fmt  = rl_r26_u32le(src, 0x288u);
    uint32_t g4_2a0  = rl_r26_u32le(src, 0x2a0u);
    uint32_t g4_2a4  = rl_r26_u32le(src, 0x2a4u);
    uint16_t g4_2a8  = rl_r26_u16le(src, 0x2a8u);

    uint32_t j_h80   = rl_r26_u32le(src, 0x0b4u + 0x80u);
    uint32_t j_sz88  = rl_r26_u32le(src, 0x0b4u + 0x88u);
    uint32_t j_t8c   = rl_r26_u32le(src, 0x0b4u + 0x8cu);
    uint32_t j_h90   = rl_r26_u32le(src, 0x0b4u + 0x90u);
    uint32_t j_sz98  = rl_r26_u32le(src, 0x0b4u + 0x98u);
    uint32_t j_t9c   = rl_r26_u32le(src, 0x0b4u + 0x9cu);
    uint32_t r_h80   = rl_r26_u32le(src, 0x164u + 0x80u);
    uint32_t r_h110  = rl_r26_u32le(src, 0x164u + 0x110u);

    /* 若本包已为 Gen5 布局（长度 >= 0x2c4 且 +0x288 非 0..2 而 +0x2a8 为 0..2），直接透传 */
    if (g4_fmt > 2u && hdr_len >= 0x2c4u) {
        uint32_t g5_fmt = rl_r26_u32le(src, 0x2a8u);
        if (g5_fmt <= 2u) {
            if (seq <= 16u) {
                logf_("RL_R26_1006_FIX #%u: PASSTHROUGH (already Gen5 len=0x%x fmt=%u cap=0x%x)",
                      seq, (unsigned)hdr_len, (unsigned)g5_fmt, (unsigned)cap_id);
            }
            return 0;
        }
    }

    memset(dst, 0, 0x2d0u);
    /* 1. 共同前缀: hdr(0x24) + common_info(0x90) + JpgInfo(0xb0) + Gen4 RawInfo(0x120) */
    memcpy(dst + 0x000u, src + 0x000u, 0x284u);
    /* 2. dst[0x284..0x2a3] 保持 0x00 (Gen5 RawInfo 尾部 +0x120/+0x130 可选区 32B) */
    /* 3. prop 0x100e (8B, fmt @ +0x288 -> +0x2a8) + prop 0x100f (16B -> +0x2ac..+0x2bb) */
    memcpy(dst + 0x2a4u, src + 0x284u, 0x18u);
    /* 4. prop 0x1012 (8B: +0x2a0/+0x2a4 -> Gen5 +0x2bc/+0x2c0) */
    memcpy(dst + 0x2bcu, src + 0x2a0u, 0x08u);

    if (seq <= 24u) {
        logf_("RL_R26_1006_FIX #%u: REPACK +0x20@0x284 len=0x%x cap=0x%x fmt=%u(raw284=0x%x orig2a8=0x%04x) "
              "id=(0x%x,0x%x) jpg80=(0x%x,0x%x,0x%x) jpg90=(0x%x,0x%x,0x%x) raw=(0x%x,0x%x)",
              seq, (unsigned)hdr_len, (unsigned)cap_id, (unsigned)g4_fmt, (unsigned)g4_284,
              (unsigned)g4_2a8, (unsigned)g4_2a0, (unsigned)g4_2a4,
              (unsigned)j_h80, (unsigned)j_sz88, (unsigned)j_t8c,
              (unsigned)j_h90, (unsigned)j_sz98, (unsigned)j_t9c,
              (unsigned)r_h80, (unsigned)r_h110);
    }
    return 1;
}

__attribute__((noinline))
static uintptr_t rl_r26_dispatch_1006(void *msg_buf, uintptr_t (*orig_rx)(void *))
{
    uint8_t dst[0x2d0];
    if (rl_r26_repack_1006((const uint8_t *)msg_buf, dst)) {
        return orig_rx(dst);
    }
    return orig_rx(msg_buf);
}

#endif /* ZVE10_RAMLIVE */
#endif /* ASTRA_RAMLIVE_R26_STILLREC_H */
