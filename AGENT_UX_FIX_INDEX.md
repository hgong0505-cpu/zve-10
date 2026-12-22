# zve10菜单插件 H10..H13 体验修复：Agent 自动部署与验收索引 (`AGENT_UX_FIX_INDEX.md`)

> **适用机型与固件**：Sony ZV-E10 · 系统固件 `v2.03` (`30110_06.2026060501`) · `/usr/lib/viewUnified4.so` 已完成纯 USB 块级固化 (`3a0da95cd00803c2...`)
> **普通用户热更新快捷入口**：日常更新 `appFwBoot_ramlive.so` 或切换 `--c1-idx` 请直接按 [`AGENTS.md`](AGENTS.md) 运行 `uv run python astra_usb.py update-ramlive --c1-idx 63`；本文件用于开发者拉取遥测日志与 `7/7 + H13` 量化审计。
> **工作区根目录**：`<本仓库克隆根目录>`
> **方案代号**：H10 (`C1` 单按直达) + H11/H12 (已真机验证通过 6/7) + **H13 (`0x4049` 60Hz IPC 去重收口、`REAL_RM_PRESENT` 剥离伪置位消除 `5,200+` 次 `orphan_s1`、`scr=0x0` 慢帧后 `10ms` 非阻塞触控排空合并窗)**
> **当前就绪状态**：H13-A / H13-B / H13-C 已全部落盘编译为 `build_out/appFwBoot_ramlive.so` (`450,624 B`, `sha256=b5d1413877d1e934a8f7af48aef835faed48133db273888caa1a94fb4c60a907`)，并通过 `M01..M09`、`C01..C27`、`FI01..FI04`、`JL01..JL04`、`JB01..JB04`、`UVD01..UVD05` 全链路离线安全门禁，可直接执行 Phase 1~3 免重刷 `/usr` 纯 USB 部署与真机 **7/7 + H13 遥测终审**。

---

## 0. Agent 执行铁律与安全红线

1. **零重刷 `/usr` 铁律**：
   - 本次修复 100% 通过更新 `/log/astra_g5/lib/appFwBoot_ramlive.so` 与 `/log/astra_state/c1_v4_idx` 生效。
   - **严禁**重刷 `/dev/nflasha15`，**严禁**触碰 `nflasha5` (`WBI1`)、`nflasha2` (`/setting`)，**严禁**覆盖 `firmware/backup/nflasha15.bin` (`d9ad9954...`)。
2. **非阻塞异步作业与单句柄纪律**：
   - 凡涉及等待相机插线、USB 上传或拉取日志的命令，统一在本仓库根目录下以长超时（`>= 300s`）或后台异步作业启动，**同一时刻仅允许运行 1 个触碰相机 USB 的作业**。
   - PowerShell 命令统一前置 `$env:PYTHONUTF8='1'`。

---

## 1. C1 单按直达索引对照表（免重刷可随时通过 `--c1-idx` 切换）

| `--c1-idx` | 四代菜单［自定义键］绑定名称 | `viewUnified4.so` 独占符号 (`view_id`) | 覆盖模式与特性 |
| :---: | :--- | :--- | :--- |
| **`63`** *(默认首选)* | **［阶段曝光中自拍定时］**（或［阶段曝光时的自拍］） | `ViewSelfTimerOnBracketToInstance` (`0x0b0`) | 四代**静止影像（拍照）模式**首按无弹窗直调，极冷门零误触 |
| **`18`** *(备选)* | **［变焦范围］**（数字变焦设置） | `ViewDgtlZoomSettingToInstance` (`0x02c`) | 四代**静止影像（拍照）模式**首按直调 |
| **`27`** *(备选)* | **［闪光补偿］** | `ViewFlashLevelToInstance` (`0x043`) | 四代**静止影像（拍照）模式**首按直调 |

> 注：刷机与开机进入五代前必须**已安装 E 卡口镜头**，且务必在四代**「静止影像（拍照）」模式**下按 `C1` 进入五代（切勿在四代动态影像/视频或 S&Q 模式下按 `C1`，需进入五代后再切换视频/S&Q）。切入五代 ASTRA 系统后，`C1` 按键由五代自身独立键表接管，不受四代触发项影响。

