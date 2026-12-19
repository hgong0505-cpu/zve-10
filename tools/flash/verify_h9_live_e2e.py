#!/usr/bin/env python3
"""
H9-R4 真机纯 USB「清除当前固化 (restore) -> 首次纯 USB 块级固化 (install)」Agent 自动化验证编排器：
  1. offline-check : 零 USB 接触，强校验原厂黄金母盘 (firmware/backup/*)、事务包与离线防脑裂自检；
  2. restore-verify: 执行 restore --confirm (可选清除 /log 兜底副本模拟全新机器)，并独立 preflight 复核 FACTORY_PURE；
  3. install-verify: 从 FACTORY_PURE 执行 install --confirm，强校验 6 级正序提交 (10->20->25->30->40->50) 与整盘 SHA-256；
  4. full-cycle    : 一键串行闭环 offline-check -> restore-verify -> install-verify，落盘 build_out/h9_r4_live_report.json。
"""
from __future__ import annotations

import argparse
import hashlib
import json
import subprocess
import sys
import time
from pathlib import Path

ROOT = Path(__file__).resolve().parents[2]
OUT = ROOT / "build_out"
REPORT_PATH = OUT / "h9_r4_live_report.json"
sys.path.insert(0, str(ROOT / "tools" / "flash"))
sys.path.insert(0, str(ROOT / "tools" / "flash" / "camtool"))

GOLDEN = {
    "firmware/backup/nflasha15.bin": (314_572_800, "d9ad99548522727adf140437cc66bbac8e0111bb43eeab4440b8f9370fce4821"),
    "firmware/backup/nflasha7.bin": (8_388_608, "255061b81a88e4d1d058048a40215809aa8f13cbb02dcfbd7ffb69d776bd58af"),
    "firmware/backup/nflasha5.bin": (62_914_560, "aa584ec93b17f786e6ffbdfe732ce351a17d3219119f0c549741999eea4832e5"),
    "build_out/nflasha15_v4shim.bin": (314_572_800, "f27687e2eb8354f0d9b845d01a814ad9a41030d6de9ac0db03868f04dcccc83f"),
    "build_out/viewUnified4_astra.so": (20_040, "3a0da95cd00803c2ac215759720c698d5759eb8df12dfede0e1f883d2dd0888d"),
    "build_out/appFwBoot_ramlive.so": (446_272, "b897e9951d240263265568c50b1dab6280644a4e2ce310a3aebae5137ee6ce4b"),
}
ORIG_A15_SHA = GOLDEN["firmware/backup/nflasha15.bin"][1]
SHIM_A15_SHA = GOLDEN["build_out/nflasha15_v4shim.bin"][1]
ORIG_V4_SHA = "ed8b50adec8192879611f300157cd03d57290e0e1ee636bcaea10fd4c560d41a"
RESTORE_RANKS = ["RANK_COMMIT_OK=10", "RANK_COMMIT_OK=20", "RANK_COMMIT_OK=30", "RANK_COMMIT_OK=35", "RANK_COMMIT_OK=40", "RANK_COMMIT_OK=50"]
INSTALL_RANKS = ["RANK_COMMIT_OK=10", "RANK_COMMIT_OK=20", "RANK_COMMIT_OK=25", "RANK_COMMIT_OK=30", "RANK_COMMIT_OK=40", "RANK_COMMIT_OK=50"]


def _sha256(p: Path) -> str:
    h = hashlib.sha256()
    with p.open("rb") as fp:
        while blk := fp.read(4 * 1024 * 1024):
            h.update(blk)
    return h.hexdigest()


def _run_py(script_rel: str, *args: str, timeout: int = 600) -> tuple[int, str, float]:
    t0 = time.time()
    cmd = [sys.executable, str(ROOT / script_rel), *args]
    print(f"\n[EXEC] {' '.join(cmd)}", flush=True)
    r = subprocess.run(cmd, cwd=str(ROOT), capture_output=True, text=True, encoding="utf-8", errors="replace", timeout=timeout)
    out = (r.stdout or "") + (("\n[STDERR]\n" + r.stderr.strip()) if r.stderr and r.stderr.strip() else "")
    print(out.strip(), flush=True)
    return r.returncode, out, round(time.time() - t0, 2)


def _assert_ordered_tokens(text: str, tokens: list[str], label: str) -> None:
    pos = -1
    for tok in tokens:
        nxt = text.find(tok, pos + 1)
        if nxt < 0:
            raise RuntimeError(f"{label} 缺少预期阶段标记 {tok}")
        pos = nxt


