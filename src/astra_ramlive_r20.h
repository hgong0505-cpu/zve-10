#ifndef ASTRA_RAMLIVE_R20_H
#define ASTRA_RAMLIVE_R20_H

/*
 * 这段代码证明什么：
 *   1. 在纯内存态 (ZVE10_RAMLIVE) 下 Hook appFw:liro_rx_dispatch (+0x02b4e658, 8B 前言零 PC 相对)：
 *      - 对 Gen4 ZV-E10 发出的 0x204e 批量初始状态包 (0x5b8 B) 在 +0x20a 插入 1 字节 0x00
 *        (对应 Gen5 0x2037 新增字段 +0xd，合法范围 0..4)，并将 [0x20a..0x5b7] 整体右移 1 字节
 *        至 [0x20b..0x5b8] 对齐 Gen5 期望长度 0x5b9 B，消除全部 18/18 条 infra_wrapper_imaging.cpp
 *        断言并恢复真实 LensAFPossible / lens_information / lens_retracted_status / check_release_state；
 *      - 对单发 13B 的 0x2037 拷贝到 16B 栈缓冲并补零 [13]=0x00，防止越界读断言；
 *   2. R21 已撤回 R20 的 RL_PANEL_3_2 与 RL_PANEL_NOP 改写（AV-CAM.BIN 实证 g_panel_type=3 下
 *      VDF 0x030b flg=1 会清零 [+0xa74] 并跳过 LCD YUV 缩放导致黑屏），恢复 R19 可见实时取景路径，
 *      并扩展只读观测全部 VDF 0x03xx (0x0301/0x0302/0x0305/0x0306/0x030b) 与 0x2053/0x2059；
 *   3. 零开销 100 帧滑动窗口统计 drawFramebuffer / GRM_fbrmCheckUpdateFinished / StdOsd::send_update 耗时。
 */

#ifdef ZVE10_RAMLIVE

#include <stdint.h>
#include <stddef.h>
#include <string.h>
#include <sys/mman.h>

typedef uintptr_t (*rl_r20_liro_rx_fn_t)(void *msg_buf);

static uintptr_t           g_rl_r20_app_base     = 0u;
static rl_r20_liro_rx_fn_t g_rl_r20_orig_liro_rx = NULL;
static volatile uint32_t   g_rl_r20_204e_cnt     = 0u;
static volatile uint32_t   g_rl_r20_2037_cnt     = 0u;
static volatile uint32_t   g_rl_r20_sub_cnt      = 0u;
static volatile uint32_t   g_rl_r20_vdf_rect_cnt = 0u;
static volatile uint32_t   g_rl_r20_vdf_qry_cnt  = 0u;
static volatile uint32_t   g_rl_r20_vdf_03xx_cnt = 0u;
static volatile uint32_t   g_rl_r20_last_rect_sig = 0xffffffffu;

static inline uint16_t rl_r20_u16le(const uint8_t *p, size_t off)
{
    return (uint16_t)p[off] | ((uint16_t)p[off + 1u] << 8);
}

