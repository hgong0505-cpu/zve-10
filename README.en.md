# zve10菜单插件

**English** | [简体中文](README.md) | [繁體中文](README.zh-TW.md) | [日本語](README.ja.md) | [Showcase](docs/index.html)

> An open-source engineering project that ports the **Sony ZV-1M2 (Gen 5 ASTRA)** touch-driven menu UI and full interaction/imaging ecosystem onto the **Sony ZV-E10 (Gen 4, FW 2.03)** via pure-RAM host takeover (RAM-Live) plus H8 symbol-level routing and an `ext2` block-tree zero-copy offline solidification.

<p>
  <img src="https://img.shields.io/badge/Audience-Developers%20Only-critical" height="20" alt="Audience: Developers Only">
  <img src="https://img.shields.io/badge/Target-Sony%20ZV--E10%20FW%202.03-2ea44f" height="20" alt="Target: Sony ZV-E10 FW 2.03">
  <img src="https://img.shields.io/badge/Architecture-RAM--Live%20%2B%20H8%20Zero--Copy%20Solidify-ff5a00" height="20" alt="Architecture: RAM-Live + H8 Zero-Copy Solidify">
  <a href="LICENSE"><img src="https://img.shields.io/badge/License-GPLv3-blue.svg" height="20" alt="License: GPLv3"></a>
  <a href="docs/index.html"><img src="https://img.shields.io/badge/Showcase-GitHub%20Pages-181717?logo=githubpages&logoColor=white" height="20" alt="Showcase Page"></a>
</p>

> [!CAUTION]
> **Developers Only · Do NOT Flash by End Users (Anti-Brick Warning)**
> This project is an experimental engineering research effort **intended strictly for developers** experienced in embedded Linux, ARM reverse engineering, Fastboot/UART hardware debugging, and brick recovery. **End users are strictly prohibited from building or flashing firmware onto physical cameras**: mismatched partition baselines, an unreset fuse counter, or an accidental write to the `WBI1` sector can leave the camera unable to boot. First-time on-device solidification currently still requires an RP2040 Pico BootROM injector as a hardware fallback; Pico-free initial USB solidification (H9) remains under investigation and is not yet a stable path.

> [!WARNING]
> **Copyright, Disclaimers & Hardware Redlines (Must Read)**
> 1. **Zero Proprietary Firmware Distribution**: This repository **does NOT contain** any Sony proprietary firmware, partition images, shared libraries (`.so`), or UI assets (`appFw.so`, `libObj.so`, `nflasha15.bin`, etc.). Both `firmware/` and `build_out/` are ignored by `.gitignore`; reproducers must supply their own legally owned device backups and official firmware extractions.
> 2. **Absolute Hardware Redlines**: Only `nflasha15` (`/usr`, starting LBA `0x16C000`) may be written. **Never touch** `nflasha5` (`0x2C000` `WBI1` warm-boot snapshot header), `nflasha2` (`/setting` factory calibration), `nflasha3` (`/system` kernel and system), or `nflasha7` (`/` root filesystem). Never pass `--allow-wbi` or `--no-verify` to `flash_robust.py`.
> 3. **Deprecated Scripts & Legacy Protocol Forbidden**: **Never run** the deprecated online solidification script `solidify_deploy.py`, **never run** `mount -o remount,rw /usr` while the camera is booted, and **never mix in** the legacy protocol script `check_image.py` or the legacy payload `tools/flash/hardware/fastboot_zve10.bin`. The only current standard is the Toolkit Fastboot protocol (`tools/flash/hardware/stage1.bin` → `stage2-flash.bin`).
> 4. **Mandatory Pre-Flash Backup**: Before any write operation on hardware, back up the stock `nflasha15.bin` (314,572,800 B) and `nflasha5.bin` (62,914,560 B) completely, and read [AGENT_FLASH_INDEX.md](AGENT_FLASH_INDEX.md) first.

> [!IMPORTANT]
> **Baseline, Scope & Documentation Authority**
> - **Single Target Baseline**: Sony ZV-E10 `FW 2.03` (`30110_06.2026060501`); the stock `/usr` image SHA-256 is `d9ad99548522727adf140437cc66bbac8e0111bb43eeab4440b8f9370fce4821`. Other firmware versions must not reuse the H8 image or gate fingerprints.
> - **H8 is the only currently recommended hardware solidification path**: `viewUnified4.so` symbol-level `C1/Fn` routing + clean offline `ext2` image + Toolkit Fastboot 5-chunk differential flash. The legacy `check_image.py` / online solidification / `build_prod_image.py` flows still mentioned in [docs/hardware-flashing-and-recovery.md](docs/hardware-flashing-and-recovery.md) and [OPERATIONS_RUNBOOK.md](OPERATIONS_RUNBOOK.md) are historical references only and **must not be mixed with H8**; treat [AGENT_FLASH_INDEX.md](AGENT_FLASH_INDEX.md) as the authoritative H8 procedure.
> - **Showcase page**: [docs/index.html](docs/index.html) can be opened locally as-is and is published via GitHub Pages at `https://hgong0505-cpu.github.io/zve-10/` (repository: `https://github.com/hgong0505-cpu/zve-10`).

**Quick Navigation:** [Showcase](docs/index.html) · [Architecture](docs/architecture.md) · [Methodology](docs/methodology.md) · [H8 Flash Index](AGENT_FLASH_INDEX.md) · [RE Ledger](RE_LEDGER.md) · [Retrospective](docs/new-menu-and-solidify-retrospective.md)

---

## Showcase (Real Hardware Photos)

| Shooting Main UI (Gen 5 Touch OSD) | New Vertical Grouped Menu ("My Menu") | Creative Look Shooting UI (Real Hardware) |
| :---: | :---: | :---: |
| ![Shooting Main UI](docs/assets/demo-shooting-ui.jpg) | ![New Vertical Menu](docs/assets/demo-new-menu.jpg) | ![Creative Look Shooting UI](docs/assets/demo-creative-look-fl.jpg) |

> All photos above were taken on the developer's own white ZV-E10 (FW 2.03). The old README statement that "Creative Looks / LUTs are not yet wired up" is obsolete: **100 film looks across 4 `.zplook` packs (LIRO hardware 3D LUT + YAP hardware grain) plus R80/R82/R83 monitor LUTs, false color, AWB tuning and recording auto-lock are now live on real hardware**; see the capability matrix below and [docs/new-menu-and-solidify-retrospective.md](docs/new-menu-and-solidify-retrospective.md).

---

## Core Technical Breakthroughs

### 1. RAM-Live: Pure-RAM Host Takeover (`appFwBoot_ramlive.so`)

Takes over Gen 5 ASTRA live inside the Gen 4 host process `im.elf` without rewriting `/usr`, without writing `/setting`, and without touching `WBI1`:

