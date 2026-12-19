#!/usr/bin/env python3
"""五代运行库 (/log/astra_g5) 纯 Python 免 Zig BYOF 导入器、跨平台字体合成与只读 /log 部署模块。"""
from __future__ import annotations

import io
import json
import math
import shutil
import struct
import sys
import tarfile
import wave
from pathlib import Path
from elftools.elf.elffile import ELFFile

ROOT = Path(__file__).resolve().parents[2]
for _p in (ROOT / "tools", ROOT / "tools" / "build", ROOT / "tools" / "flash"):
    if str(_p) not in sys.path:
        sys.path.insert(0, str(_p))

import build_cn_font_wicon as font_mod  # noqa: E402
import elf_samehash_rename as ren_mod  # noqa: E402
from usb_safe_io import BK_DIR, G5_LIBS, G5_ROOT, cam, cam_sha256, jit_upload_file  # noqa: E402
from usb_solidify import FALLBACK_ASSETS_DIR, GEN5_BYOF_LOCK, GEN5_STAGED_DIR, PREBUILT_DIR, sha256_file  # noqa: E402

RENAME_PLAN_JSON = ROOT / "manifests" / "rename_plan.json"
RENAME_G5BOOT_JSON = ROOT / "manifests" / "rename_map_g5boot.json"
SYSTEM_FONT_CANDIDATES: tuple[str, ...] = (
    r"C:\Windows\Fonts\Deng.ttf",
    r"C:\Windows\Fonts\Dengl.ttf",
    r"C:\Windows\Fonts\Dengb.ttf",
    "/System/Library/Fonts/Supplemental/Arial Unicode.ttf",
    "/Library/Fonts/Arial Unicode.ttf",
    "/usr/share/fonts/truetype/droid/DroidSansFallbackFull.ttf",
)


def _patch_soname_bytes(blob_in: bytes, new_soname: str) -> bytes:
    blob = bytearray(blob_in)
    elf = ELFFile(io.BytesIO(blob))
    dynstr = elf.get_section_by_name(".dynstr")
    if dynstr is None:
        raise ValueError("ELF 缺少 .dynstr")
    soname_idx = None
    for seg in elf.iter_segments():
        if seg["p_type"] == "PT_DYNAMIC":
            for t in seg.iter_tags():
                if t.entry.d_tag == "DT_SONAME":
                    soname_idx = t.entry.d_val
    if soname_idx is None:
        raise ValueError("ELF 缺少 DT_SONAME")
    old = dynstr.data()[soname_idx:].split(b"\x00", 1)[0]
    new_b = new_soname.encode("ascii")
    if len(new_b) > len(old):
        raise ValueError(f"新 SONAME {new_b!r} 长于原名 {old!r}")
    off = dynstr["sh_offset"] + soname_idx
    blob[off : off + len(old)] = new_b + b"\x00" * (len(old) - len(new_b))
    return bytes(blob)


def find_compatible_base_font(explicit_font: Path | None = None, target_upm: int = 2048) -> Path:
    cands = [explicit_font] if explicit_font else [Path(p) for p in SYSTEM_FONT_CANDIDATES]
    for p in cands:
        if p is None or not p.is_file():
            continue
        raw = p.read_bytes()
        if len(raw) >= 64 and struct.unpack_from(">I", raw, 0)[0] == 0x00010000:
            tabs = font_mod.parse_sfnt(raw)
            if "head" in tabs and "glyf" in tabs and struct.unpack_from(">H", tabs["head"], 18)[0] == target_upm:
                return p
    raise FileNotFoundError(f"未找到 unitsPerEm={target_upm} 的 TrueType 中文字库；请用 --font 指定本地 .ttf 字库")


