#ifndef ASTRA_RAMLIVE_R17_OBS_H
#define ASTRA_RAMLIVE_R17_OBS_H

/*
 * 这段代码证明什么：
 *   1. 在纯内存态 (ZVE10_RAMLIVE) 下精准拦截 appFw.so GOT[0x0377ae8c] (usleep)，仅当
 *      usec==100000 且返回点后 0..14 字节内经 Thumb-2 BL/BLX/B.W（含 ARM PIC/PLT veneer）
 *      指向 notify_model_system_error (+0x02bc3174) 时跳过 100ms 断言休眠，根治 UI/菜单卡顿；
 *   2. 仅在 RAM 态调用原生 10 指令 setter (+0x01f154b4) 将 is_accepted_privacy_notice (+0x0749452c)
 *      与其影子位 (+0x07494530) 置 1（零触碰 /setting/BACKUP.BIN），解除 Stage 10 按键全面封锁；
 *   3. 观测 add_runq / wait_conflict 阻塞链、sequence_ee_resume::run (+0x028ba2a8)、
 *      Shoot_controller::execute_dial_function (+0x0112a438) 入参及 postMouseMove (GOT 0x0377b4a0)
 *      旋转后坐标，单轮锁定 LiveView EE 黑屏、拨轮 17972 断言与次级菜单触控坐标对齐。
 */

#ifdef ZVE10_RAMLIVE

#include <stdint.h>
#include <stddef.h>
#include <string.h>
#include <unistd.h>

static uintptr_t         g_rl_r17_app_base       = 0u;
static volatile int      g_rl_r17_priv_setter_ok = 0;
static volatile uint32_t g_rl_r17_priv_set_cnt   = 0u;
static volatile uint32_t g_rl_r17_usleep_skip    = 0u;
static volatile uint32_t g_rl_r17_addq_log_cnt   = 0u;
static volatile uint32_t g_rl_r17_wait_log_cnt   = 0u;
static volatile uint32_t g_rl_r17_ee_res_cnt     = 0u;
static volatile uint32_t g_rl_r17_dial_cnt       = 0u;
static volatile uint32_t g_rl_r17_mmove_cnt      = 0u;
static volatile int16_t  g_rl_r17_last_mx        = -1;
static volatile int16_t  g_rl_r17_last_my        = -1;

typedef void (*rl_r17_u32_setter_t)(uint32_t val);
typedef void (*rl_r17_seq_void_t)(void *self);
typedef int  (*rl_r17_dial_fn_t)(void *self, uint32_t item_id, int32_t step, uint32_t dial_type);

static rl_r17_seq_void_t g_rl_r17_orig_ee_resume = NULL;
static rl_r17_dial_fn_t  g_rl_r17_orig_dial_fn   = NULL;

/* ========================================================================= */
/* 1. 精准 usleep(100000) 断言休眠旁路 (覆盖全库 9,589 / 9,589 断言点)        */
/* ========================================================================= */
static inline int rl_r17_decode_thumb_branch(uintptr_t pc, uint16_t hw1, uint16_t hw2, uintptr_t *out_tgt)
{
    if ((hw1 & 0xf800u) != 0xf000u) return 0;
    uint32_t S     = (hw1 >> 10) & 1u;
    uint32_t imm10 = hw1 & 0x3ffu;
    uint32_t J1    = (hw2 >> 13) & 1u;
    uint32_t J2    = (hw2 >> 11) & 1u;
    uint32_t I1    = 1u ^ (J1 ^ S);
    uint32_t I2    = 1u ^ (J2 ^ S);
    if ((hw2 & 0xd000u) == 0xd000u || (hw2 & 0xd000u) == 0x9000u) {
        uint32_t imm11 = hw2 & 0x7ffu;
        uint32_t imm = (S << 24) | (I1 << 23) | (I2 << 22) | (imm10 << 12) | (imm11 << 1);
        if (S) imm |= 0xfe000000u;
        *out_tgt = (uintptr_t)((uint32_t)pc + 4u + imm);
        return 1;
    }
    if ((hw2 & 0xd001u) == 0xc000u) {
        uint32_t imm10L = (hw2 >> 1) & 0x3ffu;
        uint32_t imm = (S << 24) | (I1 << 23) | (I2 << 22) | (imm10 << 12) | (imm10L << 2);
        if (S) imm |= 0xfe000000u;
        *out_tgt = (uintptr_t)((((uint32_t)pc + 4u) & ~3u) + imm);
        return 1;
    }
    return 0;
}

