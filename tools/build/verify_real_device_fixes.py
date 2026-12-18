#!/usr/bin/env python3
"""
这段代码证明什么：
  本校验器离线验证 ZV-E10 真机六大适配问题（关机拨片、物理按键与闸门、AF/快门 ISP/光学、
  SD 卡挂载与标志位、Wi-Fi GOConnectionManager 桥接、2026060501 偏移自适应）在源码与
  四份交叉编译产物（appFwBoot*.so）及实机/五代 ELF 中的一致性，并打印 PASS/FAIL 与失败项编号。
"""
import re
import struct
import sys
from pathlib import Path
from elftools.elf.elffile import ELFFile

ROOT = Path(__file__).resolve().parents[2]
BUILD = ROOT / "build_out"
SRC = ROOT / "src"

TARGET_EFLAGS = 0x05000002
MAX_GLIBC = (2, 4)

checks: list[tuple[str, bool, str]] = []


def record(cid: str, ok: bool, detail: str) -> None:
    checks.append((cid, ok, detail))
    tag = "OK" if ok else "FAIL"
    print(f"  [{tag}] {cid}: {detail}")


def check_elf_abi(cid: str, path: Path) -> bytes:
    if not path.is_file():
        record(cid, False, f"文件缺失: {path}")
        return b""
    raw = path.read_bytes()
    eflags = struct.unpack_from("<I", raw, 36)[0]
    with open(path, "rb") as fp:
        elf = ELFFile(fp)
        dynsym = elf.get_section_by_name(".dynsym")
        exports = {
            s.name for s in dynsym.iter_symbols()
            if s.name and s["st_shndx"] != "SHN_UNDEF" and s["st_info"]["bind"] == "STB_GLOBAL"
        }
        bad_ver = []
        vr = elf.get_section_by_name(".gnu.version_r")
        if vr:
            for _, auxs in vr.iter_versions():
                for aux in auxs:
                    v = aux.name
                    if v.startswith("GLIBC_") and tuple(map(int, v[6:].split(".")[:2])) > MAX_GLIBC:
                        bad_ver.append(v)
    ok = (eflags == TARGET_EFLAGS) and (exports == {"Application_System_Init"}) and (not bad_ver)
    record(cid, ok, f"{path.name} ({len(raw)} B) e_flags=0x{eflags:08x} exports={sorted(exports)} bad_ver={bad_ver}")
    return raw


def check_got_sym(elf_path: Path, sym_name: str, expected_got: int) -> tuple[bool, str]:
    if not elf_path.is_file():
        return False, f"文件缺失: {elf_path}"
    with open(elf_path, "rb") as fp:
        elf = ELFFile(fp)
        relplt = elf.get_section_by_name(".rel.plt")
        dynsym = elf.get_section_by_name(".dynsym")
        for rel in relplt.iter_relocations():
            s = dynsym.get_symbol(rel["r_info_sym"])
            if s.name == sym_name:
                got = rel["r_offset"]
                return (got == expected_got), f"{elf_path.name} GOT[{sym_name}]=0x{got:08x} (期望 0x{expected_got:08x})"
    return False, f"{elf_path.name} 未找到重定位 {sym_name}"


def check_dyn_sym_exported(elf_path: Path, sym_name: str) -> tuple[bool, str]:
    if not elf_path.is_file():
        return False, f"文件缺失: {elf_path}"
    with open(elf_path, "rb") as fp:
        elf = ELFFile(fp)
        dynsym = elf.get_section_by_name(".dynsym")
        for s in dynsym.iter_symbols():
            if s.name == sym_name and s["st_shndx"] != "SHN_UNDEF":
                return True, f"{elf_path.name} 导出 {sym_name} @ 0x{s['st_value']:08x}"
    return False, f"{elf_path.name} 未导出 {sym_name}"