def synthesize_cc0_shutter_sounds(dst: Path) -> Path:
    """纯数学包络合成零版权 CC0 双脉冲快门音 (24kHz 16-bit Mono PCM RIFF WAV)。"""
    dst.mkdir(parents=True, exist_ok=True)
    sr = 24000
    specs = (
        ("01_suha.wav", 0.14, ((0.002, 1950.0, 140.0, 0.85), (0.046, 2650.0, 175.0, 0.95))),
        ("02_burst.wav", 0.24, ((0.002, 2400.0, 190.0, 0.90), (0.082, 2450.0, 190.0, 0.88), (0.162, 2500.0, 190.0, 0.92))),
    )
    for fn, dur_s, pulses in specs:
        p = dst / fn
        if p.is_file() and p.read_bytes()[:4] == b"RIFF":
            continue
        samples: list[int] = []
        for i in range(int(sr * dur_s)):
            t, val = i / sr, 0.0
            for t0, freq, decay, amp in pulses:
                if t >= t0:
                    dt = t - t0
                    val += amp * math.exp(-decay * dt) * (
                        0.72 * math.sin(2.0 * math.pi * freq * dt) + 0.28 * math.sin(2.0 * math.pi * freq * 1.63 * dt)
                    )
            samples.append(max(-30000, min(30000, int(val * 24000.0))))
        with wave.open(str(p), "wb") as wf:
            wf.setnchannels(1)
            wf.setsampwidth(2)
            wf.setframerate(sr)
            wf.writeframes(struct.pack(f"<{len(samples)}h", *samples))
    return dst


def ensure_open_fallback_sounds(out_dir: Path | None = None) -> Path:
    if out_dir is not None:
        return synthesize_cc0_shutter_sounds(out_dir)
    pay_snd = ROOT / "tools" / "flash" / "camtool" / "payload" / "sounds"
    if all((pay_snd / fn).is_file() for fn in ("01_suha.wav", "02_burst.wav")):
        return pay_snd
    return synthesize_cc0_shutter_sounds(FALLBACK_ASSETS_DIR / "sounds")


def import_gen5_assets(gen5_src_root: Path, out_dir: Path = GEN5_STAGED_DIR, base_font: Path | None = None) -> dict:
    """从用户自备 ZV-1M2 解包目录提取、校验并在纯 Python 下生成全套 /log/astra_g5 部署资产。"""
    if not gen5_src_root.is_dir():
        raise FileNotFoundError(f"找不到 Gen5 解包目录: {gen5_src_root}")
    lock = json.loads(GEN5_BYOF_LOCK.read_text(encoding="utf-8"))
    lib_out, share_out, work_dir = out_dir / "lib", out_dir / "share" / "app", out_dir / "_work"
    for d in (lib_out, share_out, work_dir):
        d.mkdir(parents=True, exist_ok=True)

    raw_found: dict[str, Path] = {}
    for key, spec in lock["raw_libs"].items():
        cand_p = next((gen5_src_root / rel for rel in spec["candidates"] if (gen5_src_root / rel).is_file()), None)
        if cand_p is None:
            raise FileNotFoundError(f"在 {gen5_src_root} 中未找到五代核心库 {key}")
        sz, sha = cand_p.stat().st_size, sha256_file(cand_p)
        if sz != spec["size"] or sha != spec["sha256"]:
            raise ValueError(f"五代库 {key} 指纹不匹配: got={sha[:16]}({sz}B) exp={spec['sha256'][:16]}({spec['size']}B)")
        raw_found[key] = cand_p

    share_src = next((gen5_src_root / c for c in lock["share_app"]["candidates"] if (gen5_src_root / c).is_dir()), None)
    if share_src is None:
        raise FileNotFoundError(f"在 {gen5_src_root} 中未找到 share/app")
    src_files = sorted(f for f in share_src.iterdir() if f.is_file() and f.name != "cn_wIcon.ttf")
    if len(src_files) != lock["share_app"]["expected_file_count"]:
        raise ValueError(f"share/app 文件数异常: got={len(src_files)} exp={lock['share_app']['expected_file_count']}")
    for anc_name, anc_spec in lock["share_app"]["anchors"].items():
        ap = share_src / anc_name
        if not ap.is_file() or ap.stat().st_size != anc_spec["size"] or sha256_file(ap) != anc_spec["sha256"]:
            raise ValueError(f"share/app/{anc_name} 指纹校验失败")
    for f in src_files:
        dst_f = share_out / f.name
        if not dst_f.is_file() or dst_f.stat().st_size != f.stat().st_size:
            shutil.copy2(f, dst_f)

    ob5_tmp, mp5_tmp = work_dir / "libOb5_soname.so", work_dir / "libmp5_soname.so"
    ob5_tmp.write_bytes(_patch_soname_bytes(raw_found["libObj_g5.so"].read_bytes(), "libOb5.so"))
    mp5_tmp.write_bytes(_patch_soname_bytes(raw_found["libmpr_g5.so"].read_bytes(), "libmp5.so"))
    by_file = json.loads(RENAME_PLAN_JSON.read_text(encoding="utf-8"))["by_file"]
    g5boot_map = json.loads(RENAME_G5BOOT_JSON.read_text(encoding="utf-8"))
    try:
        for inp, outp, mp in (
            (ob5_tmp, lib_out / "libOb5.so", by_file["libOb5.so"]),
            (mp5_tmp, lib_out / "libmp5.so", by_file["libmp5.so"]),
            (raw_found["AdjChkConfig.so"], lib_out / "AdjChkConfig.so", by_file["AdjChkConfig.so"]),
            (raw_found["appFw.so"], lib_out / "appFw.so", by_file["appFw.so"]),
            (raw_found["appFwBoot.so"], lib_out / "libappFwBoot_g5.so", g5boot_map),
        ):
            ren_mod.rename(inp, outp, list(mp), mapping=mp)
    finally:
        shutil.rmtree(work_dir, ignore_errors=True)

    shutil.copy2(PREBUILT_DIR / "libObjShim.so", lib_out / "libObjShim.so")
    shutil.copy2(PREBUILT_DIR / "verify_closure_safe", out_dir / "verify_closure_safe")
    for fn, st_spec in lock["staged_libs"].items():
        fp = lib_out / fn
        if fp.stat().st_size != st_spec["size"] or sha256_file(fp) != st_spec["sha256"]:
            raise RuntimeError(f"BYOF 转换产物 {fn} 哈希校验失败")

    chosen_font = find_compatible_base_font(base_font)
    cn_out = out_dir / "cn_wIcon.ttf"
    f_info = font_mod.merge_fonts(chosen_font, share_out / "Sony_DI_Icons.ttf", share_out, cn_out)
    if font_mod.self_check(cn_out, share_out / "Sony_DI_Icons.ttf") != 0:
        raise RuntimeError("cn_wIcon.ttf F01..F05 自检未通过")
    summary = {
        "staged_dir": str(out_dir), "libs_verified": list(lock["staged_libs"]),
        "share_app_files": len(src_files), "base_font_used": str(chosen_font),
        "cn_font_bytes": f_info["size"], "cn_font_sha256": sha256_file(cn_out),
    }
    (out_dir / ".byof_ready.json").write_text(json.dumps(summary, indent=2, ensure_ascii=False) + "\n", encoding="utf-8")
    return summary


