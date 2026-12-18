#ifndef ASTRA_RAMLIVE_R38_CANVAS_H
#define ASTRA_RAMLIVE_R38_CANVAS_H

/*
 * astra_ramlive_r38_canvas.h —— R58 零闪屏后备缓冲光栅画布模块 (BIU 锁存 + D-Cache 刷出 + 严禁写前台扫描帧)
 *
 * 这段代码证明什么：
 *   1. 在四入口图层阻断 (+0x190f7c/+0x1910c0/+0x1001c0/+0x10047a) 100% 屏蔽原厂 My Menu 重绘的前提下，
 *      每次功能切换重置 comp_vis=0、置 need_dfb=2 并经 grm_lock + clear_cache + grm_unlock 同帧写满双槽
 *      StdOsd 缓冲 (sync_both=1)，根治“首击仅更 bmp_A 而 GRM 翻转显示旧帧 bmp_B 导致 UI 滞后/看似点两下跳格”；
 *   2. 关闭面板时通过 +0x1c97be(ws_mark_full) 标记全屏 640x480 脏区，两帧内完整重绘双缓冲底层原生界面。
 */

#ifdef ZVE10_RAMLIVE

#include <stdint.h>
#include <stddef.h>
#include <stdlib.h>
#include <string.h>
#include "astra_ramlive_r38_font.h"

typedef struct {
    uintptr_t ob5_base;
    int       syms_ok;
    int       canvas_ok;
    int       canvas_err;
    uint32_t  lid;
    uint32_t  cur_buf;
    uint32_t  res_id[2];
    void     *ws;
    void     *layer;
    void     *wgt;
    void     *spr;
    void     *img_data[2];
    void     *bmp[2];
    void *(*ws_get)(void);
    void *(*ws_get_lyr)(void *, const uint32_t *);
    void *(*ws_mk_lyr)(void *, const uint32_t *);
    void  (*ws_notify)(void *);
    void  (*ws_mark_full)(void *);
    void  (*lyr_active)(void *, uint32_t);
    void  (*lyr_clear)(void *, uint32_t);
    void *(*wgt_ctor)(void *);
    void  (*wgt_set_lid)(void *, const uint32_t *);
    void  (*wgt_set_pos)(void *, const float *);
    void  (*wgt_set_sz)(void *, float, float);
    void  (*wgt_mv_last)(void *);
    void  (*wgt_passive)(void *, uint32_t);
    void  (*wgt_init_spr)(void *, void *, uint32_t);
    void *(*spr_ctor)(void *);
    void  (*spr_rect_pos)(void *, uint32_t, const float *);
    void  (*spr_rect_sz)(void *, uint32_t, float, float);
    int   (*spr_set_img)(void *, uint32_t, uint32_t);
    void  (*elem_vis)(void *, uint32_t);
    void  (*elem_inv)(void *, uint32_t);
    void  (*ge_dirty)(void);
    int   (*rm_mk_img)(const void *, void *);
    void *(*cip_ctor)(void *, uint16_t, uint16_t, int);
    void *(*id_ctor)(void *);
    void *(*id_get_gfx)(void *);
    uint32_t (*id_get_rid)(const void *);
    void *(*gfx_get_bmp)(void *);
    uint32_t (*gen_id)(const char *);
    int   (*grm_lock)(void *, int, void **);
    int   (*grm_unlock)(void *);
    int   (*grm_row_px)(void *, uint16_t *);
} rl_r38_ui_ctx_t;

static rl_r38_ui_ctx_t   g_rl_r38_ui;
static volatile uint32_t g_rl_r38_ui_dirty     = 1u;
static volatile uint32_t g_rl_r38_need_dfb     = 0u;
static volatile uint32_t g_rl_r38_force_frames = 0u;
static uint32_t          g_rl_r38_osd_bmps[2]  = { 0u, 0u };
static uint32_t          g_rl_r38_osd_phys[2]  = { 0u, 0u };
static uint8_t           g_rl_r38_stdosd_recs[2][32];
static volatile uint32_t g_rl_r38_stdosd_cnt   = 0u;
static volatile uint32_t g_rl_r38_last_slot    = 0u;
static void *volatile    g_rl_r38_stdosd_self  = NULL;
static uint16_t          g_rl_r38_cpu_fb[640 * 480];

