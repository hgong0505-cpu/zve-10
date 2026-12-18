#ifndef ASTRA_RAMLIVE_R29_BOOT_H
#define ASTRA_RAMLIVE_R29_BOOT_H

/*
 * astra_ramlive_r29_boot.h —— R29 开机因子归一化与 VDF 信号量防死锁护栏
 *
 * 判据（这段代码证明什么）：
 *   1. 反汇编 appFw.so 与 R28 真机日志实证：
 *      - model::get_boot_factor (+0x01cb83a0) 与 +0x02b44988 均调用 infra_wrapper_upm::detail::get_boot_factor
 *        (+0x02b1e4bc -> +0x02bba4cc) 填充 9x32b 输出块；
 *      - 当四代返回 type == 2（APO/休眠唤醒）或 key == 0x10（回放唤醒）时，model::daemon_initialize
 *        (+0x0277bffe -> +0x0277c008 cmp r4, #2; beq.w +0x2782294) 跳过模型清零、
 *        Backup_nread_multi 及全套五代默认表构建，并由 sequence_boot 将 boot_after_apo 置 1；
 *      - 显式使用 volatile 32-bit 读写并在 +0x02b1e4bc 安装 8B 跳板，杜绝 +0x02b44988 4-mod-8 栈帧上
 *        Clang 合并为 ldrd 导致的非对齐陷阱，同时将异常开机因子归一化为 (key=3, type=3, bis=0, ext=0)；
 *   2. 经 A/B 真机同步落盘与 libOb5.so + libosal_uipc.so 反汇编实证：
 *      - 四代回放态带伤热切后，libOb5+0x124a18 (vdf_if_send_break) 在 osal_wai_sem_tmo(+0x3c8fb4, -1)
 *        永久阻塞（实测 sem=0x01706048 初始/残留为 0），导致 uxengine_init2 卡死在 RL_MAIN 1/7；
 *      - Hook libOb5.so GOT[osal_wai_sem_tmo] (+0x00354e50)：仅对 4 个 VDF 信号量
 *        (fb4=break / fc0=exec / fac=mute / fbc=cmd5) 且 tmo == -1 限时 500ms（续发 20ms），
 *        健康路径零延迟透传，超时才记录 RL_R29_VDF_SEM_TMO 并返回 0 放行，避免 __assert_fail。
 */
#ifdef ZVE10_RAMLIVE

#include <stdint.h>
#include <stddef.h>
#include <dlfcn.h>

typedef uintptr_t (*rl_r29_get_bf_fn_t)(void *tag, uint32_t *out);
typedef int (*rl_r29_wai_sem_fn_t)(uint32_t sem, int32_t tmo);

static rl_r29_get_bf_fn_t   g_rl_r29_orig_get_bf      = NULL;
static rl_r29_wai_sem_fn_t  g_rl_r29_orig_wai_sem_tmo = NULL;
static uintptr_t            g_rl_r29_app_base         = 0u;
static uintptr_t            g_rl_r29_ob5_base         = 0u;
static volatile uint32_t    g_rl_r29_bf_cnt           = 0u;
static volatile uint32_t    g_rl_r29_vdf_tmo_cnt      = 0u;
static volatile int         g_rl_r29_vdf_tmo_hit[4]   = {0, 0, 0, 0};

static inline int rl_r29_ptr_ok(uintptr_t p)
{
    return (p >= 0x10000u && p < 0xc0000000u && (p & 3u) == 0u);
}

static __attribute__((noinline)) uintptr_t rl_r29_hook_get_boot_factor(void *tag, uint32_t *out)
{
    uintptr_t lr = (uintptr_t)__builtin_return_address(0);
    uintptr_t ret = g_rl_r29_orig_get_bf ? g_rl_r29_orig_get_bf(tag, out) : 0u;
    uint32_t seq = __sync_add_and_fetch(&g_rl_r29_bf_cnt, 1u);
    if (rl_r29_ptr_ok((uintptr_t)out)) {
        volatile const uint32_t *vo = (volatile const uint32_t *)out;
        volatile uint32_t       *wo = (volatile uint32_t *)out;
        uint32_t raw_err  = vo[0];
        uint32_t raw_key  = vo[1];
        uint32_t raw_type = vo[2];
        uint32_t raw_ee   = vo[3];
        uint32_t raw_bis  = vo[5];
        uint32_t raw_attr = vo[6];
        uint32_t raw_ext  = vo[8];
        int fixed = 0;
        if (raw_err != 0u) {
            for (size_t i = 0; i < 9u; i++) {
                wo[i] = 0u;
            }
            wo[1] = 3u;
            wo[2] = 3u;
            fixed = 2;
        } else if (raw_type != 3u || raw_key == 0x10u || raw_key == 0x1bu) {
            wo[1] = 3u;
            wo[2] = 3u;
            wo[5] = 0u;
            wo[8] = 0u;
            fixed = 1;
        }
        uintptr_t lr_off = (g_rl_r29_app_base && lr >= g_rl_r29_app_base && lr < g_rl_r29_app_base + 0x08000000u)
                         ? ((lr & ~1u) - g_rl_r29_app_base) : lr;
        logf_("RL_R29_BOOT_FACTOR_%s #%u: lr=+0x%lx raw(err=%u key=0x%x type=%u ee=%u bis=%u attr=%u ext=%u) -> key=0x%x type=%u",
              fixed ? "FIX" : "PASS", seq, (unsigned long)lr_off,
              raw_err, raw_key, raw_type, raw_ee, raw_bis, raw_attr, raw_ext,
              vo[1], vo[2]);
    }
    return ret;
}