/* ========================================================================= */
/* 1. Patch 2: 0x204e (+1B 对齐) & 单发 0x2037 (13B->14B) 接收适配器         */
/* ========================================================================= */
static uintptr_t rl_r20_hook_liro_rx_dispatch(void *msg_buf)
{
    if (!g_rl_r20_orig_liro_rx) return 0u;
    if (!msg_buf) return g_rl_r20_orig_liro_rx(msg_buf);

    const uint8_t *src = (const uint8_t *)msg_buf;
    uint16_t cmd = rl_r20_u16le(src, 2u);

    if (cmd == 0x204eu) {
        rl_r78_on_liro_lens_pkt(src, cmd);
        uint32_t seq = __sync_add_and_fetch(&g_rl_r20_204e_cnt, 1u);
        uint16_t t_g4_39 = rl_r20_u16le(src, 0x20cu); /* Gen4 0x2039 @ 0x20a+2 */
        uint16_t t_g4_53 = rl_r20_u16le(src, 0x26cu); /* Gen4 0x2053 @ 0x26a+2 */
        uint16_t t_g5_53 = rl_r20_u16le(src, 0x26du); /* Gen5 0x2053 @ 0x26b+2 */
        uint16_t t_g4_59 = rl_r20_u16le(src, 0x302u); /* Gen4 0x2059 @ 0x300+2 */
        uint16_t t_g4_65 = rl_r20_u16le(src, 0x349u); /* Gen4 0x2065 @ 0x347+2 */
        uint16_t t_g4_69 = rl_r20_u16le(src, 0x35bu); /* Gen4 0x2069 @ 0x359+2 */
        uint16_t t_g4_82 = rl_r20_u16le(src, 0x476u); /* Gen4 0x2082 @ 0x474+2 */
        uint16_t t_g4_b5 = rl_r20_u16le(src, 0x5b1u); /* Gen4 0x20b5 @ 0x5af+2 */

        if (t_g5_53 != 0x2053u) {
            uint8_t fixed[0x5c0];
            memset(fixed, 0, sizeof(fixed));
            memcpy(fixed, src, 0x20au);                      /* 0x2000..0x2037[0..12] */
            fixed[0x20au] = 0x00u;                           /* Gen5 0x2037[+0xd]=0 */
            memcpy(fixed + 0x20bu, src + 0x20au, 0x5b8u - 0x20au); /* 0x2039..0x20b5 右移 +1B */
            if (seq <= 16u) {
                logf_("RL_LIRO_204E #%u: REPACK +1B@0x20a tags=(%04x,%04x,%04x,%04x,%04x,%04x,%04x) "
                      "vals=(af=%u,%u img=%u ret=%u rel=%u b20a=%02x) "
                      "lens=(%02x,%02x,%02x,%02x,%02x,%02x,%02x,%02x)",
                      seq, t_g4_39, t_g4_53, t_g4_59, t_g4_65, t_g4_69, t_g4_82, t_g4_b5,
                      (unsigned)src[0x308u], (unsigned)src[0x309u],
                      (unsigned)src[0x34fu], (unsigned)src[0x361u],
                      (unsigned)src[0x47cu], (unsigned)src[0x20au],
                      (unsigned)src[0x272u], (unsigned)src[0x273u],
                      (unsigned)src[0x274u], (unsigned)src[0x275u],
                      (unsigned)src[0x276u], (unsigned)src[0x277u],
                      (unsigned)src[0x278u], (unsigned)src[0x279u]);
            }
            return g_rl_r20_orig_liro_rx(fixed);
        }
        if (seq <= 16u) {
            logf_("RL_LIRO_204E #%u: PASSTHROUGH (already Gen5 tag=0x%04x@26b)", seq, t_g5_53);
        }
        return g_rl_r20_orig_liro_rx(msg_buf);
    }

    if (cmd == 0x2037u) {
        uint8_t fixed37[16];
        memset(fixed37, 0, sizeof(fixed37));
        memcpy(fixed37, src, 13u);
        fixed37[13u] = 0x00u;
        uint32_t c = __sync_add_and_fetch(&g_rl_r20_2037_cnt, 1u);
        if (c <= 8u) {
            logf_("RL_LIRO_2037_FIX #%u: b8=%u b9=%u b12=%u pad13=0",
                  c, (unsigned)src[8u], (unsigned)src[9u], (unsigned)src[12u]);
        }
        return g_rl_r20_orig_liro_rx(fixed37);
    }

    if (cmd == 0x1006u) {
        return rl_r26_dispatch_1006(msg_buf, g_rl_r20_orig_liro_rx);
    }
    if (cmd == 0x1007u || cmd == 0x202eu) rl_r78_on_liro_cap_ev(cmd);
    if (cmd == 0x1001u || cmd == 0x1002u || cmd == 0x1007u) rl_r40_snd_on_liro_pkt(src, cmd);

    if (cmd == 0x2053u) rl_r78_on_liro_lens_pkt(src, cmd);
    if (cmd == 0x1007u || cmd == 0x202eu || cmd == 0x2053u ||
        cmd == 0x2059u || cmd == 0x205au || cmd == 0x2069u || cmd == 0x2082u) {
        uint32_t c = __sync_add_and_fetch(&g_rl_r20_sub_cnt, 1u);
        if (c <= 160u) {
            logf_("RL_LIRO_SUB #%u: cmd=0x%04x b8=%u b9=%u b10=%u b11=%u",
                  c, cmd, (unsigned)src[8u], (unsigned)src[9u],
                  (unsigned)src[10u], (unsigned)src[11u]);
        }
    }
    return g_rl_r20_orig_liro_rx(msg_buf);
}

