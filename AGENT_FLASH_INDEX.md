# ZV-E10 ASTRA Gen5 新固化方案：Agent 自动刷入执行索引 (`AGENT_FLASH_INDEX.md`)

> **适用机型与固件**：Sony ZV-E10 · 系统固件 `v2.03` (`30110_06.2026060501`)  
> **方案代号**：H8 — `viewUnified4.so` (`ino=46892`) 符号级 `C1/Fn` 分流 + 块树零拷贝离线洁净 `ext2` 差量固化  
> **工作区绝对根目录**：`C:\Users\Administrator\.gemini\antigravity\scratch\ZVE10-Astra-Bundle\ZVE10-Astra-Public`  
> **当前进度快照（2026-12-18）**：**Stage 1（开机 USB 态清理旧残留 + `/log/astra_g5` 全资产哈希校验同步 + `fail_v2=0` 重置）已实测完成**（作业 `job-20261218-043610-044-5cc980`, `exitCode=0`）；当前仅待执行 **Stage 2（Fastboot `18D1:4EE0` 5 分片 1.25 MiB 差量刷入与双路径验收）**。

---

## 0. Agent 启动必读：工作目录与当前真机基线

1. **强制切换工作目录（防旧账本误导）**：
   - 部分 MCP 服务默认进程目录在 `C:\Users\Administrator\mcp-superassistant`（该目录下有一份废弃的 20 行旧账本，**严禁读取**）。
   - 所有命令必须先显式切换到：`C:\Users\Administrator\.gemini\antigravity\scratch\ZVE10-Astra-Bundle\ZVE10-Astra-Public`，并设置环境变量 `$env:PYTHONUTF8 = "1"`。
2. **已完成的 Stage 1 真机实测状态（无需重复在线修改）**：
   - `/dev/nflasha5` 起始 512 字节 `WBI1` 引导头已回读比对：`magic = b'WBI1'`，与 `firmware/backup/nflasha5.bin[:512]` **逐字节一致**。
   - `/usr` (`/dev/nflasha15`) 处于纯净原厂只读基线，4 项核心文件实测 SHA-256 如下：
     - `/usr/bin/im.elf`：`3fd399b62b468c0302b370362378a3719df6b7d68ff9f6e1c09312a84beeabbf`
     - `/usr/lib/libObj.so`：`cfdc59b94fa56116e9d99154ca03a2c1aaf6039dd272679b78b0b76e21c722ac`
     - `/usr/lib/viewUnified2.so`：`bdf0690fbeef898bba1114c5804e88fdb437b5e31598eac32df05925504f6e1a`
     - `/usr/lib/viewUnified4.so`：`ed8b50adec8192879611f300157cd03d57290e0e1ee636bcaea10fd4c560d41a`
   - `/log` 与 `/tmp` 旧固化残留（旧 `c1.so`、`/log/astra_backup`、旧崩溃日志、`/tmp/astra_ramlive/*`、`/tmp_network/{s4,c1}`）已全部清除；`/log/astra_state/fail_v2` 已置 `0`；`/log/astra_g5` 下 6 个五代核心库、232 项 UI 资源、`cn_wIcon.ttf`、`appFwBoot_ramlive.so` (`b897e995...`) 及 `luts/sounds` 兜底包均已 SHA-256 校验就绪。

---

## 1. 核心文件索引与强校验清单（刷前必核）

Agent 在发起任何硬件写操作前，必须离线校验以下文件的路径、字节大小与 SHA-256：

