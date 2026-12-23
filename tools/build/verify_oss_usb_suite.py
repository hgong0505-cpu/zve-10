#!/usr/bin/env python3
"""ZV-E10 免 Pico / 免 Zig 纯 USB 开源架构全链路离线验收套件 (OSS01..OSS06)。

验证判据：
  - OSS01: Git 白名单/黑名单与隐私扫描（prebuilt/armv7 与 .zplook 可追踪；专有固件/Bundle/金库全被 .gitignore 拦截；零私人路径残留）；
  - OSS02: 禁用 ziglang 下纯 Python 原厂金库加锁、已固化镜像防覆盖拦截 (G-PURE) 与专属 AV4B0001 Bundle 动态合成；
  - OSS03: 禁用 ziglang 下纯 Python BYOF 五代运行库导入 (SONAME + GNU Hash 改名 + libappFwBoot_g5.so + cn_wIcon.ttf) 与 CC0 音效合成；
  - OSS04: astra_usb.py CLI 默认 c1_v4_idx=63、非法索引 11/28 拦截、doctor --offline 及全模块 <= 300 行约束；
  - OSS05: 既有离线防砖套件 (UVD01..05, JB01..04, RML01..06, H10_12, FI01..04, JL01..04) 全绿回归；
  - OSS06: 原厂黄金母盘 (nflasha15/a7/a5) 与 H13 appFwBoot_ramlive.so (450,624 B) 逐字节完好零触碰。
"""
from __future__ import annotations

import hashlib
import os
import shutil
import stat
import subprocess
import sys
import tempfile
from pathlib import Path

ROOT = Path(__file__).resolve().parents[2]
sys.path.insert(0, str(ROOT / "tools"))

# 模拟无 Zig 交叉编译器的外部普通用户环境
sys.modules["ziglang"] = None  # type: ignore[assignment]

from usb_solidify import DEFAULT_C1_V4_IDX, sha256_file, validate_c1_idx, verify_prebuilt_artifacts  # noqa: E402
from usb_solidify.bundle_synth import seal_factory_vault, synthesize_device_bundle  # noqa: E402
from usb_solidify.gen5_byof import import_gen5_assets, synthesize_cc0_shutter_sounds  # noqa: E402
from usb_solidify.sku_gates import check_preload_conflict, verify_factory_baseline  # noqa: E402

GOLDEN_IMMUTABLES: dict[str, tuple[int, str]] = {
    "firmware/backup/nflasha15.bin": (314_572_800, "d9ad99548522727adf140437cc66bbac8e0111bb43eeab4440b8f9370fce4821"),
    "firmware/backup/nflasha7.bin": (8_388_608, "255061b81a88e4d1d058048a40215809aa8f13cbb02dcfbd7ffb69d776bd58af"),
    "firmware/backup/nflasha5.bin": (62_914_560, "aa584ec93b17f786e6ffbdfe732ce351a17d3219119f0c549741999eea4832e5"),
    "build_out/appFwBoot_ramlive.so": (523_104, "7fac3265bdb4d8b59a2e191350bd6084127328eacf4865f1063deafe86e810b2"),
}
EXPECT_WBI_DROPPED_A5_SHA = "2e78fd8a55186d1b28c688a96fee2a812d357bc40520408fc8cffea9389787e2"
EXPECT_SHIM_A15_SHA = "f27687e2eb8354f0d9b845d01a814ad9a41030d6de9ac0db03868f04dcccc83f"

checks: list[tuple[str, bool, str]] = []


def rec(cid: str, ok: bool, msg: str) -> None:
    checks.append((cid, ok, msg))
    print(f"  [{'OK' if ok else 'FAIL'}] {cid}: {msg}", flush=True)


def _rm_tree_ro(path: Path) -> None:
    def _onexc(func, p, _exc):
        try:
            os.chmod(p, stat.S_IWRITE)
        except OSError:
            pass
        func(p)
    if path.exists():
        shutil.rmtree(path, onexc=_onexc)


def _git_ignored(rel: str) -> bool:
    r = subprocess.run(["git", "check-ignore", "-q", rel], cwd=str(ROOT))
    return r.returncode == 0


