#!/usr/bin/env python3
"""ZV-E10 免 Pico / 免 Zig 纯 USB 刷入与对称还原一键防砖流水线编排器。"""
from __future__ import annotations

import hashlib
import re
import shutil
import sys
import tempfile
from pathlib import Path

ROOT = Path(__file__).resolve().parents[2]
for _p in (ROOT / "tools", ROOT / "tools" / "flash", ROOT / "tools" / "flash" / "camtool"):
    if str(_p) not in sys.path:
        sys.path.insert(0, str(_p))

import cam  # noqa: E402
import jiritsu_lib as jl  # noqa: E402
import ramlive_launch as rl_mod  # noqa: E402
from usb_backup_jiritsu import backup_partition, cleanup_tmpfs, parse_partitions, run_self_check, setup_tmpfs_and_dumper  # noqa: E402
from usb_safe_io import BK_DIR, G5_ROOT, JIT_DIR, cam_sha256, jit_upload_file  # noqa: E402
from usb_solidify import C1_PRESETS, DEFAULT_C1_V4_IDX, EXPECT_FW_VER, FALLBACK_ASSETS_DIR, PREBUILT_DIR, VAULT_ROOT, sha256_file, validate_c1_idx, verify_prebuilt_artifacts  # noqa: E402
from usb_solidify.bundle_synth import extract_factory_v4_bytes, find_existing_locked_vault, seal_factory_vault, synthesize_device_bundle, verify_locked_vault  # noqa: E402
from usb_solidify.gen5_byof import ensure_open_fallback_sounds, stage_gen5_to_camera, verify_local_gen5_ready  # noqa: E402
from usb_solidify.sku_gates import check_preload_conflict, compute_wbi_device_id  # noqa: E402

AUTO_STATE_DIR = "/log/astra_state"
RAM_STAGE = f"{JIT_DIR}/ram"
REQUIRED_BACKUP_PARTS = ("nflasha15", "nflasha5", "nflasha7", "nflasha2")
_WBI1_4B_SHA = hashlib.sha256(b"WBI1").hexdigest()
_Z512_SHA = hashlib.sha256(b"\x00" * 512).hexdigest()
_Z4K_SHA = hashlib.sha256(b"\x00" * 4096).hexdigest()


def _probe_camera_wbi_state(require_valid: bool = True) -> dict[str, str]:
    """只读探测相机 /dev/nflasha5 形态、upm_bootmode 与 /setting/mode/preload 状态（零写闪存）。"""
    cmd = (
        "echo H4=$(dd if=/dev/nflasha5 bs=4 count=1 2>/dev/null | /usr/bin/openssl dgst -sha256); "
        "echo H512=$(dd if=/dev/nflasha5 bs=512 count=1 2>/dev/null | /usr/bin/openssl dgst -sha256); "
        "echo H4K=$(dd if=/dev/nflasha5 bs=4096 count=1 2>/dev/null | /usr/bin/openssl dgst -sha256); "
        "echo HT=$(dd if=/dev/nflasha5 bs=512 skip=1 count=7 2>/dev/null | /usr/bin/openssl dgst -sha256); "
        "echo BM=$(cat /proc/udm/upm_bootmode 2>/dev/null || echo UNKNOWN); "
        "echo DM=$(cat /setting/mode/dmode 2>/dev/null || true); "
        "echo ===PRELOAD===; cat /setting/mode/preload 2>/dev/null || true"
    )
    rc, out = cam.sh(cmd, timeout=25)
    if rc != 0 or "===PRELOAD===" not in out:
        raise RuntimeError(f"读取相机 WBI/启动态失败: {out}")
    hdr_part, preload_part = out.split("===PRELOAD===", 1)
    kv: dict[str, str] = {}
    for ln in hdr_part.splitlines():
        if "=" in ln:
            k, v = ln.split("=", 1)
            m = re.search(r"([0-9a-fA-F]{64})", v)
            kv[k.strip()] = m.group(1).lower() if m else v.strip()
    h4, h512, h4k, ht, bm = kv.get("H4", ""), kv.get("H512", ""), kv.get("H4K", ""), kv.get("HT", ""), kv.get("BM", "UNKNOWN")
    if len(h4) != 64 or len(h512) != 64 or len(h4k) != 64:
        raise RuntimeError(f"解析相机 /dev/nflasha5 SHA-256 指纹异常: {hdr_part!r}")
    mode, vid = ("WBI1", h512[:12]) if h4 == _WBI1_4B_SHA else (("WBI_DROPPED", h4k[:12]) if (h512 == _Z512_SHA and h4k != _Z4K_SHA) else ("INVALID", ""))
    pl = ",".join(x.strip() for x in preload_part.splitlines() if x.strip() and not x.strip().startswith("#"))
    if require_valid and (mode == "INVALID" or (mode == "WBI_DROPPED" and not bm.startswith("NORM"))):
        raise RuntimeError(f"相机 /dev/nflasha5 或启动态校验未通过: mode={mode} upm_bootmode={bm!r}")
    return {"wbi_mode": mode, "vault_id": vid, "a5_tail_sha": ht if len(ht) == 64 else "", "bootmode": bm, "dmode": kv.get("DM", ""), "preload": pl}


