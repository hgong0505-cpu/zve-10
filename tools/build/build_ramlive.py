#!/usr/bin/env python3
"""
这段代码证明什么：
  编译 ZV-E10 纯内存态路线全部 3 件产物（ramlive_rss_probe、appFwBoot_ramlive.so、libJit_ramlive.so），
  并在本地完成 M01..M09 全项离线 ABI、可写 PT_DYNAMIC、真机基础库符号绑定、零 /setting 写入、
  跨库指令签名对齐、OpenGate 移除与 R72 新架构符号编入及单文件 <=300 行自检，输出 PASS / FAIL 及失败项编号。
"""
from __future__ import annotations

import hashlib, os, struct, subprocess, sys
from pathlib import Path
from elftools.elf.elffile import ELFFile

ROOT = Path(__file__).resolve().parents[2]
SRC, OUT, PAYLOAD = ROOT / "src", ROOT / "build_out", ROOT / "tools" / "flash" / "camtool" / "payload"
(OUT / ".zig_env" / "appdata" / "zig" / "tmp").mkdir(parents=True, exist_ok=True)
for _k, _sub in (("ZIG_GLOBAL_CACHE_DIR", "g"), ("ZIG_LOCAL_CACHE_DIR", "l"), ("LOCALAPPDATA", "appdata"), ("TEMP", "tmp"), ("TMP", "tmp"), ("TMPDIR", "tmp")):
    _p = OUT / ".zig_env" / _sub
    _p.mkdir(parents=True, exist_ok=True)
    os.environ[_k] = str(_p)
TARGET_EFLAGS = 0x05000002
MAX_GLIBC = (2, 4)
ALLOW_BASE_LIBS = {"libc.so.6", "libpthread.so.0", "libdl.so.2", "librt.so.1"}

checks: list[tuple[str, bool, str]] = []


def rec(cid: str, ok: bool, msg: str) -> None:
    checks.append((cid, ok, msg))
    print(f"  [{'OK' if ok else 'FAIL'}] {cid}: {msg}")


def patch_eflags(path: Path) -> tuple[int, int]:
    raw = bytearray(path.read_bytes())
    old = struct.unpack_from("<I", raw, 36)[0]
    struct.pack_into("<I", raw, 36, TARGET_EFLAGS)
    path.write_bytes(raw)
    return old, TARGET_EFLAGS


def inspect_elf(path: Path) -> dict:
    raw = path.read_bytes()
    eflags = struct.unpack_from("<I", raw, 36)[0]
    with open(path, "rb") as fp:
        e = ELFFile(fp)
        etype = e["e_type"]
        dynsym = e.get_section_by_name(".dynsym")
        gv = e.get_section_by_name(".gnu.version")
        vr = e.get_section_by_name(".gnu.version_r")
        vmap: dict[int, tuple[str, str]] = {}
        vers = set()
        if vr:
            for verneed, auxs in vr.iter_versions():
                for x in auxs:
                    vers.add(x.name)
                    vmap[x["vna_other"]] = (verneed.name, x.name)
        exports, undef, bad_bind = [], [], []
        for idx, s in enumerate(dynsym.iter_symbols()):
            if not s.name:
                continue
            if s["st_shndx"] != "SHN_UNDEF" and s["st_info"]["bind"] == "STB_GLOBAL":
                exports.append(s.name)
            elif s["st_shndx"] == "SHN_UNDEF":
                undef.append(s.name)
                ndx = gv.get_symbol(idx)["ndx"] if gv else 0
                info = vmap.get(ndx & 0x7FFF if isinstance(ndx, int) else -1)
                if not info or info[0] not in ALLOW_BASE_LIBS or info[1] != "GLIBC_2.4":
                    bad_bind.append(f"{path.name}:{s.name}({info})")
        dyn = e.get_section_by_name(".dynamic")
        sonames = [t.soname for t in dyn.iter_tags() if t.entry.d_tag == "DT_SONAME"] if dyn else []
        dtags = {t.entry.d_tag for t in dyn.iter_tags()} if dyn else set()
        dyn_writable = False
        dyn_seg = next((s for s in e.iter_segments() if s["p_type"] == "PT_DYNAMIC"), None)
        if dyn_seg:
            d0, d1 = dyn_seg["p_vaddr"], dyn_seg["p_vaddr"] + dyn_seg["p_memsz"]
            for seg in e.iter_segments():
                if seg["p_type"] == "PT_LOAD":
                    s0, s1 = seg["p_vaddr"], seg["p_vaddr"] + seg["p_memsz"]
                    if s0 <= d0 and d1 <= s1 and (seg["p_flags"] & 2):
                        dyn_writable = True
    bad_ver = [v for v in vers if v.startswith("GLIBC_") and tuple(map(int, v[6:].split(".")[:2])) > MAX_GLIBC]
    return {
        "raw": raw, "size": len(raw), "sha256": hashlib.sha256(raw).hexdigest(),
        "eflags": eflags, "etype": etype, "exports": sorted(exports), "undef": sorted(undef),
        "bad_bind": bad_bind, "sonames": sonames, "dtags": dtags, "bad_ver": bad_ver, "dyn_writable": dyn_writable,
    }