static __attribute__((noinline)) int rl_r29_ob5_wai_sem_tmo(uint32_t sem, int32_t tmo)
{
    rl_r29_wai_sem_fn_t orig = g_rl_r29_orig_wai_sem_tmo;
    uintptr_t b = g_rl_r29_ob5_base;
    if (b && sem != 0u && tmo == -1) {
        static const uint32_t offs[4] = { 0x3c8fb4u, 0x3c8fc0u, 0x3c8facu, 0x3c8fbcu };
        static const char *const names[4] = { "break", "exec", "mute", "cmd5" };
        for (int i = 0; i < 4; i++) {
            uint32_t s = *(volatile const uint32_t *)(b + offs[i]);
            if (s != 0u && sem == s) {
                int32_t wt = __atomic_load_n(&g_rl_r29_vdf_tmo_hit[i], __ATOMIC_RELAXED) ? 20 : 500;
                int rc = orig ? orig(sem, wt) : 0;
                if (rc == 0) {
                    __atomic_store_n(&g_rl_r29_vdf_tmo_hit[i], 0, __ATOMIC_RELAXED);
                    return 0;
                }
                __atomic_store_n(&g_rl_r29_vdf_tmo_hit[i], 1, __ATOMIC_RELAXED);
                uint32_t cnt = __sync_add_and_fetch(&g_rl_r29_vdf_tmo_cnt, 1u);
                if (cnt <= 16u) {
                    uintptr_t lr = (uintptr_t)__builtin_return_address(0);
                    uintptr_t loff = (lr >= b && lr < b + 0x500000u) ? ((lr & ~1u) - b) : lr;
                    logf_("RL_R29_VDF_SEM_TMO #%u: slot=%s sem=0x%x wt=%dms rc=%d lr=+0x%lx -> bypass(0)",
                          cnt, names[i], (unsigned)sem, (int)wt, rc, (unsigned long)loff);
                }
                return 0;
            }
        }
    }
    return orig ? orig(sem, tmo) : 0;
}

static inline void rl_r29_install_bootfix(uintptr_t app_base, uintptr_t ob5_base)
{
    int bf_hook = 0;
    int vdf_hook = 0;
    g_rl_r29_app_base = app_base;
    g_rl_r29_ob5_base = ob5_base;
    if (app_base) {
        static const uint8_t sig_bf[8] = {
            0xb0u, 0xb5u, 0x05u, 0x46u, 0x00u, 0xafu, 0x0cu, 0x46u
        };
        if (memcmp((const void *)(app_base + 0x02b1e4bcu), sig_bf, 8u) == 0) {
            g_rl_r29_orig_get_bf = (rl_r29_get_bf_fn_t)make_thumb_trampoline_8(
                app_base + 0x02b1e4bcu, (void *)rl_r29_hook_get_boot_factor,
                "appFw:infra_get_boot_factor_02b1e4bc");
            bf_hook = g_rl_r29_orig_get_bf ? 1 : 0;
        } else {
            logf_("RL_R29_WARN: appFw+0x02b1e4bc prologue mismatch");
        }
    }
    if (ob5_base) {
        g_rl_r29_orig_wai_sem_tmo = (rl_r29_wai_sem_fn_t)dlsym(RTLD_DEFAULT, "osal_wai_sem_tmo");
        if (g_rl_r29_orig_wai_sem_tmo) {
            hook_got_slot(ob5_base, 0x00354e50u, (void *)rl_r29_ob5_wai_sem_tmo, "libOb5.so GOT[osal_wai_sem_tmo]");
            vdf_hook = 1;
        } else {
            logf_("RL_R29_WARN: dlsym(osal_wai_sem_tmo) failed");
        }
    }
    logf_("RL_R29_BOOT_INIT: app=0x%lx ob5=0x%lx bf_hook=%d vdf_sem_hook=%d",
          (unsigned long)app_base, (unsigned long)ob5_base, bf_hook, vdf_hook);
}

#endif /* ZVE10_RAMLIVE */
#endif /* ASTRA_RAMLIVE_R29_BOOT_H */