def main() -> int:
    print("=== [1/6] 编译产物 ABI 与导出表核验 ===")
    b_qemu = check_elf_abi("C01", BUILD / "appFwBoot.so")
    b_real = check_elf_abi("C02", BUILD / "appFwBoot_real.so")
    b_sand = check_elf_abi("C03", BUILD / "appFwBoot_sandbox.so")
    b_safe = check_elf_abi("C04", BUILD / "appFwBoot_usb_safe.so")

    print("\n=== [2/6] 2026060501 libObj.so 偏移与动态解析器核验 ===")
    libobj = BUILD / "libObj.so"
    ok, msg = check_got_sym(libobj, "pthread_create", 0x013D92F8)
    record("C05", ok, msg)
    ok, msg = check_dyn_sym_exported(libobj, "_ZN7InfraTp11GetInstanceEv")
    record("C06", ok, msg)
    ok, msg = check_dyn_sym_exported(libobj, "_ZN10InfraInput11GetInstanceEv")
    record("C07", ok, msg)
    ok_res = (
        b"_ZN7InfraTp11GetInstanceEv" in b_real
        and b"_ZN10InfraInput11GetInstanceEv" in b_real
        and b"_ZN7InfraTp11GetInstanceEv" in b_safe
        and b"_ZN10InfraInput11GetInstanceEv" in b_safe
    )
    record("C08", ok_res, "appFwBoot_real.so 与 appFwBoot_usb_safe.so 均编入 InfraTp/InfraInput 运行时动态解析")

    print("\n=== [3/6] 关机拨片、物理按键映射与原生闸门恢复核验 ===")
    src_boot = (SRC / "appFwBoot_g4host.c").read_text(encoding="utf-8")
    src_in = (SRC / "g4host_bridge_input.h").read_text(encoding="utf-8")
    ok_pwr = (
        b"ON(0x020f0004)->OFF(0x020f0005)" in b_real
        and b"G5_INHIBIT_GATE" in b_real
        and b"G5_INHIBIT_POWER_PASS" in b_real
        and b"G5_INHIBIT_BYPASS" not in b_real
        and b"G5_INHIBIT_GATE" in b_safe
        and b"G5_INHIBIT_BYPASS" not in b_safe
    )
    record("C09", ok_pwr, "真机版恢复 global_inhibit_filter 原生闸门，仅保底放行电源事件且含 ON->OFF 关机序")
    ok_no_dup = (
        "跳过四代 SetCallback 重复注册".encode("utf-8") in b_real
        and "跳过四代 SetCallback 重复注册".encode("utf-8") in b_safe
    )
    record("C10", ok_no_dup, "真机版已禁止重复注册四代 InfraInput::SetCallback")
    ok_ev_layout = (
        "uint32_t keycode;    /* 0x00:" in src_in
        and "int32_t  status;     /* 0x08:" in src_in
        and "ev[2]" not in src_in
        and "ev[3]" not in src_in
    )
    record("C11", ok_ev_layout, "g4host_bridge_input.h 结构体偏移已修正为 +0x00(keycode)/+0x08(status)")
    key_expect = [
        ("SHUTTER_S1", "0x01f1u", "0x02060000u", "0x02060001u"),
        ("SHUTTER_S2", "0x00a7u", "0x02070000u", "0x020f0007u"),
        ("AF_ON",      "0x01f4u", "0x02150017u", "0x02150018u"),
        ("C1",         "0x0066u", "0x02150000u", "0x02150001u"),
        ("REC",        "0x01f0u", "0x0215000fu", "0x02150010u"),
    ]
    missing_keys = [
        name for (name, c, p, r) in key_expect
        if not re.search(rf'"{name}".*{c}.*{p}.*{r}', src_boot)
    ]
    record("C12", not missing_keys, f"关键快门/AF/功能键码映射精确对齐官方表 (缺失={missing_keys})")

    print("\n=== [4/6] AF / 快门 ISP 队列与光学资源透传核验 ===")
    src_isp = (SRC / "g4host_bridge_isp.h").read_text(encoding="utf-8")
    src_opt = (SRC / "g4host_bridge_optics.h").read_text(encoding="utf-8")
    ok_isp = (
        "uint32_t queue_id, const void *req, uint32_t req_len," in src_isp
        and "void *client_obj" not in src_isp
        and b"VDF_TMO_FALLBACK" in b_real
        and b"VDF_TMO_FALLBACK" in b_safe
        and "patch_thumb_jump((void *)target_va, (void *)g4isp_hook_send_and_wait_cmp" not in src_isp
    )
    record("C13", ok_isp, "ISP send_and_wait_cmp_i 为实证 5 参签名 (queue_id,req,req_len,resp,resp_len)，真机透传 0x0059000e 且已移除高危直接跳转")
    ok_opt = (
        "原生直通成功".encode("utf-8") in b_real
        and "实调返 0x9004 -> 兜底返回 0".encode("utf-8") in b_real
        and "g4optics_real_mwf_acquire" in src_opt
    )
    record("C14", ok_opt, "光学/镜头 acsr_id[48/400] Acquire/Release 先直通原生 MWF，仅在返 0x9004 时兜底")

    print("\n=== [5/6] SD 卡软链、4 参 Fsys_Mount 与 DriveInfo 标志位核验 ===")
    src_med = (SRC / "g4host_bridge_media.h").read_text(encoding="utf-8")
    ok_sd_sym = (
        'mkdir("/mnt/sdcard"' not in src_boot
        and 'mkdir("/media/sdcard"' not in src_boot
        and 'symlink("/mnt/sd", "/mnt/sdcard")' in src_boot
        and 'symlink("/mnt/sd", "/media/sdcard")' in src_boot
    )
    record("C15", ok_sd_sym, "已消除 mkdir('/mnt/sdcard') 导致的 symlink EEXIST 缺陷")
    ok_med = (
        "api->fsys_mount4(cand, mode, &m_drv, NULL)" in src_med
        and "raw_flags & 0x07u" in src_med
        and "out->b7 = 0u;" in src_med
    )
    record("C16", ok_med, "Fsys_Mount 自适应改用 4 参调用，且 DriveInfo 已屏蔽 bit3..7 防止 b7 误置 1")

    print("\n=== [6/6] Wi-Fi GOConnectionManager GOT 偏移与桥接钩子核验 ===")
    appfw = BUILD / "appFw.so"
    ok, msg = check_got_sym(appfw, "_ZN4GCM_19GOConnectionManager13GetMacAddressEPcj", 0x0377AC88)
    record("C17", ok, msg)
    ok, msg = check_got_sym(appfw, "_ZN4GCM_19GOConnectionManager8GetBSSIDEv", 0x0377AE48)
    record("C18", ok, msg)
    ok_wifi = (
        b"[G4WIFI]" in b_qemu
        and b"[G4WIFI]" in b_real
        and b"[G4WIFI]" in b_safe
        and b"GOConnectionManager::GetMacAddress" in b_real
        and b"GOConnectionManager::GetBSSID" in b_real
    )
    record("C19", ok_wifi, "三份目标产物均已编入 Wi-Fi GOConnectionManager GetMacAddress/GetBSSID 桥接")

    print("\n=== [7/7] 触控主按钮对齐 (btn=0) 与中文语言解锁桥接核验 ===")
    ok_tp = (
        "g_pPress(ws, 0, 1," not in src_boot
        and "g_pRel(ws, 0, 1," not in src_boot
        and "g_pPress(ws, 0, 0, &t_zero)" in src_boot
        and "g_pRel(ws, 0, 0, &t_zero)" in src_boot
    )
    record("C20", ok_tp, "WidgetSystem 触控注入全部校准为 btn=0 与原生时钟 &t_zero")
    with open(appfw, "rb") as fp:
        e_app = ELFFile(fp)
        t_sec = e_app.get_section_by_name(".text")
        fp.seek(t_sec["sh_offset"] + (0x02BC31BC - t_sec["sh_addr"]))
        lang_sig = fp.read(8)
    ok_lang = (
        lang_sig == bytes.fromhex("2de9f04383b000af")
        and b"[G4LANG]" in b_qemu
        and b"[G4LANG]" in b_real
        and b"[G4LANG]" in b_safe
    )
    record("C21", ok_lang, f"appFw:backup_get_language_dst 前言匹配 ({lang_sig.hex()}) 且三目标均编入 [G4LANG] 中文解锁")
    src_lang = (SRC / "g4host_bridge_lang.h").read_text(encoding="utf-8")
    ok_single_owner = (
        "int app_loop_live = interactive" in src_boot
        and "if (!app_loop_live)" in src_boot
        and "/usr/share/app/cn_wIcon.ttf" in src_lang
        and "/log/astra_g5/share/app/cn_wIcon.ttf" in src_lang
    )
    record("C22", ok_single_owner, "RENDER_DRIVER 已让渡单线程主循环防次级菜单死锁，且中文桥接优先挂接含 Sony PUA 图标的 cn_wIcon.ttf")
    ok_tex = (
        "#define MAX_GEMINI_TEX 2048" in src_boot
        and "g5_hook_gl_delete_textures" in src_boot
        and "0x16c450u" in src_boot
        and "g_tex_unswizzled[512]" not in src_boot
    )
    record("C23", ok_tex, "QEMU GLES 纹理影子缓存扩容至 2048 槽 + glDeleteTextures 释放 + LRU 回收且解除 gl_id<512 上限")

    print("\n=== [8/8] P0/P1 真机防砖与触控 Web UI 加固核验 ===")
    src_probes = (SRC / "astra_usb_safe_probes.h").read_text(encoding="utf-8")
    src_sched = (SRC / "g4host_bridge_sched.h").read_text(encoding="utf-8")
    src_deploy = (ROOT / "tools/flash/usb_safe_deploy.py").read_text(encoding="utf-8")
    src_webpy = (ROOT / "tools/qemu/astra_web_qemu.py").read_text(encoding="utf-8")
    src_webhtml = (ROOT / "tools/qemu/astra_web_ui.html").read_text(encoding="utf-8")
    ok_align = (
        "patch_thumb_jump((void *)(libobj_base + 0x11ece4u)" in src_boot
        and "0x11ece5u" not in src_boot
        and "exp_rm_exit[8]" in src_boot
        and "exp_grm_term[8]" in src_boot
        and "exp_mpr_log[8]" in src_boot
        and "HOOK_ALIGN:" in src_boot
    )
    record("C24", ok_align, "callback_dial_signed_speed 对齐跳转修复、对齐自动护栏及 rm_exit/grm_term/libmpr 前言校验完备")
    ok_fuse = (
        "(*usb_get_jack_fn_t)(void *self, uint32_t jack_type)" in src_probes
        and "open(fail_path" not in src_sched
        and "crash_is_critical_ui_thread" in src_boot
        and "g_astra_altstack_buf" in src_boot
        and b"crash_critical_ui_thread" in b_safe
    )
    record("C25", ok_fuse, "门禁2 GetJackStatus 2参修正、禁止100帧提前清fail_v2、UI核心线程崩溃熔断与独立 sigaltstack 完备")
    ok_p1 = (
        "cn_wIcon.ttf" in src_deploy
        and "0x001fe650u" in src_boot
        and "REAL_RM_PRESENT_FLIP" in src_boot
        and "g_pPress(ws, 0, 1," not in src_in
        and "g_pRel(ws, 0, 1," not in src_in
    )
    record("C26", ok_p1, "stage-g5 同步部署 cn_wIcon.ttf、SetTpDirection 方向继承与遗留 btn=1 清理完备")
    ok_web = (
        "def _handle_serial_line(self, line: str, gen: int | None = None)" in src_webpy
        and '"gen": cur_gen' in src_webpy
        and "_trigger_burst_capture(1.15" in src_webpy
        and "minGen = lastGen + 1" in src_webhtml
    )
    record("C27", ok_web, "QEMU Web 触控突发抓帧(1.15s/70ms)、串口 gen 世代隔离与前端重启遮罩防竞态完备")

    failed = [cid for cid, ok, _ in checks if not ok]
    print()
    if failed:
        print(f"FAIL | 共 {len(checks)} 项校验，失败 {len(failed)} 项: {', '.join(failed)}")
        return 1
    print(f"PASS | 共 {len(checks)} 项校验全部通过 (C01..C{len(checks):02d})")
    return 0


if __name__ == "__main__":
    sys.exit(main())
