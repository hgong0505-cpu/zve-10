#!/usr/bin/env python3
"""
这段代码证明什么：
  一键编译 ZV-E10 安全固化套件全部产物（appFwBoot_ramlive.so、libobj_c1_patch_gen.h、c1.so、astra_solidify_tx），
  并在本地完成 S01..S10 全矩阵防砖与 ABI 自检：
  - S01: build_ramlive.py (M01..M09) 全绿通过；
  - S02: c1.so ARMv7 ABI、单导出 c1_go 与 GLIBC_2.4 上限校验；
  - S03: libobj_c1_trampoline.S 跳板体 <=184 B 单页闭合且三处目标页在 WBI1 中均为纯 Clean 页 (dirty_in_wbi=False)；
  - S04: 原厂 libObj.so (21,305,528 B) 与 viewUnified4.so 黄金哈希核验及 apply->revert 字节级对称还原验证；
  - S05: astra_solidify_tx 事务器 ET_EXEC ARMv7 ABI 校验；
  - S06: 新增固化产物外部符号 100% 绑定真机基础库 GLIBC_2.4（零 __isoc99 / 零高版本符号）；
  - S07: 全产物零写入 /setting 分区、零写打开 /dev/nflasha3 /dev/nflasha5 /dev/nflasha7 红线核验；
  - S08: 六重防砖逃生门禁、PLAY+DELETE+C1 免电脑复位与 /log/astra_g5/luts 持久滤镜路径完整编入核验；
  - S09: 3 组 78 款 .zplook 滤镜包与 2 组默认快门音 WAV 魔数核验；
  - S10: 固化相关源码与脚本全部 <= 300 行且 solidify_deploy.py self-test 离线自检通过。
"""
from __future__ import annotations

import hashlib
import io
import subprocess
import sys
from pathlib import Path
from elftools.elf.elffile import ELFFile

ROOT = Path(__file__).resolve().parents[2]
SRC = ROOT / "src"
OUT = ROOT / "build_out"
PAYLOAD = ROOT / "tools" / "flash" / "camtool" / "payload"
sys.path.insert(0, str(ROOT / "tools" / "build"))
sys.path.insert(0, str(ROOT / "tools" / "flash"))

from build_ramlive import TARGET_EFLAGS, inspect_elf, patch_eflags  # noqa: E402
from ext2_read import Ext2Reader  # noqa: E402
from solidify_deploy import (  # noqa: E402
    LUT_PACKS, ORIG_LIBOBJ_SHA256, ORIG_LIBOBJ_SIZE, ORIG_V4_SHA256, ORIG_V4_SIZE, SND_PACKS,
)

checks: list[tuple[str, bool, str]] = []


def rec(cid: str, ok: bool, msg: str) -> None:
    checks.append((cid, ok, msg))
    print(f"  [{'OK' if ok else 'FAIL'}] {cid}: {msg}")


def _c_arr(data: bytes) -> str:
    return "{ " + ", ".join(f"0x{b:02x}u" for b in data) + " }"


