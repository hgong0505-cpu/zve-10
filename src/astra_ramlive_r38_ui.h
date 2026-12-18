#ifndef ASTRA_RAMLIVE_R38_UI_H
#define ASTRA_RAMLIVE_R38_UI_H
/*
 * astra_ramlive_r38_ui.h —— R55 新菜单内嵌 ASTRA 拓展界面状态机 (显式触发防冷启劫持 + 0x5a564551 唤醒重绘)
 *
 * 这段代码证明什么：
 *   1. RL000009e6 真机日志证实：冷启动时 .bss 0x07432a90(m2ce) 初值为 0，而首次按 MENU 打开 scr=0x281(拍摄)，
 *      R54 被动按 m2ce==0 自动置 panel_open=1 会屏蔽原厂菜单 drawLayer 且未发 0x5a564551 唤醒 StdOsd，导致
 *      按键无法进入菜单；改为严禁被动自动接管，100% 保障 MENU 键先正常进入索尼原厂新菜单；
 *   2. 仅在原厂新菜单内显式操作“★ 我的菜单”入口（触控点按左上 ★ 图标、左栏 scr=0x27f 且 m2ce==0 时按右键/OK、
 *      或菜单内按 C1 快捷键）时开启 ASTRA 拓展菜单并调用 rl_r38_ui_request_redraw(0) 立即唤醒合成显示；
 *      按左键或点击其余 7 个左栏分类图标同帧无损退回原厂新菜单，按 MENU 或 [MENU 关闭] 直接退回实时取景。
 */
#ifdef ZVE10_RAMLIVE

#include "astra_ramlive_r38_canvas.h"
#include "astra_ramlive_r40_cal.h"
#include "astra_ramlive_r72_lut.h"
#include "astra_ramlive_r54_menu_render.h"

static inline void rl_r55_open_astra_menu(const char *how, int on_app)
{
    __atomic_store_n(&g_rl_r54_pass_kev_until_ms, 0ULL, __ATOMIC_RELEASE);
    __atomic_store_n(&g_rl_r54_in_items, 1u, __ATOMIC_RELEASE);
    __atomic_store_n(&g_rl_r38_closing_draw, 0u, __ATOMIC_RELEASE);
    __atomic_store_n(&g_rl_r38_close_inv, 0u, __ATOMIC_RELEASE);
    __atomic_store_n(&g_rl_r38_panel_open, 1u, __ATOMIC_RELEASE);
    rl_r38_render_cpu_fb();
    rl_r38_ui_request_redraw(on_app);
    if (__sync_add_and_fetch(&g_rl_r38_ev_log_cnt, 1u) <= 64u)
        logf_("RL_R55_MENU_OPEN [%s]: scr=0x%x m2ce=%u foc=%u",
              how ? how : "?", (unsigned)__atomic_load_n(&g_rl_vdf_last_scr, __ATOMIC_RELAXED),
              (unsigned)rl_r54_get_menu_m2ce(), (unsigned)g_rl_r38_focus_row);
}

static inline void rl_r38_ui_begin_close(int swallow_rel)
{
    uint32_t was_open = __atomic_exchange_n(&g_rl_r38_panel_open, 0u, __ATOMIC_ACQ_REL);
    __atomic_store_n(&g_rl_r38_comp_vis, 0u, __ATOMIC_RELEASE);
    __atomic_store_n(&g_rl_r38_swallow_close, swallow_rel ? 1u : 0u, __ATOMIC_RELEASE);
    if (was_open != 0u) {
        __atomic_store_n(&g_rl_r38_close_inv, 2u, __ATOMIC_RELEASE);
        __atomic_store_n(&g_rl_r38_closing_draw, 2u, __ATOMIC_RELEASE);
        rl_r38_ui_request_redraw(0);
    }
}

static inline void rl_r38_ui_close_clean(void) { rl_r38_ui_begin_close(0); }

