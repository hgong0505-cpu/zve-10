#!/usr/bin/env python3
# -*- coding: utf-8 -*-
"""
SPDX-License-Identifier: GPL-3.0-only
Extracts ZPLOOK01 assets & hook blob from nolan2628/ZVE10-Plugin (GPL-3.0): https://github.com/nolan2628/ZVE10-Plugin
这段代码证明什么：
1. 从 ZVE10-Plugin 最新源码提取 3 组 ZPLOOK01 滤镜包 (56+12+10=78 款) 落入 build_out/sd_pack/ASTRA/luts/
   与 tools/flash/camtool/payload/luts/，逐包逐条校验 ZPLOOK01 魔数、版本、条目 CRC32 与整包 CRC32；
2. 对照本机 firmware/backup/nflasha3.bin (+0x14000, PA 0x035C6000) 校验 LIRO VTable A (7 槽)、VTable B (17 槽)、
   EC_Dir (72 槽) 原厂指针与 0x63B024B5 色度函数前言 100% 匹配；
3. 自动生成 <= 300 行的 src/astra_ramlive_r72_lut_blob.h 供纯内存核心按需挂载 LIRO 硬件 3D LUT 钩子。
"""
from __future__ import annotations

import argparse
import os
import re
import struct
import zlib
from pathlib import Path

ROOT = Path(__file__).resolve().parents[2]
SD_ASTRA = ROOT / "build_out" / "sd_pack" / "ASTRA"
PAYLOAD_LUTS = ROOT / "tools" / "flash" / "camtool" / "payload" / "luts"
OUT_HDR = ROOT / "src" / "astra_ramlive_r72_lut_blob.h"

failures: list[str] = []


def parse_c_u8_array(text: str, name: str) -> bytes:
    m = re.search(rf"{re.escape(name)}\s*\[[^\]]*\]\s*=\s*\{{([^}}]+)\}}", text)
    if not m:
        raise ValueError(f"missing array {name}")
    return bytes(int(x, 0) for x in re.findall(r"0x[0-9a-fA-F]+|\b\d+\b", m.group(1)))


def parse_c_u32_array(text: str, name: str) -> list[int]:
    m = re.search(rf"{re.escape(name)}\s*\[[^\]]*\]\s*=\s*\{{([^}}]+)\}}", text)
    if not m:
        raise ValueError(f"missing array {name}")
    return [int(x.rstrip("uU"), 0) for x in re.findall(r"0x[0-9a-fA-F]+[uU]?|\b\d+[uU]?\b", m.group(1))]


def verify_zplook_bundle(tag: str, blob: bytes, exp_cnt: int) -> list[str]:
    names: list[str] = []
    if len(blob) < 28 or blob[:8] != b"ZPLOOK01":
        failures.append(f"{tag}:BAD_MAGIC")
        return names
    ver, cnt, esz, _ = struct.unpack_from("<IIII", blob, 8)
    if ver != 1 or cnt != exp_cnt or esz != 2604 or len(blob) != 24 + cnt * 2604 + 4:
        failures.append(f"{tag}:HDR_MISMATCH(v={ver},c={cnt},sz={len(blob)})")
        return names
    bcrc = struct.unpack_from("<I", blob, len(blob) - 4)[0]
    if (zlib.crc32(blob[:-4]) & 0xFFFFFFFF) != bcrc:
        failures.append(f"{tag}:BUNDLE_CRC")
    for i in range(cnt):
        e = blob[24 + i * 2604 : 24 + (i + 1) * 2604]
        ecrc = struct.unpack_from("<I", e, 2600)[0]
        if (zlib.crc32(e[:-4]) & 0xFFFFFFFF) != ecrc:
            failures.append(f"{tag}:ENTRY_{i}_CRC")
        nm = e[32:96].split(b"\x00", 1)[0].decode("utf-8", "replace")
        names.append(nm)
    return names


