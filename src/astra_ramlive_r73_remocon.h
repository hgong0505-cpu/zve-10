#ifndef ASTRA_RAMLIVE_R73_REMOCON_H
#define ASTRA_RAMLIVE_R73_REMOCON_H

/*
 * astra_ramlive_r73_remocon.h —— R73 释放四代 ObjRemote(0x01690472/0x016a) 与跨代 libInfraRemote 双向闭环桥接层
 *
 * 这段代码证明什么：
 *   1. 经真机 ramlive.log (lr=+0x2b9f15e / RAMLIVE_FUT_WAIT_TMO +0x2bb3794,+0x2bb437c,+0x2bb3ff0,+0x2bb396c)
 *      与 libObj.so (0x0038fcd9 / 0x0038ff0a / 0x00396790 / 0x003a1d2c / 0x003a2ae2)、
 *      appFw.so (0x02b9f0d0..0x02b9f178 / 0x02bb26f8) 双边反汇编实证：
 *      - 四代 im.elf 启动阶段创建 ObjRemote (MWF::ObjIf::GetInstance("ObjRemote",0,&obj)，[obj+0xa4] 为
 *        InfraRemoteProxy)，提前 ODL 装载 0x016a (libInfraRemote.so) 并独占注册 /dev/uipc 内核同步回调
 *        队列 0x01690472 ([proxy+0x1c])；
 *      - 五代 appFw.so 启动注册 0x01690472 触发 EBUSY 断言 (+0x2b9f15e)，使 libInfraRemote.so 发往
 *        0x01690472 的全部完成回执 (0x1067/0x1001/0x0100102e) 与手机遥控请求均落入休眠四代 libObj.so，
 *        进而引发五代 StartRemocon 3.5s 超时并主动调用 StopRemocon 拆毁 SSDP/HTTP 服务；
 *   2. 在 Stage 3 交接阶段调用四代原厂卸载函数 libObj.so+0x003a1d2c(proxy)，归还 0x01690472 内核回调槽位
 *      并通过 IM_close(0x00940022) 触发 InfraRemote_Exit 复位状态机；挂钩 appFw GOT[osal_reg_sync_msg_queue_cb]
 *      (0x0377b43c) 验证五代 0x01690472 注册 rc=0 并观测 0x016a8471<->0x01690472 双向指令流；
 *   3. 挂钩 libInfraRemote.so 的 UFW::Backup::Read/Write GOT (0x00850ec4 / 0x00851c18)，保证纯 RAM 零写 Flash。
 */

#ifdef ZVE10_RAMLIVE

#include <dlfcn.h>
#include <stddef.h>
#include <stdint.h>
#include <string.h>
#include <sys/mman.h>

typedef int      (*rl_r73_mwf_get_inst_fn_t)(const char *name, int idx, void **out_obj);
typedef int      (*rl_r73_reg_sync_cb_fn_t)(uint32_t qid, void **out_hdl, void *cb, void *arg);
typedef int      (*rl_r73_unreg_cb_fn_t)(uint32_t qid, void *hdl);
typedef int      (*rl_r73_sync_cb_fn_t)(void *msg, void *arg, uintptr_t a2, uintptr_t a3);
typedef int      (*rl_r73_ufw_bk_rd_fn_t)(uint32_t id, void *buf, int sz);
typedef uint32_t (*rl_r73_objmsg_u32_fn_t)(const void *objmsg);

