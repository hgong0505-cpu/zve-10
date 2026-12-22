#!/usr/bin/env python3
"""
这段代码证明什么：
  提供面向无 Pico 开源用户的 ZV-E10 首次纯 USB 只读态块级安全固化与一键对称无损还原控制器：
  1. self-test: 离线核验 astra_usb_v4_tx、v4_usb_tx.bundle 头部/体部 SHA-256、appFwBoot_ramlive.so 与滤镜/快门音兜底资产；
  2. preflight: 经 /tmp/jiritsu/ram 纯内存 tmpfs 零磨损上传事务器，执行 WBI1 + /usr ro + maps + 300 MiB O_DIRECT 全盘扫描；
  3. install --confirm: 自动核验/补齐 /log/astra_g5 五代资产与 /log 原厂 viewUnified4.so 兜底副本，6 级防撕裂直写并回读终审；
  4. restore --confirm: 6 级逆序防撕裂写回 100% 原厂 /dev/nflasha15 哈希并清理会话态标志。
"""
from __future__ import annotations

import argparse
import hashlib
import struct
import sys
from pathlib import Path

sys.path.insert(0, str(Path(__file__).resolve().parent))
sys.path.insert(0, str(Path(__file__).resolve().parents[1]))
from ext2_read import Ext2Reader  # noqa: E402
import ramlive_launch as rl_mod  # noqa: E402
from usb_safe_io import BK_DIR, G5_LIBS, G5_ROOT, JIT_DIR, OUT, PAYLOAD, ROOT, cam, cam_sha256, jit_upload_file, sha256_file  # noqa: E402
from usb_solidify.bundle_synth import find_existing_locked_vault  # noqa: E402
from usb_solidify.gen5_byof import stage_gen5_to_camera  # noqa: E402

_PB = ROOT / "prebuilt" / "armv7"
_VAULT = find_existing_locked_vault()
TX_BIN_LOCAL = (PAYLOAD / "astra_usb_v4_tx") if (PAYLOAD / "astra_usb_v4_tx").is_file() else (_PB / "astra_usb_v4_tx")
BUNDLE_LOCAL = (OUT / "v4_usb_tx.bundle") if (OUT / "v4_usb_tx.bundle").is_file() else ((_VAULT / "v4_usb_tx.bundle") if _VAULT else (OUT / "v4_usb_tx.bundle"))
BOOTER_LOCAL = (OUT / "appFwBoot_ramlive.so") if (OUT / "appFwBoot_ramlive.so").is_file() else (_PB / "appFwBoot_ramlive.so")
BASE_IMG_LOCAL = (ROOT / "firmware" / "backup" / "nflasha15.bin") if (ROOT / "firmware" / "backup" / "nflasha15.bin").is_file() else ((_VAULT / "factory" / "nflasha15.bin") if _VAULT else (ROOT / "firmware" / "backup" / "nflasha15.bin"))
AUTO_STATE_DIR = "/log/astra_state"
RAM_STAGE = f"{JIT_DIR}/ram"
EXPECT_FW_VER = "30110_06.2026060501"
AV4B_HDR_SIZE = 0x180


def parse_bundle_header(path: Path) -> dict:
    raw = path.read_bytes()
    if len(raw) < AV4B_HDR_SIZE:
        raise ValueError("bundle too small")
    magic, part_bytes, page_sz, page_cnt = struct.unpack_from("<8sQII", raw, 0)
    orig_sha = raw[0x18:0x58].decode("ascii")
    shim_sha = raw[0x58:0x98].decode("ascii")
    body_sha = raw[0x98:0xD8].decode("ascii")
    v4_orig_sha = raw[0xD8:0x118].decode("ascii")
    v4_shim_sha = raw[0x118:0x158].decode("ascii")
    exp_len = AV4B_HDR_SIZE + page_cnt * 16 + page_cnt * 2 * page_sz
    calc_body = hashlib.sha256(raw[AV4B_HDR_SIZE:]).hexdigest()
    ok = (magic == b"AV4B0001" and part_bytes == 314_572_800 and page_sz == 4096
          and 1 <= page_cnt <= 32 and len(raw) == exp_len and calc_body == body_sha)
    if not ok:
        raise ValueError(f"invalid AV4B bundle: len={len(raw)}/{exp_len} body_match={calc_body == body_sha}")
    return {
        "part_bytes": part_bytes, "page_count": page_cnt, "orig_sha": orig_sha,
        "shim_sha": shim_sha, "body_sha": body_sha, "v4_orig_sha": v4_orig_sha, "v4_shim_sha": v4_shim_sha,
    }