- **70-entry modular source manifest**: `tools/build/build_ramlive.py` tracks all 70 pure-RAM modules, enforcing `<= 300` lines per file. The output `prebuilt/armv7/appFwBoot_ramlive.so` (`514,348 B`, `sha256=f3326b8de849ba5d...`, ARMv7 Thumb-2, `e_flags=0x05000002`, `GLIBC <= 2.4`, containing **H10–H21** true STR wake, mechanical shutter/EFCS, full-spec RAW playback, Spot:L tracking & 3× pan / 2× pinch zoom plus **R80–R83** extensions) exports only `astra_ramlive_trigger`.
- **Dedicated 16 MB worker thread stack**: Safely survives all 2,730 `.init_array` global constructors in `appFw.so` (up to 3.28 MB in a single frame), avoiding default small-stack overflow and 32-bit VMA exhaustion in `im.elf`. `__assert_fail` / `abort` are made non-fatal, and `condition_variable::wait` gets a timeout fallback.
- **Zero `/setting` writes with an in-memory config shadow**: `r27_backup.h` intercepts Gen 5 `Backup_nread_multi` and every `Backup_write/sync/reset` GOT slot, so Gen 5 configuration lives only in a RAM shadow and never pollutes the Gen 4 `/setting` factory calibration (`M05` statically verifies zero `/setting` write paths).
- **No on-disk modification to `im.elf` / `libObj.so` / `viewUnified2.so`**: Only in-memory `libMWF.so` COW shadow patching and a bind mount of `/log/astra_g5/share/app` are used; the Gen 4 host, lens communication, touch (`0x026c`) and hardware GLES are handed over seamlessly after `g4_handoff_real_device` quiesces the Gen 4 RM stack in reverse order.
- **Four cross-generation coexistence axioms**: 16 MB dedicated stack; `libObj.so` `.dynstr` anti-symbol-hijacking rename; precise `libIMDB.so` `psid=0x07fb` trimming; and GNU Hash same-length, same-hash symbol isolation (per `manifests/rename_plan.json`, 758 collisions minus 187 identical-code exemptions yields 701 unique renamed symbols across 954 per-file rename entries, eliminating `fault=0x234` vtable crashes).
- **Zero-flash pure-RAM verification**: `tools/flash/ramlive_launch.py` triggers `libJit_ramlive.so` once over the Jiritsu USB channel and supports `self-test` / `stage-booter` / `trigger 1|2|3` / `trigger revert` / `status`, writing nothing to `/usr`, `/setting`, or `WBI1`.

### 2. H8: Lossless Offline Solidification (`viewUnified4.so` Symbol-Level Routing + `ext2` Block-Tree Zero-Copy)

**Why this design is required**: Gen 4 `/usr/lib/libObj.so` (pages `0x11f000` / `0x167000`) and `viewUnified2.so` (page `0x186000`) are compressed inside `nflasha5.bin` (`WBI1`, an LZSS snapshot). On a WBI1 warm boot the kernel overwrites physical memory straight from the snapshot, so on-disk in-place patches stay "invisible". The only truly zero-residency view library is `/usr/lib/viewUnified4.so` (LZSS scan `hits=[]`), which `libObj.so +0x8a032e` `dlopen`s on demand the first time a view key is pressed.

**How H8 works**:

- **Block-tree zero-copy transfer**: Using the `760 B` slack at the end of the 6th directory block `53600` of `/lib` inode `46737` (`size=6144`, 6 directory blocks), the stock `3,287,604 B` `viewUnified4.so` (`ino=46892`, `i_blocks=6450`, 3,225 data blocks) is handed over offline, with zero data blocks copied, to `viewUnified4_orig.so` (`ino=46771`) in the same block group — only the directory entry `rec_len` is split and one inode is added. A `20,040 B` routing shim `viewUnified4_astra.so` is then written at `ino=46892` (adding 21 1 KB blocks: 20 data blocks + 1 single-indirect block).
- **Precise routing across all 83 `View*ToInstance` exports**:
  - `idx=28` (`ViewFnMenuToInstance`) and the other 81 non-trigger views: pass 100% straight through to `viewUnified4_orig.so`, so physical `Fn` opens the stock Gen 4 quick menu instantly;
  - `idx=51` (`ViewPictureProfileToInstance`, bound to shooting `C1` as "Picture Profile"): exclusively triggers `astra_ramlive_trigger()`, entering Gen 5 ASTRA in ~1–2 s after the six Fail-Closed gates;
  - When a gate denies entry, control falls back to the stock Gen 4 view automatically; `/log/astra_state/c1_v4_idx` lets you switch to any other exclusive view in `0..82` except `28` without reflashing.
- **Five 256 KiB differential chunks (1.25 MiB)**: Relative to the stock `300 MiB` `/usr` image, only `28` 1 KB blocks (`28 KiB` dirty) differ across the entire partition, coalesced into `5` 256 KiB chunks:

| Chunk | Physical Offset | Differing 1 KB Blocks | Dirty Size | Purpose |
| :---: | :---: | :--- | ---: | :--- |
| `0` | `0x00000000` | `1, 2` | 2 KiB | Primary superblock free-counter update + group descriptor table (GDT) |
| `209` | `0x03440000` | `53600` | 1 KiB | Splits `rec_len` in the 6th `/lib` directory block to insert `viewUnified4_orig.so -> ino=46771`; `/lib` inode `46737` `size=6144` and block table stay unchanged |
| `480` | `0x07800000` | `122881` | 1 KiB | Block bitmap marking the 21 newly allocated blocks |
| `511` | `0x07fc0000` | `130966..130986` | 21 KiB | 20 data blocks + 1 single-indirect block of the shim |
| `736` | `0x0b800000` | `188418, 188423, 188438` | 3 KiB | Block-group 23 inode bitmap + `ino=46771` taking over the stock 3,225 blocks (`i_blocks=6450`) + `ino=46892` pointing at the new shim (`size=20040, i_blocks=42`) |

- **Dual-path, zero-reboot-loop verification**: Both cold boot (battery pull, `/sbin/init`) and `WBI1` warm boot (`OFF -> ON`) were verified stable on real hardware; `im.elf`, `libObj.so`, and `viewUnified2.so` keep 100% stock SHA-256, and `viewUnified4_orig.so` is byte-for-byte identical to the stock `viewUnified4.so`.

**Key Artifacts & Hash Baselines** (full SHA-256 values in Gate G0):

| Artifact | Path | Size (Bytes) | SHA-256 (first 16) | Notes |
| :--- | :--- | ---: | :--- | :--- |
| RAM-Live booter | `prebuilt/armv7/appFwBoot_ramlive.so` | 514,348 | `f3326b8de849ba5d` | `M01..M09 PASS`; H10–H21 & R80–R83; sole export `astra_ramlive_trigger` |
| H8 routing shim | `prebuilt/armv7/viewUnified4_astra.so` | 20,040 | `3a0da95cd00803c2` | 83 exported symbols; `GLIBC_2.4`; zero ctor disk writes |
| Pure-USB 6-rank TX | `prebuilt/armv7/astra_usb_v4_tx` | 13,032 | `88f7b2da37d8b763` | `/usr ro` `O_DIRECT` 6-rank tear-safe writer (`WBI1` + `WBI_DROPPED/NORM`) |
| H8 target `/usr` image | `build_out/nflasha15_v4shim.bin` | 314,572,800 | `f27687e2eb8354f0` | `V01..V08 PASS`; 5 × 256 KiB differential chunks |
| Stock `/usr` baseline | `firmware/backup/nflasha15.bin` | 314,572,800 | `d9ad99548522727a` | FW 2.03 (`30110_06.2026060501`); `--diff-from` base |
| Stock `WBI1` backup | `firmware/backup/nflasha5.bin` | 62,914,560 | `aa584ec93b17f786` | First 4 bytes `WBI1`; read-only reference, never written by normal flashing |
| Pico Stage1 payload | `tools/flash/hardware/stage1.bin` | 7,636 | `8573b5d1a1e18b0b` | BootROM injection, ABI-paired with `stage2-flash.bin` |
| Stage2 flash driver | `tools/flash/toolkit_fastboot/prebuilt/stage2-flash.bin` | 10,228 | `902ed1050f49c84e` | 1 MiB Sparse + Darwin `0x16` keepalive |

### 3. End-to-End Architecture Diagram

