#!/usr/bin/env python3
"""
这段代码证明什么：
  提供纯 USB Jiritsu 通道下的哈希校验、内存分片原子上传与静态事务引擎推送原语
  （从 usb_safe_deploy.py 拆出以保持单文件 <= 300 行）。
"""
from __future__ import annotations

import hashlib
import re
import sys
import time
from pathlib import Path

ROOT = Path(__file__).resolve().parents[2]
CAMTOOL = ROOT / "tools" / "flash" / "camtool"
RECIPES = CAMTOOL / "recipes"
PAYLOAD = CAMTOOL / "payload"
OUT = ROOT / "build_out"
G5_SHARE = ROOT / "firmware" / "gen5" / "share" / "app"
if str(CAMTOOL) not in sys.path:
    sys.path.insert(0, str(CAMTOOL))

import cam  # noqa: E402

JIT_DIR = "/tmp/jiritsu"
G5_ROOT = "/log/astra_g5"
BK_DIR = "/log/astra_backup/factory"
STATE_DIR = "/setting/astra"
SHA_RE = re.compile(r"=\s*([0-9a-fA-F]{64})")
RECIPE_ALIAS = {
    "mwf": "astra_20260605_libmwf.json",
    "im": "astra_20260605_im.json",
    "imdb": "astra_20260605_libimdb.json",
}
G5_LIBS = ["libOb5.so", "libmp5.so", "libObjShim.so", "AdjChkConfig.so", "libappFwBoot_g5.so", "appFw.so"]


def sha256_file(p: Path) -> str:
    h = hashlib.sha256()
    with p.open("rb") as f:
        while blk := f.read(1024 * 1024):
            h.update(blk)
    return h.hexdigest()


def cam_sha256(remote: str) -> str:
    code, out = cam.sh(f"/usr/bin/openssl dgst -sha256 {remote}", timeout=60)
    if code != 0:
        raise RuntimeError(f"远端哈希失败 {remote}: {out}")
    m = SHA_RE.search(out)
    if not m:
        raise RuntimeError(f"未解析到远端哈希: {out!r}")
    return m.group(1).lower()


def jit_upload_file(local: Path, remote_dst: str, chunk_bytes: int = 2 * 1024 * 1024) -> str:
    """经 /tmp/jiritsu/ram 内存分片上传文件并校验远端 SHA-256 后原子落位。"""
    expect_sha = sha256_file(local)
    total = local.stat().st_size
    ram_mnt = f"{JIT_DIR}/ram"
    part_p = f"{ram_mnt}/up.part"
    remote_tmp = f"{remote_dst}.astra_new"
    parent = remote_dst.rsplit("/", 1)[0]
    cam.sh(
        f"mkdir -p {parent} {ram_mnt} && "
        f"(grep -q ' {ram_mnt} ' /proc/mounts || mount -t tmpfs -o size=6m tmpfs {ram_mnt}) && "
        f"rm -f {remote_tmp}",
        timeout=25,
    )
    j = cam.C()
    sent = 0
    try:
        with local.open("rb") as fp:
            while chunk := fp.read(chunk_bytes):
                for _ in range(3):
                    st, _ = j.write_file(part_p, chunk)
                    if st == 0 and cam.sh(f"cat {part_p} >> {remote_tmp}", timeout=40)[0] == 0:
                        break
                    time.sleep(0.8)
                else:
                    raise RuntimeError(f"上传 {local.name} @{sent} 失败")
                sent += len(chunk)
                if total > chunk_bytes:
                    print(f"    [{local.name}] {sent / 1048576:.1f}/{total / 1048576:.1f} MB", flush=True)
        got_sha = cam_sha256(remote_tmp)
        if got_sha != expect_sha:
            cam.sh(f"rm -f {remote_tmp}", timeout=15)
            raise RuntimeError(f"上传校验失败 {remote_dst}: got={got_sha} exp={expect_sha}")
        code, out = cam.sh(f"chmod 755 {remote_tmp} && sync && mv -f {remote_tmp} {remote_dst} && sync", timeout=25)
        if code != 0:
            raise RuntimeError(f"原子落位失败 {remote_dst}: {out}")
    finally:
        cam.sh(f"rm -f {part_p} {remote_tmp}; (grep -q ' {ram_mnt} ' /proc/mounts && umount {ram_mnt}); rmdir {ram_mnt} 2>/dev/null; true", timeout=20)
    return got_sha


def upload_tx_helper() -> str:
    tx_local = PAYLOAD / "astra_safe_tx"
    if not tx_local.is_file():
        raise RuntimeError(f"缺少静态事务载荷 {tx_local}，请先运行 build_safe_tx.py")
    tx_rem = f"{JIT_DIR}/astra_safe_tx"
    j = cam.C()
    st, _ = j.write_file(tx_rem, tx_local.read_bytes())
    if st != 0:
        raise RuntimeError(f"推送 astra_safe_tx 失败 st={st}")
    cam.sh(f"chmod 755 {tx_rem}", timeout=15)
    return tx_rem
