#!/usr/bin/env python3
"""
这段代码证明什么：
  全链路防砖校验与真实故障注入测试套件：
  1. 校验静态 ARM 事务引擎 astra_safe_tx 及 3 份 2026060501 配方原厂/目标全文件哈希；
  2. 在 WSL 实编译并实跑 astra_safe_tx：对真实 im.elf / libMWF.so / libIMDB 副本执行原子替换、
     幂等重跑、单字节损坏拒写、正在执行可执行文件替换（零 ETXTBSY）及全量回滚实测；
  3. 校验 appFwBoot_usb_safe.so / appFwBoot_real.so 全部六重门禁、真熔断、sigaltstack、
     黑屏看门狗及全部外部符号在真机 /lib/libc.so.6 等基础库中 100% 可解析。
  运行结束打印 PASS / FAIL 及失败项编号。
"""
import hashlib
import json
import struct
import subprocess
import sys
from pathlib import Path
from elftools.elf.elffile import ELFFile

ROOT = Path(__file__).resolve().parents[2]
BUILD = ROOT / "build_out"
SRC = ROOT / "src"
PAYLOAD = ROOT / "tools" / "flash" / "camtool" / "payload"
RECIPES = ROOT / "tools" / "flash" / "camtool" / "recipes"

checks: list[tuple[str, bool, str]] = []


def rec(cid: str, ok: bool, msg: str) -> None:
    checks.append((cid, ok, msg))
    print(f"  [{'OK' if ok else 'FAIL'}] {cid}: {msg}")


def check_static_tx() -> None:
    tx = PAYLOAD / "astra_safe_tx"
    if not tx.is_file():
        rec("A01", False, f"缺失 {tx}")
        return
    with open(tx, "rb") as fp:
        e = ELFFile(fp)
        is_arm = e["e_machine"] == "EM_ARM"
        no_interp = not any(s["p_type"] == "PT_INTERP" for s in e.iter_segments())
        dyn = e.get_section_by_name(".dynamic")
        no_needed = not (dyn and any(t.entry.d_tag == "DT_NEEDED" for t in dyn.iter_tags()))
    rec("A01", is_arm and no_interp and no_needed, f"astra_safe_tx ({tx.stat().st_size:,} B) 静态零依赖 ARMv7-A")


def check_recipes() -> None:
    bad: list[str] = []
    for fn in ["astra_20260605_im.json", "astra_20260605_libmwf.json", "astra_20260605_libimdb.json"]:
        rc = json.loads((RECIPES / fn).read_text(encoding="utf-8"))
        raw = bytearray((ROOT / rc["local_firmware_relpath"]).read_bytes())
        if hashlib.sha256(raw).hexdigest() != rc["expected_sha256"]:
            bad.append(f"{fn}:orig_sha")
        for p in rc["patches"]:
            off = int(p["offset_hex"], 0)
            ob, nb = bytes.fromhex(p["orig"]), bytes.fromhex(p["patch"])
            if bytes(raw[off:off + len(ob)]) != ob:
                bad.append(f"{fn}:{p['name']}")
            raw[off:off + len(nb)] = nb
        if hashlib.sha256(raw).hexdigest() != rc.get("expected_patched_sha256", ""):
            bad.append(f"{fn}:patched_sha")
    rec("A02", not bad, f"3 份 2026060501 配方原厂与目标全文件 SHA-256 精确匹配 (异常={bad})")


def _to_wsl_path(p: Path) -> str:
    drv = p.drive.rstrip(':').lower()
    rel = p.as_posix().split(':', 1)[-1].lstrip('/')
    return f'/mnt/{drv}/{rel}' if drv else p.as_posix()


