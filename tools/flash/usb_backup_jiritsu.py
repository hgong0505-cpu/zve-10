#!/usr/bin/env python3
"""纯 USB Jiritsu 通道零磨损分区备份与自检脚本（兼容 FileControl 0xff01 被禁用固件）。

判据（本脚本证明什么）：
  证明相机在仅连接 USB（无 Pico、且 pFunc 0xff01 返回 128）条件下，可通过
  /tmp/jiritsu/ram 内存 tmpfs 零磨损分片流式完成原厂分区镜像捕获（image capture），
  并逐片及整盘核验 SHA-256 与关键引导头（WBI1 / ext2 superblock）。
"""
from __future__ import annotations

import argparse
import hashlib
import os
import re
import struct
import sys
import time
from pathlib import Path

ROOT = Path(__file__).resolve().parents[2]
CAMTOOL_DIR = ROOT / "tools" / "flash" / "camtool"
BACKUP_DIR = ROOT / "firmware" / "backup"
sys.path.insert(0, str(CAMTOOL_DIR))

import cam  # noqa: E402

DEFAULT_PARTS = [
    "nflasha2",   # 20 MB /setting
    "nflasha3",   # 48 MB /system (内核/initrd)
    "nflasha4",   # 12 MB MPR Flash Backup
    "nflasha5",   # 60 MB WBI1 暖启动
    "nflasha6",   # 16 MB /tmp/jiritsu
    "nflasha7",   #  8 MB / rootfs ext2
    "nflasha15",  # 300 MB /usr ext2
]
MUTABLE_PARTS = {"nflasha2", "nflasha6"}
RAM_MNT = "/tmp/jiritsu/ram"
CHUNK_PATH = f"{RAM_MNT}/chunk.bin"
SHA_RE = re.compile(r"=\s*([0-9a-fA-F]{64})")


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


def parse_sha(text: str) -> str:
    m = SHA_RE.search(text)
    if not m:
        raise RuntimeError(f"未解析到 SHA-256 输出: {text!r}")
    return m.group(1).lower()


def setup_tmpfs(chunk_mb: int) -> None:
    size_mb = chunk_mb + 4
    cmd = (
        f"mkdir -p {RAM_MNT} && "
        f"(grep -q ' {RAM_MNT} ' /proc/mounts || mount -t tmpfs -o size={size_mb}m tmpfs {RAM_MNT})"
    )
    code, out = cam.sh(cmd, timeout=20)
    if code != 0:
        raise RuntimeError(f"挂载 tmpfs 失败: code={code} out={out}")


def cleanup_tmpfs() -> None:
    try:
        cam.sh(
            f"rm -f {CHUNK_PATH}; "
            f"(grep -q ' {RAM_MNT} ' /proc/mounts && umount {RAM_MNT}); "
            f"rmdir {RAM_MNT} 2>/dev/null; true",
            timeout=20,
        )
    except Exception:
        pass


def backup_partition(name: str, total_bytes: int, chunk_mb: int, out_dir: Path) -> tuple[Path, str]:
    chunk_bytes = chunk_mb * 1024 * 1024
    if total_bytes % (1024 * 1024) != 0:
        raise RuntimeError(f"{name} 大小 {total_bytes} 非 1 MiB 整数倍")
    total_mb = total_bytes // (1024 * 1024)
    out_path = out_dir / f"{name}.bin"
    tmp_path = out_dir / f"{name}.bin.part"

    t0 = time.time()
    whole_hash = hashlib.sha256()
    j = cam.C()
    with tmp_path.open("wb") as fp:
        skip_mb = 0
        while skip_mb < total_mb:
            cnt_mb = min(chunk_mb, total_mb - skip_mb)
            expect_len = cnt_mb * 1024 * 1024
            ok = False
            for attempt in range(1, 4):
                cmd = (
                    f"dd if=/dev/{name} of={CHUNK_PATH} bs=1048576 "
                    f"skip={skip_mb} count={cnt_mb} 2>/dev/null && "
                    f"/usr/bin/openssl dgst -sha256 {CHUNK_PATH}"
                )
                code, out = cam.sh(cmd, timeout=45)
                if code != 0:
                    print(f"  [重试 {attempt}/3] {name} @{skip_mb}MB dd 失败: {out.strip()}", flush=True)
                    time.sleep(1.0)
                    continue
                cam_chunk_sha = parse_sha(out)
                st, data = j.read_file(CHUNK_PATH)
                if st != 0 or len(data) != expect_len:
                    print(f"  [重试 {attempt}/3] {name} @{skip_mb}MB USB 读异常: st={st} len={len(data)}", flush=True)
                    time.sleep(1.0)
                    continue
                pc_chunk_sha = hashlib.sha256(data).hexdigest()
                if pc_chunk_sha != cam_chunk_sha:
                    print(f"  [重试 {attempt}/3] {name} @{skip_mb}MB 分片哈希不匹配", flush=True)
                    time.sleep(1.0)
                    continue
                fp.write(data)
                whole_hash.update(data)
                ok = True
                break
            if not ok:
                raise RuntimeError(f"{name} @{skip_mb}MB 连续 3 次分片备份失败")
            skip_mb += cnt_mb
            if skip_mb == total_mb or skip_mb % (chunk_mb * 4) == 0:
                elapsed = time.time() - t0
                spd = (skip_mb) / max(elapsed, 1e-6)
                print(f"  [{name}] {skip_mb:>3d}/{total_mb} MB  ({spd:.2f} MB/s)", flush=True)

    tmp_path.replace(out_path)
    local_sha = whole_hash.hexdigest()

    # 对只读/未挂载分区执行整盘 SHA-256 终审
    if name not in MUTABLE_PARTS:
        code, out = cam.sh(f"/usr/bin/openssl dgst -sha256 /dev/{name}", timeout=180)
        if code != 0:
            raise RuntimeError(f"{name} 整盘哈希计算失败: {out}")
        cam_full_sha = parse_sha(out)
        if cam_full_sha != local_sha:
            raise RuntimeError(f"{name} 整盘 SHA-256 不一致: local={local_sha} cam={cam_full_sha}")
    dt = time.time() - t0
    print(f"  [OK] {name:10s} {total_bytes:>11,d} B  {dt:5.1f}s  sha256={local_sha}", flush=True)
    return out_path, local_sha