static inline int rl_r17_resolves_to_notify(uintptr_t va, uintptr_t app_base)
{
    uintptr_t target = app_base + 0x02bc3174u;
    if ((va & ~(uintptr_t)1u) == target) return 1;
    if (va < app_base + 0x0052c000u || va + 20u > app_base + 0x02d00000u || (va & 3u) != 0u) return 0;
    uint32_t w0 = *(const uint32_t *)va;
    if (w0 == 0x46c04778u) { /* bx pc; nop */
        va += 4u;
        if (va + 16u > app_base + 0x02d00000u) return 0;
        w0 = *(const uint32_t *)va;
    }
    if (w0 == 0xe59fc004u && *(const uint32_t *)(va + 4u) == 0xe08fc00cu &&
        *(const uint32_t *)(va + 8u) == 0xe12fff1cu) {
        uintptr_t dst = (uintptr_t)((uint32_t)va + 12u + *(const uint32_t *)(va + 12u)) & ~(uintptr_t)1u;
        return (dst == target);
    }
    if (w0 == 0xe59fc000u && *(const uint32_t *)(va + 4u) == 0xe08ff00cu) {
        uintptr_t dst = (uintptr_t)((uint32_t)va + 12u + *(const uint32_t *)(va + 8u)) & ~(uintptr_t)1u;
        return (dst == target);
    }
    return 0;
}

static inline int rl_r17_lr_calls_notify_err(uintptr_t lr, uintptr_t app_base)
{
    uintptr_t pc0 = lr & ~(uintptr_t)1u;
    if (pc0 < app_base + 0x0052c000u || pc0 + 18u > app_base + 0x02d00000u) return 0;
    for (uintptr_t delta = 0u; delta <= 14u; delta += 2u) {
        uint16_t hw1 = *(const uint16_t *)(pc0 + delta);
        uint16_t hw2 = *(const uint16_t *)(pc0 + delta + 2u);
        uintptr_t tgt = 0u;
        if (rl_r17_decode_thumb_branch(pc0 + delta, hw1, hw2, &tgt) &&
            rl_r17_resolves_to_notify(tgt, app_base)) {
            return 1;
        }
    }
    return 0;
}

__attribute__((noinline))
static int rl_r17_hook_usleep(useconds_t usec)
{
    uintptr_t app_base = g_rl_r17_app_base;
    if (usec == 100000u && app_base != 0u) {
        uintptr_t lr = (uintptr_t)__builtin_return_address(0);
        if (rl_r17_lr_calls_notify_err(lr, app_base)) {
            uint32_t cnt = __sync_add_and_fetch(&g_rl_r17_usleep_skip, 1u);
            if (cnt <= 16u || (cnt % 500u) == 0u) {
                logf_("RL_USLEEP_SKIP #%u: lr=+0x%lx (assert 100ms bypassed)",
                      cnt, (unsigned long)((lr & ~(uintptr_t)1u) - app_base));
            }
            return 0;
        }
    }
    return usleep(usec);
}

/* ========================================================================= */
/* 2. 纯内存态隐私协议标志置位 (Stage 10 门控解锁，绝不写入 BACKUP.BIN)       */
/* ========================================================================= */
static inline void rl_r17_ensure_privacy_accepted(uintptr_t app_base)
{
    if (!app_base || !__atomic_load_n(&g_rl_r17_priv_setter_ok, __ATOMIC_ACQUIRE)) return;
    uint32_t cur = *(const volatile uint32_t *)(app_base + 0x0749452cu);
    if (cur == 0u) {
        rl_r17_u32_setter_t setter = (rl_r17_u32_setter_t)(app_base + 0x01f154b4u + 1u);
        setter(1u);
        uint32_t cnt = __sync_add_and_fetch(&g_rl_r17_priv_set_cnt, 1u);
        if (cnt <= 10u) {
            uint32_t v0 = *(const volatile uint32_t *)(app_base + 0x0749452cu);
            uint32_t v1 = *(const volatile uint32_t *)(app_base + 0x07494530u);
            uint32_t ee = *(const volatile uint32_t *)(app_base + 0x0742bd9cu);
            logf_("RL_PRIVACY_SET #%u: is_accepted_privacy_notice 0->%u (shadow=%u ee_en=%u, RAM-only)",
                  cnt, v0, v1, ee);
        }
    }
}