def generate_libobj_patch_header(raw_obj: bytes) -> tuple[Path, list[tuple[int, bytes, bytes]], int]:
    OUT.mkdir(exist_ok=True)
    elf_tmp = OUT / "_tramp_gen.elf"
    ld_tmp = OUT / "_tramp_gen.ld"
    hdr_out = OUT / "libobj_c1_patch_gen.h"
    ld_tmp.write_text("SECTIONS { . = 0x109d94; .text : { *(.text*) } }\n", encoding="ascii")
    try:
        subprocess.run(
            [
                sys.executable, "-m", "ziglang", "cc", "-target", "arm-linux-gnueabi.2.4",
                "-mcpu=cortex_a9", "-nostdlib", f"-Wl,-T,{ld_tmp}",
                "-o", str(elf_tmp), str(SRC / "libobj_c1_trampoline.S"),
            ],
            check=True,
        )
        ef = ELFFile(io.BytesIO(elf_tmp.read_bytes()))
        txt = ef.get_section_by_name(".text")
        base = txt["sh_addr"]
        tdata = txt.data()
        syms = {s.name: (s["st_value"] & ~1) for s in ef.get_section_by_name(".symtab").iter_symbols() if s.name}
        stub_len = syms["stub_end_marker"] - syms["stub_from_direct"]
        sites = [
            (0x11FD46, raw_obj[0x11FD46:0x11FD4A], tdata[0x11FD46 - base : 0x11FD4A - base]),
            (0x11FE50, raw_obj[0x11FE50:0x11FE54], tdata[0x11FE50 - base : 0x11FE54 - base]),
            (0x167F48, raw_obj[0x167F48 : 0x167F48 + stub_len], tdata[0x167F48 - base : 0x167F48 - base + stub_len]),
        ]
    finally:
        elf_tmp.unlink(missing_ok=True)
        ld_tmp.unlink(missing_ok=True)

    lines = [
        "#ifndef LIBOBJ_C1_PATCH_GEN_H",
        "#define LIBOBJ_C1_PATCH_GEN_H",
        "#include <stddef.h>",
        "#include <stdint.h>",
        f"#define LIBOBJ_EXPECT_SIZE {len(raw_obj)}ULL",
        f'#define LIBOBJ_ORIG_SHA256 "{ORIG_LIBOBJ_SHA256}"',
        "#define LIBOBJ_SITE_COUNT 3u",
        "typedef struct {",
        "    uint32_t offset; uint32_t len;",
        "    uint8_t ctx_before[8]; uint8_t ctx_after[8];",
        "    const uint8_t *orig; const uint8_t *patch;",
        "} libobj_patch_site_t;",
    ]
    struct_rows = []
    for idx, (off, ob, pb) in enumerate(sites):
        cb = raw_obj[off - 8 : off]
        ca = raw_obj[off + len(ob) : off + len(ob) + 8]
        lines.append(f"static const uint8_t g_site{idx}_orig[{len(ob)}] = {_c_arr(ob)};")
        lines.append(f"static const uint8_t g_site{idx}_patch[{len(pb)}] = {_c_arr(pb)};")
        struct_rows.append(
            f"    {{ 0x{off:06x}u, {len(ob)}u, {_c_arr(cb)}, {_c_arr(ca)}, g_site{idx}_orig, g_site{idx}_patch }}"
        )
    lines.append("static const libobj_patch_site_t g_libobj_sites[LIBOBJ_SITE_COUNT] = {")
    lines.append(",\n".join(struct_rows))
    lines.append("};")
    lines.append("#endif")
    hdr_out.write_text("\n".join(lines) + "\n", encoding="utf-8")
    return hdr_out, sites, stub_len


def build_solidify_binaries() -> tuple[Path, Path]:
    c1_out = OUT / "c1.so"
    tx_out = PAYLOAD / "astra_solidify_tx"
    cmds = [
        (
            c1_out,
            [
                sys.executable, "-m", "ziglang", "cc", "-target", "arm-linux-gnueabi.2.4",
                "-mcpu=cortex_a9", "-mthumb", "-shared", "-fPIC", "-O2", "-s",
                "-Wall", "-Wextra", "-fvisibility=hidden",
                "-Wl,-z,lazy", "-Wl,-z,norelro", "-Wl,-z,max-page-size=0x1000",
                "-Wl,-soname,c1.so", "-o", str(c1_out), str(SRC / "astra_c1_trig.c"), "-ldl",
            ],
        ),
        (
            tx_out,
            [
                sys.executable, "-m", "ziglang", "cc", "-target", "arm-linux-gnueabi.2.4",
                "-mcpu=cortex_a9", "-mthumb", "-O2", "-s", "-Wall", "-Wextra",
                "-I", str(OUT), "-I", str(SRC),
                "-no-pie", "-fno-PIE", "-Wl,-z,norelro", "-Wl,-z,max-page-size=0x1000",
                "-o", str(tx_out), str(SRC / "astra_solidify_tx.c"),
            ],
        ),
    ]
    for out_p, cmd in cmds:
        print("[*]", " ".join(cmd))
        subprocess.run(cmd, check=True)
        old, new = patch_eflags(out_p)
        sha = hashlib.sha256(out_p.read_bytes()).hexdigest()
        print(f"[+] {out_p.name:24s} {out_p.stat().st_size:8d} B  e_flags=0x{old:08x}->0x{new:08x}  sha256={sha}")
    return c1_out, tx_out


