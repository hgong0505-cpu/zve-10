#ifndef ASTRA_RAMLIVE_R83_ASSIST_H
#define ASTRA_RAMLIVE_R83_ASSIST_H

/*
 * SPDX-License-Identifier: GPL-3.0-only
 * Derived from nolan2628/ZVE10-Plugin (GPL-3.0): https://github.com/nolan2628/ZVE10-Plugin
 * astra_ramlive_r83_assist.h —— R83 录像自动锁定 (AWB/AE)、拍照滤镜记录 (CSV) 与录像元数据记录 (JSONL)
 *
 * 这段代码证明什么：
 *   1. 经 appFw.so 反汇编实证：
 *      - set_aelock_mode (+0x02b53848, 前言 f0b587b004460925) 下发 9B CAMLIRO 0x40a8 (0=解锁, 1=锁定)；
 *      - set_awblock     (+0x02b538a0, 前言 f0b587b004460925) 下发 9B CAMLIRO 0x4131 (0=锁定 AWB_LOCK_STATE_ON, 1=解锁 OFF)；
 *      两者均在主渲染帧边界 (rl_r83_ui_tick) 观测录像边沿并单线程调用，停录/切模式/重置时完整自动解锁；
 *   2. 拍照滤镜日志与录像元数据侧车采用无锁环形队列在主线程采集快照，由 r70 后台线程仅在拍摄待机且非 USB 忙时
 *      落盘至 FAT32 8.3 兼容路径 B:/ASTRA/FLOG.CSV 与 B:/ASTRA/VMETA.TXT，对拍照/录像主链路零阻塞。
 */

#ifdef ZVE10_RAMLIVE

#include <stdint.h>
#include <stddef.h>
#include <stdio.h>
#include <string.h>
#include <time.h>

#define RL_R83_SET_AELOCK_OFF   0x02b53848u
#define RL_R83_SET_AWBLOCK_OFF  0x02b538a0u
#define RL_R83_STILL_Q_CAP      16u
#define RL_R83_VID_Q_CAP        8u

enum {
    RL_R83_LOCK_OFF  = 0,
    RL_R83_LOCK_AWB  = 1,
    RL_R83_LOCK_AE   = 2,
    RL_R83_LOCK_BOTH = 3,
    RL_R83_LOCK_CNT  = 4
};

typedef void (*rl_r83_cam_set_fn_t)(const uint32_t in_pair[2], uint32_t *out_err);

typedef struct {
    uint32_t seq, awb_opt, raw_mode;
    uint8_t  str10, grain;
    uint64_t ts_sec;
    char     grp[36], look[28];
} rl_r83_still_rec_t;

typedef struct {
    uint32_t seq, dur_ms, osm, mon_lut, rec_lock, awb_opt;
    uint8_t  str10, grain;
    uint64_t ts_sec;
    char     grp[36], look[28];
} rl_r83_vid_rec_t;

static rl_r83_cam_set_fn_t g_rl_r83_set_aelock   = NULL;
static rl_r83_cam_set_fn_t g_rl_r83_set_awblock  = NULL;
static volatile uint32_t   g_rl_r83_rec_lock     = RL_R83_LOCK_OFF;
static volatile uint32_t   g_rl_r83_filter_log   = 0u;
static volatile uint32_t   g_rl_r83_video_meta   = 0u;
static volatile uint32_t   g_rl_r83_tx_seq       = 0x83000100u;
static int                 g_rl_r83_prev_rec     = 0;
static int                 g_rl_r83_ae_locked    = 0;
static int                 g_rl_r83_awb_locked   = 0;
static uint32_t            g_rl_r83_last_1006    = 0u;
static uint64_t            g_rl_r83_rec_t0_ms    = 0ULL;
static uint64_t            g_rl_r83_rec_t0_sec   = 0ULL;
static rl_r83_vid_rec_t    g_rl_r83_cur_vid;

static rl_r83_still_rec_t  g_rl_r83_sq[RL_R83_STILL_Q_CAP];
static volatile uint32_t   g_rl_r83_sq_wr = 0u, g_rl_r83_sq_rd = 0u;
static rl_r83_vid_rec_t    g_rl_r83_vq[RL_R83_VID_Q_CAP];
static volatile uint32_t   g_rl_r83_vq_wr = 0u, g_rl_r83_vq_rd = 0u;

