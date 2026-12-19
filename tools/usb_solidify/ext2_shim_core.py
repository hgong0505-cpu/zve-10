#!/usr/bin/env python3
"""纯 Python 零 Zig 依赖的 ext2 4KB 禁区隔离镜像合成、全盘 fsck 与 AV4B0001 6 级断电模拟内核。"""
from __future__ import annotations

import hashlib
import shutil
import struct
import sys
from pathlib import Path

ROOT = Path(__file__).resolve().parents[2]
if str(ROOT / "tools" / "flash") not in sys.path:
    sys.path.insert(0, str(ROOT / "tools" / "flash"))

from ext2_read import Ext2Reader  # noqa: E402
from ext2_write import BS, Ext2Writer  # noqa: E402

AV4B_HDR_SIZE = 0x180
PAGE_SZ = 4096
ROLE_RANKS: dict[str, tuple[int, int]] = {
    "DATA": (10, 40),
    "OINO": (20, 35),
    "BMAP": (25, 30),
    "LDIR": (30, 20),
    "V4IN": (40, 10),
    "SBGD": (50, 50),
}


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


def _alloc_inode_isolated(w: Ext2Writer, pref_gi: int, forbid_pgs: set[int], forbid_gis: set[int]) -> tuple[int, int]:
    first_ino = struct.unpack_from("<I", w.sb, 84)[0]
    for gi in sorted(range(w._ngroups), key=lambda g: (0 if g == pref_gi else 1, abs(g - pref_gi), g)):
        if gi in forbid_gis or w._free_inodes[gi] <= 0:
            continue
        itab, ib = w.gdt(gi)[2], w._ib[gi]
        for bit in range(w.inodes_per_group):
            ino, iblk = gi * w.inodes_per_group + bit + 1, itab + (bit * 128) // BS
            if first_ino <= ino <= w.inodes_count and (iblk // 4) not in forbid_pgs and not (ib[bit >> 3] & (1 << (bit & 7))):
                ib[bit >> 3] |= (1 << (bit & 7))
                w._free_inodes[gi] -= 1
                w._dirty = True
                return ino, iblk
    raise RuntimeError("no 4KB-isolated free inode available")


def _alloc_block_isolated(w: Ext2Writer, forbid_pgs: set[int], forbid_gis: set[int]) -> int:
    for gi in range(w._ngroups):
        if gi in forbid_gis or w._free_blocks[gi] <= 0:
            continue
        bb, base = w._bb[gi], gi * w.blocks_per_group + w.first_data_block
        limit, start = min(w.blocks_per_group, w.blocks_count - base), w._next_blk[gi]
        for bit in (*range(start, limit), *range(0, start)):
            bno = base + bit
            if (bno // 4) not in forbid_pgs and not (bb[bit >> 3] & (1 << (bit & 7))):
                bb[bit >> 3] |= (1 << (bit & 7))
                w._free_blocks[gi] -= 1
                w._next_blk[gi] = bit + 1
                w._dirty = True
                return bno
    raise RuntimeError("no 4KB-isolated free block available")


def _write_data_isolated(w: Ext2Writer, data: bytes, forbid_pgs: set[int], forbid_gis: set[int]) -> tuple[list[int], list[int], list[int]]:
    need, ppb = (len(data) + BS - 1) // BS, BS // 4
    direct, l1, l2 = min(need, 12), min(max(need - 12, 0), ppb), max(need - 12 - ppb, 0)
    iblock, d_blks, m_blks = [0] * 15, [], []

    def put_d(chunk: bytes) -> int:
        b = _alloc_block_isolated(w, forbid_pgs, forbid_gis)
        w.wblk(b, chunk.ljust(BS, b"\x00"))
        d_blks.append(b)
        return b

    for i in range(direct):
        iblock[i] = put_d(data[i * BS : (i + 1) * BS])
    pos = direct * BS
    if l1:
        l1b = _alloc_block_isolated(w, forbid_pgs, forbid_gis)
        m_blks.append(l1b)
        iblock[12] = l1b
        ptrs = [put_d(data[pos + i * BS : pos + (i + 1) * BS]) for i in range(l1)]
        pos += l1 * BS
        w.wblk(l1b, b"".join(struct.pack("<I", p) for p in ptrs).ljust(BS, b"\x00"))
    if l2:
        l2b = _alloc_block_isolated(w, forbid_pgs, forbid_gis)
        m_blks.append(l2b)
        iblock[13] = l2b
        l2ptrs, rem = [], l2
        while rem > 0:
            cnt, pb = min(ppb, rem), _alloc_block_isolated(w, forbid_pgs, forbid_gis)
            m_blks.append(pb)
            ptrs = [put_d(data[pos + i * BS : pos + (i + 1) * BS]) for i in range(cnt)]
            pos += cnt * BS
            rem -= cnt
            l2ptrs.append(pb)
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
    cands = [
        b for b in w.read_inode(lib_ino)["blocks"][:12]
        if b and (b // 4) not in {0, v4_pg} and not _dir_hdr_wbi_hits(w.rblk(b), wbi_stream) and _lib_blk_op(w, b, "viewUnified4_orig.so")
    ]
    if not cands:
        w.close()
        raise RuntimeError("no WBI1-clean /lib directory block has slack for viewUnified4_orig.so")
    cands.sort(key=lambda b: 1 if (b // 4) in bmap_pgs else 0)
    ldir_blk = cands[0]
    fixed_pgs = {0, v4_pg, ldir_blk // 4}
    forbid_bgis = {gi for gi in range(w._ngroups) if (w.gdt(gi)[0] // 4) in fixed_pgs}
    forbid_igis = {gi for gi in range(w._ngroups) if (w.gdt(gi)[1] // 4) in fixed_pgs}
    forbid_pgs = fixed_pgs | bmap_pgs
    orig_raw = bytes(w.read_inode(v4_ino)["raw"])
    orig_ino, orig_iblk = _alloc_inode_isolated(w, (v4_ino - 1) // w.inodes_per_group, forbid_pgs, forbid_igis)
    forbid_pgs.add(orig_iblk // 4)
    w.write_inode(orig_ino, orig_raw)
    assert _lib_blk_op(w, ldir_blk, "viewUnified4_orig.so", orig_ino)
    iblock, d_blks, m_blks = _write_data_isolated(w, shim_bytes, forbid_pgs, forbid_bgis)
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
        magic, _state = struct.unpack_from("<HH", r.sb, 56)
        first_ino = struct.unpack_from("<I", r.sb, 84)[0]
        if magic != 0xEF53:
            return False, f"bad sb magic={hex(magic)}"
        ngroups = (r.blocks_count - r.first_data_block + r.blocks_per_group - 1) // r.blocks_per_group
        sum_fb = sum_fi = 0
        bb_maps, ib_maps = [], []
        for gi in range(ngroups):
            bb_bno, ib_bno, _ = r.gdt(gi)
            r.f.seek(r.gdt_block * BS + gi * 32 + 12)
            g_fb, g_fi = struct.unpack("<HH", r.f.read(4))
            bb, ib = r.block(bb_bno), r.block(ib_bno)
            bb_maps.append(bb)
            ib_maps.append(ib)
            base = gi * r.blocks_per_group + r.first_data_block
            blim = min(r.blocks_per_group, r.blocks_count - base)
            ilim = min(r.inodes_per_group, r.inodes_count - gi * r.inodes_per_group)
            bmp_fb = sum(1 for b in range(blim) if not (bb[b >> 3] & (1 << (b & 7))))
            bmp_fi = sum(1 for i in range(ilim) if not (ib[i >> 3] & (1 << (i & 7))))
            if bmp_fb != g_fb or bmp_fi != g_fi:
                return False, f"group {gi} bitmap mismatch fb=({bmp_fb},{g_fb}) fi=({bmp_fi},{g_fi})"
            sum_fb += g_fb
            sum_fi += g_fi
        if (sum_fb, sum_fi) != (r.free_blocks, r.free_inodes) or (sum_fb, sum_fi) != (expect_fb, expect_fi):
            return False, f"count mismatch sb=({r.free_blocks},{r.free_inodes}) sum=({sum_fb},{sum_fi})"
        claimed, exp_meta = {}, {}
        for ino in range(1, r.inodes_count + 1):
            gi, bit = (ino - 1) // r.inodes_per_group, (ino - 1) % r.inodes_per_group
            if (ino != 2 and ino < first_ino) or not (ib_maps[gi][bit >> 3] & (1 << (bit & 7))):
                continue
            r.f.seek(r.gdt(gi)[2] * BS + bit * 128)
            iraw = r.f.read(128)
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
                    claimed[bno] = ino
                    cnt_1k += 1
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
    not_free = [
        bno for bno in new_blks
        if r0.block(r0.gdt((bno - r0.first_data_block) // r0.blocks_per_group)[0])[((bno - r0.first_data_block) % r0.blocks_per_group) >> 3]
        & (1 << (((bno - r0.first_data_block) % r0.blocks_per_group) & 7))
    ]
    return (not dir_hits and not ino_hits and not not_free), f"/lib_blks=unchanged dir{ldir_blk}_hits={dir_hits} ino{v4_ino}_hits={ino_hits} nonfree_new={not_free}"