/* ========================================================================= */
/* 2. Patch 3: 3:2 面板纵横比适配与 VDF 0x0305/0x010a/0x0121 只读观测        */
/* ========================================================================= */
static inline void rl_r20_on_vdf_sync(uint32_t qid, const void *req, uint32_t req_len,
                                      const void *resp, uint32_t resp_len, int rc)
{
    if (qid != 0x0059000eu || !req || req_len < 4u) return;
    const uint8_t *rq = (const uint8_t *)req;
    uint16_t subsys = rl_r20_u16le(rq, 0u);
    uint16_t cmd    = rl_r20_u16le(rq, 2u);
    if (subsys != 0x2001u) return;

    if (cmd == 0x0305u && req_len >= 0x1cu) {
        uint16_t ow = rl_r20_u16le(rq, 0x10u);
        uint16_t oh = rl_r20_u16le(rq, 0x12u);
        uint16_t ix = rl_r20_u16le(rq, 0x14u);
        uint16_t iy = rl_r20_u16le(rq, 0x16u);
        uint16_t iw = rl_r20_u16le(rq, 0x18u);
        uint16_t ih = rl_r20_u16le(rq, 0x1au);
        uint32_t sig = ((uint32_t)iy << 20) ^ ((uint32_t)iw << 10) ^ (uint32_t)ih ^ ((uint32_t)ix << 16);
        uint32_t prev = __atomic_exchange_n(&g_rl_r20_last_rect_sig, sig, __ATOMIC_ACQ_REL);
        uint32_t seq = __sync_add_and_fetch(&g_rl_r20_vdf_rect_cnt, 1u);
        if (seq <= 20u || sig != prev) {
            uint32_t gpt = g_rl_r20_app_base
                ? *(const volatile uint32_t *)(g_rl_r20_app_base + 0x082a1298u)
                : 0xffffffffu;
            logf_("RL_VDF_RECT #%u: g_pt=%u rc=%d outer=%ux%u inner=(%u,%u %ux%u)",
                  seq, gpt, rc, (unsigned)ow, (unsigned)oh,
                  (unsigned)ix, (unsigned)iy, (unsigned)iw, (unsigned)ih);
        }
    } else if (cmd == 0x010au || cmd == 0x0121u) {
        uint32_t seq = __sync_add_and_fetch(&g_rl_r20_vdf_qry_cnt, 1u);
        if (seq <= 8u) {
            const uint8_t *rp = (const uint8_t *)resp;
            unsigned b8  = (rp && resp_len > 8u)  ? (unsigned)rp[8u]  : 0xffu;
            unsigned b9  = (rp && resp_len > 9u)  ? (unsigned)rp[9u]  : 0xffu;
            unsigned b16 = (rp && resp_len > 16u) ? (unsigned)rp[16u] : 0xffu;
            unsigned b17 = (rp && resp_len > 17u) ? (unsigned)rp[17u] : 0xffu;
            logf_("RL_VDF_PANEL_QRY #%u: cmd=0x%04x rc=%d rlen=%u b8=%u b9=%u b16=%u b17=%u",
                  seq, (unsigned)cmd, rc, resp_len, b8, b9, b16, b17);
        }
    } else if (cmd == 0x0301u || cmd == 0x0302u || cmd == 0x0306u || cmd == 0x030bu) {
        uint32_t seq = __sync_add_and_fetch(&g_rl_r20_vdf_03xx_cnt, 1u);
        if (seq <= 48u) {
            uint32_t gpt = g_rl_r20_app_base
                ? *(const volatile uint32_t *)(g_rl_r20_app_base + 0x082a1298u)
                : 0xffffffffu;
            const uint8_t *rp = (const uint8_t *)resp;
            uint32_t r_err = (rp && resp_len >= 12u)
                ? ((uint32_t)rp[8u] | ((uint32_t)rp[9u] << 8) | ((uint32_t)rp[10u] << 16) | ((uint32_t)rp[11u] << 24))
                : 0xffffffffu;
            unsigned p8  = (req_len > 8u)  ? (unsigned)rq[8u]  : 0xffu;
            unsigned p9  = (req_len > 9u)  ? (unsigned)rq[9u]  : 0xffu;
            unsigned p10 = (req_len > 10u) ? (unsigned)rq[10u] : 0xffu;
            unsigned p11 = (req_len > 11u) ? (unsigned)rq[11u] : 0xffu;
            unsigned p12 = (req_len > 12u) ? (unsigned)rq[12u] : 0xffu;
            unsigned p13 = (req_len > 13u) ? (unsigned)rq[13u] : 0xffu;
            logf_("RL_VDF_03XX #%u: cmd=0x%04x g_pt=%u len=%u rc=%d rerr=0x%x p8..13=(%02x,%02x,%02x,%02x,%02x,%02x)",
                  seq, (unsigned)cmd, gpt, req_len, rc, r_err, p8, p9, p10, p11, p12, p13);
        }
    }
}