static inline void rl_r83_install(uintptr_t app_base)
{
    static const uint8_t sig_lk[8] = { 0xf0u, 0xb5u, 0x87u, 0xb0u, 0x04u, 0x46u, 0x09u, 0x25u };
    if (!app_base) return;
    if (memcmp((const void *)(app_base + RL_R83_SET_AELOCK_OFF), sig_lk, 8u) == 0)
        g_rl_r83_set_aelock = (rl_r83_cam_set_fn_t)(app_base + RL_R83_SET_AELOCK_OFF + 1u);
    if (memcmp((const void *)(app_base + RL_R83_SET_AWBLOCK_OFF), sig_lk, 8u) == 0)
        g_rl_r83_set_awblock = (rl_r83_cam_set_fn_t)(app_base + RL_R83_SET_AWBLOCK_OFF + 1u);
    g_rl_r83_last_1006 = __atomic_load_n(&g_rl_r26_1006_cnt, __ATOMIC_ACQUIRE);
    logf_("RL_R83_ASSIST_INIT: aelock=%d awblock=%d", g_rl_r83_set_aelock != NULL, g_rl_r83_set_awblock != NULL);
}

static void rl_r83_send_aelock(int lock)
{
    if (!g_rl_r83_set_aelock) return;
    uint32_t in[2] = { __sync_add_and_fetch(&g_rl_r83_tx_seq, 1u), lock ? 1u : 0u }, err = 0u;
    g_rl_r83_set_aelock(in, &err);
    g_rl_r83_ae_locked = lock ? 1 : 0;
}

static void rl_r83_send_awblock(int lock)
{
    if (!g_rl_r83_set_awblock) return;
    /* 反汇编 0x02b4746c / 0x02b4825c 实证: cmd 0x4131 0=AWB_LOCK_STATE_ON, 1=AWB_LOCK_STATE_OFF */
    uint32_t in[2] = { __sync_add_and_fetch(&g_rl_r83_tx_seq, 1u), lock ? 0u : 1u }, err = 0u;
    g_rl_r83_set_awblock(in, &err);
    g_rl_r83_awb_locked = lock ? 1 : 0;
}

static void rl_r83_release_locks(const char *why)
{
    if (!g_rl_r83_ae_locked && !g_rl_r83_awb_locked) return;
    int had_ae = g_rl_r83_ae_locked, had_awb = g_rl_r83_awb_locked;
    if (had_ae)  rl_r83_send_aelock(0);
    if (had_awb) rl_r83_send_awblock(0);
    logf_("RL_R83_RECLOCK_RELEASE [%s]: ae=%d awb=%d", why ? why : "?", had_ae, had_awb);
}

static inline void rl_r83_set_rec_lock_mode(uint32_t m)
{
    uint32_t nm = m % RL_R83_LOCK_CNT;
    __atomic_store_n(&g_rl_r83_rec_lock, nm, __ATOMIC_RELEASE);
    int want_ae = (nm == RL_R83_LOCK_AE || nm == RL_R83_LOCK_BOTH);
    int want_awb = (nm == RL_R83_LOCK_AWB || nm == RL_R83_LOCK_BOTH);
    if (!want_ae && g_rl_r83_ae_locked)   rl_r83_send_aelock(0);
    if (!want_awb && g_rl_r83_awb_locked) rl_r83_send_awblock(0);
}

static void rl_r83_push_still_rec(uint32_t seq)
{
    uint32_t wr = __atomic_load_n(&g_rl_r83_sq_wr, __ATOMIC_RELAXED);
    uint32_t rd = __atomic_load_n(&g_rl_r83_sq_rd, __ATOMIC_ACQUIRE);
    if ((wr - rd) >= RL_R83_STILL_Q_CAP) return;
    rl_r83_still_rec_t *r = &g_rl_r83_sq[wr % RL_R83_STILL_Q_CAP];
    memset(r, 0, sizeof(*r));
    r->seq      = seq;
    r->ts_sec   = (uint64_t)time(NULL);
    r->awb_opt  = __atomic_load_n(&g_rl_r80_awb_opt, __ATOMIC_RELAXED);
    r->raw_mode = __atomic_load_n(&g_rl_r80_raw14_mode, __ATOMIC_RELAXED);
    rl_r72_get_active_look_info(r->grp, r->look, &r->str10, &r->grain);
    __atomic_store_n(&g_rl_r83_sq_wr, wr + 1u, __ATOMIC_RELEASE);
}

static void rl_r83_push_vid_rec(const rl_r83_vid_rec_t *src)
{
    uint32_t wr = __atomic_load_n(&g_rl_r83_vq_wr, __ATOMIC_RELAXED);
    uint32_t rd = __atomic_load_n(&g_rl_r83_vq_rd, __ATOMIC_ACQUIRE);
    if ((wr - rd) >= RL_R83_VID_Q_CAP) return;
    g_rl_r83_vq[wr % RL_R83_VID_Q_CAP] = *src;
    __atomic_store_n(&g_rl_r83_vq_wr, wr + 1u, __ATOMIC_RELEASE);
}