def resolve_local_gen5_bundle() -> tuple[Path, Path, Path, Path]:
    if (GEN5_STAGED_DIR / ".byof_ready.json").is_file():
        return GEN5_STAGED_DIR / "lib", GEN5_STAGED_DIR / "share" / "app", GEN5_STAGED_DIR / "cn_wIcon.ttf", GEN5_STAGED_DIR / "verify_closure_safe"
    dev_lib, dev_share = ROOT / "build_out", ROOT / "firmware" / "gen5" / "share" / "app"
    dev_ver = PREBUILT_DIR / "verify_closure_safe" if (PREBUILT_DIR / "verify_closure_safe").is_file() else (dev_lib / "verify_closure_safe")
    if all((dev_lib / fn).is_file() for fn in G5_LIBS) and dev_share.is_dir() and (dev_lib / "cn_wIcon.ttf").is_file():
        return dev_lib, dev_share, dev_lib / "cn_wIcon.ttf", dev_ver
    raise FileNotFoundError("尚未准备 Gen5 运行环境：请先运行 `python astra_usb.py import-gen5 --from <ZV1M2解包目录>`")


def verify_local_gen5_ready() -> tuple[bool, str]:
    try:
        lib_dir, share_dir, cn_p, ver_p = resolve_local_gen5_bundle()
    except FileNotFoundError as exc:
        return False, str(exc)
    lock = json.loads(GEN5_BYOF_LOCK.read_text(encoding="utf-8"))
    for fn, spec in lock["staged_libs"].items():
        p = lib_dir / fn
        if not p.is_file() or p.stat().st_size != spec["size"] or sha256_file(p) != spec["sha256"]:
            return False, f"五代库 {fn} 缺失或哈希不匹配 ({p})"
    s_cnt = sum(1 for f in share_dir.iterdir() if f.is_file() and f.name != "cn_wIcon.ttf")
    if s_cnt != 232 or not cn_p.is_file() or not ver_p.is_file():
        return False, f"share/app({s_cnt}/232) 或 cn_wIcon.ttf / verify_closure_safe 缺失"
    return True, f"{lib_dir.relative_to(ROOT)} (6 libs + 232 share/app + cn_wIcon.ttf OK)"


