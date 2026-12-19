#!/usr/bin/env python3
"""
这段代码证明什么：
  提供缓存 libusb 后端句柄的 40Hz (25ms) 极速纯 USB 抢占与原厂恢复工具：
  1. 相机插 USB 拨 ON 枚举出 0x0D95 (MSC) 的 25ms 内立即执行无延迟 StartSenser + SHA256 认证，
     抢在拍摄视图层 viewUnified2.so 加载前使固件写入 smode 切入独立的 sen.elf (0x0336 服务模式)；
  2. 在 0x0336 服务模式下（不加载 viewUnified2.so 与拍摄界面）将 /usr/lib/viewUnified2.so、
     /usr/lib/viewUnified4.so 与 /usr/lib/libObj.so 全部还原回原厂字节并核验三者 SHA-256，锁回 /usr ro；
  3. 拉取诊断日志至 build_out/crash_diag.log 并执行 StopSenser 退出服务模式，恢复原厂正常开机。
"""
from __future__ import annotations

import sys
import time
from pathlib import Path

import usb.core
import usb.util

sys.path.insert(0, str(Path(__file__).resolve().parent))
sys.path.insert(0, str(Path(__file__).resolve().parent / "camtool"))

import jiritsu_lib as jl  # noqa: E402
from pmca.usb.driver.generic import GenericUsbDriver  # noqa: E402
from pmca.usb.driver.generic.libusb import UsbBackend  # noqa: E402
from pmca.usb.sony import SonySenserAuthDevice  # noqa: E402
from solidify_deploy import ORIG_LIBOBJ_SHA256, ORIG_V4_SHA256, TX_LOCAL  # noqa: E402
from usb_safe_io import JIT_DIR, OUT, cam, cam_sha256  # noqa: E402

ORIG_V2_SHA256 = "bdf0690fbeef898bba1114c5804e88fdb437b5e31598eac32df05925504f6e1a"
_BE = jl.libusb_backend()
_LAST_SEEN: tuple[int, ...] = ()


def fast_scan_sony() -> dict[int, usb.core.Device]:
    devs = usb.core.find(find_all=True, idVendor=0x054C, backend=_BE)
    return {d.idProduct: d for d in devs} if devs else {}


def fast_switch_msc_to_0336(msc_dev: usb.core.Device, wait_timeout: float = 25.0) -> bool:
    print("[*] 捕获到 0x054C:0x0D95 窗口，立即执行零延迟 MSC -> 0x0336 服务模式认证...", flush=True)
    msc_dev.default_timeout = 5000
    auth = SonySenserAuthDevice(GenericUsbDriver(UsbBackend(msc_dev)))
    auth.start()
    auth.authenticate()
    try:
        usb.util.dispose_resources(msc_dev)
    except Exception:
        pass
    print("[+] MSC 认证握手完成，等待相机重启枚举 0x0336...", flush=True)
    t0 = time.time()
    while time.time() - t0 < wait_timeout:
        if jl.SVC_PID in fast_scan_sony():
            time.sleep(1.0)
            print("[+] 0x054C:0x0336 服务模式已稳定上线！", flush=True)
            return True
        time.sleep(0.1)
    print("[!] 等待 0x0336 超时", flush=True)
    return False