static inline void rl_r38_cache_stdosd(void *self, const void *recs, int count,
                                       uint16_t w0, uint16_t h0, uint32_t fmt0)
{
    if (!self || !recs || count <= 0 || w0 != 640u || h0 != 480u || fmt0 != 2u) return;
    const uint8_t *r0 = (const uint8_t *)recs;
    uint32_t phys0 = *(const uint32_t *)(r0 + 0x14u);
    uint32_t bmp0  = *(const uint32_t *)(r0 + 0x1cu);
    if (!phys0 || !bmp0) return;

    uint32_t slot = (g_rl_r38_osd_phys[0] == 0u || g_rl_r38_osd_phys[0] == phys0) ? 0u :
                    ((g_rl_r38_osd_phys[1] == 0u || g_rl_r38_osd_phys[1] == phys0) ? 1u : 0u);
    memcpy(g_rl_r38_stdosd_recs[slot], r0, 32u);
    g_rl_r38_osd_phys[slot] = phys0;
    g_rl_r38_osd_bmps[slot] = bmp0;
    __atomic_store_n(&g_rl_r38_stdosd_cnt, (g_rl_r38_osd_phys[1] != 0u) ? 2u : 1u, __ATOMIC_RELEASE);
    __atomic_store_n(&g_rl_r38_last_slot, slot, __ATOMIC_RELEASE);
    __atomic_store_n(&g_rl_r38_stdosd_self, self, __ATOMIC_RELEASE);
    __atomic_store_n(&g_rl_r38_stdosd_valid, 1u, __ATOMIC_RELEASE);
}

static void *rl_r38_bind_ob5(uintptr_t base, uint32_t off, uint64_t sig64, int *ok)
{
    uint64_t got = 0u;
    memcpy(&got, (const void *)(base + off), 8u);
    if (got != sig64) { *ok = 0; return NULL; }
    return (void *)((base + off) | 1u);
}