---

## 2. 标准三步全自动执行流水线

### Phase 1：离线门禁快检（约 2 秒）
```powershell
$env:PYTHONUTF8='1'; .\.venv\Scripts\python.exe tools\flash\verify_h10_12_live.py self-test --c1-idx 63
```
- **放行判据**：`UX01`（含 `RL_H13_IPC49_STAT` / `RL_H13_DRAIN_STAT` 锚点）、`UX02` 与 `RML01..RML06` 全绿，输出 `PASS | H10_12_SELF_TEST_OK`。

### Phase 2：自动等待 USB 上线并零重刷推送补丁 + `c1_v4_idx`（`job_spawn` 后台执行）
启动后台作业自动等待用户连接相机 USB 并开机（最多等 180 秒，检测到 `054C:0D95` 或 `054C:0336` 立即自动推送、清理陈旧会话日志并做全文件 SHA-256 回读核验）：
```powershell
$env:PYTHONUTF8='1'; .\.venv\Scripts\python.exe tools\flash\verify_h10_12_live.py deploy --c1-idx 63 --wait-usb 180
```
- **放行判据**：输出 `PASS | H10_12_DEPLOY_OK` 并生成 `build_out/h10_12_ux_report.json` (`phase="DEPLOYED"`)。

### Phase 3：引导用户拔线实测并自动回插审计日志（`job_spawn` 后台执行）
当 Phase 2 输出 `PASS | H10_12_DEPLOY_OK` 后，向用户发送简短操作提示，并**同时**启动 `audit-logs --wait-usb 300` 后台挂起等待相机回插：

1. **给用户的 4 步机身实测提示**：
   - 先拨相机电源至 `OFF`（等指示灯熄灭）→ **拔掉 USB 线** → 确认**已安装镜头**后重新拨 `ON` 开机；
   - *（仅首次需要，已设过跳过）* 在四代 `MENU` → `拍摄设置2` → **［自定义键］（静止影像）** 将 **［自定义按钮1］** 设为 **［阶段曝光中自拍定时］**，并确保机身切在 **「静止影像（拍照）」模式**（勿停在视频或 S&Q 模式）；
   - 回到四代拍照取景界面：**① 单按一次 `C1`** 秒进五代系统 → **② 在 `scr=0x0` 自由点对焦下手指连续长距离拖动对焦框** → **③ 按回放并放大画面，单指长距离连续滑动平移**；
   - **安全回传日志**：实测完毕后拨 `OFF` 关机（等屏幕熄灭约 3 秒完成 `/tmp/astra_ramlive` 落盘）→ 重新拨 `ON` 开机停在原厂四代取景画面（**切勿再按 `C1` 或 `Fn`**，以免触发新一轮 `v4_shim.log` 会话轮转并规避五代态 `cam.sh` USB 争用）→ 直接插回电脑 USB 数据线。
2. **后台日志拉取与自动量化审计命令**：
   ```powershell
   $env:PYTHONUTF8='1'; .\.venv\Scripts\python.exe tools\flash\verify_h10_12_live.py audit-logs --c1-idx 63 --wait-usb 300
   ```
- **终审放行判据**：
  - 输出 `PASS | H10_12_LIVE_AUDIT_OK`（`7/7` 全绿：`H10_session_idx_match`、`H10_c1_triggered`、`H10_single_press_no_fallback_list`、`H11_4049_log_throttled` [`<=8`]、`H11_180ms_stalls_eliminated` [`<=2`]、`H12_yuv_mute_forced_once_only` [`<=1`]、`H12_no_periodic_0309_tp_rearm`）；
  - 同时核验 `metrics` 中 H13 三项跃升：`h13_ipc49_suppressed > 0`、`orphan_s1_zero_ms_heals` 大幅收敛且 `stdosd_sk0_max > 1`、`perf_win_fps_min / median` 在 `scr=0x0` 拖拽期无 `5 FPS` 塌陷；
  - 审计通过后将实测指标写入 `RE_LEDGER.md` 并保存 `guard_handoff_save`。
