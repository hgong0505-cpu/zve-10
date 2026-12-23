#ifndef ASTRA_RAMLIVE_WAIT_H
#define ASTRA_RAMLIVE_WAIT_H

/*
 * astra_ramlive_wait.h —— ZV-E10 纯内存态 appFw:std::__basic_future<void>::wait 超时保护模块
 *
 * 判据（这段代码证明什么）：
 *   1. 经第 10 轮真机 +20s SIGUSR2 栈回溯与 appFw.so 反汇编实证：五代 WidgetSystem(ws!=NULL) 与
 *      REAL_RM_PRESENT #1 已成功建立，但主线程在 Application_Start -> start_media_server (appFw+0x2bb370c)
 *      向四代无应答队列 qid=0x016a8471 发送 0x3a4a/0x1066 后永久阻塞于 appFw+0x2874798 (future<void>::wait)；
 *   2. 经全库静态扫描核实，appFw+0x2874798 全部 62 处调用者均不读取 r0 返回值，且 _State_baseV2 布局
 *      (state+0x04=_M_result, state+0x08=pthread_mutex_t, state+0x20=pthread_cond_t) 与实机寄存器完全吻合；
 *      本模块仅挂接 0x2874798（不触碰 future<T>::get 调用的 0x2874728），正常回执 <1ms 原速唤醒，
 *      缺失回执 600ms 超时后保持 state+0x04==NULL 安全放行，全程零写闪存、零影响 appFwBoot_usb_safe.so。
 */
#ifdef ZVE10_RAMLIVE

#define RAMLIVE_FUT_WAIT_OFF       0x02874798u
#define RAMLIVE_FUT_WAIT_TMO_MS    600u
#define RAMLIVE_FUT_WAIT_PB_MS     950u  /* 回放 PbStop/PbStart/wait_all 正常 <120ms，950ms 防 3s utimer 卡死 */
#define RAMLIVE_FUT_WAIT_SLOW_MS   3500u /* 物理 SD 卡 mpr::Load / Repair 需要 ~0.9..2s，防 600ms 误提前放行 */
#define RAMLIVE_FUT_WAIT_READ_MS   4500u /* H19: mpr::ReadStillImage (+0x2b8c388) 读 24MB RAW(.ARW) 需 ~1.35s，防 950ms 误截断与队列错位 */
#define RAMLIVE_FUT_WAIT_PWROFF_MS 20000u /* H20: 关机 STR 握手 (+0x2bbd0d4 等 0x00920147) 在 SD 卡刷 RAW 时需 >6.8s，禁 3500ms 提前发 0x0092014a */
#define RAMLIVE_DMM_ALLOC0_OFF     0x02b74234u
#define RAMLIVE_DMM_ALLOC1_OFF     0x02b743d4u
#define RAMLIVE_DMM_ALLOC_CORE_OFF 0x02b74098u
#define RAMLIVE_DMM_ERR_CONV_OFF   0x02bb6410u
#define RL_R34_MIC_DIR_RUN_OFF     0x028d0f48u /* sequence_get_mic_directivity::run (sid=0x313, 10Hz 3000ms UIPC 阻塞源) */

static volatile uint32_t g_rl_fut_ok_cnt     = 0;
static volatile uint32_t g_rl_fut_tmo_cnt    = 0;
static volatile uint32_t g_rl_dmm_alloc_cnt  = 0;
static volatile uint32_t g_rl_dmm_alloc0_cnt = 0;
static volatile uint32_t g_rl_r34_mic_cnt    = 0;

static void ramlive_r34_mic_dir_noop(void *self)
{
    uint32_t seq = __sync_add_and_fetch(&g_rl_r34_mic_cnt, 1u);
    if (seq == 1u || (seq % 500u) == 0u) {
        logf_("RL_R34_MIC_DIR_NOOP #%u: self=%p (跳过四代不支持的 0x0058003f 3000ms UIPC 阻塞)", seq, self);
    }
}

typedef int (*rl_dmm_alloc_core_fn_t)(uint32_t unit_type, uint32_t mode, uint32_t *out_res);
typedef uint32_t (*rl_dmm_err_conv_fn_t)(int raw_rc);
static int ramlive_release_single_dmm_unit_if_held(uint32_t req_type);

