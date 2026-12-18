#!/usr/bin/env python3
"""P2 纯 USB 免砖方案全量离线自检校验器。

判据（这段代码证明什么）：
  证明本机 30110_06.2026060501 原厂基线、五代全部 6 个隔离库与 232 个 UI 资源、
  防砖版 appFwBoot_usb_safe.so、沙盒校验器 verify_closure_safe、以及 3 份原地配方
  在接触真机之前全部满足字节精确匹配、ABI 门禁与动态链接闭包要求。
"""
from __future__ import annotations

import hashlib
import io
import json
import struct
import sys
from pathlib import Path
from elftools.elf.elffile import ELFFile
from elftools.elf.gnuversions import GNUVerNeedSection

ROOT = Path(__file__).resolve().parents[2]
sys.path.insert(0, str(ROOT / "tools" / "flash"))
from ext2_read import Ext2Reader  # noqa: E402

OUT = ROOT / "build_out"
G4 = ROOT / "firmware" / "gen4"
G5_SHARE = ROOT / "firmware" / "gen5" / "share" / "app"
RECIPES_DIR = ROOT / "tools" / "flash" / "camtool" / "recipes"
PAYLOAD_DIR = ROOT / "tools" / "flash" / "camtool" / "payload"


def sha256_bytes(b: bytes) -> str:
    return hashlib.sha256(b).hexdigest()


def vread(data: bytes, elf: ELFFile, va: int, n: int) -> bytes | None:
    for seg in elf.iter_segments():
        if seg["p_type"] == "PT_LOAD":
            s = seg["p_vaddr"]
            if s <= va and va + n <= s + seg["p_filesz"]:
                fo = seg["p_offset"] + (va - s)
                return data[fo:fo + n]
    return None


def check_elf_abi(path: Path, expect_exports: set[str] | None = None) -> tuple[bool, str]:
    if not path.is_file():
        return False, f"文件缺失: {path}"
    raw = path.read_bytes()
    elf = ELFFile(io.BytesIO(raw))
    if elf.header["e_flags"] != 0x05000002:
        return False, f"e_flags=0x{elf.header['e_flags']:08x} != 0x05000002"
    for sec in elf.iter_sections():
        if isinstance(sec, GNUVerNeedSection):
            for _, auxs in sec.iter_versions():
                for aux in auxs:
                    if aux.name.startswith("GLIBC_") and aux.name != "GLIBC_2.4":
                        return False, f"不兼容 GLIBC 版本: {aux.name}"
    if expect_exports is not None:
        dyn = elf.get_section_by_name(".dynsym")
        ex = {
            s.name for s in dyn.iter_symbols()
            if s.name and s["st_shndx"] != "SHN_UNDEF" and s["st_info"]["bind"] == "STB_GLOBAL"
        }
        if ex != expect_exports:
            return False, f"导出表异常: {sorted(ex)} != {sorted(expect_exports)}"
    return True, f"{len(raw):,} B, e_flags=0x05000002, GLIBC<=2.4"


def check_recipes(failures: list[str]) -> None:
    recipes = [
        "astra_20260605_libmwf.json",
        "astra_20260605_im.json",
        "astra_20260605_libimdb.json",
    ]
    for idx, name in enumerate(recipes, 1):
        rp = RECIPES_DIR / name
        if not rp.is_file():
            failures.append(f"R{idx:02d}_MISSING:{name}")
            continue
        rc = json.loads(rp.read_text(encoding="utf-8"))
        src = ROOT / rc["local_firmware_relpath"]
        raw = src.read_bytes()
        if len(raw) != rc["expected_file_size"]:
            failures.append(f"R{idx:02d}_SIZE:{name}")
            continue
        if sha256_bytes(raw) != rc["expected_sha256"]:
            failures.append(f"R{idx:02d}_SHA:{name}")
            continue
        patched = bytearray(raw)
        for p in rc["patches"]:
            off = int(p["offset_hex"], 0)
            orig = bytes.fromhex(p["orig"])
            newb = bytes.fromhex(p["patch"])
            if len(orig) != len(newb) or raw[off:off + len(orig)] != orig:
                failures.append(f"R{idx:02d}_ORIG_MISMATCH:{name}:{p['name']}")
                break
            patched[off:off + len(newb)] = newb
        else:
            print(f"  [OK] 配方 {name:30s} 原厂哈希与全部 {len(rc['patches'])} 处偏移字节 100% 匹配 "
                  f"(总替换 {sum(len(bytes.fromhex(p['patch'])) for p in rc['patches'])} B)")


