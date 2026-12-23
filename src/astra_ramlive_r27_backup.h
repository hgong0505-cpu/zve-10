#ifndef ASTRA_RAMLIVE_R27_BACKUP_H
#define ASTRA_RAMLIVE_R27_BACKUP_H

/*
 * astra_ramlive_r27_backup.h —— R27 五代配置备份隔离（防读错四代布局 + 严禁写盘）与 MPR 拍摄/录像探针
 *
 * 判据（这段代码证明什么）：
 *   1. 经 R25 与 R26b 真机日志交叉实证：
 *      - R25 中 appFw.so 调用 Backup_nread_multi 返回 -1（read_backup_multi_save -1/2886、
 *        read_backup_multi_mr -1/1804），五代采用纯净内置出厂默认值：Fn 菜单完整、拍摄 UI 正常、
 *        cmd=0x401b fmt=0(JPEG)/dm=0(Single)/efcs99=1、mpr_Capture 正常触发 26 次、0 次 S&Q 断言；
 *      - R26b 中 Backup_nread_multi 成功把四代错位/全零字节载入五代 2886+1804 项模型设置，
 *        导致 Fn 菜单 12 槽全空(“添加项目”)、拍摄 UI 偏移(FTP/VV2/HI+)、[SD] 剩 0 张、
 *        fmt=1(HEIF) 致四代 RTOS 在快门上游即拒放 cmd=0x202e b8=2（R26b 0x1006 修复尚未被触发），
 *        并引发 973 次 translator_string_sq_speed 与 12 次 mpr_param_builder 断言；
 *   2. 经 ELF .rel.plt 实测：
 *      - 仅 Hook appFw.so GOT[Backup_nread_multi] (0x0377acb8) 返回 -1（保留 Backup_read/nread
 *        正常读取四代镜头/硬件标定与区域配置），稳定复现纯净五代默认值；
 *      - 同时 Hook appFw.so(7) / libOb5.so(4) / libmp5.so(1) 共 12 个 Backup_write* / Backup_sync* /
 *        Backup_reset* GOT 槽位为纯内存空操作返回 0，彻底阻断五代向四代实机 Backup.bin 写入任何字节；
 *   3. 挂接零改动透传观测钩子监控 appFw->mpr::RecordStill / mpr::EnterRec 及 libmp5 内部
 *      SetEnterRecInfo / DmmMemInfo::AllocDmmMemory，实证 R26b 拍照写卡结果并精确定位录像 mpr_err [0x2]。
 */
#ifdef ZVE10_RAMLIVE

#include <stdint.h>
#include <stddef.h>
#include <dlfcn.h>

typedef int (*rl_r27_rec_still_fn_t)(const void *in_param, void *out_param);
typedef int (*rl_r27_enter_rec_fn_t)(const void *in_param);
typedef int (*rl_r27_power_on_fn_t)(const void *in_param);
typedef int (*rl_r27_power_off_fn_t)(const void *in_param);
typedef int (*rl_r27_set_enter_info_fn_t)(const void *in_param, void *rec_info);
typedef int (*rl_r27_alloc_dmm_fn_t)(void *self, int mode_id, uint32_t *out_hdl, void *buf_tbl);
typedef int (*rl_r27_get_datasize_fn_t)(uint32_t id);
typedef int (*rl_r27_backup_nread_fn_t)(uint32_t id, void *buf, uint32_t sz);

static volatile uint32_t       g_rl_r27_nread_multi_cnt  = 0u;
static volatile uint32_t       g_rl_r27_mut_noop_cnt     = 0u;
static volatile uint32_t       g_rl_r27_write_noop_cnt   = 0u;
static volatile uint32_t       g_rl_r27_rec_still_cnt    = 0u;
static volatile uint32_t       g_rl_r27_enter_rec_cnt    = 0u;
static volatile uint32_t       g_rl_r27_power_on_cnt     = 0u;
static volatile uint32_t       g_rl_r27_power_off_cnt    = 0u;
static volatile uint32_t       g_rl_r27_set_info_cnt     = 0u;
static volatile uint32_t       g_rl_r27_alloc_dmm_cnt    = 0u;

