#!/usr/bin/env python3
"""纯 USB Jiritsu 通道零磨损 O_DIRECT 分区备份与防脑裂自检脚本：
  1. 经 /tmp/jiritsu/ram 运行只读 astra_odirect_dump (O_RDONLY|O_DIRECT) 绕过 WBI1 Page 0 缓存遮蔽；
  2. 校验长度、SHA-256、WBI1 / WBI_DROPPED (0x00*512+0x200快照流) 白名单及 ext2 超级块/位图防脑裂闭合。
"""
from __future__ import annotations

import argparse
import hashlib
import re
import struct
import sys
import time
from pathlib import Path

ROOT = Path(__file__).resolve().parents[2]
FLASH_DIR = ROOT / "tools" / "flash"
CAMTOOL_DIR = FLASH_DIR / "camtool"
BACKUP_DIR = ROOT / "firmware" / "backup"
_DP_DEV = CAMTOOL_DIR / "payload" / "astra_odirect_dump"
DUMPER_LOCAL = _DP_DEV if _DP_DEV.is_file() else (ROOT / "prebuilt" / "armv7" / "astra_odirect_dump")
sys.path.insert(0, str(FLASH_DIR))
sys.path.insert(0, str(CAMTOOL_DIR))

import cam  # noqa: E402
from ext2_read import Ext2Reader  # noqa: E402

DEFAULT_PARTS = [
    "nflasha2", "nflasha3", "nflasha4", "nflasha5", "nflasha6", "nflasha7", "nflasha15",
]
MUTABLE_PARTS = {"nflasha2", "nflasha6"}
RAM_MNT = "/tmp/jiritsu/ram"
CHUNK_PATH = f"{RAM_MNT}/chunk.bin"
REMOTE_DUMPER = f"{RAM_MNT}/astra_odirect_dump"
CHUNK_SHA_RE = re.compile(r"CHUNK_SHA256=([0-9a-fA-F]{64})")
DEV_SHA_RE = re.compile(r"DEV_ODIRECT_SHA256=([0-9a-fA-F]{64})")
OPENSSL_SHA_RE = re.compile(r"=\s*([0-9a-fA-F]{64})")
SHADOW_RE = re.compile(r"PAGE0_CACHE_SHADOW=(\d+)")


def sha256_bytes_or_file(p: Path) -> str:
    h = hashlib.sha256()
    with p.open("rb") as fp:
        while blk := fp.read(4 * 1024 * 1024):
            h.update(blk)
    return h.hexdigest()


def parse_hex64(rx: re.Pattern[str], text: str, label: str) -> str:
    m = rx.search(text)
    if not m:
        raise RuntimeError(f"未解析到 {label}: {text!r}")
    return m.group(1).lower()


def parse_partitions() -> dict[str, int]:
    """从相机 /proc/partitions 获取各分区真实字节数（不猜容量）。"""
    code, out = cam.sh("cat /proc/partitions", timeout=20)
    if code != 0:
        raise RuntimeError(f"读取 /proc/partitions 失败: code={code} out={out}")
    parts: dict[str, int] = {}
    for line in out.splitlines():
        cols = line.split()
        if len(cols) == 4 and cols[2].isdigit():
            parts[cols[3]] = int(cols[2]) * 1024
    return parts


def verify_ext2_sb_bitmaps(img_path: Path) -> tuple[bool, str]:
    """核验 ext2 超级块空闲计数与全组 GDT + 位图真实零位总和是否严格闭合（拦截 Page 0 脑裂镜像）。"""
    r = Ext2Reader(img_path)
    try:
        magic = struct.unpack_from("<H", r.sb, 56)[0]
        if magic != 0xEF53:
            return False, f"BAD_MAGIC:0x{magic:04x}"
        ngroups = (r.blocks_count - r.first_data_block + r.blocks_per_group - 1) // r.blocks_per_group
        sum_fb = sum_fi = 0
        for gi in range(ngroups):
            bb_bno, ib_bno, _ = r.gdt(gi)
            r.f.seek(r.gdt_block * r.block_size + gi * 32 + 12)
            g_fb, g_fi = struct.unpack("<HH", r.f.read(4))
            bb, ib = r.block(bb_bno), r.block(ib_bno)
            base = gi * r.blocks_per_group + r.first_data_block
            blim = min(r.blocks_per_group, r.blocks_count - base)
            ilim = min(r.inodes_per_group, r.inodes_count - gi * r.inodes_per_group)
            bmp_fb = sum(1 for b in range(blim) if not (bb[b >> 3] & (1 << (b & 7))))
            bmp_fi = sum(1 for i in range(ilim) if not (ib[i >> 3] & (1 << (i & 7))))
            if bmp_fb != g_fb or bmp_fi != g_fi:
                return False, f"G{gi}_BMAP_MISMATCH:fb=({bmp_fb},{g_fb}),fi=({bmp_fi},{g_fi})"
            sum_fb += g_fb
            sum_fi += g_fi
        if (sum_fb, sum_fi) != (r.free_blocks, r.free_inodes):
            return False, f"SPLIT_BRAIN_SB_MISMATCH:sb=({r.free_blocks},{r.free_inodes})!=bmp=({sum_fb},{sum_fi})"
        return True, f"groups={ngroups} free_b={sum_fb} free_i={sum_fi}"
    finally:
        r.close()


