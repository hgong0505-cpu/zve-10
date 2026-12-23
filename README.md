# zve10菜单插件

[English](README.en.md) | **简体中文** | [繁體中文](README.zh-TW.md) | [日本語](README.ja.md) | [开源展示页](docs/index.html)

> 将 **Sony ZV-1M2（Gen 5 ASTRA）** 新版触控菜单 UI 与全交互/影像生态跨代移植至 **Sony ZV-E10（Gen 4，FW 2.03）** 的开源工程：纯内存热接管（RAM-Live）+ 免 Pico / 免 Zig 纯 USB 只读挂载态 `O_DIRECT` 6 级防撕裂固化与一键对称无损还原（`astra_usb.py`）。

<p>
  <img src="https://img.shields.io/badge/Target-Sony%20ZV--E10%20FW%202.03-2ea44f" height="20" alt="Target: Sony ZV-E10 FW 2.03">
  <img src="https://img.shields.io/badge/Install-Pure%20USB%20(Pico--Free%20%2F%20Zig--Free)-007ec6" height="20" alt="Install: Pure USB (Pico-Free / Zig-Free)">
  <img src="https://img.shields.io/badge/Architecture-RAM--Live%20%2B%20O__DIRECT%206--Rank%20Solidify-ff5a00" height="20" alt="Architecture: RAM-Live + O_DIRECT 6-Rank Solidify">
  <a href="LICENSE"><img src="https://img.shields.io/badge/License-GPLv3-blue.svg" height="20" alt="License: GPLv3"></a>
  <a href="docs/index.html"><img src="https://img.shields.io/badge/Showcase-GitHub%20Pages-181717?logo=githubpages&logoColor=white" height="20" alt="Showcase Page"></a>
</p>

> [!CAUTION]
> **风险告知与适用范围（操作前必读）**
> 本项目属于相机底层系统级跨代移植实验工程，**仅支持官方固件 `FW 2.03`（`30110_06.2026060501`）的 Sony ZV-E10**。当前**免 Pico / 免 Zig 纯 USB 四步方案（`astra_usb.py`）**已通过离线全矩阵门禁（`OSS01..OSS06`）与真机纯 USB 首次固化/对称还原全闭环验证（`H9-R4` / `H10..H13`），无需拆机或焊接调试器；RP2040 Pico BootROM 注入器仅作为极端情况（`/usr` 无法挂载启动）下的底层硬件救砖兜底。操作者仍须严格遵守下方电源与退场顺序，自行承担设备改装风险。

> [!WARNING]
> **版权、免责与硬件绝对红线（必读）**
> 1. **零专有固件分发（BYOF）**：本仓库（含 `prebuilt/armv7/` 8 件零专有字节 GPL-3.0 开源预编译载荷，其中包含上游 GPL-3.0 衍生代码，详见 [prebuilt/README.md](prebuilt/README.md) 与 [THIRD_PARTY_NOTICES.md](THIRD_PARTY_NOTICES.md)）**不包含任何一字节** Sony 专有固件、分区切片、共享库或专有字库。`firmware/`、`build_out/` 与 `.astra_local/` 已由 `.gitignore` 严格拦截；使用者须自备合法持有的 ZV-1M2 官方固件解包文件并通过 `astra_usb.py import-gen5` 在本地纯 Python 转换导入。
> 2. **硬件绝对红线**：仅允许通过 `astra_usb.py`（或救砖时的 `flash_robust.py`）写入 `/dev/nflasha15`（`/usr`，起始 LBA `0x16C000`）经 4KB 禁区隔离的 12 个差分页；**严禁触碰** `nflasha5`（`0x2C000` `WBI1` 暖启动快照）、`nflasha2`（`/setting` 出厂标定）、`nflasha3`（`/system` 内核）、`nflasha7`（`/` 根文件系统）。
> 3. **历史高危脚本已永久硬锁禁用**：仓库内旧版在线挂载写 `/usr` 与非 `O_DIRECT` 缓冲读写入口——包括 `solidify_deploy.py`、`emergency_restore_usr.py`、`usb_safe_deploy.py` 的写子命令（`install-shim` / `patch-apply` / `patch-revert` / 写模式）、`cam.py` 的缓冲 `backup` / `restore` / `patch` 及受保护分区 `--rw` 挂载——**均已在代码层永久硬锁（`rc=2` 拒绝执行）**；**严禁在真机执行** `mount -o remount,rw /usr` 或用无 `O_DIRECT` 的 `busybox dd` 备份挂载态分区。
> 4. **防覆盖原厂金库**：`astra_usb.py backup / install` 首次连机会自动以 `O_DIRECT` 导出本机原厂四分区并加只读锁封存至 `.astra_local/vault/<wbi_id>/factory/`，据此动态合成绑定该机自身的 `v4_usb_tx.bundle`，绝不跨机混用静态分区页。

