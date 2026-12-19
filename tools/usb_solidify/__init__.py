#!/usr/bin/env python3
"""ZV-E10 ASTRA 免 Pico / 免 Zig 纯 USB 开源刷入工具链公共配置与预编译载荷核验。"""
from __future__ import annotations

import hashlib
import json
from pathlib import Path

ROOT = Path(__file__).resolve().parents[2]
PREBUILT_DIR = ROOT / "prebuilt" / "armv7"
PREBUILT_LOCK = PREBUILT_DIR / "sha256sums.json"
GEN5_BYOF_LOCK = ROOT / "manifests" / "gen5_byof_lock.json"
LOCAL_ROOT = ROOT / ".astra_local"
VAULT_ROOT = LOCAL_ROOT / "vault"
GEN5_STAGED_DIR = LOCAL_ROOT / "gen5_staged"
FALLBACK_ASSETS_DIR = LOCAL_ROOT / "assets"

EXPECT_FW_VER = "30110_06.2026060501"
DEFAULT_C1_V4_IDX = 63  # ViewSelfTimerOnBracketToInstance (阶段曝光中自拍定时, H10 实证单按直达)
FORBIDDEN_C1_IDXS = {11, 28}  # 11=四代通用设置列表入口, 28=物理 Fn 快捷菜单

C1_PRESETS: dict[int, str] = {
    63: "阶段曝光中自拍定时 / 阶段曝光时的自拍 (ViewSelfTimerOnBracketToInstance, 默认单按直达)",
    18: "变焦范围 / 数字变焦设置 (ViewDgtlZoomSettingToInstance, 备选单按直达)",
    27: "闪光补偿 (ViewFlashLevelToInstance, 备选单按直达)",
    51: "图片配置文件 (ViewPictureProfileToInstance, 兼容旧版需进二级详情)",
}


def sha256_file(path: Path) -> str:
    h = hashlib.sha256()
    with path.open("rb") as fp:
        while chunk := fp.read(4 * 1024 * 1024):
            h.update(chunk)
    return h.hexdigest()


def validate_c1_idx(c1_idx: int) -> None:
    if not (0 <= c1_idx < 83) or c1_idx in FORBIDDEN_C1_IDXS:
        raise ValueError(
            f"非法 c1_v4_idx={c1_idx}: 必须在 0..82 之间且不可为 {sorted(FORBIDDEN_C1_IDXS)} (11=通用列表, 28=Fn)"
        )


def verify_prebuilt_artifacts() -> tuple[bool, list[str], dict[str, Path]]:
    """核验 prebuilt/armv7/ 下全部 8 件开源预编译 ARMv7 载荷的尺寸、ELF 魔数与 SHA-256。"""
    errors: list[str] = []
    paths: dict[str, Path] = {}
    if not PREBUILT_LOCK.is_file():
        return False, [f"缺少预编译清单 {PREBUILT_LOCK}"], paths
    spec = json.loads(PREBUILT_LOCK.read_text(encoding="utf-8")).get("artifacts", {})
    if len(spec) < 8:
        errors.append(f"预编译清单条目不足: {len(spec)} < 8")
    for name, meta in spec.items():
        p = PREBUILT_DIR / name
        paths[name] = p
        if not p.is_file():
            errors.append(f"MISSING:{name}")
            continue
        sz = p.stat().st_size
        if sz != meta["size"]:
            errors.append(f"SIZE_MISMATCH:{name}({sz}!={meta['size']})")
            continue
        if p.open("rb").read(4) != b"\x7fELF":
            errors.append(f"NOT_ELF:{name}")
            continue
        got = sha256_file(p)
        if got != meta["sha256"]:
            errors.append(f"SHA_MISMATCH:{name}({got[:12]}!={meta['sha256'][:12]})")
    return (not errors), errors, paths
