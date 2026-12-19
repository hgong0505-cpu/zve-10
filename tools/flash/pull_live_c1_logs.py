#!/usr/bin/env python3
"""只读拉取相机当前新菜单会话下的 v4_shim / ramlive / astra_state / maps 诊断快照（不导出敏感 Backup.bin）。"""
from __future__ import annotations

import os
import shutil
import stat
import sys
import tarfile
from pathlib import Path

ROOT = Path(__file__).resolve().parents[2]
OUT_DIR = ROOT / "build_out" / "live_c1_logs"
sys.path.insert(0, str(ROOT / "tools" / "flash" / "camtool"))
import cam  # noqa: E402


def _force_unlink(func, path, _exc_info) -> None:
    try:
        os.chmod(path, stat.S_IWRITE)
    except OSError:
        pass
    func(path)


def main() -> int:
    if OUT_DIR.exists():
        shutil.rmtree(OUT_DIR, onexc=_force_unlink)
    OUT_DIR.mkdir(parents=True, exist_ok=True)

    remote_tar = "/tmp/jiritsu/c1_diag.tar.gz"
    cmd = (
        "rm -rf /tmp/c1_snap && mkdir -p /tmp/c1_snap && "
        "cp -rf /tmp/astra_ramlive /tmp/c1_snap/ 2>/dev/null || true; "
        "cp -rf /log/astra_state /tmp/c1_snap/ 2>/dev/null || true; "
        "cp -rf /log/astra /tmp/c1_snap/ 2>/dev/null || true; "
        "ls -la /tmp/astra_ramlive /tmp_network /log/astra_state /log/astra > /tmp/c1_snap/ls_dirs.txt 2>&1; "
        "ps > /tmp/c1_snap/ps.txt 2>&1; "
        "for p in /proc/[0-9]*/maps; do grep -H -E 'viewUnified|appFw|astra' $p 2>/dev/null; done > /tmp/c1_snap/maps_hits.txt; "
        "dmesg > /tmp/c1_snap/dmesg.txt 2>&1; "
        f"cd /tmp/c1_snap && tar czf {remote_tar} . && rm -rf /tmp/c1_snap && ls -la {remote_tar}"
    )
    code, out = cam.sh(cmd, timeout=40)
    print("SH_EXIT=", code, "OUT=", out.strip(), flush=True)
    if code != 0:
        return 1

    resp, blob = cam.read(remote_tar)
    cam.C().delete_file(remote_tar)
    if resp != 1 or not blob:
        print(f"FAIL | read {remote_tar} resp={resp}", flush=True)
        return 2

    local_tar = OUT_DIR / "c1_diag.tar.gz"
    local_tar.write_bytes(blob)
    with tarfile.open(local_tar, "r:gz") as tf:
        tf.extractall(OUT_DIR)
    print(f"PASS | PULLED {len(blob):,} B -> {OUT_DIR}", flush=True)
    return 0


if __name__ == "__main__":
    raise SystemExit(main())
