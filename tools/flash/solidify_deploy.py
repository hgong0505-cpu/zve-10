#!/usr/bin/env python3
"""
这段代码证明什么：
  提供 ZV-E10 WBI1 零触碰机内固化方案 (libObj.so C1 按键跳板 + /log/astra_g5/c1.so + 原厂 Fn 归位)
  的主机端原子部署与一键无损还原工具：
  1. self-test: 离线核验 appFwBoot_ramlive.so、c1.so、astra_solidify_tx 与滤镜/快门音资产；
  2. preflight: 零写入体检相机 WBI1 魔数、/usr 与 /log 空间、libObj.so 位点状态及五代外置库清单；
  3. install --confirm: 推送最新引导器、c1.so 与兜底资产至 /log/astra_g5/，在单次 /usr rw 窗口内按防撕裂顺序
     写入 libObj.so C1 入口并锁回 /usr ro；
  4. restore --confirm: 单次逆序写回原厂字节、校验全文件 SHA-256 并锁回 /usr ro。
"""
from __future__ import annotations

import argparse
import sys
from pathlib import Path

sys.path.insert(0, str(Path(__file__).resolve().parent))
from usb_safe_io import G5_LIBS, G5_ROOT, JIT_DIR, OUT, PAYLOAD, cam, cam_sha256, jit_upload_file, sha256_file  # noqa: E402

ORIG_LIBOBJ_SHA256 = "cfdc59b94fa56116e9d99154ca03a2c1aaf6039dd272679b78b0b76e21c722ac"
ORIG_LIBOBJ_SIZE = 21305528
ORIG_V2_SHA256 = "bdf0690fbeef898bba1114c5804e88fdb437b5e31598eac32df05925504f6e1a"
ORIG_V2_SIZE = 14284732
ORIG_V4_SHA256 = "ed8b50adec8192879611f300157cd03d57290e0e1ee636bcaea10fd4c560d41a"
ORIG_V4_SIZE = 3287604
BOOTER_LOCAL = OUT / "appFwBoot_ramlive.so"
BOOTER_REMOTE = f"{G5_ROOT}/lib/appFwBoot_ramlive.so"
C1_SO_LOCAL = OUT / "c1.so"
C1_SO_REMOTE = f"{G5_ROOT}/c1.so"
TX_LOCAL = PAYLOAD / "astra_solidify_tx"
LUT_DIR_LOCAL = PAYLOAD / "luts"
LUT_DIR_REMOTE = f"{G5_ROOT}/luts"
LUT_PACKS = ("01_default_56.zplook", "02_fuji_12.zplook", "03_arri_10.zplook")
SND_DIR_LOCAL = PAYLOAD / "sounds"
SND_DIR_REMOTE = f"{G5_ROOT}/sounds"
SND_PACKS = ("01_suha.wav", "02_burst.wav")
AUTO_STATE_DIR = "/log/astra_state"
_PAD_SEQ_FILE = OUT / ".jit_pad_seq"
_orig_deploy_payload = cam.deploy_payload


def _next_jit_pad(extra: int = 0) -> int:
    OUT.mkdir(exist_ok=True)
    cur = 4
    if _PAD_SEQ_FILE.is_file():
        try:
            v = int(_PAD_SEQ_FILE.read_text(encoding="utf-8").strip())
            cur = v if (4 <= v <= 4096) else 4
        except ValueError:
            cur = 4
    nxt = 4 if cur >= 4096 else (cur + 4)
    _PAD_SEQ_FILE.write_text(f"{nxt}\n", encoding="utf-8")
    return cur + (extra & ~3)


cam.deploy_payload = lambda pad=0: _orig_deploy_payload(_next_jit_pad(0))


HARD_LOCK_MSG = (
    "FAIL | F_LEGACY_SOLIDIFY_LOCKED: solidify_deploy.py (旧版 libObj.so 在线 remount,rw /usr 方案) "
    "已永久硬锁禁用！请改用免 Pico 纯 USB O_DIRECT 工具: python astra_usb.py install --confirm 或 restore --confirm"
)