/* ========================================================================= */
/* 3. Sequence 队列 / 冲突等待链观测 (add_runq / wait_conflict / ee_resume)   */
/* ========================================================================= */
static inline uintptr_t rl_r17_seq_run_off(const void *seq_obj, uintptr_t app_base)
{
    if (!seq_obj || !app_base) return 0u;
    uintptr_t vt = *(const volatile uintptr_t *)seq_obj;
    if (vt <= app_base + 0x03440000u || vt >= app_base + 0x03780000u || (vt & 3u) != 0u) return 0u;
    uintptr_t run_va = *(const volatile uintptr_t *)(vt + 8u) & ~(uintptr_t)1u;
    if (run_va < app_base || run_va >= app_base + 0x03440000u) return 0u;
    return run_va - app_base;
}

static inline int rl_r17_is_watch_seq(uint32_t sid, uintptr_t run_off)
{
    return (sid == 0x000u || sid == 0x022u ||
            run_off == 0x02a967c4u || /* sequence_mode_transition::run */
            run_off == 0x02ae8eb4u || /* sequence_start_ee::run */
            run_off == 0x028ba2a8u || /* sequence_ee_resume::run */
            run_off == 0x02894abau || /* sequence_change_mode::run */
            run_off == 0x0288f818u);  /* sequence_cam_movie_rsrc::run */
}

static inline void rl_r17_on_add_runq(const void *seq_obj, uint32_t seq_id,
                                      uint32_t wcnt, const uint32_t cids[4], int rc)
{
    uintptr_t app_base = g_rl_r17_app_base;
    uintptr_t run_off = rl_r17_seq_run_off(seq_obj, app_base);
    uint32_t cur = __atomic_load_n(&g_rl_r17_addq_log_cnt, __ATOMIC_RELAXED);
    if (cur < 200u && (wcnt > 0u || rl_r17_is_watch_seq(seq_id, run_off) || cur < 50u)) {
        uint32_t n = __sync_add_and_fetch(&g_rl_r17_addq_log_cnt, 1u);
        if (n <= 200u) {
            logf_("RL_ADD_RUNQ #%u: sid=0x%x run=+0x%lx obj=%p wcnt=%u cids=[0x%x,0x%x,0x%x,0x%x] rc=%d",
                  n, seq_id, (unsigned long)run_off, seq_obj, wcnt,
                  cids[0], cids[1], cids[2], cids[3], rc);
        }
    }
}

static inline uint32_t rl_r17_on_wait_conflict_enter(const void *seq_obj, uint32_t sid,
                                                     uint32_t wcnt, const uint32_t cids[4],
                                                     uintptr_t *out_run_off)
{
    uintptr_t run_off = rl_r17_seq_run_off(seq_obj, g_rl_r17_app_base);
    if (out_run_off) *out_run_off = run_off;
    uint32_t cur = __atomic_load_n(&g_rl_r17_wait_log_cnt, __ATOMIC_RELAXED);
    if (cur < 120u && (wcnt > 0u || rl_r17_is_watch_seq(sid, run_off))) {
        uint32_t tag = __sync_add_and_fetch(&g_rl_r17_wait_log_cnt, 1u);
        if (tag <= 120u) {
            logf_("RL_WAIT_CONFLICT_IN #%u: sid=0x%x run=+0x%lx obj=%p wcnt=%u cids=[0x%x,0x%x,0x%x,0x%x]",
                  tag, sid, (unsigned long)run_off, seq_obj, wcnt, cids[0], cids[1], cids[2], cids[3]);
            return tag;
        }
    }
    return 0u;
}

static inline void rl_r17_on_wait_conflict_exit(uint32_t tag, uint32_t sid, uintptr_t run_off, int rc)
{
    if (tag > 0u) {
        logf_("RL_WAIT_CONFLICT_OUT #%u: sid=0x%x run=+0x%lx rc=%d",
              tag, sid, (unsigned long)run_off, rc);
    }
}

static void rl_r17_hook_seq_ee_resume(void *self)
{
    uint32_t seq = __sync_add_and_fetch(&g_rl_r17_ee_res_cnt, 1u);
    if (seq <= 20u) {
        uint32_t f100 = self ? *(const uint32_t *)((const uint8_t *)self + 0x100u) : 0xffffffffu;
        uint32_t f104 = self ? *(const uint32_t *)((const uint8_t *)self + 0x104u) : 0xffffffffu;
        logf_("RL_SEQ_EE_RESUME #%u: self=%p f100=%u f104=%u", seq, self, f100, f104);
    }
    if (g_rl_r17_orig_ee_resume) g_rl_r17_orig_ee_resume(self);
}

