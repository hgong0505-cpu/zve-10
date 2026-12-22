#ifndef ASTRA_RAMLIVE_R64_MYMENU_STR_H
#define ASTRA_RAMLIVE_R64_MYMENU_STR_H

/*
 * astra_ramlive_r64_mymenu_str.h —— R83 五代「★ 我的菜单」15 项 ASTRA 拓展菜单文案与选项表
 *
 * 这段代码证明什么：
 *   集中管理 0x02ff0001..0x02ff04ff 与 0x02ff1000..0x02ff13ff 虚拟资源 ID 映射（与 r76 的 0x02ff2000 段零重叠），
 *   覆盖双分组「ASTRA 影像拓展」(9 项) 与「ASTRA 监看与辅助」(7 项) 的标题、说明与全部分档选项文案。
 */

#ifdef ZVE10_RAMLIVE

#include <stdint.h>

static inline const char *rl_r76_lookup_str(uint32_t res_id);

static const char *rl_r64_lookup_str(uint32_t res_id)
{
    if (res_id == 0x02ff0001u) return "ASTRA 影像拓展";
    if (res_id == 0x02ff0002u) return "ASTRA 监看与辅助";
    static const char *const k_titles[15] = {
        /* 0..7: 影像拓展 */
        "超级采样", "滤镜分组", "胶片滤镜", "滤镜浓度与颗粒",
        "白平衡优化 (AWB)", "RAW 位深 (12/14b)", "自定义快门音", "拍照滤镜记录",
        /* 8..14: 监看与辅助 */
        "屏幕实时校色", "屏幕色温微调", "Log/HLG 监看还原", "仅监看伪色",
        "录像自动锁定", "录像元数据记录", "一键恢复原厂"
    };
    static const char *const k_helps[15] = {
        "切换 FHD 全帧率超采、4.9K 10/8-bit 4:2:2 (含 25p/24p 修复)、4K 150M 或 HD 10-bit。",
        "切换 SD 卡 ASTRA/luts 下的 V1/V2 胶片滤镜包或分页目录 (默认 67 款新版 + V-Log 炼金)。",
        "按需流式加载单条硬件 3D LUT 与 24-Coef 风格，含 #80 零表冲洗与 #127 高光防闪烁。",
        "调节当前胶片滤镜色彩强度 (60%..140%) 并叠加 YAP 硬件胶片颗粒。",
        "纯内存优化 AWB 优先级：氛围优先改为 -1、白色优先改为 +97，标准分支保持原厂。",
        "切换机械连拍 14-bit 或全机械 12-bit 高速；静音电子快门严格保持原厂 12-bit 防偏色。",
        "切换内置或 SD 卡 ASTRA/sounds 目录下的自定义 PCM WAV 快门提示音。",
        "拍照完成后后台将所用胶片滤镜、强度、颗粒、AWB/RAW 设置记入 SD 卡 ASTRA/FLOG.CSV。",
        "纯内存校准机背 LCD 矩阵与曲线 (含 @老陈 预设与冷启动三段补刷)，不影响成片与 HDMI。",
        "在当前屏幕校色预设基础上微调机背屏幕冷暖色温 (-12..+12)。",
        "机背 LCD 仅监看 Log/HLG/Cine 还原至 Rec.709 (黑位不抬高发灰)，不影响成片与 HDMI。",
        "纯硬件 VPH 仅监看曝光辅助伪色 (紫/蓝/绿肤色/橙/黄97/红99)，支持 SD 卡 FCOLOR.TXT。",
        "录像开始自动锁定 AWB 与/或 AE，防止色温与曝光呼吸跳变；停录或切模式自动解锁。",
        "录像结束后后台将超采、滤镜、监看曲线与锁定状态记入 SD 卡 ASTRA/VMETA.TXT。",
        "将全部 16 项影像拓展、监看曲线、伪色、锁定与最小快门原子恢复为原厂默认状态。"
    };
    if (res_id >= 0x02ff0010u && res_id < 0x02ff001fu) return k_titles[res_id - 0x02ff0010u];
    if (res_id >= 0x02ff0020u && res_id < 0x02ff002fu) return k_helps[res_id - 0x02ff0020u];
    if (res_id >= 0x02ff1000u && res_id < 0x02ff1400u) {
        uint32_t g = (res_id - 0x02ff1000u) >> 6u, k = (res_id - 0x02ff1000u) & 0x3fu;
        if (k == 0u) return "已关闭 (原厂色彩)";
        return (g < g_rl_r72_grp_cnt && (k - 1u) < g_rl_r72_grps[g].look_cnt) ? g_rl_r72_grps[g].names[k - 1u] : "未加载滤镜";
    }
    if (res_id >= 0x02ff0100u && res_id < 0x02ff0500u) {
        uint32_t r = (res_id - 0x02ff0100u) >> 6u, k = (res_id - 0x02ff0100u) & 0x3fu;
        static const char *const o_osm[8] = {
            "已关闭", "FHD 全帧率超采", "4.9K 10b 100M", "4.9K 10b 150M",
            "4.9K 10b 200M", "4.9K 8b 100M", "4K 150M 高码率", "HD 10b 422 100M"
        };
        static const char *const o_awb[2] = { "已关闭 (原厂)", "已优化 (氛围-1 白色+97)" };
        static const char *const o_raw[3] = { "已关闭 (原厂)", "机械连拍 14-bit", "机械全 12-bit (高速)" };
        static const char *const o_flg[2] = { "已关闭", "开启 (写入 FLOG.CSV)" };
        static const char *const o_cal[6] = { "原厂默认", "D65 标准", "@老陈", "冷白监看", "户外高对比", "低饱和" };
        static const char *const o_tmp[7] = { "冷色 -12", "冷色 -8", "冷色 -4", "标准 0", "暖色 +4", "暖色 +8", "暖色 +12" };
        static const char *const o_mon[10] = {
            "已关闭", "S-Log3.Cine", "S-Log3", "S-Log2", "HLG -> 709",
            "Cine1 -> 709", "Cine2 -> 709", "Cine3 -> 709", "Cine4 -> 709", "ITU709(800%)"
        };
        static const char *const o_fc[2]  = { "已关闭", "开启 (曝光辅助伪色)" };
        static const char *const o_rlk[4] = { "已关闭", "仅锁定 AWB", "仅锁定 AE", "同时锁定 AWB + AE" };
        static const char *const o_vmt[2] = { "已关闭", "开启 (写入 VMETA.TXT)" };
        static const char *const o_rst[2] = { "保持当前设置", "立即恢复原厂" };
        if (r == 0u  && k < 8u)  return o_osm[k];
        if (r == 1u)             return (k < g_rl_r72_grp_cnt) ? g_rl_r72_grps[k].title : "未检测到滤镜包";
        if (r == 3u  && k < 10u) return k_rl_r72_styles[k].label;
        if (r == 4u  && k < 2u)  return o_awb[k];
        if (r == 5u  && k < 3u)  return o_raw[k];
        if (r == 6u)             return (k == 0u) ? "原厂默认" : ((k < 8u && (k - 1u) < g_rl_r40_sd_cnt) ? g_rl_r40_sd_wavs[k - 1u].label : "未加载快门音");
        if (r == 7u  && k < 2u)  return o_flg[k];
        if (r == 8u  && k < 6u)  return o_cal[k];
        if (r == 9u  && k < 7u)  return o_tmp[k];
        if (r == 10u && k < 10u) return o_mon[k];
        if (r == 11u && k < 2u)  return o_fc[k];
        if (r == 12u && k < 4u)  return o_rlk[k];
        if (r == 13u && k < 2u)  return o_vmt[k];
        if (r == 14u && k < 2u)  return o_rst[k];
    }
    return rl_r76_lookup_str(res_id);
}

#endif /* ZVE10_RAMLIVE */
#endif /* ASTRA_RAMLIVE_R64_MYMENU_STR_H */