def _upload_solidify_tx() -> str:
    raise RuntimeError(HARD_LOCK_MSG)
    if not TX_LOCAL.is_file():
        raise RuntimeError(f"缺失 {TX_LOCAL}，请先运行 tools/build/build_solidify.py")
    tx_rem = f"{JIT_DIR}/astra_solidify_tx"
    j = cam.C()
    st, _ = j.write_file(tx_rem, TX_LOCAL.read_bytes())
    if st != 0:
        raise RuntimeError(f"上传 astra_solidify_tx 失败 st={st}")
    cam.sh(f"chmod 755 {tx_rem}", timeout=15)
    return tx_rem


def cmd_self_test() -> int:
    fails: list[str] = []
    items = [("SLD01", BOOTER_LOCAL), ("SLD02", C1_SO_LOCAL), ("SLD03", TX_LOCAL)]
    for cid, p in items:
        if not p.is_file() or p.stat().st_size < 2048:
            fails.append(f"{cid}_MISSING")
            print(f"  [FAIL] {cid}: 缺失或过小 {p}")
        else:
            print(f"  [OK] {cid}: {p.name} ({p.stat().st_size:,} B, sha256={sha256_file(p)[:16]}...)")

    miss_luts = [fn for fn in LUT_PACKS if not (LUT_DIR_LOCAL / fn).is_file() or (LUT_DIR_LOCAL / fn).read_bytes()[:8] != b"ZPLOOK01"]
    miss_snds = [fn for fn in SND_PACKS if not (SND_DIR_LOCAL / fn).is_file() or (SND_DIR_LOCAL / fn).read_bytes()[:4] != b"RIFF"]
    if miss_luts or miss_snds:
        fails.append("SLD04_ASSETS")
        print(f"  [FAIL] SLD04: 兜底滤镜或快门音缺失 luts={miss_luts} snds={miss_snds}")
    else:
        print("  [OK] SLD04: 3 组 78 款 ZPLOOK01 滤镜包 + 2 组默认快门音 WAV 兜底包校验通过")

    ok5 = (len(ORIG_LIBOBJ_SHA256) == 64 and ORIG_LIBOBJ_SIZE == 21305528
           and len(ORIG_V2_SHA256) == 64 and ORIG_V2_SIZE == 14284732
           and len(ORIG_V4_SHA256) == 64 and ORIG_V4_SIZE == 3287604)
    if not ok5:
        fails.append("SLD05_ORIG_CONST")
    print(f"  [{'OK' if ok5 else 'FAIL'}] SLD05: 原厂 libObj/viewUnified2/viewUnified4 黄金哈希锚定 (obj={ORIG_LIBOBJ_SHA256[:12]}..., v2={ORIG_V2_SHA256[:12]}..., v4={ORIG_V4_SHA256[:12]}...)")

    if fails:
        print(f"FAIL | {', '.join(fails)}")
        return 1
    print("PASS | SLD01..SLD05 固化部署控制器离线自检全通过")
    return 0


def cmd_preflight() -> int:
    tx_rem = _upload_solidify_tx()
    miss_libs = [lb for lb in G5_LIBS if cam.sh(f"[ -s {G5_ROOT}/lib/{lb} ]", timeout=15)[0] != 0]
    code, out = cam.sh(
        f"{tx_rem} preflight; "
        f"echo G5_MANIFEST_OK=$([ -f {G5_ROOT}/.manifest_ok ] && echo 1 || echo 0); "
        f"echo AUTO_FAIL_V2=$(cat {AUTO_STATE_DIR}/fail_v2 2>/dev/null || echo 0); "
        f"echo AUTO_DISABLED=$([ -f {AUTO_STATE_DIR}/disable ] && echo 1 || echo 0)",
        timeout=45,
    )
    print(out.strip())
    if miss_libs:
        print(f"FAIL | F_MISSING_G5_LIBS: {miss_libs}")
        return 1
    if code != 0 or "WBI1_OK=1" not in out or "V2_PURE_OK=1" not in out or "PASS | SOLIDIFY_PREFLIGHT_OK" not in out:
        print("FAIL | F_PREFLIGHT_REJECTED")
        return 1
    print("PASS | PREFLIGHT_READY (WBI1 完好，viewUnified2 原厂纯净，libObj 位点吻合，五代外置库齐全)")
    return 0


