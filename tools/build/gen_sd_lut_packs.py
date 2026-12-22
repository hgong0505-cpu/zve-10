#!/usr/bin/env python3
# -*- coding: utf-8 -*-
"""
SPDX-License-Identifier: GPL-3.0-only
Extracts ZPLOOK01 V1/V2 assets, 7004B LIRO hook blob & stock perm table from
nolan2628/ZVE10-Plugin (GPL-3.0): https://github.com/nolan2628/ZVE10-Plugin

这段代码证明什么：
1. 从 ZVE10-Plugin 最新源码提取 V2 滤镜包 (01_default_67.zplook 67款 + 04_vlog_alchemy_11.zplook 11款)
   并校验保留的 V1 滤镜包 (02_fuji_12.zplook / 03_arri_10.zplook)，逐包逐条校验魔数、V1/V2 版本、条目与整包 CRC32；
2. 对照本机 firmware/backup/nflasha3.bin (+0x14000, PA 0x035C6000) 校验 LIRO VTable A(7)、VTable B(17)、
   EC_Dir(72)、3D LUT 405 项置换表 (0x63ED54FE) 与 0x63B024B5 色度函数前言 100% 匹配；
3. 自动拆分生成 <= 300 行的 src/astra_ramlive_r72_lut_blob.h (16KiB 新版 SHM + 置换表) 与
   src/astra_ramlive_r72_lut_code.h (7004B 最新 freestanding Thumb-2 钩子，含 #80/#125/LRU 修复)。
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
OUT_CODE = ROOT / "src" / "astra_ramlive_r72_lut_code.h"

failures: list[str] = []


def parse_c_u8_array(text: str, name: str) -> bytes:
    m = re.search(rf"{re.escape(name)}\s*\[[^\]]*\]\s*=\s*\{{([^}}]+)\}}", text)
    if not m: raise ValueError(f"missing array {name}")
    return bytes(int(x, 0) for x in re.findall(r"0x[0-9a-fA-F]+|\b\d+\b", m.group(1)))

def parse_c_int_array(text: str, name: str) -> list[int]:
    m = re.search(rf"{re.escape(name)}\s*\[[^\]]*\]\s*=\s*\{{([^}}]+)\}}", text)
    if not m: raise ValueError(f"missing array {name}")
    return [int(x.rstrip("uU"), 0) for x in re.findall(r"0x[0-9a-fA-F]+[uU]?|\b\d+[uU]?\b", m.group(1))]


def verify_zplook_bundle(tag: str, blob: bytes, exp_cnt: int | None = None) -> list[str]:
    names: list[str] = []
    if len(blob) < 28 or blob[:8] != b"ZPLOOK01":
        failures.append(f"{tag}:BAD_MAGIC")
        return names
    ver, cnt, esz, _ = struct.unpack_from("<IIII", blob, 8)
    ok_ver = (ver == 1 and esz == 2604) or (ver == 2 and esz == 2656)
    if not ok_ver or cnt == 0 or (exp_cnt is not None and cnt != exp_cnt) or len(blob) != 24 + cnt * esz + 4:
        failures.append(f"{tag}:HDR_MISMATCH(v={ver},c={cnt},esz={esz},sz={len(blob)})")
        return names
    bcrc = struct.unpack_from("<I", blob, len(blob) - 4)[0]
    if (zlib.crc32(blob[:-4]) & 0xFFFFFFFF) != bcrc:
        failures.append(f"{tag}:BUNDLE_CRC")
    for i in range(cnt):
        e = blob[24 + i * esz : 24 + (i + 1) * esz]
        ecrc = struct.unpack_from("<I", e, esz - 4)[0]
        if (zlib.crc32(e[:-4]) & 0xFFFFFFFF) != ecrc:
            failures.append(f"{tag}:ENTRY_{i}_CRC")
        nm = e[32:96].split(b"\x00", 1)[0].decode("utf-8", "replace")
        names.append(nm)
    return names


def main() -> int:
    ap = argparse.ArgumentParser(description="生成或核验 ZPLOOK01 V1/V2 胶片滤镜包与 7004B LIRO 钩子")
    ap.add_argument("--zvp-root", type=Path, default=Path(os.environ["ZVP_REPO_ROOT"]) if os.environ.get("ZVP_REPO_ROOT") else None)
    args = ap.parse_args()
    if args.zvp_root is None:
        for p in sorted(PAYLOAD_LUTS.glob("*.zplook")):
            nms = verify_zplook_bundle(p.name, p.read_bytes())
            print(f"[+] verified {p.name:28s} looks={len(nms):2d}")
        print("FAIL | " + ", ".join(failures) if failures else "PASS | EXISTING_ZPLOOK_BUNDLES_VERIFIED")
        return 1 if failures else 0

    blob_txt = (args.zvp_root / "include" / "zvp_color_blob.h").read_text(encoding="utf-8")
    stock_txt = (args.zvp_root / "include" / "zvp_color_stock_tables.h").read_text(encoding="utf-8")

    for d in (SD_ASTRA / "luts", SD_ASTRA / "sounds", SD_ASTRA / "plugins", PAYLOAD_LUTS):
        d.mkdir(parents=True, exist_ok=True)

    # 移除已被 67 款 V2 默认包替代的旧 56 款默认包，避免滤镜分组重复
    for stale_dir in (SD_ASTRA / "luts", PAYLOAD_LUTS):
        stale = stale_dir / "01_default_56.zplook"
        if stale.exists():
            stale.unlink()

    v2_packs = [
        ("01_default_67.zplook",      args.zvp_root / "assets" / "lut" / "zvp_default.zplook",         67),
        ("04_vlog_alchemy_11.zplook", args.zvp_root / "assets" / "lut" / "zvp_vlog_alchemy_11.zplook", 11),
    ]
    for fname, src_p, exp_cnt in v2_packs:
        raw = src_p.read_bytes()
        nms = verify_zplook_bundle(fname, raw, exp_cnt)
        (SD_ASTRA / "luts" / fname).write_bytes(raw)
        (PAYLOAD_LUTS / fname).write_bytes(raw)
        print(f"[+] {fname:28s} {len(raw):7d} B  V2 looks={len(nms):2d}  sample={nms[:3]}")

    # 校验并同步既有的 V1 富士/阿莱扩展包
    for fn, cnt in (("02_fuji_12.zplook", 12), ("03_arri_10.zplook", 10)):
        p = PAYLOAD_LUTS / fn
        if p.is_file():
            raw = p.read_bytes()
            nms = verify_zplook_bundle(fn, raw, cnt)
            (SD_ASTRA / "luts" / fn).write_bytes(raw)
            print(f"[+] {fn:28s} {len(raw):7d} B  V1 looks={len(nms):2d}  sample={nms[:3]}")

    hook_blob = parse_c_u8_array(blob_txt, "g_zvp_color_hook_blob")
    if len(hook_blob) != 7004 or hook_blob[:4] != b"HCPZ":
        failures.append(f"L01_HOOK_BLOB_HDR(len={len(hook_blob)})")

    av = (ROOT / "firmware" / "backup" / "nflasha3.bin").read_bytes()
    cap_vas = parse_c_int_array(stock_txt, "g_zvp_stock_cap_slot_vas")
    cap_fns = parse_c_int_array(stock_txt, "g_zvp_stock_cap_orig_fn")
    liv_vas = parse_c_int_array(stock_txt, "g_zvp_stock_live_slot_vas")
    liv_fns = parse_c_int_array(stock_txt, "g_zvp_stock_live_slot_orig_fn")
    liv_idx = parse_c_int_array(stock_txt, "g_zvp_stock_live_slot_hook_idx")
    liv_unq = parse_c_int_array(stock_txt, "g_zvp_stock_live_unique_orig")
    ec_orig = parse_c_int_array(stock_txt, "g_zvp_stock_ec_dir_orig")
    ec_sub0 = parse_c_int_array(stock_txt, "g_zvp_stock_ec_gamma_sub0")
    ec_sub1 = parse_c_int_array(stock_txt, "g_zvp_stock_ec_gamma_sub1")
    lut_perm = parse_c_int_array(stock_txt, "g_zvp_stock_lut3d_perm")

    rd_av32 = lambda va: struct.unpack_from("<I", av, 0x14000 + (va - 0x635C6000))[0]
    rd_av16 = lambda va: struct.unpack_from("<H", av, 0x14000 + (va - 0x635C6000))[0]
    if rd_av32(0x63B024B4) != 0xB510680A: failures.append("L02_CHROMA_PROLOGUE")
    for i, (va, fn) in enumerate(zip(cap_vas, cap_fns)):
        if rd_av32(va) != fn: failures.append(f"L03_CAP_VT_{i}")
    for i, (va, fn) in enumerate(zip(liv_vas, liv_fns)):
        if rd_av32(va) != fn: failures.append(f"L04_LIVE_VT_{i}")
    for i, fn in enumerate(ec_orig):
        if rd_av32(0x645F5C28 + i * 4) != fn: failures.append(f"L05_EC_DIR_{i}")
    if len(lut_perm) != 405 or any(rd_av16(0x63ED54FE + i * 2) != lut_perm[i] for i in range(405)):
        failures.append("L06_LUT3D_PERM")
    print("[+] Verified 7 CC_Cap + 17 CC_MonLV + 72 EC_Dir + 405 LUT3D perm against nflasha3.bin!")
    fmt_u8 = lambda a, c=32: ",\n    ".join(", ".join(f"0x{b:02x}u" for b in a[i:i+c]) for i in range(0, len(a), c))
    fmt_u16 = lambda a, c=20: ",\n    ".join(", ".join(f"{v:3d}u" for v in a[i:i+c]) for i in range(0, len(a), c))
    fmt_u32 = lambda a, c=9: ",\n    ".join(", ".join(f"0x{v:08x}u" for v in a[i:i+c]) for i in range(0, len(a), c))

    hdr_lines = f"""#ifndef ASTRA_RAMLIVE_R72_LUT_BLOB_H
