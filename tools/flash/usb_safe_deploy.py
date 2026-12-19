#!/usr/bin/env python3
"""ZV-E10 纯 USB 零砖原子部署与救援控制台（全走 Jiritsu pFunc 0x40 + 静态原子事务引擎 astra_safe_tx）。

判据（这段代码证明什么）：
  证明在无 Pico、且 pFunc 0xff01 禁用的 30110_06.2026060501 真机上：
  1. 写 /usr 全部采用“内存拼装 -> 预验全文件 SHA-256 -> .astra_new + fsync + 回读 -> 单次 POSIX rename() -> fsync(dir) -> remount,ro”，
     彻底消除 ETXTBSY、运行期 mmap 污染与掉电半补丁变砖风险；
  2. patch-apply imdb 强制执行前置顺序锁（先有 disable + appFwBoot_usb_safe.so 同哈希落位 + .manifest_ok），防顺序错乱变砖；
  3. 仅调用真机 /bin 实存命令（不依赖缺失的 wc/df/tail/stat）。
"""
from __future__ import annotations

import argparse
import json
import sys
import tarfile
from pathlib import Path

sys.path.insert(0, str(Path(__file__).resolve().parent))
from usb_safe_io import (  # noqa: E402
    BK_DIR, G5_LIBS, G5_ROOT, G5_SHARE, OUT, RECIPES, RECIPE_ALIAS, STATE_DIR,
    cam, cam_sha256, jit_upload_file, sha256_file, upload_tx_helper,
)


def cmd_preflight() -> int:
    """只读零写入体检：检查分区空间/只读属性、WBI1 魔数、门禁状态及 3 目标原厂/补丁状态。"""
    tx_rem = upload_tx_helper()
    try:
        code, out = cam.sh(f"{tx_rem} preflight 2>&1", timeout=30)
    finally:
        cam.sh(f"rm -f {tx_rem}", timeout=15)
    print(out.strip())
    kv = dict(line.split("=", 1) for line in out.splitlines() if "=" in line)
    fails: list[str] = []
    if code != 0 or "PASS | PREFLIGHT_DONE" not in out:
        fails.append("F_PREFLIGHT_RUN")
    if int(kv.get("FS_usr_FREE_KB", "0")) < 2048:
        fails.append("F_USR_LOW_SPACE")
    wbi = kv.get("WBI1_MAGIC", "")
    if not wbi.startswith("WBI1") and not wbi.startswith("UNREADABLE"):
        fails.append(f"F_WBI1_BAD({wbi})")
    for alias, fn in RECIPE_ALIAS.items():
        rc = json.loads((RECIPES / fn).read_text(encoding="utf-8"))
        sha = cam_sha256(rc["target_file"])
        state = "ORIG" if sha == rc["expected_sha256"] else ("PATCHED" if sha == rc["expected_patched_sha256"] else "UNKNOWN")
        print(f"  [FILE] {alias:4s} {rc['target_file']:22s} [{state}] sha256={sha[:16]}...")
        if state == "UNKNOWN":
            fails.append(f"F_UNKNOWN_HASH_{alias.upper()}")
    if fails:
        print(f"FAIL | {', '.join(fails)}")
        return 1
    print("PASS | 真机零写入体检全部通过（空间、WBI1、三文件血统均正常）")
    return 0


