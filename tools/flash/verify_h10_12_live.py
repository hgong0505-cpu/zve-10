#!/usr/bin/env python3
"""
ZV-E10 H10/H11/H12/H13 纯内存态体验修复 — Agent 自动部署与实机日志审计编排器 (零重刷 /usr)

子命令:
  1. self-test  : 离线核验 appFwBoot_ramlive.so H11..H13 补丁特征锚点、RML01..RML06 自检与 C1 索引合法性;
  2. deploy     : 自动轮询等待相机 USB 上线，核验已固化 v4 垫片，推送 appFwBoot_ramlive.so、写 c1_v4_idx 并清理旧会话日志;
  3. audit-logs : 自动等待相机回插 USB，拉取 /tmp/astra_ramlive 快照并按最新会话量化审计 7/7 核心判据与 H13 遥测指标。
"""
from __future__ import annotations

import argparse
import json
import re
import statistics
import subprocess
import sys
import time
from pathlib import Path

sys.path.insert(0, str(Path(__file__).resolve().parent))
import ramlive_launch as rl_mod  # noqa: E402
from usb_safe_io import G5_ROOT, OUT, ROOT, cam, cam_sha256, sha256_file  # noqa: E402

BOOTER_LOCAL = (OUT / "appFwBoot_ramlive.so") if (OUT / "appFwBoot_ramlive.so").is_file() else (ROOT / "prebuilt" / "armv7" / "appFwBoot_ramlive.so")
BOOTER_REMOTE = f"{G5_ROOT}/lib/appFwBoot_ramlive.so"
AUTO_STATE_DIR = "/log/astra_state"
EXPECT_FW_VER = "30110_06.2026060501"
EXPECT_V4_SHIM_SHA = "3a0da95cd00803c2ac215759720c698d5759eb8df12dfede0e1f883d2dd0888d"
REPORT_JSON = OUT / "h10_12_ux_report.json"
LIVE_LOG_DIR = OUT / "live_c1_logs"

C1_PRESETS: dict[int, str] = {
    63: "阶段曝光中自拍定时 / 阶段曝光时的自拍 (ViewSelfTimerOnBracketToInstance, 推荐首选)",
    18: "变焦范围 / 数字变焦设置 (ViewDgtlZoomSettingToInstance, 备选)",
    27: "闪光补偿 (ViewFlashLevelToInstance, 备选)",
}


def _check_c1_idx(c1_idx: int) -> None:
    if c1_idx < 0 or c1_idx >= 83 or c1_idx in (11, 28):
        raise ValueError(f"非法 c1_v4_idx={c1_idx}: 必须在 0..82 之间且不可为 11(通用列表) 或 28(Fn)")


def _find_sony_usb() -> list[tuple[str, str]]:
    import libusb_package
    devs = list(libusb_package.find(find_all=True, idVendor=0x054C))
    return [(f"0x{d.idVendor:04x}", f"0x{d.idProduct:04x}") for d in devs]


def _wait_for_usb(wait_sec: int) -> list[tuple[str, str]]:
    deadline = time.time() + max(0, wait_sec)
    printed = False
    while True:
        devs = _find_sony_usb()
        if devs:
            print(f"  [USB_ONLINE] 检测到索尼相机 USB 设备: {devs}", flush=True)
            return devs
        if time.time() >= deadline:
            return []
        if not printed:
            print(f"  [WAIT_USB] 当前未检测到 054C:* 设备，最多等待 {wait_sec}s 请连接相机并开机...", flush=True)
            printed = True
        time.sleep(2.0)


def _write_report(payload: dict) -> None:
    OUT.mkdir(parents=True, exist_ok=True)
    REPORT_JSON.write_text(json.dumps(payload, ensure_ascii=False, indent=2) + "\n", encoding="utf-8")


def cmd_self_test(c1_idx: int) -> int:
    _check_c1_idx(c1_idx)
    if not BOOTER_LOCAL.is_file():
        print(f"FAIL | H10_12_NO_BOOTER: 缺失 {BOOTER_LOCAL}")
        return 1
    raw = BOOTER_LOCAL.read_bytes()
    need_tokens = [
        b"orphan_s1",
        b"vdf_0309_boot",
        b"RL_R75_TOUCH_SND_INIT",
        b"RL_R77_VDF_PORT_HEAL",
        b"RL_H13_IPC49_STAT",
        b"RL_H13_DRAIN_STAT",
        b"RL_R73_G4_UPM_REL",
        b"RL_UPM_OFF_CMD_CB",
        b"RL_R27_MPR_POWEROFF",
    ]
    miss = [t.decode() for t in need_tokens if t not in raw]
    if miss:
        print(f"FAIL | H10_12_ANCHOR_MISSING: appFwBoot_ramlive.so 缺少补丁特征 {miss}")
        return 1
    sha = sha256_file(BOOTER_LOCAL)
    print(f"  [OK] UX01: appFwBoot_ramlive.so ({len(raw):,} B, sha256={sha}) H11..H13 补丁锚点全齐")
    print(f"  [OK] UX02: 目标 C1 索引 c1_v4_idx={c1_idx} -> {C1_PRESETS.get(c1_idx, '自定义独占视图')}")
    if rl_mod.cmd_self_test() != 0:
        return 1
    print("PASS | H10_12_SELF_TEST_OK")
    return 0