def main() -> int:
    print("=== Step 1: 构建并核验 appFwBoot_ramlive.so ===")
    r_rl = subprocess.run([sys.executable, str(ROOT / "tools" / "build" / "build_ramlive.py")], capture_output=True, text=True, encoding="utf-8", errors="replace")
    print(r_rl.stdout.strip())
    if r_rl.returncode != 0:
        print(r_rl.stderr)
    rec("S01", r_rl.returncode == 0 and "PASS |" in r_rl.stdout, f"build_ramlive.py M01..M09 全通过 (rc={r_rl.returncode})")

    r15 = Ext2Reader(ROOT / "firmware" / "backup" / "nflasha15.bin")
    raw_obj = r15.read_file(r15.lookup("/lib/libObj.so"))
    raw_v4 = r15.read_file(r15.lookup("/lib/viewUnified4.so"))
    r15.close()

    print("\n=== Step 2: 生成 libObj C1 跳板表并构建 c1.so 与 astra_solidify_tx ===")
    _, sites, stub_len = generate_libobj_patch_header(raw_obj)
    c1_out, tx_out = build_solidify_binaries()
    boot_out = OUT / "appFwBoot_ramlive.so"

    print("\n=== Step 3: ZV-E10 安全固化全矩阵防砖校验 (S02..S10) ===")
    ic1 = inspect_elf(c1_out)
    itx = inspect_elf(tx_out)
    iboot = inspect_elf(boot_out)

    c1_exp = sorted(s for s in ic1["exports"] if s not in ("_init", "_fini"))
    ok2 = (
        ic1["etype"] == "ET_DYN" and ic1["eflags"] == TARGET_EFLAGS
        and not ic1["bad_ver"] and c1_exp == ["c1_go"] and ic1["size"] < 32768
    )
    rec("S02", ok2, f"c1.so ({ic1['size']} B) 导出={c1_exp} SONAME={ic1['sonames']} bad_ver={ic1['bad_ver']}")

    ef_obj = ELFFile(io.BytesIO(raw_obj))
    dirty_pages = {r["r_offset"] & ~0xFFF for r in ef_obj.get_section_by_name(".rel.dyn").iter_relocations()}
    touched_pages = {(off & ~0xFFF) for off, ob, _ in sites} | {((off + len(ob) - 1) & ~0xFFF) for off, ob, _ in sites}
    dirty_hits = sorted(hex(p) for p in touched_pages if p in dirty_pages)
    ok3 = (stub_len <= 184 and not dirty_hits)
    rec("S03", ok3, f"跳板体 {stub_len} B (<=184 B 单页闭合) 且目标页 {sorted(hex(p) for p in touched_pages)} WBI1 脏页冲突={dirty_hits}")

    sha_obj = hashlib.sha256(raw_obj).hexdigest()
    sha_v4 = hashlib.sha256(raw_v4).hexdigest()
    buf = bytearray(raw_obj)
    for off, _, pb in sites:
        buf[off : off + len(pb)] = pb
    sha_patched = hashlib.sha256(buf).hexdigest()
    for off, ob, _ in sites:
        buf[off : off + len(ob)] = ob
    sha_reverted = hashlib.sha256(buf).hexdigest()
    ok4 = (
        sha_obj == ORIG_LIBOBJ_SHA256 and len(raw_obj) == ORIG_LIBOBJ_SIZE
        and sha_patched != sha_obj and sha_reverted == ORIG_LIBOBJ_SHA256
        and sha_v4 == ORIG_V4_SHA256 and len(raw_v4) == ORIG_V4_SIZE
    )
    rec("S04", ok4, f"原厂 libObj ({len(raw_obj):,} B) apply->revert 对称还原 100% 吻合且 viewUnified4 哈希一致")

    ok5 = itx["etype"] == "ET_EXEC" and itx["eflags"] == TARGET_EFLAGS and not itx["bad_ver"]
    rec("S05", ok5, f"astra_solidify_tx ({itx['size']} B) ET_EXEC ARMv7 ABI 正常 bad_ver={itx['bad_ver']}")

    bad_bind = ic1["bad_bind"] + itx["bad_bind"]
    bad_iso = [u for u in (ic1["undef"] + itx["undef"]) if "__isoc99" in u]
    rec("S06", not bad_bind and not bad_iso,
        f"新增固化二进制全部 {len(ic1['undef']) + len(itx['undef'])} 个外部符号 100% 绑定真机 GLIBC_2.4 (违规={bad_bind})")

    tx_src = (SRC / "astra_solidify_tx.c").read_text(encoding="utf-8")
    bad_flash = []
    for tag, blob in [("c1", ic1["raw"]), ("tx", itx["raw"])]:
        if b"/setting" in blob:
            bad_flash.append(f"{tag}:/setting")
        for part in (b"nflasha3", b"nflasha7", b"0x2C000", b"0x2c000"):
            if part in blob:
                bad_flash.append(f"{tag}:{part.decode()}")
    if b"/dev/nflasha5" in ic1["raw"] or b"/dev/nflasha5" in iboot["raw"]:
        bad_flash.append("c1_or_boot:nflasha5")
    if itx["raw"].count(b"nflasha5") != 1 or "open(ASTRA_WBI1_DEV, O_RDONLY)" not in tx_src:
        bad_flash.append("tx:nflasha5_not_strictly_rdonly")
    rec("S07", not bad_flash, f"零 /setting 写入、零 nflasha3/a7 引用、nflasha5 严格只读验魔数 (异常={bad_flash})")

    need_gates = [
        b"GATE0_STAY_G4", b"GATE1A_DISABLED", b"GATE1B_SD_OFF", b"GATE1C_RESCUE_KEY",
        b"GATE2_USB_HOST", b"GATE3_ASSETS", b"GATE4_AUTO_FUSE", b"RL_AUTO_HEALTHY",
        b"AUTO_STAGE2_LOAD_START", b"B:/ASTRA/luts", b"/log/astra_g5/luts",
        b"B:/ASTRA/sounds", b"/log/astra_g5/sounds", b"/log/astra_state/fail_v2",
    ]
    miss_g = [g.decode() for g in need_gates if g not in iboot["raw"]]
    rec("S08", (not miss_g) and iboot["size"] < 460000,
        f"六重门禁 + C1 熔断复位提示 + 滤镜与快门音双引擎编入 (size={iboot['size']} B, 缺={miss_g})")

    lut_ok = all((PAYLOAD / "luts" / fn).is_file() and (PAYLOAD / "luts" / fn).read_bytes()[:8] == b"ZPLOOK01" for fn in LUT_PACKS)
    snd_ok = all((PAYLOAD / "sounds" / fn).is_file() and (PAYLOAD / "sounds" / fn).read_bytes()[:4] == b"RIFF" for fn in SND_PACKS)
    rec("S09", lut_ok and snd_ok, f"3 组 78 款滤镜包 + 2 组默认快门音 WAV 兜底资产校验 (luts={lut_ok}, snds={snd_ok})")

    solidify_files = [
        SRC / "astra_ramlive_autostart.h", SRC / "astra_ramlive_ctrl.h",
        SRC / "astra_ramlive_r37_ui60.h", SRC / "astra_ramlive_r40_snd_data.h",
        SRC / "astra_ramlive_r43_sdwav.h", SRC / "astra_ramlive_r44_pb_sht.h",
        SRC / "astra_ramlive_r70_seed.h", SRC / "astra_ramlive_r70_sdcore.h",
        SRC / "astra_ramlive_r72_lut.h", SRC / "astra_ramlive_r77_pwrsave.h",
        SRC / "astra_ramlive_r78_shutter.h", SRC / "astra_ramlive_r79_wake_orient.h",
        SRC / "astra_c1_trig.c", SRC / "libobj_c1_trampoline.S", SRC / "astra_solidify_tx.c",
        ROOT / "tools" / "flash" / "solidify_deploy.py",
        ROOT / "tools" / "build" / "gen_default_sounds.py",
        ROOT / "tools" / "build" / "verify_solidify_runtime.py",
        ROOT / "tools" / "build" / "verify_r79_wake_orient.py",
        Path(__file__),
    ]
    over = [f"{p.name}({len(p.read_text(encoding='utf-8').splitlines())})" for p in solidify_files if len(p.read_text(encoding="utf-8").splitlines()) > 300]
    r_st = subprocess.run([sys.executable, str(ROOT / "tools" / "flash" / "solidify_deploy.py"), "self-test"], capture_output=True, text=True, encoding="utf-8", errors="replace")
    rec("S10", (not over) and r_st.returncode == 0 and "PASS |" in r_st.stdout,
        f"全部 {len(solidify_files)} 个模块 <= 300 行 (超限={over}) 且 solidify_deploy.py self-test 通过")

    failed = [cid for cid, ok, _ in checks if not ok]
    print()
    if failed:
        print(f"FAIL | 共 {len(checks)} 项固化离线校验，失败 {len(failed)} 项: {', '.join(failed)}")
        return 1
    print(f"PASS | 共 {len(checks)} 项安全固化构建与防砖离线校验全部通过 (S01..S10)")
    return 0


if __name__ == "__main__":
    raise SystemExit(main())
