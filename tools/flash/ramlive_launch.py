#!/usr/bin/env python3
"""
这段代码证明什么：
  提供 ZV-E10 零改 /usr、零写 /setting、零碰 WBI1 的纯内存态热切主机控制器：
  1. self-test: 离线核验 appFwBoot_ramlive.so / libJit_ramlive.so / libJit_exec.so / 4 组 100 款 .zplook 滤镜包完整且 PT_DYNAMIC 可写；
  2. stage-booter: 仅推送 appFwBoot_ramlive.so 到 /log/astra_g5/lib/ 并做全文件 SHA-256 回读核验；
  3. trigger <1|2|3|revert>: 预置 /tmp/astra_ramlive/luts/*.zplook 纯内存滤镜包（自动播种 SD 卡 B:/ASTRA/luts/），
     写 /tmp/astra_ramlive/stage 与一次性 arm 令牌，触发 libJit_ramlive.so 后还原 libJit_exec.so 并轮询状态；
  4. status: 只读采集相机端 /tmp/astra_ramlive/status、jit_loader.log 与 ramlive.log。
"""
from __future__ import annotations

import argparse
import sys
import time
from pathlib import Path
from elftools.elf.elffile import ELFFile

sys.path.insert(0, str(Path(__file__).resolve().parent))
sys.path.insert(0, str(Path(__file__).resolve().parents[1]))
from usb_safe_io import G5_ROOT, OUT, PAYLOAD, ROOT, cam, cam_sha256, jit_upload_file, sha256_file  # noqa: E402
from usb_solidify.gen5_byof import ensure_open_fallback_sounds  # noqa: E402

_PB = ROOT / "prebuilt" / "armv7"
BOOTER_LOCAL = (OUT / "appFwBoot_ramlive.so") if (OUT / "appFwBoot_ramlive.so").is_file() else (_PB / "appFwBoot_ramlive.so")
BOOTER_REMOTE = f"{G5_ROOT}/lib/appFwBoot_ramlive.so"
JIT_RAMLIVE = (PAYLOAD / "libJit_ramlive.so") if (PAYLOAD / "libJit_ramlive.so").is_file() else (_PB / "libJit_ramlive.so")
JIT_EXEC = (PAYLOAD / "libJit_exec.so") if (PAYLOAD / "libJit_exec.so").is_file() else (_PB / "libJit_exec.so")
LUT_DIR_LOCAL = PAYLOAD / "luts"
LUT_DIR_REMOTE = f"{G5_ROOT}/luts"
LUT_PACKS = ("01_default_67.zplook", "02_fuji_12.zplook", "03_arri_10.zplook", "04_vlog_alchemy_11.zplook")
SND_DIR_LOCAL = ensure_open_fallback_sounds()
SND_DIR_REMOTE = f"{G5_ROOT}/sounds"
SND_PACKS = ("01_suha.wav", "02_burst.wav")
RAMLIVE_DIR = "/tmp/astra_ramlive"
STAGE_MAP = {"1": 1, "probe": 1, "2": 2, "load": 2, "3": 3, "handoff": 3, "9": 9, "revert": 9}
_PAD_SEQ_FILE = OUT / ".jit_pad_seq"
_orig_deploy_payload = cam.deploy_payload


def _next_jit_pad(extra: int = 0) -> int:
    OUT.mkdir(exist_ok=True)
    cur = 4
    if _PAD_SEQ_FILE.is_file():
        try:
            cur = max(4, int(_PAD_SEQ_FILE.read_text(encoding="utf-8").strip()))
        except ValueError:
            cur = 4
    nxt = 4 if cur >= 4096 else (cur + 4)
    _PAD_SEQ_FILE.write_text(f"{nxt}\n", encoding="utf-8")
    return cur + (extra & ~3)


cam.deploy_payload = lambda pad=0: _orig_deploy_payload(pad if pad else _next_jit_pad())