static inline void rl_r38_ui_on_drawfb(void *ge, uint32_t done_cnt, int in_menu)
{
    if (done_cnt < 8u) return;
    rl_r38_ui_ctx_t *u = &g_rl_r38_ui;
    if (!u->canvas_ok && !u->canvas_err) (void)rl_r38_ensure_canvas(u);
    uint32_t open = __atomic_load_n(&g_rl_r38_panel_open, __ATOMIC_ACQUIRE);
    if (!in_menu && open != 0u) {
        rl_r38_ui_begin_close(0);
        open = 0u;
    }

    uint32_t cinv = __atomic_load_n(&g_rl_r38_close_inv, __ATOMIC_ACQUIRE);
    uint32_t cd   = __atomic_load_n(&g_rl_r38_closing_draw, __ATOMIC_ACQUIRE);
    if (!open && cd != 0u) {
        (void)__sync_bool_compare_and_swap(&g_rl_r38_closing_draw, cd, cd - 1u);
        if (u->ge_dirty) u->ge_dirty();
    }
    if (!open && cinv == 0u) return;
    if (rl_r38_ensure_canvas(u) != 0) return;
    if (!open) {
        (void)__sync_bool_compare_and_swap(&g_rl_r38_close_inv, cinv, cinv - 1u);
        u->lyr_active(u->layer, 0u);
        u->elem_vis(u->spr, 0u);
        if (ge && u->ws_mark_full) u->ws_mark_full((uint8_t *)ge + 0x94u);
        if (u->elem_inv) u->elem_inv(u->spr, 1u);
        if (u->ws_notify && u->ws) u->ws_notify(u->ws);
        if (u->ge_dirty) u->ge_dirty();
        return;
    }
    uint32_t nd = __atomic_load_n(&g_rl_r38_need_dfb, __ATOMIC_ACQUIRE);
    if (nd != 0u) (void)__sync_bool_compare_and_swap(&g_rl_r38_need_dfb, nd, nd - 1u);
    if (nd != 0u ||
        __atomic_load_n(&g_rl_r38_ui_dirty, __ATOMIC_ACQUIRE) != 0u ||
        __atomic_load_n(&g_rl_r38_comp_vis, __ATOMIC_ACQUIRE) < 2u) {
        uint32_t nxt = u->cur_buf ^ 1u; u->cur_buf = nxt;
        u->lyr_active(u->layer, 1u); u->elem_vis(u->spr, 1u);
        (void)u->spr_set_img(u->spr, u->res_id[nxt], 0x80u);
        if (u->elem_inv) u->elem_inv(u->spr, 1u);
        if (u->ws_notify && u->ws) u->ws_notify(u->ws);
        if (u->ge_dirty) u->ge_dirty();
    }
}

static int rl_r38_ui_composite_stdosd(void *stdosd_self, const void *recs, int count, uint32_t bmp0,
                                      uint16_t w0, uint16_t h0, uint32_t fmt0, uint32_t scr)
{
    uint32_t open = __atomic_load_n(&g_rl_r38_panel_open, __ATOMIC_ACQUIRE);
    uint32_t prv  = __atomic_load_n(&g_rl_r38_comp_vis, __ATOMIC_ACQUIRE);
    rl_r38_cache_stdosd(stdosd_self, recs, count, w0, h0, fmt0);
    if (!open) {
        if (prv != 0u) __atomic_store_n(&g_rl_r38_comp_vis, 0u, __ATOMIC_RELEASE);
        rl_r38_consume_force_frame(stdosd_self);
        return 0;
    }
    if (!bmp0 || w0 != 640u || h0 != 480u || fmt0 != 2u) {
        if (w0 != 0u && (w0 != 640u || h0 != 480u)) rl_r38_ui_close_clean();
        return 0;
    }
    int fresh = (__atomic_exchange_n(&g_rl_r38_ui_dirty, 0u, __ATOMIC_ACQ_REL) != 0u || prv == 0u);
    if (fresh) {
        rl_r38_render_cpu_fb();
        __atomic_store_n(&g_rl_r38_force_frames, 4u, __ATOMIC_RELEASE);
        if (__sync_add_and_fetch(&g_rl_r38_comp_log_cnt, 1u) <= 48u)
            logf_("RL_R55_OSD_COMP: scr=0x%x bmp=0x%x foc=%u osm=%u lut=%u snd=%u cal=%u tmp=%d",
                  scr, bmp0, (unsigned)g_rl_r38_focus_row, (unsigned)g_rl_r38_oversample,
                  (unsigned)g_rl_r72_cur_look, (unsigned)g_rl_r40_snd_idx, (unsigned)g_rl_r40_cal_preset, (int)g_rl_r40_cal_temp);
    }
    __atomic_store_n(&g_rl_r38_comp_vis, (prv < 2u) ? (prv + 1u) : 2u, __ATOMIC_RELEASE);
    rl_r38_blit_to_stdosd(stdosd_self, bmp0, (fresh || prv < 2u) ? 1 : 0);
    return 1;
}

