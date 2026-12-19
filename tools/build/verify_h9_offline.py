#!/usr/bin/env python3
"""
H9-R1 / H9-R2 离线加固回归验证套件（全程零 USB 真机接触）：
  FI01..FI04: 4 类极端布局漂移基线下的 4KB 禁区隔离分配、全盘 ext2 fsck 与正逆向 6 级断电切片闭合；
  JL01..JL04: jiritsu_lib.py 重枚举瞬态 EACCES/EBUSY 退避恢复、句柄显式释放与精确 PID 驱动缺失诊断。
"""
from __future__ import annotations

import errno
import shutil
import sys
from pathlib import Path
from unittest import mock

import usb.core

ROOT = Path(__file__).resolve().parents[2]
sys.path.insert(0, str(ROOT / "tools" / "build"))
sys.path.insert(0, str(ROOT / "tools" / "flash"))
sys.path.insert(0, str(ROOT / "tools" / "flash" / "camtool"))

from build_usb_v4_tx import classify_diff_pages, simulate_powerloss_stages  # noqa: E402
from build_v4_shim_image import build_clean_image, fsck_verify_ext2  # noqa: E402
from ext2_read import Ext2Reader  # noqa: E402
from ext2_write import BS, Ext2Writer  # noqa: E402
import jiritsu_lib as jl  # noqa: E402

checks: list[tuple[str, bool, str]] = []


def rec(cid: str, ok: bool, msg: str) -> None:
    checks.append((cid, ok, msg))
    print(f"  [{'OK' if ok else 'FAIL'}] {cid}: {msg}")


def run_fi_case(cid: str, base_src: Path, shim_raw: bytes, wbi_stream: bytes, mutator) -> None:
    t_base = ROOT / "build_out" / f"_fi_{cid}_base.tmp"
    t_out = ROOT / "build_out" / f"_fi_{cid}_out.tmp"
    try:
        shutil.copyfile(base_src, t_base)
        desc = mutator(t_base)
        r0 = Ext2Reader(t_base)
        v4_ino, fb0, fi0 = r0.lookup("/lib/viewUnified4.so"), r0.free_blocks, r0.free_inodes
        r0.close()
        orig_ino, new_blks, ldir_blk = build_clean_image(t_base, t_out, shim_raw, wbi_stream)
        ok_fsck, msg_fsck = fsck_verify_ext2(t_out, v4_ino, orig_ino, fb0 - len(new_blks), fi0 - 1)
        b0, b1 = t_base.read_bytes(), t_out.read_bytes()
        pages, _diff_1k, v4o_sha, v4s_sha = classify_diff_pages(b0, b1)
        ok_pl, msg_pl = simulate_powerloss_stages(b0, b1, pages, v4o_sha, v4s_sha)
        ok = ok_fsck and ok_pl
        rec(cid, ok, f"{desc} -> orig_ino={orig_ino} ldir={ldir_blk} first_blk={new_blks[0]}(p{new_blks[0]//4}) pages={len(pages)} ({msg_fsck if not ok_fsck else 'fsck+pl OK'})")
    finally:
        t_base.unlink(missing_ok=True)
        t_out.unlink(missing_ok=True)


def mut_fi01_data_bmap(p: Path) -> str:
    w = Ext2Writer(p)
    try:
        for gi in range(16):
            bb, base = w._bb[gi], gi * w.blocks_per_group + w.first_data_block
            lim = min(w.blocks_per_group, w.blocks_count - base)
            for bit in range(lim):
                bno = base + bit
                if gi == 15 and bno == 131072:
                    if bb[bit >> 3] & (1 << (bit & 7)):
                        bb[bit >> 3] &= ~(1 << (bit & 7)); w._free_blocks[gi] += 1
                    continue
                if not (bb[bit >> 3] & (1 << (bit & 7))):
                    bb[bit >> 3] |= (1 << (bit & 7)); w._free_blocks[gi] -= 1
            w._dirty = True
    finally:
        w.close()
    return "G00..G15 仅留碰撞块 131072(Page 32768==G16_BMAP)"


