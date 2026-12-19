#!/usr/bin/env python3
"""ZV-E10 ASTRA 免 Pico / 免 Zig 纯 USB 一键刷入、BYOF 五代导入、热更新与无损还原统一入口。

标准用户四步闭环：
  1. python astra_usb.py import-gen5 --from <ZV1M2_解包目录>   # 纯 Python 导入五代库并本地合成中文字库
  2. python astra_usb.py doctor                                # 检查本地载荷、Zadig WinUSB 驱动与相机状态
  3. python astra_usb.py install --confirm                     # 自动 O_DIRECT 备份 -> 合成专属事务包 -> 6级防撕裂固化 (默认 C1=63)
  4. python astra_usb.py restore --confirm [--purge-g5]        # 6级逆序对称写回 100% 原厂 /usr 分区哈希
"""
from __future__ import annotations

import argparse
import sys
from pathlib import Path

ROOT = Path(__file__).resolve().parent
sys.path.insert(0, str(ROOT / "tools"))

from usb_solidify import DEFAULT_C1_V4_IDX, validate_c1_idx  # noqa: E402
from usb_solidify.bundle_synth import seal_factory_vault, synthesize_device_bundle  # noqa: E402
from usb_solidify.gen5_byof import import_gen5_assets  # noqa: E402
from usb_solidify.orchestrator import (  # noqa: E402
    cmd_doctor,
    cmd_install,
    cmd_restore,
    cmd_update_ramlive,
    ensure_device_vault_and_bundle,
)


def main() -> int:
    ap = argparse.ArgumentParser(
        description="ZV-E10 ASTRA 免 Pico / 免 Zig 纯 USB 安全刷入与一键对称还原控制台"
    )
    sub = ap.add_subparsers(dest="cmd", required=True)

    p_doc = sub.add_parser("doctor", help="检查预编译载荷、BYOF 状态、Zadig WinUSB 驱动与相机健康度")
    p_doc.add_argument("--offline", action="store_true", help="仅执行宿主机离线完整性体检（不连接 USB）")

    p_imp = sub.add_parser("import-gen5", help="从用户自备 ZV-1M2 官方固件解包目录纯 Python 导入五代环境")
    p_imp.add_argument("--from", dest="gen5_root", type=Path, required=True, help="ZV-1M2 解包根目录（含 lib/ 与 share/app/）")
    p_imp.add_argument("--font", dest="base_font", type=Path, default=None, help="可选指定 upm=2048 的本地中文字库 .ttf")

    p_bk = sub.add_parser("backup", help="连接相机强制执行 O_DIRECT 原厂分区备份、锁定金库并合成专属 Bundle")
    p_bk.add_argument("--chunk-mb", type=int, default=8, help="O_DIRECT 分片大小 MB（默认 8）")

    p_syn = sub.add_parser("synth-bundle", help="离线从已有纯净备份目录锁定金库并纯 Python 动态合成专属 Bundle")
    p_syn.add_argument("--from-backup", type=Path, required=True, help="含原厂 nflasha15.bin 与 nflasha5.bin 的备份目录")
    p_syn.add_argument("--force", action="store_true", help="强制重新合成并执行正逆向 6 级断电模拟")

    p_ins = sub.add_parser("install", help="一键执行备份 -> 动态合成 Bundle -> 推送五代环境 -> 6 级防撕裂固化")
    p_ins.add_argument("--confirm", action="store_true", help="显式确认向 /dev/nflasha15 执行块级防撕裂固化")
    p_ins.add_argument("--c1-idx", type=int, default=DEFAULT_C1_V4_IDX, help="C1 单按直达视图索引（默认 63 阶段曝光中自拍定时）")

    p_rst = sub.add_parser("restore", help="6 级逆序防撕裂对称还原 100%% 原厂 /dev/nflasha15 分区")
    p_rst.add_argument("--confirm", action="store_true", help="显式确认还原回原厂基线")
    p_rst.add_argument("--purge-g5", action="store_true", help="同时清除 /log/astra_g5 与 /log/astra_backup 外置目录")

    p_upd = sub.add_parser("update-ramlive", help="零触碰 /usr，仅热更新 appFwBoot_ramlive.so 与 C1 绑定索引")
    p_upd.add_argument("--c1-idx", type=int, default=DEFAULT_C1_V4_IDX, help="C1 单按直达视图索引（默认 63）")

    args = ap.parse_args()
    if args.cmd == "doctor":
        return cmd_doctor(offline=args.offline)
    if args.cmd == "import-gen5":
        info = import_gen5_assets(args.gen5_root.resolve(), base_font=args.base_font.resolve() if args.base_font else None)
        print(f"PASS | GEN5_BYOF_IMPORT_OK -> {info['staged_dir']} (6 libs + {info['share_app_files']} share/app + cn_wIcon.ttf)")
        return 0
    if args.cmd == "backup":
        ensure_device_vault_and_bundle(chunk_mb=args.chunk_mb)
        print("PASS | DEVICE_ODIRECT_BACKUP_AND_BUNDLE_READY")
        return 0
    if args.cmd == "synth-bundle":
        vault_dir, vmeta = seal_factory_vault(args.from_backup.resolve())
        bundle_p, bmeta = synthesize_device_bundle(vault_dir, force_rebuild=args.force)
        print(f"PASS | BUNDLE_SYNTH_OK vault={vmeta['vault_id']} bundle={bundle_p} pages={bmeta['page_count']} shim={bmeta['shim_sha'][:16]}...")
        return 0
    if args.cmd == "install":
        validate_c1_idx(args.c1_idx)
        return cmd_install(confirm=args.confirm, c1_idx=args.c1_idx)
    if args.cmd == "restore":
        return cmd_restore(confirm=args.confirm, purge_g5=args.purge_g5)
    validate_c1_idx(args.c1_idx)
    return cmd_update_ramlive(c1_idx=args.c1_idx)


if __name__ == "__main__":
    raise SystemExit(main())
