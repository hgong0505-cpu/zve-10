#ifndef ASTRA_RAMLIVE_R54_MENU_RENDER_H
#define ASTRA_RAMLIVE_R54_MENU_RENDER_H
/*
 * astra_ramlive_r54_menu_render.h —— R54 新菜单原生视觉风格 (黑灰+索尼橙 8 栏拓展页) 光栅渲染器
 *
 * 这段代码证明什么：
 *   按照 Gen5 scr7001_1001..1003 实测控件坐标 (顶栏 0..45、左一级 8 栏 0..53、二级组号栏 54..95、
 *   右项表 96..639、底栏 424..479 与右下 [MENU 关闭] 按钮)，将 ASTRA 6 项影像增强能力渲染为与
 *   新系统菜单完全同构的 RGBA4444 页面，并可视化区分左栏焦点 (in_items=0) 与右表焦点 (in_items=1)。
 */
#ifdef ZVE10_RAMLIVE

#define RL_R40_ROW_COUNT     6u
#define RL_R54_MENU_2CE_OFF  0x07432a90u

static uintptr_t         g_rl_r38_app_base          = 0u;
static volatile uint32_t g_rl_r38_focus_row         = 0u, g_rl_r46_sd_scanned = 0u;
static volatile uint32_t g_rl_r54_in_items          = 1u, g_rl_r55_l1_armed   = 0u;
static volatile uint32_t g_rl_r38_swallow_close     = 0u, g_rl_r38_close_inv  = 0u;
static volatile uint64_t g_rl_r38_last_key_ms       = 0u, g_rl_r38_last_tact_ms = 0u;
static volatile uint64_t g_rl_r54_pass_kev_until_ms = 0u;
static volatile uint32_t g_rl_r38_last_key_cd       = 0u, g_rl_r38_ev_log_cnt = 0u, g_rl_r38_comp_log_cnt = 0u;

static inline uint32_t rl_r54_get_menu_m2ce(void)
{
    return g_rl_r38_app_base ? *(const volatile uint32_t *)(g_rl_r38_app_base + RL_R54_MENU_2CE_OFF) : 99u;
}

static void rl_r54_draw_star16(const rl_r38_surf_t *s, int32_t x, int32_t y, uint32_t col)
{
    static const uint16_t k_star[16] = {
        0x0180u, 0x0180u, 0x03C0u, 0x03C0u, 0x07E0u, 0xFFFFu, 0x7FFEu, 0x3FFCu,
        0x1FF8u, 0x1FF8u, 0x3FFCu, 0x3E7Cu, 0x781Eu, 0x700Eu, 0x6006u, 0x0000u
    };
    for (int32_t ry = 0; ry < 16; ++ry)
        for (int32_t rx = 0; rx < 16; ++rx)
            if (k_star[ry] & (0x8000u >> rx)) rl_r38_put_px(s, x + rx, y + ry, col);
}