def _check_live_fw_and_maps() -> str:
    rc, ver = cam.sh("cat /version.txt", timeout=15)
    fw_ver = ver.strip() if rc == 0 else "UNKNOWN"
    if fw_ver != EXPECT_FW_VER:
        raise RuntimeError(f"固件版本不匹配: 当前={fw_ver!r}，本工具严格要求官方 v2.03 ({EXPECT_FW_VER})")
    rc_m, m_out = cam.sh(
        "grep -l 'viewUnified4' /proc/[0-9]*/maps 2>/dev/null | grep -c . || true",
        timeout=20,
    )
    hits = int((m_out.strip().splitlines() or ["0"])[-1].strip() or "0") if rc_m == 0 else 0
    if hits != 0:
        raise RuntimeError("检测到本次开机曾按过 Fn/C1 (MAPS_V4_HITS!=0)：请将相机电源拨 OFF->ON 重开且勿按按键后重试")
    return fw_ver


def _run_remote_tx_with_bundle(action: str, bundle_path: Path) -> tuple[int, str]:
    tx_local = PREBUILT_DIR / "astra_usb_v4_tx"
    tx_rem, bd_rem = f"{RAM_STAGE}/astra_usb_v4_tx", f"{RAM_STAGE}/v4_usb_tx.bundle"
    tx_timeout = 240 if action == "preflight" else 420
    cam.ensure_mount()
    code, out = cam.sh(
        f"mkdir -p {RAM_STAGE} && (grep -q ' {RAM_STAGE} ' /proc/mounts || mount -t tmpfs -o size=6m tmpfs {RAM_STAGE})",
        timeout=20,
    )
    if code != 0:
        raise RuntimeError(f"挂载相机 RAM tmpfs 失败: {out}")
    j = cam.C()
    try:
        for lp, rp in ((tx_local, tx_rem), (bundle_path, bd_rem)):
            st, _ = j.write_file(rp, lp.read_bytes())
            if st != 0 or cam_sha256(rp) != sha256_file(lp):
                raise RuntimeError(f"上传或校验 {lp.name} 至 RAM tmpfs 失败 st={st}")
        return cam.sh(f"chmod 755 {tx_rem} && {tx_rem} {action} {bd_rem} 2>&1", timeout=tx_timeout)
    finally:
        cam.sh(
            f"rm -f {tx_rem} {bd_rem}; (grep -q ' {RAM_STAGE} ' /proc/mounts && umount {RAM_STAGE}); rmdir {RAM_STAGE} 2>/dev/null; true",
            timeout=20,
        )