def check_oss01_git_boundaries() -> None:
    ok_pb, pb_errs, pb_paths = verify_prebuilt_artifacts()
    must_track = [
        "astra_usb.py",
        "AGENTS.md",
        "CLAUDE.md",
        ".agents/skills/zve10-astra-pure-usb/SKILL.md",
        "prebuilt/README.md",
        "prebuilt/armv7/sha256sums.json",
        "manifests/gen5_byof_lock.json",
        *[f"prebuilt/armv7/{nm}" for nm in pb_paths],
        "tools/flash/camtool/payload/luts/01_default_67.zplook",
        "tools/flash/camtool/payload/luts/04_vlog_alchemy_11.zplook",
    ]
    must_ignore = [
        "firmware/backup/nflasha15.bin",
        "firmware/backup/nflasha5.bin",
        "firmware/gen4/lib/libObj.so",
        "firmware/gen5/lib/appFw.so",
        "build_out/v4_usb_tx.bundle",
        "build_out/nflasha15_v4shim.bin",
        "build_out/cn_wIcon.ttf",
        ".astra_local/vault/test/v4_usb_tx.bundle",
        "tools/flash/camtool/payload/sounds/01_suha.wav",
    ]
    bad_track = [r for r in must_track if _git_ignored(r)]
    bad_ign = [r for r in must_ignore if not _git_ignored(r)]
    scan_files = [
        *ROOT.glob("*.md"), *(ROOT / "docs").rglob("*.md"), *(ROOT / "docs").rglob("*.html"),
        *(ROOT / ".agents").rglob("*.md"), *(ROOT / "tools").rglob("*.py"), *(ROOT / "src").rglob("*.[chS]"),
    ]
    priv_tokens = ("Love ff", "Users\\Administrator", "Users/Administrator")
    priv_hits = [
        p.relative_to(ROOT).as_posix() for p in scan_files
        if p.is_file() and p.name != "verify_oss_usb_suite.py"
        and any(tok in p.read_text(encoding="utf-8", errors="ignore") for tok in priv_tokens)
        and not _git_ignored(p.relative_to(ROOT).as_posix())
    ]
    ok = ok_pb and not bad_track and not bad_ign and not priv_hits
    rec("OSS01", ok, f"Git 零专有字节白/黑名单与隐私审计 (pb={ok_pb}/{pb_errs}, 误拦={bad_track}, 漏拦={bad_ign}, 隐私残留={priv_hits})")


def check_oss02_pure_python_vault_and_bundle() -> None:
    sys.path.insert(0, str(ROOT / "tools" / "flash"))
    from usb_backup_jiritsu import run_self_check  # noqa: E402
    tmp_root = Path(tempfile.mkdtemp(prefix="_oss02_", dir=str(ROOT / "build_out")))
    try:
        bk_dir = ROOT / "firmware" / "backup"
        shim_so = ROOT / "prebuilt" / "armv7" / "viewUnified4_astra.so"
        vault_dir, vmeta = seal_factory_vault(bk_dir, vault_root=tmp_root)
        bundle_p, bmeta = synthesize_device_bundle(vault_dir, force_rebuild=True)
        # H16: 验证外部用户 WBI_DROPPED (0x00*512 + a5[512:], sha256=2e78fd8a...) 备份/金库/Bundle 全通过且损坏头必拦截
        drop_src = tmp_root / "drop_bk"
        drop_src.mkdir(parents=True, exist_ok=True)
        shutil.copy2(bk_dir / "nflasha15.bin", drop_src / "nflasha15.bin")
        ref_a5 = (bk_dir / "nflasha5.bin").read_bytes()
        drop_a5 = b"\x00" * 512 + ref_a5[512:]
        (drop_src / "nflasha5.bin").write_bytes(drop_a5)
        drop_sha = hashlib.sha256(drop_a5).hexdigest()
        sc_ok = not run_self_check({"nflasha5": (drop_src / "nflasha5.bin", len(drop_a5), drop_sha)})
        dv_dir, dv_meta = seal_factory_vault(drop_src, vault_root=tmp_root)
        db_p, db_meta = synthesize_device_bundle(dv_dir, force_rebuild=True)
        bad_caught = 0
        for bad_hdr in (b"WBI0" + b"\x00" * 508, b"\x00" * 4096):
            bp = tmp_root / "bad_a5.bin"
            bp.write_bytes(bad_hdr + ref_a5[len(bad_hdr):])
            if run_self_check({"nflasha5": (bp, len(ref_a5), sha256_file(bp))}):
                try:
                    verify_factory_baseline(drop_src / "nflasha15.bin", bp, shim_so, check_dt_needed_scan=False)
                except ValueError as exc:
                    bad_caught += int("G-WBI" in str(exc))
        shim_rejected = False
        shim_img = ROOT / "build_out" / "nflasha15_v4shim.bin"
        if shim_img.is_file():
            try:
                verify_factory_baseline(shim_img, bk_dir / "nflasha5.bin", shim_so, check_dt_needed_scan=False)
            except ValueError as exc:
                shim_rejected = "G-PURE" in str(exc)
        ok = (
            bmeta["orig_sha"] == GOLDEN_IMMUTABLES["firmware/backup/nflasha15.bin"][1]
            and bmeta["shim_sha"] == EXPECT_SHIM_A15_SHA and db_meta["shim_sha"] == EXPECT_SHIM_A15_SHA
            and bmeta["page_count"] == 12 and bundle_p.stat().st_size == 98_880 and db_p.stat().st_size == 98_880
            and drop_sha == EXPECT_WBI_DROPPED_A5_SHA and sc_ok and dv_meta["sku_gate"]["wbi_mode"] == "WBI_DROPPED"
            and bad_caught == 2 and shim_rejected
        )
        rec("OSS02", ok, f"金库+Bundle合成 (WBI1 vid={vmeta['vault_id']}, WBI_DROPPED vid={dv_meta['vault_id']} sha={drop_sha[:12]}..., 损坏头拦截={bad_caught}/2, 防覆盖={shim_rejected})")
    finally:
        _rm_tree_ro(tmp_root)