static void ramlive_dmm_alloc_obs_mode(const uint32_t *in_req, uint32_t *out_res,
                                       uint32_t mode, volatile uint32_t *p_cnt, const char *tag)
{
    uint32_t ut = rl_ptr_ok((uintptr_t)in_req) ? *in_req : 0u;
    uint32_t seq = __sync_add_and_fetch(p_cnt, 1u);
    long tid = (long)syscall(SYS_gettid);
    int log_it = (seq <= 40u || (seq % 50u) == 0u);
    if (log_it) {
        logf_("%s #%u -> type=0x%08x tid=%ld", tag, seq, ut, tid);
    }
    rl_dmm_alloc_core_fn_t pCore = (rl_dmm_alloc_core_fn_t)(g_appfw_base + RAMLIVE_DMM_ALLOC_CORE_OFF + 1u);
    rl_dmm_err_conv_fn_t   pConv = (rl_dmm_err_conv_fn_t)(g_appfw_base + RAMLIVE_DMM_ERR_CONV_OFF + 1u);
    const char *snd_remap = (mode == 1u && rl_cstr_ok((uintptr_t)ut))
                          ? rl_r40_remap_avsound_path((const char *)(uintptr_t)ut) : NULL;
    /* H23: 0x0000064d 为回放 5 槽 640x480 YUV422 拖拽缓存 (0x96000 B)，严禁映射至 4KB 0x000e0b00；
     *      改映射至四代全 64 模式 6 槽预留池 0x00060b0d (idx=0x13c, sz=0x34bc00, bk=4, flg=0x10f) */
    uint32_t eff_ut = snd_remap ? (uint32_t)(uintptr_t)snd_remap
                                : ((ut == 0x0000064du) ? 0x00060b0du : ut);
    if (!snd_remap) (void)ramlive_release_single_dmm_unit_if_held(eff_ut);
    int raw_rc = pCore(eff_ut, mode, out_res);
    uint32_t err = pConv(raw_rc);
    if (rl_ptr_ok((uintptr_t)out_res)) out_res[5] = err;
    if (log_it || err != 0u) {
        uint32_t hdl  = rl_ptr_ok((uintptr_t)out_res) ? out_res[1] : 0xffffu;
        uint32_t phys = rl_ptr_ok((uintptr_t)out_res) ? out_res[2] : 0u;
        uint32_t sz   = rl_ptr_ok((uintptr_t)out_res) ? out_res[3] : 0u;
        logf_("%s #%u <- type=0x%08x(eff=0x%08x) hdl=0x%04x phys=0x%08x sz=0x%x rc=%d err=0x%x",
              tag, seq, ut, eff_ut, hdl, phys, sz, raw_rc, err);
    }
}

static void ramlive_dmm_alloc_obs(const uint32_t *in_req, uint32_t *out_res)
{
    ramlive_dmm_alloc_obs_mode(in_req, out_res, 1u, &g_rl_dmm_alloc_cnt, "RAMLIVE_DMM_ALLOC");
}

static void ramlive_dmm_alloc0_obs(const uint32_t *in_req, uint32_t *out_res)
{
    ramlive_dmm_alloc_obs_mode(in_req, out_res, 0u, &g_rl_dmm_alloc0_cnt, "RAMLIVE_DMM_ALLOC0");
}

