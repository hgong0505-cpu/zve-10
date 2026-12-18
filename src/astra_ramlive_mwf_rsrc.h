#ifndef ASTRA_RAMLIVE_MWF_RSRC_H
#define ASTRA_RAMLIVE_MWF_RSRC_H

/* 在纯内存态下通过四代 libMWF.so 精确释放冲突 RsrcAcsr，并同步 EE 启动/切模式状态 */

#ifdef ZVE10_RAMLIVE

#include <stdint.h>
#include <stdbool.h>
#include <stddef.h>
#include <string.h>
#include <dlfcn.h>

typedef uint32_t (*rl_defrsrc_cnt_fn_t)(uint32_t acsr_id);
typedef int      (*rl_defrsrc_id_fn_t)(uint32_t acsr_id, uint32_t idx, uint16_t *mgr_id, uint16_t *need_num);
typedef int      (*rl_mwf_lock_fn_t)(bool is_write, uint32_t timeout_ms);
typedef void     (*rl_mwf_unlock_fn_t)(void);
typedef void *   (*rl_mwf_get_mgr_fn_t)(uint32_t mgr_id);
typedef void *   (*rl_mwf_ref_acsr_list_fn_t)(void);
typedef int      (*rl_mwf_list_num_fn_t)(const void *list);
typedef void *   (*rl_mwf_list_get_fn_t)(void *list, int idx);
typedef int      (*rl_mwf_mgr_unum_fn_t)(void *mgr);
typedef void *   (*rl_mwf_mgr_umsg_fn_t)(void *mgr, uint32_t idx);
typedef void     (*rl_mwf_lib_get_msg_fn_t)(void *obj_msg, uint32_t *out_u32_0, void **out_ptr_1,
                                            void **out_ptr_2, uint32_t *out_u32_3, uint32_t *out_u32_4);
typedef int      (*rl_mwf_force_rel_fn_t)(void *acsr);

typedef struct {
    int                       inited;
    int                       ready;
    rl_defrsrc_cnt_fn_t       get_mgr_cnt;
    rl_defrsrc_id_fn_t        get_mgr_id;
    rl_mwf_lock_fn_t          lock_global;
    rl_mwf_unlock_fn_t        unlock_global;
    rl_mwf_get_mgr_fn_t       get_rsrc_mgr;
    rl_mwf_ref_acsr_list_fn_t ref_acsr_list;
    rl_mwf_list_num_fn_t      list_num;
    rl_mwf_list_get_fn_t      list_get;
    rl_mwf_mgr_unum_fn_t      mgr_user_num;
    rl_mwf_mgr_umsg_fn_t      mgr_user_msg;
    rl_mwf_lib_get_msg_fn_t   lib_get_msg;
    rl_mwf_force_rel_fn_t     force_release;
} rl_mwf_api_t;

static rl_mwf_api_t g_rl_mwf_api;
static void *g_rl_g5_acsr_ptrs[32];
static volatile uint32_t g_rl_g5_acsr_cnt = 0u;
static volatile uint32_t g_rl_mwf_diag_cnt = 0u;

static inline void *rl_mwf_sym(void *h_mwf, void *h_sys, const char *name)
{
    void *p = h_mwf ? dlsym(h_mwf, name) : NULL;
    if (!p && h_sys) p = dlsym(h_sys, name);
    if (!p) p = dlsym(RTLD_DEFAULT, name);
    return p;
}