static void rl_r38_trigger_row(uint32_t row, int dir, int is_ok_btn, int is_dial, int on_app)
{
    if (row == 0u) {
        uint32_t cur = __atomic_load_n(&g_rl_r38_oversample, __ATOMIC_ACQUIRE);
        (void)rl_r40_apply_oversample(((uint32_t)((int)cur + (dir >= 0 ? 1 : (RL_R38_OS_COUNT - 1)))) % RL_R38_OS_COUNT);
    } else if (row == 1u) {
        rl_r72_scan_lut_packs();
        uint32_t grp = __atomic_load_n(&g_rl_r72_cur_grp, __ATOMIC_ACQUIRE);
        uint32_t tot = (g_rl_r72_grp_cnt && grp < g_rl_r72_grp_cnt) ? (1u + g_rl_r72_grps[grp].look_cnt) : 1u;
        uint32_t cur = __atomic_load_n(&g_rl_r72_cur_look, __ATOMIC_ACQUIRE);
        __atomic_store_n(&g_rl_r72_cur_look, ((uint32_t)((int)cur + (dir >= 0 ? 1 : (int)(tot - 1u)))) % tot, __ATOMIC_RELEASE);
        (void)rl_r72_lut_apply_now();
    } else if (row == 2u) {
        if (__atomic_exchange_n(&g_rl_r46_sd_scanned, 1u, __ATOMIC_ACQ_REL) == 0u) rl_r40_scan_sd_wavs();
        uint32_t sd = __atomic_load_n(&g_rl_r40_sd_cnt, __ATOMIC_ACQUIRE);
        uint32_t tot = 1u + (sd > 7u ? 7u : sd), cur = __atomic_load_n(&g_rl_r40_snd_idx, __ATOMIC_ACQUIRE);
        uint32_t nxt = ((uint32_t)((int)cur + (dir >= 0 ? 1 : (int)(tot - 1u)))) % tot;
        rl_r40_apply_shutter_sound(nxt, (nxt != 0u) ? 1 : 0);
    } else if (row == 3u) {
        uint32_t cur = __atomic_load_n(&g_rl_r40_cal_preset, __ATOMIC_ACQUIRE);
        __atomic_store_n(&g_rl_r40_cal_preset, ((uint32_t)((int)cur + (dir >= 0 ? 1 : (RL_R40_CAL_COUNT - 1)))) % RL_R40_CAL_COUNT, __ATOMIC_RELEASE);
        (void)rl_r40_cal_apply_now();
    } else if (row == 4u) {
        int32_t cur = __atomic_load_n(&g_rl_r40_cal_temp, __ATOMIC_ACQUIRE);
        int32_t nxt = (is_ok_btn && cur != 0) ? 0 :
                      (is_dial ? rl_r40_clamp_p(cur + (dir >= 0 ? 2 : -2)) : ((cur >= 16) ? -16 : (cur + 2)));
        __atomic_store_n(&g_rl_r40_cal_temp, nxt, __ATOMIC_RELEASE);
        (void)rl_r40_cal_apply_now();
    } else if (row == 5u) {
        rl_r40_apply_shutter_sound(0u, 0);
        __atomic_store_n(&g_rl_r72_cur_look, 0u, __ATOMIC_RELEASE);
        (void)rl_r72_lut_apply_now();
        __atomic_store_n(&g_rl_r40_cal_preset, RL_R40_CAL_OFF, __ATOMIC_RELEASE);
        __atomic_store_n(&g_rl_r40_cal_temp, 0, __ATOMIC_RELEASE);
        (void)rl_r40_cal_apply_now(); (void)rl_r40_apply_oversample(RL_R38_OS_AUTO);
    }
    rl_r38_render_cpu_fb();
    rl_r38_ui_request_redraw(on_app);
    if (__sync_add_and_fetch(&g_rl_r38_ev_log_cnt, 1u) <= 64u)
        logf_("RL_R55_ACTION: row=%u dir=%d -> osm=%u lut=%u snd=%u cal=%u tmp=%d",
              row, dir, (unsigned)g_rl_r38_oversample, (unsigned)g_rl_r72_cur_look,
              (unsigned)g_rl_r40_snd_idx, (unsigned)g_rl_r40_cal_preset, (int)g_rl_r40_cal_temp);
}