def cmd_self_test() -> int:
    fails: list[str] = []
    for cid, p in [("UVD01", BOOTER_LOCAL), ("UVD02", TX_BIN_LOCAL), ("UVD03", BUNDLE_LOCAL)]:
        if not p.is_file() or p.stat().st_size < 4096:
            fails.append(f"{cid}_MISSING")
            print(f"  [FAIL] {cid}: 缺失或大小异常 {p}")
        else:
            print(f"  [OK] {cid}: {p.name} ({p.stat().st_size:,} B, sha256={sha256_file(p)[:16]}...)")
    if BUNDLE_LOCAL.is_file():
        try:
            meta = parse_bundle_header(BUNDLE_LOCAL)
            print(f"  [OK] UVD04: AV4B0001 事务包校验通过 (pages={meta['page_count']}, orig={meta['orig_sha'][:12]}..., shim={meta['shim_sha'][:12]}...)")
        except Exception as exc:
            fails.append("UVD04_BUNDLE")
            print(f"  [FAIL] UVD04: {exc}")
    else:
        fails.append("UVD04_BUNDLE")
    miss_luts = [fn for fn in rl_mod.LUT_PACKS if not (rl_mod.LUT_DIR_LOCAL / fn).is_file()]
    miss_snds = [fn for fn in rl_mod.SND_PACKS if not (rl_mod.SND_DIR_LOCAL / fn).is_file()]
    if miss_luts or miss_snds:
        fails.append("UVD05_ASSETS")
        print(f"  [FAIL] UVD05: 兜底资产缺失 luts={miss_luts} snds={miss_snds}")
    else:
        print("  [OK] UVD05: 4 组 100 款 .zplook 滤镜包 + 2 组默认快门音 WAV 就绪")
    if fails:
        print(f"FAIL | {', '.join(fails)}")
        return 1
    print("PASS | UVD01..UVD05 免 Pico 纯 USB 固化控制器离线自检全通过")
    return 0


def _run_remote_tx(action: str) -> tuple[int, str]:
    tx_rem = f"{RAM_STAGE}/astra_usb_v4_tx"
    bd_rem = f"{RAM_STAGE}/v4_usb_tx.bundle"
    tx_timeout = 240 if action == "preflight" else 420
    cam.ensure_mount()
    code, out = cam.sh(
        f"mkdir -p {RAM_STAGE} && "
        f"(grep -q ' {RAM_STAGE} ' /proc/mounts || mount -t tmpfs -o size=6m tmpfs {RAM_STAGE})",
        timeout=20,
    )
    if code != 0:
        raise RuntimeError(f"挂载 RAM tmpfs 失败: {out}")
    j = cam.C()
    try:
        for lp, rp in ((TX_BIN_LOCAL, tx_rem), (BUNDLE_LOCAL, bd_rem)):
            st, _ = j.write_file(rp, lp.read_bytes())
            if st != 0 or cam_sha256(rp) != sha256_file(lp):
                raise RuntimeError(f"上传或校验 {lp.name} 至 RAM tmpfs 失败 st={st}")
        return cam.sh(f"chmod 755 {tx_rem} && {tx_rem} {action} {bd_rem} 2>&1", timeout=tx_timeout)
    finally:
        cam.sh(
            f"rm -f {tx_rem} {bd_rem}; "
            f"(grep -q ' {RAM_STAGE} ' /proc/mounts && umount {RAM_STAGE}); "
            f"rmdir {RAM_STAGE} 2>/dev/null; true",
            timeout=20,
        )