#define ASTRA_RAMLIVE_R72_LUT_BLOB_H
/*
 * SPDX-License-Identifier: GPL-3.0-only
 * Derived from nolan2628/ZVE10-Plugin (GPL-3.0): https://github.com/nolan2628/ZVE10-Plugin
 * astra_ramlive_r72_lut_blob.h —— R72v2 LIRO 16KiB 共享内存 ABI、原厂 VTable/EC_Dir 基线与 405 项 3D LUT 置换表
 * 这段代码证明什么：
 *   本表全部 7+17 个 CC VTable、72 项 EC_Dir、405 项 3D LUT 置换表 (0x63ED54FE) 与 0x63B024B5 前言均经本机 nflasha3.bin 核验。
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
    uint8_t  lut_blend_y, lut_blend_c, lut_mode_flag, lut_bypass_hi;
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
    /* 16 槽 LRU 防连乘扩展、BYPASS 还原与 #80 零表 SRAM 冲洗（前 7620B 偏移不变） */
    rl_r72_mat_cache_t mat_cache_ext[12];
    volatile uint32_t  mat_cache_lru[16], mat_cache_clock;
    volatile uint32_t  coord_lut_gen[16], coord_stock_lut_ptr[16];
    volatile uint8_t   coord_lut_refresh[16], coord_lut_dirty[16], coord_stock_lut_bytes[16][5], coord_lut_pad[16];
    volatile int16_t   coord_stock_coef8[16][8], coord_post_coef8[16][8];
    volatile uint8_t   coord_coef_dirty[16];
    volatile uint32_t  hw_lut3d_dirty, hw_lut3d_flush_left, hw_lut3d_stock_nudges, hw_lut3d_bypass_tries;
    uint32_t           zero_lut3d_hw[405];
}} rl_r72_color_shm_t;