def run_self_check(saved: dict[str, tuple[Path, int, str]]) -> list[str]:
    """内置自检：核验文件长度、重新计算 SHA-256、检查 WBI1 头与 ext2 超级块。"""
    failures: list[str] = []
    for idx, (name, (path, expect_sz, expect_sha)) in enumerate(saved.items(), 1):
        if not path.is_file() or path.stat().st_size != expect_sz:
            failures.append(f"F{idx:02d}_SIZE:{name}")
            continue
        h = hashlib.sha256()
        with path.open("rb") as fp:
            while blk := fp.read(4 * 1024 * 1024):
                h.update(blk)
        if h.hexdigest() != expect_sha:
            failures.append(f"F{idx:02d}_SHA:{name}")
        if name == "nflasha5":
            head = path.open("rb").read(512)
            if head[:4] != b"WBI1":
                failures.append(f"F{idx:02d}_WBI1_MAGIC:{head[:4]!r}")
        if name == "nflasha15":
            with path.open("rb") as fp:
                fp.seek(1024)
                sb = fp.read(1024)
            magic = struct.unpack_from("<H", sb, 56)[0]
            if magic != 0xEF53:
                failures.append(f"F{idx:02d}_EXT2_MAGIC:0x{magic:04x}")
    return failures


def main() -> int:
    ap = argparse.ArgumentParser(description="ZV-E10 纯 USB Jiritsu 零磨损分区备份与自检")
    ap.add_argument("--parts", nargs="+", default=DEFAULT_PARTS, help="待备份分区列表")
    ap.add_argument("--chunk-mb", type=int, default=8, help="分片大小 MB（默认 8）")
    ap.add_argument("--out-dir", type=Path, default=BACKUP_DIR, help="输出目录")
    args = ap.parse_args()

    args.out_dir.mkdir(parents=True, exist_ok=True)
    code, ver_out = cam.sh("cat /version.txt", timeout=20)
    ver = ver_out.strip() if code == 0 else "unknown"
    print(f"[*] 目标相机固件版本: {ver}", flush=True)

    ptab = parse_partitions()
    setup_tmpfs(args.chunk_mb)
    saved: dict[str, tuple[Path, int, str]] = {}
    try:
        for name in args.parts:
            if name not in ptab:
                raise RuntimeError(f"分区表中不存在 {name}")
            sz = ptab[name]
            print(f"\n[*] 备份 {name} ({sz // 1048576} MB)...", flush=True)
            path, sha = backup_partition(name, sz, args.chunk_mb, args.out_dir)
            saved[name] = (path, sz, sha)
    finally:
        cleanup_tmpfs()

    sums_path = args.out_dir / "_sha256sums.txt"
    lines = [f"{sha}  {name}.bin  {sz}" for name, (_, sz, sha) in saved.items()]
    sums_path.write_text("\n".join(lines) + "\n", encoding="utf-8")
    (args.out_dir / "_firmware_version.txt").write_text(ver + "\n", encoding="utf-8")

    failures = run_self_check(saved)
    if failures:
        print(f"\nFAIL | 失败项: {', '.join(failures)}")
        return 1
    print(f"\nPASS | 已备份并逐盘复核 {len(saved)} 个分区 -> {args.out_dir}")
    return 0


if __name__ == "__main__":
    raise SystemExit(main())