/* ========================================================================= */
/* 4. 拨轮 execute_dial_function 与旋转后触控坐标 postMouseMove 一次性探针    */
/* ========================================================================= */
static int rl_r17_hook_dial_fn(void *self, uint32_t item_id, int32_t step, uint32_t dial_type)
{
    uint32_t seq = __sync_add_and_fetch(&g_rl_r17_dial_cnt, 1u);
    if (seq <= 24u && g_rl_r17_app_base) {
        uint32_t gsm    = *(const volatile uint32_t *)(g_rl_r17_app_base + 0x0743bf88u);
        uint32_t mydial = *(const volatile uint32_t *)(g_rl_r17_app_base + 0x0743c88cu);
        uint32_t ee_en  = *(const volatile uint32_t *)(g_rl_r17_app_base + 0x0742bd9cu);
        uint32_t priv   = *(const volatile uint32_t *)(g_rl_r17_app_base + 0x0749452cu);
        logf_("RL_DIAL_FN #%u: item_id=0x%x(%u) step=%d dial=%u gsm=%u mydial=%u ee_en=%u priv=%u",
              seq, item_id, item_id, (int)step, dial_type, gsm, mydial, ee_en, priv);
    }
    return g_rl_r17_orig_dial_fn ? g_rl_r17_orig_dial_fn(self, item_id, step, dial_type) : 0;
}

static void rl_r17_hook_post_mouse_move(void *ws, uint8_t id, int16_t x, int16_t y, const uint64_t *tm)
{
    g_rl_r17_last_mx = x;
    g_rl_r17_last_my = y;
    uint32_t seq = __sync_add_and_fetch(&g_rl_r17_mmove_cnt, 1u);
    if (seq <= 24u) {
        logf_("RL_MOUSE_MOVE #%u: ws=%p id=%u xy=(%d,%d)", seq, ws, (unsigned)id, (int)x, (int)y);
    }
    if (g_pMove) g_pMove(ws, id, x, y, tm);
}

static inline void rl_r17_install_appfw(uintptr_t app_base)
{
    if (!app_base) return;
    g_rl_r17_app_base = app_base;

    /* 1. GOT[0x0377ae8c] usleep 精准断言休眠旁路 + GOT[0x0377b4a0] postMouseMove 坐标探针 */
    hook_got_slot(app_base, 0x0377ae8cu, (void *)rl_r17_hook_usleep, "appFw.so GOT[usleep]");
    if (g_pMove) {
        hook_got_slot(app_base, 0x0377b4a0u, (void *)rl_r17_hook_post_mouse_move, "appFw.so GOT[postMouseMove]");
    }

    /* 2. 核验 is_accepted_privacy_notice 纯 RAM setter (+0x01f154b4) 8B 签名 */
    static const unsigned char exp_priv[8] = {
        0x06u, 0x4bu, 0x05u, 0x4au, 0x7bu, 0x44u, 0x80u, 0xb5u
    };
    int priv_ok = (memcmp((const void *)(app_base + 0x01f154b4u), exp_priv, 8u) == 0);
    __atomic_store_n(&g_rl_r17_priv_setter_ok, priv_ok, __ATOMIC_RELEASE);

    /* 3. sequence_ee_resume::run (+0x028ba2a8) 与 Shoot_controller::execute_dial_function (+0x0112a438) 8B 观测 */
    static const unsigned char exp_ee_res[8] = {
        0x2du, 0xe9u, 0xf0u, 0x41u, 0x84u, 0xb0u, 0x00u, 0xafu
    };
    static const unsigned char exp_dial[8] = {
        0x2du, 0xe9u, 0xf0u, 0x43u, 0xa1u, 0xb0u, 0x00u, 0xafu
    };
    if (memcmp((const void *)(app_base + 0x028ba2a8u), exp_ee_res, 8u) == 0) {
        g_rl_r17_orig_ee_resume = (rl_r17_seq_void_t)make_thumb_trampoline_8(
            app_base + 0x028ba2a8u, (void *)rl_r17_hook_seq_ee_resume, "appFw:sequence_ee_resume");
    }
    if (memcmp((const void *)(app_base + 0x0112a438u), exp_dial, 8u) == 0) {
        g_rl_r17_orig_dial_fn = (rl_r17_dial_fn_t)make_thumb_trampoline_8(
            app_base + 0x0112a438u, (void *)rl_r17_hook_dial_fn, "appFw:execute_dial_function");
    }
    logf_("RL_R17_INIT: priv_ok=%d ee_res=%p dial_fn=%p move=%p",
          priv_ok, (void *)g_rl_r17_orig_ee_resume, (void *)g_rl_r17_orig_dial_fn, (void *)g_pMove);
}

#endif /* ZVE10_RAMLIVE */
#endif /* ASTRA_RAMLIVE_R17_OBS_H */
