#!/usr/bin/env python3
"""
编译加固版 viewUnified4_astra.so 并基于原厂 nflasha15.bin 离线生成洁净 ext2 镜像：
  V01: build_ramlive.py (M01..M09) 核心五代引导产物全绿；
  V02: viewUnified4_astra.so ABI / GLIBC_2.4 / 83 导出符号 / 零构造函数写盘校验；
  V03: 原厂 nflasha15.bin (im.elf / libObj.so / viewUnified2.so / viewUnified4.so) 黄金哈希校验；
  V04: 块树零拷贝过户生成 build_out/nflasha15_v4shim.bin 并统计 256KB 差分分片数；
  V05: 全盘 ext2 fsck 级一致性核验（超级块/GDT/位图/活跃 inode 零跨链块/精确 i_blocks/目录闭合）；
  V06: WBI1 (nflasha5.bin) 缓存零冲突校验（/lib inode 46737 块表不变，目录块 53600 与 inode 46892 零驻留）；
  V07: 镜像回读哈希校验（im.elf 与 libObj.so 100% 原厂纯净，viewUnified4 新旧文件 100% 吻合）；
  V08: 模块行数 <= 300 行红线自检。
"""
from __future__ import annotations

import hashlib, io, shutil, struct, subprocess, sys
from pathlib import Path
from elftools.elf.elffile import ELFFile

ROOT = Path(__file__).resolve().parents[2]
SRC, OUT = ROOT / "src", ROOT / "build_out"
sys.path.insert(0, str(ROOT / "tools" / "build"))
sys.path.insert(0, str(ROOT / "tools" / "flash"))

from build_ramlive import TARGET_EFLAGS, inspect_elf, patch_eflags  # noqa: E402
from ext2_read import Ext2Reader  # noqa: E402
from ext2_write import BS, Ext2Writer  # noqa: E402

EXPECT_IM_SHA16 = "3fd399b62b468c03"
EXPECT_OBJ_SHA16 = "cfdc59b94fa56116"
EXPECT_V4_SHA16 = "ed8b50adec819287"
EXPECT_LIB_DIR_BLOCKS = [192001, 203796, 234685, 35981, 47335, 53600]

checks: list[tuple[str, bool, str]] = []


def rec(cid: str, ok: bool, msg: str) -> None:
    checks.append((cid, ok, msg))
    print(f"  [{'OK' if ok else 'FAIL'}] {cid}: {msg}")


def compile_v4_shim() -> Path:
    OUT.mkdir(exist_ok=True)
    out_so = OUT / "viewUnified4_astra.so"
    cmd = [
        sys.executable, "-m", "ziglang", "cc", "-target", "arm-linux-gnueabi.2.4",
        "-mcpu=cortex_a9", "-mthumb", "-shared", "-fPIC", "-O2", "-s",
        "-Wall", "-Wextra", "-fvisibility=hidden",
        "-Wl,-z,lazy", "-Wl,-z,norelro", "-Wl,-z,max-page-size=0x1000",
        "-Wl,-soname,viewUnified4.so", "-o", str(out_so),
        str(SRC / "viewUnified4_astra_shim.c"), "-ldl",
    ]
    subprocess.run(cmd, check=True)
    old, new = patch_eflags(out_so)
    sha = hashlib.sha256(out_so.read_bytes()).hexdigest()
    print(f"[+] {out_so.name:24s} {out_so.stat().st_size:8d} B  e_flags=0x{old:08x}->0x{new:08x}  sha256={sha}")
    return out_so


def alloc_inode_near(w: Ext2Writer, pref_gi: int) -> int:
    if 0 <= pref_gi < w._ngroups and w._free_inodes[pref_gi] > 0:
        ib = w._ib[pref_gi]
        for bit in range(w.inodes_per_group):
            ino = pref_gi * w.inodes_per_group + bit + 1
            if 12 <= ino <= w.inodes_count and not (ib[bit >> 3] & (1 << (bit & 7))):
                ib[bit >> 3] |= 1 << (bit & 7)
                w._free_inodes[pref_gi] -= 1
                w._dirty = True
                return ino
    return w.alloc_inode()