static void rl_r77_clear_panel_sleeping(void);
static void rl_r77_kick_wake_refresh(const char *why);
static void rl_r70_arm_str_wake_sync(void);
static volatile uint32_t g_rl_r79_menu_ps_active;
static rl_r73_reg_sync_cb_fn_t g_rl_r73_orig_reg_sync_cb = NULL;
static rl_r73_sync_cb_fn_t     g_rl_r73_g5_0169_cb       = NULL;
static rl_r73_sync_cb_fn_t     g_rl_r73_g5_920168_cb     = NULL;
static rl_r73_ufw_bk_rd_fn_t   g_rl_r73_orig_ufw_bk_rd   = NULL;
static rl_r73_objmsg_u32_fn_t  g_rl_r73_msg_cat_fn       = NULL;
static rl_r73_objmsg_u32_fn_t  g_rl_r73_msg_id_fn        = NULL;
static uintptr_t               g_rl_r73_app_base         = 0u;
static uintptr_t               g_rl_r73_ir_hooked_base   = 0u;
static volatile int            g_rl_r73_g4_rem_released  = 0;
static volatile uint32_t       g_rl_r73_g4_upm_rel_calls = 0u;
static volatile uint32_t       g_rl_r73_016a_cmd_cnt     = 0u;
static volatile uint32_t       g_rl_r73_0169_cb_cnt      = 0u;
static volatile uint32_t       g_rl_r73_920168_cb_cnt    = 0u;
static volatile uint32_t       g_rl_r73_1052_poll_cnt    = 0u;

static inline void rl_r73_decode_objmsg(const void *msg, uint32_t *out_cat, uint32_t *out_mid)
{
    *out_cat = 0u;
    *out_mid = 0u;
    if (!rl_r60_buf_ok(msg)) return;
    const void *obj = *(const void *const *)msg;
    if (!rl_r60_buf_ok(obj)) return;
    if (g_rl_r73_msg_cat_fn) *out_cat = g_rl_r73_msg_cat_fn(obj);
    if (g_rl_r73_msg_id_fn)  *out_mid = g_rl_r73_msg_id_fn(obj);
}

static void rl_r73_release_g4_objremote(uintptr_t g4_obj_base)
{
    if (!g4_obj_base) g4_obj_base = g_libobj_base_real;
    if (!g4_obj_base || !__sync_bool_compare_and_swap(&g_rl_r73_g4_rem_released, 0, 1)) return;

    rl_r73_mwf_get_inst_fn_t get_inst =
        (rl_r73_mwf_get_inst_fn_t)dlsym(RTLD_DEFAULT, "_ZN3MWF5ObjIf11GetInstanceEPKciPPv");
    rl_r73_unreg_cb_fn_t unreg_fn =
        (rl_r73_unreg_cb_fn_t)dlsym(RTLD_DEFAULT, "osal_unreg_msg_queue_cb");
    void *pObj = NULL;
    int gi_rc = get_inst ? get_inst("ObjRemote", 0, &pObj) : -1;
    if (gi_rc != 0 || !rl_r60_buf_ok(pObj)) {
        logf_("RL_R73_G4_OBJREMOTE_REL: GetInstance rc=%d obj=%p (skip)", gi_rc, pObj);
        return;
    }
    uintptr_t pProxy = *(const volatile uintptr_t *)((uintptr_t)pObj + 0xa4u);
    if (!rl_r60_buf_ok((const void *)pProxy)) {
        logf_("RL_R73_G4_OBJREMOTE_REL: obj=%p bad_proxy=0x%lx (skip)", pObj, (unsigned long)pProxy);
        return;
    }
    uint32_t q_rcv  = *(const volatile uint32_t *)(pProxy + 0x08u);
    uint32_t q_snd  = *(const volatile uint32_t *)(pProxy + 0x0cu);
    uint32_t dyn_id = *(const volatile uint32_t *)(pProxy + 0x18u);
    void    *cb_hdl = *(void *const volatile *)(pProxy + 0x1cu);
    if (q_rcv != 0x01690472u || q_snd != 0x016a8471u) {
        logf_("RL_R73_G4_OBJREMOTE_REL: WARN q_rcv=0x%08x q_snd=0x%08x mismatch", q_rcv, q_snd);
        return;
    }

    int rc = 0, mode = 0;
    static const uint8_t exp_unreg8[8] = { 0xb0u, 0xb5u, 0x86u, 0xb0u, 0x04u, 0x46u, 0x02u, 0xafu };
    uintptr_t unreg_va = g4_obj_base + 0x003a1d2cu;
    if (cb_hdl != NULL || dyn_id != 0u) {
        if (memcmp((const void *)unreg_va, exp_unreg8, 8u) == 0) {
            mode = 1;
            rc = ((int (*)(void *))(unreg_va | 1u))((void *)pProxy);
            *(void *volatile *)(pProxy + 0x1cu) = NULL;
        } else if (cb_hdl != NULL && unreg_fn) {
            mode = 2;
            rc = unreg_fn(0x01690472u, cb_hdl);
            *(void *volatile *)(pProxy + 0x1cu) = NULL;
        }
    }
    logf_("RL_R73_G4_OBJREMOTE_REL: obj=%p proxy=0x%lx mode=%d dyn=0x%x hdl=%p -> rc=%d (after_dyn=0x%x)",
          pObj, (unsigned long)pProxy, mode, dyn_id, cb_hdl, rc,
          *(const volatile uint32_t *)(pProxy + 0x18u));
}