static inline int rl_mwf_ensure_api(void)
{
    if (__atomic_load_n(&g_rl_mwf_api.inited, __ATOMIC_ACQUIRE)) {
        return g_rl_mwf_api.ready;
    }
    void *h_mwf = dlopen("libMWF.so", RTLD_NOLOAD | RTLD_LAZY);
    void *h_sys = dlopen("libSysDef.so", RTLD_NOLOAD | RTLD_LAZY);
    g_rl_mwf_api.get_mgr_cnt   = (rl_defrsrc_cnt_fn_t)rl_mwf_sym(h_mwf, h_sys, "_ZN7DefRsrc15GetRsrcMgrCountENS_8AcsrId_tE");
    g_rl_mwf_api.get_mgr_id    = (rl_defrsrc_id_fn_t)rl_mwf_sym(h_mwf, h_sys, "_ZN7DefRsrc12GetRsrcMgrIdENS_8AcsrId_tEjPtS1_");
    g_rl_mwf_api.lock_global   = (rl_mwf_lock_fn_t)rl_mwf_sym(h_mwf, h_sys, "_ZN3MWF12RsrcRelation10LockGlobalEbj");
    g_rl_mwf_api.unlock_global = (rl_mwf_unlock_fn_t)rl_mwf_sym(h_mwf, h_sys, "_ZN3MWF12RsrcRelation12UnlockGlobalEv");
    g_rl_mwf_api.get_rsrc_mgr  = (rl_mwf_get_mgr_fn_t)rl_mwf_sym(h_mwf, h_sys, "_ZN3MWF12RsrcRelation10GetRsrcMgrEN7DefRsrc7MgrId_tE");
    g_rl_mwf_api.ref_acsr_list = (rl_mwf_ref_acsr_list_fn_t)rl_mwf_sym(h_mwf, h_sys, "_ZN3MWF12RsrcRelation15RefRsrcAcsrListEv");
    g_rl_mwf_api.list_num      = (rl_mwf_list_num_fn_t)rl_mwf_sym(h_mwf, h_sys, "_ZNK3MWF10ObjMsgList9GetMsgNumEv");
    g_rl_mwf_api.list_get      = (rl_mwf_list_get_fn_t)rl_mwf_sym(h_mwf, h_sys, "_ZN3MWF10ObjMsgList6GetMsgEi");
    g_rl_mwf_api.mgr_user_num  = (rl_mwf_mgr_unum_fn_t)rl_mwf_sym(h_mwf, h_sys, "_ZN3MWF7RsrcMgr19GetMsgNumOfUserListEv");
    g_rl_mwf_api.mgr_user_msg  = (rl_mwf_mgr_umsg_fn_t)rl_mwf_sym(h_mwf, h_sys, "_ZN3MWF7RsrcMgr18GetMsgFromUserListEj");
    g_rl_mwf_api.lib_get_msg   = (rl_mwf_lib_get_msg_fn_t)rl_mwf_sym(h_mwf, h_sys, "_ZN3MWF7RsrcMgr12LibGetMgrMsgENS_6ObjMsgEPjPPvS4_S2_S2_");
    g_rl_mwf_api.force_release = (rl_mwf_force_rel_fn_t)rl_mwf_sym(h_mwf, h_sys, "_ZN3MWF8RsrcAcsr12ForceReleaseEv");

    int ok = (g_rl_mwf_api.get_mgr_cnt && g_rl_mwf_api.get_mgr_id && g_rl_mwf_api.lock_global &&
              g_rl_mwf_api.unlock_global && g_rl_mwf_api.get_rsrc_mgr && g_rl_mwf_api.ref_acsr_list &&
              g_rl_mwf_api.list_num && g_rl_mwf_api.list_get && g_rl_mwf_api.mgr_user_num &&
              g_rl_mwf_api.mgr_user_msg && g_rl_mwf_api.lib_get_msg && g_rl_mwf_api.force_release);
    g_rl_mwf_api.ready = ok;
    __atomic_store_n(&g_rl_mwf_api.inited, 1, __ATOMIC_RELEASE);
    logf_("RL_MWF_API_INIT: ready=%d h_mwf=%p h_sys=%p cnt=%p lock=%p frel=%p",
          ok, h_mwf, h_sys, (void *)g_rl_mwf_api.get_mgr_cnt,
          (void *)g_rl_mwf_api.lock_global, (void *)g_rl_mwf_api.force_release);
    return ok;
}

static inline void rl_mwf_register_g5_acsr(void *acsr)
{
    if (!acsr) return;
    uint32_t n = __atomic_load_n(&g_rl_g5_acsr_cnt, __ATOMIC_ACQUIRE);
    for (uint32_t i = 0u; i < n && i < 32u; i++) {
        if (g_rl_g5_acsr_ptrs[i] == acsr) return;
    }
    if (n < 32u) {
        g_rl_g5_acsr_ptrs[n] = acsr;
        __atomic_store_n(&g_rl_g5_acsr_cnt, n + 1u, __ATOMIC_RELEASE);
    }
}

