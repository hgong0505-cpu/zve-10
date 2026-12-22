#!/usr/bin/env python3
"""免 Zig 纯 Python 防覆盖原厂金库 (Immutable Vault) 与单机专属 AV4B0001 事务包动态合成器。"""
from __future__ import annotations

import hashlib
import json
import os
import shutil
import stat
import struct
import sys
import tempfile
import time
from pathlib import Path

ROOT = Path(__file__).resolve().parents[2]
for _p in (ROOT / "tools", ROOT / "tools" / "flash"):
    if str(_p) not in sys.path:
        sys.path.insert(0, str(_p))

from ext2_read import BS_DEFAULT as BS, Ext2Reader  # noqa: E402
from usb_backup_jiritsu import verify_ext2_sb_bitmaps  # noqa: E402
from usb_solidify import PREBUILT_DIR, VAULT_ROOT, sha256_file  # noqa: E402
from usb_solidify.ext2_shim_core import (  # noqa: E402
    AV4B_HDR_SIZE, PAGE_SZ, ROLE_RANKS, build_clean_image,
    fsck_verify_ext2, reader_from_buf, verify_wbi1_clean,
)
from usb_solidify.sku_gates import verify_factory_baseline  # noqa: E402


def parse_bundle_header(path: Path) -> dict:
    raw = path.read_bytes()
    if len(raw) < AV4B_HDR_SIZE:
        raise ValueError("bundle too small")
    magic, part_bytes, page_sz, page_cnt = struct.unpack_from("<8sQII", raw, 0)
    orig_sha, shim_sha = raw[0x18:0x58].decode("ascii"), raw[0x58:0x98].decode("ascii")
    body_sha = raw[0x98:0xD8].decode("ascii")
    v4_orig_sha, v4_shim_sha = raw[0xD8:0x118].decode("ascii"), raw[0x118:0x158].decode("ascii")
    exp_len = AV4B_HDR_SIZE + page_cnt * 16 + page_cnt * 2 * page_sz
    calc_body = hashlib.sha256(raw[AV4B_HDR_SIZE:]).hexdigest()
    if not (magic == b"AV4B0001" and part_bytes == 314_572_800 and page_sz == 4096 and 1 <= page_cnt <= 32 and len(raw) == exp_len and calc_body == body_sha):
        raise ValueError(f"invalid AV4B bundle: len={len(raw)}/{exp_len}")
    return {
        "part_bytes": part_bytes, "page_count": page_cnt, "orig_sha": orig_sha,
        "shim_sha": shim_sha, "body_sha": body_sha, "v4_orig_sha": v4_orig_sha, "v4_shim_sha": v4_shim_sha,
    }