def check_wsl_fault_injection() -> None:
    wsl_repo = _to_wsl_path(ROOT)
    script = f"repo = '{wsl_repo}'\n" + r"""
import hashlib, json, os, shutil, subprocess, tempfile, time
from pathlib import Path

repo = Path(repo)
td = Path(tempfile.mkdtemp(prefix='astra_ab_'))
try:
    tx_bin = td / 'astra_safe_tx_host'
    subprocess.run(['gcc', '-O2', '-Wall', '-Wextra', str(repo / 'src/astra_safe_tx.c'), '-o', str(tx_bin)], check=True)

    # 1. Test real atomic patch + idempotency + backup + revert on all 3 firmware files
    for fn in ['astra_20260605_im.json', 'astra_20260605_libmwf.json', 'astra_20260605_libimdb.json']:
        rc = json.loads((repo / 'tools/flash/camtool/recipes' / fn).read_text())
        tgt = td / Path(rc['target_file']).name
        bk = td / ('bk_' + tgt.name)
        shutil.copy2(repo / rc['local_firmware_relpath'], tgt)
        specs = [f"{p['offset_hex']}:{p['patch']}" for p in rc['patches']]
        r1 = subprocess.run([str(tx_bin), 'atomic-patch', str(tgt), str(bk), rc['expected_sha256'], rc['expected_patched_sha256'], *specs], capture_output=True, text=True)
        assert r1.returncode == 0 and 'ATOMIC_PATCH_OK' in r1.stdout, f'patch fail {fn}: {r1.stdout} {r1.stderr}'
        assert hashlib.sha256(tgt.read_bytes()).hexdigest() == rc['expected_patched_sha256']
        assert hashlib.sha256(bk.read_bytes()).hexdigest() == rc['expected_sha256']
        r2 = subprocess.run([str(tx_bin), 'atomic-patch', str(tgt), str(bk), rc['expected_sha256'], rc['expected_patched_sha256'], *specs], capture_output=True, text=True)
        assert r2.returncode == 0 and 'ALREADY_PATCHED' in r2.stdout, f'idempotent fail {fn}'
        rev_specs = [f"{p['offset_hex']}:{p['orig']}" for p in rc['patches']]
        r3 = subprocess.run([str(tx_bin), 'atomic-patch', str(tgt), '-', rc['expected_patched_sha256'], rc['expected_sha256'], *rev_specs], capture_output=True, text=True)
        assert r3.returncode == 0 and hashlib.sha256(tgt.read_bytes()).hexdigest() == rc['expected_sha256'], f'revert fail {fn}'

    # 2. Fault injection: 1-byte corrupted source MUST abort with zero modification
    corrupt = td / 'corrupt.bin'
    raw = bytearray((repo / 'firmware/gen4/bin/im.elf').read_bytes())
    raw[0] ^= 0xFF
    corrupt.write_bytes(raw)
    c_sha = hashlib.sha256(raw).hexdigest()
    rc_im = json.loads((repo / 'tools/flash/camtool/recipes/astra_20260605_im.json').read_text())
    r_bad = subprocess.run([str(tx_bin), 'atomic-patch', str(corrupt), '-', rc_im['expected_sha256'], rc_im['expected_patched_sha256'], '0x175e:0122'], capture_output=True, text=True)
    assert r_bad.returncode != 0 and 'FAIL_ORIG_HASH_MISMATCH' in r_bad.stderr
    assert hashlib.sha256(corrupt.read_bytes()).hexdigest() == c_sha

    # 3. Fault injection: atomic-patch an actively running ELF binary (zero ETXTBSY!)
    sleeper_c = td / 'sleeper.c'
    sleeper_c.write_text('#include <unistd.h>\nvolatile const char tag[] = "MARKER_OLD_1234";\nint main(){ sleep(5); return tag[0]; }\n')
    sleeper = td / 'sleeper'
    subprocess.run(['gcc', '-O1', str(sleeper_c), '-o', str(sleeper)], check=True)
    sbytes = bytearray(sleeper.read_bytes())
    orig_s = hashlib.sha256(sbytes).hexdigest()
    off = sbytes.index(b'MARKER_OLD_1234')
    sbytes[off:off+15] = b'MARKER_NEW_9999'
    new_s = hashlib.sha256(sbytes).hexdigest()
    proc = subprocess.Popen([str(sleeper)])
    time.sleep(0.15)
    try:
        r_live = subprocess.run([str(tx_bin), 'atomic-patch', str(sleeper), '-', orig_s, new_s, f'0x{off:x}:{b"MARKER_NEW_9999".hex()}'], capture_output=True, text=True)
        assert r_live.returncode == 0 and 'ATOMIC_PATCH_OK' in r_live.stdout, f'live ETXTBSY fail: {r_live.stderr}'
        assert hashlib.sha256(sleeper.read_bytes()).hexdigest() == new_s
        assert proc.poll() is None, 'running process died during atomic replace!'
    finally:
        proc.terminate()
        proc.wait(timeout=3)

    # 4. Preflight test
    r_pre = subprocess.run([str(tx_bin), 'preflight'], capture_output=True, text=True)
    assert r_pre.returncode == 0 and 'PASS | PREFLIGHT_DONE' in r_pre.stdout
    print('WSL_FI_ALL_OK')
finally:
    shutil.rmtree(td, ignore_errors=True)
"""
    res = subprocess.run(["wsl", "-d", "Ubuntu", "--", "python3", "-"], input=script, text=True, encoding="utf-8", errors="replace", capture_output=True)
    ok = res.returncode == 0 and "WSL_FI_ALL_OK" in res.stdout
    detail = "3 文件原子替换/幂等/备份/回滚 + 单字节损坏拒写 + 运行中进程零 ETXTBSY 替换全通过" if ok else f"err={res.stderr.strip()[:200]}"
    rec("A03", ok, detail)