```mermaid
flowchart LR
    subgraph DEV["Stage A · Pure-RAM Zero-Flash Debugging"]
        A1["ramlive_launch.py\nJiritsu USB upload to /log/astra_g5"] --> A2["appFwBoot_ramlive.so\n16MB dedicated stack · 64 modules · zero /setting writes"]
        A2 --> A3["Hardware verification: stills / movie / playback / LUT / wireless"]
    end

    subgraph BUILD["Stage C · H8 Clean Offline Build"]
        B1["build_v4_shim_image.py\nV01..V08 full-image checks"] --> B2["viewUnified4_orig.so ino=46771\n3,287,604 B zero-copy handover"]
        B2 --> B3["viewUnified4_astra.so ino=46892\n20,040 B symbol-level routing shim"]
        B3 --> B4["nflasha15_v4shim.bin\n5 × 256 KiB chunks = 1.25 MiB"]
    end

    subgraph FLASH["Stage C · Gate G0→G6 Safe Flash"]
        C1["Pico open-drain injects stage1.bin\nFastboot 18D1:4EE0"] --> C2["ToolkitFastbootClient\nstage2-flash + Darwin 0x16 keepalive"]
        C2 --> C3["flash_robust.py --diff-from\nwrites only 5 chunks of nflasha15 · 0x2C000 untouched"]
        C3 --> C4["Whole-partition 300 MiB SHA-256\nf27687e2... readback verification"]
    end

    subgraph ROUTE["On-Device Key Routing (first view key after boot)"]
        R0["libObj.so +0x8a032e\ndlopen /usr/lib/viewUnified4.so"] --> R1{"Matching view idx"}
        R1 -->|"idx=28 ViewFnMenuToInstance"| R2["Fn passes to viewUnified4_orig.so\nstock Gen 4 quick menu"]
        R1 -->|"MENU + C1"| R3["Six Fail-Closed gates deny entry\n/tmp_network/s4 locks Gen 4 for this boot"]
        R1 -->|"idx=51 ViewPictureProfileToInstance (single C1)"| R4["astra_ramlive_trigger()\nenters Gen 5 ASTRA in ~1–2 s"]
    end

    A3 -.-> B1
    B4 -.-> C3
    C4 -.-> R0
```

---

## Full-Ecosystem Hardware Capability Matrix

> [!TIP]
> **NOW LIVE: Pico-Free & Zig-Free Pure-USB 4-Step Install & Symmetric Restore (`astra_usb.py`)** — No RP2040 Pico injector and no `ziglang` toolchain required (`prebuilt/armv7/` ships 8 zero-proprietary-byte GPL-3.0 ARMv7 binaries + 4 packs / 100 `.zplook` film looks derived from `nolan2628/ZVE10-Plugin`, with H16 supporting both `WBI1` and `WBI_DROPPED/NORM` baselines). **Important physical prerequisites**: attach an **E-mount lens** before flashing or booting into Gen 5, and always boot in Gen 4 **Still Image (Photo) mode** before pressing `C1` (do **not** press `C1` from Gen 4 Movie or S&Q mode; switch to video/S&Q after entering Gen 5). Run `uv run python astra_usb.py import-gen5 --from <ZV1M2_UNPACKED_DIR>` → `doctor` (bind Zadig `WinUSB` to **both** `054C:0D95` and `054C:0336` on Windows, keep `MAPS_V4_HITS=0` by not pressing `Fn`/`C1` before USB) → `install --confirm` (default `--c1-idx 63` Self-timer during Bracket for single-press `C1` entry in Photo mode, with **H14–H21** true STR wake, mechanical shutter/EFCS, full-spec RAW playback, Spot:L tracking & 3× pan / 2× pinch zoom plus **R80–R83** monitor/AWB extensions) → `restore --confirm`. For AI-assisted pitfall-free flashing, paste the prompt from **[`AGENTS.md`](AGENTS.md)** / **[`CLAUDE.md`](CLAUDE.md)** into Claude Code, Cursor, Codex, or Gemini CLI.

### Cross-Generation Capture Core

| Capability | Hardware Behavior | Key Source / Evidence |
| :--- | :--- | :--- |
| **LIRO TX/RX alignment** | `0x204e` batch init alignment; TX frame `1796 B -> 1695 B` (delete `+0x63c` bytes and shift left to align 171 sub-items) | `r20.h`, `r21_tx.h` |
| **VDF path** | Mute and display paths re-issued in pairs; leaving playback does not black out the viewfinder | `r22_vdf.h`, `r44_pb_sht.h` |
| **Real mechanical shutter / EFCS & zero missed shots (H18v6)** | Aligns AV-CAM `0x4105/0x4099/0x40e3` hardware values with release-priority auto-seeding and removes `0x4049 mask=0x8000` unlock drops for reliable single & burst mechanical/EFCS shooting | `r78_shutter.h`, `r21_tx.h`, `appFwBoot_g4host.c` |
| **Full-spec RAW (`.ARW`) recording & fast playback (H19v2 / H20)** | Fixes cross-gen `0x1006 RawInfo` slot alignment (new `.ARW` files match Sony stock spec), remaps Gen 5 DMM types `0x063b..0x06ff`, and adds `mpr_ReadStillImage` fallback to eliminate freezes and "Unable to display" | `r26_stillrec.h`, `r24_mp5.h`, `r44_pb_sht.h`, `wait.h` |
| **True STR sleep & instant wake in Gen 5 (H15 / H17v5 / H20 / H21)** | Releases Gen 4 UPM queue handles so `OFF` enters true low-power STR sleep (20 s heavy-load flush guard), and `ON` wakes straight into Gen 5 with bridged `InfraInput/InfraTp/egl*DMP/fbrm_sus/res` and zero post-wake VDF slowdown | `r73_remocon.h`, `r24_g4rm.h`, `r37_ui60.h`, `wait.h`, `g4host_bridge_media.h` |
| **Still capture to card** | Gen 5 JPG/RAW stills write to card normally; `mpr::RecordStill` and `DmmMemInfo` stay clean with RAM-only config shadow | `r26_stillrec.h`, `r27_backup.h` |
| **Single-card movie recording** | Record start/stop and single-card write parameter correction | `r28_movierec.h`, `r30_rec.h` |
| **AIF audio stride translation** | Gen4 AVBBC `AudioInfo` (24 B / `0x18`) → Gen5 `libmp5` (64 B / `0x40`) shadow ring translation, suppressing invalid KLV | `r32_aif_shim.h` |
| **UIPC stall elimination** | Bypasses `adf_set/get_mic_directivity`, removing the 3–4 s stall on record start/stop | `r35.h` |
| **Battery level & sleep S1 wake** | Real battery percentage bridged from Gen 4 `UpmWrapper`; half-press `S1` wakes from sleep with blind-shot suppression | `r36_batt.h`, `r77_pwrsave.h`, `r79_wake_orient.h` |
| **Playback: no green edge / no black screen / `Fn` routing** | `sdf_resize_rotate` keeps the YUV `(0x00,0x80,0x80)` pure-black background and native `rotateDegree`; paired `vdf_set_yuv_mute` on exit; `PCM sid >= 0x3f6` out-of-bounds guard; playback `Fn` safely routed to `0x026c` | `r44_pb_sht.h`, `appFwBoot_g4host.c` |

### Imaging & Audio