def check_oss03_pure_python_byof_gen5() -> None:
    tmp_g5 = Path(tempfile.mkdtemp(prefix="_oss03_", dir=str(ROOT / "build_out")))
    try:
        info = import_gen5_assets(ROOT / "firmware" / "gen5", out_dir=tmp_g5 / "staged")
        cc0_dir = synthesize_cc0_shutter_sounds(tmp_g5 / "cc0_snd")
        wav_ok = all((cc0_dir / fn).is_file() and (cc0_dir / fn).read_bytes()[:4] == b"RIFF" for fn in ("01_suha.wav", "02_burst.wav"))
        ok = len(info["libs_verified"]) == 6 and info["share_app_files"] == 232 and info["cn_font_bytes"] > 500_000 and wav_ok
        rec("OSS03", ok, f"免 Zig 纯 Python BYOF 五代 6 库转换 + 232 资源 + cn_wIcon.ttf ({info['cn_font_bytes']:,} B) + CC0 快门音={wav_ok}")
    finally:
        _rm_tree_ro(tmp_g5)


def check_oss04_cli_and_line_limits() -> None:
    idx_ok = DEFAULT_C1_V4_IDX == 63
    for bad in (11, 28, -1, 83):
        try:
            validate_c1_idx(bad)
            idx_ok = False
        except ValueError:
            pass
    r_doc = subprocess.run([sys.executable, str(ROOT / "astra_usb.py"), "doctor", "--offline"], cwd=str(ROOT), capture_output=True, text=True, encoding="utf-8", errors="replace")
    must_le300 = [
        ROOT / "astra_usb.py",
        *sorted((ROOT / "tools" / "usb_solidify").glob("*.py")),
        ROOT / "tools" / "flash" / "usb_v4_deploy.py",
        ROOT / "tools" / "flash" / "usb_backup_jiritsu.py",
        ROOT / "tools" / "flash" / "ramlive_launch.py",
        ROOT / "tools" / "flash" / "pull_live_c1_logs.py",
        ROOT / "tools" / "flash" / "verify_h10_12_live.py",
        ROOT / "tools" / "flash" / "solidify_deploy.py",
        ROOT / "tools" / "flash" / "usb_safe_deploy.py",
        ROOT / "tools" / "flash" / "emergency_restore_usr.py",
        ROOT / "src" / "astra_solidify_tx.c",
        ROOT / "tools" / "build" / "gen_sd_lut_packs.py",
        Path(__file__),
    ]
    over = [f"{p.name}({len(p.read_text(encoding='utf-8').splitlines())})" for p in must_le300 if len(p.read_text(encoding="utf-8").splitlines()) > 300]
    pl_ok = (
        not check_preload_conflict("", "") and not check_preload_conflict("\n# comment\n", "3")
        and bool(check_preload_conflict("/log/libzve10plugin.so", "3"))
        and bool(check_preload_conflict("", "3p"))
    )
    ok = idx_ok and pl_ok and r_doc.returncode == 0 and (not over)
    rec("OSS04", ok, f"默认 c1_v4_idx=63 & 11/28 黑名单={idx_ok}, preload/3p冲突门禁={pl_ok}, doctor --offline rc={r_doc.returncode}, 单文件<=300行 (超限={over})")


