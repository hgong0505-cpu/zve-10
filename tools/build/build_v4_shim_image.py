#!/usr/bin/env python3
"""编译加固版 viewUnified4_astra.so 并离线生成 4KB 跨阶零重叠洁净 ext2 镜像 (V01..V08)。"""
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

EXPECT_IM_SHA16, EXPECT_OBJ_SHA16, EXPECT_V4_SHA16 = "3fd399b62b468c03", "cfdc59b94fa56116", "ed8b50adec819287"
checks: list[tuple[str, bool, str]] = []

def rec(cid: str, ok: bool, msg: str) -> None:
    checks.append((cid, ok, msg))
    print(f"  [{'OK' if ok else 'FAIL'}] {cid}: {msg}")

def compile_v4_shim() -> Path:
    OUT.mkdir(exist_ok=True)
    out_so = OUT / "viewUnified4_astra.so"
    cmd = [sys.executable, "-m", "ziglang", "cc", "-target", "arm-linux-gnueabi.2.4", "-mcpu=cortex_a9", "-mthumb",
           "-shared", "-fPIC", "-O2", "-s", "-Wall", "-Wextra", "-fvisibility=hidden", "-Wl,-z,lazy",
           "-Wl,-z,norelro", "-Wl,-z,max-page-size=0x1000", "-Wl,-soname,viewUnified4.so", "-o", str(out_so),
           str(SRC / "viewUnified4_astra_shim.c"), "-ldl"]
    subprocess.run(cmd, check=True)
    old, new = patch_eflags(out_so)
    print(f"[+] {out_so.name:24s} {out_so.stat().st_size:8d} B  e_flags=0x{old:08x}->0x{new:08x}  sha256={hashlib.sha256(out_so.read_bytes()).hexdigest()}")
    return out_so

def _dir_hdr_wbi_hits(blk: bytes, wbi: bytes | None) -> list[int]:
    if not wbi:
        return []
    off, hits = 0, []
    while off + 8 <= BS:
        _i, rec_l, _nl, _ft = struct.unpack_from("<IHBB", blk, off)
        if rec_l < 8:
            break
        if len(set(blk[off : off + 8])) >= 4 and (b"\x00" + blk[off : off + 8]) in wbi:
            hits.append(off)
        off += rec_l
    return hits

def _lib_blk_op(w: Ext2Writer, bno: int, name: str, child_ino: int | None = None) -> bool:
    nb = name.encode("latin-1")
    need, blk, off = (8 + len(nb) + 3) & ~3, bytearray(w.rblk(bno)), 0
    while off + 8 <= BS:
        i, rec_l, nl, _ft = struct.unpack_from("<IHBB", blk, off)
        if rec_l < 8:
            break
        used = (8 + nl + 3) & ~3
        if (i != 0 and rec_l - used >= need) or (i == 0 and rec_l >= need):
            if child_ino is not None:
                pos, span = (off + used, rec_l - used) if i != 0 else (off, rec_l)
                if i != 0:
                    struct.pack_into("<H", blk, off + 4, used)
                struct.pack_into("<IHBB", blk, pos, child_ino, span, len(nb), 1)
                blk[pos + 8 : pos + 8 + len(nb)] = nb
                w.wblk(bno, bytes(blk))
            return True
        off += rec_l
    return False