static inline int rl_mwf_is_g5_acsr(void *cand)
{
    uint32_t n = __atomic_load_n(&g_rl_g5_acsr_cnt, __ATOMIC_ACQUIRE);
    for (uint32_t i = 0u; i < n && i < 32u; i++) {
        if (g_rl_g5_acsr_ptrs[i] == cand) return 1;
    }
    return 0;
}

/* 必须在已持 LockGlobal 时调用：核验 cand 属于进程内合法注册的 MWF::RsrcAcsr 实例 */
static inline int rl_mwf_is_registered_acsr_locked(void *cand)
{
    if (!cand || (uintptr_t)cand < 0x10000u || ((uintptr_t)cand & 3u) != 0u) return 0;
    void *lst = g_rl_mwf_api.ref_acsr_list();
    if (!lst) return 0;
    int n = g_rl_mwf_api.list_num(lst);
    if (n <= 0 || n > 1024) return 0;
    for (int i = 0; i < n; i++) {
        void *msg = g_rl_mwf_api.list_get(lst, i);
        if (!msg) continue;
        uint32_t aid = 0u;
        void *ptr = NULL;
        g_rl_mwf_api.lib_get_msg(msg, &aid, &ptr, NULL, NULL, NULL);
        if (ptr == cand) return 1;
    }
    return 0;
}

/* 在五代调用原生 Acquire 前，精确扫描 req_acsr_id 所需 RsrcMgr 的四代遗留占用者并安全 ForceRelease */
static inline int rl_mwf_release_conflicts(void *req_acsr, uint32_t req_acsr_id)
{
    if (!req_acsr || !rl_mwf_ensure_api()) return 0;
    uint32_t mgr_cnt = g_rl_mwf_api.get_mgr_cnt(req_acsr_id);
    if (mgr_cnt == 0u || mgr_cnt > 128u) return 0;

    void *to_rel[16];
    uint32_t to_rel_aid[16];
    int rel_cnt = 0;

    if (g_rl_mwf_api.lock_global(false, 500u) != 0) {
        logf_("RL_MWF_WARN: LockGlobal(read,500ms) 超时，跳过 req_acsr=%u 冲突扫描", req_acsr_id);
        return 0;
    }
    for (uint32_t i = 0u; i < mgr_cnt; i++) {
        uint16_t mgr_id = 0u, need_num = 0u;
        g_rl_mwf_api.get_mgr_id(req_acsr_id, i, &mgr_id, &need_num);
        void *mgr = g_rl_mwf_api.get_rsrc_mgr((uint32_t)mgr_id);
        if (!mgr) continue;
        int unum = g_rl_mwf_api.mgr_user_num(mgr);
        if (unum <= 0 || unum > 32) continue;
        for (int j = 0; j < unum; j++) {
            void *msg = g_rl_mwf_api.mgr_user_msg(mgr, (uint32_t)j);
            if (!msg) continue;
            uint32_t rnum = 0u, uid = 0u, haid = 0u;
            void *holder = NULL;
            g_rl_mwf_api.lib_get_msg(msg, &rnum, &holder, NULL, &uid, &haid);
            uint32_t dseq = __sync_add_and_fetch(&g_rl_mwf_diag_cnt, 1u);
            int is_g5 = (holder == req_acsr || rl_mwf_is_g5_acsr(holder));
            int reg_ok = (!is_g5 && holder) ? rl_mwf_is_registered_acsr_locked(holder) : 0;
            if (dseq <= 60u) {
                logf_("RL_MWF_HOLDER #%u: req=%u(%p) mgr=%u(need=%u) holder=%p aid=%u rnum=%u g5=%d reg=%d",
                      dseq, req_acsr_id, req_acsr, (unsigned)mgr_id, (unsigned)need_num,
                      holder, haid, rnum, is_g5, reg_ok);
            }
            if (!is_g5 && reg_ok && rel_cnt < 16) {
                int dup = 0;
                for (int k = 0; k < rel_cnt; k++) {
                    if (to_rel[k] == holder) { dup = 1; break; }
                }
                if (!dup) {
                    to_rel[rel_cnt] = holder;
                    to_rel_aid[rel_cnt] = haid;
                    rel_cnt++;
                }
            }
        }
    }
    g_rl_mwf_api.unlock_global();

    for (int k = 0; k < rel_cnt; k++) {
        int frc = g_rl_mwf_api.force_release(to_rel[k]);
        logf_("RL_MWF_FORCE_REL: req=%u -> holder=%p(aid=%u) rc=0x%x",
              req_acsr_id, to_rel[k], to_rel_aid[k], (unsigned)frc);
    }
    return rel_cnt;
}