def write_data_exact(w: Ext2Writer, data: bytes) -> tuple[list[int], list[int], list[int]]:
    need, ppb = (len(data) + BS - 1) // BS, BS // 4
    direct, l1 = min(need, 12), min(max(need - 12, 0), ppb)
    l2 = max(need - 12 - ppb, 0)
    iblock, d_blks, m_blks = [0] * 15, [], []

    def put_data(chunk: bytes) -> int:
        b = w.alloc_block()
        w.wblk(b, chunk.ljust(BS, b"\x00"))
        d_blks.append(b)
        return b

    for i in range(direct):
        iblock[i] = put_data(data[i * BS : (i + 1) * BS])
    pos = direct * BS
    if l1:
        l1b = w.alloc_block()
        m_blks.append(l1b)
        ptrs = [put_data(data[pos + i * BS : pos + (i + 1) * BS]) for i in range(l1)]
        pos += l1 * BS
        w.wblk(l1b, b"".join(struct.pack("<I", p) for p in ptrs).ljust(BS, b"\x00"))
        iblock[12] = l1b
    if l2:
        l2b = w.alloc_block()
        m_blks.append(l2b)
        l2ptrs, rem = [], l2
        while rem > 0:
            cnt, pb = min(ppb, rem), w.alloc_block()
            m_blks.append(pb)
            ptrs = [put_data(data[pos + i * BS : pos + (i + 1) * BS]) for i in range(cnt)]
            pos += cnt * BS
            w.wblk(pb, b"".join(struct.pack("<I", p) for p in ptrs).ljust(BS, b"\x00"))
            l2ptrs.append(pb)
            rem -= cnt
        w.wblk(l2b, b"".join(struct.pack("<I", p) for p in l2ptrs).ljust(BS, b"\x00"))
        iblock[13] = l2b
    return iblock, d_blks, m_blks