def cmd_deploy(c1_idx: int, wait_usb: int) -> int:
    if cmd_self_test(c1_idx) != 0:
        return 1
    if not _wait_for_usb(wait_usb):
        print("FAIL | F_NO_USB_DEVICE: 超时未检测到 Sony ZV-E10 USB 连接")
        return 1

    rc_v, ver_out = cam.sh("cat /version.txt", timeout=20)
    fw_ver = ver_out.strip() if rc_v == 0 else "UNKNOWN"
    if fw_ver != EXPECT_FW_VER:
        print(f"FAIL | F_FW_MISMATCH: exp={EXPECT_FW_VER} got={fw_ver}")
        return 1

    v4_sha = cam_sha256("/usr/lib/viewUnified4.so")
    if v4_sha != EXPECT_V4_SHIM_SHA:
        print(f"FAIL | F_V4_NOT_SOLIDIFIED: /usr/lib/viewUnified4.so sha256={v4_sha} (期望已固化垫片 {EXPECT_V4_SHIM_SHA[:16]}...)")
        return 1
    print(f"  [OK] 机身固件={fw_ver} 且 /usr/lib/viewUnified4.so 固化垫片校验一致 (零触碰 /usr)", flush=True)

    if rl_mod.cmd_stage_booter() != 0:
        return 1

    exp_boot_sha = sha256_file(BOOTER_LOCAL)
    cfg_cmd = (
        f"mkdir -p {AUTO_STATE_DIR} && "
        f"echo {c1_idx} > {AUTO_STATE_DIR}/c1_v4_idx.tmp && sync && "
        f"mv {AUTO_STATE_DIR}/c1_v4_idx.tmp {AUTO_STATE_DIR}/c1_v4_idx && "
        f"echo 0 > {AUTO_STATE_DIR}/fail_v2 && "
        f"rm -f {AUTO_STATE_DIR}/disable {AUTO_STATE_DIR}/tripped_reason "
        f"/tmp/astra_ramlive/stay_g4 /tmp/astra_ramlive/intercept_view "
        f"/tmp/astra_ramlive/ramlive.log /tmp/astra_ramlive/ramlive.prev.log "
        f"/tmp/astra_ramlive/v4_shim.log /tmp/astra_ramlive/status "
        f"/tmp_network/s4 /tmp_network/c1 && "
        f"sync && cat {AUTO_STATE_DIR}/c1_v4_idx"
    )
    rc_c, out_c = cam.sh(cfg_cmd, timeout=25)
    got_idx = out_c.strip().splitlines()[-1].strip() if rc_c == 0 and out_c.strip() else ""
    got_boot_sha = cam_sha256(BOOTER_REMOTE)
    if rc_c != 0 or got_idx != str(c1_idx) or got_boot_sha != exp_boot_sha:
        print(f"FAIL | F_STATE_VERIFY: rc={rc_c} got_idx={got_idx!r} got_sha={got_boot_sha}")
        return 1

    rep = {
        "phase": "DEPLOYED",
        "status": "PASS",
        "fw_version": fw_ver,
        "booter_size": BOOTER_LOCAL.stat().st_size,
        "booter_sha256": exp_boot_sha,
        "v4_shim_sha256": v4_sha,
        "c1_v4_idx": c1_idx,
        "c1_menu_label": C1_PRESETS.get(c1_idx, f"idx={c1_idx}"),
        "timestamp": time.strftime("%Y-%m-%dT%H:%M:%SZ", time.gmtime()),
    }
    _write_report(rep)
    print(f"  [OK] /log/astra_state/c1_v4_idx = {got_idx} ({rep['c1_menu_label']})")
    print(f"  [OK] {BOOTER_REMOTE} sha256 = {got_boot_sha}")
    print("PASS | H10_12_DEPLOY_OK (请先拨 OFF 关机 -> 拔掉 USB -> 开机按 C1 实测 -> 关机重开停在四代不按 C1/Fn -> 回插 USB)")
    return 0