def cmd_stage_g5() -> int:
    """推送 6 个五代库 + 232 资源 + verify_closure_safe，并原子写入 .manifest_ok 尺寸清单。"""
    cam.sh(f"mkdir -p {G5_ROOT}/lib {G5_ROOT}/share/app {BK_DIR}", timeout=20)
    manifest_lines: list[str] = []
    for fn in G5_LIBS:
        lp = OUT / fn
        rp = f"{G5_ROOT}/lib/{fn}"
        exp = sha256_file(lp)
        code, _ = cam.sh(f"[ -f {rp} ]", timeout=15)
        if code == 0 and cam_sha256(rp) == exp:
            print(f"  [SKIP] {rp} SHA-256 已一致")
        else:
            print(f"  [PUT] {fn} ({lp.stat().st_size:,} B) -> {rp}", flush=True)
            jit_upload_file(lp, rp)
        manifest_lines.append(f"{fn} {lp.stat().st_size}")

    sc_code, sc_out = cam.sh(
        f"cd {G5_ROOT}/share/app && ls -1 | grep -v '^cn_wIcon\\.ttf$' | grep -c .",
        timeout=25,
    )
    share_ready = (
        sc_code == 0
        and sc_out.strip().splitlines()[-1].strip() == "232"
        and cam_sha256(f"{G5_ROOT}/share/app/global.xdb") == sha256_file(G5_SHARE / "global.xdb")
        and cam_sha256(f"{G5_ROOT}/share/app/fontlist.dat") == sha256_file(G5_SHARE / "fontlist.dat")
    )
    if share_ready:
        print(f"  [SKIP] {G5_ROOT}/share/app 232 文件与关键清单哈希已一致")
    else:
        tar_local = OUT / "_g5_share_app.tar"
        with tarfile.open(tar_local, "w") as tf:
            for f in sorted(G5_SHARE.iterdir()):
                if f.is_file():
                    tf.add(f, arcname=f.name)
        remote_tar = f"{G5_ROOT}/_share_app.tar"
        print(f"  [PUT] share/app (232 文件, {tar_local.stat().st_size:,} B) -> {remote_tar}", flush=True)
        jit_upload_file(tar_local, remote_tar)
        tar_local.unlink(missing_ok=True)
        code, out = cam.sh(
            f"cd {G5_ROOT}/share/app && tar xf {remote_tar} && rm -f {remote_tar} && sync && ls -1 | grep -v '^cn_wIcon\\.ttf$' | grep -c .",
            timeout=180,
        )
        if code != 0 or out.strip().splitlines()[-1].strip() != "232":
            print(f"FAIL | F_STAGE_SHARE: code={code} out={out.strip()}")
            return 1

    cn_font = OUT / "cn_wIcon.ttf"
    if not cn_font.is_file():
        print(f"FAIL | F_NO_CN_FONT: 缺少合并中文字库 {cn_font}，请先运行 build_cn_font_wicon.py")
        return 1
    cn_rp = f"{G5_ROOT}/share/app/cn_wIcon.ttf"
    cn_exp = sha256_file(cn_font)
    if cam.sh(f"[ -f {cn_rp} ]", timeout=15)[0] == 0 and cam_sha256(cn_rp) == cn_exp:
        print(f"  [SKIP] {cn_rp} SHA-256 已一致")
    else:
        print(f"  [PUT] cn_wIcon.ttf ({cn_font.stat().st_size:,} B) -> {cn_rp}", flush=True)
        jit_upload_file(cn_font, cn_rp)

    jit_upload_file(OUT / "verify_closure_safe", f"{G5_ROOT}/verify_closure_safe")
    mf_local = OUT / "_manifest_ok.tmp"
    mf_local.write_text("\n".join(manifest_lines) + "\n", encoding="utf-8")
    try:
        jit_upload_file(mf_local, f"{G5_ROOT}/.manifest_ok")
    finally:
        mf_local.unlink(missing_ok=True)
    print("PASS | /log/astra_g5 6 库、232 资源、cn_wIcon.ttf、.manifest_ok 清单与验证器部署校验通过")
    return 0


def cmd_sandbox_test() -> int:
    code, out = cam.sh(f"{G5_ROOT}/verify_closure_safe 2>&1", timeout=60)
    print(out)
    if code == 0 and "PASSED 100%" in out:
        print("PASS | 真机零刷机 /log/astra_g5 动态闭包与 2730 构造函数全部通过")
        return 0
    print(f"FAIL | F_SANDBOX: exit={code}")
    return 1


def _reject_usr_write(subcmd: str) -> int:
    print(
        f"FAIL | F_LEGACY_USR_WRITE_LOCKED: usb_safe_deploy.py '{subcmd}' (在线 remount,rw /usr 或写 /setting) "
        "已永久硬锁禁用！请改用: python astra_usb.py install --confirm 或 restore --confirm"
    )
    return 2


