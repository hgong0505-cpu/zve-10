#ifndef ASTRA_RAMLIVE_R26_STILLREC_H
#define ASTRA_RAMLIVE_R26_STILLREC_H

/*
 * 这段代码证明什么：
 *   1. 真机 R25/H19v2 日志与 Gen4 libObj.so (@ 0x0d873a0 & 0x0a24d88)、Gen4 libmprctrl.so (@ 0x023bdc)
 *      及 Gen5 libmp5.so (stillrecord::_make_add_if_t @ 0x0e39b4, _shrare @ 0x0e220e, _free @ 0x0e2b70)
 *      交叉反汇编实证 CAMLIRO cmd=0x1006 拍照通知包 RawInfo (Gen4 0x120 B -> Gen5 0x140 B) 的精确字段布局：
 *        - 共同前缀 [0x000..0x253] (0x254 B):
 *            +0x00c: capture_id (u32), +0x024: common_info (0x90 B), +0x0b4: JpgInfo (0xb0 B),
 *            +0x164: RawInfo.exifSrcInfo (0x80 B) + thumJpg (+0x1e4, 0x10 B) + developSrcInfo[0..5] (+0x1f4, 0x60 B)
 *        - Gen5 在 RawInfo 内新增两个 0x10 B 槽位 (+0x0f0 IFD0 preview dims 与 +0x120 mainJpg)，导致尾部三槽右移：
 *            Gen4 RawInfo+0x0f0 (src+0x254, screenNail 1616x1080) -> Gen5 RawInfo+0x100 (dst+0x264)
 *            Gen4 RawInfo+0x100 (src+0x264, rawMain 24MB RAW)     -> Gen5 RawInfo+0x110 (dst+0x274)
 *            Gen4 RawInfo+0x110 (src+0x274, rawAdditionalInfo)    -> Gen5 RawInfo+0x130 (dst+0x294)
 *        - 后续属性整体右移 +0x20 B：
 *            Gen4 +0x284..+0x29b (prop 0x100e fmt@+0x288 & 0x100f) -> Gen5 +0x2a4..+0x2bb (fmt@+0x2a8)
 *            Gen4 +0x2a0..+0x2a7 (prop 0x1012: jpg/raw id)         -> Gen5 +0x2bc..+0x2c3
 *      此前直接平移到末尾导致 Gen5 误把 24MB rawMain 写入 screenNail 标签，回放时读 24MB 裸 Bayer 数据并校验
 *      JPEG SOI/EOI 失败 (stillplay::_read_data +0x0cfed0 err=0xb)，重试 5 次耗时 ~6.8s 后报 scr=0x29 无法显示；
 *   2. H20 同步挂接 appFw:mpr_ReadStillImage (+0x02b8c208)：对无嵌入式 mainJpg 的四代 .ARW 在放大请求
 *      MAIN(in[3]=2) 失败时单次降级至 SCRNAIL(in[3]=1)，对旧版受损 .ARW 在 SCRNAIL 失败时单次降级至 THUMB(0)。
 */

#ifdef ZVE10_RAMLIVE

#include <stdint.h>
#include <stddef.h>
#include <string.h>

typedef void (*rl_h20_read_still_fn_t)(const uint32_t *in_p, uint32_t *out_p);

