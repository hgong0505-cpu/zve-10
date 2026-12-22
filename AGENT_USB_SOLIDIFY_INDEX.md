# zve10菜单插件 免 Pico 纯 USB 还原与首次固化：Agent 自动执行索引 (`AGENT_USB_SOLIDIFY_INDEX.md`)

> **适用机型与固件**：Sony ZV-E10 · 系统固件 `v2.03` (`30110_06.2026060501`)  
> **方案代号**：H9-R4 — 免 Pico 纯 USB 只读挂载态 `O_DIRECT` 6 级防撕裂对称还原 (`restore`) 与首次固化 (`install`) 真机端到端验证  
> **普通用户首选入口**：日常纯 USB 一键备份、刷入、热更新与无损还原请优先阅读根目录 **[`AGENTS.md`](AGENTS.md)** 并使用顶层统一入口 `astra_usb.py`；本文件为底层 `verify_h9_live_e2e.py` 端到端回归测试索引。  
> **工作区根目录**：`<本仓库克隆根目录>`  
> **前置已完成状态**：H9-R1/R2 离线加固（`V01..V08`, `U01..U08`, `UVD01..UVD05`, `JB01..JB04`, `FI01..FI04`, `JL01..JL04`）与 H9-R3/R4 真机纯 USB 首次固化/对称还原全闭环验证已通过。  
> **硬件兜底**：极端情况下可使用 RP2040 Pico Fastboot 硬件兜底（应急流程见 `AGENT_FLASH_INDEX.md`）。

---

## 0. Agent 执行铁律与安全红线

1. **强制工作目录与编码**：
   - 所有命令必须先 `cd` 至本仓库克隆根目录下执行，并保持 `$env:PYTHONUTF8 = "1"`。
2. **严禁阻塞超时与并发争用 USB**：
   - 单遍 300 MiB `/dev/nflasha15` `O_DIRECT` 扫描真机实测耗时 **`91.5s`**；单次 `restore` 或 `install` 含写前扫描 + 6 级写回读 + 写后整盘扫描共约 **`190s`**，全自动 `full-cycle` 含两次独立 `preflight` 复核共约 **`8 ~ 10 分钟`**。
   - **必须**使用 `localmcp-guard.job_spawn(kind="shell", notify=true)` 后台运行，且**同一时刻只允许运行 1 个触碰相机 USB 的作业**（禁止并发争抢 WinUSB 句柄）。
3. **分区与原厂母盘保护红线**：
   - 仅允许通过 `usb_v4_deploy.py` / `verify_h9_live_e2e.py` 操作 `/dev/nflasha15` 的 12 个 4KB 差分页（`AV4B0001` 事务包硬锁）。
   - **严禁**触碰 `nflasha5` (`WBI1`)、`nflasha2` (`/setting`)、`nflasha3`、`nflasha7`；**严禁**运行废弃的 `tools/flash/solidify_deploy.py` 或执行 `mount -o remount,rw /usr`；**严禁**覆盖 `firmware/backup/nflasha15.bin` (`d9ad9954...`) 原厂黄金母盘。
4. **机身前置条件**：
   - **相机必须先安装好 E 卡口镜头**，开机处于四代 **「静止影像（拍照）」界面**（勿停在视频或 S&Q 模式），USB 模式为「大容量存储 (MSC `054C:0D95`)」或已认证的「服务模式 (`054C:0336`)」，电量 >= 50%。
   - 本次开机后**未按过 `Fn` 或 `C1`**（确保 `MAPS_V4_HITS=0`；若报 `MAPS_V4_HITS!=0`，只需提示用户拨相机电源 `OFF -> ON` 且不按按键即可恢复 `MAPS_V4_HITS=0`）。

---

## 1. 标准自动化执行路径（推荐：一键全自动闭环）

编排脚本 `tools/flash/verify_h9_live_e2e.py` 已内置完整闭环：先将当前 Pico 刷入的 Stage 2 固化态（`f27687e2...`）通过纯 USB 6 级逆序还原回 100% 原厂基线（`d9ad9954...`），清除 `/log/astra_backup/factory/viewUnified4.so` 以模拟全新无 Pico 机器，再从 `FACTORY_PURE` 执行纯 USB 6 级正序固化回到 `V4SHIM_SOLIDIFIED`（`f27687e2...`），并输出结构化报告 `build_out/h9_r4_live_report.json`。

### Step 1：用 `job_spawn` 启动一键全自动闭环（约 8~10 分钟）
```powershell
.\.venv\Scripts\python.exe tools\flash\verify_h9_live_e2e.py full-cycle --confirm --purge-v4-fallback
```

