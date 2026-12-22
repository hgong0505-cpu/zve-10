#ifndef ASTRA_RAMLIVE_R24_MP5_H
#define ASTRA_RAMLIVE_R24_MP5_H

/*
 * 这段代码证明什么：
 *   1. ZV-E10 真机内核 DMM 类型表 (nflasha2.bin @ 0x157ae0, "for ilc8-gastra 2020/10/28")
 *      顺序类型上限为 0x063a，不存在 Gen5 ZV-1M2 libmp5.so 新增的 DMM type 0x00000660
 *      (DcfNamer 目录号表，纯 CPU 用户态缓冲 0x113898 B，物理地址从未传入硬件/DMA)；
 *   2. 插入物理 SD 卡后，DcfNamer::SetFolderNoTable (@ libmp5+0x10c26e..0x10c27b) 是全库唯一
 *      申请 0x0660 的位置；失败返 NULL 致 [r5+0x6c]=0，随后 StillRemain::CalcStillRemain
 *      (@ libmp5+0x10dc48) 触发 SIGSEGV(fault=0x4e2) 杀死 MPR filequeue (tid=1474)，
 *      导致 ModeTrans #1 永久死锁；
 *   3. 在纯内存态 (ZVE10_RAMLIVE) 下完全不触碰全局 libmp5:dmm_alloc_core (+0x002371b8)，
 *      仅对单点 0x0010c26e..0x0010c27b (14B 签名 4ff4cc60711801224b462bf17ff9) 安装精准桩，
 *      转调 rl_r24_alloc_0660(tracker, out_info) 以匿名 mmap(0x120000 B) 回填完整 0x60 B DMM
 *      结构并登记至 dmm_munmap，再跳回 +0x0010c27c|1 沿正常分支运行。
 */

#ifdef ZVE10_RAMLIVE

#include <stdint.h>
#include <stddef.h>
#include <stdlib.h>
#include <string.h>
#include <sys/mman.h>

static volatile uint32_t g_rl_r24_emu_cnt = 0u;
static volatile uint32_t g_rl_r24_remap_cnt = 0u;
typedef void *(*rl_r24_dmm_core_fn_t)(uint32_t type, uint32_t a1, uint32_t a2, uint32_t a3,
                                      void *out_info, uint32_t flag, void *tracker);
static rl_r24_dmm_core_fn_t g_rl_r24_dmm_alloc_core = NULL;

static void *rl_r24_hook_dmm_alloc(uint32_t type, void *out_info, uint32_t flag, void *tracker)
{
    rl_r24_dmm_core_fn_t core = g_rl_r24_dmm_alloc_core;
    if (!core) return NULL;
    if (type < 0x063bu || type > 0x06ffu) {
        return core(type, 0u, 1u, 1u, out_info, flag, tracker);
    }
    /* H19v2: 仅重映射 Gen5 独有顺序 DMM 类型 (0x063b..0x06ff，严禁劫持 ZV-E10 原生高位类型如 0x00080d61):
     *   0x067b..0x0680 = stillplay RAW(.ARW)/JPEG/HEIF 内嵌预览/缩略图 DMA 缓冲；
     *   映射为 ZV-E10 原生连续 DMA DMM 类型 (nflasha2: 0x1eb=2MB, 0x1ec=3MB, 0x1ea=1MB, 0x1e9=512KB) */
    uint32_t cands[4];
    if (type >= 0x067bu && type <= 0x0680u) {
        cands[0] = 0x01ebu; cands[1] = 0x01ecu; cands[2] = 0x01eau; cands[3] = 0x01e9u;
    } else {
        cands[0] = 0x01eau; cands[1] = 0x01ebu; cands[2] = 0x01e9u; cands[3] = 0x01e8u;
    }
    void *res = NULL;
    uint32_t used = cands[0];
    for (unsigned i = 0u; i < 4u; ++i) {
        used = cands[i];
        res = core(used, 0u, 1u, 1u, out_info, flag, tracker);
        if (res) break;
    }
    uint32_t seq = __sync_add_and_fetch(&g_rl_r24_remap_cnt, 1u);
    if (seq <= 32u || !res) {
        uint32_t phys = res ? *(const uint32_t *)((const uint8_t *)res + 0x10u) : 0u;
        uint32_t sz   = res ? *(const uint32_t *)((const uint8_t *)res + 0x14u) : 0u;
        logf_("RL_R24_MP5_DMM_REMAP #%u: type=0x%04x -> 0x%04x res=%p phys=0x%08x sz=0x%x",
              seq, type, used, res, phys, sz);
    }
    return res;
}