def setup_tmpfs_and_dumper(chunk_mb: int) -> None:
    if not DUMPER_LOCAL.is_file() or DUMPER_LOCAL.read_bytes()[:4] != b"\x7fELF":
        raise RuntimeError(f"缺少板端 O_DIRECT 采集载荷 {DUMPER_LOCAL}，请先运行 build_usb_v4_tx.py")
    size_mb = chunk_mb + 6
    cam.ensure_mount()
    cmd = (
        f"mkdir -p {RAM_MNT} && "
        f"(grep -q ' {RAM_MNT} ' /proc/mounts || mount -t tmpfs -o size={size_mb}m tmpfs {RAM_MNT})"
    )
    code, out = cam.sh(cmd, timeout=20)
    if code != 0:
        raise RuntimeError(f"挂载 tmpfs 失败: code={code} out={out}")
    raw = DUMPER_LOCAL.read_bytes()
    exp_sha = hashlib.sha256(raw).hexdigest()
    st, _ = cam.C().write_file(REMOTE_DUMPER, raw)
    code2, out2 = cam.sh(f"chmod 755 {REMOTE_DUMPER} && /usr/bin/openssl dgst -sha256 {REMOTE_DUMPER}", timeout=20)
    if st != 0 or code2 != 0 or parse_hex64(OPENSSL_SHA_RE, out2, "dumper sha256") != exp_sha:
        raise RuntimeError(f"上传或校验 {DUMPER_LOCAL.name} 失败: st={st} out={out2}")


def cleanup_tmpfs() -> None:
    try:
        cam.sh(
            f"rm -f {CHUNK_PATH} {REMOTE_DUMPER}; "
            f"(grep -q ' {RAM_MNT} ' /proc/mounts && umount {RAM_MNT}); "
            f"rmdir {RAM_MNT} 2>/dev/null; true",
            timeout=20,
        )
    except Exception:
        pass


def backup_partition(name: str, total_bytes: int, chunk_mb: int, out_dir: Path) -> tuple[Path, str]:
    if total_bytes % (1024 * 1024) != 0:
        raise RuntimeError(f"{name} 大小 {total_bytes} 非 1 MiB 整数倍")
    total_mb = total_bytes // (1024 * 1024)
    out_path, tmp_path = out_dir / f"{name}.bin", out_dir / f"{name}.bin.part"
    t0, whole_hash, j = time.time(), hashlib.sha256(), cam.C()

    with tmp_path.open("wb") as fp:
        skip_mb = 0
        while skip_mb < total_mb:
            cnt_mb = min(chunk_mb, total_mb - skip_mb)
            off_b, expect_len = skip_mb * 1048576, cnt_mb * 1048576
            ok = False
            for attempt in range(1, 4):
                cmd = f"{REMOTE_DUMPER} slice /dev/{name} {off_b} {expect_len} {CHUNK_PATH} 2>&1"
                code, out = cam.sh(cmd, timeout=60)
                if code != 0:
                    print(f"  [重试 {attempt}/3] {name} @{skip_mb}MB O_DIRECT 读取失败: {out.strip()}", flush=True)
                    time.sleep(1.0)
                    continue
                if skip_mb == 0 and (m_sh := SHADOW_RE.search(out)) and m_sh.group(1) == "1":
                    print(f"  [!] {name}: 检测到 WBI1 bdev Page 0 页缓存遮蔽，已通过 O_DIRECT 直通绕过", flush=True)
                cam_chunk_sha = parse_hex64(CHUNK_SHA_RE, out, "CHUNK_SHA256")
                st, data = j.read_file(CHUNK_PATH)
                if st != 0 or len(data) != expect_len:
                    print(f"  [重试 {attempt}/3] {name} @{skip_mb}MB USB 读异常: st={st} len={len(data)}", flush=True)
                    time.sleep(1.0)
                    continue
                if hashlib.sha256(data).hexdigest() != cam_chunk_sha:
                    print(f"  [重试 {attempt}/3] {name} @{skip_mb}MB 分片哈希不匹配", flush=True)
                    time.sleep(1.0)
                    continue
                fp.write(data)
                whole_hash.update(data)
                ok = True
                break
            if not ok:
                raise RuntimeError(f"{name} @{skip_mb}MB 连续 3 次 O_DIRECT 分片备份失败")
            skip_mb += cnt_mb
            if skip_mb == total_mb or skip_mb % (chunk_mb * 4) == 0:
                spd = skip_mb / max(time.time() - t0, 1e-6)
                print(f"  [{name}] {skip_mb:>3d}/{total_mb} MB  ({spd:.2f} MB/s, O_DIRECT)", flush=True)

    tmp_path.replace(out_path)
    local_sha = whole_hash.hexdigest()
    if name not in MUTABLE_PARTS:
        code, out = cam.sh(f"{REMOTE_DUMPER} sha256 /dev/{name} {total_bytes} 2>&1", timeout=180)
        if code != 0:
            raise RuntimeError(f"{name} 整盘 O_DIRECT 哈希计算失败: {out}")
        cam_full_sha = parse_hex64(DEV_SHA_RE, out, "DEV_ODIRECT_SHA256")
        if cam_full_sha != local_sha:
            raise RuntimeError(f"{name} 整盘 O_DIRECT SHA-256 不一致: local={local_sha} cam={cam_full_sha}")
    print(f"  [OK] {name:10s} {total_bytes:>11,d} B  {time.time() - t0:5.1f}s  sha256={local_sha}", flush=True)
    return out_path, local_sha