def cmd_audit_logs(c1_idx: int, wait_usb: int, offline_only: bool) -> int:
    _check_c1_idx(c1_idx)
    if not offline_only:
        if not _wait_for_usb(wait_usb):
            print("FAIL | F_NO_USB_DEVICE: 超时未检测到相机回插 USB")
            return 1
        pull_script = ROOT / "tools" / "flash" / "pull_live_c1_logs.py"
        r = subprocess.run([sys.executable, str(pull_script)], cwd=str(ROOT))
        if r.returncode != 0:
            print(f"FAIL | F_PULL_LOGS: exit={r.returncode}")
            return 1

    shim_p = LIVE_LOG_DIR / "astra_ramlive" / "v4_shim.log"
    ram_p = LIVE_LOG_DIR / "astra_ramlive" / "ramlive.log"
    if not shim_p.is_file() or not ram_p.is_file():
        print(f"FAIL | F_LOGS_MISSING: 未找到 {shim_p} 或 {ram_p} (请确认拔线开机按过 C1 进入五代后再回插拉取)")
        return 1

    shim_txt = shim_p.read_text(encoding="utf-8", errors="replace")
    raw_lines = ram_p.read_text(encoding="utf-8", errors="replace").splitlines()
    trig_idxs = [i for i, ln in enumerate(raw_lines) if "==== astra_ramlive_trigger" in ln]
    ram_lines = raw_lines[trig_idxs[-1]:] if trig_idxs else raw_lines
    if trig_idxs and trig_idxs[-1] > 0 and "RL_AUTO_GATE:" in raw_lines[trig_idxs[-1] - 1]:
        ram_lines = [raw_lines[trig_idxs[-1] - 1]] + ram_lines

    has_idx = f"v4_pinned_split_ready ({c1_idx})" in shim_txt
    has_trig = "C1_TRIG: astra_ramlive_trigger (0)" in shim_txt
    pre_trig = shim_txt.split("C1_TRIG:")[0] if "C1_TRIG:" in shim_txt else shim_txt
    orig_before_trig = "ORIG_OK:" in pre_trig

    heal_orphan = sum(1 for ln in ram_lines if "RL_R77_VDF_PORT_HEAL" in ln and "[orphan_s1]" in ln)
    heal_180ms = sum(1 for ln in ram_lines if "RL_R77_VDF_PORT_HEAL" in ln and "[grm_chk_180ms]" in ln)
    tx_4049 = sum(1 for ln in ram_lines if "cmd=0x4049" in ln)
    yuv_forced = [ln for ln in ram_lines if "RL_R22_YUV_MUTE" in ln and "forced=1" in ln]
    rearm_0309_pan = [ln for ln in ram_lines if "RL_R42_TP_REARM" in ln and "[vdf_0309]" in ln]
    rearm_0309_boot = [ln for ln in ram_lines if "RL_R42_TP_REARM" in ln and "[vdf_0309_boot]" in ln]
    zoom_scrs = sum(1 for ln in ram_lines if re.search(r"\[scr=0x7[01]\]", ln))
    upm_1967_asserts = sum(1 for ln in ram_lines if "infra_wrapper_upm.cpp" in ln and "1967" in ln)
    upm_g4_rel = sum(1 for ln in ram_lines if "RL_R73_G4_UPM_REL" in ln)
    upm_920168_ok = any("RL_R73_REG_SYNC_CB: qid=0x00920168 rc=0" in ln for ln in ram_lines)
    upm_off_cb = sum(1 for ln in ram_lines if "RL_UPM_OFF_CMD_CB" in ln)
    mpr_pwroff = sum(1 for ln in ram_lines if "RL_R27_MPR_POWEROFF" in ln)
    upm_920141_tx = sum(1 for ln in ram_lines if "RL_UPM_00920021_TX: cmd=0x00920141" in ln)

    sup_vals = [int(m.group(1)) for ln in ram_lines if (m := re.search(r"RL_H13_IPC49_STAT: suppressed=(\d+)", ln))]
    drn_vals = [int(m.group(1)) for ln in ram_lines if (m := re.search(r"RL_H13_DRAIN_STAT: coalesced_msgs=(\d+)", ln))]
    sk0_vals = [int(m.group(1)) for ln in ram_lines if (m := re.search(r"\bsk0=(\d+)\b", ln))]
    fps_vals = [
        round(int(m.group(2)) * 1000.0 / max(1, int(m.group(1))), 2)
        for ln in ram_lines
        if (m := re.search(r"RL_PERF_WIN #\d+: win=(\d+)ms draw=(\d+)", ln))
    ]

    checks = {
        "H10_session_idx_match": has_idx,
        "H10_c1_triggered": has_trig,
        "H10_single_press_no_fallback_list": has_trig and (not orig_before_trig),
        "H11_4049_log_throttled": tx_4049 <= 8,
        "H11_180ms_stalls_eliminated": heal_180ms <= 2,
        "H12_yuv_mute_forced_once_only": len(yuv_forced) <= 1,
        "H12_no_periodic_0309_tp_rearm": len(rearm_0309_pan) == 0 and len(rearm_0309_boot) <= 1,
        "H15_upm_power_cb_no_1967_assert": upm_1967_asserts == 0 and upm_920168_ok,
    }
    metrics = {
        "c1_v4_idx": c1_idx,
        "session_count_in_log": max(1, len(trig_idxs)),
        "orig_loaded_before_c1_trig": orig_before_trig,
        "orphan_s1_zero_ms_heals": heal_orphan,
        "grm_chk_180ms_heals": heal_180ms,
        "logged_0x4049_packets": tx_4049,
        "h13_ipc49_suppressed": sup_vals[-1] if sup_vals else 0,
        "h13_drain_coalesced_msgs": drn_vals[-1] if drn_vals else 0,
        "stdosd_sk0_max": max(sk0_vals) if sk0_vals else 0,
        "perf_win_samples": len(fps_vals),
        "perf_win_fps_min": min(fps_vals) if fps_vals else 0.0,
        "perf_win_fps_median": round(statistics.median(fps_vals), 2) if fps_vals else 0.0,
        "perf_win_fps_max": max(fps_vals) if fps_vals else 0.0,
        "yuv_mute_forced_count": len(yuv_forced),
        "tp_rearm_0309_pan_count": len(rearm_0309_pan),
        "tp_rearm_0309_boot_count": len(rearm_0309_boot),
        "playback_zoom_scr70_71_lines": zoom_scrs,
        "h15_upm_g4_rel_logs": upm_g4_rel,
        "h15_upm_920168_reg_ok": upm_920168_ok,
        "h15_upm_1967_asserts": upm_1967_asserts,
        "h15_upm_off_cmd_cb_count": upm_off_cb,
        "h15_mpr_poweroff_logs": mpr_pwroff,
        "h15_upm_920141_tx_count": upm_920141_tx,
        "ramlive_session_lines": len(ram_lines),
        "ramlive_raw_lines": len(raw_lines),
    }
    all_ok = all(checks.values())
    _write_report({"phase": "AUDITED", "status": "PASS" if all_ok else "FAIL", "checks": checks, "metrics": metrics})
    print(json.dumps({"checks": checks, "metrics": metrics}, ensure_ascii=False, indent=2))
    if not all_ok:
        bad = [k for k, ok in checks.items() if not ok]
        if "H10_single_press_no_fallback_list" in bad and has_trig:
            print("  [HINT] 检测到 C1_TRIG 前存在 ORIG_OK：若本轮按 C1 前按过 Fn 或进过四代子视图属正常现象，可开关机后首按 C1 复核。")
        print(f"FAIL | H10_12_AUDIT_FAILED: {bad}")
        return 1
    print("PASS | H10_12_LIVE_AUDIT_OK")
    return 0


def main() -> int:
    ap = argparse.ArgumentParser(description="ZV-E10 H10..H13 纯内存态部署与实机日志审计器")
    sub = ap.add_subparsers(dest="cmd", required=True)
    for nm in ("self-test", "deploy", "audit-logs"):
        p = sub.add_parser(nm)
        p.add_argument("--c1-idx", type=int, default=63, help="C1 触发独占视图索引 (默认 63 阶段曝光中自拍定时)")
        if nm in ("deploy", "audit-logs"):
            p.add_argument("--wait-usb", type=int, default=180, help="等待 Sony USB 设备上线秒数")
        if nm == "audit-logs":
            p.add_argument("--offline", action="store_true", help="仅审计本地已拉回的 build_out/live_c1_logs")
    a = ap.parse_args()
    if a.cmd == "self-test":
        return cmd_self_test(a.c1_idx)
    if a.cmd == "deploy":
        return cmd_deploy(a.c1_idx, a.wait_usb)
    return cmd_audit_logs(a.c1_idx, a.wait_usb, a.offline)


if __name__ == "__main__":
    raise SystemExit(main())