/* ========================================================================= */
/* EE 启动序列与原生按键闸门状态位观测                                        */
/* ========================================================================= */
typedef void (*rl_seq_void_fn_t)(void *self);
static rl_seq_void_fn_t  g_rl_orig_seq_start_ee   = NULL;
static rl_seq_void_fn_t  g_rl_orig_seq_mode_trans = NULL;
static volatile uint32_t g_rl_start_ee_cnt        = 0u;
static volatile uint32_t g_rl_mode_trans_cnt      = 0u;

static void rl_hook_seq_start_ee(void *self)
{
    uint32_t seq = __sync_add_and_fetch(&g_rl_start_ee_cnt, 1u);
    uint32_t mode = self ? *(const uint32_t *)((const uint8_t *)self + 0x100u) : 0xffffffffu;
    if (mode == 2u || mode == 3u) {
        __atomic_store_n(&g_rl_r39_sys_mode, mode, __ATOMIC_RELEASE);
        rl_r38_sync_hw_for_sys_mode(mode);
    }
    if (seq <= 40u) {
        uint32_t f_fc  = self ? *(const uint32_t *)((const uint8_t *)self + 0xfcu)  : 0xffffffffu;
        uint32_t opt   = self ? *(const uint32_t *)((const uint8_t *)self + 0x104u) : 0xffffffffu;
        logf_("RL_SEQ_START_EE #%u: self=%p f_fc=0x%x mode(2=STILL,3=MOV)=%u opt=%u",
              seq, self, f_fc, mode, opt);
    }
    if (g_rl_orig_seq_start_ee) g_rl_orig_seq_start_ee(self);
}

static void rl_hook_seq_mode_trans(void *self)
{
    uint32_t seq = __sync_add_and_fetch(&g_rl_mode_trans_cnt, 1u);
    uint64_t t0 = g5_msec_now();
    if (seq <= 30u) logf_("RL_SEQ_MODE_TRANS #%u: self=%p", seq, self);
    rl_r22_on_mode_trans_enter();
    if (g_rl_orig_seq_mode_trans) g_rl_orig_seq_mode_trans(self);
    if (seq <= 30u) logf_("RL_SEQ_MODE_TRANS_DONE #%u: self=%p dt=%llums", seq, self, (unsigned long long)(g5_msec_now() - t0));
    rl_r22_on_mode_trans_done(self, seq);
}

typedef void  (*rl_img_init_fn_t)(void);
typedef void *(*rl_img_entry_fn_t)(void *);
static rl_img_init_fn_t  g_rl_orig_img_init  = NULL;
static rl_img_entry_fn_t g_rl_orig_img_entry = NULL;
static int ramlive_retire_g4_camliro_20002(void);

static void rl_hook_img_init(void)
{
    logf_("RL_IMG_INIT: entering 0x02b4cb84, retiring Gen4 CAMUSER_CAMLIRO_RCV_THREAD...");
    (void)ramlive_retire_g4_camliro_20002();
    if (g_rl_orig_img_init) g_rl_orig_img_init();
    logf_("RL_IMG_INIT: 0x02b4cb84 returned (Gen5 0x00020002 receiver active)");
}

static void *rl_hook_img_entry(void *arg)
{
    logf_("RL_IMG_ENTRY: Gen5 0x00020002 receiver STARTED tid=%ld", (long)syscall(SYS_gettid));
    return g_rl_orig_img_entry ? g_rl_orig_img_entry(arg) : NULL;
}