def classify_diff_pages(base_bytes: bytes, shim_bytes: bytes) -> tuple[list[tuple[int, str, int, int]], list[int], str, str]:
    r0, r1 = reader_from_buf(base_bytes), reader_from_buf(shim_bytes)
    try:
        lib_ino, v4_ino, orig_ino = r1.lookup("/lib"), r1.lookup("/lib/viewUnified4.so"), r1.lookup("/lib/viewUnified4_orig.so")
        assert lib_ino is not None and v4_ino is not None and orig_ino is not None
        v4_orig_sha = hashlib.sha256(r0.read_file(v4_ino, verify=True)).hexdigest()
        v4_shim_sha = hashlib.sha256(r1.read_file(v4_ino, verify=True)).hexdigest()
        ngroups = (r0.blocks_count - r0.first_data_block + r0.blocks_per_group - 1) // r0.blocks_per_group
        bmap_blks = {b for gi in range(ngroups) for b in r0.gdt(gi)[:2]}
        v4_iblk = r0.gdt((v4_ino - 1) // r0.inodes_per_group)[2] + (((v4_ino - 1) % r0.inodes_per_group) * 128) // BS
        orig_iblk = r0.gdt((orig_ino - 1) // r0.inodes_per_group)[2] + (((orig_ino - 1) % r0.inodes_per_group) * 128) // BS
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
    page_map: dict[int, set[str]] = {}
    for b in diff_1k:
        role = (
            "SBGD" if b in (1, 2) else "V4IN" if b == v4_iblk else "LDIR" if b in lib_dblks
            else "OINO" if b == orig_iblk else "BMAP" if b in bmap_blks else "DATA" if b in shim_blks else ""
        )
        if not role:
            raise RuntimeError(f"unclassified diff 1KB block {b}")
        page_map.setdefault(b // 4, set()).add(role)
    overlap = {p: rs for p, rs in page_map.items() if len(rs) != 1}
    if overlap:
        raise RuntimeError(f"cross-stage 4KB page overlap detected: {overlap}")
    return [(p, next(iter(page_map[p])), *ROLE_RANKS[next(iter(page_map[p]))]) for p in sorted(page_map)], diff_1k, v4_orig_sha, v4_shim_sha


def simulate_powerloss_stages(base_bytes: bytes, shim_bytes: bytes, pages: list[tuple[int, str, int, int]], v4_orig_sha: str, v4_shim_sha: str) -> tuple[bool, str]:
    r_init = reader_from_buf(base_bytes)
    exp_v4_ino = r_init.lookup("/lib/viewUnified4.so")
    r_init.close()
    valid_v4, work = {v4_orig_sha, v4_shim_sha}, bytearray(base_bytes)
    for rk in sorted({p[2] for p in pages}):
        for pidx, _role, ir, _rr in pages:
            if ir == rk:
                work[pidx * PAGE_SZ : (pidx + 1) * PAGE_SZ] = shim_bytes[pidx * PAGE_SZ : (pidx + 1) * PAGE_SZ]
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
                work[pidx * PAGE_SZ : (pidx + 1) * PAGE_SZ] = base_bytes[pidx * PAGE_SZ : (pidx + 1) * PAGE_SZ]
        r = reader_from_buf(work)
        try:
            ino = r.lookup("/lib/viewUnified4.so")
            if ino != exp_v4_ino or hashlib.sha256(r.read_file(ino, verify=True)).hexdigest() != v4_orig_sha:
                return False, f"reverse rank {rk} broke factory /lib/viewUnified4.so"
        finally:
            r.close()
    return (bytes(work) == base_bytes), "正逆向各 6 级断电切片 /lib/viewUnified4*.so 100% 可读且终态逐字节闭合"


def write_bundle(out_p: Path, base_bytes: bytes, shim_bytes: bytes, pages: list[tuple[int, str, int, int]], v4_orig_sha: str, v4_shim_sha: str) -> None:
    orig_sha, shim_sha = hashlib.sha256(base_bytes).hexdigest(), hashlib.sha256(shim_bytes).hexdigest()
    ent_buf, pay_buf = bytearray(), bytearray()
    for pidx, role, ir, rr in pages:
        ent_buf += struct.pack("<IHH4sI", pidx, ir, rr, role.encode("ascii"), 0)
        off = pidx * PAGE_SZ
        pay_buf += base_bytes[off : off + PAGE_SZ] + shim_bytes[off : off + PAGE_SZ]
    body = bytes(ent_buf + pay_buf)
    hdr = bytearray(AV4B_HDR_SIZE)
    struct.pack_into("<8sQII", hdr, 0, b"AV4B0001", len(base_bytes), PAGE_SZ, len(pages))
    hdr[0x18:0x58], hdr[0x58:0x98] = orig_sha.encode("ascii"), shim_sha.encode("ascii")
    hdr[0x98:0xD8] = hashlib.sha256(body).hexdigest().encode("ascii")
    hdr[0xD8:0x118], hdr[0x118:0x158] = v4_orig_sha.encode("ascii"), v4_shim_sha.encode("ascii")
    out_p.write_bytes(bytes(hdr) + body)


def _set_readonly(path: Path) -> None:
    try:
        os.chmod(path, stat.S_IREAD | stat.S_IRGRP | stat.S_IROTH)
    except OSError:
        pass


def find_existing_locked_vault(vault_root: Path = VAULT_ROOT, vault_id: str | None = None, a5_tail_sha: str = "") -> Path | None:
    if not vault_root.is_dir():
        return None
    locked = sorted(d for d in vault_root.iterdir() if d.is_dir() and (d / "factory" / ".vault_locked").is_file())
    if vault_id or a5_tail_sha:
        if vault_id and (vault_root / vault_id) in locked:
            return vault_root / vault_id
        matches: list[Path] = []
        for d in locked:
            a5_p = d / "factory" / "nflasha5.bin"
            if not a5_p.is_file():
                continue
            tail = a5_p.open("rb").read(4096)[512:4096]
            drop_vid = hashlib.sha256(b"\x00" * 512 + tail).hexdigest()[:12]
            tail_sha = hashlib.sha256(tail).hexdigest()
            if (vault_id and drop_vid == vault_id) or (a5_tail_sha and tail_sha.startswith(a5_tail_sha)):
                matches.append(d)
        return matches[0] if len(matches) == 1 else None
    return locked[0] if len(locked) == 1 else None


def verify_locked_vault(vault_dir: Path) -> dict:
    lock_file = vault_dir / "factory" / ".vault_locked"
    if not lock_file.is_file():
        raise FileNotFoundError(f"金库未锁定: {lock_file}")
    meta = json.loads(lock_file.read_text(encoding="utf-8"))
    for part, info in meta["partitions"].items():
        p = vault_dir / "factory" / f"{part}.bin"
        if not p.is_file() or p.stat().st_size != info["size"] or sha256_file(p) != info["sha256"]:
            raise RuntimeError(f"金库分区完整性校验失败: {p}")
    return meta


def seal_factory_vault(src_dir: Path, shim_so_path: Path | None = None, vault_root: Path = VAULT_ROOT, fw_version: str = "30110_06.2026060501") -> tuple[Path, dict]:
    shim_p = shim_so_path or (PREBUILT_DIR / "viewUnified4_astra.so")
    gate_info = verify_factory_baseline(src_dir / "nflasha15.bin", src_dir / "nflasha5.bin", shim_p, check_dt_needed_scan=True)
    if (src_dir / "nflasha7.bin").is_file():
        ok7, msg7 = verify_ext2_sb_bitmaps(src_dir / "nflasha7.bin")
        if not ok7:
            raise ValueError(f"nflasha7.bin ext2 防脑裂校验失败: {msg7}")
    vid = gate_info["wbi_device_id"]
    vault_dir = vault_root / vid
    fac_dir = vault_dir / "factory"
    lock_file = fac_dir / ".vault_locked"
    if lock_file.is_file():
        return vault_dir, verify_locked_vault(vault_dir)
    fac_dir.mkdir(parents=True, exist_ok=True)
    parts_meta: dict[str, dict] = {}
    for part in ("nflasha15", "nflasha5", "nflasha7", "nflasha2"):
        sp = src_dir / f"{part}.bin"
        if not sp.is_file():
            if part in ("nflasha15", "nflasha5"):
                raise FileNotFoundError(f"缺少必选原厂备份分区 {sp}")
            continue
        dp = fac_dir / f"{part}.bin"
        if sp.resolve() != dp.resolve():
            shutil.copy2(sp, dp)
        _set_readonly(dp)
        parts_meta[part] = {"size": dp.stat().st_size, "sha256": sha256_file(dp)}
    manifest = {
        "schema_version": 1, "vault_id": vid, "fw_version": fw_version,
        "sealed_at": time.strftime("%Y-%m-%dT%H:%M:%SZ", time.gmtime()),
        "partitions": parts_meta, "sku_gate": gate_info,
    }
    lock_file.write_text(json.dumps(manifest, indent=2, ensure_ascii=False) + "\n", encoding="utf-8")
    _set_readonly(lock_file)
    return vault_dir, manifest


def extract_factory_v4_bytes(vault_dir: Path) -> tuple[bytes, str]:
    r = Ext2Reader(vault_dir / "factory" / "nflasha15.bin")
    try:
        raw = r.read_file(r.lookup("/lib/viewUnified4.so"), verify=True)
    finally:
        r.close()
    return raw, hashlib.sha256(raw).hexdigest()


def synthesize_device_bundle(vault_dir: Path, out_bundle: Path | None = None, shim_so_path: Path | None = None, force_rebuild: bool = False) -> tuple[Path, dict]:
    vmeta = verify_locked_vault(vault_dir)
    shim_p = shim_so_path or (PREBUILT_DIR / "viewUnified4_astra.so")
    shim_raw = shim_p.read_bytes()
    shim_so_sha = hashlib.sha256(shim_raw).hexdigest()
    bundle_p = out_bundle or (vault_dir / "v4_usb_tx.bundle")
    if bundle_p.is_file() and not force_rebuild:
        bmeta = parse_bundle_header(bundle_p)
        if bmeta["orig_sha"] == vmeta["partitions"]["nflasha15"]["sha256"] and bmeta["v4_shim_sha"] == shim_so_sha:
            return bundle_p, bmeta
    a15_p, a5_p = vault_dir / "factory" / "nflasha15.bin", vault_dir / "factory" / "nflasha5.bin"
    gate_info = verify_factory_baseline(a15_p, a5_p, shim_p, check_dt_needed_scan=False)
    wbi_stream = a5_p.read_bytes()[0x200:]
    r0 = Ext2Reader(a15_p)
    lib_ino, v4_ino, base_fb, base_fi = r0.lookup("/lib"), r0.lookup("/lib/viewUnified4.so"), r0.free_blocks, r0.free_inodes
    r0.close()
    bundle_p.parent.mkdir(parents=True, exist_ok=True)
    fd, tmp_str = tempfile.mkstemp(prefix="_astra_shim_", suffix=".ext2.tmp", dir=str(bundle_p.parent))
    os.close(fd)
    tmp_img = Path(tmp_str)
    try:
        orig_ino, new_blks, ldir_blk = build_clean_image(a15_p, tmp_img, shim_raw, wbi_stream)
        ok_fsck, msg_fsck = fsck_verify_ext2(tmp_img, v4_ino, orig_ino, base_fb - len(new_blks), base_fi - 1)
        if not ok_fsck:
            raise RuntimeError(f"合成镜像 ext2 fsck 失败: {msg_fsck}")
        r_base, r_shim = Ext2Reader(a15_p), Ext2Reader(tmp_img)
        try:
            ok_wbi, msg_wbi = verify_wbi1_clean(r_base, r_shim, lib_ino, v4_ino, ldir_blk, new_blks, wbi_stream)
        finally:
            r_base.close(); r_shim.close()
        if not ok_wbi:
            raise RuntimeError(f"合成镜像 WBI1 兼容性核验失败: {msg_wbi}")
        base_bytes, shim_bytes = a15_p.read_bytes(), tmp_img.read_bytes()
    finally:
        tmp_img.unlink(missing_ok=True)
    pages, diff_1k, v4_orig_sha, v4_shim_sha = classify_diff_pages(base_bytes, shim_bytes)
    ok_pl, msg_pl = simulate_powerloss_stages(base_bytes, shim_bytes, pages, v4_orig_sha, v4_shim_sha)
    if not ok_pl:
        raise RuntimeError(f"正逆向 6 级断电模拟门禁未通过: {msg_pl}")
    write_bundle(bundle_p, base_bytes, shim_bytes, pages, v4_orig_sha, v4_shim_sha)
    bmeta = parse_bundle_header(bundle_p)
    report = {
        **bmeta, "vault_id": vmeta["vault_id"], "orig_ino": orig_ino, "ldir_blk": ldir_blk,
        "new_1k_blocks": len(new_blks), "diff_1k_blocks": len(diff_1k),
        "fsck": msg_fsck, "wbi1_clean": msg_wbi, "powerloss_sim": msg_pl, "v4_orig_size": gate_info["v4_orig_size"],
    }
    (vault_dir / "bundle_synthesis_report.json").write_text(json.dumps(report, indent=2, ensure_ascii=False) + "\n", encoding="utf-8")
    return bundle_p, report