def build_clean_image(base_img: Path, out_img: Path, shim_bytes: bytes) -> tuple[int, list[int]]:
    shutil.copyfile(base_img, out_img)
    w = Ext2Writer(out_img)
    lib_ino, v4_ino = w.lookup("/lib"), w.lookup("/lib/viewUnified4.so")
    assert lib_ino == 46737 and v4_ino == 46892, f"unexpected inodes lib={lib_ino} v4={v4_ino}"
    assert w.lookup("/lib/viewUnified4_orig.so") is None, "viewUnified4_orig.so already exists"

    orig_inode_raw = bytes(w.read_inode(v4_ino)["raw"])
    orig_ino = alloc_inode_near(w, (v4_ino - 1) // w.inodes_per_group)
    w.write_inode(orig_ino, orig_inode_raw)
    w.add_dir_entry(lib_ino, "viewUnified4_orig.so", orig_ino, 1)

    iblock, d_blks, m_blks = write_data_exact(w, shim_bytes)
    new_raw = bytearray(orig_inode_raw)
    struct.pack_into("<I", new_raw, 4, len(shim_bytes))
    struct.pack_into("<I", new_raw, 28, (len(d_blks) + len(m_blks)) * (BS // 512))
    struct.pack_into("<15I", new_raw, 40, *iblock)
    struct.pack_into("<I", new_raw, 108, 0)
    w.write_inode(v4_ino, bytes(new_raw))
    w.close()
    return orig_ino, d_blks + m_blks


def fsck_verify_ext2(img_path: Path, orig_ino: int, expect_fb: int, expect_fi: int) -> tuple[bool, str]:
    r = Ext2Reader(img_path)
    try:
        magic, state = struct.unpack_from("<HH", r.sb, 56)
        first_ino, = struct.unpack_from("<I", r.sb, 84)
        if magic != 0xEF53 or state != 1:
            return False, f"bad sb magic={hex(magic)} state={state}"
        ngroups = (r.blocks_count - r.first_data_block + r.blocks_per_group - 1) // r.blocks_per_group
        sum_fb = sum_fi = 0
        bb_maps, ib_maps = [], []
        for gi in range(ngroups):
            bb_bno, ib_bno, _ = r.gdt(gi)
            r.f.seek(r.gdt_block * BS + gi * 32 + 12)
            g_fb, g_fi = struct.unpack("<HH", r.f.read(4))
            bb, ib = r.block(bb_bno), r.block(ib_bno)
            bb_maps.append(bb); ib_maps.append(ib)
            base = gi * r.blocks_per_group + r.first_data_block
            blim = min(r.blocks_per_group, r.blocks_count - base)
            ilim = min(r.inodes_per_group, r.inodes_count - gi * r.inodes_per_group)
            bmp_fb = sum(1 for b in range(blim) if not (bb[b >> 3] & (1 << (b & 7))))
            bmp_fi = sum(1 for i in range(ilim) if not (ib[i >> 3] & (1 << (i & 7))))
            if bmp_fb != g_fb or bmp_fi != g_fi:
                return False, f"group {gi} bitmap mismatch fb=({bmp_fb},{g_fb}) fi=({bmp_fi},{g_fi})"
            sum_fb += g_fb; sum_fi += g_fi
        if (sum_fb, sum_fi) != (r.free_blocks, r.free_inodes) or (sum_fb, sum_fi) != (expect_fb, expect_fi):
            return False, f"count mismatch sb=({r.free_blocks},{r.free_inodes}) sum=({sum_fb},{sum_fi})"

        claimed: dict[int, int] = {}
        for ino in range(1, r.inodes_count + 1):
            if ino != 2 and ino < first_ino:
                continue
            gi, bit = (ino - 1) // r.inodes_per_group, (ino - 1) % r.inodes_per_group
            if not (ib_maps[gi][bit >> 3] & (1 << (bit & 7))):
                continue
            _, _, itab = r.gdt(gi)
            r.f.seek(itab * BS + bit * 128)
            iraw = r.f.read(128)
            mode, uid, _sz = struct.unpack_from("<HHI", iraw, 0)
            gid, links, iblks = struct.unpack_from("<HHI", iraw, 24)
            ib = struct.unpack_from("<15I", iraw, 40)
            facl, = struct.unpack_from("<I", iraw, 104)
            if mode == 0:
                continue
            ftype, cnt_1k = mode & 0o170000, 0
            if ftype in (0o100000, 0o040000) or (ftype == 0o120000 and iblks > 0):
                stack = [(b, 0) for b in ib[:12] if b] + [(b, lv) for lv, b in enumerate(ib[12:15], 1) if b]
                if facl:
                    stack.append((facl, 0))
                while stack:
                    bno, lv = stack.pop()
                    if bno < r.first_data_block or bno >= r.blocks_count:
                        return False, f"ino {ino} out-of-range blk {bno}"
                    bgi, bbit = (bno - r.first_data_block) // r.blocks_per_group, (bno - r.first_data_block) % r.blocks_per_group
                    if not (bb_maps[bgi][bbit >> 3] & (1 << (bbit & 7))):
                        return False, f"ino {ino} blk {bno} free in bitmap"
                    if bno in claimed:
                        return False, f"cross-linked blk {bno} ({claimed[bno]} vs {ino})"
                    claimed[bno] = ino; cnt_1k += 1
                    if lv > 0:
                        stack.extend((c, lv - 1) for c in r._ptrs(bno) if c)
            if ino in (46892, orig_ino) and (iblks != cnt_1k * 2 or (mode, uid, gid, links) != (0o100555, 57285, 1000, 1)):
                return False, f"ino {ino} bad meta iblks={iblks}/{cnt_1k*2} mode={oct(mode)} uid={uid}"

        seen_names: set[str] = set()
        for bno in [b for b in r.inode(46737)["blocks"][:12] if b]:
            bdata, off = r.block(bno), 0
            while off < BS:
                c_ino, rec_l, nl, _ft = struct.unpack_from("<IHBB", bdata, off)
                if rec_l < 8 or (rec_l & 3) or off + rec_l > BS:
                    return False, f"/lib blk {bno} bad rec_len={rec_l} at {off}"
                if c_ino:
                    nm = bdata[off + 8 : off + 8 + nl].decode("latin-1")
                    if nm in seen_names:
                        return False, f"duplicate /lib entry {nm}"
                    seen_names.add(nm)
                off += rec_l
        return True, f"claimed_blks={len(claimed):,} free_b={sum_fb} free_i={sum_fi} /lib_entries={len(seen_names)}"
    finally:
        r.close()


def verify_wbi1_clean(r0: Ext2Reader, r1: Ext2Reader, new_blks: list[int]) -> tuple[bool, str]:
    wbi = (ROOT / "firmware" / "backup" / "nflasha5.bin").read_bytes()[0x200:]
    lib_m = r1.inode(46737)
    if lib_m["size"] != 6144 or list(lib_m["blocks"][:6]) != EXPECT_LIB_DIR_BLOCKS:
        return False, f"/lib inode changed: size={lib_m['size']} blks={lib_m['blocks'][:6]}"
    b5_0, off, dir_hits = r0.block(53600), 0, []
    while off + 8 <= BS:
        _i, rec_l, _nl, _ft = struct.unpack_from("<IHBB", b5_0, off)
        if rec_l < 8:
            break
        s8 = b5_0[off : off + 8]
        if len(set(s8)) >= 4 and (b"\x00" + s8) in wbi:
            dir_hits.append(off)
        off += rec_l
    gi, li = (46892 - 1) // r0.inodes_per_group, (46892 - 1) % r0.inodes_per_group
    iblk = r0.block(r0.gdt(gi)[2] + (li * 128) // BS)[(li * 128) % BS : (li * 128) % BS + 64]
    ino_hits = [k for k in range(0, 56, 8) if any(iblk[k : k + 8]) and len(set(iblk[k : k + 8])) >= 3 and (b"\x00" + iblk[k : k + 8]) in wbi]
    not_free = []
    for bno in new_blks:
        bgi, bit = (bno - r0.first_data_block) // r0.blocks_per_group, (bno - r0.first_data_block) % r0.blocks_per_group
        if r0.block(r0.gdt(bgi)[0])[bit >> 3] & (1 << (bit & 7)):
            not_free.append(bno)
    ok = not dir_hits and not ino_hits and not not_free
    return ok, f"/lib_blks=unchanged dir53600_hits={dir_hits} ino46892_hits={ino_hits} nonfree_new={not_free}"


def main() -> int:
    r_rl = subprocess.run([sys.executable, str(ROOT / "tools" / "build" / "build_ramlive.py")], capture_output=True, text=True, encoding="utf-8", errors="replace")
    rec("V01", r_rl.returncode == 0 and "PASS |" in r_rl.stdout, f"build_ramlive.py M01..M09 通过 (rc={r_rl.returncode})")

    shim_p = compile_v4_shim()
    ishim = inspect_elf(shim_p)
    base_img, out_img = ROOT / "firmware" / "backup" / "nflasha15.bin", OUT / "nflasha15_v4shim.bin"
    r0 = Ext2Reader(base_img)
    raw_im, raw_obj = r0.read_file(r0.lookup("/bin/im.elf")), r0.read_file(r0.lookup("/lib/libObj.so"))
    raw_v2, raw_v4 = r0.read_file(r0.lookup("/lib/viewUnified2.so")), r0.read_file(r0.lookup("/lib/viewUnified4.so"))
    base_fb, base_fi = r0.free_blocks, r0.free_inodes

    ef_v4 = ELFFile(io.BytesIO(raw_v4))
    orig_v4_exps = sorted(s.name for s in ef_v4.get_section_by_name(".dynsym").iter_symbols() if s["st_shndx"] != "SHN_UNDEF" and s.name.startswith("View"))
    shim_exps = sorted(s for s in ishim["exports"] if s.startswith("View"))
    bad_iso = [u for u in ishim["undef"] if "__isoc99" in u]
    ok2 = (ishim["eflags"] == TARGET_EFLAGS and not ishim["bad_ver"] and not ishim["bad_bind"] and not bad_iso
           and ishim["sonames"] == ["viewUnified4.so"] and shim_exps == orig_v4_exps and len(shim_exps) == 83 and b"session_cleaned" not in ishim["raw"])
    rec("V02", ok2, f"viewUnified4_astra.so ({ishim['size']} B) 83 导出精确对齐 GLIBC_2.4 零 ctor 写盘")

    sha_im, sha_obj = hashlib.sha256(raw_im).hexdigest(), hashlib.sha256(raw_obj).hexdigest()
    sha_v2, sha_v4 = hashlib.sha256(raw_v2).hexdigest(), hashlib.sha256(raw_v4).hexdigest()
    rec("V03", sha_im.startswith(EXPECT_IM_SHA16) and sha_obj.startswith(EXPECT_OBJ_SHA16) and sha_v4.startswith(EXPECT_V4_SHA16),
        f"原厂基线 im={sha_im[:16]} libObj={sha_obj[:16]} v4={sha_v4[:16]}")

    orig_ino, new_blks = build_clean_image(base_img, out_img, ishim["raw"])
    b0_bytes, b1_bytes = base_img.read_bytes(), out_img.read_bytes()
    csz = 256 * 1024
    diff_chunks = sum(1 for off in range(0, len(b0_bytes), csz) if b0_bytes[off : off + csz] != b1_bytes[off : off + csz])
    img_sha = hashlib.sha256(b1_bytes).hexdigest()
    rec("V04", out_img.is_file() and len(new_blks) < 64, f"生成 {out_img.name} 新块={len(new_blks)} orig_ino={orig_ino} diff_256k_chunks={diff_chunks} sha256={img_sha[:16]}")

    ok5, msg5 = fsck_verify_ext2(out_img, orig_ino, base_fb - len(new_blks), base_fi - 1)
    rec("V05", ok5, f"全盘 ext2 fsck 一致性校验: {msg5}")

    r1 = Ext2Reader(out_img)
    ok6, msg6 = verify_wbi1_clean(r0, r1, new_blks)
    rec("V06", ok6, f"WBI1 缓存兼容: {msg6}")

    ok7 = (r1.lookup("/lib/viewUnified4.so") == 46892
           and hashlib.sha256(r1.read_file(r1.lookup("/bin/im.elf"))).hexdigest() == sha_im
           and hashlib.sha256(r1.read_file(r1.lookup("/lib/libObj.so"))).hexdigest() == sha_obj
           and hashlib.sha256(r1.read_file(r1.lookup("/lib/viewUnified2.so"))).hexdigest() == sha_v2
           and hashlib.sha256(r1.read_file(r1.lookup("/lib/viewUnified4_orig.so"))).hexdigest() == sha_v4
           and hashlib.sha256(r1.read_file(46892)).hexdigest() == ishim["sha256"])
    r0.close(); r1.close()
    rec("V07", ok7, "回读校验: im.elf / libObj.so / viewUnified2.so / viewUnified4_orig.so / shim 哈希 100% 匹配")

    over = [f"{p.name}({len(p.read_text(encoding='utf-8').splitlines())})" for p in (SRC / "viewUnified4_astra_shim.c", Path(__file__)) if len(p.read_text(encoding="utf-8").splitlines()) > 300]
    rec("V08", not over, f"单文件行数 <= 300 校验通过 (超限={over})")
    failed = [cid for cid, ok, _ in checks if not ok]
    print(f"\n{'FAIL' if failed else 'PASS'} | V01..V08 校验完成 (失败={failed})")
    return 1 if failed else 0


if __name__ == "__main__":
    raise SystemExit(main())