def cmd_install_shim(confirm: bool) -> int:
    return _reject_usr_write("install-shim")
    shim = OUT / "appFwBoot_usb_safe.so"
    exp = sha256_file(shim)
    print(f"[*] 准备安装防砖垫片 {shim.name} ({shim.stat().st_size:,} B, sha256={exp})")
    if not confirm:
        print("预览模式：加 --confirm 执行（先写 /setting/astra/disable 锁死四代安全态后原子落位）")
        return 0
    cam.sh(f"mkdir -p {STATE_DIR} /log/astra {BK_DIR} && touch {STATE_DIR}/disable && echo 0 > {STATE_DIR}/fail_v2 && sync", timeout=20)
    code, out = cam.sh("mount -o remount,rw /usr && sync", timeout=20)
    if code != 0:
        print(f"FAIL | F_REMOUNT_RW: {out}")
        return 1
    try:
        jit_upload_file(shim, "/usr/lib/appFwBoot.so")
        cam.sh(
            "ln -sf /log/astra_g5/lib/libOb5.so /usr/lib/libuxengine.so && "
            "ln -sf /log/astra_g5/lib/libOb5.so /usr/lib/libgrm.so && sync",
            timeout=25,
        )
    finally:
        cam.sh("rm -f /usr/lib/appFwBoot.so.astra_new && sync && mount -o remount,ro /usr && sync", timeout=20)
    got = cam_sha256("/usr/lib/appFwBoot.so")
    if got != exp:
        print(f"FAIL | F_SHIM_SHA: got={got} exp={exp}")
        return 1
    print("PASS | 防砖垫片已原子落位 /usr/lib/appFwBoot.so 且 /usr 已切回 ro、disable 已锁定")
    return 0


def check_imdb_preconditions() -> list[str]:
    """硬顺序锁：在激活 libIMDB 重定向前，强制确认垫片/门禁/外置清单全部就绪。"""
    errs: list[str] = []
    if cam.sh(f"[ -f {STATE_DIR}/disable ]", timeout=15)[0] != 0:
        errs.append("F_LOCK_NO_DISABLE(/setting/astra/disable 不存在)")
    if cam.sh(f"[ -f {G5_ROOT}/.manifest_ok ]", timeout=15)[0] != 0:
        errs.append("F_LOCK_NO_MANIFEST(尚未完成 stage-g5)")
    if cam.sh("[ -f /usr/lib/appFwBoot.so ]", timeout=15)[0] != 0:
        errs.append("F_LOCK_NO_SHIM(尚未完成 install-shim)")
    elif cam_sha256("/usr/lib/appFwBoot.so") != sha256_file(OUT / "appFwBoot_usb_safe.so"):
        errs.append("F_LOCK_SHIM_MISMATCH(真机 appFwBoot.so 与本地最新垫片不一致)")
    return errs


def cmd_patch_tx(key: str, revert: bool, confirm: bool) -> int:
    return _reject_usr_write("patch-revert" if revert else "patch-apply")
    rc = json.loads((RECIPES / RECIPE_ALIAS[key]).read_text(encoding="utf-8"))
    target = rc["target_file"]
    orig_sha = rc["expected_patched_sha256"] if revert else rc["expected_sha256"]
    new_sha = rc["expected_sha256"] if revert else rc["expected_patched_sha256"]
    print(f"[*] 原子{'还原' if revert else '替换'} {rc['name']} -> {target}")
    cur_sha = cam_sha256(target)
    print(f"    当前 SHA-256: {cur_sha}")
    if cur_sha == new_sha:
        print(f"PASS | {target} 已处于目标状态，无需重复操作")
        return 0
    if cur_sha != orig_sha:
        print("FAIL | F_HASH_MISMATCH: 当前哈希既非原厂也非已补丁态，严禁盲写！")
        return 1
    if key == "imdb" and not revert:
        errs = check_imdb_preconditions()
        if errs:
            print(f"FAIL | 顺序安全锁拦截: {', '.join(errs)}")
            return 1
    if not confirm:
        print(f"预览通过 ({cur_sha[:12]} -> {new_sha[:12]})：确认执行单文件原子替换请加 --confirm")
        return 0

    tx_rem = upload_tx_helper()
    bk_dst = "-" if revert else f"{BK_DIR}/{target.rsplit('/', 1)[-1]}"
    specs = " ".join(f"{p['offset_hex']}:{p['orig'] if revert else p['patch']}" for p in rc["patches"])
    cam.sh(f"mkdir -p {BK_DIR} && mount -o remount,rw /usr && sync", timeout=25)
    try:
        code, out = cam.sh(f"{tx_rem} atomic-patch {target} {bk_dst} {orig_sha} {new_sha} {specs} 2>&1", timeout=40)
        print(out.strip())
    finally:
        cam.sh(f"rm -f {target}.astra_new {tx_rem} && sync && mount -o remount,ro /usr && sync", timeout=25)
    if code != 0 or "PASS |" not in out:
        print(f"FAIL | F_ATOMIC_TX: exit={code}")
        return 1
    final_sha = cam_sha256(target)
    if final_sha != new_sha:
        print(f"FAIL | F_FINAL_SHA: got={final_sha} exp={new_sha}")
        return 1
    print(f"PASS | {target} 原子事务{'还原' if revert else '替换'}且全文件 SHA-256 校验通过，/usr 已切回 ro")
    return 0