def build_all() -> tuple[Path, Path, Path]:
    OUT.mkdir(exist_ok=True)
    probe_out = OUT / "ramlive_rss_probe"
    boot_out = OUT / "appFwBoot_ramlive.so"
    jit_out = PAYLOAD / "libJit_ramlive.so"
    cmds = [
        (
            probe_out,
            [
                sys.executable, "-m", "ziglang", "cc", "-target", "arm-linux-gnueabi.2.4",
                "-mcpu=cortex_a9", "-mthumb", "-O2", "-s", "-Wall", "-Wextra",
                "-no-pie", "-fno-PIE", "-rdynamic", "-Wl,-z,norelro", "-Wl,-z,max-page-size=0x1000",
                "-o", str(probe_out), str(SRC / "ramlive_rss_probe.c"), "-ldl", "-lpthread",
            ],
        ),
        (
            boot_out,
            [
                sys.executable, "-m", "ziglang", "cc", "-target", "arm-linux-gnueabi.2.4",
                "-mcpu=cortex_a9", "-mthumb", "-shared", "-fPIC", "-O2", "-s",
                "-Wall", "-Wextra", "-Wno-unused-function", "-fvisibility=hidden",
                "-DASTRA_STACK_SIZE=(16u*1024u*1024u)",
                "-DZVE10_RAMLIVE", "-DZVE10_REAL_DEVICE", "-DZVE10_FW_20260605",
                "-Wl,-z,lazy", "-Wl,-z,norelro", "-Wl,-z,max-page-size=0x1000",
                "-Wl,-soname,appFwBoot_ramlive.so",
                "-o", str(boot_out), str(SRC / "appFwBoot_g4host.c"),
            ],
        ),
        (
            jit_out,
            [
                sys.executable, "-m", "ziglang", "cc", "-target", "arm-linux-gnueabi.2.4",
                "-mcpu=cortex_a9", "-mthumb", "-shared", "-fPIC", "-O2", "-s",
                "-Wall", "-Wextra", "-fvisibility=hidden",
                "-Wl,-z,lazy", "-Wl,-z,norelro", "-Wl,-z,max-page-size=0x1000",
                "-o", str(jit_out), str(SRC / "jit_ramlive_loader.c"), "-ldl",
            ],
        ),
    ]
    for out_p, cmd in cmds:
        print("[*]", " ".join(cmd))
        subprocess.run(cmd, check=True)
        old, new = patch_eflags(out_p)
        sha = hashlib.sha256(out_p.read_bytes()).hexdigest()
        print(f"[+] {out_p.name:24s} {out_p.stat().st_size:8d} B  e_flags=0x{old:08x}->0x{new:08x}  sha256={sha}")
    return probe_out, boot_out, jit_out


