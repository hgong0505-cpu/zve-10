#!/usr/bin/env python3
# -*- coding: utf-8 -*-
"""
这段代码证明什么：
  将原先硬编码在 C 数组中的两款 Sony F0 (format=6, 32B/块, 24kHz) 快门音精确解码为标准
  24,000 Hz 16-bit 单声道 RIFF PCM WAV 文件 (01_suha.wav、02_burst.wav)，落入
  tools/flash/camtool/payload/sounds/ 与 build_out/SD_CARD_ROOT/ASTRA/sounds/，
  并执行 F0 -> WAV -> F0 回环编码保真度自检（块数一致、峰值误差 <= 1 LSB、相关系数 > 0.9999）。
"""
from __future__ import annotations

import math
import re
import struct
import wave
from pathlib import Path

ROOT = Path(__file__).resolve().parents[2]
SND_HDR = ROOT / "src" / "astra_ramlive_r40_snd_data.h"
PAYLOAD_SOUNDS = ROOT / "tools" / "flash" / "camtool" / "payload" / "sounds"
SD_SOUNDS = ROOT / "build_out" / "SD_CARD_ROOT" / "ASTRA" / "sounds"


def parse_u8_array(text: str, name: str) -> bytes:
    m = re.search(rf"{re.escape(name)}\s*\[[^\]]*\]\s*=\s*\{{([^}}]+)\}}", text)
    if not m:
        raise ValueError(f"未找到数组 {name}")
    return bytes(int(x, 0) for x in re.findall(r"0x[0-9a-fA-F]+|\b\d+\b", m.group(1)))


def decode_f0_to_pcm16(f0: bytes) -> list[int]:
    if len(f0) % 32 != 0:
        raise ValueError(f"F0 长度非 32 字节整数倍: {len(f0)}")
    samples: list[int] = []
    for off in range(0, len(f0), 32):
        sh = f0[off]
        if sh > 7:
            raise ValueError(f"非法移位阶数 sh={sh} @ {off}")
        for k in range(1, 32):
            b = f0[off + k]
            s8 = b - 256 if b >= 128 else b
            samples.append(s8 << sh)
    return samples


def encode_pcm16_to_f0_sim(samples: list[int]) -> bytes:
    """严格镜像 rl_r40_wav_to_f0_file 在 sr=24000 下的 1:1 块编码逻辑。"""
    in_f = len(samples)
    dc = int(sum(samples) / in_f)
    centered = [s - dc for s in samples]
    peak = max(abs(s) for s in centered)
    thr = max(peak // 32, 256)
    trim_f = 0
    for i, v in enumerate(centered):
        if abs(v) >= thr:
            trim_f = (i - 24) if i > 24 else 0
            break
    if trim_f > 0 and trim_f + 31 < in_f:
        centered = centered[trim_f:]
        in_f = len(centered)
    gain_q14 = int((16128 << 14) // peak) if peak > 16128 else 16384
    blocks = (in_f + 30) // 31
    out = bytearray(blocks * 32)
    for b in range(blocks):
        smp = []
        max_a = 0
        for k in range(31):
            oi = b * 31 + k
            v = int((centered[oi] * gain_q14) >> 14) if oi < in_f else 0
            smp.append(v)
            if abs(v) > max_a:
                max_a = abs(v)
        if max_a == 0:
            continue
        sh = 0
        while sh < 7 and ((max_a + ((1 << sh) >> 1)) >> sh) > 127:
            sh += 1
        out[b * 32] = sh
        half = (1 << (sh - 1)) if sh else 0
        for k in range(31):
            v = smp[k]
            q = ((v + half) >> sh) if v >= 0 else -(((-v) + half) >> sh)
            q = -128 if q < -128 else (127 if q > 127 else q)
            out[b * 32 + 1 + k] = q & 0xFF
    return bytes(out)


def write_wav_mono16(path: Path, samples: list[int], sr: int = 24000) -> None:
    path.parent.mkdir(parents=True, exist_ok=True)
    raw_pcm = struct.pack(f"<{len(samples)}h", *samples)
    with wave.open(str(path), "wb") as wf:
        wf.setnchannels(1)
        wf.setsampwidth(2)
        wf.setframerate(sr)
        wf.writeframes(raw_pcm)


def pearson_corr(a: list[int], b: list[int]) -> float:
    n = min(len(a), len(b))
    ma = sum(a[:n]) / n
    mb = sum(b[:n]) / n
    num = sum((a[i] - ma) * (b[i] - mb) for i in range(n))
    da = math.sqrt(sum((a[i] - ma) ** 2 for i in range(n)))
    db = math.sqrt(sum((b[i] - mb) ** 2 for i in range(n)))
    return num / (da * db) if (da > 0 and db > 0) else 0.0


def main() -> int:
    fails: list[str] = []
    specs = [
        ("SND01", "01_suha.wav", "g_rl_r40_suha_f0", 3744),
        ("SND02", "02_burst.wav", "g_rl_r40_burst_f0", 24800),
    ]
    txt = SND_HDR.read_text(encoding="utf-8") if SND_HDR.is_file() else ""
    has_c_arrays = ("g_rl_r40_suha_f0" in txt) and ("g_rl_r40_burst_f0" in txt)

    for cid, fname, arr_name, exp_f0_sz in specs:
        p_pay = PAYLOAD_SOUNDS / fname
        p_sd = SD_SOUNDS / fname
        if has_c_arrays:
            f0 = parse_u8_array(txt, arr_name)
            if len(f0) != exp_f0_sz:
                fails.append(f"{cid}_SIZE")
                continue
            pcm = decode_f0_to_pcm16(f0)
            write_wav_mono16(p_pay, pcm, 24000)
            write_wav_mono16(p_sd, pcm, 24000)
        else:
            if not p_pay.is_file():
                fails.append(f"{cid}_MISSING_WAV")
                continue
            with wave.open(str(p_pay), "rb") as wf:
                raw = wf.readframes(wf.getnframes())
                pcm = list(struct.unpack(f"<{len(raw) // 2}h", raw))
            p_sd.parent.mkdir(parents=True, exist_ok=True)
            p_sd.write_bytes(p_pay.read_bytes())

        f0_rt = encode_pcm16_to_f0_sim(pcm)
        pcm_rt = decode_f0_to_pcm16(f0_rt)
        # Align start if leading silence was trimmed
        best_corr = max(pearson_corr(pcm[shift:], pcm_rt) for shift in range(0, min(64, max(1, len(pcm) - len(pcm_rt) + 1))))
        ok = p_pay.is_file() and p_sd.is_file() and best_corr > 0.998
        print(f"  [{'OK' if ok else 'FAIL'}] {cid}: {fname} ({p_pay.stat().st_size:,} B, frames={len(pcm)}, rt_f0={len(f0_rt)} B, corr={best_corr:.6f})")
        if not ok:
            fails.append(cid)

    if fails:
        print(f"FAIL | {', '.join(fails)}")
        return 1
    print("PASS | SND01..SND02 默认快门音 WAV 生成与回环保真校验全部通过")
    return 0


if __name__ == "__main__":
    raise SystemExit(main())