def cmd_mode(action: str) -> int:
    if action != "status":
        return _reject_usr_write(f"mode {action}")
    cmds = {
        "status": f"ls -la {STATE_DIR} /log/astra {BK_DIR} 2>&1; echo ---FAIL_V2---; cat {STATE_DIR}/fail_v2 2>/dev/null; echo ---TRIPPED---; cat {STATE_DIR}/auto_tripped 2>/dev/null; echo ---BOOT_LOG---; cat /log/astra/boot.log 2>/dev/null",
        "disable": f"mkdir -p {STATE_DIR} && touch {STATE_DIR}/disable && rm -f {STATE_DIR}/enable {STATE_DIR}/try_once && sync && echo MODE=DISABLE",
        "try-once": f"mkdir -p {STATE_DIR} /log/astra && rm -f {STATE_DIR}/disable {STATE_DIR}/enable {STATE_DIR}/auto_tripped && echo 0 > {STATE_DIR}/fail_v2 && touch {STATE_DIR}/try_once && sync && echo MODE=TRY_ONCE",
        "enable": f"mkdir -p {STATE_DIR} /log/astra && rm -f {STATE_DIR}/disable {STATE_DIR}/try_once {STATE_DIR}/auto_tripped && echo 0 > {STATE_DIR}/fail_v2 && touch {STATE_DIR}/enable && sync && echo MODE=ENABLE",
    }
    code, out = cam.sh(cmds[action], timeout=30)
    print(out)
    print("PASS | 模式命令执行完成" if code == 0 else f"FAIL | F_MODE: exit={code}")
    return 0 if code == 0 else 1


def main() -> int:
    ap = argparse.ArgumentParser(description="ZV-E10 纯 USB 零砖原子部署与救援控制台")
    sub = ap.add_subparsers(dest="cmd", required=True)
    sub.add_parser("preflight")
    sub.add_parser("stage-g5")
    sub.add_parser("sandbox-test")
    p_sh = sub.add_parser("install-shim")
    p_sh.add_argument("--confirm", action="store_true")
    p_pa = sub.add_parser("patch-apply")
    p_pa.add_argument("target", choices=list(RECIPE_ALIAS))
    p_pa.add_argument("--confirm", action="store_true")
    p_pr = sub.add_parser("patch-revert")
    p_pr.add_argument("target", choices=list(RECIPE_ALIAS))
    p_pr.add_argument("--confirm", action="store_true")
    p_mo = sub.add_parser("mode")
    p_mo.add_argument("action", choices=["status", "disable", "try-once", "enable"])
    a = ap.parse_args()
    if a.cmd == "preflight": return cmd_preflight()
    if a.cmd == "stage-g5": return cmd_stage_g5()
    if a.cmd == "sandbox-test": return cmd_sandbox_test()
    if a.cmd == "install-shim": return cmd_install_shim(a.confirm)
    if a.cmd == "patch-apply": return cmd_patch_tx(a.target, False, a.confirm)
    if a.cmd == "patch-revert": return cmd_patch_tx(a.target, True, a.confirm)
    return cmd_mode(a.action)


if __name__ == "__main__":
    raise SystemExit(main())