static inline void rl_ee_obs_install_appfw(uintptr_t app_base)
{
    if (!app_base) return;
    /* appFw:sequence_start_ee(+0x2ae8eb4)/mode_trans(+0x2a967c4)/img_init(+0x2b4cb84)/img_entry(+0x2b5e9c8) */
    static const unsigned char exp_start_ee[8] = { 0x90u, 0xb5u, 0x89u, 0xb0u, 0x00u, 0xafu, 0x04u, 0x46u };
    static const unsigned char exp_mode_tr[8]  = { 0x2du, 0xe9u, 0xf0u, 0x43u, 0xebu, 0xb0u, 0x04u, 0xafu };
    static const unsigned char exp_img_ini[8]  = { 0x2du, 0xe9u, 0xf0u, 0x41u, 0x82u, 0xb0u, 0x00u, 0xafu };
    static const unsigned char exp_img_ent[8]  = { 0x2du, 0xe9u, 0xf0u, 0x4fu, 0x9fu, 0xb0u, 0x00u, 0xafu };
    if (memcmp((const void *)(app_base + 0x02ae8eb4u), exp_start_ee, 8) == 0) {
        g_rl_orig_seq_start_ee = (rl_seq_void_fn_t)make_thumb_trampoline_8(
            app_base + 0x02ae8eb4u, (void *)rl_hook_seq_start_ee, "appFw:sequence_start_ee");
    }
    if (memcmp((const void *)(app_base + 0x02a967c4u), exp_mode_tr, 8) == 0) {
        g_rl_orig_seq_mode_trans = (rl_seq_void_fn_t)make_thumb_trampoline_8(
            app_base + 0x02a967c4u, (void *)rl_hook_seq_mode_trans, "appFw:sequence_mode_transition");
    }
    if (memcmp((const void *)(app_base + 0x02b4cb84u), exp_img_ini, 8) == 0) {
        g_rl_orig_img_init = (rl_img_init_fn_t)make_thumb_trampoline_8(
            app_base + 0x02b4cb84u, (void *)rl_hook_img_init, "appFw:img_init");
    }
    if (memcmp((const void *)(app_base + 0x02b5e9c8u), exp_img_ent, 8) == 0) {
        g_rl_orig_img_entry = (rl_img_entry_fn_t)make_thumb_trampoline_8(
            app_base + 0x02b5e9c8u, (void *)rl_hook_img_entry, "appFw:img_entry");
    }
    logf_("RL_EE_OBS_INIT: start_ee=%p mode_trans=%p img_init=%p img_entry=%p",
          (void *)g_rl_orig_seq_start_ee, (void *)g_rl_orig_seq_mode_trans,
          (void *)g_rl_orig_img_init, (void *)g_rl_orig_img_entry);
}

static inline void rl_inhibit_diag_log(uintptr_t app_base, uint32_t cnt, uint32_t orig_type,
                                       uint32_t orig_ev, uint32_t suppressed_to)
{
    if (!app_base || cnt > 24u) return;
    uint32_t ee_en = *(const volatile uint32_t *)(app_base + 0x0742bd9cu);
    uint32_t s6a   = *(const volatile uint32_t *)(app_base + 0x07432a08u);
    uint32_t s6b   = *(const volatile uint32_t *)(app_base + 0x07432a18u);
    uint8_t  s11   = *(const volatile uint8_t  *)(app_base + 0x07483678u);
    uint32_t priv  = *(const volatile uint32_t *)(app_base + 0x0749452cu);
    uint32_t fwupd = *(const volatile uint32_t *)(app_base + 0x074944e8u);
    uint32_t ujk   = *(const volatile uint32_t *)(app_base + 0x074944c8u);
    logf_("RL_INHIBIT_DIAG[#%u]: t=%u ev=0x%08x->0x%08x ee_en=%u S6=(%u,%u) S11=%u priv=%u fwupd=%u ujk=%u",
          cnt, orig_type, orig_ev, suppressed_to, ee_en, s6a, s6b, (unsigned)s11, priv, fwupd, ujk);
}

#endif /* ZVE10_RAMLIVE */
#endif /* ASTRA_RAMLIVE_MWF_RSRC_H */