| Capability | Hardware Behavior | Key Source / Parameters |
| :--- | :--- | :--- |
| **100 film looks + YAP grain** | Derived from `nolan2628/ZVE10-Plugin` (GPL-3.0): LIRO hardware 3D LUT + 24-coefficient color matrix; three-layer architecture streams `2604 B` per look on demand; five-level YAP hardware film grain; prefers SD `B:/ASTRA/luts` with read-only `/log/astra_g5/luts` fallback; 4 `.zplook` packs: `01_default_67.zplook` (67), `02_fuji_12.zplook` (12), `03_arri_10.zplook` (10), `04_vlog_alchemy_11.zplook` (11) | `r72_lut.h`, `r72_lut_hw.h`, `r72_lut_blob.h`, `r72_lut_dec.h`, `r70_sdcore.h` |
| **AWB tuning / RAW bit-depth / Monitor LUTs + False Color / Rec Auto-Lock (R80–R83)** | Derived from `nolan2628/ZVE10-Plugin` (GPL-3.0): RAM-only AWB white/ambience priority & 3-mode RAW bit-depth (default off); 10 LCD-only Log/HLG/Cine monitor curves & exposure false color; record-edge auto AWB/AE lock with CSV/JSONL sidecar logs | `r80_avcam_patch.h`, `r82_monitor.h`, `r83_assist.h` |
| **33-site video oversampling (8 levels)** | Synced from `nolan2628/ZVE10-Plugin` (GPL-3.0): 33 AV-CAM oversampling sites + 8 adjustable modes; OpenGate fully removed and video-to-still race conditions fixed | `r38_og.h`, `r72_hires_tbl.h`, `r37_video.h` |
| **Real-time rear LCD calibration** | Synced from `nolan2628/ZVE10-Plugin` (GPL-3.0): read-only VPH parameter backup via `/dev/mem`, applied on a `640×480 RGBA4444` overlay at an 80 ms cadence; zero `/setting` writes | `r40_cal.h`, `r54_menu_render.h` |
| **Custom WAV shutter sound + 16-level volume** | Real-time WAV → Sony F0 (24 kHz / 32 B blocks) transcode with `<0.5 ms` inline playback; prefers SD `B:/ASTRA/sounds` with `/log/astra_g5/sounds` fallback; 16 menu volume levels `raw=0..15` map to UI `15..0` | `r40_snd.h`, `r40_snd_data.h`, `r43_sdwav.h`, `r75_touch_snd.h`, `r78_shutter.h` |
| **ISO AUTO minimum shutter speed** | Ported from `dino2048/ZV-E10-Mods` and natively integrated into "★ My Menu"; Auto 5 levels plus `1/4000..30"` (18 levels total) | `r74_minss.h`, `r64_mymenu.h` |

### Controls & Wireless Ecosystem

| Capability | Hardware Behavior | Key Source / Parameters |
| :--- | :--- | :--- |
| **60 Hz + zero menu skip + Spot:L tracking + 3× pan / 2× pinch zoom (H14 / H20 / H21)** | Frame thresholds `9900/9901 us` + `16.67 ms` PLL; eliminates native menu double-buffer frame skipping; lowers Spot:L drag slop to `2 px` with full-edge drag lock; adds `3×` zoomed pan gain, symmetric `(d_curr/d_orig)^2` `2×` pinch zoom sensitivity and per-slot multi-touch isolation | `r37_ui60.h`, `r35.h`, `r75_touch_snd.h`, `r38_ui.h`, `r54_menu_render.h` |
| **Native "★ My Menu" (Tab[0]) integration** | 9 extension capabilities natively merged: 8-level oversampling, ISO AUTO min shutter speed, 12 look groups, 26 film looks, 10 intensity/grain levels, shutter sound, calibration, color temperature, restore; dedicated string IDs `0x02ff1000..0x02ff133f` prevent stale labels | `r64_mymenu.h`, `r74_minss.h` |
| **Native hidden hardware menu & custom keys/dials** | Unlocks the ZV-E10 control dial + rear dial / My Dial dual encoders; 106 native hidden hardware menu items and custom key/dial function tables (`model_id=5` permission sync) | `r76_hw_menu.h`, `r76_dial.h` |
| **Wi-Fi 5 GHz dual-band + BLE app / remote closure** | Overrides the CN single-band NVRAM with dual-band `bcm4339_*_05.txt` (2.4G ch1..13 + 5G ch36..48/149..165); zero-leak virtualization of missing ODL modules and BLE pairing pass-through; fixes `0x02b1da70` SSDP broadcast and the `W01` QR page (`0x01b5 -> 0x01b4`); releases the Gen 4 `ObjRemote` queue `0x01690472` to enable phone remote control | `r60_wifi5g.h`, `r60_ble_app.h`, `r61_wireless.h`, `r62_net_menu.h`, `r65_sm_remote.h`, `r67_sm_qr.h`, `r73_remocon.h` |
| **Dual-engine SD / log asset scheduling** | Touches `B:/` only in shooting standby (`sys_mode==2/3`) when not recording and USB is unmounted; background threads never call `appFw` UI functions across threads; `B:/ASTRA/config.ini` (`cfg_ver=4`) persists settings | `r70_sdcore.h`, `r70_seed.h` |

---

## Donate & Support

> This project took many real-hardware test rounds, plenty of bug fixes, and a lot of tokens to get here. If it has been useful to you, scan the QR code to support the author.

<p align="center">
  <img src="docs/assets/donate-wechat.jpg" alt="WeChat Pay donation QR code" width="260">
  &nbsp;&nbsp;&nbsp;
  <img src="docs/assets/donate-alipay.jpg" alt="Alipay donation QR code" width="260">
</p>

<p align="center"><sub>Scan with WeChat / Alipay · Thank you for your support</sub></p>

---

## Safety Guards, PC-Free Escape & RP2040 Pico Recovery

### 1. Runtime PC-Free Escape & Fuse Reset

| Mechanism | Trigger | Effect |
| :--- | :--- | :--- |
| **Lock Gen 4 for this boot** | Hold `MENU` and press `C1` after boot | The six gates recognize the physical rescue key and deny Gen 5, writing a session lock to `/tmp_network/s4` (pure-RAM tmpfs); later single `C1` presses pass through to stock Gen 4 with zero overhead, and a power cycle clears the lock |
| **SD-card offline disable** | Place an empty `ASTRA_OFF` file in the SD-card root | Stays in Gen 4 while the card is inserted (`GATE1B_SD_OFF`); remove the card or file to re-enable |
| **Automatic fuse on repeated failure** | Two consecutive Gen 5 boots without stable frames (`fail_v2 >= 2`) | Fails closed and stays in stock Gen 4; `fail_v2` is atomically cleared once Gen 5 produces stable frames |
| **PC-free one-shot reset** | With a lens attached and camera rebooted in Gen 4 **Still Image (Photo) mode**: hold `PLAY + DELETE` and press `C1`, or place `ASTRA_RESET` in the SD-card root and press `C1` once after boot | Clears `/log/astra_state/fail_v2` and removes the fuse marker, lifting the two-failure fuse without a PC |
| **USB debug-state protection** | Detects a host PC USB data connection at boot | Stays in Gen 4 maintenance mode automatically; a pure power-bank supply does not trip it (can be explicitly overridden via `/log/astra_state/allow_usb_boot`) |

### 2. Hardware Fallback: RP2040 Pico Open-Drain Injection & Fastboot Recovery

When `/usr` is damaged, the system cannot boot, or a cold-boot reboot loop must be broken, an RP2040 Pico injects a BootROM serial payload to enter Fastboot (`18D1:4EE0`), reading and writing eMMC regardless of `/usr`:

**Wiring quick reference (USB-C male 24-pin breakout):**

| Pico Pin | Camera Side | Notes |
| :--- | :--- | :--- |
| `GP28` | `D-` (`A7`) | Open-drain UART TX (**never 3.3 V push-pull**); optional `470Ω` series resistor |
| `GP27` | `D+` (`A6`) via `470Ω` | `10 µs` low reset pulse; `470Ω` mandatory |
| `5V` / `GND` | `VBUS` / `GND` | Camera battery installed and powered on during the injection window |
| `CC1 (A5) + CC2 (B5)` | Tied together via `5.1kΩ` to `GND` | USB-C sink pull-down |
| `GP29` | Not connected | `GP27` and `GP28` are not interchangeable; if `A6/A7` fails, swap the pair to `B6/B7` |

**Firmware & toolchain:**

- Firmware source: `tools/flash/toolkit_fastboot/pico/firmware/zve10_pico_od_reset` (handshake identity `zve10_uart_od 15`; compilation **must** pass `-DOPEN_DRAIN`, enforced by `#error` in the source).
- Build (Arduino-Pico `rp2040:rp2040` core; environment in [tools/flash/toolkit_fastboot/pico/README.md](tools/flash/toolkit_fastboot/pico/README.md)):