def cmd_doctor(offline: bool = False) -> int:
    print("== [1/3] 本地零专有字节预编译载荷与兜底资产体检 ==")
    ok_pb, pb_errs, _ = verify_prebuilt_artifacts()
    print(f"  [{'OK' if ok_pb else 'FAIL'}] prebuilt/armv7 8 件开源载荷校验 ({'全部通过' if ok_pb else pb_errs})")
    lut_dir = ROOT / "tools" / "flash" / "camtool" / "payload" / "luts"
    lut_ok = all((lut_dir / fn).is_file() and (lut_dir / fn).read_bytes()[:8] == b"ZPLOOK01" for fn in rl_mod.LUT_PACKS)
    snd_dir = ensure_open_fallback_sounds()
    snd_ok = all((snd_dir / fn).is_file() and (snd_dir / fn).read_bytes()[:4] == b"RIFF" for fn in rl_mod.SND_PACKS)
    print(f"  [{'OK' if (lut_ok and snd_ok) else 'FAIL'}] 78 款胶片滤镜包={lut_ok} | 快门音兜底 WAV={snd_ok} ({snd_dir.relative_to(ROOT)})")

    print("\n== [2/3] BYOF 五代运行环境与本机防覆盖原厂金库状态 ==")
    ok_g5, msg_g5 = verify_local_gen5_ready()
    print(f"  [{'OK' if ok_g5 else 'WARN'}] Gen5 运行库: {msg_g5}")
    vault = find_existing_locked_vault(VAULT_ROOT)
    if vault:
        vmeta = verify_locked_vault(vault)
        print(f"  [OK] 已锁定原厂金库 vault_id={vmeta['vault_id']} (nflasha15={vmeta['partitions']['nflasha15']['sha256'][:16]}...)")
    else:
        print("  [INFO] 尚未建立本机原厂金库（首次连机运行 backup 或 install 时将自动 O_DIRECT 备份并锁定）")

    if offline:
        return 0 if (ok_pb and lut_ok and snd_ok) else 1

    print("\n== [3/3] USB 连通性、Zadig WinUSB 驱动与相机只读健康检查 ==")
    pids = jl.scan_sony()
    if not pids:
        print("  [WARN] 未检测到 Sony USB 设备 (054C:*)：请开机停在四代界面，设置 [USB 连接 -> 大容量存储] 后插线")
        return 1
    print(f"  [USB] 可见设备: {jl.mode_hint(pids)}")
    j = jl.connect_hardened(attempts=2, timeout=30, verbose=True)
    if j is None:
        print(f"  [FAIL] USB 服务握手未就绪: {jl.LAST_ERROR}")
        print("  [指引] Windows 请打开 Zadig -> Options -> List All Devices，先后为 054C:0D95 与 054C:0336 安装 WinUSB 驱动")
        return 1
    j.stop()
    fw = _check_live_fw_and_maps()
    print(f"  [OK] 相机固件 {fw} 校验通过且 MAPS_V4_HITS=0")
    st = _probe_camera_wbi_state(require_valid=False)
    wbi_ok = st["wbi_mode"] == "WBI1" or (st["wbi_mode"] == "WBI_DROPPED" and st["bootmode"].startswith("NORM"))
    note = " (曾执行 WBI_DROP 冷启动态，原生兼容且零写 nflasha5)" if st["wbi_mode"] == "WBI_DROPPED" else ""
    print(f"  [{'OK' if wbi_ok else 'FAIL'}] 启动形态: {st['wbi_mode']} | upm_bootmode={st['bootmode']} | vault_id={st['vault_id'] or 'INVALID'}{note}")
    pl_err = check_preload_conflict(st["preload"], st.get("dmode", ""))
    print(f"  [FAIL] /setting/mode/preload 冲突: {pl_err}" if pl_err else f"  [OK] /setting/mode/preload: 未启用 (空, dmode={st.get('dmode') or '默认'})")
    if not wbi_ok or pl_err:
        return 1
    live_vault = find_existing_locked_vault(VAULT_ROOT, st["vault_id"], st.get("a5_tail_sha", "")) or vault
    if live_vault and (live_vault / "v4_usb_tx.bundle").is_file():
        rc, out = _run_remote_tx_with_bundle("preflight", live_vault / "v4_usb_tx.bundle")
        print(out.strip())
        return 0 if rc == 0 else 1
    return 0 if ok_pb else 1