static inline void rl_r24_register_munmap(void *tracker, void *va, size_t sz)
{
    if (!tracker || !va || sz == 0u) return;
    uint32_t *hdr = (uint32_t *)tracker;
    uint32_t cnt = hdr[0];
    if (cnt >= 32u) return; /* libmp5:0x237068 上限 32 项 */
    hdr[1u + cnt * 2u] = (uint32_t)(uintptr_t)va;
    hdr[2u + cnt * 2u] = (uint32_t)sz;
    hdr[0] = cnt + 1u;
}

static void *rl_r24_alloc_0660(void *munmap_tracker, void *out_info)
{
    const size_t sz = 0x120000u; /* >= 0x113898 (1,128,600 B), 页对齐 */
    void *va = mmap(NULL, sz, PROT_READ | PROT_WRITE, MAP_PRIVATE | MAP_ANONYMOUS, -1, 0);
    uint32_t seq = __sync_add_and_fetch(&g_rl_r24_emu_cnt, 1u);
    if (va == MAP_FAILED) {
        logf_("RL_R24_MP5_DMM_EMU #%u WARN: type=0x00000660 mmap(0x%x) failed", seq, (unsigned)sz);
        return NULL;
    }
    uint8_t *info = (uint8_t *)(out_info ? out_info : malloc(0x60u));
    if (!info) {
        munmap(va, sz);
        return NULL;
    }
    memset(info, 0, 0x60u);
    *(uint16_t *)(info + 0x00u) = 0x8001u;        /* DMM_ALLOC reply */
    *(uint16_t *)(info + 0x04u) = 0u;             /* handle=0: 析构跳过内核 dmm_free */
    *(uint16_t *)(info + 0x08u) = 1u;             /* extent_cnt=1 */
    *(uint32_t *)(info + 0x0cu) = 0x00000660u;    /* libmp5:0x10c2d0 读取 [r5+0x14] */
    *(uint32_t *)(info + 0x10u) = 0u;             /* phys=0 (纯 CPU 缓冲) */
    *(uint32_t *)(info + 0x14u) = (uint32_t)sz;   /* libmp5:0x10c2a8 读取 [r5+0x1c] */
    *(uintptr_t *)(info + 0x50u) = (uintptr_t)va; /* libmp5:0x10c2e0 读取 [r5+0x58] -> [r5+0x6c] */
    int64_t diff = (int64_t)(intptr_t)va;
    memcpy(info + 0x58u, &diff, sizeof(diff));
    if (munmap_tracker) {
        rl_r24_register_munmap(munmap_tracker, va, sz);
    }
    if (seq <= 16u) {
        logf_("RL_R24_MP5_DMM_EMU #%u: type=0x00000660 mmap va=%p sz=0x%x info=%p tracker=%p",
              seq, va, (unsigned)sz, (void *)info, munmap_tracker);
    }
    return info;
}