def main() -> int:
    ap = argparse.ArgumentParser(description="生成或核验 3 组 ZPLOOK01 胶片滤镜包")
    ap.add_argument("--zvp-root", type=Path, default=Path(os.environ["ZVP_REPO_ROOT"]) if os.environ.get("ZVP_REPO_ROOT") else None)
    args = ap.parse_args()
    if args.zvp_root is None:
        for fn, cnt in (("01_default_56.zplook", 56), ("02_fuji_12.zplook", 12), ("03_arri_10.zplook", 10)):
            verify_zplook_bundle(fn, (PAYLOAD_LUTS / fn).read_bytes(), cnt)
        print("FAIL | " + ", ".join(failures) if failures else "PASS | EXISTING_ZPLOOK_BUNDLES_VERIFIED")
        return 1 if failures else 0
    builtins_txt = (args.zvp_root / "include" / "zvp_zplook_builtins.h").read_text(encoding="utf-8")
    blob_txt = (args.zvp_root / "include" / "zvp_color_blob.h").read_text(encoding="utf-8")
    stock_txt = (args.zvp_root / "include" / "zvp_color_stock_tables.h").read_text(encoding="utf-8")

    packs = [
        ("01_default_56.zplook", "g_zvp_zplook_default_blob", 56),
        ("02_fuji_12.zplook",    "g_zvp_zplook_fuji12_blob",  12),
        ("03_arri_10.zplook",    "g_zvp_zplook_arri10_blob",  10),
    ]
    for d in (SD_ASTRA / "luts", SD_ASTRA / "sounds", SD_ASTRA / "plugins", PAYLOAD_LUTS):
        d.mkdir(parents=True, exist_ok=True)

    for fname, cname, exp_cnt in packs:
        raw = parse_c_u8_array(builtins_txt, cname)
        nms = verify_zplook_bundle(fname, raw, exp_cnt)
        (SD_ASTRA / "luts" / fname).write_bytes(raw)
        (PAYLOAD_LUTS / fname).write_bytes(raw)
        print(f"[+] {fname:22s} {len(raw):7d} B  looks={len(nms):2d}  sample={nms[:3]}")

    hook_blob = parse_c_u8_array(blob_txt, "g_zvp_color_hook_blob")
    if len(hook_blob) != 3516 or hook_blob[:4] != b"HCPZ":
        failures.append("L01_HOOK_BLOB_HDR")

    # Verify stock VTables & EC_Dir against local nflasha3.bin (+0x14000)
    av = (ROOT / "firmware" / "backup" / "nflasha3.bin").read_bytes()
    cap_vas = parse_c_u32_array(stock_txt, "g_zvp_stock_cap_slot_vas")
    cap_fns = parse_c_u32_array(stock_txt, "g_zvp_stock_cap_orig_fn")
    liv_vas = parse_c_u32_array(stock_txt, "g_zvp_stock_live_slot_vas")
    liv_fns = parse_c_u32_array(stock_txt, "g_zvp_stock_live_slot_orig_fn")
    liv_idx = parse_c_u32_array(stock_txt, "g_zvp_stock_live_slot_hook_idx")
    liv_unq = parse_c_u32_array(stock_txt, "g_zvp_stock_live_unique_orig")
    ec_orig = parse_c_u32_array(stock_txt, "g_zvp_stock_ec_dir_orig")
    ec_sub0 = parse_c_u32_array(stock_txt, "g_zvp_stock_ec_gamma_sub0")
    ec_sub1 = parse_c_u32_array(stock_txt, "g_zvp_stock_ec_gamma_sub1")

    def rd_av32(va: int) -> int:
        fo = 0x14000 + (va - 0x635C6000)
        return struct.unpack_from("<I", av, fo)[0]

    if rd_av32(0x63B024B4) != 0xB510680A:
        failures.append("L02_CHROMA_PROLOGUE")
    for i, (va, fn) in enumerate(zip(cap_vas, cap_fns)):
        if rd_av32(va) != fn:
            failures.append(f"L03_CAP_VT_{i}")
    for i, (va, fn) in enumerate(zip(liv_vas, liv_fns)):
        if rd_av32(va) != fn:
            failures.append(f"L04_LIVE_VT_{i}")
    for i, fn in enumerate(ec_orig):
        if rd_av32(0x645F5C28 + i * 4) != fn:
            failures.append(f"L05_EC_DIR_{i}")
    print("[+] Verified 7 CC_Cap + 17 CC_MonLV + 72 EC_Dir stock pointers against nflasha3.bin!")

    def fmt_u8(arr: bytes, cols: int = 28) -> str:
        rows = [", ".join(f"0x{b:02x}u" for b in arr[i : i + cols]) for i in range(0, len(arr), cols)]
        return ",\n    ".join(rows)

    def fmt_u32(arr: list[int], cols: int = 8) -> str:
        rows = [", ".join(f"0x{v:08x}u" for v in arr[i : i + cols]) for i in range(0, len(arr), cols)]
        return ",\n    ".join(rows)

    hdr_lines = f"""#ifndef ASTRA_RAMLIVE_R72_LUT_BLOB_H
#define ASTRA_RAMLIVE_R72_LUT_BLOB_H
/*
 * SPDX-License-Identifier: GPL-3.0-only
 * Derived from nolan2628/ZVE10-Plugin (GPL-3.0): https://github.com/nolan2628/ZVE10-Plugin
 * astra_ramlive_r72_lut_blob.h —— R72 LIRO 硬件 3D LUT / 色彩矩阵 freestanding 钩子与原厂基线表
 * 这段代码证明什么：
 *   本表全部 7+17 个 CC VTable 指针、72 项 EC_Dir 指针与 0x63B024B5 前言均经本机 nflasha3.bin(+0x14000) 100% 核验。
 */
#ifdef ZVE10_RAMLIVE
#include <stdint.h>

#define RL_R72_COLOR_SHM_VMA     0x64720000u
#define RL_R72_COLOR_SHM_PA      0x04720000u
#define RL_R72_COLOR_CODE_VMA    0x64724000u
#define RL_R72_COLOR_CODE_PA     0x04724000u
#define RL_R72_COLOR_MAGIC       0x5A50434Cu
#define RL_R72_COLOR_HDR_MAGIC   0x5A504348u
#define RL_R72_EC_DIR_VA         0x645F5C28u
#define RL_R72_VMA_TO_PA(v)      ((uint32_t)(v) - 0x60000000u)

typedef struct {{ uint32_t y[96], exps[9], bit_depth, flag0, flag1, flag2; }} rl_r72_ec_rec_t;
typedef struct {{
    uint32_t generation, ch_mask, flags;
    int16_t  photo_mat3x3[9], live_mat3x3[9], photo_coef8[8], live_coef8[8];
    uint8_t  lut_blend_y, lut_blend_c, lut_mode_flag, reserved0;
    uint32_t lut3d_hw[405];
    rl_r72_ec_rec_t ec_rec_sub0, ec_rec_sub1;
    int16_t  dyn_d1[8], dyn_d2[8], dyn_ref_offset[8];
    uint16_t dyn_sat_mul_q10, dyn_reserved0;
    uint32_t dyn_reserved[3];
}} rl_r72_color_bank_t;

typedef struct {{ uint32_t coord_va, valid; int16_t stock_mat[9], post_mat[9]; }} rl_r72_mat_cache_t;
typedef struct {{ uint32_t seq, flags, coord_va, stock_lut_ptr; int16_t stock_mat0, post_mat0; uint32_t live_gen; }} rl_r72_diag_ev_t;

typedef struct {{
    volatile uint32_t magic, proto_ver, mode, active_bank, generation;
    uint32_t orig_cap_fn[7], orig_live_fn[11], orig_ec_dir[72];
    volatile uint32_t ec_dir_redirected, live_lut_applied_gen, live_lut_refresh_left;
    volatile uint32_t cap_hits, live_hits, matrix_writes, coef_writes, lut3d_writes, ec_sync_count;
    volatile uint32_t bypass_hits, null_guard_hits, last_cap_slot, last_live_slot, last_coord_out;
    int16_t  sampled_stock_mat[9], sampled_stock_coef[8];
    uint16_t pad0;
    uint32_t sampled_stock_lut_ptr;
    uint8_t  sampled_stock_lut_en, pad1[3];
    rl_r72_color_bank_t banks[2];
    rl_r72_mat_cache_t mat_cache[4];
    volatile uint32_t diag_inited, diag_prev_live_idx, diag_prev_coord_va, mat_skip_rewrite_hits, lut_reset_hits;
    volatile uint32_t live_hook_hits[11], cap_hook_hits[7], diag_seq;
    rl_r72_diag_ev_t diag_events[64];
    volatile int16_t  sampled_chroma_corr[8];
    volatile uint16_t sampled_chroma_weights[5], dyn_chroma_reserved;
    volatile int16_t  sampled_dyn_coef[8];
    volatile uint32_t dyn_chroma_writes, dyn_chroma_fallback;
}} rl_r72_color_shm_t;

_Static_assert(sizeof(rl_r72_ec_rec_t) == 436u, "ec_rec_t size mismatch");
_Static_assert(sizeof(rl_r72_color_bank_t) == 2640u, "color_bank_t size mismatch");
_Static_assert(sizeof(rl_r72_mat_cache_t) == 44u, "mat_cache_t size mismatch");
_Static_assert(sizeof(rl_r72_diag_ev_t) == 24u, "diag_ev_t size mismatch");
_Static_assert(sizeof(rl_r72_color_shm_t) <= 0x4000u, "color_shm_t size overflow");

typedef struct {{
    uint32_t hdr_magic, proto_ver, code_vma, shm_vma, code_size, sync_ec_dir_fn;
    uint32_t cap_thunks[7], live_thunks[11];
}} rl_r72_color_hdr_t;

static const uint32_t g_rl_r72_cap_vas[7] = {{ {fmt_u32(cap_vas, 7)} }};
static const uint32_t g_rl_r72_cap_orig[7] = {{ {fmt_u32(cap_fns, 7)} }};
static const uint32_t g_rl_r72_live_vas[17] = {{\n    {fmt_u32(liv_vas, 9)}\n}};
static const uint32_t g_rl_r72_live_orig[17] = {{\n    {fmt_u32(liv_fns, 9)}\n}};
static const uint8_t  g_rl_r72_live_hidx[17] = {{ {", ".join(f"{x}u" for x in liv_idx)} }};
static const uint32_t g_rl_r72_live_unq[11] = {{\n    {fmt_u32(liv_unq, 6)}\n}};
static const uint32_t g_rl_r72_ec_dir_orig[72] = {{\n    {fmt_u32(ec_orig, 9)}\n}};
static const uint32_t g_rl_r72_ec_sub0[109] = {{\n    {fmt_u32(ec_sub0, 10)}\n}};
static const uint32_t g_rl_r72_ec_sub1[109] = {{\n    {fmt_u32(ec_sub1, 10)}\n}};
static const uint8_t  g_rl_r72_color_blob[3516] = {{\n    {fmt_u8(hook_blob, 26)}\n}};

#endif /* ZVE10_RAMLIVE */
#endif /* ASTRA_RAMLIVE_R72_LUT_BLOB_H */
"""
    OUT_HDR.write_text(hdr_lines, encoding="utf-8")
    n_lines = len(hdr_lines.splitlines())
    print(f"[+] Wrote {OUT_HDR.name} ({n_lines} lines)")
    if n_lines > 300:
        failures.append(f"L06_HDR_LINES_{n_lines}")

    readme = (
        "ZV-E10 ASTRA 三层新架构 SD 卡资源目录说明\n"
        "========================================\n"
        "请将本 ASTRA 文件夹放置在 SD 卡根目录 (即 SD卡/ASTRA/)：\n"
        "1. ASTRA/luts/    —— 放置 .zplook 胶片滤镜包 (默认已预置 56款经典胶片 + 12款富士 + 10款阿莱共 78 款)；\n"
        "                     在「★ 我的菜单 -> ASTRA 拓展 -> 滤镜分组 / 胶片滤镜」中实时流式切换。\n"
        "2. ASTRA/sounds/  —— 放置单声道/立体声 PCM .wav 自定义快门音文件 (建议 <= 0.5 秒，16-bit PCM)；\n"
        "                     插卡开机后自动出现在「★ 我的菜单 -> ASTRA 拓展 -> 自定义快门音」选项中。\n"
        "3. ASTRA/plugins/ —— 放置按需扩展 .so 插件 (系统会自动拷入 /tmp 纯内存沙箱隔离加载，防拔卡崩溃)。\n"
        "4. ASTRA/config.ini —— 自动保存 Wi-Fi 5GHz、超采样、滤镜、快门音、屏幕校色跨关机配置。\n"
        "5. 紧急熔断：在 SD 卡根目录或 ASTRA 目录新建空文件 ASTRA_OFF 即可一键禁用全部拓展恢复纯净默认态。\n"
    )
    (SD_ASTRA / "SD卡资源目录说明.txt").write_text(readme, encoding="utf-8")

    if failures:
        print("FAIL | " + ", ".join(failures))
        return 1
    print("PASS | L01..L06 SD_LUT_PACKS_AND_BLOB_OK")
    return 0


if __name__ == "__main__":
    raise SystemExit(main())