def ensure_device_vault_and_bundle(chunk_mb: int = 8, reject_preload: bool = False) -> tuple[Path, Path, dict]:
    """确保当前连接相机的原厂金库已通过 O_DIRECT 备份锁定，并动态合成专属 v4_usb_tx.bundle。"""
    fw_ver = _check_live_fw_and_maps()
    st = _probe_camera_wbi_state(require_valid=True)
    if (pl_err := check_preload_conflict(st["preload"], st.get("dmode", ""))):
        if reject_preload:
            raise RuntimeError(f"FAIL | F_PRELOAD_CONFLICT: {pl_err}")
        print(f"  [WARN] {pl_err}")
    vid, tail_sha = st["vault_id"], st.get("a5_tail_sha", "")
    if st["wbi_mode"] == "WBI_DROPPED":
        print(f"  [INFO] 识别到 WBI_DROPPED 冷启动机身 (upm_bootmode={st['bootmode']}, vid={vid})，全程零写 /dev/nflasha5")
    vault_dir = find_existing_locked_vault(VAULT_ROOT, vid, tail_sha)
    if vault_dir is None:
        dev_bk = ROOT / "firmware" / "backup"
        if (dev_bk / "nflasha15.bin").is_file() and (dev_bk / "nflasha5.bin").is_file():
            if sha256_file(dev_bk / "nflasha5.bin") != "":
                if compute_wbi_device_id((dev_bk / "nflasha5.bin").open("rb").read(4096)) == vid:
                    print(f"[*] 检测到匹配当前机身 (vid={vid}) 的本地原厂备份，正在验签导入防覆盖金库...")
                    vault_dir, _ = seal_factory_vault(dev_bk, vault_root=VAULT_ROOT, fw_version=fw_ver)
    if vault_dir is None:
        print(f"[*] 首次连接新机身 (vid={vid})：启动强制 O_DIRECT 原厂四分区防脑裂备份...")
        VAULT_ROOT.mkdir(parents=True, exist_ok=True)
        stage_tmp = Path(tempfile.mkdtemp(prefix=f"_dump_{vid}_", dir=str(VAULT_ROOT)))
        try:
            ptab = parse_partitions()
            setup_tmpfs_and_dumper(chunk_mb)
            saved: dict[str, tuple[Path, int, str]] = {}
            try:
                for name in REQUIRED_BACKUP_PARTS:
                    sz = ptab[name]
                    print(f"  -> O_DIRECT 导出 {name} ({sz // 1048576} MB)...", flush=True)
                    p, sha = backup_partition(name, sz, chunk_mb, stage_tmp)
                    saved[name] = (p, sz, sha)
            finally:
                cleanup_tmpfs()
            errs = run_self_check(saved)
            if errs:
                raise RuntimeError(f"O_DIRECT 备份防脑裂自检未通过: {errs}")
            vault_dir, _ = seal_factory_vault(stage_tmp, vault_root=VAULT_ROOT, fw_version=fw_ver)
        finally:
            shutil.rmtree(stage_tmp, ignore_errors=True)
    bundle_p, bmeta = synthesize_device_bundle(vault_dir)
    rel_b = bundle_p.relative_to(ROOT) if bundle_p.is_relative_to(ROOT) else bundle_p
    print(f"  [OK] 专属事务包就绪: {rel_b} (orig={bmeta['orig_sha'][:12]}..., shim={bmeta['shim_sha'][:12]}...)")
    return vault_dir, bundle_p, bmeta


def cmd_install(confirm: bool, c1_idx: int = DEFAULT_C1_V4_IDX) -> int:
    validate_c1_idx(c1_idx)
    if not confirm:
        print("FAIL | F_NEED_CONFIRM: 免 Pico 纯 USB 首次固化必须显式传入 --confirm")
        return 1
    ok_pb, pb_errs, _ = verify_prebuilt_artifacts()
    if not ok_pb:
        print(f"FAIL | 预编译载荷异常: {pb_errs}")
        return 1
    ok_g5, msg_g5 = verify_local_gen5_ready()
    if not ok_g5:
        print(f"FAIL | F_GEN5_NOT_IMPORTED: {msg_g5}")
        return 1

    try:
        vault_dir, bundle_p, bmeta = ensure_device_vault_and_bundle(reject_preload=True)
    except RuntimeError as exc:
        if "F_PRELOAD_CONFLICT" in str(exc):
            print(exc); return 1
        raise
    if stage_gen5_to_camera() != 0:
        return 1
    if rl_mod.cmd_stage_booter() != 0:
        return 1

    v4_bk_rem = f"{BK_DIR}/viewUnified4.so"
    if cam.sh(f"[ -s {v4_bk_rem} ]", timeout=15)[0] != 0 or cam_sha256(v4_bk_rem) != bmeta["v4_orig_sha"]:
        raw_v4, _ = extract_factory_v4_bytes(vault_dir)
        FALLBACK_ASSETS_DIR.mkdir(parents=True, exist_ok=True)
        tmp_v4 = FALLBACK_ASSETS_DIR / "_v4_factory_fallback.tmp"
        tmp_v4.write_bytes(raw_v4)
        try:
            if jit_upload_file(tmp_v4, v4_bk_rem) != bmeta["v4_orig_sha"]:
                raise RuntimeError("上传原厂 viewUnified4.so 兜底副本哈希不匹配")
        finally:
            tmp_v4.unlink(missing_ok=True)

    cam.sh(
        f"mkdir -p {AUTO_STATE_DIR} && echo {c1_idx} > {AUTO_STATE_DIR}/c1_v4_idx && echo 0 > {AUTO_STATE_DIR}/fail_v2 && "
        f"rm -f {AUTO_STATE_DIR}/disable {AUTO_STATE_DIR}/tripped_reason /tmp/astra_ramlive/stay_g4 /tmp/astra_ramlive/intercept_view /tmp_network/s4 /tmp_network/c1 && sync",
        timeout=20,
    )
    code, out = _run_remote_tx_with_bundle("install", bundle_p)
    print(out.strip())
    if code != 0 or ("PASS | USB_V4_INSTALL_OK" not in out and "PASS | USB_V4_ALREADY_TARGET" not in out) or f"ODIRECT_SHA256={bmeta['shim_sha']}" not in out:
        print(f"FAIL | F_USB_V4_INSTALL (exit={code})")
        return 1
    print(f"PASS | ASTRA_USB_SOLIDIFIED c1_v4_idx={c1_idx} ({C1_PRESETS.get(c1_idx, '自定义')}) shim_sha256={bmeta['shim_sha']}")
    print("退场顺序: 1. 先拨相机电源 OFF 等 3 秒落盘 -> 2. 拔掉 USB 线 -> 3. 开机在自定义键将 C1 设为对应项并单按 C1 进入五代菜单")
    return 0