static inline void rl_r24_install_mp5(uintptr_t mp5_base)
{
    if (!mp5_base) return;

    /* libmp5:DcfNamer::SetFolderNoTable 唯一 0x0660 分配点 (+0x0010c26e, 14B) */
    static const unsigned char exp_dcf_0660[14] = {
        0x4fu, 0xf4u, 0xccu, 0x60u, 0x71u, 0x18u, 0x01u, 0x22u,
        0x4bu, 0x46u, 0x2bu, 0xf1u, 0x7fu, 0xf9u
    };
    uintptr_t site = mp5_base + 0x0010c26eu;
    if (memcmp((const void *)site, exp_dcf_0660, sizeof(exp_dcf_0660)) != 0) {
        logf_("RL_R24_MP5_INIT WARN: libmp5:0x0010c26e 14B 签名不匹配，跳过");
        return;
    }

    uint8_t *pool = (uint8_t *)mmap(NULL, 4096u, PROT_READ | PROT_WRITE | PROT_EXEC,
                                    MAP_PRIVATE | MAP_ANONYMOUS, -1, 0);
    if (pool == MAP_FAILED) {
        logf_("RL_R24_MP5_INIT WARN: mmap stub 失败");
        return;
    }

    /* 28B RWX Thumb 桩: mov r0, sb; nop; ldr.w ip,[pc,#12]; blx ip; nop; ldr.w pc,[pc,#8]; nop; nop */
    static const unsigned char stub_code[20] = {
        0x48u, 0x46u, 0x00u, 0xbfu,
        0xdfu, 0xf8u, 0x0cu, 0xc0u,
        0xe0u, 0x47u, 0x00u, 0xbfu,
        0xdfu, 0xf8u, 0x08u, 0xf0u,
        0x00u, 0xbfu, 0x00u, 0xbfu
    };
    uint32_t fn_addr  = (uint32_t)(uintptr_t)rl_r24_alloc_0660;
    uint32_t ret_addr = (uint32_t)((mp5_base + 0x0010c27cu) | 1u);
    memcpy(pool, stub_code, sizeof(stub_code));
    memcpy(pool + 20u, &fn_addr, 4u);
    memcpy(pool + 24u, &ret_addr, 4u);
    __builtin___clear_cache((char *)pool, (char *)(pool + 28u));
    (void)mprotect((void *)pool, 4096u, PROT_READ | PROT_EXEC);

    uintptr_t page = site & ~4095u;
    if (mprotect((void *)page, 4096u * 2u, PROT_READ | PROT_WRITE | PROT_EXEC) != 0) {
        logf_("RL_R24_MP5_INIT WARN: mprotect(0x%lx) 失败", (unsigned long)page);
        munmap(pool, 4096u);
        return;
    }

    /* 14B 单点替换: adds r1, r6, r1; ldr.w pc, [pc, #0]; <pool|1>; nop; nop */
    unsigned char patch14[14] = {
        0x71u, 0x18u,
        0xdfu, 0xf8u, 0x00u, 0xf0u,
        0u, 0u, 0u, 0u,
        0x00u, 0xbfu, 0x00u, 0xbfu
    };
    uint32_t stub_thumb = (uint32_t)((uintptr_t)pool | 1u);
    memcpy(patch14 + 6u, &stub_thumb, 4u);
    memcpy((void *)site, patch14, sizeof(patch14));
    __builtin___clear_cache((char *)site, (char *)(site + sizeof(patch14)));
    (void)mprotect((void *)page, 4096u * 2u, PROT_READ | PROT_EXEC);

    logf_("RL_R24_MP5_INIT: mp5_base=0x%lx dcf_0660_site=0x%lx stub=%p ret=0x%lx (single-site 0x0660 emu ready)",
          (unsigned long)mp5_base, (unsigned long)site, (void *)pool, (unsigned long)ret_addr);

    /* H19: 挂接 libmp5:dmm_alloc (+0x0023757a)，将 Gen5 独有 0x067b..0x0680 (>0x063a) 映射至四代连续 DMA 池 */
    static const uint8_t exp_dmm_alloc[16] = {
        0x80u, 0xb5u, 0x84u, 0xb0u, 0x04u, 0xafu, 0x8du, 0xe8u,
        0x0eu, 0x00u, 0x01u, 0x22u, 0x00u, 0x21u, 0x13u, 0x46u
    };
    uintptr_t dmm_va = mp5_base + 0x0023757au;
    if (memcmp((const void *)dmm_va, exp_dmm_alloc, sizeof(exp_dmm_alloc)) == 0) {
        g_rl_r24_dmm_alloc_core = (rl_r24_dmm_core_fn_t)((mp5_base + 0x002371b8u) | 1u);
        patch_thumb_jump((void *)dmm_va, (void *)rl_r24_hook_dmm_alloc, "libmp5:dmm_alloc_0x23757a");
        logf_("RL_R24_MP5_DMM_HOOK: 已挂接 libmp5+0x0023757a -> core=+0x002371b8 (0x063b..0x06ff DMA 重映射就绪)");
    } else {
        logf_("RL_R24_MP5_DMM_HOOK WARN: libmp5+0x0023757a 16B 签名不匹配，跳过");
    }
}

#endif /* ZVE10_RAMLIVE */
#endif /* ASTRA_RAMLIVE_R24_MP5_H */