| 角色 | 相对路径 | 精确大小 (Bytes) | SHA-256 / 关键指纹 | 用途与注意事项 |
| :--- | :--- | ---: | :--- | :--- |
| **原厂 `/usr` 基线镜像** | `firmware/backup/nflasha15.bin` | `314,572,800` | `d9ad99548522727adf140437cc66bbac8e0111bb43eeab4440b8f9370fce4821` | 只读基准（`--diff-from`）与救砖还原底包；ext2 超级块 `blocks=243264, inodes=60960, free_b=10999, free_i=59938` |
| **新方案目标 `/usr` 镜像** | `build_out/nflasha15_v4shim.bin` | `314,572,800` | `f27687e2eb8354f0d9b845d01a814ad9a41030d6de9ac0db03868f04dcccc83f` | 离线洁净构建产物（`V01..V08 PASS`）；ext2 超级块 `blocks=243264, inodes=60960, free_b=10978, free_i=59937` |
| **分流垫片 ELF** | `build_out/viewUnified4_astra.so` | `20,040` | `3a0da95cd00803c2ac215759720c698d5759eb8df12dfede0e1f883d2dd0888d` | 已打包进目标镜像 `ino=46892`（原厂 `3,287,604 B` 零拷贝过户至 `ino=46771` `viewUnified4_orig.so`） |
| **五代热切引导器** | `build_out/appFwBoot_ramlive.so` | `446,272` | `b897e9951d240263265568c50b1dab6280644a4e2ce310a3aebae5137ee6ce4b` | 已同步至相机 `/log/astra_g5/lib/appFwBoot_ramlive.so`（`M01..M09 PASS`） |
| **原厂 `WBI1` 备份** | `firmware/backup/nflasha5.bin` | `62,914,560` | 前 4B `WBI1` (`0x31494257`) | 只读参照；常规刷机**严禁写入** `nflasha5` (`0x2C000`) |
| **Pico 串口 Stage1 载荷** | `tools/flash/hardware/stage1.bin` | `7,636` | `8573b5d1a1e18b0b71269d3f163f9fec56ecbbd9544693a5b73687968bab9f19` | **唯一允许**注入的 BootROM Stage1 载荷（配对 `stage2-flash.bin`） |
| **USB Stage2 高速刷写驱动** | `tools/flash/toolkit_fastboot/prebuilt/stage2-flash.bin` | 预编译内置 | `ToolkitFastbootClient` 自动校验 ABI 并加载 | 自动开启 Darwin `0x16` 硬件保活（防 4 分钟断电）+ 1 MiB Sparse + `fetch` 回读 |
| **刷写执行器** | `tools/flash/flash_robust.py` | 脚本 | 已内置 UTF-8 输出保护与 `0x2C000` 硬锁 | 差量/全量刷入 `nflasha15` 并执行写后 `fetch` 逐字节校验 |
| **只读状态探针** | `tools/flash/probe_state.py` | 脚本 | 基于 `ToolkitFastbootClient` | 只读探测 `nflasha15` (`0x16C000`) 超级块与 `nflasha5` (`0x2C000`) `WBI1` 头 |
| **一键原厂恢复器** | `tools/flash/restore_factory_pure.py` | 脚本 | 基于 `ToolkitFastbootClient` | 异常时 `--fresh` 全量刷回原厂 `nflasha15.bin` 并做整盘 SHA-256 核验 |
| **离线镜像构建校验器** | `tools/build/build_v4_shim_image.py` | 脚本 | `V01..V08` 全盘 `ext2` `fsck` + 符号闭合校验 | 仅在源码变更需重编时调用（产物已就绪无需重编） |

### 差量刷写物理范围（仅 5 个 256 KiB 分片 = `1.25 MiB`，共 28 个 1KB 块）
- **Chunk `0` (`0x00000000`)**：1KB 块 `[1, 2]`（主超级块空闲计数更新 + 块组描述符表 GDT）
- **Chunk `209` (`0x03440000`)**：1KB 块 `[53600]`（`/lib` 第 6 个目录块末尾 `rec_len` 拆分插入 `viewUnified4_orig.so -> ino=46771`，保持 `/lib` `ino=46737` `size=6144` 与块表同 `WBI1` 一致）
- **Chunk `480` (`0x07800000`)**：1KB 块 `[122881]`（块位图标记新分配的 21 个块）
- **Chunk `511` (`0x07fc0000`)**：1KB 块 `[130966..130986]`（垫片 20 个数据块 + 1 个一级间接块）
- **Chunk `736` (`0x0b800000`)**：1KB 块 `[188418, 188423, 188438]`（块组 23 inode 位图 + `ino=46771` 承接原厂 3,225 块 `i_blocks=6450` + `ino=46892` 指向新垫片 `size=20040, i_blocks=42`）

---