_Static_assert(sizeof(rl_r72_ec_rec_t) == 436u, "ec_rec_t size mismatch");
_Static_assert(sizeof(rl_r72_color_bank_t) == 2640u, "color_bank_t size mismatch");
_Static_assert(sizeof(rl_r72_mat_cache_t) == 44u, "mat_cache_t size mismatch");
_Static_assert(sizeof(rl_r72_diag_ev_t) == 24u, "diag_ev_t size mismatch");
_Static_assert(__builtin_offsetof(rl_r72_color_shm_t, dyn_chroma_fallback) == 7616u, "shm prefix mismatch");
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
static const uint16_t g_rl_r72_lut3d_perm[405] = {{\n    {fmt_u16(lut_perm, 20)}\n}};

#endif /* ZVE10_RAMLIVE */
#endif /* ASTRA_RAMLIVE_R72_LUT_BLOB_H */
"""

    code_lines = f"""#ifndef ASTRA_RAMLIVE_R72_LUT_CODE_H
#define ASTRA_RAMLIVE_R72_LUT_CODE_H
/*
 * SPDX-License-Identifier: GPL-3.0-only
 * Derived from nolan2628/ZVE10-Plugin (GPL-3.0): https://github.com/nolan2628/ZVE10-Plugin
 * astra_ramlive_r72_lut_code.h —— R72v2 7004B LIRO freestanding Thumb-2 色彩钩子二进制 (load @ PA 0x04724000)
 * 这段代码证明什么：
 *   完整同步上游 16 槽 LRU 防连乘、录像横线防护、#80 BYPASS 零表 SRAM 冲洗与 #125 稳态零 DMA 风暴修复。
 */