static volatile uint32_t        g_rl_r26_1006_cnt       = 0u;
static rl_h20_read_still_fn_t   g_rl_h20_orig_readstill = NULL;
static volatile uint32_t        g_rl_h20_rs_log_cnt     = 0u;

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

    uint32_t j_h80   = rl_r26_u32le(src, 0x0b4u + 0x80u);
    uint32_t j_sz88  = rl_r26_u32le(src, 0x0b4u + 0x88u);
    uint32_t r_h80   = rl_r26_u32le(src, 0x164u + 0x80u);
    uint32_t r_h0f0  = rl_r26_u32le(src, 0x164u + 0x0f0u);
    uint32_t r_s0f8  = rl_r26_u32le(src, 0x164u + 0x0f8u);
    uint32_t r_h100  = rl_r26_u32le(src, 0x164u + 0x100u);
    uint32_t r_s108  = rl_r26_u32le(src, 0x164u + 0x108u);
    uint32_t r_h110  = rl_r26_u32le(src, 0x164u + 0x110u);
    uint32_t r_s118  = rl_r26_u32le(src, 0x164u + 0x118u);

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
    /* 1. 共同前缀: hdr(0x24) + common(0x90) + JpgInfo(0xb0) + RawInfo[0x00..0xef](exif+thum+dev[0..5]=0xf0) */
    memcpy(dst + 0x000u, src + 0x000u, 0x254u);
    /* 2. H20: Gen4 RawInfo 尾部三槽精确映射到 Gen5 RawInfo (+0x0f0 与 +0x120 保持 0x00) */
    memcpy(dst + 0x264u, src + 0x254u, 0x10u); /* screenNail: Gen4 +0x0f0 -> Gen5 +0x100 */
    memcpy(dst + 0x274u, src + 0x264u, 0x10u); /* rawMain:    Gen4 +0x100 -> Gen5 +0x110 */
    memcpy(dst + 0x294u, src + 0x274u, 0x10u); /* rawAddInfo: Gen4 +0x110 -> Gen5 +0x130 */
    /* 3. prop 0x100e (8B, fmt @ +0x288 -> +0x2a8) + prop 0x100f (16B -> +0x2ac..+0x2bb) */
    memcpy(dst + 0x2a4u, src + 0x284u, 0x18u);
    /* 4. prop 0x1012 (8B: +0x2a0/+0x2a4 -> Gen5 +0x2bc/+0x2c0) */
    memcpy(dst + 0x2bcu, src + 0x2a0u, 0x08u);

    if (seq <= 24u) {
        logf_("RL_R26_1006_FIX #%u: REPACK_H20 len=0x%x cap=0x%x fmt=%u(r284=0x%x) id=(0x%x,0x%x) "
              "jpg=(0x%x,0x%x) rthm=0x%x scn=(0x%x,0x%x) raw=(0x%x,0x%x) add=(0x%x,0x%x)",
              seq, (unsigned)hdr_len, (unsigned)cap_id, (unsigned)g4_fmt, (unsigned)g4_284,
              (unsigned)g4_2a0, (unsigned)g4_2a4, (unsigned)j_h80, (unsigned)j_sz88,
              (unsigned)r_h80, (unsigned)r_h0f0, (unsigned)r_s0f8,
              (unsigned)r_h100, (unsigned)r_s108, (unsigned)r_h110, (unsigned)r_s118);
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

static void rl_h20_hook_read_still(const uint32_t *in_p, uint32_t *out_p)
{
    rl_h20_read_still_fn_t orig = g_rl_h20_orig_readstill;
    if (!orig) return;
    if (!in_p || !out_p) { orig(in_p, out_p); return; }
    uint32_t kind = in_p[3], stype = in_p[4];
    orig(in_p, out_p);
    uint32_t err1 = out_p[5];
    if (err1 == 0u) return;
    uint32_t fb_kind = 0xffffffffu;
    if (stype == 2u && kind == 2u) fb_kind = 1u;      /* RAW MAIN(缺 mainJpg) -> SCRNAIL(1616x1080) */
    else if (stype == 2u && kind == 1u) fb_kind = 0u; /* 旧版受损 RAW SCRNAIL -> THUMB(160x120) */
    uint32_t err2 = err1;
    if (fb_kind != 0xffffffffu) {
        uint32_t in2[12];
        memcpy(in2, in_p, sizeof(in2));
        in2[3] = fb_kind;
        out_p[5] = 0u;
        orig(in2, out_p);
        err2 = out_p[5];
    }
    uint32_t n = __sync_add_and_fetch(&g_rl_h20_rs_log_cnt, 1u);
    if (n <= 32u) {
        logf_("RL_H20_READSTILL #%u: stype=%u kind=%u err1=0x%x fb=%u err2=0x%x",
              n, (unsigned)stype, (unsigned)kind, (unsigned)err1, (unsigned)fb_kind, (unsigned)err2);
    }
}

static inline void rl_h20_install_read_still(uintptr_t app_base)
{
    if (!app_base) return;
    static const uint8_t sig_rs[8] = { 0x2du, 0xe9u, 0xf0u, 0x47u, 0xadu, 0xf5u, 0xabu, 0x6du };
    uintptr_t va = app_base + 0x02b8c208u;
    if (memcmp((const void *)va, sig_rs, 8u) == 0) {
        g_rl_h20_orig_readstill = (rl_h20_read_still_fn_t)make_thumb_trampoline_8(
            va, (void *)rl_h20_hook_read_still, "appFw:mpr_ReadStillImage");
        logf_("RL_H20_READSTILL_INIT: hooked +0x02b8c208 tramp=%p", (void *)g_rl_h20_orig_readstill);
    } else {
        logf_("RL_H20_READSTILL_INIT WARN: +0x02b8c208 sig mismatch");
    }
}

#endif /* ZVE10_RAMLIVE */
#endif /* ASTRA_RAMLIVE_R26_STILLREC_H */