static void rl_r73_release_g4_upm_pwr(uintptr_t g4_obj_base)
{
    if (!g4_obj_base) g4_obj_base = g_libobj_base_real;
    if (!g4_obj_base) return;
    rl_r73_unreg_cb_fn_t unreg_fn = (rl_r73_unreg_cb_fn_t)dlsym(RTLD_DEFAULT, "osal_unreg_msg_queue_cb");
    rl_r73_mwf_get_inst_fn_t get_inst = (rl_r73_mwf_get_inst_fn_t)dlsym(RTLD_DEFAULT, "_ZN3MWF5ObjIf11GetInstanceEPKciPPv");
    if (!unreg_fn) return;
    static const uint8_t sig_wrp[8] = { 0x1du, 0x4bu, 0x4fu, 0xf0u, 0xffu, 0x32u, 0xb0u, 0xb5u };
    static const uint8_t sig_pmr[8] = { 0x20u, 0x4bu, 0x04u, 0x20u, 0xf0u, 0xb5u, 0x83u, 0xb0u };
    uint32_t hw168 = 0u, hw220 = 0u, hp168 = 0u, hc126 = 0u, hc579 = 0u;
    int rw168 = 0, rw220 = 0, rp168 = 0, rc126 = 0, rc579 = 0, rel_cnt = 0;
    if (memcmp((const void *)(g4_obj_base + 0x0040b570u), sig_wrp, 8u) == 0) {
        *(volatile int32_t *)(g4_obj_base + 0x013edf50u) = -1;
        hw168 = __atomic_exchange_n((uint32_t *)(g4_obj_base + 0x0145be10u), 0u, __ATOMIC_ACQ_REL);
        *(volatile uint32_t *)(g4_obj_base + 0x0145be0cu) = 0u;
        if (hw168 != 0u) { rw168 = unreg_fn(0x00920168u, (void *)(uintptr_t)hw168); rel_cnt++; }
        hw220 = __atomic_exchange_n((uint32_t *)(g4_obj_base + 0x0145be08u), 0u, __ATOMIC_ACQ_REL);
        if (hw220 != 0u) { rw220 = unreg_fn(0x00924220u, (void *)(uintptr_t)hw220); rel_cnt++; }
    }
    if (memcmp((const void *)(g4_obj_base + 0x0044b09cu), sig_pmr, 8u) == 0) {
        hp168 = __atomic_exchange_n((uint32_t *)(g4_obj_base + 0x0145c7f4u), 0u, __ATOMIC_ACQ_REL);
        *(volatile uint32_t *)(g4_obj_base + 0x0145c7ecu) = 0u;
        if (hp168 != 0u) { rp168 = unreg_fn(0x00920168u, (void *)(uintptr_t)hp168); rel_cnt++; }
    }
    void *pCam = NULL;
    if (get_inst && get_inst("ObjCamera", 0, &pCam) == 0 && rl_r60_buf_ok(pCam)) {
        hc126 = __atomic_exchange_n((uint32_t *)((uintptr_t)pCam + 0x1fcu), 0u, __ATOMIC_ACQ_REL);
        if (hc126 != 0u) { rc126 = unreg_fn(0x00924126u, (void *)(uintptr_t)hc126); rel_cnt++; }
        hc579 = __atomic_exchange_n((uint32_t *)((uintptr_t)pCam + 0x200u), 0u, __ATOMIC_ACQ_REL);
        if (hc579 != 0u) { rc579 = unreg_fn(0x00924579u, (void *)(uintptr_t)hc579); rel_cnt++; }
    }
    uint32_t seq = __sync_add_and_fetch(&g_rl_r73_g4_upm_rel_calls, 1u);
    if (seq == 1u || rel_cnt > 0)
        logf_("RL_R73_G4_UPM_REL #%u: rel=%d wrp=(0x%x/%d,0x%x/%d) pmr=(0x%x/%d) cam=%p(0x%x/%d,0x%x/%d)",
              seq, rel_cnt, hw168, rw168, hw220, rw220, hp168, rp168, pCam, hc126, rc126, hc579, rc579);
}