static int rl_r38_resolve_ob5_syms(rl_r38_ui_ctx_t *u)
{
    if (u->syms_ok) return 0;
    if (!u->ob5_base) return -1;
    int ok = 1;
    uintptr_t b = u->ob5_base;
    u->ws_get       = rl_r38_bind_ob5(b, 0x1057D0u, 0xB580447B4A044B03ULL, &ok);
    u->ws_get_lyr   = rl_r38_bind_ob5(b, 0x107818u, 0xFFD4F7FFAF00B598ULL, &ok);
    u->ws_mk_lyr    = rl_r38_bind_ob5(b, 0x1059E8u, 0x460DAF00203CB5B0ULL, &ok);
    u->ws_notify    = rl_r38_bind_ob5(b, 0x106524u, 0x4604AF00B087B590ULL, &ok);
    u->ws_mark_full = rl_r38_bind_ob5(b, 0x1C97BEu, 0x4605AF02B084B5B0ULL, &ok);
    u->lyr_active   = rl_r38_bind_ob5(b, 0x0E29AEu, 0x6803AF00B5806B40ULL, &ok);
    u->lyr_clear    = rl_r38_bind_ob5(b, 0x0E29D8u, 0xE8BD6B40AF00B580ULL, &ok);
    u->wgt_ctor     = rl_r38_bind_ob5(b, 0x0E1370u, 0xF8DFAF0041F0E92DULL, &ok);
    u->wgt_set_lid  = rl_r38_bind_ob5(b, 0x0E12D0u, 0x4C12460541F0E92DULL, &ok);
    u->wgt_set_pos  = rl_r38_bind_ob5(b, 0x0E1220u, 0xE8BDAF003030B580ULL, &ok);
    u->wgt_set_sz   = rl_r38_bind_ob5(b, 0x0E17ECu, 0x4604AF0047F0E92DULL, &ok);
    u->wgt_mv_last  = rl_r38_bind_ob5(b, 0x0E161Eu, 0xAF0046041D05B5B0ULL, &ok);
    u->wgt_passive  = rl_r38_bind_ob5(b, 0x0E19CEu, 0xF890AF004604B5B0ULL, &ok);
    u->wgt_init_spr = rl_r38_bind_ob5(b, 0x0E1948u, 0xB580460803B0F100ULL, &ok);
    u->spr_ctor     = rl_r38_bind_ob5(b, 0x0FD220u, 0x46044D12AF00B5F8ULL, &ok);
    u->spr_rect_pos = rl_r38_bind_ob5(b, 0x0FD2BCu, 0x41F0E92D308EF8B0ULL, &ok);
    u->spr_rect_sz  = rl_r38_bind_ob5(b, 0x0FDC9Cu, 0xEE088B02ED2DB5B0ULL, &ok);
    u->spr_set_img  = rl_r38_bind_ob5(b, 0x0FC518u, 0x43F0E92D3FFFF1B1ULL, &ok);
    u->elem_vis     = rl_r38_bind_ob5(b, 0x0FA8D0u, 0x3004AF004605B5B0ULL, &ok);
    u->elem_inv     = rl_r38_bind_ob5(b, 0x0FA8B2u, 0xB109AF004604B5B0ULL, &ok);
    u->ge_dirty     = rl_r38_bind_ob5(b, 0x102138u, 0xEA18F73AAF00B580ULL, &ok);
    u->rm_mk_img    = rl_r38_bind_ob5(b, 0x10382Cu, 0x460AB58048054603ULL, &ok);
    u->cip_ctor     = rl_r38_bind_ob5(b, 0x1AC800u, 0xAF0080424604B590ULL, &ok);
    u->id_ctor      = rl_r38_bind_ob5(b, 0x1AD0D8u, 0x2100AF004604B598ULL, &ok);
    u->id_get_gfx   = rl_r38_bind_ob5(b, 0x1AD10Cu, 0xF7FF4604AF00B5B0ULL, &ok);
    u->id_get_rid   = rl_r38_bind_ob5(b, 0x1AD2E2u, 0xF7FF4604AF00B5B0ULL, &ok);
    u->gfx_get_bmp  = rl_r38_bind_ob5(b, 0x1094E8u, 0xAF024604B083B590ULL, &ok);
    u->gen_id       = rl_r38_bind_ob5(b, 0x1136ECu, 0xAF004604B083B590ULL, &ok);
    u->grm_lock     = rl_r38_bind_ob5(b, 0x114F2Cu, 0xEB58F725AF00B580ULL, &ok);
    u->grm_unlock   = rl_r38_bind_ob5(b, 0x114F3Cu, 0xEC9CF726AF00B580ULL, &ok);
    u->grm_row_px   = rl_r38_bind_ob5(b, 0x115056u, 0xFD83F004AF00B580ULL, &ok);
    if (!ok) { logf_("RL_R38_UI ERR: libOb5 8B 签名核验未全过"); return -2; }
    u->syms_ok = 1;
    return 0;
}