static void rl_r38_render_cpu_fb(void)
{
    uint32_t *fb32 = (uint32_t *)g_rl_r38_cpu_fb;
    for (uint32_t i = 0u; i < (640u * 480u) / 2u; ++i) fb32[i] = 0x111F111Fu;
    rl_r38_surf_t s = { (uint8_t *)g_rl_r38_cpu_fb, 1280, 0 };

    uint32_t osm = __atomic_load_n(&g_rl_r38_oversample, __ATOMIC_ACQUIRE);
    uint32_t flt = __atomic_load_n(&g_rl_r72_cur_look, __ATOMIC_ACQUIRE);
    uint32_t snd = __atomic_load_n(&g_rl_r40_snd_idx, __ATOMIC_ACQUIRE);
    uint32_t cal = __atomic_load_n(&g_rl_r40_cal_preset, __ATOMIC_ACQUIRE);
    int32_t  tmp = __atomic_load_n(&g_rl_r40_cal_temp, __ATOMIC_ACQUIRE);
    uint32_t foc = __atomic_load_n(&g_rl_r38_focus_row, __ATOMIC_ACQUIRE) % RL_R40_ROW_COUNT;
    uint32_t in_it = __atomic_load_n(&g_rl_r54_in_items, __ATOMIC_ACQUIRE);

    rl_r38_fill_rrect(&s, 0, 0, 640, 45, 0, 0x000000FFu, 0u);
    rl_r38_fill_rrect(&s, 0, 45, 640, 1, 0, 0x444444FFu, 0u);
    rl_r38_draw_text(&s, 14, 14, "我的菜单 > ASTRA 拓展菜单", 0xFFFFFFFFu);
    char pg_t[12];
    snprintf(pg_t, sizeof(pg_t), "%u/6", (unsigned)(foc + 1u));
    rl_r38_draw_text(&s, 586, 14, pg_t, 0xFFFFFFFFu);

    static const uint32_t k_tab_col[8] = {
        0xEE5511FFu, 0x888888FFu, 0xEE2233FFu, 0xDD2277FFu,
        0x7733EEFFu, 0x2266EEFFu, 0x119944FFu, 0xCC8811FFu
    };
    static const char *const k_tab_lbl[8] = { "", "主", "拍", "曝", "AF", "回", "网", "设" };
    rl_r38_fill_rrect(&s, 53, 46, 1, 378, 0, 0x333333FFu, 0u);
    for (uint32_t k = 0u; k < 8u; ++k) {
        int32_t ty = 48 + (int32_t)k * 47;
        if (k == 0u) {
            rl_r38_fill_rrect(&s, 5, ty, 43, 43, 4, 0xEE5511FFu, in_it ? 0xFF8833FFu : 0xFFFFFFFFu);
            if (!in_it) rl_r38_fill_rrect(&s, 6, ty + 1, 41, 41, 3, 0xEE5511FFu, 0xFFFFFFFFu);
            rl_r54_draw_star16(&s, 18, ty + 13, 0xFFFFFFFFu);
        } else {
            rl_r38_fill_rrect(&s, 5, ty, 43, 43, 4, 0x222222FFu, 0x333333FFu);
            rl_r38_fill_rrect(&s, 5, ty + 5, 4, 33, 0, k_tab_col[k], 0u);
            rl_r38_draw_text(&s, (k == 4u) ? 17 : 19, ty + 13, k_tab_lbl[k], 0xDDDDDDFFu);
        }
    }

    rl_r38_fill_rrect(&s, 54, 46, 41, 378, 0, 0x181818FFu, 0u);
    rl_r38_fill_rrect(&s, 95, 46, 1, 378, 0, 0x333333FFu, 0u);
    rl_r38_fill_rrect(&s, 61, 52, 27, 24, 3, 0xEE5511FFu, 0u);
    rl_r38_draw_text(&s, 70, 56, "1", 0xFFFFFFFFu);
    rl_r38_draw_text(&s, 66, 84, "拓", 0xFFFFFFFFu);
    rl_r38_draw_text(&s, 66, 104, "展", 0xFFFFFFFFu);

    rl_r38_fill_rrect(&s, 96, 46, 544, 378, 0, 0x222222FFu, 0u);
    static const char *const k_osm[8] = {
        "已关闭", "FHD全帧超采", "4.9K 100M", "4.9K 150M", "4.9K 200M", "4.9K 8b", "4K 150M", "HD 10b 422"
    };
    static const char *const k_cal[6] = { "原厂默认", "D65 标准", "苹果 P3", "冷白监看", "户外高对比", "低饱和" };
    uint32_t grp = __atomic_load_n(&g_rl_r72_cur_grp, __ATOMIC_ACQUIRE);
    const char *flt_t = (flt == 0u || g_rl_r72_grp_cnt == 0u || grp >= g_rl_r72_grp_cnt || flt > g_rl_r72_grps[grp].look_cnt)
                        ? "已关闭" : g_rl_r72_grps[grp].names[flt - 1u];
    const char *snd_t = (snd == 0u) ? "原厂默认" :
                        ((snd - 1u < g_rl_r40_sd_cnt) ? g_rl_r40_sd_wavs[snd - 1u].label : "未找到");
    char tmp_t[24];
    snprintf(tmp_t, sizeof(tmp_t), (tmp == 0) ? "色温 0" : ((tmp > 0) ? "暖色 +%d" : "冷色 %d"), (int)tmp);

    const char *titles[6] = { "超级采样", "胶片滤镜", "自定义快门音", "屏幕实时校色", "屏幕色温微调", "一键恢复原厂" };
    const char *descs[6]  = {
        "FHD 全帧率 / 4.9K 10bit / HD 422",  "SD卡 .zplook 硬件 3D LUT 流式直出",
        "拍照触发 / 切换即时试听 (SD卡WAV)", "纯RAM硬件校色 / 不影响成片与HDMI",
        "拨轮微调 / 右键步进 / OK归零",       "还原超采/滤镜/快门音/校色全部默认"
    };
    const char *badges[6] = { k_osm[osm % 8u], flt_t, snd_t, k_cal[cal % 6u], tmp_t, "立即恢复" };
    int on_fl[6] = { (osm != 0u), (flt != 0u), (snd != 0u), (cal != 0u), (tmp != 0), 0 };

    for (uint32_t i = 0u; i < RL_R40_ROW_COUNT; ++i) {
        int32_t ry = 48 + (int32_t)i * 62;
        rl_r38_fill_rrect(&s, 98, ry + 60, 538, 1, 0, 0x333333FFu, 0u);
        if (in_it && i == foc) {
            rl_r38_fill_rrect(&s, 98, ry + 2, 538, 56, 3, 0xEE4411FFu, 0xFF7733FFu);
            rl_r38_draw_text(&s, 114, ry + 9, titles[i], 0xFFFFFFFFu);
            rl_r38_draw_text(&s, 114, ry + 32, descs[i], 0xFFDDDDFFu);
            rl_r38_draw_text(&s, 476, ry + 20, badges[i], 0xFFFFFFFFu);
        } else {
            if (!in_it && i == foc) rl_r38_fill_rrect(&s, 98, ry + 2, 538, 56, 3, 0x2A2A2AFFu, 0xEE5511FFu);
            rl_r38_draw_text(&s, 114, ry + 9, titles[i], 0xFFFFFFFFu);
            rl_r38_draw_text(&s, 114, ry + 32, descs[i], 0xAAAAAAFFu);
            rl_r38_draw_text(&s, 476, ry + 20, badges[i], on_fl[i] ? 0xFF8833FFu : 0xDDDDDDFFu);
        }
    }

    rl_r38_fill_rrect(&s, 0, 424, 640, 56, 0, 0x000000FFu, 0u);
    rl_r38_fill_rrect(&s, 0, 424, 640, 1, 0, 0x444444FFu, 0u);
    int32_t lrc = __atomic_load_n(&g_rl_r38_last_rc, __ATOMIC_ACQUIRE);
    const char *ft = (lrc < 0) ? "状态: 切换错 | 按恢复原厂" : "上下选行 | 右键/OK/拨轮切换 | 左键回菜单";
    rl_r38_draw_text(&s, 14, 444, ft, (lrc < 0) ? 0xFF6666FFu : 0xDDDDDDFFu);
    rl_r38_fill_rrect(&s, 522, 434, 106, 36, 4, 0x222222FFu, 0xBBBBBBFFu);
    rl_r38_draw_text(&s, 534, 444, "MENU 关闭", 0xFFFFFFFFu);
}

#endif /* ZVE10_RAMLIVE */
#endif /* ASTRA_RAMLIVE_R54_MENU_RENDER_H */