static inline int rl_r20_cow_patch4(uintptr_t addr, const unsigned char exp8[8],
                                    uint32_t patch_off_in_exp, const unsigned char new4[4],
                                    const char *tag)
{
    if (memcmp((const void *)addr, exp8, 8u) != 0) {
        logf_("RL_R20_PATCH WARN: %s (0x%lx) 8B 签名不匹配，跳过", tag, (unsigned long)addr);
        return 0;
    }
    uintptr_t dst  = addr + patch_off_in_exp;
    uintptr_t page = dst & ~0xfffu;
    size_t span    = (((dst + 4u) & ~0xfffu) != page) ? 8192u : 4096u;
    if (mprotect((void *)page, span, PROT_READ | PROT_WRITE | PROT_EXEC) != 0) {
        logf_("RL_R20_PATCH WARN: %s mprotect 失败 errno=%d", tag, errno);
        return 0;
    }
    memcpy((void *)dst, new4, 4u);
    __builtin___clear_cache((char *)dst, (char *)dst + 4u);
    logf_("RL_R20_PATCH OK: %s @ 0x%lx -> %02x%02x%02x%02x",
          tag, (unsigned long)dst, new4[0], new4[1], new4[2], new4[3]);
    return 1;
}

/* ========================================================================= */
/* 3. Patch 4: 零开销 100 帧渲染/VDF/GRM 耗时窗口探针                        */
/* ========================================================================= */
static volatile uint64_t g_rl_perf_win_t0     = 0u;
static volatile uint32_t g_rl_perf_win_idx    = 0u;
static volatile uint32_t g_rl_perf_draw_n     = 0u;
static volatile uint32_t g_rl_perf_draw_sum   = 0u;
static volatile uint32_t g_rl_perf_draw_max   = 0u;
static volatile uint32_t g_rl_perf_grm_tot    = 0u;
static volatile uint32_t g_rl_perf_grm_busy   = 0u;
static volatile uint32_t g_rl_perf_vdf_n      = 0u;
static volatile uint64_t g_rl_perf_vdf_prev   = 0u;
static volatile uint32_t g_rl_perf_vdf_maxgap = 0u;

static inline void rl_r20_perf_on_grm_chk(int rc)
{
    __sync_add_and_fetch(&g_rl_perf_grm_tot, 1u);
    if (rc != 0) __sync_add_and_fetch(&g_rl_perf_grm_busy, 1u);
}

static inline void rl_r20_perf_on_vdf_upd(void)
{
    uint64_t now = g5_msec_now();
    uint64_t prev = __atomic_exchange_n(&g_rl_perf_vdf_prev, now, __ATOMIC_ACQ_REL);
    __sync_add_and_fetch(&g_rl_perf_vdf_n, 1u);
    if (prev > 0u && now > prev) {
        uint32_t gap = (uint32_t)(now - prev);
        uint32_t cur = __atomic_load_n(&g_rl_perf_vdf_maxgap, __ATOMIC_RELAXED);
        if (gap > cur && gap < 60000u) {
            __atomic_store_n(&g_rl_perf_vdf_maxgap, gap, __ATOMIC_RELAXED);
        }
    }
}