def stage_gen5_to_camera() -> int:
    lib_dir, share_dir, cn_font, ver_bin = resolve_local_gen5_bundle()
    cam.sh(f"mkdir -p {G5_ROOT}/lib {G5_ROOT}/share/app {BK_DIR}", timeout=20)
    manifest_lines: list[str] = []
    for fn in G5_LIBS:
        lp, rp = lib_dir / fn, f"{G5_ROOT}/lib/{fn}"
        exp = sha256_file(lp)
        if cam.sh(f"[ -f {rp} ]", timeout=15)[0] == 0 and cam_sha256(rp) == exp:
            print(f"  [SKIP] {rp} SHA-256 已一致")
        else:
            print(f"  [PUT] {fn} ({lp.stat().st_size:,} B) -> {rp}", flush=True)
            jit_upload_file(lp, rp)
        manifest_lines.append(f"{fn} {lp.stat().st_size}")

    sc_code, sc_out = cam.sh(f"cd {G5_ROOT}/share/app && ls -1 | grep -v '^cn_wIcon\\.ttf$' | grep -c .", timeout=25)
    share_ready = (
        sc_code == 0 and sc_out.strip().splitlines()[-1].strip() == "232"
        and cam_sha256(f"{G5_ROOT}/share/app/global.xdb") == sha256_file(share_dir / "global.xdb")
        and cam_sha256(f"{G5_ROOT}/share/app/fontlist.dat") == sha256_file(share_dir / "fontlist.dat")
    )
    if share_ready:
        print(f"  [SKIP] {G5_ROOT}/share/app 232 文件与关键清单哈希已一致")
    else:
        FALLBACK_ASSETS_DIR.mkdir(parents=True, exist_ok=True)
        tar_local = FALLBACK_ASSETS_DIR / "_g5_share_app.tar"
        with tarfile.open(tar_local, "w") as tf:
            for f in sorted(share_dir.iterdir()):
                if f.is_file() and f.name != "cn_wIcon.ttf":
                    tf.add(f, arcname=f.name)
        remote_tar = f"{G5_ROOT}/_share_app.tar"
        print(f"  [PUT] share/app (232 文件, {tar_local.stat().st_size:,} B) -> {remote_tar}", flush=True)
        try:
            jit_upload_file(tar_local, remote_tar)
        finally:
            tar_local.unlink(missing_ok=True)
        code, out = cam.sh(f"cd {G5_ROOT}/share/app && tar xf {remote_tar} && rm -f {remote_tar} && sync && ls -1 | grep -v '^cn_wIcon\\.ttf$' | grep -c .", timeout=180)
        if code != 0 or out.strip().splitlines()[-1].strip() != "232":
            print(f"FAIL | F_STAGE_SHARE: code={code} out={out.strip()}")
            return 1

    cn_rp, cn_exp = f"{G5_ROOT}/share/app/cn_wIcon.ttf", sha256_file(cn_font)
    if cam.sh(f"[ -f {cn_rp} ]", timeout=15)[0] == 0 and cam_sha256(cn_rp) == cn_exp:
        print(f"  [SKIP] {cn_rp} SHA-256 已一致")
    else:
        print(f"  [PUT] cn_wIcon.ttf ({cn_font.stat().st_size:,} B) -> {cn_rp}", flush=True)
        jit_upload_file(cn_font, cn_rp)

    jit_upload_file(ver_bin, f"{G5_ROOT}/verify_closure_safe")
    FALLBACK_ASSETS_DIR.mkdir(parents=True, exist_ok=True)
    mf_local = FALLBACK_ASSETS_DIR / "_manifest_ok.tmp"
    mf_local.write_text("\n".join(manifest_lines) + "\n", encoding="utf-8")
    try:
        jit_upload_file(mf_local, f"{G5_ROOT}/.manifest_ok")
    finally:
        mf_local.unlink(missing_ok=True)
    print("PASS | /log/astra_g5 6 库、232 资源、cn_wIcon.ttf、.manifest_ok 清单与验证器部署校验通过")
    return 0