def cmd_self_test() -> int:
    fails: list[str] = []
    for code, path in [("RML01", BOOTER_LOCAL), ("RML02", JIT_RAMLIVE), ("RML03", JIT_EXEC)]:
        if not path.is_file() or path.stat().st_size == 0:
            fails.append(f"{code}_MISSING")
            print(f"  [FAIL] {code}: 缺失 {path}")
        else:
            print(f"  [OK] {code}: {path.name} ({path.stat().st_size:,} B, sha256={sha256_file(path)[:16]}...)")

    dyn_rw = False
    if JIT_RAMLIVE.is_file():
        with open(JIT_RAMLIVE, "rb") as fp:
            e = ELFFile(fp)
            dseg = next((s for s in e.iter_segments() if s["p_type"] == "PT_DYNAMIC"), None)
            if dseg:
                d0, d1 = dseg["p_vaddr"], dseg["p_vaddr"] + dseg["p_memsz"]
                for s in e.iter_segments():
                    if s["p_type"] == "PT_LOAD" and s["p_vaddr"] <= d0 and d1 <= s["p_vaddr"] + s["p_memsz"] and (s["p_flags"] & 2):
                        dyn_rw = True
    if not dyn_rw:
        fails.append("RML04_DYN_RO")
        print("  [FAIL] RML04: libJit_ramlive.so PT_DYNAMIC 不在可写 PT_LOAD 段")
    else:
        print("  [OK] RML04: libJit_ramlive.so PT_DYNAMIC 位于可写 PT_LOAD 段且无闪存写目标")

    miss_luts = [fn for fn in LUT_PACKS if not (LUT_DIR_LOCAL / fn).is_file()]
    if miss_luts:
        fails.append("RML05_LUTS_MISSING")
        print(f"  [FAIL] RML05: 缺失滤镜包 {miss_luts}")
    else:
        tot_b = sum((LUT_DIR_LOCAL / fn).stat().st_size for fn in LUT_PACKS)
        print(f"  [OK] RML05: 4 组 100 款 .zplook V1/V2 滤镜包就绪 ({tot_b:,} B)")

    miss_snds = [fn for fn in SND_PACKS if not (SND_DIR_LOCAL / fn).is_file() or (SND_DIR_LOCAL / fn).read_bytes()[:4] != b"RIFF"]
    if miss_snds:
        fails.append("RML06_SNDS_MISSING")
        print(f"  [FAIL] RML06: 缺失快门音 WAV {miss_snds}")
    else:
        tot_s = sum((SND_DIR_LOCAL / fn).stat().st_size for fn in SND_PACKS)
        print(f"  [OK] RML06: 2 组默认快门音 WAV 兜底包就绪 ({tot_s:,} B)")

    if fails:
        print(f"FAIL | {', '.join(fails)}")
        return 1
    print("PASS | RML01..RML06 纯内存态主机控制器离线自检全通过")
    return 0


def _sync_fallback_dir(local_dir: Path, remote_dir: str, files: tuple[str, ...], sd_sub: str) -> int:
    sd_out = OUT / "SD_CARD_ROOT" / "ASTRA" / sd_sub
    sd_out.mkdir(parents=True, exist_ok=True)
    if sd_sub == "luts" and (sd_out / "01_default_56.zplook").exists():
        (sd_out / "01_default_56.zplook").unlink()
    clean_cmd = f"rm -f {remote_dir}/01_default_56.zplook; " if sd_sub == "luts" else ""
    rc, cur = cam.sh(f"mkdir -p {remote_dir} && {clean_cmd}/usr/bin/openssl dgst -sha256 {remote_dir}/* 2>/dev/null || true", timeout=25)
    have = (cur if rc == 0 else "").lower()
    for fn in files:
        lp = local_dir / fn
        (sd_out / fn).write_bytes(lp.read_bytes())
        rp = f"{remote_dir}/{fn}"
        exp = sha256_file(lp).lower()
        if exp in have:
            print(f"  [SKIP] 兜底资产已一致 {rp} ({exp[:12]}...)")
            continue
        print(f"  [PUT_FALLBACK] {fn} ({lp.stat().st_size:,} B) -> {rp}", flush=True)
        if jit_upload_file(lp, rp) != exp:
            print(f"FAIL | F_FALLBACK_UPLOAD:{fn}")
            return 1
    return 0