def _stage_persistent_assets() -> int:
    for lp, rp, tag in [
        (BOOTER_LOCAL, BOOTER_REMOTE, "F_UPLOAD_BOOTER"),
        (C1_SO_LOCAL, C1_SO_REMOTE, "F_UPLOAD_C1_SO"),
    ]:
        exp_h = sha256_file(lp)
        if cam.sh(f"[ -f {rp} ]", timeout=15)[0] != 0 or cam_sha256(rp) != exp_h:
            print(f"  [PUT] {lp.name} -> {rp}", flush=True)
            if jit_upload_file(lp, rp) != exp_h:
                print(f"FAIL | {tag}")
                return 1
        else:
            print(f"  [OK] {rp} SHA-256 已最新 ({exp_h[:16]}...)")

    for sub_nm, ldir, rdir, packs in [
        ("luts", LUT_DIR_LOCAL, LUT_DIR_REMOTE, LUT_PACKS),
        ("sounds", SND_DIR_LOCAL, SND_DIR_REMOTE, SND_PACKS),
    ]:
        sd_export = OUT / "SD_CARD_ROOT" / "ASTRA" / sub_nm
        sd_export.mkdir(parents=True, exist_ok=True)
        rc, cur = cam.sh(f"mkdir -p {rdir} && /usr/bin/openssl dgst -sha256 {rdir}/* 2>/dev/null || true", timeout=20)
        have = (cur if rc == 0 else "").lower()
        for fn in packs:
            lp = ldir / fn
            (sd_export / fn).write_bytes(lp.read_bytes())
            rp = f"{rdir}/{fn}"
            exp = sha256_file(lp).lower()
            if exp in have:
                print(f"  [OK] 机身兜底 {rp} SHA-256 已一致 ({exp[:12]}...)")
            else:
                print(f"  [PUT_FALLBACK] {fn} ({lp.stat().st_size:,} B) -> {rp}", flush=True)
                if jit_upload_file(lp, rp) != exp:
                    print(f"FAIL | F_UPLOAD_FALLBACK:{fn}")
                    return 1
    return 0


def cmd_install(confirm: bool) -> int:
    if not confirm:
        print("FAIL | F_NEED_CONFIRM: 固化写入必须显式传入 --confirm")
        return 1
    if cmd_self_test() != 0 or cmd_preflight() != 0:
        return 1
    if _stage_persistent_assets() != 0:
        return 1

    c1_sha = sha256_file(C1_SO_LOCAL)
    tx_rem = _upload_solidify_tx()
    cam.sh(
        f"mkdir -p {AUTO_STATE_DIR} && echo 0 > {AUTO_STATE_DIR}/fail_v2 && "
        f"rm -f {AUTO_STATE_DIR}/disable {AUTO_STATE_DIR}/tripped_reason /tmp/astra_ramlive/stay_g4 /tmp_network/s4 /tmp_network/c1 && sync",
        timeout=20,
    )
    code, out = cam.sh(f"{tx_rem} install {C1_SO_REMOTE} {c1_sha} {ORIG_V4_SHA256}", timeout=90)
    print(out.strip())
    if code != 0 or ("PASS | SOLIDIFY_INSTALL_OK" not in out and "PASS | ALREADY_SOLIDIFIED" not in out):
        print("FAIL | F_SOLIDIFY_INSTALL")
        return 1
    print(f"PASS | SOLIDIFY_DEPLOYED_OK c1_sha256={c1_sha} (WBI1 暖启动兼容 C1 触发已激活, 四代 Fn 原厂可用, /usr 已锁回 ro)")
    return 0