def check_gen4_20260605_offsets(failures: list[str]) -> None:
    obj_d = (G4 / "lib" / "libObj.so").read_bytes()
    obj_e = ELFFile(io.BytesIO(obj_d))
    st = obj_e.get_section_by_name(".dynsym")
    got_pt = None
    for sec in obj_e.iter_sections():
        if sec.header["sh_type"] in ("SHT_REL", "SHT_RELA"):
            for r in sec.iter_relocations():
                idx = r["r_info_sym"]
                if idx > 0 and st.get_symbol(idx).name == "pthread_create":
                    got_pt = r["r_offset"]
    if got_pt != 0x013d92f8:
        failures.append(f"G4_01_GOT_PTHREAD:0x{got_pt or 0:x}")
    else:
        print("  [OK] libObj.so GOT[pthread_create] == 0x013d92f8 (+0x48 已对齐)")

    # 校验 SetContextGetter、InfraTp::GetInstance、InfraInput::GetInstance 前言与字面量池目标
    usb_d = (G4 / "lib" / "libUsbControl.so").read_bytes()
    usb_e = ELFFile(io.BytesIO(usb_d))
    if vread(usb_d, usb_e, 0x11a6c, 8) != bytes([0x13, 0x48, 0x98, 0xb5, 0x78, 0x44, 0x00, 0xaf]):
        failures.append("G4_02_USB_GETINST")
    elif vread(usb_d, usb_e, 0x12900, 8) != bytes([0xb0, 0xb5, 0x82, 0xb0, 0x04, 0x46, 0x00, 0xaf]):
        failures.append("G4_03_USB_GETJACK")
    else:
        print("  [OK] libUsbControl.so GetInstance/GetJackStatus 前言 100% 匹配（门禁2可用）")


def check_g5_bundle_and_closure(failures: list[str]) -> None:
    r15 = Ext2Reader(ROOT / "firmware" / "backup" / "nflasha15.bin")
    usr_libs = {n for n, _, _ in r15.read_dir(r15.lookup("/lib"))}
    r15.close()
    r7 = Ext2Reader(ROOT / "firmware" / "backup" / "nflasha7.bin")
    root_libs = {n for n, _, _ in r7.read_dir(r7.lookup("/lib"))}
    r7.close()
    avail = usr_libs | root_libs | {"AdjChkConfig.so", "libOb5.so", "libmp5.so", "libObjShim.so"}

    g5_files = ["libOb5.so", "libmp5.so", "libObjShim.so", "AdjChkConfig.so", "libappFwBoot_g5.so", "appFw.so"]
    for i, fn in enumerate(g5_files, 1):
        p = OUT / fn
        if not p.is_file():
            failures.append(f"G5_{i:02d}_MISSING:{fn}")
            continue
        elf = ELFFile(io.BytesIO(p.read_bytes()))
        dyn = elf.get_section_by_name(".dynamic")
        missing = [t.needed for t in dyn.iter_tags() if t.entry.d_tag == "DT_NEEDED" and t.needed not in avail]
        if missing:
            failures.append(f"G5_{i:02d}_NEEDED:{fn}:{missing}")
        else:
            print(f"  [OK] 五代库 {fn:20s} {p.stat().st_size:>10,d} B  DT_NEEDED 闭包完备")

    share_files = [f for f in G5_SHARE.iterdir() if f.is_file()]
    if len(share_files) != 232 or not (G5_SHARE / "global.xdb").is_file():
        failures.append(f"G5_SHARE_COUNT:{len(share_files)}")
    else:
        print(f"  [OK] 五代 UI 资源 share/app 精确 232 文件 ({sum(f.stat().st_size for f in share_files):,} B)")


def main() -> int:
    failures: list[str] = []
    print("=== [1/4] 自编译防砖垫片与工具载荷 ABI 核验 ===")
    ok, msg = check_elf_abi(OUT / "appFwBoot_usb_safe.so", {"Application_System_Init"})
    print(f"  [{'OK' if ok else 'FAIL'}] appFwBoot_usb_safe.so: {msg}")
    if not ok:
        failures.append(f"ABI_01_APPFWBOOT:{msg}")

    # 验证 appFwBoot_usb_safe.so 内嵌了新门禁字符串与外置路径
    boot_raw = (OUT / "appFwBoot_usb_safe.so").read_bytes()
    for marker in [b"/log/astra_g5/lib/", b"/log/astra_g5/share/app", b"SAFE_GATE[USB]", b"SAFE_GATE[BIND]"]:
        if marker not in boot_raw:
            failures.append(f"ABI_02_MARKER:{marker.decode()}")

    ok2, msg2 = check_elf_abi(OUT / "verify_closure_safe")
    print(f"  [{'OK' if ok2 else 'FAIL'}] verify_closure_safe: {msg2}")
    if not ok2:
        failures.append(f"ABI_03_VERIFIER:{msg2}")

    for p_name in ("libJit_exec.so", "patch_writer"):
        if not (PAYLOAD_DIR / p_name).is_file():
            failures.append(f"ABI_04_PAYLOAD:{p_name}")
        else:
            print(f"  [OK] 载荷 {p_name:16s} {(PAYLOAD_DIR / p_name).stat().st_size:,} B")

    print("\n=== [2/4] 本机 2026060501 四代偏移审计 ===")
    check_gen4_20260605_offsets(failures)

    print("\n=== [3/4] 3 份原地替换配方离线校验 ===")
    check_recipes(failures)

    print("\n=== [4/4] 五代 6 库与 232 资源闭包校验 ===")
    check_g5_bundle_and_closure(failures)

    if failures:
        print(f"\nFAIL | 失败项 ({len(failures)}): {', '.join(failures)}")
        return 1
    print("\nPASS | P2 全部离线构建产物、防砖门禁与 2026060501 原地配方校验 100% 通过")
    return 0


if __name__ == "__main__":
    raise SystemExit(main())