static int rl_r73_wrap_920168_cb(void *msg, void *arg, uintptr_t a2, uintptr_t a3)
{
    uint32_t m0 = 0u, m1 = 0u, m2 = 0u, m3 = 0u;
    if (rl_r60_buf_ok(msg)) {
        const uint32_t *u = (const uint32_t *)msg;
        m0 = u[0]; m1 = u[1]; m2 = u[2]; m3 = u[3];
    }
    if (m0 == 0x00920143u) {
        rl_r38_ui_close_clean();
        rl_r77_clear_panel_sleeping();
    } else if (m0 == 0x0092015au) {
        rl_r38_ui_close_clean();
        rl_r77_clear_panel_sleeping();
        __atomic_store_n(&g_rl_r79_menu_ps_active, 0u, __ATOMIC_RELEASE);
        __atomic_store_n(&g_rl_r58_touch_wake_ms, g5_msec_now() + 6000ULL, __ATOMIC_RELEASE);
        rl_r22_on_str_wake();
        g4media_reset_str_wake_state();
        rl_r78_on_str_wake();
        __atomic_store_n(&g_rl_h17_str_wake_ms, g5_msec_now(), __ATOMIC_RELEASE);
        rl_r70_arm_str_wake_sync();
    }
    uint32_t n = __sync_add_and_fetch(&g_rl_r73_920168_cb_cnt, 1u);
    if (m0 == 0x00920143u || m0 == 0x0092015au || n <= 32u)
        logf_("RL_UPM_OFF_CMD_CB #%u: cmd=0x%08x factor=0x%x type=0x%x reboot=0x%x", n, m0, m1, m2, m3);
    int rc = g_rl_r73_g5_920168_cb ? g_rl_r73_g5_920168_cb(msg, arg, a2, a3) : 0;
    if (m0 == 0x0092015au) { rl_h17_ensure_appfw_594_cb(); rl_r77_kick_wake_refresh("upm_015a_wake"); }
    return rc;
}

static int rl_r73_wrap_0169_cb(void *msg, void *arg, uintptr_t a2, uintptr_t a3)
{
    uint32_t cat = 0u, mid = 0u;
    rl_r73_decode_objmsg(msg, &cat, &mid);
    int rc = g_rl_r73_g5_0169_cb ? g_rl_r73_g5_0169_cb(msg, arg, a2, a3) : 0;
    uint32_t n = __sync_add_and_fetch(&g_rl_r73_0169_cb_cnt, 1u);
    if (n <= 48u || rc != 0)
        logf_("RL_R73_0169_CB #%u: cat=0x%x msg=0x%x -> rc=%d", n, cat, mid, rc);
    return rc;
}