def verify_all(probe_out: Path, boot_out: Path, jit_out: Path) -> int:
    print("\n=== ZV-E10 纯内存态产物离线校验 (M01..M09) ===")
    ib, ij, ip = inspect_elf(boot_out), inspect_elf(jit_out), inspect_elf(probe_out)

    bad_iso = [u for u in ib["undef"] if "__isoc99" in u]
    ok1 = (
        ib["eflags"] == TARGET_EFLAGS and not ib["bad_ver"] and not bad_iso
        and ib["exports"] == ["astra_ramlive_trigger"] and ib["sonames"] == ["appFwBoot_ramlive.so"]
        and "sigaltstack" in ib["undef"]
    )
    rec("M01", ok1, f"appFwBoot_ramlive.so ({ib['size']} B) 单导出={ib['exports']} SONAME={ib['sonames']} bad_ver={ib['bad_ver']}")

    has_init = ("DT_INIT_ARRAY" in ij["dtags"]) or ("DT_INIT" in ij["dtags"])
    ok2 = ij["eflags"] == TARGET_EFLAGS and not ij["bad_ver"] and ij["dyn_writable"] and not ij["sonames"] and has_init and ij["size"] < 16384
    rec("M02", ok2, f"libJit_ramlive.so ({ij['size']} B) PT_DYNAMIC可写={ij['dyn_writable']} 无SONAME={not ij['sonames']} ctor={has_init}")

    ok3 = ip["etype"] == "ET_EXEC" and ip["eflags"] == TARGET_EFLAGS and not ip["bad_ver"]
    rec("M03", ok3, f"ramlive_rss_probe ({ip['size']} B) type={ip['etype']} bad_ver={ip['bad_ver']}")

    bad_bind = ib["bad_bind"] + ip["bad_bind"] + ij["bad_bind"]
    tot_undef = len(ib["undef"]) + len(ip["undef"]) + len(ij["undef"])
    rec("M04", not bad_bind, f"3 件纯内存态产物 {tot_undef} 个外部符号 100% 绑定真机基础库 GLIBC_2.4 (违规={bad_bind})")

    ro_allow = {b"/setting/astra_boot", b"/setting/mode/astra_boot"}
    bad_str: list[str] = []
    for tag, blob in [("boot", ib["raw"]), ("jit", ij["raw"])]:
        pos = 0
        while True:
            p = blob.find(b"/setting", pos)
            if p < 0:
                break
            end = blob.find(b"\x00", p)
            tok = blob[p:end if end > p else p + 64]
            if tok not in ro_allow:
                bad_str.append(f"{tag}:{tok.decode('utf-8', 'replace')}")
            pos = p + 8
        if b"ASTRA_FUSE_TRIP" in blob:
            bad_str.append(f"{tag}:ASTRA_FUSE_TRIP")
    rec("M05", not bad_str, f"appFwBoot_ramlive.so 与 libJit_ramlive.so 零 /setting 写入路径 (违规={bad_str})")

    mwf_raw, obj_raw, mpr_raw = ((ROOT / "firmware" / "gen4" / "lib" / f).read_bytes() for f in ("libMWF.so", "libObj.so", "libmpr.so"))
    ob5_raw, mp5_raw, af_raw = ((ROOT / "firmware" / "gen5" / "lib" / f).read_bytes() for f in ("libOb5.so", "libmp5.so", "appFw.so"))
    ops_src, ho_src, vdf_src = ((SRC / f).read_text(encoding="utf-8") for f in ("astra_ramlive_ops.h", "astra_ramlive_handoff.h", "astra_ramlive_vdf_obs.h"))
    rsrc_src, r17_src, r20_src = ((SRC / f).read_text(encoding="utf-8") for f in ("astra_ramlive_mwf_rsrc.h", "astra_ramlive_r17_obs.h", "astra_ramlive_r20.h"))
    r22_src, wait_src, r24rm_src, r25_src = ((SRC / f).read_text(encoding="utf-8") for f in ("astra_ramlive_r22_vdf.h", "astra_ramlive_wait.h", "astra_ramlive_r24_g4rm.h", "astra_ramlive_r25_avbbc.h"))
    r77_src, r78_src, r79_src = ((SRC / f).read_text(encoding="utf-8") for f in ("astra_ramlive_r77_pwrsave.h", "astra_ramlive_r78_shutter.h", "astra_ramlive_r79_wake_orient.h"))
    sig_specs = [
        ("mwf", mwf_raw, 0x2D2A8, 8, "0ced0646a0b11949", ops_src, "0x0cu, 0xedu, 0x06u, 0x46u, 0xa0u, 0xb1u, 0x19u, 0x49u"),
        ("ux", obj_raw, 0x6272B2, 8, "80b500afe3f602e0", ho_src, "0x80u, 0xb5u, 0x00u, 0xafu, 0xe3u, 0xf6u, 0x02u, 0xe0u"),
        ("vdf", obj_raw, 0x7008D4, 8, "2379b3b1f9f750f8", ho_src, "0x23u, 0x79u, 0xb3u, 0xb1u, 0xf9u, 0xf7u, 0x50u, 0xf8u"),
        ("cam_snd", obj_raw, 0xB74078, 8, "2de9f04188b002af", ho_src, "0x2du, 0xe9u, 0xf0u, 0x41u, 0x88u, 0xb0u, 0x02u, 0xafu"),
        ("cam_rcv", obj_raw, 0xABFDA0, 8, "2de9f04188b00546", ho_src, "0x2du, 0xe9u, 0xf0u, 0x41u, 0x88u, 0xb0u, 0x05u, 0x46u"),
        ("upd", ob5_raw, 0x122A4A, 12, "2de9f04700f1080800af0446", vdf_src, "0x2du, 0xe9u, 0xf0u, 0x47u, 0x00u, 0xf1u, 0x08u, 0x08u, 0x00u, 0xafu, 0x04u, 0x46u"),
        ("mute", ob5_raw, 0x122820, 8, "f0b583b000f10805", vdf_src, "0xf0u, 0xb5u, 0x83u, 0xb0u, 0x00u, 0xf1u, 0x08u, 0x05u"),
        ("sel", ob5_raw, 0x11E550, 8, "2de9f04f89b00c46", vdf_src, "0x2du, 0xe9u, 0xf0u, 0x4fu, 0x89u, 0xb0u, 0x0cu, 0x46u"),
        ("rev", af_raw, 0x2B27400, 8, "2de9f04387b00446", vdf_src, "0x2du, 0xe9u, 0xf0u, 0x43u, 0x87u, 0xb0u, 0x04u, 0x46u"),
        ("cmd", af_raw, 0x2B516A4, 8, "2de9f0478eb000af", vdf_src, "0x2du, 0xe9u, 0xf0u, 0x47u, 0x8eu, 0xb0u, 0x00u, 0xafu"),
        ("see", af_raw, 0x2AE8EB4, 8, "90b589b000af0446", rsrc_src, "0x90u, 0xb5u, 0x89u, 0xb0u, 0x00u, 0xafu, 0x04u, 0x46u"),
        ("mtr", af_raw, 0x2A967C4, 8, "2de9f043ebb004af", rsrc_src, "0x2du, 0xe9u, 0xf0u, 0x43u, 0xebu, 0xb0u, 0x04u, 0xafu"),
        ("img_i", af_raw, 0x2B4CB84, 8, "2de9f04182b000af", rsrc_src, "0x2du, 0xe9u, 0xf0u, 0x41u, 0x82u, 0xb0u, 0x00u, 0xafu"),
        ("img_e", af_raw, 0x2B5E9C8, 8, "2de9f04f9fb000af", rsrc_src, "0x2du, 0xe9u, 0xf0u, 0x4fu, 0x9fu, 0xb0u, 0x00u, 0xafu"),
        ("priv", af_raw, 0x1F154B4, 8, "064b054a7b4480b5", r17_src, "0x06u, 0x4bu, 0x05u, 0x4au, 0x7bu, 0x44u, 0x80u, 0xb5u"),
        ("eres", af_raw, 0x28BA2A8, 8, "2de9f04184b000af", r17_src, "0x2du, 0xe9u, 0xf0u, 0x41u, 0x84u, 0xb0u, 0x00u, 0xafu"),
        ("dial", af_raw, 0x112A438, 8, "2de9f043a1b000af", r17_src, "0x2du, 0xe9u, 0xf0u, 0x43u, 0xa1u, 0xb0u, 0x00u, 0xafu"),
        ("dmm0", af_raw, 0x2B74234, 8, "98b50c4600af0021", wait_src, "0x98u, 0xb5u, 0x0cu, 0x46u, 0x00u, 0xafu, 0x00u, 0x21u"),
        ("liro_rx", af_raw, 0x2B4E658, 8, "2de9f047cab00446", r20_src, "0x2du, 0xe9u, 0xf0u, 0x47u, 0xcau, 0xb0u, 0x04u, 0x46u"),
        ("yuv_m", af_raw, 0x2B2CAE0, 8, "f0b58bb0064600af", r22_src, "0xf0u, 0xb5u, 0x8bu, 0xb0u, 0x06u, 0x46u, 0x00u, 0xafu"),
        ("vdf_p", af_raw, 0x2B2C68C, 8, "2de9f043a9b00446", r22_src, "0x2du, 0xe9u, 0xf0u, 0x43u, 0xa9u, 0xb0u, 0x04u, 0x46u"),
        ("vdf_u", af_raw, 0x2B3A0AC, 8, "2de9f043c9b002af", r22_src, "0x2du, 0xe9u, 0xf0u, 0x43u, 0xc9u, 0xb0u, 0x02u, 0xafu"),
        ("mp5_d", mp5_raw, 0x10C26E, 14, "4ff4cc60711801224b462bf17ff9", (SRC / "astra_ramlive_r24_mp5.h").read_text(encoding="utf-8"), "0x4fu, 0xf4u, 0xccu, 0x60u, 0x71u, 0x18u, 0x01u, 0x22u"),
        ("g4_sub", obj_raw, 0x774130, 8, "2de9f04100af0546", r24rm_src, "0x2du, 0xe9u, 0xf0u, 0x41u, 0x00u, 0xafu, 0x05u, 0x46u"),
        ("g4_enq", obj_raw, 0x775D10, 8, "2de9f04f8fb000af", r24rm_src, "0x2du, 0xe9u, 0xf0u, 0x4fu, 0x8fu, 0xb0u, 0x00u, 0xafu"),
        ("g4_lk",  obj_raw, 0x775670, 8, "f0b583b0134c144d", r24rm_src, "0xf0u, 0xb5u, 0x83u, 0xb0u, 0x13u, 0x4cu, 0x14u, 0x4du"),
        ("g4_ulk", obj_raw, 0x7756E0, 8, "90b583b000af07f1", r24rm_src, "0x90u, 0xb5u, 0x83u, 0xb0u, 0x00u, 0xafu, 0x07u, 0xf1u"),
        ("mpr_cb", mpr_raw, 0x372D9C, 8, "b0b5044600afc069", r25_src, "0xb0u, 0xb5u, 0x04u, 0x46u, 0x00u, 0xafu, 0xc0u, 0x69u"),
        ("mp5_cb", mp5_raw, 0x215A3C, 8, "f0b58db0044600af", r25_src, "0xf0u, 0xb5u, 0x8du, 0xb0u, 0x04u, 0x46u, 0x00u, 0xafu"),
        ("mp5_tx", mp5_raw, 0x21367C, 8, "2de9f0418eb000af", r25_src, "0x2du, 0xe9u, 0xf0u, 0x41u, 0x8eu, 0xb0u, 0x00u, 0xafu"),
        ("mp5_sw", mp5_raw, 0x0C07FC, 8, "b1f1ff3ff0b583b0", r25_src, "0xb1u, 0xf1u, 0xffu, 0x3fu, 0xf0u, 0xb5u, 0x83u, 0xb0u"),
        ("bf_g", af_raw, 0x2B1E4BC, 8, "b0b5054600af0c46", (SRC / "astra_ramlive_r29_boot.h").read_text(encoding="utf-8"), "0xb0u, 0xb5u, 0x05u, 0x46u, 0x00u, 0xafu, 0x0cu, 0x46u"),
        ("snd_i", af_raw, 0x2B2CA58, 8, "b0b58cb002af0546", (SRC / "astra_ramlive_r40_snd.h").read_text(encoding="utf-8"), "0xb0u,0xb5u,0x8cu,0xb0u,0x02u,0xafu,0x05u,0x46u"),
        ("snd_stp", af_raw, 0x2B28734, 8, "b0b588b0054602af", (SRC / "astra_ramlive_r40_snd.h").read_text(encoding="utf-8"), "0xb0u,0xb5u,0x88u,0xb0u,0x05u,0x46u,0x02u,0xafu"),
        ("snd_c", af_raw, 0x288AEF8, 8, "2de9f043dbb000af", (SRC / "astra_ramlive_r40_snd.h").read_text(encoding="utf-8"), "0x2du,0xe9u,0xf0u,0x43u,0xdbu,0xb0u,0x00u,0xafu"),
        ("r75_enq1", af_raw, 0x54EBDA, 8, "f9f71efd1cb14846", (SRC / "astra_ramlive_r75_touch_snd.h").read_text(encoding="utf-8"), "0xf9u,0xf7u,0x1eu,0xfdu,0x1cu,0xb1u,0x48u,0x46u"),
        ("r75_sup", af_raw, 0x54F848, 12, "35d1002833d14046fff756fa", (SRC / "astra_ramlive_r75_touch_snd.h").read_text(encoding="utf-8"), "0x35u,0xd1u,0x00u,0x28u,0x33u,0xd1u,0x40u,0x46u,0xffu,0xf7u,0x56u,0xfau"),
        ("r75_mi", af_raw, 0x77A3A4, 10, "94f8f853002d40f0ec80", (SRC / "astra_ramlive_r75_touch_snd.h").read_text(encoding="utf-8"), "0x94u,0xf8u,0xf8u,0x53u,0x00u,0x2du,0x40u,0xf0u,0xecu,0x80u"),
        ("rm_a", af_raw, 0x2B1DA70, 8, "b0b5054600af0c46", (SRC / "astra_ramlive_r67_sm_qr.h").read_text(encoding="utf-8"), "0xb0u, 0xb5u, 0x05u, 0x46u, 0x00u, 0xafu, 0x0cu, 0x46u"),
        ("g4_rem_rel", obj_raw, 0x3A1D2C, 8, "b0b586b0044602af", (SRC / "astra_ramlive_r73_remocon.h").read_text(encoding="utf-8"), "0xb0u, 0xb5u, 0x86u, 0xb0u, 0x04u, 0x46u, 0x02u, 0xafu"),
        ("minss_cfm", af_raw, 0x13DB3B4, 8, "2de9f04385b000af", (SRC / "astra_ramlive_r74_minss.h").read_text(encoding="utf-8"), "0x2du, 0xe9u, 0xf0u, 0x43u, 0x85u, 0xb0u, 0x00u, 0xafu"),
        ("minss_sub", af_raw, 0x13DB504, 8, "2de9f04385b000af", (SRC / "astra_ramlive_r74_minss.h").read_text(encoding="utf-8"), "0x2du, 0xe9u, 0xf0u, 0x43u, 0x85u, 0xb0u, 0x00u, 0xafu"),
        ("r76_dt", af_raw, 0x2CEBA50, 4, "02000000", (SRC / "astra_ramlive_r76_dial.h").read_text(encoding="utf-8"), "0x02u,0x00u,0x00u,0x00u"),
        ("r76_md", af_raw, 0x11DA2BC, 4, "73f7fad6", (SRC / "astra_ramlive_r76_dial.h").read_text(encoding="utf-8"), "0x73u,0xf7u,0xfau,0xd6u"),
        ("r76_m1", af_raw, 0x1840970, 4, "cef070ef", (SRC / "astra_ramlive_r76_dial.h").read_text(encoding="utf-8"), "0xceu,0xf0u,0x70u,0xefu"),
        ("r76_m2", af_raw, 0x1842F30, 4, "ccf090ec", (SRC / "astra_ramlive_r76_dial.h").read_text(encoding="utf-8"), "0xccu,0xf0u,0x90u,0xecu"),
        ("r76_w1", af_raw, 0x07A82DC, 4, "a5f530ff", (SRC / "astra_ramlive_r76_dial.h").read_text(encoding="utf-8"), "0xa5u,0xf5u,0x30u,0xffu"),
        ("r76_w2", af_raw, 0x07A8332, 4, "a5f505ff", (SRC / "astra_ramlive_r76_dial.h").read_text(encoding="utf-8"), "0xa5u,0xf5u,0x05u,0xffu"),
        ("r76_wl", af_raw, 0x07A9F1E, 4, "a4f50ff9", (SRC / "astra_ramlive_r76_dial.h").read_text(encoding="utf-8"), "0xa4u,0xf5u,0x0fu,0xf9u"),
        ("r76_tb", af_raw, 0x1958984, 4, "012b03d1", (SRC / "astra_ramlive_r76_dial.h").read_text(encoding="utf-8"), "0x01u,0x2bu,0x03u,0xd1u"),
        ("r76_tp_sw", ob5_raw, 0x2007A4, 8, "b0b584b0174b0c46", (SRC / "appFwBoot_g4host.c").read_text(encoding="utf-8"), "0xb0u, 0xb5u, 0x84u, 0xb0u, 0x17u, 0x4bu, 0x0cu, 0x46u"),
        ("r77_g4_ps", obj_raw, 0xE2A0DC, 8, "214b90b583b0214a", r77_src, "0x21u, 0x4bu, 0x90u, 0xb5u, 0x83u, 0xb0u, 0x21u, 0x4au"),
        ("r77_ob5_cv", ob5_raw, 0x11FFF0, 8, "014600f1200080b5", r77_src, "0x01u, 0x46u, 0x00u, 0xf1u, 0x20u, 0x00u, 0x80u, 0xb5u"),
        ("r77_g5_ps", af_raw, 0x2BBC9D8, 8, "2de9f04f83b00446", r77_src, "0x2du, 0xe9u, 0xf0u, 0x4fu, 0x83u, 0xb0u, 0x04u, 0x46u"),
        ("r77_g5_po", af_raw, 0x2B2CBF0, 8, "b0b586b0054600af", r77_src, "0xb0u, 0xb5u, 0x86u, 0xb0u, 0x05u, 0x46u, 0x00u, 0xafu"),
        ("r78_2053", af_raw, 0x2B3FF74, 8, "2de9f0478246037a", r78_src, "0x2du, 0xe9u, 0xf0u, 0x47u, 0x82u, 0x46u, 0x03u, 0x7au"),
        ("r79_roll", af_raw, 0x2B3BD44, 8, "b0b582b000af0123", r79_src, "0xb0u, 0xb5u, 0x82u, 0xb0u, 0x00u, 0xafu, 0x01u, 0x23u"),
        ("r79_gest", ob5_raw, 0x0208790, 8, "2de9f0478eb004af", r79_src, "0x2du, 0xe9u, 0xf0u, 0x47u, 0x8eu, 0xb0u, 0x04u, 0xafu"),
        ("r83_aelk", af_raw, 0x2B53848, 8, "f0b587b004460925", (SRC / "astra_ramlive_r83_assist.h").read_text(encoding="utf-8"), "0xf0u, 0xb5u, 0x87u, 0xb0u, 0x04u, 0x46u, 0x09u, 0x25u"),
        ("r83_awbl", af_raw, 0x2B538A0, 8, "f0b587b004460925", (SRC / "astra_ramlive_r83_assist.h").read_text(encoding="utf-8"), "0xf0u, 0xb5u, 0x87u, 0xb0u, 0x04u, 0x46u, 0x09u, 0x25u"),
    ]
    bad_sig = [k for k, blob, off, n, hx, src, cpat in sig_specs if blob[off:off + n].hex() != hx or cpat not in src]
    rec("M06", not bad_sig, f"{len(sig_specs)} 组跨库/VDF/EE/R72 签名全一致 (异常={bad_sig})")
    need_b = [b"STAGE1_PROBE_OK", b"STAGE2_LOAD_OK", b"STAGE3_ENTERING_MAIN", b"STAGE9_REVERT_OK", b"RAMLIVE_MWF_PATCH", b"RAMLIVE_MS_BIND", b"RAMLIVE_LIBOBJ_RO", b"RAMLIVE_HANDOFF",
              b"RL_R24_MP5_INIT", b"RL_R25_AVBBC_INIT", b"RL_R27_BACKUP_INIT", b"RL_R28_MOVIEREC_INIT", b"RL_R29_BOOT_INIT", b"RL_R61_WIRELESS_INIT", b"RL_R62_NET_MENU_INIT", b"RL_R64_MYMENU_INIT",
              b"RL_R65_SM_REMOTE_INIT", b"RL_R70_SDCORE_INIT", b"RL_R72_START_REMOCON", b"RL_R72_NS_MAC", b"RL_R72_LUT_SCAN", b"RL_R72_HIRES_HW", b"RL_R72_MP5_VPC_CLAMP", b"RL_R40_CAL_APPLY",
              b"RL_R73_G4_OBJREMOTE_REL", b"RL_R73_REG_SYNC_CB", b"RL_R74_MINSS_INIT", b"RL_R75_TOUCH_SND_INIT", b"RL_R75_SND_INLINE", b"RL_R76_HW_MENU_INIT", b"RL_R76_DIAL_PATCH", b"RL_R76_ASSIGN_TBL",
              b"RL_R76_TP_SW_LOCK", b"RL_R76_TP_HEAL", b"RL_R77_PWRSAVE_INIT", b"RL_R77_G4_UPM_QUIESCE", b"RL_R77_VDF_PORT_HEAL", b"RL_R77_VDF_COND_HEAL", b"RL_R78_SHUTTER_INIT", b"RL_R78_SHT_HW",
              b"RL_R79_WAKE_ORIENT_INIT", b"RL_R79_SHUTTER_WAKE", b"RL_R79_ORIENT_RESYNC", b"RL_R73_G4_UPM_REL", b"RL_UPM_OFF_CMD_CB", b"RL_R27_MPR_POWEROFF", b"RL_H22_PREFS_INIT", b"RL_R80_AWB_PATCH", b"RL_R80_RAW_PATCH", b"RL_R82_FC_CFG", b"RL_R83_ASSIST_INIT", b"RL_R83_RECLOCK_ENGAGE"]
    miss_b, og_left = [x.decode() for x in need_b if x not in ib["raw"]], [x.decode() for x in (b"video_opengate", b"RL_R38_VOG") if x in ib["raw"]]
    ok_j = b"/tmp/astra_ramlive/arm" in ij["raw"] and b"astra_ramlive_trigger" in ij["raw"]
    rec("M07", (not miss_b) and (not og_left) and ok_j, f"R72/R80..R83 滤镜/超采/AWB/RAW/监看/伪色/锁定编入且 OpenGate 已移除 (缺={miss_b}, og残留={og_left}, jit={ok_j})")
    tracked = [
        SRC / "ramlive_rss_probe.c", SRC / "astra_ramlive_ops.h", SRC / "astra_ramlive_dmm.h", SRC / "astra_ramlive_dmm_units.h", SRC / "astra_ramlive_handoff.h", SRC / "astra_ramlive_trace.h",
        SRC / "astra_ramlive_wait.h", SRC / "astra_ramlive_vdf_obs.h", SRC / "astra_ramlive_mwf_rsrc.h", SRC / "astra_ramlive_r17_obs.h", SRC / "astra_ramlive_r20.h", SRC / "astra_ramlive_r21_tx.h",
        SRC / "astra_ramlive_r22_vdf.h", SRC / "astra_ramlive_r24_mp5.h", SRC / "astra_ramlive_r24_g4rm.h", SRC / "astra_ramlive_r25_avbbc.h", SRC / "astra_ramlive_r26_stillrec.h", SRC / "astra_ramlive_h22_prefs.h", SRC / "astra_ramlive_r27_backup.h",
        SRC / "astra_ramlive_r28_movierec.h", SRC / "astra_ramlive_r29_boot.h", SRC / "astra_ramlive_autostart.h", SRC / "astra_ramlive_ctrl.h", SRC / "astra_ramlive_r32_fsys.h", SRC / "astra_ramlive_r35.h",
        SRC / "astra_ramlive_r36_batt.h", SRC / "astra_ramlive_r37_ui60.h", SRC / "astra_ramlive_r37_video.h", SRC / "astra_ramlive_r72_hires_tbl.h", SRC / "astra_ramlive_r38_og.h", SRC / "astra_ramlive_r38_font.h",
        SRC / "astra_ramlive_r38_canvas.h", SRC / "astra_ramlive_r38_ui.h", SRC / "astra_ramlive_r40_cal.h", SRC / "astra_ramlive_r40_snd_data.h", SRC / "astra_ramlive_r43_sdwav.h", SRC / "astra_ramlive_r40_snd.h",
        SRC / "astra_ramlive_r44_pb_sht.h", SRC / "astra_ramlive_r54_menu_render.h", SRC / "astra_ramlive_r60_wifi5g.h", SRC / "astra_ramlive_r60_ble_app.h", SRC / "astra_ramlive_r73_remocon.h", SRC / "astra_ramlive_r74_minss.h",
        SRC / "astra_ramlive_r75_touch_snd.h", SRC / "astra_ramlive_r76_dial.h", SRC / "astra_ramlive_r76_hw_menu.h", SRC / "astra_ramlive_r77_pwrsave.h", SRC / "astra_ramlive_r78_shutter.h", SRC / "astra_ramlive_r79_wake_orient.h",
        SRC / "astra_ramlive_r80_avcam_patch.h", SRC / "astra_ramlive_r82_monitor.h", SRC / "astra_ramlive_r83_assist.h", SRC / "astra_ramlive_r61_wireless.h", SRC / "astra_ramlive_r62_net_menu.h", SRC / "astra_ramlive_r64_mymenu_str.h",
        SRC / "astra_ramlive_r64_mymenu.h", SRC / "astra_ramlive_r65_sm_remote.h", SRC / "astra_ramlive_r67_sm_qr.h", SRC / "astra_ramlive_r70_seed.h", SRC / "astra_ramlive_r70_sdcore.h", SRC / "astra_ramlive_r72_lut_blob.h",
        SRC / "astra_ramlive_r72_lut_code.h", SRC / "astra_ramlive_r72_lut_dec.h", SRC / "astra_ramlive_r72_lut_hw.h", SRC / "astra_ramlive_r72_lut.h", SRC / "g4host_bridge_wifi.h", SRC / "jit_ramlive_loader.c",
        Path(__file__), ROOT / "tools" / "build" / "gen_sd_lut_packs.py", ROOT / "tools" / "build" / "gen_default_sounds.py", ROOT / "tools" / "flash" / "ramlive_launch.py",
    ]
    over = [f"{p.name}({len(p.read_text(encoding='utf-8').splitlines())})" for p in tracked if p.is_file() and len(p.read_text(encoding='utf-8').splitlines()) > 300]
    missing_f = [p.name for p in tracked if not p.is_file()]
    rec("M08", (not over) and (not missing_f), f"全部 {len(tracked)} 个纯内存态模块 <= 300 行 (超限={over}, 缺失={missing_f})")

    r_self = subprocess.run([sys.executable, str(ROOT / "tools" / "flash" / "ramlive_launch.py"), "self-test"], capture_output=True, text=True, encoding="utf-8", errors="replace")
    ok9 = r_self.returncode == 0 and "PASS |" in r_self.stdout
    rec("M09", ok9, f"ramlive_launch.py self-test 离线自检通过 (rc={r_self.returncode})")

    failed = [cid for cid, ok, _ in checks if not ok]
    print()
    if failed:
        print(f"FAIL | 共 {len(checks)} 项校验，失败 {len(failed)} 项: {', '.join(failed)}")
        return 1
    print(f"PASS | 共 {len(checks)} 项纯内存态构建与离线校验全部通过 (M01..M{len(checks):02d})")
    return 0


def main() -> int:
    probe_out, boot_out, jit_out = build_all()
    return verify_all(probe_out, boot_out, jit_out)


if __name__ == "__main__":
    raise SystemExit(main())