```powershell
arduino-cli compile --fqbn rp2040:rp2040:rpipico `
  --build-property build.extra_flags=-DOPEN_DRAIN `
  --output-dir build_out/pico `
  tools/flash/toolkit_fastboot/pico/firmware/zve10_pico_od_reset
```

- Hold `BOOTSEL` while connecting the Pico and drag the resulting `.uf2` onto the `RPI-RP2` volume.
- Dynamically probe the serial port and verify the open-drain handshake (never hardcode `COM7`/`COM12`; skip motherboard `COM1`):

```powershell
uv run --with pyserial python tools/flash/toolkit_fastboot/pico/inspect_pico.py --port <PICO_PORT>
```

**Inject `stage1.bin` to enter Fastboot:**

```powershell
uv run --with pyserial python tools/flash/hardware/inject_payload.py `
  --port <PICO_PORT> `
  --file tools/flash/hardware/stage1.bin `
  --duration 15 `
  --record-gap 0.002
```

Once you see one ~`0.4 s` long LED flash followed by short flashes every 2 s, unplug the 24-pin breakout immediately and, within 30 s, connect the camera directly to a rear motherboard USB port with a normal USB-C data cable; wait for `18D1:4EE0` to enumerate.

**Windows `libusbK` & `bootstrap.py` fix highlights:**

- Use [Zadig](https://zadig.akeo.ie/) to bind `18D1:4EE0` (Fastboot) to **`libusbK`** (or `WinUSB`); avoid hubs and front-panel splitters.
- `tools/flash/toolkit_fastboot/host/bootstrap.py` fixes the Windows issue where a raw `GET_CONFIGURATION` control transfer triggered `[Errno 32] Pipe error` and permanently wedged `stage1`'s bulk state machine: the `win32` branch now uses `dev.get_active_configuration()` / `set_configuration(1)` before `claim_interface`.
- `ToolkitFastbootClient` verifies the `stage1` ABI automatically and loads `stage2-flash.bin`, activating **Darwin `0x16` hardware watchdog keepalive** on entry to eliminate the ~4-minute auto reset.

**Full factory `/usr` restore (~1 min 18 s; measured 1 min 19 s):**

```powershell
uv run --with pyusb --with libusb-package python tools/flash/flash_robust.py `
  --image firmware/backup/nflasha15.bin `
  --flash `
  --reset-progress
```

This writes the full 300 MiB (314,572,800 B) factory image and automatically performs a whole-partition `fetch` SHA-256 readback verification (~42 s write + 37 s verify, digest `d9ad99548522727adf140437cc66bbac8e0111bb43eeab4440b8f9370fce4821`), with the `0x2C000` `WBI1` sector hard-locked against writes. Full restore of the official factory `/usr` must uniformly use `flash_robust.py --image firmware/backup/nflasha15.bin --flash --reset-progress` (automatically verifies against the true SHA-256 of the local factory image; note: `restore_factory_pure.py` hardcodes the old base-image hash `cb15bc41...` and will report a hash mismatch under the `30110_06.2026060501` baseline, so it is not recommended for direct use).

**Tiered failure handling:**

| Symptom | Action / Command |
| :--- | :--- |
| Differential flash disconnected mid-way, block state unknown | Never keep running `--diff-from` blindly; switch to a full write of the target image: `flash_robust.py --image build_out/nflasha15_v4shim.bin --reset-progress --flash` (~40 s) |
| Need 100% stock factory `/usr` | `flash_robust.py --image firmware/backup/nflasha15.bin --flash --reset-progress` (automatically verifies against the true SHA-256 of the local factory image; note: `restore_factory_pure.py` hardcodes the old base-image hash `cb15bc41...` and will report a hash mismatch under the `30110_06.2026060501` baseline, so it is not recommended for direct use) |
| No response with battery inserted, chassis LED off (`0x2C000` `WBI1` header damaged) | Inject `stage1.bin` via Pico into Fastboot, then run `uv run --with pyusb --with libusb-package python tools/flash/restore_wbi_auto.py` (writes back only the 512 B factory `WBI1` header and verifies by readback) |
| Read-only check of current partitions and `WBI1` state | `uv run --with pyusb --with libusb-package python tools/flash/probe_state.py` |

---

## Standardized Reproduction Path (Quickstart)

### Prerequisites