static int rl_r73_hook_reg_sync_cb(uint32_t qid, void **out_hdl, void *cb, void *arg)
{
    void *use_cb = cb;
    if (qid == 0x01690472u) {
        rl_r73_release_g4_objremote(g_libobj_base_real);
        if (cb) {
            g_rl_r73_g5_0169_cb = (rl_r73_sync_cb_fn_t)cb;
            use_cb = (void *)rl_r73_wrap_0169_cb;
        }
    } else if (qid == 0x00920168u) {
        rl_r73_release_g4_upm_pwr(g_libobj_base_real);
        if (cb) {
            g_rl_r73_g5_920168_cb = (rl_r73_sync_cb_fn_t)cb;
            use_cb = (void *)rl_r73_wrap_920168_cb;
        }
    }
    int rc = g_rl_r73_orig_reg_sync_cb ? g_rl_r73_orig_reg_sync_cb(qid, out_hdl, use_cb, arg) : -1;
    if (qid == 0x01690472u || qid == 0x00920168u || rc != 0) {
        uintptr_t cb_rva = (g_rl_r73_app_base && (uintptr_t)cb > g_rl_r73_app_base)
                           ? ((uintptr_t)cb - g_rl_r73_app_base) : (uintptr_t)cb;
        logf_("RL_R73_REG_SYNC_CB: qid=0x%08x rc=%d hdl=%p cb=+0x%lx",
              qid, rc, (out_hdl && rl_r60_buf_ok(out_hdl)) ? *out_hdl : NULL, (unsigned long)cb_rva);
    }
    return rc;
}

static int rl_r73_forward_016a_sync(void *msg)
{
    uint32_t cat = 0u, mid = 0u, rcat = 0u, rmid = 0u;
    rl_r73_decode_objmsg(msg, &cat, &mid);
    if (rl_r60_buf_ok(msg) && ((const uint32_t *)msg)[-1] == 0u)
        ((uint32_t *)msg)[-1] = 0x01690472u;
    int rc = g_rl_r60_orig_sync ? g_rl_r60_orig_sync(0x016a8471u, msg) : -1;
    if (rl_r60_buf_ok(msg)) rl_r73_decode_objmsg((const void *)((const uintptr_t *)msg + 1), &rcat, &rmid);
    if (cat == 0x3a4au && mid == 0x1052u && rc == 0) {
        if (__sync_add_and_fetch(&g_rl_r73_1052_poll_cnt, 1u) > 2u) return rc;
    }
    uint32_t n = __sync_add_and_fetch(&g_rl_r73_016a_cmd_cnt, 1u);
    if (n <= 64u || rc != 0) {
        uintptr_t ir_b = g_rl_r73_ir_hooked_base;
        void *p_ir = ir_b ? *(void *const volatile *)(ir_b + 0x00855c1cu) : NULL;
        logf_("RL_R73_016A_CMD #%u: cat=0x%x msg=0x%x -> rc=%d rsp=(0x%x,0x%x) ir=%p",
              n, cat, mid, rc, rcat, rmid, p_ir);
    }
    return rc;
}

static int rl_r73_hook_ufw_bk_read(uint32_t id, void *buf, int sz)
{
    if (sz > 0) {
        int ov = rl_r60_lookup_override(id, buf, (uint32_t)sz);
        if (ov > 0) return ov;
    }
    return g_rl_r73_orig_ufw_bk_rd ? g_rl_r73_orig_ufw_bk_rd(id, buf, sz)
                                   : rl_r60_hook_backup_nread(id, buf, (sz > 0) ? (uint32_t)sz : 0u);
}

static int rl_r73_hook_ufw_bk_write(uint32_t subsys, uint32_t id, const void *ptr, int sz)
{
    (void)subsys;
    rl_r60_record_shadow_write(id, ptr, (sz > 0) ? (uint32_t)sz : 0u);
    return (sz > 0) ? sz : 1;
}