## 2. 严禁踩坑红线与协议注意事项（Agent 必须遵守）

1. **【红线 1 · 分区写保护】只允许写 `nflasha15` (`0x16C000`)**：
   - 严禁向 `nflasha5` (`0x2C000` `WBI1` 头)、`nflasha2` (`/setting` 出厂标定)、`nflasha3`（内核/系统）、`nflasha7`（根文件系统）写入任何数据；调用 `flash_robust.py` 时**严禁传 `--allow-wbi` 或 `--no-verify`**。
2. **【红线 2 · 禁用废弃在线固化脚本】**：
   - **严禁执行 `tools/flash/solidify_deploy.py`**，也**严禁在相机开机态执行 `mount -o remount,rw /usr`**（该旧路径修补 `libObj.so` 会与 `WBI1` 快照页缓存冲突并引发拔电池冷启动重启环）。
3. **【红线 3 · 严禁混用新旧两套 Fastboot 协议（关键！）】**：
   - 仓库内并存新旧两代互不兼容的 Fastboot 载荷：
     - **现行唯一标准（Toolkit 协议）**：Pico 注入 `tools/flash/hardware/stage1.bin` (`7,636 B`) $\rightarrow$ 主机用 `ToolkitFastbootClient`（`probe_state.py`、`flash_robust.py`、`restore_factory_pure.py`、`restore_wbi_auto.py`）自动切换至 `stage2-flash.bin` 长会话。
     - **废弃旧协议（禁止混用）**：**严禁注入 `tools/flash/hardware/fastboot_zve10.bin` (`7,908 B`)**；在运行 `stage1.bin` / `stage2-flash.bin` 期间，**严禁运行 `tools/flash/check_image.py` 或 `tools/flash/execute_e2_lite.py`**！原因：`check_image.py` 调用旧 `E2LiteTransport` 发送 `oem poke:0xfe320000` 裸写内存，不仅与 `stage1.bin`/`stage2-flash.bin` 协议冲突，且其内置字典仅匹配旧版 `blocks=242416`（本机 v2.03 备份实为 `blocks=243264, free_b=10999`）。Fastboot 基线核验统一使用下方 **Step G3** 的 `ToolkitFastbootClient.fetch_exact` 脚本！