static inline int rl_r54_ui_on_touch_press(int16_t mx, int16_t my, int in_menu)
{
    (void)in_menu;
    static volatile uint64_t s_last_row_ms = 0ULL;
    if (!__atomic_load_n(&g_rl_r38_panel_open, __ATOMIC_ACQUIRE)) {
        /* R64: ★ 我的菜单已原生融合进索尼五代菜单 Tab[0]，不再触控劫持覆盖原厂 UI */
        return 0;
    }
    uint64_t now = g5_msec_now();
    if ((mx >= 0 && mx < 84 && my >= 96 && my <= 438) || (mx >= 500 && my >= 420)) {
        __atomic_store_n(&g_rl_r54_pass_kev_until_ms, now + 350ULL, __ATOMIC_RELEASE);
        rl_r38_ui_begin_close(0);
        return 0; /* 收起 ASTRA 并透传点击至原厂菜单左栏其余分类图标或右下 [MENU 关闭] */
    }
    if (mx >= 86 && my >= 44 && my < 424) {
        if (now - __atomic_load_n(&s_last_row_ms, __ATOMIC_ACQUIRE) < 110ULL) return 1;
        __atomic_store_n(&s_last_row_ms, now, __ATOMIC_RELEASE);
        int r_raw = ((int)my - 48) / 62;
        uint32_t row = (r_raw < 0) ? 0u : (uint32_t)r_raw;
        if (row < RL_R40_ROW_COUNT) {
            uint32_t prev = __atomic_exchange_n(&g_rl_r38_focus_row, row, __ATOMIC_ACQ_REL);
            int is_left_step = (row == 4u && mx >= 340 && mx < 495) ? 1 : 0;
            if (row == 5u && prev != 5u) { rl_r38_render_cpu_fb(); rl_r38_ui_request_redraw(1); }
            else rl_r38_trigger_row(row, is_left_step ? -1 : 1, 0, is_left_step, 1);
            return 1;
        }
    }
    rl_r38_render_cpu_fb();
    rl_r38_ui_request_redraw(1);
    return 1;
}

