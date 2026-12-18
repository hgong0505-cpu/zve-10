#ifndef ASTRA_RAMLIVE_R31_DMMREC_H
#define ASTRA_RAMLIVE_R31_DMMREC_H

/*
 * astra_ramlive_r31_dmmrec.h —— ZV-E10 纯内存态录像 AudioInfo 转译装配入口
 *
 * 判据（这段代码证明什么）：
 *   1. R31 7 枚一次性 DMM/BufferTable 观测钩子已于 ramlive.r31_dmm.log 实证全部 BufferTable
 *      VA/PA 正常，真正根因是 Gen4-AVBBC(0x18 B) 与 Gen5-libmp5(0x40 B) 的 AudioInfo 步长失配；
 *   2. 本文件仅保留通用 libmp5 GOT 包装辅助并挂载 R32 AudioInfo 步长转译层，将
 *      appFwBoot_ramlive.so 体积、VA 跨度与 PLT 外部符号集合压低至不超过已实证通车 PID_096F 的 r31 基线；
 *   3. 单文件 < 300 行。
 */
#ifdef ZVE10_RAMLIVE

static inline int rl_r31_wrap_got(uintptr_t mp5, uintptr_t fn_off, uintptr_t got_off,
                                  const uint8_t sig[8], void *wrap_fn, void **orig_slot, const char *lbl)
{
    if (!mp5) return 0;
    if (memcmp((const void *)(mp5 + fn_off), sig, 8u) != 0) {
        logf_("RL_R31_WARN: skip %s (sig mismatch)", lbl);
        return 0;
    }
    *orig_slot = (void *)(mp5 + fn_off + 1u);
    hook_got_slot(mp5, got_off, wrap_fn, lbl);
    return 1;
}

#include "astra_ramlive_r32_aif_shim.h"
#include "astra_ramlive_r32_fsys.h"

static inline void rl_r31_install_dmmrec(uintptr_t mp5_base)
{
    if (!mp5_base) return;
    rl_r32_install_aif_shim(mp5_base);
    rl_r32_install_fsys_combine(mp5_base);
}

#endif /* ZVE10_RAMLIVE */
#endif /* ASTRA_RAMLIVE_R31_DMMREC_H */