4. **【红线 4 · Pico 串口号动态探测，禁止硬编码 `COM7`/`COM12`】**：
   - 本机主板自带 `COM1` (`ACPI\PNP0501\0`，**非 Pico**）；最近一次实测成功注入日志（`tools/flash/hardware/logs/inject-payload-20261218-112239.json`）中 Pico 位于 **`COM3`**（固件握手返回 `b'zve10_uart_od 15'`）。
   - Agent 必须先枚举 USB 串口并通过 `inspect_pico.Link(port).exchange(1) == b'zve10_uart_od 15'` 校验通过后，再向该端口执行 `inject_payload.py`。
5. **【红线 5 · 进度锁清理、编码与中断降级策略】**：
   - 每次新刷必须传 `--reset-progress`（防止 `tools/flash/diagnostic/flash_robust_progress.json` 历史记录导致漏刷）。
   - PowerShell 5.1 下执行多行内联 Python 时统一使用 `@' ... '@ | & .\.venv\Scripts\python.exe -`，禁止 `python -c "..."` 嵌套引号。
   - 若 `--diff-from` 差量刷写中途发生不可恢复断连且无法确认设备块状态，**禁止对未知状态继续盲跑 `--diff-from`**；重新进 Fastboot 后应去掉 `--diff-from` 直接全量刷入 `build_out/nflasha15_v4shim.bin --reset-progress --flash`（约 40 秒 + 全盘 SHA-256 校验）或运行 `restore_factory_pure.py --fresh`。

---

## 3. Agent 自动刷入标准流水线（Gate G0 → G6）

### Gate G0：主机离线产物哈希与 Dry-Run 预检（不连机即可跑）
```powershell
$env:PYTHONUTF8 = "1"
Set-Location "C:\Users\Administrator\.gemini\antigravity\scratch\ZVE10-Astra-Bundle\ZVE10-Astra-Public"

@'
import hashlib
from pathlib import Path

EXPECTED = {
    "firmware/backup/nflasha15.bin": (314572800, "d9ad99548522727adf140437cc66bbac8e0111bb43eeab4440b8f9370fce4821"),
    "build_out/nflasha15_v4shim.bin": (314572800, "f27687e2eb8354f0d9b845d01a814ad9a41030d6de9ac0db03868f04dcccc83f"),
    "build_out/viewUnified4_astra.so": (20040, "3a0da95cd00803c2ac215759720c698d5759eb8df12dfede0e1f883d2dd0888d"),
    "build_out/appFwBoot_ramlive.so": (446272, "b897e9951d240263265568c50b1dab6280644a4e2ce310a3aebae5137ee6ce4b"),
    "tools/flash/hardware/stage1.bin": (7636, "8573b5d1a1e18b0b71269d3f163f9fec56ecbbd9544693a5b73687968bab9f19"),
}
for rel, (exp_sz, exp_sha) in EXPECTED.items():
    p = Path(rel)
    assert p.is_file(), f"MISSING: {rel}"
    b = p.read_bytes()
    got_sha = hashlib.sha256(b).hexdigest()
    assert len(b) == exp_sz and got_sha == exp_sha, f"MISMATCH {rel}: sz={len(b)} sha={got_sha}"
    print(f"[OK] {rel} ({len(b):,} B) sha256={got_sha[:16]}...")

wbi = Path("firmware/backup/nflasha5.bin")
assert wbi.is_file() and wbi.stat().st_size == 62914560 and wbi.read_bytes()[:4] == b"WBI1"
print("[OK] firmware/backup/nflasha5.bin WBI1 backup verified")
'@ | & .\.venv\Scripts\python.exe -

& .\.venv\Scripts\python.exe tools\flash\flash_robust.py `
  --image build_out/nflasha15_v4shim.bin `
  --diff-from firmware/backup/nflasha15.bin `
  --reset-progress --dry-run
```
- **放行判据**：全部断言通过，且 `--dry-run` 输出 **`与 nflasha15.bin 相比 5 个块不同`**、**`将写入 5 块 = 1.2 MiB (5 次 Sparse 传输)`**。

---

### Gate G1：机身物理前置项确认（刷前或刷后均可设置）
- **相机电量**：电池至少 2 格（>= 50%）。
- **四代按键绑定**：在四代原厂菜单 **「自定义键（拍摄）」→ 将 `C1` 设为「图片配置文件」（Picture Profile）**（对应 `viewUnified4.so` 导出符号 `idx=51` `ViewPictureProfileToInstance`；物理 `Fn` 键固定走 `idx=28` `ViewFnMenuToInstance` 原生直通四代快捷菜单）。
- *(可选)* 若怀疑 `/log/astra_g5` 被改动过，可在四代开机 USB 模式 (`054C:0D95`) 下幂等复跑一次 `.\.venv\Scripts\python.exe tools\flash\ramlive_launch.py stage-booter`（耗时约 5 秒，全部 `[SKIP]` 即确认一致）。

---

### Gate G2：自动探测 Pico 串口并注入 `stage1.bin` 进入 Fastboot (`18D1:4EE0`)

1. **物理接线**：Pico 注入器接电脑 USB，相机接注入器转接板；相机先置于 **OFF**（若使用带 GP27 复位脉冲的标准接线，在 15 秒注入窗口内将相机开关拨至 **ON**，待注入完成后确保相机 USB-C 数据通道连接电脑枚举出 `18D1:4EE0`）。
2. **动态识别 Pico 串口（校验 `zve10_uart_od 15` 固件，跳过主板 `COM1`）**：
```powershell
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
assert found, "未检测到运行 zve10_uart_od 15 的 Pico 串口设备！"
print(f"PICO_PORT={found}")
'@ | & .\.venv\Scripts\python.exe -
```
3. **启动 `stage1.bin` 注入并确认 USB 枚举出 `18D1:4EE0`**（将 `<PICO_PORT>` 替换为上一步检出的端口，如 `COM3`）：
```powershell
& .\.venv\Scripts\python.exe tools\flash\hardware\inject_payload.py `
  --port <PICO_PORT> `
  --file tools/flash/hardware/stage1.bin `
  --duration 15 `
  --record-gap 0.002

# 轮询等待 Fastboot 设备 18D1:4EE0 出现（最多 30 秒）
@'
import time, usb.core, libusb_package
be = libusb_package.get_libusb1_backend()
for i in range(30):
    dev = usb.core.find(idVendor=0x18d1, idProduct=0x4ee0, backend=be)
    if dev is not None:
        print(f"[OK] Fastboot 18D1:4EE0 enumerated ({i}s)")
        raise SystemExit(0)
    time.sleep(1)
raise SystemExit("FAIL: 未检测到 18D1:4EE0 Fastboot 设备（请检查 USB 线连接或 Zadig WinUSB/libusbK 驱动）")
'@ | & .\.venv\Scripts\python.exe -
```

---

### Gate G3：Fastboot 只读基线硬门禁（统一走 `ToolkitFastbootClient`，禁跑 `check_image.py`）

连接 `stage1.bin` 并自动切换到 `stage2-flash.bin`（同时激活 Darwin `0x16` 长会话保活），一次性只读校验分区表、`WBI1` 头部与 `nflasha15` 超级块空闲块指纹：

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
        print("PASS | BASELINE_FACTORY_CONFIRMED (可安全执行 5 分片 --diff-from 差量刷入)")
    elif (free_b, free_i) == (10978, 59937):
        print("INFO | ALREADY_V4SHIM_SUPERBLOCK (目标超级块已在设备上，可直接执行整盘 fetch_sha256 校验)")
    else:
        raise RuntimeError(f"未知基线指纹 (free_b={free_b}, free_i={free_i})：禁止使用 --diff-from，请改走无 --diff-from 的全量刷写！")
finally:
    c.close()
'@ | & .\.venv\Scripts\python.exe -
```
- **放行判据**：必须打印 **`PASS | BASELINE_FACTORY_CONFIRMED`** 且 `WBI1` 512B 校验 100% 一致，才允许在 Gate G4 中携带 `--diff-from`！（若设备处于其他实验状态，去掉 `--diff-from` 直接跑全量 `flash_robust.py --image build_out/nflasha15_v4shim.bin --reset-progress --flash` 同样安全，仅耗时约 40 秒）。

---

### Gate G4：执行 5 分片（`1.25 MiB`）差量刷入 + 自动 `fetch` 逐字节回读校验

`stage2-flash` 长会话处于驻留状态，`flash_robust.py` 会直接复用当前连接写入 5 个分片并自动逐字节回读比对（长耗时任务请通过 `localmcp-guard.job_spawn(kind="shell")` 后台运行）：

```powershell
$env:PYTHONUTF8 = "1"
& .\.venv\Scripts\python.exe tools\flash\flash_robust.py `
  --image build_out/nflasha15_v4shim.bin `
  --diff-from firmware/backup/nflasha15.bin `
  --reset-progress `
  --flash
```
- **放行判据**：
  1. 输出 `回读逐字节校验 100% 一致！(5 段, ...)`；
  2. 输出 `刷写完成：写入 1.25 MiB` 且进程退出码 `exitCode == 0`。

---

### Gate G5：刷后整分区 SHA-256 终极确认与干净退场

为确保除 5 个差分分片外的其余 1195 个原厂分片亦毫发无损，在同一 `stage2-flash` 会话下执行一次全分区 `300 MiB` `fetch_sha256` 只读校验（约 15~25 秒），并校验 `WBI1` 仍完好无损：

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
'@ | & .\.venv\Scripts\python.exe -
```
- **退场操作**：看到 `PASS | FULL_300MB_NFLASHA15_AND_WBI1_100%_VERIFIED` 后，提示用户：**拔掉所有 USB / Pico 连接线 → 相机开关拨至 `OFF` → 取出电池静置 5 秒后装回开机**。

---

### Gate G6：真机冷/暖双路径验收矩阵（Post-Flash Acceptance）

> **注意**：测试单机按 `C1` 进入五代时，**请拔掉电脑 USB 数据线**（插着电脑 USB 时守护逻辑可能将其识别为调试救援态）。

| 序号 | 测试路径 | 用户动作 | 期望结果（通过判据） |
| :---: | :--- | :--- | :--- |
| **1** | **首次冷启动进四代** | 拔线、重装电池、拨 `ON` 开机 | 零重启直入原厂四代取景画面；若尚未设置自定义键，在菜单将拍摄 `C1` 设为「图片配置文件」后拨 `OFF -> ON` 完成一次正常暖启动保存 |
| **2** | **WBI1 暖启动 · `Fn` 直通** | 正常拨 `OFF -> ON` 开机，按物理 **`Fn`** 键 | 秒开原厂四代底部快捷菜单（`idx=28` 直通 `viewUnified4_orig.so`，无延迟、不误触五代） |
| **3** | **WBI1 暖启动 · `MENU+C1` 锁四代** | 按住 **`MENU`** 不放再按 **`C1`** | 正常弹出原厂四代「图片配置文件」，并在纯内存 `/tmp_network/s4` 写入会话锁；本轮不关机后续单按 `C1` 均保持留在四代 |
| **4** | **WBI1 暖启动 · 单按 `C1` 进五代** | 重新拨 `OFF -> ON` 开机（USB 拔除），单按 **`C1`** | 约 1~2 秒平滑切入五代 ASTRA UI；触控菜单单次点击直达、回放进退不黑屏、回放按 `Fn` 无崩溃、休眠半按快门 S1 正常唤醒 |
| **5** | **拔电池冷启动稳定性** | 正常关机 `OFF` → 拔电池静置 10 秒 → 装回电池拨 `ON` | `/sbin/init` 冷启动零看门狗重启环，稳定进入四代取景，单按 `C1` 正常切入五代 ASTRA |

---

## 4. 异常分级回滚与免电脑应急机制

### 4.1 刷机期回滚（Pico Fastboot `18D1:4EE0` 模式）
- **场景 A：差量刷写中途 USB 脱落或基线校验不匹配**
  - 方案 1（直接全量刷入新方案，约 40 秒）：
    ```powershell
    $env:PYTHONUTF8 = "1"
    & .\.venv\Scripts\python.exe tools\flash\flash_robust.py --image build_out/nflasha15_v4shim.bin --reset-progress --flash
    ```
  - 方案 2（100% 恢复官方出厂 `nflasha15.bin` + 全盘 SHA-256 核验，约 40~60 秒）：
    ```powershell
    $env:PYTHONUTF8 = "1"
    & .\.venv\Scripts\python.exe tools\flash\restore_factory_pure.py --fresh
    ```
- **场景 B：装电池拨 `ON` 完全无反应、底盘红灯不亮（`0x2C000` `WBI1` 头异常）**
  - 通过 Pico 注入 `stage1.bin` 进入 Fastboot 后执行：
    ```powershell
    $env:PYTHONUTF8 = "1"
    & .\.venv\Scripts\python.exe tools\flash\restore_wbi_auto.py
    ```

### 4.2 日常运行期免电脑逃生与熔断复位
- **临时留在原厂四代**：① 开机后按住 `MENU + C1`（本轮锁定四代）；或 ② 在 SD 卡根目录放置空文件 `ASTRA_OFF`（插卡期间永久留在四代，拔卡或删文件即恢复）。
- **解除连续 2 次失败自动熔断（`fail_v2 >= 2`）**：
  - **推荐方式（100% 可靠，免电脑）**：将 SD 卡用读卡器/手机在根目录新建空文件 **`ASTRA_RESET`** 插回相机开机按一次 `C1`，垫片会自动清零 `/log/astra_state/fail_v2` 并删除一次性令牌。
  - **备选方式（连电脑 USB）**：在四代开机连 USB 下执行 `cam.py sh "echo 0 > /log/astra_state/fail_v2 && rm -f /log/astra_state/disable && sync"`。
  - *(注：`PLAY + DELETE + C1` 三键复位在四代取景态下若先按 `PLAY` 易被四代抢先切入回放模式导致 `C1` 不走拍摄自定义键，故优先使用 SD 卡 `ASTRA_RESET` 令牌)*。