def verify_golden_files() -> dict[str, str]:
    res: dict[str, str] = {}
    for rel, (exp_sz, exp_sha) in GOLDEN.items():
        p = ROOT / rel
        if not p.is_file() or p.stat().st_size != exp_sz:
            raise RuntimeError(f"黄金基线文件缺失或尺寸异常: {rel}")
        got = _sha256(p)
        if got != exp_sha:
            raise RuntimeError(f"黄金基线哈希不匹配 {rel}: got={got} exp={exp_sha}")
        if rel.endswith("nflasha5.bin") and p.open("rb").read(4) != b"WBI1":
            raise RuntimeError("nflasha5.bin 缺少 WBI1 魔数头")
        res[rel] = got
        print(f"  [OK] {rel} ({exp_sz:,} B, sha256={got[:16]}...)", flush=True)
    return res


def cmd_offline_check() -> int:
    print("== [Gate 0] 离线黄金母盘与防脑裂套件校验 ==", flush=True)
    verify_golden_files()
    rc1, out1, _ = _run_py("tools/flash/usb_v4_deploy.py", "self-test", timeout=60)
    rc2, out2, _ = _run_py("tools/flash/usb_backup_jiritsu.py", "--self-test", timeout=60)
    if rc1 != 0 or "PASS |" not in out1 or rc2 != 0 or "PASS |" not in out2:
        print("FAIL | OFFLINE_SELF_TEST_FAILED", flush=True)
        return 1
    print("PASS | H9_R4_OFFLINE_GATE_OK", flush=True)
    return 0


def run_restore_step(purge_v4_fallback: bool, report: dict) -> None:
    print("\n== [Step 1] 纯 USB 清除当前固化 (restore --confirm -> FACTORY_PURE) ==", flush=True)
    rc_rst, out_rst, dt_rst = _run_py("tools/flash/usb_v4_deploy.py", "restore", "--confirm", timeout=540)
    time.sleep(3.0)
    if rc_rst != 0 or "PASS | PICO_FREE_FACTORY_RESTORED" not in out_rst or f"ODIRECT_SHA256={ORIG_A15_SHA}" not in out_rst:
        if "MAPS_V4_HITS=" in out_rst and "MAPS_V4_HITS=0" not in out_rst:
            raise RuntimeError("检测到 MAPS_V4_HITS!=0（本轮曾按过 Fn/C1 导致 viewUnified4 常驻内存），请将相机拨 OFF->ON 重启且勿按按键后重跑")
        raise RuntimeError(f"restore --confirm 失败 (rc={rc_rst})")
    was_shim = "PARTITION_STATE=V4SHIM_SOLIDIFIED" in out_rst
    if was_shim:
        _assert_ordered_tokens(out_rst, RESTORE_RANKS, "restore 6级逆序写入")

    if purge_v4_fallback:
        import cam  # noqa: E402
        code_rm, _ = cam.sh("rm -f /log/astra_backup/factory/viewUnified4.so && sync", timeout=25)
        cam._release()
        time.sleep(3.0)
        if code_rm != 0:
            raise RuntimeError("清除 /log/astra_backup/factory/viewUnified4.so 失败")
        print("  [OK] 已清除 /log/astra_backup/factory/viewUnified4.so 以完整测试 install 冷态提取上传路径", flush=True)

    rc_chk, out_chk, dt_chk = _run_py("tools/flash/usb_v4_deploy.py", "preflight", timeout=300)
    time.sleep(3.0)
    if rc_chk != 0 or "PARTITION_STATE=FACTORY_PURE" not in out_chk or "MATCH_ORIG=12/12" not in out_chk or f"ODIRECT_SHA256={ORIG_A15_SHA}" not in out_chk:
        raise RuntimeError("还原后独立 preflight 未确认为 100% FACTORY_PURE")
    report["restore"] = {
        "was_shim_before": was_shim,
        "purged_v4_fallback": purge_v4_fallback,
        "restore_sec": dt_rst,
        "verify_preflight_sec": dt_chk,
        "factory_odirect_sha256": ORIG_A15_SHA,
    }
    print(f"PASS | H9_R4_STEP1_RESTORE_VERIFIED sha256={ORIG_A15_SHA}", flush=True)