def mut_fi02_oino_v4in(p: Path) -> str:
    w = Ext2Writer(p)
    try:
        gi, itab, ib = 23, w.gdt(23)[2], w._ib[23]
        for bit in range(w.inodes_per_group):
            iblk = itab + (bit * 128) // BS
            if not (ib[bit >> 3] & (1 << (bit & 7))) and (iblk // 4) != 47109:
                ib[bit >> 3] |= (1 << (bit & 7)); w._free_inodes[gi] -= 1
        w._dirty = True
    finally:
        w.close()
    return "G23 仅留与 V4IN 共处 Page 47109 的空闲 inode"


def mut_fi03_oino_bmap(p: Path) -> str:
    w = Ext2Writer(p)
    try:
        for gi in range(w._ngroups):
            ib = w._ib[gi]
            for bit in range(w.inodes_per_group):
                ino = gi * w.inodes_per_group + bit + 1
                if not (ib[bit >> 3] & (1 << (bit & 7))) and not (gi == 0 and 11 <= ino <= 25):
                    ib[bit >> 3] |= (1 << (bit & 7)); w._free_inodes[gi] -= 1
        w._dirty = True
    finally:
        w.close()
    return "全盘仅留 G00 Page 65(ino 11..24==G00_IB) 与 Page 66(ino 25)"


def mut_fi04_ldir_shift(p: Path) -> str:
    w = Ext2Writer(p)
    try:
        b47, b53 = w.rblk(47335), w.rblk(53600)
        w.wblk(47335, b53); w.wblk(53600, b47)
    finally:
        w.close()
    return "对调 /lib 目录块 53600 与 47335 空隙迫使 LDIR 动态迁移"


def verify_jiritsu_usb_hardening() -> None:
    disposed: list[object] = []

    class FakeDev:
        def __init__(self, pid: int, exc: Exception | None = None) -> None:
            self.idVendor, self.idProduct, self._exc = 0x054C, pid, exc

        def ctrl_transfer(self, *_a, **_kw):
            if self._exc:
                raise self._exc
            return b"\x12" * 18

    with mock.patch.object(jl.usb.util, "dispose_resources", side_effect=lambda d: disposed.append(d)):
        # JL01: EACCES(13) / backend_error_code=-3 -> 'busy' (not 'no_driver') + handle disposed
        d_busy = FakeDev(jl.SVC_PID, usb.core.USBError("Access denied", -3, errno.EACCES))
        with mock.patch.object(jl, "find", side_effect=lambda pid: d_busy if pid == jl.SVC_PID else None):
            st1 = jl.probe_usb_state()
        rec("JL01", st1 == "busy" and d_busy in disposed, f"054C:0336 EACCES(-3,13) 识别为 '{st1}' 且显式释放句柄")

        # JL02: NotImplementedError / NOT_SUPPORTED(-12) -> 'no_driver' with exact 054C:0336 PID in LAST_ERROR
        d_nodrv = FakeDev(jl.SVC_PID, NotImplementedError("Operation not supported"))
        with mock.patch.object(jl, "find", side_effect=lambda pid: d_nodrv if pid == jl.SVC_PID else None):
            st2 = jl.probe_usb_state()
            conn2 = jl.connect_hardened(attempts=2, timeout=5, verbose=False)
        rec("JL02", st2 == "no_driver" and conn2 is None and "054C:0336" in jl.LAST_ERROR,
            f"054C:0336 缺驱动精确报错: {jl.LAST_ERROR}")

        # JL03: Transient EACCES x2 during 054C:0336 re-enumeration recovers without reset_devices()
        seq = [
            FakeDev(jl.SVC_PID, usb.core.USBError("Access denied", -3, errno.EACCES)),
            FakeDev(jl.SVC_PID, usb.core.USBError("Resource busy", -6, errno.EBUSY)),
            FakeDev(jl.SVC_PID, None),
        ]
        idx = {"i": 0}

        def fake_find_seq(pid: int):
            if pid != jl.SVC_PID:
                return None
            cur = seq[min(idx["i"], len(seq) - 1)]
            return cur

        def fake_sleep(_s: float) -> None:
            idx["i"] += 1

        fake_j = object()
        with mock.patch.object(jl, "find", side_effect=fake_find_seq), \
             mock.patch.object(jl.time, "sleep", side_effect=fake_sleep), \
             mock.patch.object(jl, "reset_devices") as m_rst, \
             mock.patch.object(jl, "connect", return_value=fake_j), \
             mock.patch.object(jl, "health", return_value=True):
            conn3 = jl.connect_hardened(attempts=2, timeout=5, verbose=False)
        rec("JL03", conn3 is fake_j and m_rst.call_count == 0,
            f"重枚举瞬态 EACCES->EBUSY->OK 无损退避建连成功 (reset_calls={m_rst.call_count})")

        # JL04: ENODEV(-4) during descriptor probe classified as 'absent'
        d_gone = FakeDev(jl.MSC_PID, usb.core.USBError("No such device", -4, errno.ENODEV))
        with mock.patch.object(jl, "find", side_effect=lambda pid: d_gone if pid == jl.MSC_PID else None):
            st4 = jl.probe_usb_state()
        rec("JL04", st4 == "absent", f"重枚举瞬态消失 ENODEV(-4) 识别为 '{st4}'")


def main() -> int:
    base_src = ROOT / "firmware" / "backup" / "nflasha15.bin"
    shim_raw = (ROOT / "build_out" / "viewUnified4_astra.so").read_bytes()
    wbi_stream = (ROOT / "firmware" / "backup" / "nflasha5.bin").read_bytes()[0x200:]
    run_fi_case("FI01", base_src, shim_raw, wbi_stream, mut_fi01_data_bmap)
    run_fi_case("FI02", base_src, shim_raw, wbi_stream, mut_fi02_oino_v4in)
    run_fi_case("FI03", base_src, shim_raw, wbi_stream, mut_fi03_oino_bmap)
    run_fi_case("FI04", base_src, shim_raw, wbi_stream, mut_fi04_ldir_shift)
    verify_jiritsu_usb_hardening()
    failed = [cid for cid, ok, _ in checks if not ok]
    print(f"\n{'FAIL' if failed else 'PASS'} | FI01..FI04 + JL01..JL04 离线加固回归校验完成 (失败={failed})")
    return 1 if failed else 0


if __name__ == "__main__":
    raise SystemExit(main())