static int rl_r38_ensure_canvas(rl_r38_ui_ctx_t *u)
{
    if (u->canvas_ok) return 0;
    if (u->canvas_err) return -1;
    if (rl_r38_resolve_ob5_syms(u) != 0) { u->canvas_err = 1; return -1; }
    void *ws = u->ws_get();
    if (!ws) return -1;
    uint32_t lid = u->gen_id("ASTRA_R38_LYR");
    void *lyr = u->ws_get_lyr(ws, &lid);
    if (!lyr) lyr = u->ws_mk_lyr(ws, &lid);
    if (!lyr) { u->canvas_err = 1; return -1; }
    u->lyr_clear(lyr, 0u);
    u->lyr_active(lyr, 0u);
    for (int i = 0; i < 2; ++i) {
        void *id = calloc(1u, 32u);
        if (!id) { u->canvas_err = 1; return -1; }
        u->id_ctor(id);
        uint32_t cip[12] = {0};
        u->cip_ctor(cip, 16u, 16u, 0);
        int ok = u->rm_mk_img(cip, id);
        if (!ok) { memset(cip, 0, sizeof(cip)); u->cip_ctor(cip, 16u, 16u, 1); ok = u->rm_mk_img(cip, id); }
        void *gfx = ok ? u->id_get_gfx(id) : NULL;
        void *bmp = gfx ? u->gfx_get_bmp(gfx) : NULL;
        if (!bmp) { u->canvas_err = 1; return -1; }
        void *bits = NULL;
        if (u->grm_lock(bmp, 0, &bits) == 0 && bits) {
            memset(bits, 0, 16u * 16u * 4u);
            (void)u->grm_unlock(bmp);
        }
        u->img_data[i] = id; u->bmp[i] = bmp; u->res_id[i] = u->id_get_rid(id);
    }
    void *wgt = calloc(1u, 0x300u), *spr = calloc(1u, 0x200u);
    if (!wgt || !spr) { u->canvas_err = 1; return -1; }
    u->wgt_ctor(wgt); u->spr_ctor(spr);
    const float zxy[2] = { 0.0f, 0.0f };
    u->wgt_passive(wgt, 1u);
    u->wgt_set_lid(wgt, &lid);
    u->wgt_set_pos(wgt, zxy);
    u->wgt_set_sz(wgt, 16.0f, 16.0f);
    u->wgt_init_spr(wgt, spr, 1u);
    u->spr_rect_pos(spr, 0u, zxy);
    u->spr_rect_sz(spr, 0u, 16.0f, 16.0f);
    (void)u->spr_set_img(spr, u->res_id[0], 0x80u);
    u->elem_vis(spr, 0u);
    u->ws = ws; u->layer = lyr; u->wgt = wgt; u->spr = spr; u->lid = lid;
    __atomic_store_n(&g_rl_r38_active_lyr, lyr, __ATOMIC_RELEASE);
    u->canvas_ok = 1;
    logf_("RL_R38_UI_READY: lid=0x%x trig_rid=(0x%x,0x%x) trig_16x16=1", lid, u->res_id[0], u->res_id[1]);
    return 0;
}

static inline void rl_r38_consume_force_frame(void *stdosd_self)
{
    uint32_t ff = __atomic_load_n(&g_rl_r38_force_frames, __ATOMIC_ACQUIRE);
    if (ff > 0u && stdosd_self) {
        *(uint32_t *)((uint8_t *)stdosd_self + 0x60u) = 1u;
        __atomic_sub_fetch(&g_rl_r38_force_frames, 1u, __ATOMIC_RELAXED);
    }
}