def run_install_step(report: dict) -> None:
    print("\n== [Step 2] 纯 USB 从原厂纯净基线执行首次固化 (install --confirm -> V4SHIM_SOLIDIFIED) ==", flush=True)
    rc_ins, out_ins, dt_ins = _run_py("tools/flash/usb_v4_deploy.py", "install", "--confirm", timeout=600)
    time.sleep(3.0)
    if rc_ins != 0 or "PASS | PICO_FREE_USB_SOLIDIFIED" not in out_ins or f"ODIRECT_SHA256={SHIM_A15_SHA}" not in out_ins:
        raise RuntimeError(f"install --confirm 失败 (rc={rc_ins})")
    if "PASS | USB_V4_INSTALL_OK" not in out_ins:
        raise RuntimeError("install 未触发物理写入 (返回了 ALREADY_TARGET)，请先运行 restore-verify 回到 FACTORY_PURE")
    _assert_ordered_tokens(out_ins, INSTALL_RANKS, "install 6级正序写入")

    rc_chk, out_chk, dt_chk = _run_py("tools/flash/usb_v4_deploy.py", "preflight", timeout=300)
    time.sleep(3.0)
    if rc_chk != 0 or "PARTITION_STATE=V4SHIM_SOLIDIFIED" not in out_chk or "MATCH_SHIM=12/12" not in out_chk or f"ODIRECT_SHA256={SHIM_A15_SHA}" not in out_chk:
        raise RuntimeError("固化后独立 preflight 未确认为 V4SHIM_SOLIDIFIED")

    import cam  # noqa: E402
    rc_fb, out_fb = cam.sh("/usr/bin/openssl dgst -sha256 /log/astra_backup/factory/viewUnified4.so && cat /log/astra_state/fail_v2", timeout=45)
    cam._release()
    time.sleep(2.0)
    if rc_fb != 0 or ORIG_V4_SHA not in out_fb.lower() or out_fb.strip().splitlines()[-1].strip() != "0":
        raise RuntimeError(f"/log 原厂兜底副本或 fail_v2 校验异常: {out_fb!r}")

    verify_golden_files()
    report["install"] = {
        "install_sec": dt_ins,
        "verify_preflight_sec": dt_chk,
        "shim_odirect_sha256": SHIM_A15_SHA,
        "log_v4_fallback_sha256": ORIG_V4_SHA,
        "fail_v2": 0,
    }
    print(f"PASS | H9_R4_STEP2_INSTALL_VERIFIED sha256={SHIM_A15_SHA}", flush=True)


def main() -> int:
    ap = argparse.ArgumentParser(description="H9-R4 免 Pico 纯 USB 还原与固化 Agent 自动化端到端验证器")
    sub = ap.add_subparsers(dest="cmd", required=True)
    sub.add_parser("offline-check")
    for nm in ("restore-verify", "install-verify", "full-cycle"):
        p = sub.add_parser(nm)
        p.add_argument("--confirm", action="store_true", help="显式确认授权向 /dev/nflasha15 执行 12 页 O_DIRECT 块级事务")
        if nm in ("restore-verify", "full-cycle"):
            p.add_argument("--purge-v4-fallback", action="store_true", help="顺带重测 /log 原厂 viewUnified4.so 自动提取与上传")
    a = ap.parse_args()
    if a.cmd == "offline-check":
        return cmd_offline_check()
    if not a.confirm:
        print("FAIL | F_NEED_CONFIRM: 物理 NAND 块级还原/固化测试必须显式传入 --confirm", flush=True)
        return 1
    if cmd_offline_check() != 0:
        return 1

    report: dict = {"started_at": time.strftime("%Y-%m-%dT%H:%M:%SZ", time.gmtime()), "mode": a.cmd, "status": "RUNNING"}
    try:
        if a.cmd in ("restore-verify", "full-cycle"):
            run_restore_step(bool(getattr(a, "purge_v4_fallback", False)), report)
        if a.cmd in ("install-verify", "full-cycle"):
            run_install_step(report)
    except Exception as exc:
        report["status"] = "FAILED"
        report["error"] = str(exc)
        REPORT_PATH.write_text(json.dumps(report, indent=2, ensure_ascii=False) + "\n", encoding="utf-8")
        print(f"FAIL | H9_R4_E2E_ABORTED: {exc}", flush=True)
        return 1

    report["status"] = "PASS"
    report["finished_at"] = time.strftime("%Y-%m-%dT%H:%M:%SZ", time.gmtime())
    REPORT_PATH.write_text(json.dumps(report, indent=2, ensure_ascii=False) + "\n", encoding="utf-8")
    print(f"\nPASS | H9_R4_LIVE_E2E_COMPLETE mode={a.cmd} report={REPORT_PATH}", flush=True)
    return 0


if __name__ == "__main__":
    raise SystemExit(main())