def restore_over_0336() -> bool:
    conn = jl.connect_hardened(attempts=3, timeout=20, verbose=True)
    if conn is None:
        return False
    cam._conn = conn

    _, pre_logs = cam.sh(
        "echo ===PRE_LS===; ls -li /usr/lib/viewUnified2*.so /usr/lib/viewUnified4*.so /usr/lib/libObj.so 2>&1; "
        "echo ===MOUNT===; mount; "
        "echo ===TMP_RAMLIVE===; ls -la /tmp/astra_ramlive /log/astra_g5 /log/astra_state 2>&1; "
        "cat /tmp/astra_ramlive/c1_trig.log /tmp/astra_ramlive/v2_shim.log /tmp/astra_ramlive/status "
        "/log/astra_state/fail_v2 /log/astra_state/tripped_reason 2>/dev/null; "
        "echo ===BLACKBOX===; ls -la /log /log/astra 2>&1; "
        "echo ===DMESG===; dmesg 2>&1 | sed -n '1,160p'",
        timeout=30,
    )

    tx_rem = f"{JIT_DIR}/astra_solidify_tx"
    st, _ = conn.write_file(tx_rem, TX_LOCAL.read_bytes())
    if st != 0:
        print(f"[!] 写入事务器失败 st={st}", flush=True)
        return False

    restore_cmd = (
        f"chmod 755 {tx_rem} && "
        f"if [ -f /usr/lib/viewUnified2_orig.so ]; then "
        f"  mount -o remount,rw /usr && "
        f"  rm -f /usr/lib/viewUnified2.so.orig_fix && "
        f"  ln /usr/lib/viewUnified2_orig.so /usr/lib/viewUnified2.so.orig_fix && "
        f"  mv -f /usr/lib/viewUnified2.so.orig_fix /usr/lib/viewUnified2.so && "
        f"  rm -f /usr/lib/viewUnified2_orig.so && "
        f"  sync && mount -o remount,ro /usr; "
        f"fi && "
        f"{tx_rem} restore {ORIG_V4_SHA256} && "
        f"rm -rf /tmp_network/s4 /tmp_network/c1 /tmp/astra_ramlive/stay_g4 && sync && "
        f"mount -o remount,ro /usr 2>/dev/null || true && "
        f"ls -li /usr/lib/viewUnified2*.so /usr/lib/viewUnified4*.so /usr/lib/libObj.so"
    )
    code, out = cam.sh(restore_cmd, timeout=75)
    print(out.strip(), flush=True)

    v2_sha = cam_sha256("/usr/lib/viewUnified2.so")
    v4_sha = cam_sha256("/usr/lib/viewUnified4.so")
    lo_sha = cam_sha256("/usr/lib/libObj.so")
    _, ro_chk = cam.sh("grep ' /usr ' /proc/mounts", timeout=15)
    print(f"[*] 校验结果:\n  v2={v2_sha}\n  v4={v4_sha}\n  libObj={lo_sha}\n  mount={ro_chk.strip()}", flush=True)

    OUT.mkdir(exist_ok=True)
    (OUT / "crash_diag.log").write_text(pre_logs + "\n===RESTORE_OUT===\n" + out, encoding="utf-8")

    ok = (
        code == 0
        and v2_sha == ORIG_V2_SHA256
        and v4_sha == ORIG_V4_SHA256
        and lo_sha == ORIG_LIBOBJ_SHA256
    )
    if ok:
        print("[*] 正在退出 Senser 服务模式 (StopSenser)...", flush=True)
        conn.stop()
        print("PASS | EMERGENCY_RESTORE_OK", flush=True)
        return True
    print("FAIL | SHA-256 核验未全过", flush=True)
    return False


def try_once() -> bool:
    global _LAST_SEEN
    found = fast_scan_sony()
    cur = tuple(sorted(found.keys()))
    if cur != _LAST_SEEN:
        _LAST_SEEN = cur
        if cur:
            print(f"[*] USB 总线检测到 Sony PID={[hex(p) for p in cur]}", flush=True)

    if jl.SVC_PID in found:
        return restore_over_0336()
    if jl.MSC_PID in found:
        if fast_switch_msc_to_0336(found[jl.MSC_PID]):
            return restore_over_0336()
    return False


HARD_LOCK_MSG = (
    "FAIL | F_LEGACY_EMERGENCY_USR_LOCKED: emergency_restore_usr.py (旧在线 remount,rw /usr 恢复脚本) "
    "已永久硬锁禁用！请改用: python astra_usb.py restore --confirm 或 Pico Fastboot flash_robust.py"
)


def main() -> int:
    print(HARD_LOCK_MSG, flush=True)
    return 2
    if "--self-check" in sys.argv:
        if not TX_LOCAL.is_file():
            print(f"FAIL | E01_MISSING_TX ({TX_LOCAL})")
            return 1
        if _BE is None:
            print("FAIL | E02_NO_LIBUSB_BACKEND")
            return 1
        print("PASS | emergency_restore_usr 40Hz self-check OK")
        return 0
    wait_sec = int(sys.argv[1]) if len(sys.argv) > 1 and sys.argv[1].isdigit() else 600
    print(f"[*] 40Hz (25ms) 极速纯 USB 原厂恢复监听已启动（等待 {wait_sec}s）...", flush=True)
    t0 = time.time()
    while time.time() - t0 < wait_sec:
        try:
            if try_once():
                return 0
        except Exception as exc:
            print(f"[!] 单次抢占异常 (自动继续 25ms 轮询): {exc}", flush=True)
        time.sleep(0.025)
    print("FAIL | E03_TIMEOUT", flush=True)
    return 1


if __name__ == "__main__":
    raise SystemExit(main())