static inline void rl_r83_ui_tick(uint32_t done_cnt)
{
    if (done_cnt < 10u) return;
    /* 1. 观测单拍 0x1006 递增，采集滤镜日志快照 */
    uint32_t c1006 = __atomic_load_n(&g_rl_r26_1006_cnt, __ATOMIC_ACQUIRE);
    if (c1006 != g_rl_r83_last_1006) {
        g_rl_r83_last_1006 = c1006;
        if (__atomic_load_n(&g_rl_r83_filter_log, __ATOMIC_ACQUIRE) != 0u) rl_r83_push_still_rec(c1006);
    }

    /* 2. 观测录像启停边沿，驱动录像自动锁定与录像元数据快照 */
    uint32_t st = __atomic_load_n(&g_rl_r28_start_cnt, __ATOMIC_ACQUIRE);
    uint32_t sp = __atomic_load_n(&g_rl_r28_stop_cnt, __ATOMIC_ACQUIRE);
    uint32_t sm = __atomic_load_n(&g_rl_r39_sys_mode, __ATOMIC_ACQUIRE);
    int rec_now = (st > sp) ? 1 : 0;

    if (!rec_now || sm != 3u) {
        if (g_rl_r83_prev_rec) {
            g_rl_r83_prev_rec = 0;
            rl_r83_release_locks(sm != 3u ? "mode_leave" : "rec_stop");
            if (__atomic_load_n(&g_rl_r83_video_meta, __ATOMIC_ACQUIRE) != 0u && g_rl_r83_rec_t0_ms != 0ULL) {
                uint64_t now = g5_msec_now();
                g_rl_r83_cur_vid.dur_ms = (now > g_rl_r83_rec_t0_ms) ? (uint32_t)(now - g_rl_r83_rec_t0_ms) : 0u;
                rl_r83_push_vid_rec(&g_rl_r83_cur_vid);
            }
            g_rl_r83_rec_t0_ms = 0ULL;
        } else if (sm != 3u) {
            rl_r83_release_locks("not_movie");
        }
        return;
    }

    if (!g_rl_r83_prev_rec) {
        g_rl_r83_prev_rec = 1;
        g_rl_r83_rec_t0_ms = g5_msec_now();
        g_rl_r83_rec_t0_sec = (uint64_t)time(NULL);
        uint32_t lk = __atomic_load_n(&g_rl_r83_rec_lock, __ATOMIC_ACQUIRE);
        if (lk == RL_R83_LOCK_AWB || lk == RL_R83_LOCK_BOTH) rl_r83_send_awblock(1);
        if (lk == RL_R83_LOCK_AE  || lk == RL_R83_LOCK_BOTH) rl_r83_send_aelock(1);
        if (lk != RL_R83_LOCK_OFF) logf_("RL_R83_RECLOCK_ENGAGE: mode=%u ae=%d awb=%d", lk, g_rl_r83_ae_locked, g_rl_r83_awb_locked);
        if (__atomic_load_n(&g_rl_r83_video_meta, __ATOMIC_ACQUIRE) != 0u) {
            memset(&g_rl_r83_cur_vid, 0, sizeof(g_rl_r83_cur_vid));
            g_rl_r83_cur_vid.seq      = st;
            g_rl_r83_cur_vid.ts_sec   = g_rl_r83_rec_t0_sec;
            g_rl_r83_cur_vid.osm      = __atomic_load_n(&g_rl_r38_oversample, __ATOMIC_RELAXED);
            g_rl_r83_cur_vid.mon_lut  = __atomic_load_n(&g_rl_r82_mon_lut, __ATOMIC_RELAXED);
            g_rl_r83_cur_vid.rec_lock = lk;
            g_rl_r83_cur_vid.awb_opt  = __atomic_load_n(&g_rl_r80_awb_opt, __ATOMIC_RELAXED);
            rl_r72_get_active_look_info(g_rl_r83_cur_vid.grp, g_rl_r83_cur_vid.look,
                                        &g_rl_r83_cur_vid.str10, &g_rl_r83_cur_vid.grain);
        }
    }
}

static inline void rl_r83_reset_all(void)
{
    __atomic_store_n(&g_rl_r83_rec_lock, RL_R83_LOCK_OFF, __ATOMIC_RELEASE);
    __atomic_store_n(&g_rl_r83_filter_log, 0u, __ATOMIC_RELEASE);
    __atomic_store_n(&g_rl_r83_video_meta, 0u, __ATOMIC_RELEASE);
    rl_r83_release_locks("factory_reset");
}

#endif /* ZVE10_RAMLIVE */
#endif /* ASTRA_RAMLIVE_R83_ASSIST_H */