static rl_r27_rec_still_fn_t      g_rl_r27_orig_rec_still   = NULL;
static rl_r27_enter_rec_fn_t      g_rl_r27_orig_enter_rec   = NULL;
static rl_r27_power_on_fn_t       g_rl_r27_orig_power_on    = NULL;
static rl_r27_power_off_fn_t      g_rl_r27_orig_power_off   = NULL;
static rl_r27_set_enter_info_fn_t g_rl_r27_orig_set_info    = NULL;
static rl_r27_alloc_dmm_fn_t      g_rl_r27_orig_alloc_dmm   = NULL;
static rl_r27_get_datasize_fn_t   g_rl_r27_get_datasize     = NULL;
static rl_r27_backup_nread_fn_t   g_rl_r27_orig_nread       = NULL;

static inline int rl_r27_ptr_ok(uintptr_t p) { return (p >= 0x10000u && p < 0xc0000000u && (p & 3u) == 0u); }

static int rl_r27_wrap_backup_nread(uint32_t id, void *buf, uint32_t sz)
{
    int handled = 0;
    int rc = rl_h22_on_backup_nread(id, buf, sz, &handled);
    if (handled) return rc;
    return g_rl_r27_orig_nread ? g_rl_r27_orig_nread(id, buf, sz) : -1;
}

static int rl_r27_backup_nread_multi_deny(uintptr_t a0, uintptr_t a1, uintptr_t a2, uintptr_t a3)
{
    rl_h22_on_nread_multi(a0, a1, a2);
    uint32_t seq = __sync_add_and_fetch(&g_rl_r27_nread_multi_cnt, 1u);
    if (seq <= 12u) {
        logf_("RL_R27_BACKUP_NREAD_DENY #%u: a0=0x%lx a1=0x%lx a2=0x%lx a3=0x%lx -> -1 (g5 defaults + h22 delta)",
              seq, (unsigned long)a0, (unsigned long)a1, (unsigned long)a2, (unsigned long)a3);
    }
    return -1;
}

static int rl_r27_fake_datasize(uint32_t id)
{
    int ds = g_rl_r27_get_datasize ? g_rl_r27_get_datasize(id) : 0;
    return (ds > 0) ? ds : 1;
}

static int rl_r27_backup_write_noop(uintptr_t subsys, uintptr_t id, uintptr_t ptr)
{
    rl_r44_on_backup_setting_write(id, ptr);
    rl_h22_on_backup_write(subsys, id, ptr);
    int rc = rl_r27_fake_datasize((uint32_t)id);
    uint32_t seq = __sync_add_and_fetch(&g_rl_r27_write_noop_cnt, 1u);
    if (seq <= 8u) {
        logf_("RL_R27_BACKUP_WRITE_NOOP #%u: sub=0x%lx id=0x%lx ptr=0x%lx -> rc=%d (RAM-only)",
              seq, (unsigned long)subsys, (unsigned long)id, (unsigned long)ptr, rc);
    }
    return rc;
}

static int rl_r27_backup_write_vsize_noop(uintptr_t subsys, uintptr_t id, uintptr_t ptr, uint32_t vsize)
{
    rl_h22_on_backup_write(subsys, id, ptr);
    int rc = (vsize > 0u && vsize < 0x100000u) ? (int)vsize : rl_r27_fake_datasize((uint32_t)id);
    uint32_t seq = __sync_add_and_fetch(&g_rl_r27_write_noop_cnt, 1u);
    if (seq <= 8u) {
        logf_("RL_R27_BACKUP_VSIZE_NOOP #%u: sub=0x%lx id=0x%lx vsz=%u -> rc=%d (RAM-only)",
              seq, (unsigned long)subsys, (unsigned long)id, (unsigned)vsize, rc);
    }
    return rc;
}

static int rl_r27_backup_write_attr_noop(uintptr_t attr, uintptr_t subsys, uintptr_t id, uintptr_t ptr)
{
    rl_r44_on_backup_setting_write(id, ptr);
    int rc = rl_r27_fake_datasize((uint32_t)id);
    uint32_t seq = __sync_add_and_fetch(&g_rl_r27_write_noop_cnt, 1u);
    if (seq <= 8u) {
        logf_("RL_R27_BACKUP_ATTR_NOOP #%u: attr=0x%lx sub=0x%lx id=0x%lx ptr=0x%lx -> rc=%d (RAM-only)",
              seq, (unsigned long)attr, (unsigned long)subsys, (unsigned long)id, (unsigned long)ptr, rc);
    }
    return rc;
}