static void rl_r73_sync_infraremote_ufw_backup_gots(void)
{
    uintptr_t base = get_module_base_maps("libInfraRemote.so");
    if (!base) { g_rl_r73_ir_hooked_base = 0u; return; }
    if (g_rl_r73_ir_hooked_base == base &&
        *(const volatile uintptr_t *)(base + 0x00851c18u) == (uintptr_t)rl_r73_hook_ufw_bk_write)
        return;
    g_rl_r73_ir_hooked_base = base;
    if (!g_rl_r73_orig_ufw_bk_rd)
        g_rl_r73_orig_ufw_bk_rd = (rl_r73_ufw_bk_rd_fn_t)dlsym(RTLD_DEFAULT, "_ZN3UFW6Backup4ReadEmPvi");
    hook_got_slot(base, 0x00850ec4u, (void *)rl_r73_hook_ufw_bk_read,  "libInfraRemote GOT[UFW::Backup::Read:R73]");
    hook_got_slot(base, 0x00851c18u, (void *)rl_r73_hook_ufw_bk_write, "libInfraRemote GOT[UFW::Backup::Write:R73]");
}

static inline void rl_r73_install_remocon_bridge(uintptr_t app_base)
{
    if (!app_base) return;
    g_rl_r73_app_base         = app_base;
    g_rl_r73_orig_reg_sync_cb = (rl_r73_reg_sync_cb_fn_t)dlsym(RTLD_DEFAULT, "osal_reg_sync_msg_queue_cb");
    g_rl_r73_orig_ufw_bk_rd   = (rl_r73_ufw_bk_rd_fn_t)dlsym(RTLD_DEFAULT, "_ZN3UFW6Backup4ReadEmPvi");
    g_rl_r73_msg_cat_fn       = (rl_r73_objmsg_u32_fn_t)dlsym(RTLD_DEFAULT, "_ZNK3MWF6ObjMsg13GetCategoryIdEv");
    g_rl_r73_msg_id_fn        = (rl_r73_objmsg_u32_fn_t)dlsym(RTLD_DEFAULT, "_ZNK3MWF6ObjMsg12GetMessageIdEv");
    if (g_rl_r73_orig_reg_sync_cb)
        hook_got_slot(app_base, 0x0377b43cu, (void *)rl_r73_hook_reg_sync_cb, "appFw GOT[osal_reg_sync_msg_queue_cb:R73]");
    /* 将 StartFunctionCmd(0x3a4a,0x1000) 映射表 0x02fd489c[5] 的五代 Creators' App 模式 4 归一化为四代 InfraRemoteIP 模式 1 */
    uintptr_t fm_va = app_base + 0x02fd489cu + 5u, fm_pg = fm_va & ~(uintptr_t)4095u;
    int fm_patched = 0;
    if (*(const volatile uint8_t *)fm_va == 4u && mprotect((void *)fm_pg, 4096u, PROT_READ | PROT_WRITE | PROT_EXEC) == 0) {
        *(volatile uint8_t *)fm_va = 1u;
        (void)mprotect((void *)fm_pg, 4096u, PROT_READ | PROT_EXEC);
        fm_patched = 1;
    }
    rl_r73_sync_infraremote_ufw_backup_gots();
    logf_("RL_R73_REMOCON_INIT: reg_sync=%p msg_cat=%p msg_id=%p g4_rel=%d fm5_clamp=%d",
          (void *)g_rl_r73_orig_reg_sync_cb, (void *)g_rl_r73_msg_cat_fn,
          (void *)g_rl_r73_msg_id_fn, g_rl_r73_g4_rem_released, fm_patched);
}

#endif /* ZVE10_RAMLIVE */
#endif /* ASTRA_RAMLIVE_R73_REMOCON_H */