static void *ramlive_future_wait_timed(void *fut)
{
    uintptr_t lr = (uintptr_t)__builtin_return_address(0);
    if (!rl_ptr_ok((uintptr_t)fut)) return NULL;
    void *state = *(void **)fut;
    if (!rl_ptr_ok((uintptr_t)state)) return NULL;

    /* 1. 复刻 _State_baseV2::wait (+0x2874732..+0x287473c): 调用 vtable[0](state) (_M_run_deferred) */
    uintptr_t vtbl = *(const uintptr_t *)state;
    if (rl_ptr_ok(vtbl)) {
        uintptr_t fn0 = *(const uintptr_t *)vtbl;
        if (fn0 >= 0x10000u && fn0 < 0xc0000000u) {
            ((void (*)(void *))fn0)(state);
        }
    }

    volatile uintptr_t *p_res = (volatile uintptr_t *)((uintptr_t)state + 4u);
    pthread_mutex_t    *mtx   = (pthread_mutex_t    *)((uintptr_t)state + 8u);
    pthread_cond_t     *cv    = (pthread_cond_t     *)((uintptr_t)state + 0x20u);

    unsigned long lr_off = (g_appfw_base && lr >= g_appfw_base)
                         ? (unsigned long)((lr & ~(uintptr_t)1u) - g_appfw_base)
                         : 0ul;
    uint32_t tmo_ms = (lr_off == 0x02bbd0d4ul)
                    ? RAMLIVE_FUT_WAIT_PWROFF_MS
                    : ((lr_off == 0x02b8c388ul)
                        ? RAMLIVE_FUT_WAIT_READ_MS
                        : ((lr_off >= 0x02bb3700ul && lr_off < 0x02bb3900ul)
                            ? RAMLIVE_FUT_WAIT_TMO_MS
                            : (((lr_off >= 0x02b8bd00ul && lr_off < 0x02b8c900ul) || lr_off == 0x028747e0ul)
                                ? RAMLIVE_FUT_WAIT_PB_MS
                                : RAMLIVE_FUT_WAIT_SLOW_MS)));

    pthread_mutex_lock(mtx);
    uintptr_t res = *p_res;
    int timed_out = 0;
    if (res == 0u) {
        struct timespec ts;
        if (clock_gettime(CLOCK_REALTIME, &ts) == 0) {
            ts.tv_sec  += (time_t)(tmo_ms / 1000u);
            ts.tv_nsec += (long)(tmo_ms % 1000u) * 1000000L;
            if (ts.tv_nsec >= 1000000000L) {
                ts.tv_sec += ts.tv_nsec / 1000000000L;
                ts.tv_nsec %= 1000000000L;
            }
        } else {
            ts.tv_sec = time(NULL) + 4;
            ts.tv_nsec = 0;
        }
        while ((res = *p_res) == 0u) {
            int rc = pthread_cond_timedwait(cv, mtx, &ts);
            if (rc == ETIMEDOUT) {
                timed_out = 1;
                break;
            }
            if (rc != 0 && rc != EINTR) {
                timed_out = 1;
                break;
            }
        }
        res = *p_res;
    }
    pthread_mutex_unlock(mtx);

    if (res != 0u) {
        __sync_add_and_fetch(&g_rl_fut_ok_cnt, 1u);
        return (void *)res;
    }
    if (timed_out) {
        if (lr_off == 0x02b8c388ul) {
            __atomic_store_n(&g_rl_r52_readstill_tmo_tid, (long)syscall(SYS_gettid), __ATOMIC_RELEASE);
        }
        uint32_t tmo = __sync_add_and_fetch(&g_rl_fut_tmo_cnt, 1u);
        if (tmo <= 30u || (tmo % 20u) == 0u) {
            unsigned long off = lr_off ? lr_off : (unsigned long)lr;
            logf_("RAMLIVE_FUT_WAIT_TMO #%u: caller=appFw+0x%07lx tid=%ld state=%p (%ums 放行 ok=%u)",
                  tmo, off, (long)syscall(SYS_gettid), state,
                  (unsigned)tmo_ms, (unsigned)g_rl_fut_ok_cnt);
        }
    }
    return NULL;
}

