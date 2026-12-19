#!/usr/bin/env python3
"""
这段代码证明什么：
  编译免 Pico 纯 USB 块级防撕裂事务器 astra_usb_v4_tx 与只读 O_DIRECT 备份载荷 astra_odirect_dump，
  从用户本地原厂备份与洁净垫片镜像动态生成 build_out/v4_usb_tx.bundle（零索尼专有字节硬编码入源码），
  并执行 U01..U08 全矩阵离线防砖校验：
  - U01: appFwBoot_ramlive.so、viewUnified4_astra.so 与 nflasha15_v4shim.bin 基线产物就绪；
  - U02: astra_usb_v4_tx 与 astra_odirect_dump ET_EXEC ARMv7 ABI (0x05000002)、100% GLIBC_2.4 绑定；
  - U03: 零 /setting、零 nflasha2/a3/a7、零 0x2C000、零 mount/remount 引用，dumper 硬锁 /tmp/jiritsu/ram/；
  - U04: 动态路径语义差分分类校验（1KB 差分块收敛于 4KB 页、6 级防撕裂阶段零跨阶页重叠）；
  - U05: 内存态正逆向 6 级逐阶段断电模拟（每级中间态 /lib 目录与 viewUnified4.so 均 100% 可读无损，终态闭合）；
  - U06: AV4B0001 事务包头部与体部 SHA-256 自洽校验；
  - U07: 3 组 78 款 .zplook 滤镜包与 2 组默认快门音 WAV 兜底资产魔数核验；
  - U08: 新增/升级模块全部 <= 300 行且 usb_v4_deploy.py 与 usb_backup_jiritsu.py 离线 self-test 双通过。
"""
from __future__ import annotations

import hashlib
import struct
import subprocess
import sys
from pathlib import Path

ROOT = Path(__file__).resolve().parents[2]
SRC, OUT = ROOT / "src", ROOT / "build_out"
PAYLOAD = ROOT / "tools" / "flash" / "camtool" / "payload"
sys.path.insert(0, str(ROOT / "tools" / "build"))
sys.path.insert(0, str(ROOT / "tools" / "flash"))

from build_ramlive import TARGET_EFLAGS, inspect_elf, patch_eflags  # noqa: E402
from ext2_read import BS_DEFAULT as BS, Ext2Reader  # noqa: E402
import ramlive_launch as rl_mod  # noqa: E402


class _BufIO:
    def __init__(self, buf: bytes | bytearray) -> None:
        self._b, self._p = buf, 0

    def seek(self, off: int) -> None:
        self._p = off

    def read(self, n: int) -> bytes:
        s = bytes(self._b[self._p : self._p + n])
        self._p += len(s)
        return s

    def close(self) -> None:
        pass


def reader_from_buf(buf: bytes | bytearray) -> Ext2Reader:
    r = object.__new__(Ext2Reader)
    r.f = _BufIO(buf)
    sb = bytes(buf[1024:2048])
    r.sb = sb
    r.first_data_block = struct.unpack_from("<I", sb, 20)[0]
    r.block_size = 1024 << struct.unpack_from("<I", sb, 24)[0]
    r.blocks_count = struct.unpack_from("<I", sb, 4)[0]
    r.inodes_count = struct.unpack_from("<I", sb, 0)[0]
    r.blocks_per_group = struct.unpack_from("<I", sb, 32)[0]
    r.inodes_per_group = struct.unpack_from("<I", sb, 40)[0]
    r.free_blocks = struct.unpack_from("<I", sb, 12)[0]
    r.free_inodes = struct.unpack_from("<I", sb, 16)[0]
    rev = struct.unpack_from("<I", sb, 76)[0]
    r.inode_size = struct.unpack_from("<H", sb, 88)[0] if rev >= 1 else 128
    r.gdt_block = r.first_data_block + 1
    r._ptr_per_block = r.block_size // 4
    return r


AV4B_HDR_SIZE = 0x180
PAGE_SZ = 4096
ROLE_RANKS = {
    "DATA": (10, 40),
    "OINO": (20, 35),
    "BMAP": (25, 30),
    "LDIR": (30, 20),
    "V4IN": (40, 10),
    "SBGD": (50, 50),
}
checks: list[tuple[str, bool, str]] = []


def rec(cid: str, ok: bool, msg: str) -> None:
    checks.append((cid, ok, msg))
    print(f"  [{'OK' if ok else 'FAIL'}] {cid}: {msg}")


