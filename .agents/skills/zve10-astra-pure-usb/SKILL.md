---
name: zve10-astra-pure-usb
description: >-
  Primary guided workflow for flashing, hot-updating, or restoring Gen 5 ASTRA on
  Sony ZV-E10 (FW 2.03) over pure USB without RP2040 Pico or Zig compiler via
  astra_usb.py. Use FIRST whenever a user wants to install, flash, update, backup,
  or restore their ZV-E10 camera.
---

# ZV-E10 ASTRA 免 Pico / 免 Zig 纯 USB 安全刷机与无损还原 Skill

当用户希望给 Sony ZV-E10 刷入五代 ASTRA、更新 `appFwBoot_ramlive.so`、切换 `C1` 触发键或还原回 100% 原厂固件时，**必须优先使用本 Skill 与根目录 [`AGENTS.md`](../../../AGENTS.md)**（无需 RP2040 Pico 注入器，无需 `ziglang` 编译环境）。

---

## 1. 执行前必守红线

1. **只允许调用 `astra_usb.py`**：严禁运行 `mount -o remount,rw /usr`、无 `O_DIRECT` 的 `dd`，或任何已硬锁旧脚本（`solidify_deploy.py`、`usb_safe_deploy.py` 写子命令、`cam.py backup/restore/patch`）。
2. **分区与原厂金库保护**：仅操作 `/dev/nflasha15` 的 12 个 4KB 差分页；零触碰 `nflasha5` (`WBI1`)、`nflasha2` (`/setting`)、`nflasha3`、`nflasha7`；严禁删除 `.astra_local/vault/` 或跨相机混用 `v4_usb_tx.bundle`。
3. **防超时截断与单进程访问**：`install` / `backup` / `restore` 耗时 **4~8 分钟**，必须设置终端超时 `>= 900s`（15 分钟）或后台等待结束；同一时刻只允许 1 个进程访问相机 USB。
4. **机身物理前置条件（装镜头 + 拍照模式 + `MAPS_V4_HITS=0`）**：**刷机前与开机进入五代前必须安装好 E 卡口镜头**，机身切至四代 **「静止影像（拍照）」模式**（严禁在四代视频/S&Q 模式下按 `C1` 进五代），固件版本为 `FW 2.03`（`30110_06.2026060501`），电量 >= 50%，USB 模式设为「大容量存储」，**开机后插 USB 前切勿按 `Fn` 或 `C1`**。

---

## 2. 标准四步交互流程

1. **离线体检与 BYOF 导入**：
   ```powershell
   $env:PYTHONUTF8 = "1"
   uv run python astra_usb.py doctor --offline
   uv run python astra_usb.py import-gen5 --from "<用户的_ZV1M2_解包根目录>"
   ```
2. **双 PID Zadig 驱动与连机体检**：
   - Windows 需在 Zadig（`Options -> List All Devices`）先后为 **`054C:0D95`**（大容量存储）和 **`054C:0336`**（运行一次 `doctor` 后自动重枚举出的服务模式）绑定 **`WinUSB`**。
   - 运行 `uv run python astra_usb.py doctor`，确认 `30110_06.2026060501`、`MAPS_V4_HITS=0`、**`/setting/mode/preload: 未启用 (空)`（`dmode != 3p`）**，且 `启动形态` 为 `WBI1` **或** `WBI_DROPPED | upm_bootmode=NORM`（H16 原生兼容曾执行过 `WBI_DROP` 的冷启动机身，全程零写 `/dev/nflasha5`，**严禁尝试写回 `WBI1` 头或魔改脚本绕过 `F02_WBI1_MAGIC`**，旧版请先 `git pull`；若报 `INVALID`、`WBI_DROPPED` 非 `NORM` 或 **`F_PRELOAD_CONFLICT` 第三方插件冲突** 则必须硬停——先用原插件卸载，如 `ZVE10-Plugin` 在 SD 卡根目录放空文件 `ZVP_UNINSTALL` 开机一次或运行 `--uninstall` + `--restore-warmboot`，否则按 `C1` 会黑屏；排除插件与视频模式后仍黑屏可在四代开机勿按 `C1`/`Fn` 插 USB 跑 `tools/flash/pull_live_c1_logs.py` 抓日志）。
3. **一键防脑裂备份 + 6 级防撕裂固化（超时设 `>= 900s`）**：
   ```powershell
   uv run python astra_usb.py install --confirm
   ```
   （日常热更新用 `uv run python astra_usb.py update-ramlive --c1-idx 63`；对称无损还原原厂用 `uv run python astra_usb.py restore --confirm [--purge-g5]`）。
4. **安全退场顺序（必向用户强调）**：
   - **先将相机拨至 `OFF` 等 3 秒指示灯熄灭** → **拔掉 USB 线** → **重新拨 `ON`**；
   - 首次刷入后在四代菜单将静止影像 `C1` 设为 **［阶段曝光中自拍定时］**（对应默认 `--c1-idx 63`），确认机身处于 **「静止影像（拍照）」模式** 并开关机一次保存；此后每次开机确保**已安装镜头且处于四代拍照模式**下单按 `C1` 秒进五代（进入五代后再切换视频/S&Q），按 `Fn` 直通四代。