def classify_wbi_head(head4k: bytes) -> tuple[bool, str]:
    """校验 nflasha5 前 4KB：仅放行标准 WBI1 或首 512B 全零且 0x200..0xfff 含快照流的 WBI_DROPPED。"""
    if len(head4k) >= 4096 and head4k[:4] == b"WBI1":
        return True, "WBI1"
    if len(head4k) >= 4096 and head4k[:512] == b"\x00" * 512 and any(head4k[0x200:0x1000]):
        return True, "WBI_DROPPED"
    return False, f"BAD_WBI_HEAD:{head4k[:8].hex()}"

def run_self_check(saved: dict[str, tuple[Path, int, str]]) -> list[str]:
    failures: list[str] = []
    for idx, (name, (path, expect_sz, expect_sha)) in enumerate(saved.items(), 1):
        if not path.is_file() or path.stat().st_size != expect_sz:
            failures.append(f"F{idx:02d}_SIZE:{name}"); continue
        if sha256_bytes_or_file(path) != expect_sha:
            failures.append(f"F{idx:02d}_SHA:{name}")
        if name == "nflasha5":
            ok_w5, msg_w5 = classify_wbi_head(path.open("rb").read(4096))
            if not ok_w5: failures.append(f"F{idx:02d}_WBI1_MAGIC:{msg_w5}")
        if name in ("nflasha7", "nflasha15"):
            ok_e2, msg_e2 = verify_ext2_sb_bitmaps(path)
            if not ok_e2: failures.append(f"F{idx:02d}_EXT2_{name}:{msg_e2}")
    return failures