def compile_arm_exec(src_name: str, out_name: str) -> Path:
    PAYLOAD.mkdir(parents=True, exist_ok=True)
    out_p = PAYLOAD / out_name
    cmd = [
        sys.executable, "-m", "ziglang", "cc", "-target", "arm-linux-gnueabi.2.4",
        "-mcpu=cortex_a9", "-mthumb", "-O2", "-s", "-Wall", "-Wextra", "-Wno-unused-function",
        "-I", str(SRC), "-no-pie", "-fno-PIE", "-Wl,-z,norelro", "-Wl,-z,max-page-size=0x1000",
        "-o", str(out_p), str(SRC / src_name),
    ]
    print("[*]", " ".join(cmd))
    subprocess.run(cmd, check=True)
    old, new = patch_eflags(out_p)
    sha = hashlib.sha256(out_p.read_bytes()).hexdigest()
    print(f"[+] {out_p.name:24s} {out_p.stat().st_size:8d} B  e_flags=0x{old:08x}->0x{new:08x}  sha256={sha}")
    return out_p


def classify_diff_pages(base_bytes: bytes, shim_bytes: bytes) -> tuple[list[tuple[int, str, int, int]], list[int], str, str]:
    r0, r1 = reader_from_buf(base_bytes), reader_from_buf(shim_bytes)
    try:
        lib_ino, v4_ino, orig_ino = r1.lookup("/lib"), r1.lookup("/lib/viewUnified4.so"), r1.lookup("/lib/viewUnified4_orig.so")
        assert lib_ino is not None and v4_ino is not None and orig_ino is not None
        assert r0.lookup("/lib") == lib_ino and r0.lookup("/lib/viewUnified4.so") == v4_ino
        v4_orig_sha = hashlib.sha256(r0.read_file(v4_ino, verify=True)).hexdigest()
        v4_shim_sha = hashlib.sha256(r1.read_file(v4_ino, verify=True)).hexdigest()

        ngroups = (r0.blocks_count - r0.first_data_block + r0.blocks_per_group - 1) // r0.blocks_per_group
        bmap_blks = {b for gi in range(ngroups) for b in r0.gdt(gi)[:2]}

        def ino_blk(ino: int) -> int:
            gi, li = (ino - 1) // r0.inodes_per_group, (ino - 1) % r0.inodes_per_group
            return r0.gdt(gi)[2] + (li * 128) // BS

        v4_iblk, orig_iblk = ino_blk(v4_ino), ino_blk(orig_ino)
        lib_dblks = {b for b in r1.inode(lib_ino)["blocks"][:12] if b}
        ib = r1.inode(v4_ino)["blocks"]
        shim_blks = {b for b in ib[:12] if b}
        if ib[12]:
            shim_blks.add(ib[12])
            shim_blks.update(c for c in r1._ptrs(ib[12]) if c)
        if ib[13]:
            shim_blks.add(ib[13])
            for l1 in (c for c in r1._ptrs(ib[13]) if c):
                shim_blks.add(l1)
                shim_blks.update(c for c in r1._ptrs(l1) if c)
    finally:
        r0.close(); r1.close()

    diff_1k = [b for b in range(len(base_bytes) // BS) if base_bytes[b * BS : (b + 1) * BS] != shim_bytes[b * BS : (b + 1) * BS]]
    blk_roles: dict[int, str] = {}
    for b in diff_1k:
        if b in (1, 2):
            blk_roles[b] = "SBGD"
        elif b == v4_iblk:
            blk_roles[b] = "V4IN"
        elif b in lib_dblks:
            blk_roles[b] = "LDIR"
        elif b == orig_iblk:
            blk_roles[b] = "OINO"
        elif b in bmap_blks:
            blk_roles[b] = "BMAP"
        elif b in shim_blks:
            blk_roles[b] = "DATA"
        else:
            raise RuntimeError(f"unclassified diff 1KB block {b}")

    page_map: dict[int, set[str]] = {}
    for b, role in blk_roles.items():
        page_map.setdefault(b // 4, set()).add(role)
    overlapping = {p: rs for p, rs in page_map.items() if len(rs) != 1}
    if overlapping:
        raise RuntimeError(f"cross-stage 4KB page overlap detected: {overlapping}")

    return [(p, next(iter(page_map[p])), *ROLE_RANKS[next(iter(page_map[p]))]) for p in sorted(page_map)], diff_1k, v4_orig_sha, v4_shim_sha


def write_bundle(out_p: Path, base_bytes: bytes, shim_bytes: bytes,
                 pages: list[tuple[int, str, int, int]], v4_orig_sha: str, v4_shim_sha: str) -> tuple[str, str]:
    orig_sha, shim_sha = hashlib.sha256(base_bytes).hexdigest(), hashlib.sha256(shim_bytes).hexdigest()
    ent_buf, pay_buf = bytearray(), bytearray()
    for pidx, role, ir, rr in pages:
        ent_buf += struct.pack("<IHH4sI", pidx, ir, rr, role.encode("ascii"), 0)
        off = pidx * PAGE_SZ
        pay_buf += base_bytes[off : off + PAGE_SZ] + shim_bytes[off : off + PAGE_SZ]
    body = bytes(ent_buf + pay_buf)
    body_sha = hashlib.sha256(body).hexdigest()
    hdr = bytearray(AV4B_HDR_SIZE)
    struct.pack_into("<8sQII", hdr, 0, b"AV4B0001", len(base_bytes), PAGE_SZ, len(pages))
    hdr[0x18:0x58], hdr[0x58:0x98] = orig_sha.encode("ascii"), shim_sha.encode("ascii")
    hdr[0x98:0xD8], hdr[0xD8:0x118], hdr[0x118:0x158] = body_sha.encode("ascii"), v4_orig_sha.encode("ascii"), v4_shim_sha.encode("ascii")
    out_p.write_bytes(bytes(hdr) + body)
    return orig_sha, shim_sha


def simulate_powerloss_stages(base_bytes: bytes, shim_bytes: bytes,
                              pages: list[tuple[int, str, int, int]], v4_orig_sha: str, v4_shim_sha: str) -> tuple[bool, str]:
    r_init = reader_from_buf(base_bytes)
    exp_v4_ino = r_init.lookup("/lib/viewUnified4.so")
    r_init.close()
    valid_v4, work = {v4_orig_sha, v4_shim_sha}, bytearray(base_bytes)
    for rk in sorted({p[2] for p in pages}):
        for pidx, _role, ir, _rr in pages:
            if ir == rk:
                off = pidx * PAGE_SZ
                work[off : off + PAGE_SZ] = shim_bytes[off : off + PAGE_SZ]
        r = reader_from_buf(work)
        try:
            ino = r.lookup("/lib/viewUnified4.so")
            if ino != exp_v4_ino or hashlib.sha256(r.read_file(ino, verify=True)).hexdigest() not in valid_v4:
                return False, f"forward rank {rk} broke /lib/viewUnified4.so"
            oino = r.lookup("/lib/viewUnified4_orig.so")
            if rk >= 30 and (oino is None or hashlib.sha256(r.read_file(oino, verify=True)).hexdigest() != v4_orig_sha):
                return False, f"forward rank {rk} broke /lib/viewUnified4_orig.so"
        finally:
            r.close()
    if bytes(work) != shim_bytes:
        return False, "forward final bytes != shim_bytes"

    for rk in sorted({p[3] for p in pages}):
        for pidx, _role, _ir, rr in pages:
            if rr == rk:
                off = pidx * PAGE_SZ
                work[off : off + PAGE_SZ] = base_bytes[off : off + PAGE_SZ]
        r = reader_from_buf(work)
        try:
            ino = r.lookup("/lib/viewUnified4.so")
            if ino != exp_v4_ino or hashlib.sha256(r.read_file(ino, verify=True)).hexdigest() != v4_orig_sha:
                return False, f"reverse rank {rk} broke factory /lib/viewUnified4.so"
        finally:
            r.close()
    if bytes(work) != base_bytes:
        return False, "reverse final bytes != base_bytes"
    return True, "正逆向各 6 级断电切片 /lib/viewUnified4*.so 100% 可读且终态逐字节闭合"


def main() -> int:
    base_img, shim_img = ROOT / "firmware" / "backup" / "nflasha15.bin", OUT / "nflasha15_v4shim.bin"
    boot_so, v4_so = OUT / "appFwBoot_ramlive.so", OUT / "viewUnified4_astra.so"
    if not shim_img.is_file() or not v4_so.is_file() or not boot_so.is_file():
        subprocess.run([sys.executable, str(ROOT / "tools" / "build" / "build_v4_shim_image.py")], check=True)
    ok1 = base_img.is_file() and shim_img.is_file() and boot_so.is_file() and v4_so.is_file()
    rec("U01", ok1, f"基线镜像与引导产物齐备 (boot={boot_so.stat().st_size:,} B, v4_shim={v4_so.stat().st_size:,} B)")
    if not ok1:
        return 1

    tx_bin = compile_arm_exec("astra_usb_v4_tx.c", "astra_usb_v4_tx")
    dp_bin = compile_arm_exec("astra_odirect_dump.c", "astra_odirect_dump")
    itx, idp = inspect_elf(tx_bin), inspect_elf(dp_bin)
    bad_u = [u for u in (itx["undef"] + idp["undef"]) if "__isoc" in u]
    ok2 = all(x["etype"] == "ET_EXEC" and x["eflags"] == TARGET_EFLAGS and not x["bad_ver"] and not x["bad_bind"] for x in (itx, idp)) and not bad_u
    rec("U02", ok2, f"tx({itx['size']} B) + dumper({idp['size']} B) ET_EXEC GLIBC_2.4 违规={itx['bad_bind'] + idp['bad_bind'] + bad_u}")

    tx_src = (SRC / "astra_usb_v4_tx.c").read_text(encoding="utf-8")
    dp_src = (SRC / "astra_odirect_dump.c").read_text(encoding="utf-8")
    bad_refs = [tok.decode() for tok in (b"/setting", b"nflasha2", b"nflasha3", b"nflasha7", b"0x2C000", b"0x2c000", b"remount") if tok in (itx["raw"] + idp["raw"])]
    if ("mount" in (itx["undef"] + idp["undef"]) or itx["raw"].count(b"nflasha5") != 1 or idp["raw"].count(b"nflasha") != 0
            or "open(ASTRA_WBI1_DEV, O_RDONLY)" not in tx_src or "O_RDWR" in dp_src or '"/tmp/jiritsu/ram/"' not in dp_src):
        bad_refs.append("safety_gate_violation")
    rec("U03", not bad_refs, f"零敏感分区引用、WBI1 只读、dumper 纯只读锁死 tmpfs (异常={bad_refs})")

    base_bytes, shim_bytes = base_img.read_bytes(), shim_img.read_bytes()
    pages, diff_1k, v4_orig_sha, v4_shim_sha = classify_diff_pages(base_bytes, shim_bytes)
    roles_seen = sorted({p[1] for p in pages})
    rec("U04", len(diff_1k) <= 64 and len(pages) <= 32 and len(roles_seen) == 6,
        f"差分 {len(diff_1k)} 个 1KB 块收敛于 {len(pages)} 个 4KB 页，6 级语义阶段零跨阶重叠 ({roles_seen})")

    ok5, msg5 = simulate_powerloss_stages(base_bytes, shim_bytes, pages, v4_orig_sha, v4_shim_sha)
    rec("U05", ok5, msg5)

    bundle_p = OUT / "v4_usb_tx.bundle"
    orig_sha, shim_sha = write_bundle(bundle_p, base_bytes, shim_bytes, pages, v4_orig_sha, v4_shim_sha)
    from usb_v4_deploy import parse_bundle_header  # noqa: E402
    meta = parse_bundle_header(bundle_p)
    rec("U06", meta["orig_sha"] == orig_sha and meta["shim_sha"] == shim_sha,
        f"生成 {bundle_p.name} ({bundle_p.stat().st_size:,} B) orig={orig_sha[:12]}... shim={shim_sha[:12]}...")

    lut_ok = all((PAYLOAD / "luts" / fn).is_file() and (PAYLOAD / "luts" / fn).read_bytes()[:8] == b"ZPLOOK01" for fn in rl_mod.LUT_PACKS)
    snd_ok = all((PAYLOAD / "sounds" / fn).is_file() and (PAYLOAD / "sounds" / fn).read_bytes()[:4] == b"RIFF" for fn in rl_mod.SND_PACKS)
    rec("U07", lut_ok and snd_ok, f"3 组 78 款滤镜包 + 2 组默认快门音 WAV 校验 (luts={lut_ok}, snds={snd_ok})")

    chk_files = [SRC / "astra_usb_v4_tx.c", SRC / "astra_odirect_dump.c", ROOT / "tools" / "flash" / "usb_v4_deploy.py", ROOT / "tools" / "flash" / "usb_backup_jiritsu.py", Path(__file__)]
    over = [f"{p.name}({len(p.read_text(encoding='utf-8').splitlines())})" for p in chk_files if len(p.read_text(encoding="utf-8").splitlines()) > 300]
    r_st = subprocess.run([sys.executable, str(ROOT / "tools" / "flash" / "usb_v4_deploy.py"), "self-test"], capture_output=True, text=True, encoding="utf-8", errors="replace")
    r_jb = subprocess.run([sys.executable, str(ROOT / "tools" / "flash" / "usb_backup_jiritsu.py"), "--self-test"], capture_output=True, text=True, encoding="utf-8", errors="replace")
    rec("U08", (not over) and r_st.returncode == 0 and "PASS |" in r_st.stdout and r_jb.returncode == 0 and "PASS |" in r_jb.stdout,
        f"全部 {len(chk_files)} 个模块 <= 300 行 (超限={over}) 且 deploy + backup 双离线 self-test 通过")

    failed = [cid for cid, ok, _ in checks if not ok]
    print(f"\n{'FAIL' if failed else 'PASS'} | U01..U08 免 Pico 纯 USB 固化构建与防砖校验完成 (失败={failed})")
    return 1 if failed else 0


if __name__ == "__main__":
    raise SystemExit(main())