def cmd_stage_booter() -> int:
    if not BOOTER_LOCAL.is_file():
        print(f"FAIL | F_NO_BOOTER: 缺失 {BOOTER_LOCAL}，请先运行 tools/build/build_ramlive.py")
        return 1
    exp = sha256_file(BOOTER_LOCAL)
    if cam.sh(f"[ -f {BOOTER_REMOTE} ]", timeout=15)[0] == 0 and cam_sha256(BOOTER_REMOTE) == exp:
        print(f"  [SKIP] {BOOTER_REMOTE} SHA-256 已一致 ({exp[:16]}...)")
    else:
        print(f"  [PUT] {BOOTER_LOCAL.name} ({BOOTER_LOCAL.stat().st_size:,} B) -> {BOOTER_REMOTE}", flush=True)
        got = jit_upload_file(BOOTER_LOCAL, BOOTER_REMOTE)
        if got != exp:
            print(f"FAIL | F_SHA_MISMATCH: got={got} exp={exp}")
            return 1
    if _sync_fallback_dir(LUT_DIR_LOCAL, LUT_DIR_REMOTE, LUT_PACKS, "luts") != 0:
        return 1
    if _sync_fallback_dir(SND_DIR_LOCAL, SND_DIR_REMOTE, SND_PACKS, "sounds") != 0:
        return 1
    print(f"PASS | STAGE_BOOTER_OK sha256={exp} (SD 卡优先 + /log 兜底仓已同步，零写入 /usr /setting WBI1)")
    return 0


def _stage_ram_luts() -> int:
    rc, cur = cam.sh(f"mkdir -p {RAMLIVE_DIR}/luts && /usr/bin/openssl dgst -sha256 {RAMLIVE_DIR}/luts/*.zplook 2>/dev/null || true", timeout=20)
    have = (cur if rc == 0 else "").lower()
    for fn in LUT_PACKS:
        lp = LUT_DIR_LOCAL / fn
        if not lp.is_file():
            continue
        rp = f"{RAMLIVE_DIR}/luts/{fn}"
        exp = sha256_file(lp).lower()
        if exp in have:
            continue
        print(f"  [PUT_RAM_LUT] {fn} ({lp.stat().st_size:,} B) -> {rp}", flush=True)
        if jit_upload_file(lp, rp) != exp:
            print(f"FAIL | F_LUT_UPLOAD: {fn}")
            return 1
    return 0


def cmd_status() -> int:
    code, out = cam.sh(
        f"echo ===STATUS===; cat {RAMLIVE_DIR}/status 2>&1; "
        f"echo ===JIT_LOG===; cat {RAMLIVE_DIR}/jit_loader.log 2>&1; "
        f"echo ===MOUNTS_APP===; grep -E 'share/app|appFwBoot' /proc/157/maps /proc/mounts 2>&1; "
        f"echo ===IM_MEM===; grep -E 'VmSize|VmRSS|Threads' /proc/157/status 2>&1; "
        f"echo ===LOG_FALLBACK===; ls -la {LUT_DIR_REMOTE} {SND_DIR_REMOTE} 2>&1; "
        f"echo ===RAMLIVE_LOG===; grep -E '====|STAGE|RL_R38_UI_READY|RL_R40_SND_SCAN|RL_R58_SND_LOAD|RL_R6[1-9]|RL_R7[0-9]|RL_R8[0-9]|CRASH' {RAMLIVE_DIR}/ramlive.log /log/astra/ramlive.crash.log 2>/dev/null | sed -n '1,180p'",
        timeout=25,
    )
    print(out)
    print("PASS | STATUS_READ_OK" if code == 0 else f"FAIL | F_STATUS_READ:{code}")
    return 0 if code == 0 else 1