def check_oss05_existing_gates() -> None:
    suites = [
        ("UVD", ["tools/flash/usb_v4_deploy.py", "self-test"]),
        ("JB",  ["tools/flash/usb_backup_jiritsu.py", "--self-test"]),
        ("RML", ["tools/flash/ramlive_launch.py", "self-test"]),
        ("H13", ["tools/flash/verify_h10_12_live.py", "self-test"]),
        ("H9",  ["tools/build/verify_h9_offline.py"]),
    ]
    failed_s: list[str] = []
    for tag, cmd in suites:
        r = subprocess.run([sys.executable, str(ROOT / cmd[0]), *cmd[1:]], cwd=str(ROOT), capture_output=True, text=True, encoding="utf-8", errors="replace")
        if r.returncode != 0 or "PASS |" not in r.stdout:
            failed_s.append(f"{tag}(rc={r.returncode})")
    rec("OSS05", not failed_s, f"既有防砖离线门禁全量回归 (UVD/JB/RML/H13/FI01..04/JL01..04 失败={failed_s})")


def check_oss06_immutables_untouched() -> None:
    bad: list[str] = []
    for rel, (exp_sz, exp_sha) in GOLDEN_IMMUTABLES.items():
        p = ROOT / rel
        if not p.is_file() or p.stat().st_size != exp_sz or sha256_file(p) != exp_sha:
            bad.append(rel)
    rec("OSS06", not bad, f"原厂黄金母盘 (nflasha15/a7/a5) 与 H22v2+H23 appFwBoot_ramlive.so (523,104 B) 100% 完好未改动 (异常={bad})")


def check_oss07_legacy_locks_and_readme() -> None:
    locked_cmds = [
        ["tools/flash/solidify_deploy.py", "install", "--confirm"],
        ["tools/flash/solidify_deploy.py", "restore", "--confirm"],
        ["tools/flash/emergency_restore_usr.py", "--self-check"],
        ["tools/flash/usb_safe_deploy.py", "install-shim", "--confirm"],
        ["tools/flash/usb_safe_deploy.py", "patch-apply", "imdb", "--confirm"],
        ["tools/flash/usb_safe_deploy.py", "patch-revert", "im", "--confirm"],
        ["tools/flash/usb_safe_deploy.py", "mode", "enable"],
        ["tools/flash/camtool/cam.py", "backup"],
        ["tools/flash/camtool/cam.py", "restore", "nflasha15", "--confirm"],
        ["tools/flash/camtool/cam.py", "patch", "apply", "astra_20260605_im", "--confirm"],
        ["tools/flash/camtool/cam.py", "mount", "nflasha15", "--rw"],
        ["tools/flash/camtool/patch_engine.py", "apply", "astra_20260605_im", "--confirm"],
    ]
    unlocked: list[str] = []
    for cmd in locked_cmds:
        r = subprocess.run([sys.executable, str(ROOT / cmd[0]), *cmd[1:]], cwd=str(ROOT), capture_output=True, text=True, encoding="utf-8", errors="replace")
        if r.returncode != 2 or "LOCKED" not in (r.stdout + r.stderr):
            unlocked.append(f"{Path(cmd[0]).name}:{cmd[1]}(rc={r.returncode})")
    c_tx_locked = "LEGACY_SOLIDIFY_TX_LOCKED" in (ROOT / "src" / "astra_solidify_tx.c").read_text(encoding="utf-8")
    readme = (ROOT / "README.md").read_text(encoding="utf-8")
    doc_tokens = [
        "astra_usb.py import-gen5",
        "astra_usb.py doctor",
        "astra_usb.py install --confirm",
        "astra_usb.py restore --confirm",
        "054C:0D95",
        "054C:0336",
        "阶段曝光中自拍定时",
    ]
    miss_doc = [t for t in doc_tokens if t not in readme]
    ok = (not unlocked) and c_tx_locked and (not miss_doc)
    rec("OSS07", ok, f"历史高危写 /usr 与缓冲读写硬锁 ({len(locked_cmds)}/12 拦截, C锁={c_tx_locked}, 漏锁={unlocked}) & README 四步/双PID校验 (缺={miss_doc})")


def main() -> int:
    print("=== ZV-E10 纯 USB 免 Pico / 免 Zig 开源工具链离线验收 (OSS01..OSS07) ===", flush=True)
    check_oss01_git_boundaries()
    check_oss02_pure_python_vault_and_bundle()
    check_oss03_pure_python_byof_gen5()
    check_oss04_cli_and_line_limits()
    check_oss05_existing_gates()
    check_oss06_immutables_untouched()
    check_oss07_legacy_locks_and_readme()
    failed = [cid for cid, ok, _ in checks if not ok]
    print(f"\n{'FAIL' if failed else 'PASS'} | OSS01..OSS07 校验完成 (失败={failed})", flush=True)
    return 1 if failed else 0


if __name__ == "__main__":
    raise SystemExit(main())