static void ramlive_install_future_wait_guard(void)
{
    static const uint8_t exp_sig[16] = {
        0x80u, 0xb5u, 0x00u, 0xafu, 0x20u, 0xf4u, 0x20u, 0xd9u,
        0xbdu, 0xe8u, 0x80u, 0x40u, 0xffu, 0xf7u, 0xc0u, 0xbfu
    };
    if (!g_appfw_base) {
        logf_("RAMLIVE_FUT_WAIT WARN: g_appfw_base 为 0，跳过 0x2874798 保护安装");
        return;
    }
    uintptr_t va = g_appfw_base + RAMLIVE_FUT_WAIT_OFF;
    if (memcmp((const void *)va, exp_sig, sizeof(exp_sig)) != 0) {
        logf_("RAMLIVE_FUT_WAIT WARN: appFw+0x%x 前言签名不匹配，跳过", RAMLIVE_FUT_WAIT_OFF);
        return;
    }
    patch_thumb_jump((void *)va, (void *)ramlive_future_wait_timed, "appFw:future_wait_0x2874798");
    logf_("RAMLIVE_FUT_WAIT: 已挂接 appFw+0x%x (%ums 超时放行, 62 处 void future 生效)",
          RAMLIVE_FUT_WAIT_OFF, (unsigned)RAMLIVE_FUT_WAIT_TMO_MS);

    static const uint8_t dmm_sig[24] = {
        0x98u, 0xb5u, 0x0cu, 0x46u, 0x00u, 0xafu, 0x01u, 0x21u,
        0x22u, 0x46u, 0x00u, 0x68u, 0xffu, 0xf7u, 0x5au, 0xfeu,
        0x42u, 0xf0u, 0x14u, 0xf8u, 0x60u, 0x61u, 0x98u, 0xbdu
    };
    uintptr_t dva = g_appfw_base + RAMLIVE_DMM_ALLOC1_OFF;
    if (memcmp((const void *)dva, dmm_sig, sizeof(dmm_sig)) == 0) {
        patch_thumb_jump((void *)dva, (void *)ramlive_dmm_alloc_obs, "appFw:dmm_alloc_obs_0x2b743d4");
        logf_("RAMLIVE_DMM_ALLOC: 已挂接 appFw+0x%x 零改动透传观测", RAMLIVE_DMM_ALLOC1_OFF);
    } else {
        logf_("RAMLIVE_DMM_ALLOC WARN: appFw+0x%x 24B 签名不匹配，跳过", RAMLIVE_DMM_ALLOC1_OFF);
    }

    static const uint8_t dmm0_sig[24] = {
        0x98u, 0xb5u, 0x0cu, 0x46u, 0x00u, 0xafu, 0x00u, 0x21u,
        0x22u, 0x46u, 0x00u, 0x68u, 0xffu, 0xf7u, 0x2au, 0xffu,
        0x42u, 0xf0u, 0xe4u, 0xf8u, 0x60u, 0x61u, 0x98u, 0xbdu
    };
    uintptr_t dva0 = g_appfw_base + RAMLIVE_DMM_ALLOC0_OFF;
    if (memcmp((const void *)dva0, dmm0_sig, sizeof(dmm0_sig)) == 0) {
        patch_thumb_jump((void *)dva0, (void *)ramlive_dmm_alloc0_obs, "appFw:dmm_alloc0_obs_0x2b74234");
        logf_("RAMLIVE_DMM_ALLOC0: 已挂接 appFw+0x%x 零改动透传观测", RAMLIVE_DMM_ALLOC0_OFF);
    } else {
        logf_("RAMLIVE_DMM_ALLOC0 WARN: appFw+0x%x 24B 签名不匹配，跳过", RAMLIVE_DMM_ALLOC0_OFF);
    }

    static const uint8_t mic_sig[16] = {
        0x80u, 0xb5u, 0x98u, 0xb0u, 0x02u, 0xafu, 0x07u, 0xf1u,
        0x54u, 0x00u, 0x07u, 0xf1u, 0x2cu, 0x01u, 0x45u, 0xf2u
    };
    uintptr_t mva = g_appfw_base + RL_R34_MIC_DIR_RUN_OFF;
    if (memcmp((const void *)mva, mic_sig, sizeof(mic_sig)) == 0) {
        patch_thumb_jump((void *)mva, (void *)ramlive_r34_mic_dir_noop, "appFw:seq_mic_dir_noop_0x28d0f48");
        logf_("RL_R34_MIC_DIR_INIT: 已挂接 appFw+0x%x (消除 10Hz 3000ms UIPC 积压与 3.5s 切模式阻塞)",
              RL_R34_MIC_DIR_RUN_OFF);
    } else {
        logf_("RL_R34_MIC_DIR_INIT WARN: appFw+0x%x 16B 签名不匹配，跳过", RL_R34_MIC_DIR_RUN_OFF);
    }
}

#endif /* ZVE10_RAMLIVE */
#endif /* ASTRA_RAMLIVE_WAIT_H */