static int rl_r27_backup_mut_noop(uintptr_t a0, uintptr_t a1, uintptr_t a2, uintptr_t a3)
{
    uint32_t seq = __sync_add_and_fetch(&g_rl_r27_mut_noop_cnt, 1u);
    if (seq <= 8u) {
        logf_("RL_R27_BACKUP_MUT_NOOP #%u: a0=0x%lx a1=0x%lx a2=0x%lx a3=0x%lx -> 0 (RAM-only sync)",
              seq, (unsigned long)a0, (unsigned long)a1, (unsigned long)a2, (unsigned long)a3);
    }
    return 0;
}

static int rl_r27_backup_sync_all_hook(uintptr_t a0, uintptr_t a1, uintptr_t a2, uintptr_t a3)
{
    rl_h22_flush_now("sync_all");
    return rl_r27_backup_mut_noop(a0, a1, a2, a3);
}

static int rl_r27_backup_reset_hook(uintptr_t a0, uintptr_t a1, uintptr_t a2, uintptr_t a3)
{
    rl_h22_reset_all("backup_reset");
    return rl_r27_backup_mut_noop(a0, a1, a2, a3);
}

static int rl_r27_wrap_rec_still(const void *in_param, void *out_param)
{
    int rc = g_rl_r27_orig_rec_still ? g_rl_r27_orig_rec_still(in_param, out_param) : -1;
    uint32_t seq = __sync_add_and_fetch(&g_rl_r27_rec_still_cnt, 1u);
    if (seq <= 24u) {
        uint32_t cap_id = 0u, slot = 0u, out0 = 0u, out1 = 0u;
        if (rl_r27_ptr_ok((uintptr_t)in_param)) {
            const uint32_t *ip = (const uint32_t *)in_param;
            cap_id = ip[0];
            slot   = ip[1];
        }
        if (rl_r27_ptr_ok((uintptr_t)out_param)) {
            const uint32_t *op = (const uint32_t *)out_param;
            out0 = op[0];
            out1 = op[1];
        }
        logf_("RL_R27_MPR_RECSTILL #%u: in0=0x%x in1=0x%x -> rc=%d out=(0x%x,0x%x)",
              seq, cap_id, slot, rc, out0, out1);
    }
    return rc;
}

static int rl_r27_wrap_enter_rec(const void *in_param)
{
    int rc = g_rl_r27_orig_enter_rec ? g_rl_r27_orig_enter_rec(in_param) : -1;
    uint32_t seq = __sync_add_and_fetch(&g_rl_r27_enter_rec_cnt, 1u);
    if (seq <= 16u) {
        uint32_t p0 = 0u, p1 = 0u, p2 = 0u, p3 = 0u;
        if (rl_r27_ptr_ok((uintptr_t)in_param)) {
            const uint32_t *ip = (const uint32_t *)in_param;
            p0 = ip[0]; p1 = ip[1]; p2 = ip[2]; p3 = ip[3];
        }
        logf_("RL_R27_MPR_ENTERREC #%u: in=(0x%x,0x%x,0x%x,0x%x) -> rc=%d",
              seq, p0, p1, p2, p3, rc);
    }
    return rc;
}

static int rl_r27_wrap_power_on(const void *in_param)
{
    uint32_t p0 = 0u, p1 = 0u;
    if (rl_r27_ptr_ok((uintptr_t)in_param)) {
        const uint32_t *ip = (const uint32_t *)in_param;
        p0 = ip[0]; p1 = ip[1];
    }
    uint32_t seq = __sync_add_and_fetch(&g_rl_r27_power_on_cnt, 1u);
    logf_("RL_R27_MPR_POWERON #%u: enter in=(0x%x,0x%x)", seq, p0, p1);
    int rc = g_rl_r27_orig_power_on ? g_rl_r27_orig_power_on(in_param) : -1;
    logf_("RL_R27_MPR_POWERON #%u: done -> rc=%d", seq, rc);
    return rc;
}