### Step 2：自动放行判据（全部满足即为 H9-R4 完全通过）
1. **离线门禁 `[Gate 0]`**：打印 `PASS | H9_R4_OFFLINE_GATE_OK`（`firmware/backup/nflasha15.bin` = `d9ad9954...`、`nflasha5.bin` 含 `WBI1`、`UVD01..UVD05` 与 `JB01..JB04` 全通过）。
2. **纯 USB 还原 `[Step 1]`**：
   - 依次打印逆序提交 `RANK_COMMIT_OK=10` (`V4IN`) → `20` (`LDIR`) → `30` (`BMAP`) → `35` (`OINO`) → `40` (`DATA`) → `50` (`SBGD`)；
   - 独立复核 `preflight` 确认 `PARTITION_STATE=FACTORY_PURE`、`MATCH_ORIG=12/12`、`ODIRECT_SHA256=d9ad99548522727adf140437cc66bbac8e0111bb43eeab4440b8f9370fce4821`；
   - 打印 `PASS | H9_R4_STEP1_RESTORE_VERIFIED`。
3. **纯 USB 固化 `[Step 2]`**：
   - 自动从原厂母盘提取并上传 `/log/astra_backup/factory/viewUnified4.so` (`ed8b50adec819287...`)，重置 `/log/astra_state/fail_v2 = 0`；
   - 依次打印正序提交 `RANK_COMMIT_OK=10` (`DATA`) → `20` (`OINO`) → `25` (`BMAP`) → `30` (`LDIR`) → `40` (`V4IN`) → `50` (`SBGD`) 及 `PASS | USB_V4_INSTALL_OK`（真实物理写入，非 `ALREADY_TARGET` 短路）；
   - 独立复核 `preflight` 确认 `PARTITION_STATE=V4SHIM_SOLIDIFIED`、`MATCH_SHIM=12/12`、`ODIRECT_SHA256=f27687e2eb8354f0d9b845d01a814ad9a41030d6de9ac0db03868f04dcccc83f`；
   - 终审打印 `PASS | H9_R4_LIVE_E2E_COMPLETE mode=full-cycle` 并生成 `build_out/h9_r4_live_report.json`。

---

## 2. 可选分步执行路径（如需在「还原原厂后」人工拨一次 `OFF -> ON` 观察原厂态）

若希望在还原回原厂与重新纯 USB 固化之间插入一次相机开关机：

1. **阶段 A（仅纯 USB 清除固化回原厂）**：
   ```powershell
   .\.venv\Scripts\python.exe tools\flash\verify_h9_live_e2e.py restore-verify --confirm --purge-v4-fallback
   ```
2. **中间动作**：提示用户拨相机电源 `OFF` 等 3 秒再拨 `ON`（切勿按 `Fn`/`C1`），保持 USB 连接。
3. **阶段 B（仅纯 USB 从原厂基线首次固化）**：
   ```powershell
   .\.venv\Scripts\python.exe tools\flash\verify_h9_live_e2e.py install-verify --confirm
   ```

---

## 3. 刷后机身物理验收与异常回滚

### 3.1 刷后机身物理退场（务必遵守顺序）
当 `H9_R4_LIVE_E2E_COMPLETE` 通过后，提示用户按以下顺序操作以触发 `nand.ko` `mumindrv_suspend` 干净挂起并清空 `WBI1` 会话 VFS 缓存：
1. **先将相机电源开关正常拨至 `OFF`**（等待底盘指示灯熄灭，约 2~3 秒）；
2. **拔掉电脑 USB 数据线**（插着 USB 处于 MSC 屏幕时四代机身不响应拍摄自定义键 `C1`）；
3. **确认已装镜头并处于四代「静止影像（拍照）」模式，重新拨 `ON` 开机**：
   - 按 **`Fn`**：直通四代原厂底部快捷菜单；
   - 在拍照取景界面单按 **`C1`**（默认绑定［阶段曝光中自拍定时］`idx=63`）：1~2 秒平滑切入五代 ASTRA UI（切勿在四代视频/S&Q 模式下按 `C1`）；
   - （可选）拨 `OFF` → 拔电池静置 10 秒 → 装回开机，验证冷启动零重启环且单按 `C1` 正常进五代。

### 3.2 异常恢复预案
- **情况 1：纯 USB 写入中途断线导致 `PARTITION_STATE=PARTIAL_RECOVERABLE`**  
  `astra_usb_v4_tx` 原生支持从 `ST_PARTIAL` 断点幂等续跑：重连 USB 后直接重跑 `restore-verify --confirm` 或 `install-verify --confirm` 即可自动收敛至完整哈希。
- **情况 2：USB 服务通道无法连接且需底层救砖**  
  本机具备 Pico Fastboot 兜底，切至 `AGENT_FLASH_INDEX.md` 执行 `restore_factory_pure.py --fresh` 或 `flash_robust.py --image build_out/nflasha15_v4shim.bin --reset-progress --flash`（约 40 秒全盘恢复）。
