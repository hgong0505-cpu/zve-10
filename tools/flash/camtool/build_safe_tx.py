#!/usr/bin/env python3
"""
这段代码证明什么：
  编译零外部依赖的静态 ARMv7-A 防砖事务引擎 astra_safe_tx，并自带 ELF 静态自检
  （验证 EM_ARM、无 PT_INTERP、无 DT_NEEDED），打印 PASS / FAIL 与失败项编号。
"""
import hashlib
import subprocess
import sys
from pathlib import Path
from elftools.elf.elffile import ELFFile

ROOT = Path(__file__).resolve().parents[3]
SRC = ROOT / "src" / "astra_safe_tx.c"
OUT = ROOT / "tools" / "flash" / "camtool" / "payload" / "astra_safe_tx"


def main() -> int:
    OUT.parent.mkdir(parents=True, exist_ok=True)
    cmd = [
        sys.executable, "-m", "ziglang", "cc",
        "-target", "arm-linux-musleabi",
        "-mcpu=cortex_a9",
        "-static", "-Os", "-s",
        "-Wall", "-Wextra",
        "-o", str(OUT), str(SRC),
    ]
    print("[*]", " ".join(cmd))
    res = subprocess.run(cmd, capture_output=True, text=True)
    if res.returncode != 0:
        print(res.stdout)
        print(res.stderr)
        print("FAIL | F_BUILD: ziglang 编译失败")
        return 1

    fails: list[str] = []
    with open(OUT, "rb") as fp:
        elf = ELFFile(fp)
        if elf["e_machine"] != "EM_ARM":
            fails.append(f"F_ARCH({elf['e_machine']})")
        if any(seg["p_type"] == "PT_INTERP" for seg in elf.iter_segments()):
            fails.append("F_DYNAMIC_INTERP")
        dyn = elf.get_section_by_name(".dynamic")
        if dyn and any(t.entry.d_tag == "DT_NEEDED" for t in dyn.iter_tags()):
            fails.append("F_DT_NEEDED")

    raw = OUT.read_bytes()
    sha = hashlib.sha256(raw).hexdigest()
    print(f"[+] 产物 {OUT.name}: {len(raw):,} B  sha256={sha}")
    if fails:
        print(f"FAIL | {', '.join(fails)}")
        return 1
    print("PASS | astra_safe_tx 静态零依赖 ARMv7-A ELF 编译与自检通过")
    return 0


if __name__ == "__main__":
    raise SystemExit(main())