def cmd_offline_self_test() -> int:
    fails: list[str] = []
    if not DUMPER_LOCAL.is_file() or DUMPER_LOCAL.read_bytes()[:4] != b"\x7fELF":
        fails.append("JB01_DUMPER_ELF")
        print(f"  [FAIL] JB01: 缺少 {DUMPER_LOCAL}")
    else:
        print(f"  [OK] JB01: {DUMPER_LOCAL.name} ({DUMPER_LOCAL.stat().st_size:,} B) 就绪")
    for cid, nm in (("JB02", "nflasha7.bin"), ("JB03", "nflasha15.bin")):
        p = BACKUP_DIR / nm
        ok, msg = verify_ext2_sb_bitmaps(p) if p.is_file() else (False, "MISSING")
        print(f"  [{'OK' if ok else 'FAIL'}] {cid}: {nm} 位图闭合核验 ({msg})")
        if not ok:
            fails.append(f"{cid}_{nm}")
    shim_p, base_p = ROOT / "build_out" / "nflasha15_v4shim.bin", BACKUP_DIR / "nflasha15.bin"
    tmp_sb = ROOT / "build_out" / "_test_split_brain.tmp"
    if shim_p.is_file() and base_p.is_file():
        try:
            base_raw, shim_raw = base_p.read_bytes(), shim_p.read_bytes()
            corrupt = bytearray(shim_raw)
            corrupt[:4096] = base_raw[:4096]  # 形态 A: WBI1 旧 Page 0 (SB+GDT) 整页遮蔽新位图
            tmp_sb.write_bytes(corrupt)
            ok_p0, msg_p0 = verify_ext2_sb_bitmaps(tmp_sb)
            corrupt[2048:4096] = shim_raw[2048:4096]  # 形态 B: 仅 SB 空闲计数失步
            tmp_sb.write_bytes(corrupt)
            ok_sb, msg_sb = verify_ext2_sb_bitmaps(tmp_sb)
            caught = (not ok_p0 and "BMAP_MISMATCH" in msg_p0) and (not ok_sb and "SPLIT_BRAIN_SB_MISMATCH" in msg_sb)
            print(f"  [{'OK' if caught else 'FAIL'}] JB04: 模拟 WBI1 Page 0 脑裂双形态拦截 ({msg_p0}; {msg_sb})")
            if not caught:
                fails.append("JB04_SPLIT_BRAIN_NOT_CAUGHT")
        finally:
            tmp_sb.unlink(missing_ok=True)
    else:
        fails.append("JB04_INPUT_MISSING")
    a5_p = BACKUP_DIR / "nflasha5.bin"
    if a5_p.is_file():
        h4k = a5_p.open("rb").read(4096)
        ok_w5 = (classify_wbi_head(h4k) == (True, "WBI1") and classify_wbi_head(b"\x00" * 512 + h4k[512:]) == (True, "WBI_DROPPED")
                 and not classify_wbi_head(b"\x00" * 4096)[0] and not classify_wbi_head(b"WBI0" + h4k[4:])[0])
        print(f"  [{'OK' if ok_w5 else 'FAIL'}] JB05: WBI1 / WBI_DROPPED 白名单与损坏头拦截核验")
        if not ok_w5:
            fails.append("JB05_WBI_GATE")
    print("FAIL | " + ", ".join(fails) if fails else "PASS | JB01..JB05 O_DIRECT 备份器与防脑裂离线自检全通过")
    return 1 if fails else 0


def main() -> int:
    ap = argparse.ArgumentParser(description="ZV-E10 纯 USB Jiritsu 零磨损 O_DIRECT 分区备份与防脑裂自检")
    ap.add_argument("--parts", nargs="+", default=DEFAULT_PARTS, help="待备份分区列表")
    ap.add_argument("--chunk-mb", type=int, default=8, help="分片大小 MB（默认 8）")
    ap.add_argument("--out-dir", type=Path, default=BACKUP_DIR, help="输出目录")
    ap.add_argument("--self-test", action="store_true", help="仅运行离线载荷与防脑裂校验（不连真机）")
    args = ap.parse_args()
    if args.self_test:
        return cmd_offline_self_test()

    args.out_dir.mkdir(parents=True, exist_ok=True)
    code, ver_out = cam.sh("cat /version.txt", timeout=20)
    ver = ver_out.strip() if code == 0 else "unknown"
    print(f"[*] 目标相机固件版本: {ver}", flush=True)
    ptab = parse_partitions()
    setup_tmpfs_and_dumper(args.chunk_mb)
    saved: dict[str, tuple[Path, int, str]] = {}
    try:
        for name in args.parts:
            if name not in ptab:
                raise RuntimeError(f"分区表中不存在 {name}")
            sz = ptab[name]
            print(f"\n[*] O_DIRECT 备份 {name} ({sz // 1048576} MB)...", flush=True)
            path, sha = backup_partition(name, sz, args.chunk_mb, args.out_dir)
            saved[name] = (path, sz, sha)
    finally:
        cleanup_tmpfs()

    lines = [f"{sha}  {name}.bin  {sz}" for name, (_, sz, sha) in saved.items()]
    (args.out_dir / "_sha256sums.txt").write_text("\n".join(lines) + "\n", encoding="utf-8")
    (args.out_dir / "_firmware_version.txt").write_text(ver + "\n", encoding="utf-8")
    failures = run_self_check(saved)
    if failures:
        print(f"\nFAIL | 失败项: {', '.join(failures)}")
        return 1
    print(f"\nPASS | 已通过 O_DIRECT 备份并逐盘复核 {len(saved)} 个分区 -> {args.out_dir}")
    return 0


if __name__ == "__main__":
    raise SystemExit(main())