static inline int rl_r38_ui_on_key(uint32_t code, int st, uint32_t prev, uint32_t done_cnt, int in_menu)
{
    if (done_cnt < 8u || code == 0x06000001u || code == 0x18000001u) return 0;
    int rear_wh = (code == 0x02e7u || code == 0x10000016u || code == 0x02d3u || code == 0x02d4u || code == 0x10000003u || code == 0x10000004u);
    int top_wh  = (code == 0x02e1u || code == 0x02e9u || code == 0x10000011u || code == 0x10000017u || code == 0x02d2u || code == 0x10000000u || code == 0x10000001u);
    int is_prs  = (rear_wh || top_wh) ? (st != 0) : (st == 1 && prev != 1u);
    uint64_t now = g5_msec_now();
    uint32_t scr = __atomic_load_n(&g_rl_vdf_last_scr, __ATOMIC_RELAXED);
    int dup = is_prs && (code == __atomic_load_n(&g_rl_r38_last_key_cd, __ATOMIC_ACQUIRE)) &&
              (now - __atomic_load_n(&g_rl_r38_last_key_ms, __ATOMIC_ACQUIRE) < 55ULL);

    if (!__atomic_load_n(&g_rl_r38_panel_open, __ATOMIC_ACQUIRE)) {
        if (__atomic_load_n(&g_rl_r38_swallow_close, __ATOMIC_ACQUIRE)) {
            if (is_prs && code != __atomic_load_n(&g_rl_r38_last_key_cd, __ATOMIC_ACQUIRE)) {
                __atomic_store_n(&g_rl_r38_swallow_close, 0u, __ATOMIC_RELEASE);
            } else {
                if (st == 0 || now - __atomic_load_n(&g_rl_r38_last_key_ms, __ATOMIC_ACQUIRE) >= 180ULL)
                    __atomic_store_n(&g_rl_r38_swallow_close, 0u, __ATOMIC_RELEASE);
                return 1;
            }
        }
        /* R64: ★ 我的菜单已原生融合进索尼五代菜单 Tab[0]，不再拦截右键/OK/C1 打开旧软件面板 */
        if (code == 0x01f1u) __atomic_store_n(&g_rl_r40_s2_held, 0u, __ATOMIC_RELEASE);
        if (code == 0x00a7u) {
            __atomic_store_n(&g_rl_r40_s2_held, (st != 0) ? 1u : 0u, __ATOMIC_RELEASE);
            if (is_prs && !dup) {
                __atomic_store_n(&g_rl_r38_last_key_cd, code, __ATOMIC_RELEASE);
                __atomic_store_n(&g_rl_r38_last_key_ms, now, __ATOMIC_RELEASE);
                (void)rl_r78_on_phys_s2_press(in_menu, scr);
            }
        }
        return 0;
    }

    if (code == 0x01D1u || code == 0x01D2u) return 0;
    if (code == 0x01ABu || code == 0x01F8u || code == 0x01F7u || code == 0x01F0u || code == 0x01F1u ||
        code == 0x00A7u || code == 0x7027u || code == 0x7095u || code == 0x70C0u || code == 0x7100u) {
        __atomic_store_n(&g_rl_r54_pass_kev_until_ms, now + 350ULL, __ATOMIC_RELEASE);
        rl_r38_ui_begin_close(0);
        return 0;
    }
    if (code == 0x0015u || code == 0x0066u) {
        if (is_prs && !dup) {
            __atomic_store_n(&g_rl_r38_last_tact_ms, now, __ATOMIC_RELEASE);
            __atomic_store_n(&g_rl_r38_last_key_cd, code, __ATOMIC_RELEASE);
            __atomic_store_n(&g_rl_r38_last_key_ms, now, __ATOMIC_RELEASE);
            rl_r38_ui_begin_close(1);
            return 2;
        }
        return 1;
    }
    if (is_prs && !dup) {
        if (rear_wh || top_wh) {
            if (now - __atomic_load_n(&g_rl_r38_last_tact_ms, __ATOMIC_ACQUIRE) < 120ULL ||
                now - __atomic_load_n(&g_rl_r38_last_key_ms, __ATOMIC_ACQUIRE) < 55ULL) return 1;
        } else {
            if (now - __atomic_load_n(&g_rl_r38_last_tact_ms, __ATOMIC_ACQUIRE) < 75ULL) return 1;
            __atomic_store_n(&g_rl_r38_last_tact_ms, now, __ATOMIC_RELEASE);
        }
        __atomic_store_n(&g_rl_r38_last_key_cd, code, __ATOMIC_RELEASE);
        __atomic_store_n(&g_rl_r38_last_key_ms, now, __ATOMIC_RELEASE);
        uint32_t foc = __atomic_load_n(&g_rl_r38_focus_row, __ATOMIC_ACQUIRE) % RL_R40_ROW_COUNT;
        int wh_neg = (code == 0x02d3u || code == 0x10000000u || code == 0x10000003u) ? 1 : (st < 0);
        if (code == 0x0003u || code == 0x01F9u || (rear_wh && wh_neg)) {
            __atomic_store_n(&g_rl_r38_focus_row, (foc + RL_R40_ROW_COUNT - 1u) % RL_R40_ROW_COUNT, __ATOMIC_RELEASE); rl_r38_render_cpu_fb(); rl_r38_ui_request_redraw(0);
        } else if (code == 0x0030u || (rear_wh && !wh_neg)) {
            __atomic_store_n(&g_rl_r38_focus_row, (foc + 1u) % RL_R40_ROW_COUNT, __ATOMIC_RELEASE); rl_r38_render_cpu_fb(); rl_r38_ui_request_redraw(0);
        } else if (code == 0x01ACu) { rl_r38_trigger_row(foc, 1, 1, 0, 0);
        } else if (code == 0x01AFu) { rl_r38_trigger_row(foc, 1, 0, 0, 0);
        } else if (top_wh)          { rl_r38_trigger_row(foc, wh_neg ? -1 : 1, 0, 1, 0); }
        return 2;
    }
    return (now <= __atomic_load_n(&g_rl_r54_pass_kev_until_ms, __ATOMIC_ACQUIRE)) ? 0 : 1;
}

static inline void rl_r38_install_features(uintptr_t app_base, uintptr_t ob5_base)
{
    g_rl_r38_app_base = app_base;
    g_rl_r38_ui.ob5_base = ob5_base;
    (void)rl_r38_resolve_ob5_syms(&g_rl_r38_ui);
    logf_("RL_R55_UI_INIT: app=0x%lx ob5=0x%lx syms=%d osm=%u rows=%u menu_embed=2",
          (unsigned long)app_base, (unsigned long)ob5_base, g_rl_r38_ui.syms_ok,
          (unsigned)g_rl_r38_oversample, RL_R40_ROW_COUNT);
}
#endif /* ZVE10_RAMLIVE */
#endif /* ASTRA_RAMLIVE_R38_UI_H */