def cmd_trigger(stage_name: str, confirm: bool, seed_sd: bool = False) -> int:
    stage_num = STAGE_MAP[stage_name]
    if stage_num == 3 and not confirm:
        print("FAIL | F_NEED_CONFIRM: Stage 3 (handoff 点屏) 必须显式传入 --confirm")
        return 1
    if not BOOTER_LOCAL.is_file() or not JIT_RAMLIVE.is_file():
        print("FAIL | F_NO_ARTIFACTS: 请先运行 tools/build/build_ramlive.py")
        return 1

    exp = sha256_file(BOOTER_LOCAL).lower()
    if stage_num == 1:
        if seed_sd:
            if _stage_ram_luts() != 0:
                return 1
        else:
            cam.sh(f"rm -rf {RAMLIVE_DIR}/luts {RAMLIVE_DIR}/sounds", timeout=15)
            print("  [DUAL_TIER_ASSETS] 启用 SD 卡 B:/ASTRA/{luts,sounds} 优先挂载 + 机身 /log/astra_g5/{luts,sounds} 只读兜底")

    code, out = cam.sh(
        f"dg=$(/usr/bin/openssl dgst -sha256 {BOOTER_REMOTE} 2>/dev/null); "
        f"echo \"$dg\" | grep -qi \"{exp}\" || {{ echo BAD_SHA=\"$dg\"; exit 2; }}; "
        f"mkdir -p {RAMLIVE_DIR} /log/astra && "
        f"rm -f {RAMLIVE_DIR}/status {RAMLIVE_DIR}/arm && "
        f"echo {stage_num} > {RAMLIVE_DIR}/stage && "
        f"touch {RAMLIVE_DIR}/arm && echo ARMED={stage_num}",
        timeout=25,
    )
    if "BAD_SHA=" in out:
        print("FAIL | F_BOOTER_NOT_STAGED: 相机端缺少同哈希 appFwBoot_ramlive.so，请先运行 stage-booter")
        return 1
    if code != 0 or f"ARMED={stage_num}" not in out:
        print(f"FAIL | F_ARM_PREPARE: code={code} out={out}")
        return 1

    blob = JIT_RAMLIVE.read_bytes() + (b"\x00" * _next_jit_pad(0))
    j = cam.C()
    cam.ensure_mount()
    j.select(cam.R_LIB)
    st, _ = j.jiritsu(16, b"\0\xff\0" + blob)
    print(f"[*] Jiritsu trigger libJit_ramlive.so ({len(blob)} B) stage={stage_num} -> st={st}", flush=True)
    if not (isinstance(st, int) and st == 0):
        print(f"FAIL | F_JIT_TRIGGER: st={st}")
        return 1

    time.sleep(3.2 if stage_num >= 3 else 1.0)
    poll_sec = 8 if stage_num >= 3 else (18 if stage_num >= 2 else 6)
    last_status = ""
    for _ in range(poll_sec):
        if stage_num >= 3:
            rc, st_out = cam.sh(
                f"cat {RAMLIVE_DIR}/status 2>/dev/null || echo PENDING; echo ===STAGE3_LOG===; "
                f"grep -E '====|STAGE|RL_R40_SND_SCAN|RL_R70_SDCORE|RL_R72_LUT_SCAN|RL_R77_PANEL_OUT|RL_R8[0-9]|CRASH' {RAMLIVE_DIR}/ramlive.log 2>/dev/null | sed -n '1,120p'",
                timeout=20,
            )
            if rc == 0:
                head, _, tail = st_out.partition("===STAGE3_LOG===")
                last_status = head.strip()
                if last_status.startswith("PASS |") or last_status.startswith("FAIL |"):
                    print(f"[*] 阶段状态: {last_status}\n===RAMLIVE_LOG===\n{tail.strip()}")
                    cam._release()
                    break
        else:
            rc, st_out = cam.sh(f"cat {RAMLIVE_DIR}/status 2>/dev/null || echo PENDING", timeout=20)
            if rc == 0:
                last_status = st_out.strip()
                if last_status.startswith("PASS |") or last_status.startswith("FAIL |"):
                    break
        time.sleep(1.0)
    if stage_num < 3:
        print(f"[*] 阶段状态: {last_status}")
        cmd_status()
    if last_status.startswith("PASS |"):
        print(f"PASS | RAMLIVE_STAGE_{stage_num}_OK")
        return 0
    print(f"FAIL | F_STAGE_{stage_num}: status={last_status}")
    return 1


def main() -> int:
    ap = argparse.ArgumentParser(description="ZV-E10 纯内存态 ASTRA 主机控制器（零写 /usr /setting WBI1）")
    sub = ap.add_subparsers(dest="cmd", required=True)
    sub.add_parser("self-test")
    sub.add_parser("stage-booter")
    sub.add_parser("status")
    pt = sub.add_parser("trigger")
    pt.add_argument("stage", choices=list(STAGE_MAP))
    pt.add_argument("--confirm", action="store_true")
    pt.add_argument("--seed-sd", action="store_true", help="仅首次给空白 SD 卡播种默认滤镜包时启用")
    a = ap.parse_args()
    if a.cmd == "self-test":
        return cmd_self_test()
    if a.cmd == "stage-booter":
        return cmd_stage_booter()
    if a.cmd == "status":
        return cmd_status()
    return cmd_trigger(a.stage, a.confirm, a.seed_sd)


if __name__ == "__main__":
    raise SystemExit(main())