def _ensure_g5_and_v4_backup(v4_orig_sha: str) -> int:
    miss = [lb for lb in G5_LIBS if cam.sh(f"[ -s {G5_ROOT}/lib/{lb} ]", timeout=15)[0] != 0]
    has_mf = (cam.sh(f"[ -s {G5_ROOT}/.manifest_ok ] && [ -s {G5_ROOT}/share/app/cn_wIcon.ttf ]", timeout=15)[0] == 0)
    if miss or not has_mf:
        print("[*] 检测到相机 /log/astra_g5 尚未完整初始化，自动执行 stage-g5...")
        if stage_gen5_to_camera() != 0:
            return 1
    if rl_mod.cmd_stage_booter() != 0:
        return 1
    v4_bk_rem = f"{BK_DIR}/viewUnified4.so"
    if cam.sh(f"[ -s {v4_bk_rem} ]", timeout=15)[0] == 0 and cam_sha256(v4_bk_rem) == v4_orig_sha:
        print(f"  [SKIP] {v4_bk_rem} 原厂兜底副本 SHA-256 已一致 ({v4_orig_sha[:16]}...)")
        return 0
    if not BASE_IMG_LOCAL.is_file():
        print(f"FAIL | F_NO_BASE_IMAGE: 缺少 {BASE_IMG_LOCAL}，无法提取原厂 viewUnified4.so 兜底副本")
        return 1
    tmp_v4 = OUT / "_v4_factory_fallback.tmp"
    r0 = Ext2Reader(BASE_IMG_LOCAL)
    try:
        raw_v4 = r0.read_file(r0.lookup("/lib/viewUnified4.so"), verify=True)
    finally:
        r0.close()
    tmp_v4.write_bytes(raw_v4)
    try:
        print(f"  [PUT] viewUnified4.so ({len(raw_v4):,} B) -> {v4_bk_rem}", flush=True)
        got = jit_upload_file(tmp_v4, v4_bk_rem)
    finally:
        tmp_v4.unlink(missing_ok=True)
    if got != v4_orig_sha:
        print(f"FAIL | F_V4_FALLBACK_SHA: got={got} exp={v4_orig_sha}")
        return 1
    return 0


def cmd_preflight() -> int:
    if cmd_self_test() != 0:
        return 1
    rc_v, ver = cam.sh("cat /version.txt", timeout=15)
    ver_s = ver.strip() if rc_v == 0 else "UNKNOWN"
    print(f"FW_VERSION={ver_s}")
    if ver_s != EXPECT_FW_VER:
        print(f"FAIL | F_FW_VERSION_MISMATCH: exp={EXPECT_FW_VER} got={ver_s}")
        return 1
    code, out = _run_remote_tx("preflight")
    print(out.strip())
    if code != 0 or "PASS | USB_V4_PREFLIGHT_OK" not in out:
        print(f"FAIL | F_USB_V4_PREFLIGHT (exit={code})")
        return 1
    return 0


def cmd_install(confirm: bool, c1_idx: int | None) -> int:
    if not confirm:
        print("FAIL | F_NEED_CONFIRM: 免 Pico 固化写入必须显式传入 --confirm")
        return 1
    if c1_idx is not None and (c1_idx < 0 or c1_idx >= 83 or c1_idx in (11, 28)):
        print("FAIL | F_BAD_C1_IDX: c1_v4_idx 必须在 0..82 之间且不可为 11(通用列表) 或 28(Fn)")
        return 1
    if cmd_self_test() != 0:
        return 1
    meta = parse_bundle_header(BUNDLE_LOCAL)
    rc_v, ver = cam.sh("cat /version.txt", timeout=15)
    if rc_v != 0 or ver.strip() != EXPECT_FW_VER:
        print(f"FAIL | F_FW_VERSION_MISMATCH: got={ver.strip()!r}")
        return 1
    if _ensure_g5_and_v4_backup(meta["v4_orig_sha"]) != 0:
        return 1
    idx_cmd = f"echo {c1_idx} > {AUTO_STATE_DIR}/c1_v4_idx && " if c1_idx is not None else ""
    cam.sh(
        f"mkdir -p {AUTO_STATE_DIR} && {idx_cmd}echo 0 > {AUTO_STATE_DIR}/fail_v2 && "
        f"rm -f {AUTO_STATE_DIR}/disable {AUTO_STATE_DIR}/tripped_reason "
        f"/tmp/astra_ramlive/stay_g4 /tmp/astra_ramlive/intercept_view /tmp_network/s4 /tmp_network/c1 && sync",
        timeout=20,
    )
    code, out = _run_remote_tx("install")
    print(out.strip())
    if code != 0 or ("PASS | USB_V4_INSTALL_OK" not in out and "PASS | USB_V4_ALREADY_TARGET" not in out) or f"ODIRECT_SHA256={meta['shim_sha']}" not in out:
        print(f"FAIL | F_USB_V4_INSTALL (exit={code})")
        return 1
    print(f"PASS | PICO_FREE_USB_SOLIDIFIED shim_part_sha256={meta['shim_sha']} (请先正常拨 OFF 关机，再开机或拔电池冷启动验收)")
    return 0