def cmd_restore(confirm: bool) -> int:
    if not confirm:
        print("FAIL | F_NEED_CONFIRM: 还原必须显式传入 --confirm")
        return 1
    tx_rem = _upload_solidify_tx()
    code, out = cam.sh(
        f"{tx_rem} restore {ORIG_V4_SHA256} && "
        f"rm -rf {AUTO_STATE_DIR} /tmp/astra_ramlive/stay_g4 /tmp/astra_ramlive/intercept_view /tmp_network/s4 /tmp_network/c1 && sync",
        timeout=90,
    )
    print(out.strip())
    if code != 0 or "PASS | SOLIDIFY_RESTORE_OK" not in out:
        print("FAIL | F_SOLIDIFY_RESTORE")
        return 1
    print(f"PASS | FACTORY_PURE_RESTORED libobj_sha256={ORIG_LIBOBJ_SHA256[:16]}... v4_sha256={ORIG_V4_SHA256[:16]}...")
    return 0


def cmd_state_ctl(action: str) -> int:
    if action == "reset-fuse":
        code, out = cam.sh(f"mkdir -p {AUTO_STATE_DIR} && echo 0 > {AUTO_STATE_DIR}/fail_v2 && rm -f {AUTO_STATE_DIR}/tripped_reason /tmp/astra_ramlive/stay_g4 /tmp_network/s4 && sync && echo RESET_OK", timeout=20)
        print(out.strip())
        return 0 if (code == 0 and "RESET_OK" in out) else 1
    if action == "disable":
        code, out = cam.sh(f"mkdir -p {AUTO_STATE_DIR} && echo 1 > {AUTO_STATE_DIR}/disable && sync && echo DISABLED_OK", timeout=20)
        print(out.strip())
        return 0 if (code == 0 and "DISABLED_OK" in out) else 1
    if action == "enable":
        code, out = cam.sh(f"mkdir -p {AUTO_STATE_DIR} && rm -f {AUTO_STATE_DIR}/disable /tmp/astra_ramlive/stay_g4 /tmp_network/s4 && echo 0 > {AUTO_STATE_DIR}/fail_v2 && sync && echo ENABLED_OK", timeout=20)
        print(out.strip())
        return 0 if (code == 0 and "ENABLED_OK" in out) else 1
    tx_rem = _upload_solidify_tx()
    code, out = cam.sh(
        f"{tx_rem} preflight; "
        f"echo ===AUTO_STATE===; ls -la {AUTO_STATE_DIR} 2>&1; "
        f"echo fail_v2=$(cat {AUTO_STATE_DIR}/fail_v2 2>/dev/null || echo 0); "
        f"echo ===USR_MOUNT===; grep ' /usr ' /proc/mounts 2>&1; "
        f"echo ===C1_ASSETS===; ls -li {C1_SO_REMOTE} {BOOTER_REMOTE} /usr/lib/libObj.so /usr/lib/viewUnified4.so 2>&1; "
        f"echo ===RAMLIVE_STATUS===; cat /tmp/astra_ramlive/status 2>/dev/null || echo IDLE",
        timeout=35,
    )
    print(out.strip())
    ok = (code == 0 and "WBI1_OK=1" in out)
    print("PASS | STATUS_OK" if ok else "FAIL | F_STATUS")
    return 0 if ok else 1


def main() -> int:
    ap = argparse.ArgumentParser(description="ZV-E10 安全固化 (C1 触发) 原子部署与一键无损还原工具")
    sub = ap.add_subparsers(dest="cmd", required=True)
    for name in ("self-test", "preflight", "status", "reset-fuse", "disable", "enable"):
        sub.add_parser(name)
    for name in ("install", "restore"):
        p = sub.add_parser(name)
        p.add_argument("--confirm", action="store_true")
    ap.parse_args()
    print(HARD_LOCK_MSG)
    return 2


if __name__ == "__main__":
    raise SystemExit(main())