| Input / Tool | Source / Notes | Local Location |
| :--- | :--- | :--- |
| **ZV-E10 FW 2.03 firmware package** | [Sony official download page](https://www.sony.com/electronics/support/e-mount-body-zv-e-series/zv-e10/downloads) | Any local directory (e.g. `Update_ZVE10V203.dmg`) |
| **Your own stock `nflasha15.bin` / `nflasha5.bin`** | Dumped from a legally owned ZV-E10 (see [docs/firmware-extraction.md](docs/firmware-extraction.md)) | `firmware/backup/` (git-ignored) |
| **ZV-1M2 (Gen 5 ASTRA) unpacked tree** | Unpacked from a legally owned ZV-1M2 official firmware, containing `lib/` and `share/app/` | Any local directory, e.g. `D:\fw\zv1m2_unpacked` |
| **Python 3.10+ / `uv`** | [`uv`](https://docs.astral.sh/uv/) resolves `pyelftools`, `capstone`, `pyusb`, `libusb-package`, `pyserial`, `pycryptodome`, `ziglang`, etc. from `pyproject.toml` | Host machine |
| **WSL2 (optional)** | Needed by Stage B for `prepare_astra_qemu.sh` to pack `astra.cpio` and run QEMU | Host machine |
| **RP2040 Pico + USB-C 24-pin breakout + resistors** | Hardware fallback for first-time solidification and recovery (wiring above) | Hardware |
| **Zadig** | Binds `18D1:4EE0` to `libusbK` / `WinUSB` on Windows | Host machine |

> Local non-proprietary payload note: `tools/flash/camtool/payload/libJit_exec.so`, `payload/luts/*.zplook`, and `payload/sounds/*.wav` are assets required by Stage A self-test and hardware verification. Because `.gitignore` ignores `*.so` / `*.bin`, a fresh clone must rebuild them locally: `libJit_exec.so` is wrapped by `tools/flash/camtool/build_exec_payload.py` (first assemble `payload/jit_exec_v11.s` into `payload/jit_exec_v11.bin`); the default shutter-sound WAVs can be regenerated with `uv run python tools/build/gen_default_sounds.py`; the 3 `.zplook` packs live in `payload/luts/` (generated and verified by `tools/build/gen_sd_lut_packs.py` from a local ZVE10-Plugin source tree).

### Stage 0: Prepare Firmware Inputs

```powershell
uv run python tools/build/prepare_inputs.py `
  --gen4-image firmware/backup/nflasha15.bin `
  --gen5-root <path_to_unpacked_ZV1M2>
```

The script extracts the Gen 4 host and chassis libraries into `firmware/gen4/` and organizes the Gen 5 core libraries plus 232 UI assets into `firmware/gen5/`; if the local `/lib/libIMDB.so` is the 37,204 B firmware variant it is extracted as `libIMDB_fw_37204.so` automatically (or pass `--gen4-fw-imdb` explicitly). See [docs/firmware-extraction.md](docs/firmware-extraction.md) and [firmware/README.md](firmware/README.md).

### Stage A: Pure-RAM Zero-Flash Verification (`ramlive_launch.py`)

With the camera booted normally (stock Gen 4 UI) and connected over USB (MSC/Jiritsu channel available):

```powershell
# 0. If firmware/gen5/lib/libOb5.so and libmp5.so have not been produced yet, run the SONAME rewrite first (build_ramlive.py depends on those names)
uv run --with pyelftools python tools/build/p2_patch_soname.py

# 1. Build the pure-RAM artifacts (appFwBoot_ramlive.so / libJit_ramlive.so / ramlive_rss_probe) and run M01..M09 offline checks
uv run --with ziglang --with pyelftools python tools/build/build_ramlive.py

# 2. Host-side offline self-test (RML01..RML06)
uv run python tools/flash/ramlive_launch.py self-test

# 3. Idempotently sync the /log/astra_g5 booter, fallback LUT packs and default shutter sounds (zero writes to /usr /setting WBI1)
uv run python tools/flash/ramlive_launch.py stage-booter

# 4. Staged pure-RAM trigger: 1=probe+MWF COW+MS_BIND, 2=load 6 libs and 2730 ctors, 3=explicit handoff and light up the panel
uv run python tools/flash/ramlive_launch.py trigger 1
uv run python tools/flash/ramlive_launch.py trigger 2
uv run python tools/flash/ramlive_launch.py trigger 3 --confirm

# 5. Read-only status and ramlive.log collection
uv run python tools/flash/ramlive_launch.py status
```

- `trigger revert` (Stage 9) reverts the in-memory COW / bind mount **before** the Gen 5 libraries are loaded in Stage 2/3; once Gen 5 libraries are loaded, simply power-cycle to return to stock.
- Every new feature should first pass real-hardware stability verification in this stage (power cycle, sleep/wake, playback, stills/movie, orientation switching) before considering Stage C solidification.

### Stage B: QEMU (`-M zve10`) Web UI Emulation

Prerequisites (`-M zve10`-capable QEMU 11.1.2, Sony ARM Linux kernel `Image`, baseline `initramfs-ui`) are documented in [docs/qemu-prerequisites.md](docs/qemu-prerequisites.md). The default work directory is `~/zve10-qemu/work`, overridable via `ZVE10_QEMU_WORK`.

```powershell
# 1. Gen 4 host preprocessing plus Gen 5 SONAME / symbol isolation
uv run --with pyelftools python tools/build/patch_im_elf.py
uv run --with pyelftools python tools/build/patch_mwf_shadow.py
uv run --with pyelftools python tools/build/patch_libobj.py
uv run --with pyelftools python tools/build/p2_patch_soname.py
uv run --with pyelftools python tools/build/batch_rename_g5.py

# 2. Cross-compile the QEMU-target boot shim and symbol stubs
uv run --with ziglang --with pyelftools python tools/build/build_libobjshim.py
uv run --with ziglang --with pyelftools python tools/build/build_appfwboot.py --target qemu

# 3. Generate the QEMU-specific libIMDB (prefers the 37,204 B firmware variant; see the note below for the 37,044 B dump variant)
uv run python tools/build/generate_hybrid_imdb.py --variant fw
uv run python tools/qemu/patch_imdb_qemu_fw.py

# 4. Pack astra.cpio inside WSL and launch the browser touch console
wsl -e bash tools/qemu/prepare_astra_qemu.sh
.\tools\qemu\start-astra-web.ps1 -Port 8765 -OpenBrowser
```

- If only the 37,044 B dump `libIMDB` is available, replace step 3 with `uv run python tools/build/generate_hybrid_imdb.py --variant dump` followed by `uv run python tools/qemu/patch_imdb_qemu_fw.py --src build_out/libIMDB_g5.so --out build_out/libIMDB_qemu_astra.so`.
- Open `http://127.0.0.1:8765/` in a browser for pointer click/drag touch, physical keys, cold-boot mode routing (`-BootMode menu|shooting|normal`), and live serial logs; output is a **640×480 Morton Z-order RGBA4444** software-rasterized framebuffer.

### Stage C: H8 Offline Image Build + Gate G0→G6 Safe 5-Chunk Flash

#### C.1 Build the H8 Target Image (offline, no camera attached)

```powershell
# If firmware/gen5/lib/libOb5.so and libmp5.so have not been produced yet, run the SONAME rewrite first
uv run --with pyelftools python tools/build/p2_patch_soname.py

# Compile appFwBoot_ramlive.so + viewUnified4_astra.so and build the clean ext2 image from the stock nflasha15.bin
# Built-in V01..V08 checks cover build_ramlive.py M01..M09, ext2 fsck, WBI1 zero-conflict and stock hash matching
uv run --with ziglang --with pyelftools python tools/build/build_v4_shim_image.py
```

Expected artifacts: `build_out/appFwBoot_ramlive.so` (514,348 B), `build_out/viewUnified4_astra.so` (20,040 B), and `build_out/nflasha15_v4shim.bin` (314,572,800 B, 5 differential 256 KiB chunks), ending with `PASS | V01..V08 校验完成 (失败=[])`.

#### Gate G0: Host Offline Artifact Hashes & Dry-Run Precheck (no camera)

```powershell
$env:PYTHONUTF8 = "1"
@'
import hashlib
from pathlib import Path

EXPECTED = {
    "firmware/backup/nflasha15.bin": (314572800, "d9ad99548522727adf140437cc66bbac8e0111bb43eeab4440b8f9370fce4821"),
    "build_out/nflasha15_v4shim.bin": (314572800, "f27687e2eb8354f0d9b845d01a814ad9a41030d6de9ac0db03868f04dcccc83f"),
    "build_out/viewUnified4_astra.so": (20040, "3a0da95cd00803c2ac215759720c698d5759eb8df12dfede0e1f883d2dd0888d"),
    "prebuilt/armv7/appFwBoot_ramlive.so": (514348, "f3326b8de849ba5deb5d4e3574a2699db22ab426f576318105ca4f2116190e10"),
    "tools/flash/hardware/stage1.bin": (7636, "8573b5d1a1e18b0b71269d3f163f9fec56ecbbd9544693a5b73687968bab9f19"),
}
for rel, (exp_sz, exp_sha) in EXPECTED.items():
    p = Path(rel)
    assert p.is_file(), f"MISSING: {rel}"
    b = p.read_bytes()
    got = hashlib.sha256(b).hexdigest()
    assert len(b) == exp_sz and got == exp_sha, f"MISMATCH {rel}: size={len(b)} sha={got}"
    print(f"[OK] {rel} ({len(b):,} B) sha256={got[:16]}...")

wbi = Path("firmware/backup/nflasha5.bin")
assert wbi.is_file() and wbi.stat().st_size == 62914560 and wbi.read_bytes()[:4] == b"WBI1"
print("[OK] firmware/backup/nflasha5.bin WBI1 backup verified")
'@ | uv run python -

uv run --with pyusb --with libusb-package python tools/flash/flash_robust.py `
  --image build_out/nflasha15_v4shim.bin `
  --diff-from firmware/backup/nflasha15.bin `
  --reset-progress --dry-run
```

**Pass criteria**: every hash assertion passes, and `--dry-run` prints `与 nflasha15.bin 相比 5 个块不同` and `将写入 5 块 = 1.2 MiB (5 次 Sparse 传输)` (the 5 × 256 KiB blocks are 1.25 MiB in total).

#### Gate G1: Camera Physical Preconditions

- **E-mount lens attached**, camera set to Gen 4 **Still Image (Photo) mode**, and battery at least 2 bars (≥ 50%).
- In the stock Gen 4 menu, set **Custom Key (Shooting) → `C1` to "Picture Profile"** (corresponding to `idx=51` `ViewPictureProfileToInstance`); physical `Fn` always stays on `idx=28` `ViewFnMenuToInstance` native passthrough to the Gen 4 quick menu. Cycle `OFF -> ON` once to save the binding.
- Optional: with the camera booted in Gen 4 USB mode, idempotently re-run `uv run python tools/flash/ramlive_launch.py stage-booter`; all `[SKIP]` lines confirm `/log/astra_g5` assets are consistent (~5 s).

#### Gate G2: Dynamically Probe the Pico Port and Inject `stage1.bin` into Fastboot (`18D1:4EE0`)

Wire the Pico and 24-pin breakout as in the wiring table and insert the battery; make sure the camera is `ON` within the 15 s injection window (with GP27 reset-pulse wiring you may switch from `OFF` to `ON` inside the window).

```powershell
# 1. Dynamically enumerate non-ACPI serial ports and verify the zve10_uart_od 15 handshake
@'
import sys
from serial.tools import list_ports
sys.path.insert(0, "tools/flash/hardware")
from inspect_pico import Link

found = None
for p in list_ports.comports():
    if "ACPI" in (p.hwid or "").upper():
        continue
    try:
        lk = Link(p.device)
        ver = lk.exchange(1)
        st = lk.status()
        lk.serial.close()
        print(f"[CANDIDATE] {p.device}: desc={p.description} ver={ver!r} status={st}")
        if ver == b"zve10_uart_od 15":
            found = p.device
    except Exception as e:
        print(f"[SKIP] {p.device}: {e}")
assert found, "No Pico serial port running zve10_uart_od 15 detected!"
print(f"PICO_PORT={found}")
'@ | uv run --with pyserial python -

# 2. Inject stage1.bin over serial for 15 s (replace <PICO_PORT> with the port found above)
uv run --with pyserial python tools/flash/hardware/inject_payload.py `
  --port <PICO_PORT> `
  --file tools/flash/hardware/stage1.bin `
  --duration 15 `
  --record-gap 0.002
```

After one ~`0.4 s` long flash followed by short flashes every 2 s, unplug the 24-pin breakout immediately and switch within 30 s to a normal USB-C data cable plugged directly into a rear motherboard USB port:

```powershell
@'
import time, usb.core, libusb_package
be = libusb_package.get_libusb1_backend()
for i in range(30):
    dev = usb.core.find(idVendor=0x18d1, idProduct=0x4ee0, backend=be)
    if dev is not None:
        print(f"[OK] Fastboot 18D1:4EE0 enumerated ({i}s)")
        raise SystemExit(0)
    time.sleep(1)
raise SystemExit("FAIL: Fastboot 18D1:4EE0 not detected (check the USB cable or the Zadig WinUSB/libusbK driver)")
'@ | uv run --with pyusb --with libusb-package python -
```

#### Gate G3: Fastboot Read-Only Baseline Hard Gate (always via `ToolkitFastbootClient`)

```powershell
@'
import struct, sys
from pathlib import Path
sys.path.insert(0, "tools/flash")
from toolkit_session import ToolkitFastbootClient

fac_wbi = Path("firmware/backup/nflasha5.bin").read_bytes()[:512]
c = ToolkitFastbootClient()
try:
    c.connect(timeout=30.0, allow_writer=True, verbose=True)
    parts = c.get_partitions()
    assert parts.get("nflasha15", (0, 0, 0))[:2] == (0x16C000 * 512, 314572800), f"Bad nflasha15: {parts.get('nflasha15')}"
    assert parts.get("nflasha5", (0, 0, 0))[0] == 0x2C000 * 512, f"Bad nflasha5: {parts.get('nflasha5')}"

    wbi = c.fetch_exact("nflasha5", 0, 512)
    assert wbi == fac_wbi, f"WBI1 header mismatch! head={wbi[:16].hex()}"
    print("[OK] nflasha5 (0x2C000) WBI1 header 512B == factory backup 100%")

    sb = c.fetch_exact("nflasha15", 1024, 1024)
    inodes, blocks, _, free_b, free_i = struct.unpack_from("<5I", sb, 0)
    magic, state = struct.unpack_from("<HH", sb, 56)
    print(f"[SB] magic=0x{magic:04x} state={state} blocks={blocks} inodes={inodes} free_b={free_b} free_i={free_i}")
    assert magic == 0xEF53 and blocks == 243264 and inodes == 60960, "Unexpected ext2 geometry!"
    if (free_b, free_i) == (10999, 59938):
        print("PASS | BASELINE_FACTORY_CONFIRMED (safe to run the 5-chunk --diff-from differential flash)")
    elif (free_b, free_i) == (10978, 59937):
        print("INFO | ALREADY_V4SHIM_SUPERBLOCK (target superblock already on device; run the full fetch_sha256 check)")
    else:
        raise RuntimeError(f"Unknown baseline fingerprint (free_b={free_b}, free_i={free_i}): --diff-from forbidden, use a full flash without --diff-from!")
finally:
    c.close()
'@ | uv run --with pyusb --with libusb-package python -
```

**Pass criteria**: `PASS | BASELINE_FACTORY_CONFIRMED` with a 100% matching `WBI1` 512 B header is required before carrying `--diff-from` into G4. On `ALREADY_V4SHIM_SUPERBLOCK`, skip G4 and run the G5 whole-partition SHA-256 instead. On any other fingerprint, drop `--diff-from` and run a full flash (~40 s) or restore factory.

#### Gate G4: Run the 5-Chunk (1.25 MiB) Differential Flash + Automatic Byte-for-Byte Readback

```powershell
$env:PYTHONUTF8 = "1"
uv run --with pyusb --with libusb-package python tools/flash/flash_robust.py `
  --image build_out/nflasha15_v4shim.bin `
  --diff-from firmware/backup/nflasha15.bin `
  --reset-progress `
  --flash
```

**Pass criteria**: prints `回读逐字节校验 100% 一致！(5 段, ...)` and `刷写完成：写入 1.25 MiB`, with exit code `0`.

#### Gate G5: Post-Flash Whole-Partition 300 MiB SHA-256 Confirmation & Clean Exit

```powershell
@'
import sys
from pathlib import Path
sys.path.insert(0, "tools/flash")
from toolkit_session import ToolkitFastbootClient

EXP_A15 = "f27687e2eb8354f0d9b845d01a814ad9a41030d6de9ac0db03868f04dcccc83f"
fac_wbi = Path("firmware/backup/nflasha5.bin").read_bytes()[:512]
c = ToolkitFastbootClient()
try:
    c.connect(timeout=30.0, allow_writer=True, verbose=True)
    got_sha = c.fetch_sha256(
        "nflasha15",
        314572800,
        progress_cb=lambda got, tot: print(f"  [fetch] {got // 1048576}/300 MiB", flush=True) if got == tot or got % (64 * 1048576) == 0 else None,
    )
    print(f"nflasha15 readback sha256 = {got_sha}")
    assert got_sha == EXP_A15, f"SHA256 mismatch! got={got_sha} exp={EXP_A15}"
    wbi = c.fetch_exact("nflasha5", 0, 512)
    assert wbi == fac_wbi, "WBI1 header unexpected change!"
    print("PASS | FULL_300MB_NFLASHA15_AND_WBI1_100%_VERIFIED")
finally:
    c.close()
'@ | uv run --with pyusb --with libusb-package python -
```

After `PASS | FULL_300MB_NFLASHA15_AND_WBI1_100%_VERIFIED`: **unplug all USB / Pico cables → switch the camera `OFF` → remove the battery for 5 s and reinsert it before powering on**.

#### Gate G6: Hardware Cold / Warm Dual-Path Acceptance Matrix

> When testing single-`C1` Gen 5 entry, ensure an **E-mount lens is attached**, unplug the computer USB data cable, and boot in Gen 4 **Still Image (Photo) mode** (do not press `C1` from Gen 4 Movie or S&Q mode).

| # | Test Path | User Action | Expected Result (Pass Criteria) |
| :---: | :--- | :--- | :--- |
| 1 | **First cold boot into Gen 4** | Unplug cables, reinsert battery, switch `ON` | Boots straight into stock Gen 4 live view with zero reboots; if `C1` is not bound yet, set shooting `C1` to "Picture Profile" and cycle `OFF -> ON` once to save through a normal warm boot |
| 2 | **WBI1 warm boot · `Fn` passthrough** | Normal `OFF -> ON` boot, press physical `Fn` | Opens the stock Gen 4 bottom quick menu instantly (`idx=28` passes to `viewUnified4_orig.so`, no delay, no accidental Gen 5 entry) |
| 3 | **WBI1 warm boot · `MENU+C1` locks Gen 4** | Hold `MENU` and press `C1` | Shows the stock Gen 4 "Picture Profile" and writes a session lock to pure-RAM `/tmp_network/s4`; subsequent single `C1` presses stay in Gen 4 until power-off |
| 4 | **WBI1 warm boot · single `C1` enters Gen 5** | Cycle `OFF -> ON` (USB unplugged), press `C1` once | Smoothly enters Gen 5 ASTRA UI in ~1–2 s; single-tap touch works, playback enter/exit has no black screen, `Fn` in playback does not crash, half-press `S1` wakes from sleep |
| 5 | **Battery-pull cold-boot stability** | Power `OFF` → pull battery for 10 s → reinsert and switch `ON` | `/sbin/init` cold boot has zero watchdog reboot loops, reaches Gen 4 live view stably, and single `C1` enters Gen 5 ASTRA normally |

---

## Documentation & AI Skills Index

- **Showcase & Core Documents**:
  - [docs/index.html](docs/index.html) — Open-source showcase page (ZH / EN toggle, interactive key-routing simulator, 5-chunk physical map and Gate stepper)
  - [AGENT_FLASH_INDEX.md](AGENT_FLASH_INDEX.md) — H8 automated flash execution index (Gate G0→G6, redlines, PC-free escape; **current authority**)
  - [RE_LEDGER.md](RE_LEDGER.md) — Reverse-engineering evidence ledger (confirmed facts, H8 flashed state, H9 hypotheses, dead ends)
  - [docs/architecture.md](docs/architecture.md) — 4 system architecture diagrams and component map
  - [docs/methodology.md](docs/methodology.md) — Four cross-generation engineering axioms and RE methodology
  - [docs/new-menu-and-solidify-retrospective.md](docs/new-menu-and-solidify-retrospective.md) — Complete retrospective of the R37–R79 menu fixes and the WBI1 solidification investigation
  - [docs/firmware-extraction.md](docs/firmware-extraction.md) — Firmware extraction and baseline verification tutorial
  - [docs/qemu-prerequisites.md](docs/qemu-prerequisites.md) — QEMU `-M zve10` and kernel prerequisite setup
  - [firmware/README.md](firmware/README.md) — `firmware/` local input placeholder notes
  - [docs/hardware-flashing-and-recovery.md](docs/hardware-flashing-and-recovery.md) — Historical flashing/sandbox/recovery notes (still mentions the legacy `check_image.py` flow; **historical reference only, must not be mixed with H8**)
  - [OPERATIONS_RUNBOOK.md](OPERATIONS_RUNBOOK.md) / [docs/OPERATIONS_RUNBOOK.md](docs/OPERATIONS_RUNBOOK.md) — Historical operations runbook
  - [THIRD_PARTY_NOTICES.md](THIRD_PARTY_NOTICES.md) — Third-party components, upstream derivatives, and license attribution
  - [CITATION.cff](CITATION.cff) — Project citation and upstream attribution metadata
- **Upstream Fastboot Documentation**:
  - [tools/flash/toolkit_fastboot/README.md](tools/flash/toolkit_fastboot/README.md) — Toolkit Fastboot protocol and toolchain overview
  - [tools/flash/toolkit_fastboot/pico/README.md](tools/flash/toolkit_fastboot/pico/README.md) — Pico open-drain sender firmware build and usage
  - [tools/flash/toolkit_fastboot/docs/hardware.md](tools/flash/toolkit_fastboot/docs/hardware.md) — Hardware wiring and LED status
  - [tools/flash/toolkit_fastboot/docs/long-session.md](tools/flash/toolkit_fastboot/docs/long-session.md) — Darwin `0x16` long-session keepalive
- **Built-in AI Agent Skills (`.agents/skills/`)**:
  - [`zve10-astra-overview`](.agents/skills/zve10-astra-overview/SKILL.md) — Project overview and task routing
  - [`zve10-astra-qemu`](.agents/skills/zve10-astra-qemu/SKILL.md) — QEMU build, software rasterizer and Web touch debugging
  - [`zve10-astra-porting`](.agents/skills/zve10-astra-porting/SKILL.md) — USB sandbox, image building, differential flashing and recovery
  - [`zve10-astra-methodology`](.agents/skills/zve10-astra-methodology/SKILL.md) — Cross-generation symbol isolation, stack-frame analysis and crash triage

---

## Acknowledgements

This project builds on the following open-source research and engineering efforts. Our thanks go to the upstream authors and communities:

- [nolan2628/ZVE10-Astra-Public](https://github.com/nolan2628/ZVE10-Astra-Public) (GPL-3.0) — Upstream baseline architecture and early cross-generation porting engineering (including the `camtool` upstream; see [CITATION.cff](CITATION.cff)).
- [nolan2628/ZVE10-Plugin](https://github.com/nolan2628/ZVE10-Plugin) (GPL-3.0) — Upstream source of the 4 `ZPLOOK01` film look packs (100 looks: `01_default_67.zplook`, `02_fuji_12.zplook`, `03_arri_10.zplook`, `04_vlog_alchemy_11.zplook`), LIRO hardware 3D LUT / color matrix hook and SHM ABI (`r72_lut_blob.h` / `r72_lut_hw.h` / `r72_lut.h` / `r72_lut_dec.h`), 33-site video oversampling tables (`r72_hires_tbl.h` / `r38_og.h`), rear LCD VPH calibration fixes (`r40_cal.h`), and AWB/RAW bit-depth/monitor LUT/false color/auto-lock (`r80_avcam_patch.h` / `r82_monitor.h` / `r83_assist.h`).
- [dino2048/zv-e10-toolkit](https://github.com/dino2048/zv-e10-toolkit) (MIT) — Sony mirrorless Fastboot protocol, `stage1.bin` / `stage2-flash.bin` 1 MiB Sparse flashing, and Darwin `0x16` hardware keepalive.
- [dino2048/ZV-E10-Mods](https://github.com/dino2048/ZV-E10-Mods) (GPL-3.0) — Source of the ISO AUTO minimum shutter speed port (`r74_minss`).
- [chocotan/zve10-qemu](https://github.com/chocotan/zve10-qemu) — QEMU `-M zve10` machine model and ZV-E10 emulation environment.
- [DavidBuchanan314/ILCE-7M4-RE](https://github.com/DavidBuchanan314/ILCE-7M4-RE) — Sony Gen4/Gen5 reverse-engineering research and firmware unpacking support.
- [erlla/sony-a7m4-custom-firmware](https://github.com/erlla/sony-a7m4-custom-firmware) — Custom firmware, flashing workflows, and custom LUT training.
- [751K/sony-look-bridge](https://github.com/751K/sony-look-bridge) — Creative Look `FL`/`VV` extraction and cross-model bridging.

Other third-party components (`ma1co/Sony-PMCA-RE`, `ma1co/fwtool.py`, `chocotan/a7c2-qemu`, etc.) and their licenses are listed in [THIRD_PARTY_NOTICES.md](THIRD_PARTY_NOTICES.md).

---

## License

This repository as a whole (code, scripts, `prebuilt/armv7/` binaries, `.zplook` look packs, and documentation) is licensed under the **[GNU General Public License v3.0 (GPL-3.0)](LICENSE)**. Any derivative work must preserve original copyright and attribution notices (see [CITATION.cff](CITATION.cff) and [THIRD_PARTY_NOTICES.md](THIRD_PARTY_NOTICES.md)) and be distributed under GPL-3.0; bundled permissive third-party components (such as MIT-licensed `Sony-PMCA-RE` and `zv-e10-toolkit`) retain their own notices. This is an independent open-source research project, not affiliated with Sony Group Corporation, and it does not contain or distribute any Sony proprietary firmware, images, or UI assets.