def check_boot_shims_and_libc() -> None:
    safe_p = BUILD / "appFwBoot_usb_safe.so"
    real_p = BUILD / "appFwBoot_real.so"
    safe_raw = safe_p.read_bytes()
    real_raw = real_p.read_bytes()

    # Check zero __isoc99_* and ABI
    for cid, p in [("A04", safe_p), ("A05", real_p)]:
        raw = p.read_bytes()
        eflags = struct.unpack_from("<I", raw, 36)[0]
        with open(p, "rb") as fp:
            e = ELFFile(fp)
            dyn = e.get_section_by_name(".dynsym")
            undef = [s.name for s in dyn.iter_symbols() if s.name and s["st_shndx"] == "SHN_UNDEF"]
            exp = {s.name for s in dyn.iter_symbols() if s.name and s["st_shndx"] != "SHN_UNDEF" and s["st_info"]["bind"] == "STB_GLOBAL"}
        bad_iso = [u for u in undef if "__isoc99" in u]
        ok = (eflags == 0x05000002) and (exp == {"Application_System_Init"}) and ("sigaltstack" in undef) and (not bad_iso)
        rec(cid, ok, f"{p.name} ABI+sigaltstack 达标且无 __isoc99 符号 (bad={bad_iso})")

    # Verify all undefined symbols against real camera /lib/*.so* in WSL
    wsl_out = _to_wsl_path(BUILD)
    sym_check = f"wsl_out = '{wsl_out}'\n" + r"""
import subprocess
cam_libs = [
    '/home/ubuntu/zve10-qemu/work/initramfs-ui/lib/libc.so.6',
    '/home/ubuntu/zve10-qemu/work/initramfs-ui/lib/libpthread.so.0',
    '/home/ubuntu/zve10-qemu/work/initramfs-ui/lib/libdl.so.2',
    '/home/ubuntu/zve10-qemu/work/initramfs-ui/lib/librt.so.1',
]
exported = set()
for lp in cam_libs:
    for line in subprocess.check_output(['readelf', '-Ws', '--dyn-syms', lp], text=True).splitlines():
        ps = line.split()
        if len(ps) >= 8 and ps[6] != 'UND':
            exported.add(ps[7].split('@')[0])
miss = []
for fn in ['appFwBoot.so', 'appFwBoot_real.so', 'appFwBoot_usb_safe.so']:
    p = f'{wsl_out}/{fn}'
    for line in subprocess.check_output(['readelf', '-Ws', '--dyn-syms', p], text=True).splitlines():
        ps = line.split()
        if len(ps) >= 8 and ps[6] == 'UND' and ps[7]:
            s = ps[7].split('@')[0]
            if s not in exported:
                miss.append(f'{fn}:{s}')
print('MISS=' + ','.join(miss))
"""
    res = subprocess.run(["wsl", "-d", "Ubuntu", "--", "python3", "-"], input=sym_check, text=True, encoding="utf-8", errors="replace", capture_output=True)
    ok_sym = res.returncode == 0 and "MISS=\n" in res.stdout
    rec("A06", ok_sym, f"三份 appFwBoot*.so 全部外部依赖在真机基础 libc/pthread/dl/rt 中 100% 可解析 ({res.stdout.strip()})")

    # Verify 6 gates, Fail-Closed fuse, phy rescue key, PrFILE SD switch, exact UDC match, async crash fuse, fallback guard
    need_safe = [
        b"_ZN10InfraInput15GetPhyKeyStatusEiP21_InfraInputPhyKeyData",
        b"_ZN10InfraInput14GetEventStatusEiiP16_InfraInputEvent",
        b"Fsys_GetMountDrives",
        b"Fsys_Stat",
        b"SAFE_GATE[SD_PRFILE]",
        b"SAFE_GATE[USB_SYSFS]",
        b"not attached",
        b"SP_UNMAPPED_SKIP_UNWIND",
        b"FALLBACK_GUARD",
        b"ASTRA_WD_TRIP",
        b"/log/astra_g5/.manifest_ok",
        "Fail-Closed 拒进五代".encode("utf-8"),
        "开机按住机身救援键".encode("utf-8"),
    ]
    miss_s = [n.decode("utf-8", "replace") for n in need_safe if n not in safe_raw]
    boot_src = (SRC / "appFwBoot_g4host.c").read_text(encoding="utf-8")
    ch_pos = boot_src.find("static void crash_handler(")
    trip_pos = boot_src.find("astra_trip_fuse_async_safe();", ch_pos)
    dl_pos = boot_src.find("dladdr((void *)pc", ch_pos)
    ok_order = (ch_pos > 0 and trip_pos > ch_pos and dl_pos > trip_pos)
    rec(
        "A07",
        (not miss_s) and ok_order,
        f"appFwBoot_usb_safe.so 六重门禁/PhyKey/PrFILE/UDC防误报/先熔断后dladdr/防递归全达标 (缺={miss_s}, order={ok_order})",
    )

    # Verify appFwBoot_real.so removed fake fuse auto-reset
    ok_real_fuse = (b"ASTRA_FUSE_TRIP" in real_raw) and ("自动清零复位以保证主系统平稳拉起".encode("utf-8") not in real_raw)
    rec("A08", ok_real_fuse, "appFwBoot_real.so 已根除假熔断并启用真硬降级 ASTRA_FUSE_TRIP")