def cmd_restore(confirm: bool, purge_g5: bool = False) -> int:
    if not confirm:
        print("FAIL | F_NEED_CONFIRM: 对称还原原厂必须显式传入 --confirm")
        return 1
    _check_live_fw_and_maps()
    st = _probe_camera_wbi_state(require_valid=True)
    vid = st["vault_id"]
    vault_dir = find_existing_locked_vault(VAULT_ROOT, vid, st.get("a5_tail_sha", ""))
    if vault_dir is None:
        print(f"FAIL | 未找到当前机身 (vid={vid}) 的锁定原厂金库 (.astra_local/vault/{vid})")
        return 1
    bundle_p, bmeta = synthesize_device_bundle(vault_dir)
    code, out = _run_remote_tx_with_bundle("restore", bundle_p)
    print(out.strip())
    if code != 0 or ("PASS | USB_V4_RESTORE_OK" not in out and "PASS | USB_V4_ALREADY_TARGET" not in out) or f"ODIRECT_SHA256={bmeta['orig_sha']}" not in out:
        print(f"FAIL | F_USB_V4_RESTORE (exit={code})")
        return 1
    extra_rm = f" {G5_ROOT} /log/astra_backup /log/astra" if purge_g5 else ""
    cam.sh(
        f"rm -rf {AUTO_STATE_DIR}{extra_rm} /tmp/astra_ramlive/stay_g4 /tmp/astra_ramlive/intercept_view /tmp_network/s4 /tmp_network/c1 && sync",
        timeout=30,
    )
    print(f"PASS | ASTRA_USB_FACTORY_RESTORED orig_sha256={bmeta['orig_sha']} purge_g5={purge_g5}")
    return 0


def cmd_update_ramlive(c1_idx: int = DEFAULT_C1_V4_IDX) -> int:
    validate_c1_idx(c1_idx)
    _check_live_fw_and_maps()
    if rl_mod.cmd_stage_booter() != 0:
        return 1
    rc, _ = cam.sh(
        f"mkdir -p {AUTO_STATE_DIR} && echo {c1_idx} > {AUTO_STATE_DIR}/c1_v4_idx && echo 0 > {AUTO_STATE_DIR}/fail_v2 && "
        f"rm -f {AUTO_STATE_DIR}/disable {AUTO_STATE_DIR}/tripped_reason /tmp/astra_ramlive/stay_g4 /tmp_network/s4 /tmp_network/c1 && sync",
        timeout=20,
    )
    print(f"PASS | UPDATE_RAMLIVE_OK c1_v4_idx={c1_idx} (零触碰 /usr)" if rc == 0 else "FAIL | F_UPDATE_RAMLIVE")
    return 0 if rc == 0 else 1