static int rl_r27_wrap_power_off(const void *in_param)
{
    rl_h22_flush_now("poweroff");
    uint32_t p0 = 0u, p1 = 0u, p2 = 0u;
    if (rl_r27_ptr_ok((uintptr_t)in_param)) {
        const uint32_t *ip = (const uint32_t *)in_param;
        p0 = ip[0]; p1 = ip[1]; p2 = ip[2];
    }
    uint32_t seq = __sync_add_and_fetch(&g_rl_r27_power_off_cnt, 1u);
    logf_("RL_R27_MPR_POWEROFF #%u: enter in=(0x%x,0x%x,0x%x)", seq, p0, p1, p2);
    int rc = g_rl_r27_orig_power_off ? g_rl_r27_orig_power_off(in_param) : -1;
    logf_("RL_R27_MPR_POWEROFF #%u: done -> rc=%d", seq, rc);
    return rc;
}

static int rl_r27_wrap_set_enter_info(const void *in_param, void *rec_info)
{
    int rc = g_rl_r27_orig_set_info ? g_rl_r27_orig_set_info(in_param, rec_info) : -1;
    uint32_t seq = __sync_add_and_fetch(&g_rl_r27_set_info_cnt, 1u);
    if (seq <= 16u) {
        logf_("RL_R27_MP5_SET_ENTER_INFO #%u: in=%p info=%p -> rc=%d",
              seq, in_param, rec_info, rc);
    }
    return rc;
}

static int rl_r27_wrap_alloc_dmm(void *self, int mode_id, uint32_t *out_hdl, void *buf_tbl)
{
    int rc = g_rl_r27_orig_alloc_dmm ? g_rl_r27_orig_alloc_dmm(self, mode_id, out_hdl, buf_tbl) : 0;
    uint32_t seq = __sync_add_and_fetch(&g_rl_r27_alloc_dmm_cnt, 1u);
    if (seq <= 16u) {
        uint32_t h = rl_r27_ptr_ok((uintptr_t)out_hdl) ? *out_hdl : 0u;
        logf_("RL_R27_MP5_ALLOC_DMM #%u: self=%p mode_id=%d -> rc=%d out=0x%x",
              seq, self, mode_id, rc, h);
    }
    return rc;
}