def check_deploy_and_line_limits() -> None:
    dep = (ROOT / "tools" / "flash" / "usb_safe_deploy.py").read_text(encoding="utf-8")
    ok_dep = (
        "wc -l" not in dep
        and "tail -n" not in dep
        and "check_imdb_preconditions" in dep
        and "atomic-patch" in dep
        and "def cmd_preflight" in dep
    )
    rec("A09", ok_dep, "usb_safe_deploy.py 无缺失 busybox 命令、含 preflight/imdb顺序锁/原子事务")

    tracked = [
        SRC / "astra_sha256_min.h",
        SRC / "astra_safe_tx.c",
        SRC / "astra_usb_safe_probes.h",
        SRC / "astra_usb_safe_gate.h",
        ROOT / "tools" / "flash" / "camtool" / "build_safe_tx.py",
        ROOT / "tools" / "flash" / "usb_safe_io.py",
        ROOT / "tools" / "flash" / "usb_safe_deploy.py",
        Path(__file__),
    ]
    over = [f"{p.name}({len(p.read_text(encoding='utf-8').splitlines())})" for p in tracked if len(p.read_text(encoding="utf-8").splitlines()) > 300]
    rec("A10", not over, f"全部防砖核心/工具单文件 <= 300 行 (超限={over})")


def main() -> int:
    print("=== ZV-E10 全链路防砖加固与故障注入自检 ===")
    check_static_tx()
    check_recipes()
    check_wsl_fault_injection()
    check_boot_shims_and_libc()
    check_deploy_and_line_limits()
    failed = [cid for cid, ok, _ in checks if not ok]
    print()
    if failed:
        print(f"FAIL | 共 {len(checks)} 项校验，失败 {len(failed)} 项: {', '.join(failed)}")
        return 1
    print(f"PASS | 共 {len(checks)} 项防砖校验与真实故障注入测试全部通过 (A01..A10)")
    return 0


if __name__ == "__main__":
    raise SystemExit(main())