> [!IMPORTANT]
> **基线、默认触发键与文档权威性**
> - **唯一目标固件**：Sony ZV-E10 `FW 2.03`（`/version.txt` = `30110_06.2026060501`）；5 重跨 SKU 门禁（`G-EXT2` / `G-PURE` / `G-V4ABI` / `G-G4SIG` / `G-WBI`）会自动核验每台相机的 `ext2` 几何、ABI 符号与 `WBI1` 零驻留安全性（开发者参考机原厂 `/usr` SHA-256 为 `d9ad9954...`，固化后为 `f27687e2...`）。
> - **首选推荐路径**：普通用户与日常维护统一使用 **[免 Pico / 免 Zig 纯 USB 四步快速开始](#免-pico--免-zig-纯-usb-四步快速开始推荐)**（`astra_usb.py`，默认 `c1_v4_idx=63` 绑定**［阶段曝光中自拍定时］**实现单按 `C1` 秒进五代，`Fn` 原生直通四代）。[AGENT_USB_SOLIDIFY_INDEX.md](AGENT_USB_SOLIDIFY_INDEX.md) 与 [AGENT_UX_FIX_INDEX.md](AGENT_UX_FIX_INDEX.md) 为现行纯 USB 权威索引；[AGENT_FLASH_INDEX.md](AGENT_FLASH_INDEX.md) 为 Pico Fastboot 硬件救砖规程；旧文档 `docs/hardware-flashing-and-recovery.md` 与 `OPERATIONS_RUNBOOK.md` 仅作历史归档参考。
> - **展示页**：[docs/index.html](docs/index.html) 可直接本地打开；GitHub Pages 地址为 `https://hgong0505-cpu.github.io/zve-10/`（仓库：`https://github.com/hgong0505-cpu/zve-10`）。

**快速导航：** [纯 USB 四步快速开始](#免-pico--免-zig-纯-usb-四步快速开始推荐) · [AI Agent 一键刷机提示词](#用-ai-agent-自动引导刷机一键复制防踩坑提示词) · [Zadig 双 PID 驱动指引](#windows-zadig-双-pid-驱动配置指引首次必做) · [AGENTS.md 规范](AGENTS.md) · [开源展示页](docs/index.html) · [Pico 救砖索引](AGENT_FLASH_INDEX.md) · [逆向账本](RE_LEDGER.md)

---

## 成果展示（真机实拍）

| 真机拍摄主界面（五代触控 OSD） | 真机新版竖向分组菜单（我的菜单） | 创意外观拍摄界面（真机实拍） |
| :---: | :---: | :---: |
| ![真机拍摄主界面](docs/assets/demo-shooting-ui.jpg) | ![真机新版竖向菜单](docs/assets/demo-new-menu.jpg) | ![创意外观拍摄界面](docs/assets/demo-creative-look-fl.jpg) |

> 以上照片均为开发者本机白色 ZV-E10（FW 2.03）真机实拍。旧版 README 中“创意外观 / LUT 尚未打通”的表述已过时：当前 **100 款胶片滤镜（4 包 `.zplook`，LIRO 硬件 3D LUT + YAP 硬件颗粒）与 R80/R82/R83 监看伪色/AWB/录像锁定均已在真机打通**，详见下方功能矩阵与 [docs/new-menu-and-solidify-retrospective.md](docs/new-menu-and-solidify-retrospective.md)。

---

## 核心技术突破

### 1. RAM-Live：纯内存热接管（`appFwBoot_ramlive.so`）

在不改写 `/usr`、不写 `/setting`、不触碰 `WBI1` 的前提下，于四代宿主 `im.elf` 进程内完成五代 ASTRA 的热接管：

- **71 项模块化源码清单**：`tools/build/build_ramlive.py` 约束全部 71 项纯内存态模块（单文件强制 `<= 300` 行）；产物 `prebuilt/armv7/appFwBoot_ramlive.so`（`523,104 B`，`sha256=7fac3265bdb4d8b5...`，ARMv7 Thumb-2，`e_flags=0x05000002`，`GLIBC <= 2.4`，已合入 **H10..H23** 真休眠秒醒、机械快门/EFCS 零漏拍、RAW `.ARW` 录图回放、五代 2,886 项原生设置/语言跨拔电池增量记忆、回放双指缩放防白绿闪屏与全菜单双缓冲同步，以及 **R80/R82/R83** 监看伪色与 AWB/锁定拓展）唯一导出 `astra_ramlive_trigger`。
- **16MB 独立工作线程栈**：安全通过 `appFw.so` 的 2,730 个 `.init_array` 全局构造函数（最大单帧 3.28 MB），避免 `im.elf` 默认小栈溢出与 32-bit VMA 耗尽；同时对 `__assert_fail` / `abort` 做非致命免疫，并对 `condition_variable::wait` 做超时兜底。
- **零 `/setting` 写盘与配置内存影子隔离**：`r27_backup.h` 拦截五代 `Backup_nread_multi` 与全部 `Backup_write/sync/reset` GOT 槽位，五代配置只存在于内存影子，绝不污染四代 `/setting` 出厂标定（`M05` 静态扫描零 `/setting` 写入路径）。
- **零落盘修改 `im.elf` / `libObj.so` / `viewUnified2.so`**：仅做内存内 `libMWF.so` COW 影子继承补丁与 `/log/astra_g5/share/app` 绑定挂载；四代宿主、镜头通信、触控（`0x026c`）与硬件 GLES 由 `g4_handoff_real_device` 逆序停靠四代 RM 后无缝交接。
- **跨代共存四公理**：16MB 专属栈、`libObj.so` `.dynstr` 防强符号劫持、`libIMDB.so` `psid=0x07fb` 精确裁剪、GNU Hash 等长同哈希符号隔离（`manifests/rename_plan.json` 实测 758 处冲突扣除 187 项同码豁免后，对 701 个冲突符号按文件生成 954 条改名项，根治 `fault=0x234` 虚表崩溃）。
- **纯内存态零刷机验证**：`tools/flash/ramlive_launch.py` 通过 Jiritsu USB 通道一次性触发 `libJit_ramlive.so`，支持 `self-test` / `stage-booter` / `trigger 1|2|3` / `trigger revert` / `status`，全程零写入 `/usr`、`/setting`、`WBI1`。

### 2. H8：无损离线固化（`viewUnified4.so` 符号级分流 + `ext2` 块树零拷贝）

**为什么必须这样做**：四代 `/usr/lib/libObj.so`（`0x11f000` / `0x167000` 页）与 `viewUnified2.so`（`0x186000` 页）已压缩驻留于 `nflasha5.bin`（`WBI1`，LZSS 快照）；WBI1 暖启动时内核直接用快照覆盖物理内存，磁盘上的原地补丁会被“隐身”。唯一真正零驻留的视图库是 `/usr/lib/viewUnified4.so`（LZSS 扫描 `hits=[]`，首次按视图键时由 `libObj.so +0x8a032e` 按需 `dlopen`）。

**H8 实现原理**：

- **块树零拷贝过户**：利用 `/lib` 目录 inode `46737`（`size=6144`，6 个目录块）中第 6 块 `53600` 末尾的 `760 B` 空隙，离线将原厂 `3,287,604 B` 的 `viewUnified4.so`（`ino=46892`，`i_blocks=6450`，3,225 个数据块）零拷贝过户至同块组的 `viewUnified4_orig.so`（`ino=46771`）——**不复制任何数据块**，仅拆分目录项 `rec_len` 并新增一个 inode；随后在 `ino=46892` 写入 `20,040 B` 的分流垫片 `viewUnified4_astra.so`（新增 21 个 1KB 块：20 个数据块 + 1 个一级间接块）。
- **83 个 `View*ToInstance` 导出符号精准分流（H10 单按直达）**：
  - `idx=28`（`ViewFnMenuToInstance`）与其余 81 个非触发视图：直通 `viewUnified4_orig.so`，物理 `Fn` 秒开原厂四代快捷菜单；
  - **`idx=63`（默认首选：`ViewSelfTimerOnBracketToInstance`，四代拍摄 `C1` 绑定［阶段曝光中自拍定时］）**：首按无二级列表弹窗，在**已安装镜头且处于四代静止影像（拍照）模式**下单按一次 `C1` 直接触发 `astra_ramlive_trigger()`，经六重 Fail-Closed 门禁后约 1–2 秒切入五代 ASTRA（**注意**：切勿在四代动态影像/视频或 S&Q 模式下按 `C1`，需进入五代后再切换视频/S&Q；备选单按直达索引：`18`［变焦范围］、`27`［闪光补偿］；`11` 与 `28` 已列入硬黑名单防误触）；
  - 门禁拒绝时自动回退原厂四代对应视图；通过 `astra_usb.py update-ramlive --c1-idx <idx>` 可在**零触碰 `/usr`** 下随时热更新引导器或切换触发索引。
- **H9 免 Pico 纯 USB 只读态 `O_DIRECT` 6 级防撕裂事务（`astra_usb_v4_tx`）**：
  - 真机内核在 `/usr` 保持 `ext2 ro` 只读挂载且 `MAPS_V4_HITS=0` 时允许 `open("/dev/nflasha15", O_RDWR|O_DIRECT)` 直通 `mumin` FTL 同步写透物理 NAND（避开 `remount,rw` 元数据失步与 `WBI1` `s_sbh Page 0` 页缓存遮蔽）；
  - `tools/usb_solidify/` 采用 4KB 禁区感知分配器将全盘仅有的 **28 个 1KB 差异块**严格隔离进 **12 个互不跨阶段的 4KB 页**（`AV4B0001` 事务包），按正序 `10(DATA)→20(OINO)→25(BMAP)→30(LDIR)→40(V4IN)→50(SBGD)` 安装、逆序 `10(V4IN)→20(LDIR)→30(BMAP)→35(OINO)→40(DATA)→50(SBGD)` 对称还原，任意时刻拔线掉电均可幂等续跑收敛或保持原厂可读。
- **12 个 4KB 页 / 5 个 256 KiB 差异分片（开发者参考机基线）**：相对原厂 `300 MiB` `/usr` 镜像，全盘仅 `28` 个 1KB 块（`28 KiB` 脏页）不同：

| Chunk | 物理偏移 | 差异 1KB 块 | 脏数据量 | 作用 |
| :---: | :---: | :--- | ---: | :--- |
| `0` | `0x00000000` | `1, 2` | 2 KiB | 主超级块空闲计数更新 + 块组描述符表（GDT） |
| `209` | `0x03440000` | `53600` | 1 KiB | `/lib` 第 6 个目录块 `rec_len` 拆分，插入 `viewUnified4_orig.so -> ino=46771`；`/lib` inode `46737` `size=6144` 与块表保持不变 |
| `480` | `0x07800000` | `122881` | 1 KiB | 块位图标记新分配的 21 个块 |
| `511` | `0x07fc0000` | `130966..130986` | 21 KiB | 垫片 20 个数据块 + 1 个一级间接块 |
| `736` | `0x0b800000` | `188418, 188423, 188438` | 3 KiB | 块组 23 inode 位图 + `ino=46771` 承接原厂 3,225 块（`i_blocks=6450`）+ `ino=46892` 指向新垫片（`size=20040, i_blocks=42`） |

- **双路径零重启环验证**：真机实测冷启动（拔电池 `/sbin/init`）与 `WBI1` 暖启动（`OFF -> ON`）双路径均稳定，`im.elf`、`libObj.so`、`viewUnified2.so` 保持 100% 原厂 SHA-256；`viewUnified4_orig.so` 与原厂 `viewUnified4.so` 逐字节一致。

**关键产物与哈希基线**（完整 SHA-256 见 Gate G0）：

| 产物 | 路径 | 大小（Bytes） | SHA-256（前 16 位） | 说明 |
| :--- | :--- | ---: | :--- | :--- |
| RAM-Live 引导器 | `prebuilt/armv7/appFwBoot_ramlive.so` | 523,104 | `7fac3265bdb4d8b5` | `M01..M09 PASS`；含 H10..H23（拔电池记忆/双指缩放防闪屏）与 R80..R83 拓展；唯一导出 `astra_ramlive_trigger` |
| H8 分流垫片 | `prebuilt/armv7/viewUnified4_astra.so` | 20,040 | `3a0da95cd00803c2` | 83 导出符号；`GLIBC_2.4`；零构造函数写盘 |
| 纯 USB 6 级事务器 | `prebuilt/armv7/astra_usb_v4_tx` | 13,032 | `88f7b2da37d8b763` | `/usr ro` 挂载态 `O_DIRECT` 正/逆向 6 级防撕裂块写入（支持 `WBI1` + `WBI_DROPPED/NORM`） |
| `O_DIRECT` 备份器 | `prebuilt/armv7/astra_odirect_dump` | 8,884 | `54a4db46abbfccd5` | 绕过 `WBI1 Page 0` 页缓存遮蔽直读物理 NAND + 整盘 SHA-256 |
| 参考机固化 `/usr` | `build_out/nflasha15_v4shim.bin` | 314,572,800 | `f27687e2eb8354f0` | `V01..V08 PASS`；12 个 4KB 页 / 28 个 1KB 差异块 |
| 参考机原厂 `/usr` | `firmware/backup/nflasha15.bin` | 314,572,800 | `d9ad99548522727a` | FW 2.03（`30110_06.2026060501`）；用户本机金库存入 `.astra_local/vault/<wbi_id>/` |
| Pico Stage1/Stage2 | `tools/flash/hardware/stage1.bin` / `stage2-flash.bin` | 7,636 / 10,228 | `8573b5d1` / `902ed105` | 仅作底层硬件救砖兜底（常规安装无需 Pico） |

### 3. 端到端架构图

```mermaid
flowchart LR
    subgraph BYOF["Step 1 · 纯 Python BYOF 导入（免 Zig）"]
        U1["用户自备 ZV-1M2 解包目录\n5 原始库 + 232 UI 资源"] --> U2["astra_usb.py import-gen5\nSONAME + GNU Hash 符号隔离\n合成 cn_wIcon.ttf + CC0 快门音"]
    end

    subgraph VAULT["Step 2-3 · O_DIRECT 金库与动态 Bundle 合成"]
        V1["astra_odirect_dump\n绕过 WBI1 页缓存导出原厂四分区"] --> V2[".astra_local/vault/<wbi_id>/\n5 重跨 SKU 门禁 + 只读防覆盖锁"]
        V2 --> V3["纯 Python 4KB 禁区隔离分配\n动态合成专属 12 页 AV4B0001 Bundle"]
    end

    subgraph USBTX["Step 3-4 · 纯 USB 6 级防撕裂固化 / 对称还原"]
        T1["astra_usb_v4_tx (O_DIRECT)\n正序 10→20→25→30→40→50 固化\n逆序 10→20→30→35→40→50 还原"] --> T2["整盘 300 MiB O_DIRECT SHA-256\n逐字节核验 & mumindrv_suspend 落盘"]
    end

    subgraph ROUTE["真机按键分流（开机首次按视图键）"]
        R0["libObj.so +0x8a032e\ndlopen /usr/lib/viewUnified4.so"] --> R1{"命中视图 idx"}
        R1 -->|"idx=28 ViewFnMenuToInstance"| R2["Fn 直通 viewUnified4_orig.so\n原生四代快捷菜单"]
        R1 -->|"MENU + C1"| R3["六重 Fail-Closed 门禁拦截\n/tmp_network/s4 本轮锁四代"]
        R1 -->|"idx=63 阶段曝光中自拍定时（单按 C1）"| R4["astra_ramlive_trigger()\n约 1–2 s 直达五代 ASTRA"]
    end

    U2 -.-> T1
    V3 -.-> T1
    T2 -.-> R0
```

---

## 全生态真机功能矩阵

> [!TIP]
> **免 Pico / 免 Zig 纯 USB 首次刷入与对称还原已正式上线（`astra_usb.py`）** —— 仅需一根普通 USB-C 数据线与标准 Python 环境即可完成本机 `O_DIRECT` 防脑裂备份、专属事务包动态合成（H16 兼容 `WBI1` 与 `WBI_DROPPED/NORM` 双基线）、6 级防撕裂固化、日常免重刷热更新与一键对称无损还原（默认 `c1_v4_idx=63` 单按 `C1` 秒进五代，并合入 **H14..H23** 真 STR 休眠秒醒、机械快门/EFCS 零漏拍、RAW `.ARW` 录图/回放、五代原生设置/语言跨拔电池增量记忆、L 点对焦跟手与回放双指缩放防白绿闪屏修复）。

### 跨代拍摄核心

| 能力 | 真机表现 | 关键源码 / 实测依据 |
| :--- | :--- | :--- |
| **LIRO 收发对齐** | `0x204e` 批量初始化对齐；TX 帧 `1796 B -> 1695 B`（删 `+0x63c` 字节左移，对齐 171 个子项） | `r20.h`、`r21_tx.h` |
| **VDF 通路** | 静音与画面通路成对补发，回放退取景不黑屏 | `r22_vdf.h`、`r44_pb_sht.h` |
| **真实机械快门 / EFCS 零漏拍（H18v6）** | 对齐 `AV-CAM` `0x4105/0x4099/0x40e3` 硬件真值与释放优先自动落位，移除 `0x4049 mask=0x8000` 解锁误吞，机械快门/电子前帘单拍与连拍零漏拍 | `r78_shutter.h`、`r21_tx.h`、`appFwBoot_g4host.c` |
| **纯 RAW (`.ARW`) 全规格录图与高速回放（H19v2 / H20）** | 修复四代→五代 `0x1006 RawInfo` 跨代插槽错位（新拍 `.ARW` 100% 符合原厂规范）、`libmp5:dmm_alloc` 五代类型 `0x063b..0x06ff` 重映射与 `mpr_ReadStillImage` 容错回退，消除 RAW 预览卡死与 `? 无法显示。` | `r26_stillrec.h`、`r24_mp5.h`、`r44_pb_sht.h`、`wait.h` |
| **真实 STR 休眠关机与秒醒留驻五代（H15 / H17v5 / H20 / H21）** | 释放四代 UPM 句柄根除 `1967` 断言，拨 `OFF` 真正进入 STR 断电休眠（重负载写卡 20s 握手防黑屏僵死）；再拨 `ON` 原位秒醒直留五代新菜单，完整桥接 `InfraInput/InfraTp/egl*DMP/fbrm_sus/res`，唤醒后按键、触控与 VDF 帧率零退化 | `r73_remocon.h`、`r24_g4rm.h`、`r37_ui60.h`、`wait.h`、`g4host_bridge_media.h` |
| **拍照落盘与五代设置拔电池记忆（H22v2）** | 五代 JPG/RAW 写卡正常，`mpr::RecordStill` 与 `DmmMemInfo` 零异常；五代 2,886 项原生设置与语言/日期格式通过 `/log/astra_state/g5_backup.bin`（IEEE CRC32 原子落盘）跨拔电池冷启与 STR 唤醒增量恢复，严守零污染 `/setting` | `r26_stillrec.h`、`r27_backup.h`、`h22_prefs.h` |
| **单卡录像** | 录像启停与单卡写入参数纠偏 | `r28_movierec.h`、`r30_rec.h` |
| **AIF 音频步长转译** | Gen4 AVBBC `AudioInfo`（24 B / `0x18`）→ Gen5 `libmp5`（64 B / `0x40`）影子环转译，抑制无效 KLV | `r32_aif_shim.h` |
| **UIPC 阻塞消除** | 旁路 `adf_set/get_mic_directivity`，消除录像启停 3–4 秒阻塞 | `r35.h` |
| **电量与休眠 S1 唤醒** | 四代 `UpmWrapper` 真实电量百分比桥接；休眠期半按快门 `S1` 正常唤醒并防盲拍 | `r36_batt.h`、`r77_pwrsave.h`、`r79_wake_orient.h` |
| **回放无绿边 / 防黑屏 / 回放 `Fn` 路由** | `sdf_resize_rotate` 背景保持 YUV `(0x00,0x80,0x80)` 纯黑并保留原生 `rotateDegree`；退取景成对 `vdf_set_yuv_mute`；`PCM sid >= 0x3f6` 越界守卫；回放 `Fn` 安全路由 `0x026c` | `r44_pb_sht.h`、`appFwBoot_g4host.c` |

### 影像画质与音频

| 能力 | 真机表现 | 关键源码 / 参数 |
| :--- | :--- | :--- |
| **100 款胶片滤镜 + YAP 颗粒** | 衍生自 `nolan2628/ZVE10-Plugin`（GPL-3.0）：LIRO 硬件 3D LUT + 24-Coef 色彩矩阵；三层架构按需流式加载单条 `2604 B`；YAP 硬件五档胶片颗粒；SD 卡 `B:/ASTRA/luts` 优先，机身 `/log/astra_g5/luts` 只读兜底；4 包 `.zplook`：`01_default_67.zplook`（67 款）、`02_fuji_12.zplook`（12 款）、`03_arri_10.zplook`（10 款）、`04_vlog_alchemy_11.zplook`（11 款） | `r72_lut.h`、`r72_lut_hw.h`、`r72_lut_blob.h`、`r72_lut_dec.h`、`r70_sdcore.h` |
| **AWB 优先级优化 & RAW 位深 / 监看还原 + 伪色 / 录像自动锁定（R80 / R82 / R83）** | 衍生自 `nolan2628/ZVE10-Plugin`（GPL-3.0）：纯内存 AWB 白色/氛围优先级补丁与三档 RAW 位深（默认关闭防偏色）；10 种仅监看 Log/HLG/Cine 还原曲线与机背 LCD 曝光辅助伪色（支持 SD 卡自定义阈值）；录像边沿自动锁定/解锁 AWB/AE，侧车记录滤镜日志与录像元数据 | `r80_avcam_patch.h`、`r82_monitor.h`、`r83_assist.h` |
| **33 位点视频超采样（8 档）** | 同步自 `nolan2628/ZVE10-Plugin`（GPL-3.0）：33 处 AV-CAM 超采样位点 + 8 档模式可调；已彻底移除 OpenGate 并解决视频切拍照竞态 | `r38_og.h`、`r72_hires_tbl.h`、`r37_video.h` |
| **机背屏幕实时校色** | 同步自 `nolan2628/ZVE10-Plugin`（GPL-3.0）：`/dev/mem` 只读备份 VPH 参数，`640×480 RGBA4444` 叠加层 80ms 节拍实时校色；零 `/setting` 写入 | `r40_cal.h`、`r54_menu_render.h` |
| **自定义 WAV 快门音 + 16 档音量联动** | WAV → Sony F0（24 kHz / 32 B 块）实时转码，`<0.5 ms` 内联播放；SD 卡 `B:/ASTRA/sounds` 优先 + `/log/astra_g5/sounds` 兜底；菜单 16 档音量 `raw=0..15` 映射 UI `15..0` | `r40_snd.h`、`r40_snd_data.h`、`r43_sdwav.h`、`r75_touch_snd.h`、`r78_shutter.h` |
| **ISO AUTO 最小快门速度** | 移植自 `dino2048/ZV-E10-Mods`，原生融合进「★ 我的菜单」；支持自动 5 档 + `1/4000..30"` 共 18 档 | `r74_minss.h`、`r64_mymenu.h` |

### 操控与无线生态

| 能力 | 真机表现 | 关键源码 / 参数 |
| :--- | :--- | :--- |
| **60Hz 刷新 + 全菜单防跳格 + L 点跟手 + 双指缩放防闪屏（H14 / H20 / H21 / H23）** | 帧门限 `9900/9901 us` + `16.67 ms` 锁相环，全量原生菜单/子菜单双缓冲同步防跳格；L 点自由对焦 `2px` 零延迟跟手；回放 5 槽拖拽缓存 `0x0000064d -> 0x00060b0d (3.45 MB)` 根治白绿横条闪屏与 70 次 `err=0x5`；单张/放大分域防单指滑屏劫持、捏合角 `72°` / 死区 `3px` + `3×` 平移 / `2×` 双指缩放 | `r37_ui60.h`、`r35.h`、`r75_touch_snd.h`、`wait.h`、`r38_ui.h`、`r54_menu_render.h` |
| **原生融合「★ 我的菜单」（Tab[0]）** | 9 项拓展能力原生融合：8 档超采、ISO AUTO 最小速度、12 组滤镜包、26 款胶片滤镜、10 档浓度/颗粒、快门音、校色、色温、恢复；独立字符串 ID `0x02ff1000..0x02ff133f` 零串字 | `r64_mymenu.h`、`r74_minss.h` |
| **原生硬件隐藏菜单与自定义按键/拨轮恢复** | 解锁 ZV-E10 控制转盘 + 控制拨轮/我的转盘双编码器；106 项原生硬件隐藏菜单与自定键/转盘功能表（`model_id=5` 权限位同步） | `r76_hw_menu.h`、`r76_dial.h` |
| **Wi-Fi 5GHz 双频解锁 + 蓝牙 App / 遥控器闭环** | 国行单频 NVRAM 覆盖为双频 `bcm4339_*_05.txt`（2.4G ch1..13 + 5G ch36..48/149..165）；缺失 ODL 模块零泄漏虚拟化、BLE 配对放行；修复 `0x02b1da70` SSDP 广播与 `W01` 二维码（`0x01b5 -> 0x01b4`）；释放四代 `ObjRemote` 队列 `0x01690472` 打通手机无线遥控 | `r60_wifi5g.h`、`r60_ble_app.h`、`r61_wireless.h`、`r62_net_menu.h`、`r65_sm_remote.h`、`r67_sm_qr.h`、`r73_remocon.h` |
| **双引擎 SD / 日志资产调度** | 仅在拍摄待机（`sys_mode==2/3`）、未录像且无 USB 挂载时访问 `B:/`；后台线程绝不跨线程调用 `appFw` UI 函数；`B:/ASTRA/config.ini`（`cfg_ver=4`）持久化 | `r70_sdcore.h`、`r70_seed.h` |

---

## 捐赠与支持

> 这个项目在真机上跑了很多轮、修了很多 Bug，也烧了不少 Token 才完成。如果它对你有帮助，欢迎扫码支持一下作者。

<p align="center">
  <img src="docs/assets/donate-wechat.jpg" alt="微信支付捐赠二维码" width="260">
  &nbsp;&nbsp;&nbsp;
  <img src="docs/assets/donate-alipay.jpg" alt="支付宝捐赠二维码" width="260">
</p>

<p align="center"><sub>微信 / 支付宝 扫一扫 · 感谢你的支持</sub></p>

---

## 安全防护、免电脑逃生与 RP2040 Pico 救砖

### 1. 日常运行期免电脑逃生与熔断复位

| 机制 | 触发方式 | 效果 |
| :--- | :--- | :--- |
| **本轮锁定四代** | 开机后按住 `MENU` 不放再按 `C1` | 六重门禁识别物理救援键并拒绝进入五代，写入 `/tmp_network/s4`（纯 RAM tmpfs）会话锁；本轮后续单按 `C1` 均零开销透传四代原厂功能，关机即解除 |
| **SD 卡离线禁用** | SD 卡根目录放置空文件 `ASTRA_OFF` | 插卡期间永久留在四代（`GATE1B_SD_OFF`）；拔卡或删除文件即恢复 |
| **连续失败自动熔断** | 连续 2 次进入五代未稳定出帧（`fail_v2 >= 2`） | 自动熔断留在原厂四代（Fail-Closed）；五代稳定出帧后自动原子清零 `fail_v2` |
| **免电脑一键复位** | 装好镜头并切回四代**拍照模式**重启后：同时按住 `PLAY + DELETE` 再按 `C1`，或在 SD 卡根目录放置 `ASTRA_RESET` 开机按一次 `C1` | 清零 `/log/astra_state/fail_v2` 并清理熔断标记，解除因未装镜头或在视频/S&Q 模式下误触 `C1` 导致的连续 2 次失败熔断，无需连接电脑 |
| **USB 调试态保护** | 开机时检测到电脑 USB 数据连接 | 自动留在四代维护态；纯充电宝供电不误拦（可通过 `/log/astra_state/allow_usb_boot` 显式放行） |

### 2. 硬件兜底：RP2040 Pico 开漏注入与 Fastboot 救砖

当 `/usr` 损坏、系统无法启动或需要解除冷启动重启环时，使用 RP2040 Pico BootROM 串口注入进入 Fastboot（`18D1:4EE0`），无视 `/usr` 直接读写 eMMC：

**接线速查（USB-C 公头 24pin 小板）：**

| Pico 引脚 | 相机侧连接 | 说明 |
| :--- | :--- | :--- |
| `GP28` | `D-`（`A7`） | 开漏串口 TX（**严禁 3.3V 推挽**）；可串 `470Ω` 可选电阻 |
| `GP27` | `D+`（`A6`）经 `470Ω` | `10 µs` 低脉冲复位；`470Ω` 必需 |
| `5V` / `GND` | `VBUS` / `GND` | 相机装电池；注入窗口内保持开机 |
| `CC1 (A5) + CC2 (B5)` | 并接 `5.1kΩ` 到 `GND` | USB-C sink 下拉 |
| `GP29` | 不接 | `GP27` 与 `GP28` 不可互换；若 `A6/A7` 未触发，整组对换为 `B6/B7` |

**固件与工具链：**

- 固件源码：`tools/flash/toolkit_fastboot/pico/firmware/zve10_pico_od_reset`（握手标识 `zve10_uart_od 15`，编译**必须**带 `-DOPEN_DRAIN`，源码内有 `#error` 强制检查）。
- 编译（Arduino-Pico `rp2040:rp2040` 核心，环境见 [tools/flash/toolkit_fastboot/pico/README.md](tools/flash/toolkit_fastboot/pico/README.md)）：

```powershell
arduino-cli compile --fqbn rp2040:rp2040:rpipico `
  --build-property build.extra_flags=-DOPEN_DRAIN `
  --output-dir build_out/pico `
  tools/flash/toolkit_fastboot/pico/firmware/zve10_pico_od_reset
```

- 按住 `BOOTSEL` 连接 Pico，将生成的 `.uf2` 拖入 `RPI-RP2` 盘。
- 动态探测串口并校验开漏握手（禁止硬编码 `COM7`/`COM12`，跳过主板 `COM1`）：

```powershell
uv run --with pyserial python tools/flash/toolkit_fastboot/pico/inspect_pico.py --port <PICO_PORT>
```

**注入 `stage1.bin` 进入 Fastboot：**

```powershell
uv run --with pyserial python tools/flash/hardware/inject_payload.py `
  --port <PICO_PORT> `
  --file tools/flash/hardware/stage1.bin `
  --duration 15 `
  --record-gap 0.002
```

看到指示灯一次约 `0.4 s` 长闪并转入每 2 秒短闪后，立即拔下 24pin 小板，30 秒内用普通 USB-C 数据线将相机直插电脑主板后置 USB 口，等待枚举出 `18D1:4EE0`。

**Windows `libusbK` 与 `bootstrap.py` 修复要点：**

- 使用 [Zadig](https://zadig.akeo.ie/) 为 `18D1:4EE0`（Fastboot）绑定 **`libusbK`**（或 `WinUSB`）；避开扩展坞与前面板分线器。
- `tools/flash/toolkit_fastboot/host/bootstrap.py` 已修复 Windows 下裸发 `GET_CONFIGURATION` 导致 `[Errno 32] Pipe error` 并触发 `stage1` Bulk 永久超时的问题：`win32` 分支改用 `dev.get_active_configuration()` / `set_configuration(1)` 后再 `claim_interface`。
- `ToolkitFastbootClient` 自动校验 `stage1` ABI 并加载 `stage2-flash.bin`，入口即激活 **Darwin `0x16` 硬件看门狗保活**，消除约 4 分钟自动复位。

**全量恢复出厂 `/usr`（约 1 分 18 秒，实测 1 分 19 秒）：**

```powershell
uv run --with pyusb --with libusb-package python tools/flash/flash_robust.py `
  --image firmware/backup/nflasha15.bin `
  --flash `
  --reset-progress
```

该命令全量写回 300 MiB（314,572,800 B）原厂镜像并自动执行整盘 `fetch` SHA-256 回读校验（约 42 秒写入 + 37 秒校验，校验值 `d9ad99548522727adf140437cc66bbac8e0111bb43eeab4440b8f9370fce4821`），默认硬锁 `0x2C000` `WBI1` 扇区零触碰。全量恢复官方出厂 `/usr` 统一使用 `flash_robust.py --image firmware/backup/nflasha15.bin --flash --reset-progress`（自动按本地原厂镜像真实 SHA-256 核验；注：`restore_factory_pure.py` 硬编码了旧版底包哈希 `cb15bc41...`，在 `30110_06.2026060501` 基线下会报校验不匹配，不建议直接调用）。

**异常分级处置：**

| 现象 | 处置命令 / 方法 |
| :--- | :--- |
| 差量刷写中途断连、块状态不明 | 禁止继续盲跑 `--diff-from`；改全量刷入目标镜像：`flash_robust.py --image build_out/nflasha15_v4shim.bin --reset-progress --flash`（约 40 秒） |
| 需要 100% 恢复官方出厂 `/usr` | `flash_robust.py --image firmware/backup/nflasha15.bin --flash --reset-progress`（自动按本地原厂镜像真实 SHA-256 核验；注：`restore_factory_pure.py` 硬编码了旧版底包哈希 `cb15bc41...`，在 `30110_06.2026060501` 基线下会报校验不匹配，不建议直接调用） |
| 装电池完全无反应、底盘红灯不亮（`0x2C000` `WBI1` 头异常） | Pico 注入 `stage1.bin` 进入 Fastboot 后运行 `uv run --with pyusb --with libusb-package python tools/flash/restore_wbi_auto.py`（仅写回 512 B 原厂 `WBI1` 头并回读校验） |
| 只读核对当前分区与 `WBI1` 状态 | `uv run --with pyusb --with libusb-package python tools/flash/probe_state.py` |

---

## 免 Pico / 免 Zig 纯 USB 四步快速开始（推荐）

无需 RP2040 Pico 硬件注入器，也无需安装 `ziglang` 交叉编译器：仓库已在 `prebuilt/armv7/` 附带 8 件零专有字节 GPL-3.0 开源预编译 ARMv7 载荷与 4 组 100 款 `.zplook` 胶片滤镜包（源自 `nolan2628/ZVE10-Plugin`），仅需一根普通 USB-C 数据线即可通过统一入口 `astra_usb.py` 完成全自动防脑裂备份（兼容 `WBI1` 与 `WBI_DROPPED/NORM`）、动态事务包合成、首次固化、日常热更新与对称还原。

### 用 AI Agent 自动引导刷机（一键复制防踩坑提示词）

仓库根目录已内置面向 **Claude Code / Cursor / Codex / Windsurf / Gemini CLI / Copilot** 的 [`AGENTS.md`](AGENTS.md)、[`CLAUDE.md`](CLAUDE.md) 与 [`zve10-astra-pure-usb`](.agents/skills/zve10-astra-pure-usb/SKILL.md) 专职防踩坑规范。克隆本仓库后，在仓库目录打开任意支持执行终端的 AI Agent，直接粘贴下面这段话即可全程自动排障引导：

```text
请先完整阅读本仓库根目录的 AGENTS.md，并严格按其中的「纯 USB 四步安全刷机 SOP」和「7 条防变砖红线」带我给 Sony ZV-E10 (FW 2.03) 刷入（或更新/还原）五代 ASTRA 系统。

执行要求：
1. 全程只允许使用顶层统一入口 `astra_usb.py`，严禁运行任何已硬锁的旧脚本或 `mount -o remount,rw /usr`。
2. 每一步涉及连接相机或写入前，先用简短清晰的话告诉我相机端该怎么操作（尤其是刷机前必须先安装好镜头、相机切到「静止影像（拍照）」模式且开机后不要按 Fn/C1、Windows 下 Zadig 需要绑定 054C:0D95 和 054C:0336 两个 WinUSB 驱动、刷完必须先拨 OFF 等 3 秒再拔线、开机在拍照模式下按 C1 进入新菜单），等我确认后再执行命令。
3. `astra_usb.py backup / install / restore` 需要整盘 O_DIRECT 读写校验（耗时约 4~8 分钟），执行时必须将命令超时设为 15 分钟（900 秒）以上或后台等待完成，严禁中途超时强杀，且同一时刻只允许运行 1 个访问相机 USB 的进程。

现在请先帮我运行 `astra_usb.py doctor --offline` 检查本机环境，然后询问我自备的 ZV-1M2 官方固件解包目录路径。
```

### 前置检查清单

| 项目 | 要求与说明 |
| :--- | :--- |
| **相机固件版本** | 必须为 Sony ZV-E10 官方 **`FW 2.03`**（机身 `/version.txt` 为 `30110_06.2026060501`），电池电量 **≥ 50%** |
| **安装镜头与拍照模式（必做）** | **刷机前及日常开机进入五代前必须先安装好 E 卡口镜头**（切勿无镜头空机身操作），并将四代机身切换至 **「静止影像（拍照）」模式**（P / A / S / M / 智能自动均可；**严禁在四代动态影像/视频或 S&Q 模式下按 `C1` 进入五代**，否则四代视频待机管线占用显示缓冲会导致黑屏卡死并触发 `fail_v2` 自动熔断；进入五代 ASTRA 后再切换视频/S&Q 录制可正常使用） |
| **相机 USB 设置** | 在原厂四代菜单将 **`MENU -> 设置 -> USB 连接`** 设为 **「大容量存储」（Mass Storage）**，`USB LUN 设定` 设为「多个」或默认；开机插线前**切勿按 `Fn` 或 `C1`**（保持 `MAPS_V4_HITS=0`） |
| **ZV-1M2 五代官方固件解包目录** | 从合法持有的 Sony ZV-1M2 官方固件解包（包含 `lib/` 与 `share/app/` 232 项资源，解包方法见 [docs/firmware-extraction.md](docs/firmware-extraction.md)） |
| **宿主机环境** | Python 3.10+（推荐使用 [`uv`](https://docs.astral.sh/uv/)：`uv sync` 自动安装 `pyelftools`、`pyusb`、`libusb-package`、`pycryptodome`、`fonttools`），以及普通 USB-C 数据线（直插主板后置 USB 口，避开扩展坞） |

### Windows Zadig 双 PID 驱动配置指引（首次必做）

ZV-E10 纯 USB 维护通道采用「大容量存储握手 → 重枚举进入服务模式」两阶段协议，涉及 **两个不同的 USB PID**，Windows 下首次使用需用 [Zadig](https://zadig.akeo.ie/) 分别为两者绑定 **`WinUSB`** 驱动：

| 阶段 | USB VID:PID | 设备形态 | Zadig 目标驱动 | 出现时机 |
| :---: | :---: | :--- | :---: | :--- |
| **阶段 1** | **`054C:0D95`** | 大容量存储模式（MSC） | **`WinUSB`** | 相机设「大容量存储」开机插线后立即出现 |
| **阶段 2** | **`054C:0336`** | Senser / Jiritsu 服务模式 | **`WinUSB`** | 运行 `astra_usb.py doctor` 完成阶段 1 认证后相机自动重枚举出现 |

1. 相机开机停在四代取景界面（勿按 `Fn`/`C1`），连接电脑 USB；打开 **Zadig** → 顶部菜单 `Options` → 勾选 **`List All Devices`**。
2. **绑定 `054C:0D95`**：在下拉框选中 USB ID 为 **`054C 0D95`** 的设备（通常显示为 `ZV-E10` 或 `USB Mass Storage`），右侧目标驱动选择 **`WinUSB`**，点击 `Replace Driver`。
3. **触发并绑定 `054C:0336`**：在终端运行一次 `uv run python astra_usb.py doctor`；脚本完成阶段 1 认证后相机会自动重枚举为 **`054C 0336`**（此时若尚未装驱动，终端会提示为 `054C:0336` 安装 WinUSB）。回到 Zadig 下拉框选中新出现的 **`054C 0336`** 设备，同样安装 **`WinUSB`** 驱动。
4. 再次运行 `uv run python astra_usb.py doctor` 验证双阶段自动握手全绿即可（日常拍完照需要电脑读卡时，可直接用读卡器，或在设备管理器将 `054C:0D95` 更新回「USB 大容量存储设备」）。

### 纯 USB 四步标准闭环

#### Step 1：纯 Python 导入五代运行环境（BYOF，离线执行一次）

```powershell
uv run python astra_usb.py import-gen5 --from <你的_ZV1M2_解包根目录>
```

- 纯 Python 自动校验五代原始 5 库与 232 项 `share/app` 资源哈希（`manifests/gen5_byof_lock.json`），执行 SONAME 改写、GNU Hash 等长符号隔离与 `libappFwBoot_g5.so` 派生，并在本地将宿主机开源/系统中文字体与 Sony PUA 图标字形合并为 `cn_wIcon.ttf`（可选 `--font <本地_upm2048_字库.ttf>`），同时合成 CC0 快门音兜底 WAV。
- 输出 `PASS | GEN5_BYOF_IMPORT_OK` 后所有转换产物暂存于本地 `.astra_local/gen5_staged/`（Git 自动忽略）。

#### Step 2：运行 `doctor` 执行本地与真机只读体检

```powershell
# 连接相机开机（四代界面，未按 Fn/C1）后执行：
uv run python astra_usb.py doctor

# 若暂未连机，可先执行纯离线完整性自检：
uv run python astra_usb.py doctor --offline
```

- 自动核验 `prebuilt/armv7/` 8 件预编译载荷 SHA-256、4 包 100 款胶片滤镜包、BYOF 就绪态、USB 双 PID 握手、相机固件版本 `30110_06.2026060501` 以及 `MAPS_V4_HITS=0`。

#### Step 3：一键 `O_DIRECT` 原厂金库锁定 + 动态合成 Bundle + 6 级防撕裂固化

```powershell
uv run python astra_usb.py install --confirm
```

- **自动防脑裂金库备份**：首次连接该机身时，自动上传 `astra_odirect_dump` 绕过 `WBI1` 页缓存遮蔽，以 `O_DIRECT` 完整导出原厂 `nflasha15`、`nflasha5`、`nflasha7`、`nflasha2` 四分区并通过 30 组 `ext2` 位图校验，加只读锁封存至 `.astra_local/vault/<wbi_id>/factory/.vault_locked`（若机身已被改写，`G-PURE` 门禁会自动拒止污染金库）。
- **动态合成与 6 级事务写入**：基于该机自身原厂镜像动态合成 12 页 `AV4B0001` 事务包，同步推送 `/log/astra_g5` 五代环境与 `/log/astra_backup/factory/viewUnified4.so` 原厂兜底，随后在 `/usr ro` 只读挂载态按正序 6 级 `O_DIRECT` 写入并完成 300 MiB 整盘物理 NAND SHA-256 终审（全程约 5~8 分钟）。
- **刷后退场与单按 `C1` 直达设置（务必按顺序操作）**：
  1. 终端打印 `PASS | ASTRA_USB_SOLIDIFIED` 后，**先将相机电源开关拨至 `OFF`**，等待底盘指示灯熄灭约 3 秒完成 FTL 干净挂起；
  2. **拔掉电脑 USB 数据线**，重新拨 `ON` 开机；
  3. *（仅首次设置一次）* 进入原厂四代 `MENU -> 拍摄设置2 -> ［自定义键］（静止影像）`，将 **［自定义按钮 1］（`C1`）** 设为 **［阶段曝光中自拍定时］**（对应默认 `--c1-idx 63`），确保机身顶部模式切在 **「静止影像（拍照）」模式** 后拨 `OFF -> ON` 保存一次；
  4. 此后每次开机确保**已安装镜头**且停在四代 **「静止影像（拍照）」取景界面**（切勿停在四代视频或 S&Q 模式），**单按一次 `C1`** 即可 1~2 秒直达五代 ASTRA 系统（进入五代后再切换视频/S&Q 均可正常使用），在四代按物理 **`Fn`** 仍秒开原厂快捷菜单！
- **日常零 `/usr` 热更新**：后续升级 `appFwBoot_ramlive.so` 或免重刷切换触发键（如 `--c1-idx 18`［变焦范围］、`--c1-idx 27`［闪光补偿］），只需运行 `uv run python astra_usb.py update-ramlive --c1-idx 63`（零触碰 `/dev/nflasha15`）。

#### Step 4：随时一键 6 级逆序对称还原 100% 原厂 `/usr`

```powershell
# 仅将 /dev/nflasha15 (300 MiB) 逐字节还原回本机原厂金库 SHA-256：
uv run python astra_usb.py restore --confirm

# 还原 /usr 的同时一并清理 /log/astra_g5 与 /log/astra_backup 外置目录：
uv run python astra_usb.py restore --confirm --purge-g5
```

- 按逆序 `10(V4IN)→20(LDIR)→30(BMAP)→35(OINO)→40(DATA)→50(SBGD)` 写回本机金库原厂块，并经整盘 300 MiB `O_DIRECT` SHA-256 校验与机身原厂哈希一致后输出 `PASS | ASTRA_USB_FACTORY_RESTORED`。

---

## 开发者源码重编、QEMU 仿真与 Pico Fastboot 路径（进阶）

### 开发者环境前置准备

| 输入 / 工具 | 来源 / 说明 | 本地放置 |
| :--- | :--- | :--- |
| **ZV-E10 FW 2.03 固件包** | [Sony 官方下载页](https://www.sony.com/electronics/support/e-mount-body-zv-e-series/zv-e10/downloads) | 任意本地目录（如 `Update_ZVE10V203.dmg`） |
| **本机原厂 `nflasha15.bin` / `nflasha5.bin`** | 由 `astra_usb.py backup` 导出或从本机读出（见 [docs/firmware-extraction.md](docs/firmware-extraction.md)） | `firmware/backup/`（Git 已忽略） |
| **ZV-1M2（Gen 5 ASTRA）解包目录** | 从合法持有的 ZV-1M2 官方固件解包，含 `lib/` 与 `share/app/` | 任意本地目录，如 `D:\fw\zv1m2_unpacked` |
| **Python 3.10+ / `uv` + `ziglang`** | 仅在修改 `src/*.c/*.h/*.S` 需要从源码重编 ARMv7 载荷时拉取 `ziglang` 与 `capstone` | 宿主机 |
| **WSL2（可选）** | 阶段 B QEMU `prepare_astra_qemu.sh` 打包 `astra.cpio` 与运行 QEMU 需要 | 宿主机 |
| **RP2040 Pico + USB-C 24pin 小板 + 电阻** | 仅用于 `/usr` 无法挂载时的底层 Fastboot（`18D1:4EE0`）硬件救砖兜底 | 硬件 |

> 预编译开源载荷说明：全新克隆仓库已在 `prebuilt/armv7/` 追踪全部 8 件零专有字节 ARMv7 载荷（详见 [prebuilt/README.md](prebuilt/README.md)），并在 `tools/flash/camtool/payload/luts/` 追踪 3 包 `.zplook` 滤镜，开箱即可运行 `astra_usb.py` 与 `verify_oss_usb_suite.py`（`OSS01..OSS06`）。开发者修改 `src/` 后执行 `build_ramlive.py` 等构建脚本即可原地重编并核验。

### Stage 0：准备固件输入

```powershell
uv run python tools/build/prepare_inputs.py `
  --gen4-image firmware/backup/nflasha15.bin `
  --gen5-root <你的_ZV1M2_解包根目录>
```

脚本会把四代宿主与底盘库提取至 `firmware/gen4/`，把五代核心库与 232 项 UI 资源整理至 `firmware/gen5/`；若本机 `/lib/libIMDB.so` 为 37,204 B 固件版，会自动提取为 `libIMDB_fw_37204.so`（也可用 `--gen4-fw-imdb` 显式指定）。详见 [docs/firmware-extraction.md](docs/firmware-extraction.md) 与 [firmware/README.md](firmware/README.md)。

### 阶段 A：纯内存态零刷机验证（`ramlive_launch.py`）

相机正常开机（四代原厂 UI）并连接电脑 USB（MSC/Jiritsu 通道可用）后执行：

```powershell
# 0. 若尚未生成 firmware/gen5/lib/libOb5.so 与 libmp5.so，先执行 SONAME 改写（build_ramlive.py 依赖这两个名字）
uv run --with pyelftools python tools/build/p2_patch_soname.py

# 1. 编译纯内存态产物（appFwBoot_ramlive.so / libJit_ramlive.so / ramlive_rss_probe），并执行 M01..M09 离线自检
uv run --with ziglang --with pyelftools python tools/build/build_ramlive.py

# 2. 主机离线自检（RML01..RML06）
uv run python tools/flash/ramlive_launch.py self-test

# 3. 幂等同步 /log/astra_g5 引导器、滤镜兜底包与默认快门音（零写入 /usr /setting WBI1）
uv run python tools/flash/ramlive_launch.py stage-booter

# 4. 分阶段纯内存触发：1=体检+MWF COW+MS_BIND，2=装载 6 库与 2730 构造，3=显式授权热切点屏
uv run python tools/flash/ramlive_launch.py trigger 1
uv run python tools/flash/ramlive_launch.py trigger 2
uv run python tools/flash/ramlive_launch.py trigger 3 --confirm

# 5. 只读采集相机端状态与 ramlive.log
uv run python tools/flash/ramlive_launch.py status
```

- `trigger revert`（Stage 9）可在 Stage 2/3 装载五代库**之前**还原内存 COW/挂载绑定；一旦已装载五代库，请直接开关机恢复原厂。
- 所有新功能应先在本阶段完成真机稳定性验证（含开关机、休眠唤醒、回放、拍照录像、竖屏切换），再考虑进入阶段 C 固化。

### 阶段 B：QEMU（`-M zve10`）Web UI 仿真

前置环境（支持 `-M zve10` 的 QEMU 11.1.2、Sony ARM Linux 内核 `Image`、基础 `initramfs-ui`）见 [docs/qemu-prerequisites.md](docs/qemu-prerequisites.md)。默认工作目录为 `~/zve10-qemu/work`，可通过 `ZVE10_QEMU_WORK` 覆盖。

```powershell
# 1. 四代宿主预处理与五代库 SONAME / 符号隔离
uv run --with pyelftools python tools/build/patch_im_elf.py
uv run --with pyelftools python tools/build/patch_mwf_shadow.py
uv run --with pyelftools python tools/build/patch_libobj.py
uv run --with pyelftools python tools/build/p2_patch_soname.py
uv run --with pyelftools python tools/build/batch_rename_g5.py

# 2. 编译 QEMU 目标引导垫片与符号桩
uv run --with ziglang --with pyelftools python tools/build/build_libobjshim.py
uv run --with ziglang --with pyelftools python tools/build/build_appfwboot.py --target qemu

# 3. 生成 QEMU 专用 libIMDB（优先使用 37,204 B 固件版；若只有 37,044 B dump 版见下方说明）
uv run python tools/build/generate_hybrid_imdb.py --variant fw
uv run python tools/qemu/patch_imdb_qemu_fw.py

# 4. 在 WSL 中打包 astra.cpio 并启动浏览器触控台
wsl -e bash tools/qemu/prepare_astra_qemu.sh
.\tools\qemu\start-astra-web.ps1 -Port 8765 -OpenBrowser
```

- 若只有 37,044 B dump 版 `libIMDB`，第 3 步改为：`uv run python tools/build/generate_hybrid_imdb.py --variant dump`，再执行 `uv run python tools/qemu/patch_imdb_qemu_fw.py --src build_out/libIMDB_g5.so --out build_out/libIMDB_qemu_astra.so`。
- 浏览器访问 `http://127.0.0.1:8765/`，支持鼠标点击/拖拽触控、物理按键、冷启动模式直达（`-BootMode menu|shooting|normal`）与实时串口日志；输出为 **640×480 Morton Z-order RGBA4444** 软件光栅帧缓冲。

### 阶段 C：H8 离线镜像构建 + Gate G0→G6 安全 5 分片刷入

#### C.1 构建 H8 目标镜像（离线、不连机）

```powershell
# 若尚未生成 firmware/gen5/lib/libOb5.so 与 libmp5.so，先执行 SONAME 改写
uv run --with pyelftools python tools/build/p2_patch_soname.py

# 编译 appFwBoot_ramlive.so + viewUnified4_astra.so，并基于原厂 nflasha15.bin 生成洁净 ext2 镜像
# 内置 V01..V08 全盘校验（含 build_ramlive.py M01..M09、ext2 fsck、WBI1 零冲突、原厂哈希核对）
uv run --with ziglang --with pyelftools python tools/build/build_v4_shim_image.py
```

预期产物：`build_out/appFwBoot_ramlive.so`（514,348 B）、`build_out/viewUnified4_astra.so`（20,040 B）、`build_out/nflasha15_v4shim.bin`（314,572,800 B，5 个 256 KiB 差异分片），终端最终输出 `PASS | V01..V08 校验完成 (失败=[])`。

#### Gate G0：主机离线产物哈希与 Dry-Run 预检（不连机）

```powershell
$env:PYTHONUTF8 = "1"
@'
import hashlib
from pathlib import Path

EXPECTED = {
    "firmware/backup/nflasha15.bin": (314572800, "d9ad99548522727adf140437cc66bbac8e0111bb43eeab4440b8f9370fce4821"),
    "build_out/nflasha15_v4shim.bin": (314572800, "f27687e2eb8354f0d9b845d01a814ad9a41030d6de9ac0db03868f04dcccc83f"),
    "build_out/viewUnified4_astra.so": (20040, "3a0da95cd00803c2ac215759720c698d5759eb8df12dfede0e1f883d2dd0888d"),
    "prebuilt/armv7/appFwBoot_ramlive.so": (523104, "7fac3265bdb4d8b59a2e191350bd6084127328eacf4865f1063deafe86e810b2"),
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

**放行判据**：全部哈希断言通过，且 `--dry-run` 输出 `与 nflasha15.bin 相比 5 个块不同`、`将写入 5 块 = 1.2 MiB (5 次 Sparse 传输)`（实际 5 × 256 KiB = 1.25 MiB）。

#### Gate G1：机身物理前置项确认

- **已安装 E 卡口镜头**，相机处于四代 **「静止影像（拍照）」模式**，电池至少 2 格（≥ 50%）。
- 在四代原厂菜单 **「自定义键（拍摄）」→ 将 `C1` 设为「图片配置文件」（Picture Profile）**（对应 `idx=51` `ViewPictureProfileToInstance`）；物理 `Fn` 固定走 `idx=28` `ViewFnMenuToInstance` 原生直通四代快捷菜单。设置后拨 `OFF -> ON` 保存一次。
- 可选：相机四代开机 USB 模式下幂等复跑 `uv run python tools/flash/ramlive_launch.py stage-booter`；全部 `[SKIP]` 即确认 `/log/astra_g5` 资产一致（约 5 秒）。

#### Gate G2：动态探测 Pico 串口并注入 `stage1.bin` 进入 Fastboot（`18D1:4EE0`）

按接线表接好 Pico 与 24pin 小板，给相机装电池；在 15 秒注入窗口内确保相机处于 `ON`（带 GP27 复位脉冲的接线可在窗口内由 `OFF` 拨至 `ON`）。

```powershell
# 1. 动态枚举非 ACPI 串口并校验 zve10_uart_od 15 握手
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
'@ | uv run --with pyserial python -

# 2. 15 秒串口注入 stage1.bin（将 <PICO_PORT> 替换为上一步检出的端口）
uv run --with pyserial python tools/flash/hardware/inject_payload.py `
  --port <PICO_PORT> `
  --file tools/flash/hardware/stage1.bin `
  --duration 15 `
  --record-gap 0.002
```

看到一次约 `0.4 s` 长闪并转入每 2 秒短闪后，立即拔下 24pin 小板，30 秒内改用普通 USB-C 数据线直插电脑主板后置 USB 口：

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
raise SystemExit("FAIL: 未检测到 18D1:4EE0 Fastboot 设备（检查 USB 线或 Zadig WinUSB/libusbK 驱动）")
'@ | uv run --with pyusb --with libusb-package python -
```

#### Gate G3：Fastboot 只读基线硬门禁（统一 `ToolkitFastbootClient`）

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
'@ | uv run --with pyusb --with libusb-package python -
```

**放行判据**：输出 `PASS | BASELINE_FACTORY_CONFIRMED` 且 `WBI1` 512 B 校验 100% 一致，才允许在 G4 携带 `--diff-from`。若为 `ALREADY_V4SHIM_SUPERBLOCK`，跳过 G4 直接执行 G5 整盘 SHA-256；若为其他指纹，去掉 `--diff-from` 直接全量刷入（约 40 秒）或恢复出厂。

#### Gate G4：执行 5 分片（1.25 MiB）差量刷入 + 自动逐字节回读校验

```powershell
$env:PYTHONUTF8 = "1"
uv run --with pyusb --with libusb-package python tools/flash/flash_robust.py `
  --image build_out/nflasha15_v4shim.bin `
  --diff-from firmware/backup/nflasha15.bin `
  --reset-progress `
  --flash
```

**放行判据**：输出 `回读逐字节校验 100% 一致！(5 段, ...)` 与 `刷写完成：写入 1.25 MiB`，且退出码为 `0`。

#### Gate G5：刷后整分区 300 MiB SHA-256 终极确认与干净退场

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

看到 `PASS | FULL_300MB_NFLASHA15_AND_WBI1_100%_VERIFIED` 后：**拔掉所有 USB / Pico 连接线 → 相机开关拨至 `OFF` → 取出电池静置 5 秒后装回开机**。

#### Gate G6：真机冷 / 暖双路径验收矩阵

> 测试单按 `C1` 进入五代时，请确保**已安装镜头**、拔掉电脑 USB 数据线，且开机停在四代 **「静止影像（拍照）」取景模式**（切勿在四代动态影像/视频或 S&Q 模式下按 `C1`）。

| 序号 | 测试路径 | 用户动作 | 期望结果（通过判据） |
| :---: | :--- | :--- | :--- |
| 1 | **首次冷启动进四代** | 拔线、重装电池、拨 `ON` 开机 | 零重启直入原厂四代取景画面；若尚未绑定 `C1`，在菜单将拍摄 `C1` 设为「图片配置文件」后拨 `OFF -> ON` 完成一次正常暖启动保存 |
| 2 | **WBI1 暖启动 · `Fn` 直通** | 正常拨 `OFF -> ON` 开机，按物理 `Fn` | 秒开原厂四代底部快捷菜单（`idx=28` 直通 `viewUnified4_orig.so`，无延迟、不误触五代） |
| 3 | **WBI1 暖启动 · `MENU+C1` 锁四代** | 按住 `MENU` 不放再按 `C1` | 弹出原厂四代「图片配置文件」，并在纯内存 `/tmp_network/s4` 写入会话锁；本轮不关机后续单按 `C1` 均留在四代 |
| 4 | **WBI1 暖启动 · 单按 `C1` 进五代** | 重新拨 `OFF -> ON` 开机（USB 拔除），单按 `C1` | 约 1–2 秒平滑切入五代 ASTRA UI；触控单次点击直达、回放进退不黑屏、回放按 `Fn` 无崩溃、休眠半按快门 `S1` 正常唤醒 |
| 5 | **拔电池冷启动稳定性** | 正常关机 `OFF` → 拔电池静置 10 秒 → 装回电池拨 `ON` | `/sbin/init` 冷启动零看门狗重启环，稳定进入四代取景，单按 `C1` 正常切入五代 ASTRA |

---

## 文档与 AI Skills 索引

- **展示页与核心文档**：
  - [AGENTS.md](AGENTS.md) / [CLAUDE.md](CLAUDE.md) —— **AI Agent 纯 USB 安全刷机防踩坑规范与用户一键复制提示词（首选必读）**
  - [docs/index.html](docs/index.html) —— 开源展示页（中文 / English 切换、AI Agent 一键复制提示词、交互式按键分流模拟器、5 分片物理映射与 Gate 步进器）
  - [prebuilt/README.md](prebuilt/README.md) —— `prebuilt/armv7/` 8 件零专有字节开源预编译载荷说明与可复现构建命令
  - [AGENT_USB_SOLIDIFY_INDEX.md](AGENT_USB_SOLIDIFY_INDEX.md) —— 免 Pico 纯 USB `O_DIRECT` 6 级防撕裂固化与对称还原执行索引（**现行纯 USB 权威**）
  - [AGENT_UX_FIX_INDEX.md](AGENT_UX_FIX_INDEX.md) —— H10..H13 体验修复（`c1_v4_idx=63` 单按直达、触控零死区、回放零断触）免重刷部署与日志终审索引
  - [AGENT_FLASH_INDEX.md](AGENT_FLASH_INDEX.md) —— Pico Fastboot 硬件兜底刷入与底层救砖索引（Gate G0→G6）
  - [RE_LEDGER.md](RE_LEDGER.md) —— 逆向实证账本（已证实事实、H9/H_OSS 纯 USB 闭环、H10..H13 状态、死路清单）
  - [docs/architecture.md](docs/architecture.md) —— 4 张系统架构图与核心组件映射
  - [docs/methodology.md](docs/methodology.md) —— 跨代移植四大工程公理与逆向方法论
  - [docs/new-menu-and-solidify-retrospective.md](docs/new-menu-and-solidify-retrospective.md) —— R37–R79 新菜单修复与 WBI1 固化破案完整复盘
  - [docs/firmware-extraction.md](docs/firmware-extraction.md) —— 固件提取与基线校验教程
  - [docs/qemu-prerequisites.md](docs/qemu-prerequisites.md) —— QEMU `-M zve10` 与内核前置环境搭建
  - [firmware/README.md](firmware/README.md) —— `firmware/` 本地输入占位说明
  - [docs/hardware-flashing-and-recovery.md](docs/hardware-flashing-and-recovery.md) —— 历史刷机/沙盒/救砖说明（含旧 `check_image.py` 流程，**仅作历史参考，H8 不得混用**）
  - [OPERATIONS_RUNBOOK.md](OPERATIONS_RUNBOOK.md) / [docs/OPERATIONS_RUNBOOK.md](docs/OPERATIONS_RUNBOOK.md) —— 历史运行手册
  - [THIRD_PARTY_NOTICES.md](THIRD_PARTY_NOTICES.md) —— 第三方组件、上游衍生代码与许可证归属
  - [CITATION.cff](CITATION.cff) —— 项目引用与上游署名元数据
- **Fastboot 上游文档**：
  - [tools/flash/toolkit_fastboot/README.md](tools/flash/toolkit_fastboot/README.md) —— Toolkit Fastboot 协议与工具链总览
  - [tools/flash/toolkit_fastboot/pico/README.md](tools/flash/toolkit_fastboot/pico/README.md) —— Pico 开漏发送器固件编译与使用
  - [tools/flash/toolkit_fastboot/docs/hardware.md](tools/flash/toolkit_fastboot/docs/hardware.md) —— 硬件接线与 LED 状态
  - [tools/flash/toolkit_fastboot/docs/long-session.md](tools/flash/toolkit_fastboot/docs/long-session.md) —— Darwin `0x16` 长会话保活
- **内置 AI Agent Skills（`.agents/skills/`）**：
  - [`zve10-astra-pure-usb`](.agents/skills/zve10-astra-pure-usb/SKILL.md) —— **免 Pico / 免 Zig 纯 USB 一键备份、固化、热更新与无损还原专职 Skill（刷机首选）**
  - [`zve10-astra-overview`](.agents/skills/zve10-astra-overview/SKILL.md) —— 项目总览与任务路由
  - [`zve10-astra-qemu`](.agents/skills/zve10-astra-qemu/SKILL.md) —— QEMU 仿真构建、软光栅与 Web 触控调试
  - [`zve10-astra-porting`](.agents/skills/zve10-astra-porting/SKILL.md) —— 真机 USB 沙盒、镜像构建、差量刷写与救砖
  - [`zve10-astra-methodology`](.agents/skills/zve10-astra-methodology/SKILL.md) —— 跨代符号隔离、栈帧分析与崩溃定位方法论

---

## 上游致谢 / Acknowledgements

本项目建立在以下开源研究与工程工作之上，谨向各上游作者与社区致谢：

- [nolan2628/ZVE10-Astra-Public](https://github.com/nolan2628/ZVE10-Astra-Public)（GPL-3.0）—— 上游基础架构与早期跨代移植工程基线（含 `camtool` 上游；详见 [CITATION.cff](CITATION.cff)）。
- [nolan2628/ZVE10-Plugin](https://github.com/nolan2628/ZVE10-Plugin)（GPL-3.0）—— 4 组 100 款 `ZPLOOK01` 胶片滤镜包（`01_default_67.zplook` / `02_fuji_12.zplook` / `03_arri_10.zplook` / `04_vlog_alchemy_11.zplook`）、LIRO 硬件 3D LUT / 色彩矩阵钩子与 SHM 协议（`r72_lut_blob.h` / `r72_lut_hw.h` / `r72_lut.h` / `r72_lut_dec.h`）、33 位点视频超采样表（`r72_hires_tbl.h` / `r38_og.h`）、机背屏幕实时校色优化（`r40_cal.h`）以及 AWB/RAW 位深/监看伪色/录像锁定（`r80_avcam_patch.h` / `r82_monitor.h` / `r83_assist.h`）的上游实现来源。
- [dino2048/zv-e10-toolkit](https://github.com/dino2048/zv-e10-toolkit)（MIT）—— 索尼微单 Fastboot 协议、`stage1.bin` / `stage2-flash.bin` 1 MiB Sparse 刷写与 Darwin `0x16` 硬件保活。
- [dino2048/ZV-E10-Mods](https://github.com/dino2048/ZV-E10-Mods)（GPL-3.0）—— ISO AUTO 最小快门速度（`r74_minss`）移植来源。
- [chocotan/zve10-qemu](https://github.com/chocotan/zve10-qemu) —— QEMU `-M zve10` 机器模型与 ZV-E10 仿真环境。
- [DavidBuchanan314/ILCE-7M4-RE](https://github.com/DavidBuchanan314/ILCE-7M4-RE) —— Sony Gen4/Gen5 逆向研究与固件解包支持。
- [erlla/sony-a7m4-custom-firmware](https://github.com/erlla/sony-a7m4-custom-firmware) —— 自定义固件、刷写流程与自定义 LUT 训练方案。
- [751K/sony-look-bridge](https://github.com/751K/sony-look-bridge) —— Creative Look `FL`/`VV` 提取与跨机型桥接。

其他第三方组件（`ma1co/Sony-PMCA-RE`、`ma1co/fwtool.py`、`chocotan/a7c2-qemu` 等）与许可证归属详见 [THIRD_PARTY_NOTICES.md](THIRD_PARTY_NOTICES.md)。

---

## License

本仓库整体（含源码、脚本、`prebuilt/armv7/` 预编译载荷、`.zplook` 滤镜资产与文档）采用 **[GNU General Public License v3.0 (GPL-3.0)](LICENSE)** 开源。任何借鉴、修改或二次分发本仓库代码与产物的衍生作品，均须保留原版权与出处署名（参见 [CITATION.cff](CITATION.cff) 与 [THIRD_PARTY_NOTICES.md](THIRD_PARTY_NOTICES.md)）并以相同 GPL-3.0 协议开源；内置的宽松协议第三方组件（如 MIT 协议的 `Sony-PMCA-RE`、`zv-e10-toolkit`）保留其各自许可声明。本项目为独立开源研究，与 Sony Group Corporation 无关联，不包含或分发任何 Sony 专有固件、镜像或 UI 资源。