#ifdef ZVE10_RAMLIVE
#include <stdint.h>

static const uint8_t g_rl_r72_color_blob[{len(hook_blob)}] = {{
    {fmt_u8(hook_blob, 32)}
}};

#endif /* ZVE10_RAMLIVE */
#endif /* ASTRA_RAMLIVE_R72_LUT_CODE_H */
"""
    OUT_HDR.write_text(hdr_lines, encoding="utf-8")
    OUT_CODE.write_text(code_lines, encoding="utf-8")
    n_hdr, n_code = len(hdr_lines.splitlines()), len(code_lines.splitlines())
    print(f"[+] Wrote {OUT_HDR.name} ({n_hdr} lines) & {OUT_CODE.name} ({n_code} lines)")
    if n_hdr > 300:
        failures.append(f"L07_HDR_LINES_{n_hdr}")
    if n_code > 300:
        failures.append(f"L08_CODE_LINES_{n_code}")

    readme = (
        "ZV-E10 ASTRA 三层新架构 SD 卡资源目录说明\n"
        "========================================\n"
        "请将本 ASTRA 文件夹放置在 SD 卡根目录 (即 SD卡/ASTRA/)：\n"
        "1. ASTRA/luts/    —— 放置 .zplook V1/V2 胶片滤镜包 (默认预置 67款新版滤镜 + 12款富士 + 10款阿莱 + 11款 V-Log 炼金共 100 款)；\n"
        "                     在「★ 我的菜单 -> ASTRA 影像拓展 -> 滤镜分组 / 胶片滤镜」中实时流式切换。\n"
        "2. ASTRA/sounds/  —— 放置单声道/立体声 PCM .wav 自定义快门音文件 (建议 <= 0.5 秒，16-bit PCM)。\n"
        "3. ASTRA/FCOLOR.TXT 或 FALSECOLOR.TXT —— 可选自定义仅监看伪色 IRE / 肤色容差阈值配置文件。\n"
        "4. ASTRA/FLOG.CSV 与 VMETA.TXT —— 开启拍照滤镜记录 / 录像元数据记录后自动写入。\n"
        "5. ASTRA/config.ini —— 自动保存 Wi-Fi 5GHz、超采样、滤镜、AWB/RAW、校色/监看、录像锁定跨关机配置。\n"
        "6. 紧急熔断：在 SD 卡根目录或 ASTRA 目录新建空文件 ASTRA_OFF 即可一键禁用全部拓展恢复纯净默认态。\n"
    )
    (SD_ASTRA / "SD卡资源目录说明.txt").write_text(readme, encoding="utf-8")

    if failures:
        print("FAIL | " + ", ".join(failures))
        return 1
    print("PASS | L01..L08 SD_LUT_V2_PACKS_AND_7004B_BLOB_OK")
    return 0


if __name__ == "__main__":
    raise SystemExit(main())