static inline void rl_r27_install_backup_and_mpr(uintptr_t app_base, uintptr_t ob5_base, uintptr_t mp5_base)
{
    int app_cnt = 0, ob5_cnt = 0, mp5_cnt = 0, obs_cnt = 0;

    g_rl_r27_get_datasize = (rl_r27_get_datasize_fn_t)dlsym(RTLD_DEFAULT, "Backup_get_datasize");
    g_rl_r27_orig_nread   = (rl_r27_backup_nread_fn_t)dlsym(RTLD_DEFAULT, "Backup_nread");

    if (app_base) {
        rl_h22_init_prefs(app_base);
        hook_got_slot(app_base, 0x0377acb8u, (void *)rl_r27_backup_nread_multi_deny, "appFw GOT[Backup_nread_multi]");
        if (g_rl_r27_orig_nread) { hook_got_slot(app_base, 0x0377b2e8u, (void *)rl_r27_wrap_backup_nread, "appFw GOT[Backup_nread]"); app_cnt++; }
        hook_got_slot(app_base, 0x0377aea0u, (void *)rl_r27_backup_write_noop,       "appFw GOT[Backup_write]");
        hook_got_slot(app_base, 0x0377b468u, (void *)rl_r27_backup_write_vsize_noop, "appFw GOT[Backup_write_vsize]");
        hook_got_slot(app_base, 0x0377b4e8u, (void *)rl_r27_backup_write_attr_noop,  "appFw GOT[Backup_write_setting_attr]");
        hook_got_slot(app_base, 0x0377af84u, (void *)rl_r27_backup_sync_all_hook,    "appFw GOT[Backup_sync_all]");
        hook_got_slot(app_base, 0x0377adbcu, (void *)rl_r27_backup_mut_noop,         "appFw GOT[Backup_sync_subsystem]");
        hook_got_slot(app_base, 0x0377b384u, (void *)rl_r27_backup_reset_hook,       "appFw GOT[Backup_reset_all]");
        hook_got_slot(app_base, 0x0377ae84u, (void *)rl_r27_backup_reset_hook,       "appFw GOT[Backup_reset_subsystem]");
        app_cnt += 8;
    }

    if (ob5_base) {
        hook_got_slot(ob5_base, 0x003559d0u, (void *)rl_r27_backup_write_noop,       "libOb5 GOT[Backup_write]");
        hook_got_slot(ob5_base, 0x003550ccu, (void *)rl_r27_backup_write_vsize_noop, "libOb5 GOT[Backup_write_vsize]");
        hook_got_slot(ob5_base, 0x0035533cu, (void *)rl_r27_backup_mut_noop,         "libOb5 GOT[Backup_sync_subsystem]");
        hook_got_slot(ob5_base, 0x00354e24u, (void *)rl_r27_backup_mut_noop,         "libOb5 GOT[Backup_reset]");
        ob5_cnt += 4;
    }

    if (mp5_base) {
        hook_got_slot(mp5_base, 0x002864e8u, (void *)rl_r27_backup_write_noop,       "libmp5 GOT[Backup_write]");
        mp5_cnt++;
    }

    if (app_base && mp5_base) {
        void *s_rs = dlsym(RTLD_DEFAULT, "_ZN3mpr11RecordStillERKNS_18recordStillInParamEPNS_19recordStillOutParamE");
        void *s_er = dlsym(RTLD_DEFAULT, "_ZN3mpr8EnterRecERKNS_15enterRecInParamE");
        void *s_pn = dlsym(RTLD_DEFAULT, "_ZN3mpr7PowerOnERKNS_14powerOnInParamE");
        void *s_po = dlsym(RTLD_DEFAULT, "_ZN3mpr8PowerOffERKNS_15powerOffInParamE");
        void *s_si = dlsym(RTLD_DEFAULT, "_ZN3mpr15SetEnterRecInfoERKNS_15enterRecInParamEPNS_12MovieRecInfoE");
        void *s_ad = dlsym(RTLD_DEFAULT, "_ZN3mpr10DmmMemInfo14AllocDmmMemoryEiPjPNS0_11BufferTableE");
        g_rl_r27_orig_rec_still = s_rs ? (rl_r27_rec_still_fn_t)s_rs : (rl_r27_rec_still_fn_t)(mp5_base + 0x000e9f71u);
        g_rl_r27_orig_enter_rec = s_er ? (rl_r27_enter_rec_fn_t)s_er : (rl_r27_enter_rec_fn_t)(mp5_base + 0x000e0a09u);
        g_rl_r27_orig_power_on  = s_pn ? (rl_r27_power_on_fn_t)s_pn  : (rl_r27_power_on_fn_t)(mp5_base + 0x000c1c51u);
        g_rl_r27_orig_power_off = s_po ? (rl_r27_power_off_fn_t)s_po : (rl_r27_power_off_fn_t)(mp5_base + 0x000c1d25u);
        g_rl_r27_orig_set_info  = s_si ? (rl_r27_set_enter_info_fn_t)s_si : (rl_r27_set_enter_info_fn_t)(mp5_base + 0x000d4b1du);
        g_rl_r27_orig_alloc_dmm = s_ad ? (rl_r27_alloc_dmm_fn_t)s_ad : (rl_r27_alloc_dmm_fn_t)(mp5_base + 0x002387f9u);
        hook_got_slot(app_base, 0x0377b2ecu, (void *)rl_r27_wrap_rec_still,      "appFw GOT[mpr::RecordStill]");
        hook_got_slot(app_base, 0x0377b34cu, (void *)rl_r27_wrap_enter_rec,      "appFw GOT[mpr::EnterRec]");
        hook_got_slot(app_base, 0x0377b114u, (void *)rl_r27_wrap_power_on,       "appFw GOT[mpr::PowerOn]");
        hook_got_slot(app_base, 0x0377b19cu, (void *)rl_r27_wrap_power_off,      "appFw GOT[mpr::PowerOff]");
        hook_got_slot(mp5_base, 0x00284dfcu, (void *)rl_r27_wrap_set_enter_info, "libmp5 GOT[mpr::SetEnterRecInfo]");
        hook_got_slot(mp5_base, 0x00283224u, (void *)rl_r27_wrap_alloc_dmm,      "libmp5 GOT[mpr::AllocDmmMemory]");
        obs_cnt = 6;
    }

    /* 判据：保持与 AB 对照/r26b 完全一致的异常信号环境，不额外改写 g5 GOT/signal 槽位 */
    logf_("RL_R27_BACKUP_INIT: app=%d ob5=%d mp5=%d obs=%d (nread_multi=-1, 12x backup_mut=noop, mpr_obs=on)",
          app_cnt, ob5_cnt, mp5_cnt, obs_cnt);
}

#endif /* ZVE10_RAMLIVE */
#endif /* ASTRA_RAMLIVE_R27_BACKUP_H */