static inline void rl_r20_perf_on_drawfb(uint32_t dt_ms)
{
    uint64_t now = g5_msec_now();
    if (g_rl_perf_win_t0 == 0u) g_rl_perf_win_t0 = now;
    uint32_t n = __sync_add_and_fetch(&g_rl_perf_draw_n, 1u);
    __sync_add_and_fetch(&g_rl_perf_draw_sum, dt_ms);
    uint32_t cur_max = __atomic_load_n(&g_rl_perf_draw_max, __ATOMIC_RELAXED);
    if (dt_ms > cur_max) __atomic_store_n(&g_rl_perf_draw_max, dt_ms, __ATOMIC_RELAXED);

    if (n >= 100u) {
        uint64_t win_ms = (now > g_rl_perf_win_t0) ? (now - g_rl_perf_win_t0) : 1u;
        g_rl_perf_win_t0 = now;
        uint32_t widx   = __sync_add_and_fetch(&g_rl_perf_win_idx, 1u);
        uint32_t d_sum  = __atomic_exchange_n(&g_rl_perf_draw_sum, 0u, __ATOMIC_ACQ_REL);
        uint32_t d_max  = __atomic_exchange_n(&g_rl_perf_draw_max, 0u, __ATOMIC_ACQ_REL);
        uint32_t g_tot  = __atomic_exchange_n(&g_rl_perf_grm_tot, 0u, __ATOMIC_ACQ_REL);
        uint32_t g_busy = __atomic_exchange_n(&g_rl_perf_grm_busy, 0u, __ATOMIC_ACQ_REL);
        uint32_t v_cnt  = __atomic_exchange_n(&g_rl_perf_vdf_n, 0u, __ATOMIC_ACQ_REL);
        uint32_t v_mgap = __atomic_exchange_n(&g_rl_perf_vdf_maxgap, 0u, __ATOMIC_ACQ_REL);
        __atomic_store_n(&g_rl_perf_draw_n, 0u, __ATOMIC_RELEASE);
        if (widx <= 40u || (widx % 5u) == 0u) {
            logf_("RL_PERF_WIN #%u: win=%llums draw=%u(avg=%ums max=%ums) grm=%u/%u vdf=%u(maxgap=%ums)",
                  widx, (unsigned long long)win_ms, n, d_sum / n, d_max,
                  g_busy, g_tot, v_cnt, v_mgap);
        }
    }
}

/* ========================================================================= */
/* 4. 统一安装入口                                                           */
/* ========================================================================= */
static inline void rl_r20_install_appfw(uintptr_t app_base)
{
    if (!app_base) return;
    g_rl_r20_app_base = app_base;

    /* 1. appFw:liro_rx_dispatch (+0x02b4e658) 8B 跳板 */
    static const unsigned char exp_liro_rx[8] = {
        0x2du, 0xe9u, 0xf0u, 0x47u, 0xcau, 0xb0u, 0x04u, 0x46u
    };
    if (memcmp((const void *)(app_base + 0x02b4e658u), exp_liro_rx, 8u) == 0) {
        g_rl_r20_orig_liro_rx = (rl_r20_liro_rx_fn_t)make_thumb_trampoline_8(
            app_base + 0x02b4e658u, (void *)rl_r20_hook_liro_rx_dispatch, "appFw:liro_rx_dispatch");
    } else {
        logf_("RL_R20_INIT WARN: appFw:liro_rx_dispatch (+0x02b4e658) 8B 签名不匹配，跳过");
    }

    /* 2. R21 已撤回 RL_PANEL_3_2 (+0x0054e108) 与 RL_PANEL_NOP (+0x028d19b4)：
     *    AV-CAM.BIN 实证 g_panel_type=3 下 VDF 0x030b flg=1 清零 LCD 内框致黑屏，恢复 R19 可见路径 */
    logf_("RL_R20_INIT: liro_rx=%p panel_patch=REVERTED_R21(native_g_pt)",
          (void *)g_rl_r20_orig_liro_rx);
}

#endif /* ZVE10_RAMLIVE */
#endif /* ASTRA_RAMLIVE_R20_H */