static inline void rl_r38_ui_request_redraw(int on_app_tid)
{
    __atomic_store_n(&g_rl_r38_comp_vis, 0u, __ATOMIC_RELEASE);
    __atomic_store_n(&g_rl_r38_ui_dirty, 1u, __ATOMIC_RELEASE);
    __atomic_store_n(&g_rl_r38_need_dfb, 2u, __ATOMIC_RELEASE);
    __atomic_store_n(&g_rl_r38_force_frames, 4u, __ATOMIC_RELEASE);
    __atomic_store_n(&g_rl_vdf_force_once, 1u, __ATOMIC_RELEASE);
    if (g_rl_r38_ui.ge_dirty) g_rl_r38_ui.ge_dirty();
    if (on_app_tid && g_rl_r38_ui.canvas_ok) {
        uint32_t nxt = g_rl_r38_ui.cur_buf ^ 1u;
        g_rl_r38_ui.cur_buf = nxt;
        g_rl_r38_ui.lyr_active(g_rl_r38_ui.layer, 1u);
        g_rl_r38_ui.elem_vis(g_rl_r38_ui.spr, 1u);
        (void)g_rl_r38_ui.spr_set_img(g_rl_r38_ui.spr, g_rl_r38_ui.res_id[nxt], 0x80u);
        if (g_rl_r38_ui.elem_inv) g_rl_r38_ui.elem_inv(g_rl_r38_ui.spr, 1u);
        if (g_rl_r38_ui.ws_notify) g_rl_r38_ui.ws_notify(g_rl_r38_ui.ws);
    } else {
        (void)g5_send_internal_event(0x5a564551u);
    }
}

static void *rl_r38_copy_fb_to_bmp(rl_r38_ui_ctx_t *u, uint32_t bmp, uint16_t *out_rpx)
{
    if (out_rpx) *out_rpx = 640u;
    if (bmp < 0x10000u || (bmp & 3u) != 0u) return NULL;
    uintptr_t vptr = *(const uintptr_t *)(uintptr_t)bmp;
    if (u->ob5_base && (vptr < u->ob5_base || vptr >= u->ob5_base + 0x400000u)) return NULL;
    uintptr_t info = *(const uintptr_t *)(uintptr_t)(bmp + 4u);
    if (info < 0x10000u || (info & 3u) != 0u) return NULL;
    uintptr_t va = *(const uintptr_t *)(uintptr_t)(bmp + 8u);
    if (va < 0x10000u || (va & 3u) != 0u) return NULL;

    uint16_t rpx = 640u;
    if (u->syms_ok && u->grm_row_px) { (void)u->grm_row_px((void *)(uintptr_t)bmp, &rpx); if (rpx < 640u) rpx = 640u; }
    void *bits = NULL;
    int locked = (u->syms_ok && u->grm_lock && u->grm_unlock &&
                  u->grm_lock((void *)(uintptr_t)bmp, 0, &bits) == 0 && bits != NULL);
    void *dst_raw = locked ? bits : (void *)va;
    size_t span = (size_t)480u * (size_t)rpx * sizeof(uint16_t);
    if (rpx == 640u) memcpy(dst_raw, g_rl_r38_cpu_fb, 640u * 480u * sizeof(uint16_t));
    else for (uint32_t y = 0u; y < 480u; ++y)
        memcpy((uint16_t *)dst_raw + (size_t)y * rpx, g_rl_r38_cpu_fb + (size_t)y * 640u, 640u * sizeof(uint16_t));
    __builtin___clear_cache((char *)dst_raw, (char *)dst_raw + span);
    __sync_synchronize();
    if (locked) (void)u->grm_unlock((void *)(uintptr_t)bmp);
    if (out_rpx) *out_rpx = rpx;
    return dst_raw;
}

static void rl_r38_blit_to_stdosd(void *stdosd_self, uint32_t bmp0, int sync_both)
{
    if (bmp0 < 0x10000u || (bmp0 & 3u) != 0u) return;
    (void)rl_r38_copy_fb_to_bmp(&g_rl_r38_ui, bmp0, NULL);
    if (sync_both) {
        for (uint32_t i = 0u; i < 2u; ++i) {
            uint32_t b = g_rl_r38_osd_bmps[i];
            if (b != 0u && b != bmp0) (void)rl_r38_copy_fb_to_bmp(&g_rl_r38_ui, b, NULL);
        }
    }
    if (stdosd_self) *(uint32_t *)((uint8_t *)stdosd_self + 0x60u) = 1u;
    rl_r38_consume_force_frame(stdosd_self);
}

#endif /* ZVE10_RAMLIVE */
#endif /* ASTRA_RAMLIVE_R38_CANVAS_H */