def cmd_restore(confirm: bool) -> int:
    if not confirm:
        print("FAIL | F_NEED_CONFIRM: 对称还原原厂必须显式传入 --confirm")
        return 1
    if cmd_self_test() != 0:
        return 1
    meta = parse_bundle_header(BUNDLE_LOCAL)
    code, out = _run_remote_tx("restore")
    print(out.strip())
    if code != 0 or ("PASS | USB_V4_RESTORE_OK" not in out and "PASS | USB_V4_ALREADY_TARGET" not in out) or f"ODIRECT_SHA256={meta['orig_sha']}" not in out:
        print(f"FAIL | F_USB_V4_RESTORE (exit={code})")
        return 1
    cam.sh(
        f"rm -rf {AUTO_STATE_DIR} /tmp/astra_ramlive/stay_g4 /tmp/astra_ramlive/intercept_view /tmp_network/s4 /tmp_network/c1 && sync",
        timeout=20,
    )
    print(f"PASS | PICO_FREE_FACTORY_RESTORED orig_part_sha256={meta['orig_sha']}")
    return 0


def cmd_status() -> int:
    code, out = cam.sh(
        "echo ===FW===; cat /version.txt; "
        "echo ===USR_MNT===; grep ' /usr ' /proc/mounts; "
        "echo ===V4_LS===; ls -li /usr/lib/viewUnified4* 2>&1; "
        "echo ===V4_SHA===; /usr/bin/openssl dgst -sha256 /usr/lib/viewUnified4* 2>/dev/null || true; "
        f"echo ===AUTO_STATE===; ls -la {AUTO_STATE_DIR} 2>&1; cat {AUTO_STATE_DIR}/fail_v2 2>/dev/null || echo 0; "
        "echo ===V4_SHIM_LOG===; cat /tmp/astra_ramlive/v4_shim.log 2>/dev/null || echo NONE",
        timeout=40,
    )
    print(out.strip())
    print("PASS | USB_V4_STATUS_OK" if code == 0 else "FAIL | F_USB_V4_STATUS")
    return 0 if code == 0 else 1


def main() -> int:
    ap = argparse.ArgumentParser(description="ZV-E10 免 Pico 纯 USB 只读态块级安全固化与一键无损还原工具")
    sub = ap.add_subparsers(dest="cmd", required=True)
    for nm in ("self-test", "preflight", "status"):
        sub.add_parser(nm)
    pi = sub.add_parser("install")
    pi.add_argument("--confirm", action="store_true")
    pi.add_argument("--c1-idx", type=int, default=63, help="C1 单按直达视图索引 (默认 63 阶段曝光中自拍定时)")
    pr = sub.add_parser("restore")
    pr.add_argument("--confirm", action="store_true")
    a = ap.parse_args()
    if a.cmd == "self-test":
        return cmd_self_test()
    if a.cmd == "preflight":
        return cmd_preflight()
    if a.cmd == "install":
        return cmd_install(a.confirm, a.c1_idx)
    if a.cmd == "restore":
        return cmd_restore(a.confirm)
    return cmd_status()


if __name__ == "__main__":
    raise SystemExit(main())