def alloc_inode_isolated(w: Ext2Writer, pref_gi: int, forbid_pgs: set[int], forbid_gis: set[int]) -> tuple[int, int]:
    first_ino = struct.unpack_from("<I", w.sb, 84)[0]
    for gi in sorted(range(w._ngroups), key=lambda g: (0 if g == pref_gi else 1, abs(g - pref_gi), g)):
        if gi in forbid_gis or w._free_inodes[gi] <= 0:
            continue
        itab, ib = w.gdt(gi)[2], w._ib[gi]
        for bit in range(w.inodes_per_group):
            ino, iblk = gi * w.inodes_per_group + bit + 1, itab + (bit * 128) // BS
            if first_ino <= ino <= w.inodes_count and (iblk // 4) not in forbid_pgs and not (ib[bit >> 3] & (1 << (bit & 7))):
                ib[bit >> 3] |= (1 << (bit & 7))
                w._free_inodes[gi] -= 1; w._dirty = True
                return ino, iblk
    raise RuntimeError("no 4KB-isolated free inode available")

def alloc_block_isolated(w: Ext2Writer, forbid_pgs: set[int], forbid_gis: set[int]) -> int:
    for gi in range(w._ngroups):
        if gi in forbid_gis or w._free_blocks[gi] <= 0:
            continue
        bb, base = w._bb[gi], gi * w.blocks_per_group + w.first_data_block
        limit, start = min(w.blocks_per_group, w.blocks_count - base), w._next_blk[gi]
        for bit in (*range(start, limit), *range(0, start)):
            bno = base + bit
            if (bno // 4) not in forbid_pgs and not (bb[bit >> 3] & (1 << (bit & 7))):
                bb[bit >> 3] |= (1 << (bit & 7))
                w._free_blocks[gi] -= 1; w._next_blk[gi] = bit + 1; w._dirty = True
                return bno
    raise RuntimeError("no 4KB-isolated free block available")

def write_data_isolated(w: Ext2Writer, data: bytes, forbid_pgs: set[int], forbid_gis: set[int]) -> tuple[list[int], list[int], list[int]]:
    need, ppb = (len(data) + BS - 1) // BS, BS // 4
    direct, l1, l2 = min(need, 12), min(max(need - 12, 0), ppb), max(need - 12 - ppb, 0)
    iblock, d_blks, m_blks = [0] * 15, [], []
    def put_d(chunk: bytes) -> int:
        b = alloc_block_isolated(w, forbid_pgs, forbid_gis)
        w.wblk(b, chunk.ljust(BS, b"\x00")); d_blks.append(b)
        return b
    for i in range(direct):
        iblock[i] = put_d(data[i * BS : (i + 1) * BS])
    pos = direct * BS
    if l1:
        l1b = alloc_block_isolated(w, forbid_pgs, forbid_gis); m_blks.append(l1b); iblock[12] = l1b
        ptrs = [put_d(data[pos + i * BS : pos + (i + 1) * BS]) for i in range(l1)]; pos += l1 * BS
        w.wblk(l1b, b"".join(struct.pack("<I", p) for p in ptrs).ljust(BS, b"\x00"))
    if l2:
        l2b = alloc_block_isolated(w, forbid_pgs, forbid_gis); m_blks.append(l2b); iblock[13] = l2b
        l2ptrs, rem = [], l2
        while rem > 0:
            cnt, pb = min(ppb, rem), alloc_block_isolated(w, forbid_pgs, forbid_gis); m_blks.append(pb)
            ptrs = [put_d(data[pos + i * BS : pos + (i + 1) * BS]) for i in range(cnt)]
            pos += cnt * BS; rem -= cnt; l2ptrs.append(pb)
            w.wblk(pb, b"".join(struct.pack("<I", p) for p in ptrs).ljust(BS, b"\x00"))
        w.wblk(l2b, b"".join(struct.pack("<I", p) for p in l2ptrs).ljust(BS, b"\x00"))
    return iblock, d_blks, m_blks

def build_clean_image(base_img: Path, out_img: Path, shim_bytes: bytes, wbi_stream: bytes | None = None) -> tuple[int, list[int], int]:
    shutil.copyfile(base_img, out_img)
    w = Ext2Writer(out_img)
    lib_ino, v4_ino = w.lookup("/lib"), w.lookup("/lib/viewUnified4.so")
    assert lib_ino is not None and v4_ino is not None and w.lookup("/lib/viewUnified4_orig.so") is None
    v4_pg = (w.inode_off(v4_ino) // BS) // 4
    assert v4_pg != 0, "v4_ino unexpectedly on Page 0"
    bmap_pgs = {b // 4 for gi in range(w._ngroups) for b in w.gdt(gi)[:2]}
    cands = [b for b in w.read_inode(lib_ino)["blocks"][:12] if b and (b // 4) not in {0, v4_pg} and not _dir_hdr_wbi_hits(w.rblk(b), wbi_stream) and _lib_blk_op(w, b, "viewUnified4_orig.so")]
    if not cands:
        raise RuntimeError("no WBI1-clean /lib directory block has slack for viewUnified4_orig.so")
    cands.sort(key=lambda b: 1 if (b // 4) in bmap_pgs else 0)
    ldir_blk = cands[0]
    fixed_pgs = {0, v4_pg, ldir_blk // 4}
    forbid_bgis = {gi for gi in range(w._ngroups) if (w.gdt(gi)[0] // 4) in fixed_pgs}
    forbid_igis = {gi for gi in range(w._ngroups) if (w.gdt(gi)[1] // 4) in fixed_pgs}
    forbid_pgs = fixed_pgs | bmap_pgs
    orig_raw = bytes(w.read_inode(v4_ino)["raw"])
    orig_ino, orig_iblk = alloc_inode_isolated(w, (v4_ino - 1) // w.inodes_per_group, forbid_pgs, forbid_igis)
    forbid_pgs.add(orig_iblk // 4)
    w.write_inode(orig_ino, orig_raw)
    assert _lib_blk_op(w, ldir_blk, "viewUnified4_orig.so", orig_ino)
    iblock, d_blks, m_blks = write_data_isolated(w, shim_bytes, forbid_pgs, forbid_bgis)
    new_raw = bytearray(orig_raw)
    struct.pack_into("<I", new_raw, 4, len(shim_bytes))
    struct.pack_into("<I", new_raw, 28, (len(d_blks) + len(m_blks)) * (BS // 512))
    struct.pack_into("<15I", new_raw, 40, *iblock)
    struct.pack_into("<I", new_raw, 108, 0)
    w.write_inode(v4_ino, bytes(new_raw))
    w.close()
    return orig_ino, d_blks + m_blks, ldir_blk

def fsck_verify_ext2(img_path: Path, v4_ino: int, orig_ino: int, expect_fb: int, expect_fi: int) -> tuple[bool, str]:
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
            blim, ilim = min(r.blocks_per_group, r.blocks_count - base), min(r.inodes_per_group, r.inodes_count - gi * r.inodes_per_group)
            bmp_fb = sum(1 for b in range(blim) if not (bb[b >> 3] & (1 << (b & 7))))
            bmp_fi = sum(1 for i in range(ilim) if not (ib[i >> 3] & (1 << (i & 7))))
            if bmp_fb != g_fb or bmp_fi != g_fi:
                return False, f"group {gi} bitmap mismatch fb=({bmp_fb},{g_fb}) fi=({bmp_fi},{g_fi})"
            sum_fb += g_fb; sum_fi += g_fi
        if (sum_fb, sum_fi) != (r.free_blocks, r.free_inodes) or (sum_fb, sum_fi) != (expect_fb, expect_fi):
            return False, f"count mismatch sb=({r.free_blocks},{r.free_inodes}) sum=({sum_fb},{sum_fi})"
        claimed, exp_meta = {}, {}
        for ino in range(1, r.inodes_count + 1):
            gi, bit = (ino - 1) // r.inodes_per_group, (ino - 1) % r.inodes_per_group
            if (ino != 2 and ino < first_ino) or not (ib_maps[gi][bit >> 3] & (1 << (bit & 7))):
                continue
            r.f.seek(r.gdt(gi)[2] * BS + bit * 128); iraw = r.f.read(128)
            mode, uid, _sz = struct.unpack_from("<HHI", iraw, 0)
            gid, links, iblks = struct.unpack_from("<HHI", iraw, 24)
            ib, facl = struct.unpack_from("<15I", iraw, 40), struct.unpack_from("<I", iraw, 104)[0]
            if mode == 0:
                continue
            ftype, cnt_1k = mode & 0o170000, 0
            if ftype in (0o100000, 0o040000) or (ftype == 0o120000 and iblks > 0):
                stack = [(b, 0) for b in ib[:12] if b] + [(b, lv) for lv, b in enumerate(ib[12:15], 1) if b] + ([(facl, 0)] if facl else [])
                while stack:
                    bno, lv = stack.pop()
                    bgi, bbit = (bno - r.first_data_block) // r.blocks_per_group, (bno - r.first_data_block) % r.blocks_per_group
                    if bno < r.first_data_block or bno >= r.blocks_count or not (bb_maps[bgi][bbit >> 3] & (1 << (bbit & 7))):
                        return False, f"ino {ino} invalid/free blk {bno}"
                    if bno in claimed:
                        return False, f"cross-linked blk {bno} ({claimed[bno]} vs {ino})"
                    claimed[bno] = ino; cnt_1k += 1
                    if lv > 0:
                        stack.extend((c, lv - 1) for c in r._ptrs(bno) if c)
            if ino in (v4_ino, orig_ino):
                exp_meta[ino] = (mode, uid, gid, links)
                if iblks != cnt_1k * 2 or links != 1 or (mode & 0o170000) != 0o100000:
                    return False, f"ino {ino} bad meta iblks={iblks}/{cnt_1k*2}"
        if exp_meta.get(v4_ino) != exp_meta.get(orig_ino):
            return False, f"v4/orig meta mismatch: {exp_meta}"
        seen: set[str] = set()
        for bno in [b for b in r.inode(r.lookup("/lib"))["blocks"][:12] if b]:
            bdata, off = r.block(bno), 0
            while off < BS:
                c_ino, rec_l, nl, _ft = struct.unpack_from("<IHBB", bdata, off)
                if rec_l < 8 or (rec_l & 3) or off + rec_l > BS:
                    return False, f"/lib blk {bno} bad rec_len={rec_l}"
                if c_ino:
                    nm = bdata[off + 8 : off + 8 + nl].decode("latin-1")
                    if nm in seen:
                        return False, f"duplicate /lib entry {nm}"
                    seen.add(nm)
                off += rec_l
        return True, f"claimed_blks={len(claimed):,} free_b={sum_fb} free_i={sum_fi} /lib_entries={len(seen)}"
    finally:
        r.close()

def verify_wbi1_clean(r0: Ext2Reader, r1: Ext2Reader, lib_ino: int, v4_ino: int, ldir_blk: int, new_blks: list[int], wbi: bytes) -> tuple[bool, str]:
    m0, m1 = r0.inode(lib_ino), r1.inode(lib_ino)
    if m1["size"] != m0["size"] or m1["blocks"] != m0["blocks"]:
        return False, f"/lib inode changed: size={m1['size']}"
    dir_hits = _dir_hdr_wbi_hits(r0.block(ldir_blk), wbi)
    gi, li = (v4_ino - 1) // r0.inodes_per_group, (v4_ino - 1) % r0.inodes_per_group
    iblk = r0.block(r0.gdt(gi)[2] + (li * 128) // BS)[(li * 128) % BS : (li * 128) % BS + 64]
    ino_hits = [k for k in range(0, 56, 8) if any(iblk[k : k + 8]) and len(set(iblk[k : k + 8])) >= 3 and (b"\x00" + iblk[k : k + 8]) in wbi]
    not_free = [bno for bno in new_blks if r0.block(r0.gdt((bno - r0.first_data_block) // r0.blocks_per_group)[0])[((bno - r0.first_data_block) % r0.blocks_per_group) >> 3] & (1 << (((bno - r0.first_data_block) % r0.blocks_per_group) & 7))]
    return (not dir_hits and not ino_hits and not not_free), f"/lib_blks=unchanged dir{ldir_blk}_hits={dir_hits} ino{v4_ino}_hits={ino_hits} nonfree_new={not_free}"

def main() -> int:
    r_rl = subprocess.run([sys.executable, str(ROOT / "tools" / "build" / "build_ramlive.py")], capture_output=True, text=True, encoding="utf-8", errors="replace")
    rec("V01", r_rl.returncode == 0 and "PASS |" in r_rl.stdout, f"build_ramlive.py M01..M09 通过 (rc={r_rl.returncode})")
    shim_p = compile_v4_shim()
    ishim = inspect_elf(shim_p)
    base_img, out_img = ROOT / "firmware" / "backup" / "nflasha15.bin", OUT / "nflasha15_v4shim.bin"
    wbi_stream = (ROOT / "firmware" / "backup" / "nflasha5.bin").read_bytes()[0x200:]
    r0 = Ext2Reader(base_img)
    lib_ino, v4_ino = r0.lookup("/lib"), r0.lookup("/lib/viewUnified4.so")
    raw_im, raw_obj = r0.read_file(r0.lookup("/bin/im.elf")), r0.read_file(r0.lookup("/lib/libObj.so"))
    raw_v2, raw_v4 = r0.read_file(r0.lookup("/lib/viewUnified2.so")), r0.read_file(v4_ino)
    base_fb, base_fi = r0.free_blocks, r0.free_inodes
    orig_v4_exps = sorted(s.name for s in ELFFile(io.BytesIO(raw_v4)).get_section_by_name(".dynsym").iter_symbols() if s["st_shndx"] != "SHN_UNDEF" and s.name.startswith("View"))
    shim_exps = sorted(s for s in ishim["exports"] if s.startswith("View"))
    bad_iso = [u for u in ishim["undef"] if "__isoc99" in u]
    ok2 = (ishim["eflags"] == TARGET_EFLAGS and not ishim["bad_ver"] and not ishim["bad_bind"] and not bad_iso
           and ishim["sonames"] == ["viewUnified4.so"] and shim_exps == orig_v4_exps and len(shim_exps) == 83 and b"session_cleaned" not in ishim["raw"])
    rec("V02", ok2, f"viewUnified4_astra.so ({ishim['size']} B) 83 导出精确对齐 GLIBC_2.4 零 ctor 写盘")
    sha_im, sha_obj, sha_v2, sha_v4 = (hashlib.sha256(x).hexdigest() for x in (raw_im, raw_obj, raw_v2, raw_v4))
    rec("V03", sha_im.startswith(EXPECT_IM_SHA16) and sha_obj.startswith(EXPECT_OBJ_SHA16) and sha_v4.startswith(EXPECT_V4_SHA16), f"原厂基线 im={sha_im[:16]} libObj={sha_obj[:16]} v4={sha_v4[:16]}")
    orig_ino, new_blks, ldir_blk = build_clean_image(base_img, out_img, ishim["raw"], wbi_stream)
    b0_bytes, b1_bytes = base_img.read_bytes(), out_img.read_bytes()
    diff_chunks = sum(1 for off in range(0, len(b0_bytes), 262144) if b0_bytes[off : off + 262144] != b1_bytes[off : off + 262144])
    rec("V04", out_img.is_file() and len(new_blks) < 64, f"生成 {out_img.name} 新块={len(new_blks)} orig_ino={orig_ino} ldir={ldir_blk} diff_256k={diff_chunks} sha256={hashlib.sha256(b1_bytes).hexdigest()[:16]}")
    ok5, msg5 = fsck_verify_ext2(out_img, v4_ino, orig_ino, base_fb - len(new_blks), base_fi - 1)
    rec("V05", ok5, f"全盘 ext2 fsck 一致性校验: {msg5}")
    r1 = Ext2Reader(out_img)
    ok6, msg6 = verify_wbi1_clean(r0, r1, lib_ino, v4_ino, ldir_blk, new_blks, wbi_stream)
    rec("V06", ok6, f"WBI1 缓存兼容: {msg6}")
    ok7 = (r1.lookup("/lib/viewUnified4.so") == v4_ino
           and hashlib.sha256(r1.read_file(r1.lookup("/bin/im.elf"))).hexdigest() == sha_im
           and hashlib.sha256(r1.read_file(r1.lookup("/lib/libObj.so"))).hexdigest() == sha_obj
           and hashlib.sha256(r1.read_file(r1.lookup("/lib/viewUnified2.so"))).hexdigest() == sha_v2
           and hashlib.sha256(r1.read_file(r1.lookup("/lib/viewUnified4_orig.so"))).hexdigest() == sha_v4
           and hashlib.sha256(r1.read_file(v4_ino)).hexdigest() == ishim["sha256"])
    r0.close(); r1.close()
    rec("V07", ok7, "回读校验: im.elf / libObj.so / viewUnified2.so / viewUnified4_orig.so / shim 哈希 100% 匹配")
    over = [f"{p.name}({len(p.read_text(encoding='utf-8').splitlines())})" for p in (SRC / "viewUnified4_astra_shim.c", Path(__file__)) if len(p.read_text(encoding="utf-8").splitlines()) > 300]
    rec("V08", not over, f"单文件行数 <= 300 校验通过 (超限={over})")
    failed = [cid for cid, ok, _ in checks if not ok]
    print(f"\n{'FAIL' if failed else 'PASS'} | V01..V08 校验完成 (失败={failed})")
    return 1 if failed else 0

if __name__ == "__main__":
    raise SystemExit(main())
