# zve10菜单插件 — AI Agent 纯 USB 安全刷机与防踩坑执行规范 (`AGENTS.md`)

> 本文件面向所有接入本仓库的 AI Coding Agent（Claude Code、Codex、Cursor、Windsurf、GitHub Copilot、Gemini CLI / Antigravity、Trae、OpenCode 等），同时在首节提供**普通用户可直接复制给 Agent 的一键引导提示词**。
>
> **唯一支持机型与固件**：**Sony ZV-E10（一代）· 官方固件 `FW 2.03`（机身 `/version.txt` = `30110_06.2026060501`）**。

---

## 0. 普通用户一键复制：发给 AI Agent 的开场提示词

将仓库克隆到本地后，在仓库根目录打开任意支持终端执行的 AI Agent，复制并发送以下提示词即可进入全程防踩坑引导：

```text
请先完整阅读本仓库根目录的 AGENTS.md，并严格按其中的「纯 USB 四步安全刷机 SOP」和「7 条防变砖红线」带我给 Sony ZV-E10 (FW 2.03) 刷入（或更新/还原）五代 ASTRA 系统。

执行要求：
1. 全程只允许使用顶层统一入口 `astra_usb.py`，严禁运行任何已硬锁的旧脚本或 `mount -o remount,rw /usr`。
2. 每一步涉及连接相机或写入前，先用简短清晰的话告诉我相机端该怎么操作（尤其是刷机前必须先安装好镜头、相机切到「静止影像（拍照）」模式且开机后不要按 Fn/C1、Windows 下 Zadig 需要绑定 054C:0D95 和 054C:0336 两个 WinUSB 驱动、刷完必须先拨 OFF 等 3 秒再拔线、开机在拍照模式下按 C1 进入新菜单），等我确认后再执行命令。
3. `astra_usb.py backup / install / restore` 需要整盘 O_DIRECT 读写校验（耗时约 4~8 分钟），执行时必须将命令超时设为 15 分钟（900 秒）以上或后台等待完成，严禁中途超时强杀，且同一时刻只允许运行 1 个访问相机 USB 的进程。

现在请先帮我运行 `astra_usb.py doctor --offline` 检查本机环境，然后询问我自备的 ZV-1M2 官方固件解包目录路径。
```

---

## 1. Agent 必须死守的 7 条防变砖与防踩坑铁律

1. **统一入口铁律（只准走 `astra_usb.py`）**
   - 首次刷入、备份、日常热更新与还原原厂**一律通过仓库根目录的 `astra_usb.py` 执行**。
   - 仓库已在 `prebuilt/armv7/` 内置 8 件零专有字节开源预编译 ARMv7 载荷（经 `sha256sums.json` 强校验），**无需 RP2040 Pico 硬件，也无需安装 `ziglang` 交叉编译器**。
2. **分区与历史脚本硬锁红线（严禁绕过）**
   - 仅允许由 `astra_usb.py` 调用 `astra_usb_v4_tx` 在 `/usr` (`ro` 只读挂载且 `MAPS_V4_HITS=0`) 下通过 `O_DIRECT` 写入 `/dev/nflasha15` 的 12 个 4KB 隔离差分页。
   - **严禁触碰** `nflasha5`（`0x2C000` `WBI1` 暖启动快照）、`nflasha2`（`/setting` 出厂标定）、`nflasha3`（内核）、`nflasha7`（根文件系统）。
   - **严禁执行** `mount -o remount,rw /usr`；**严禁使用**无 `O_DIRECT` 的 `busybox dd` 备份挂载态分区（会命中 `WBI1 Page 0` 旧超级块页缓存造成脑裂镜像）；**严禁解锁或调用**已硬锁（`rc=2`）的 `solidify_deploy.py`、`emergency_restore_usr.py`、`usb_safe_deploy.py` 写命令或 `cam.py backup/restore/patch`。
3. **原厂金库与专属事务包隔离铁律**
   - `astra_usb.py backup / install` 首次连机会自动将本机原厂四分区以 `O_DIRECT` 导出并只读加锁封存至 `.astra_local/vault/<wbi_id>/factory/.vault_locked`，再据此动态合成绑定该台相机的 `v4_usb_tx.bundle`（`AV4B0001`）。
   - **严禁删除或修改 `.astra_local/vault/`**，也**严禁把一台相机生成的 `v4_usb_tx.bundle` 拷贝给另一台相机使用**。
4. **装镜头、拍照模式与开机零按键铁律（保持 `MAPS_V4_HITS=0`）**
   - **刷机前与日常进入五代前必须先安装好 E 卡口镜头**（禁止无镜头空机身刷机或触发五代），并将机身模式切至四代 **「静止影像（拍照）」模式**（P / A / S / M / 智能自动均可；**严禁在四代动态影像/视频或 S&Q 模式下按 `C1` 进入五代**，否则四代视频待机管线占用显示缓冲会导致 `uxengine_init2` 零帧死锁并触发 `fail_v2` 自动熔断；需进入五代 ASTRA 后再切换视频/S&Q）。
   - 引导用户连 USB 前，必须提醒：**相机装好镜头、切到拍照模式拨 `ON` 开机停在原厂四代取景画面后，切勿按 `Fn` 或 `C1` 再插 USB**（按过视图键会让 `im.elf` 映射 `/usr/lib/viewUnified4.so`，导致 `MAPS_V4_HITS != 0` 被安全门禁拦截）。
   - 也**不要在已经进入五代 ASTRA 界面时直接插 USB 跑脚本**（五代态会引发 USB 句柄争用）。若已按过，只需拨相机 `OFF -> ON` 不按任何键重新插线即可。
5. **Windows 双 PID Zadig 驱动铁律（`054C:0D95` + `054C:0336` 都要绑 `WinUSB`）**
   - ZV-E10 纯 USB 通道是**两阶段握手**：阶段 1 为大容量存储 `054C:0D95`，认证后相机会自动重枚举为阶段 2 服务模式 **`054C:0336`**。
   - 90% 的 Windows 连机失败是因为用户**只给 `054C:0D95` 装了 WinUSB，忘了给重枚举出来的 `054C:0336` 装 WinUSB**。当 `doctor` 提示未找到 `054C:0336` 驱动时，引导用户在 Zadig（勾选 `Options -> List All Devices`）选中 `054C:0336` 绑定 `WinUSB` 后重跑 `doctor`。
6. **长耗时防超时强杀与单 USB 句柄铁律**
   - 首次 `astra_usb.py install --confirm` 含四分区 `O_DIRECT` 原厂金库备份（约 3.5 分钟）+ 动态合成 + 五代环境推送 + 6 级防撕裂写入 + 300 MiB 整盘 `O_DIRECT` SHA-256 回读核验（约 90 秒），**总耗时约 5 ~ 8 分钟**；`restore --confirm` 约 **3 ~ 4 分钟**。
   - Agent 调用终端工具时**必须设置超时 `>= 900 秒（900,000 ms）` 或使用异步后台任务等待自然结束**，严禁因默认 30s/120s 超时强杀进程！
   - **同一时刻严禁并发启动 2 个触碰相机 USB 的命令**（会导致 WinUSB `LIBUSB_ERROR_ACCESS/-3` 句柄冲突）。
7. **刷后安全退场顺序铁律（先 `OFF` 等 3 秒 → 再拔线 → 再 `ON`）**
   - 看到 `PASS | ASTRA_USB_SOLIDIFIED` 或 `PASS | ASTRA_USB_FACTORY_RESTORED` 后，**严禁直接拔电池或直接拔 USB 线**！
   - 必须引导用户：**① 先把相机电源拨至 `OFF`，等待底盘指示灯熄灭约 3 秒**（触发内核 `mumindrv_suspend` 完成 FTL 干净挂起）→ **② 拔掉电脑 USB 数据线**（插着电脑 USB 时防砖门禁会保持留在四代，按 `C1` 不会进五代）→ **③ 重新拨 `ON` 开机**。

---

## 2. Agent 引导用户刷机的标准四步 SOP

> **Python 运行方式优先顺序**：优先检测 `uv run python ...`；若用户未装 `uv`，使用虚拟环境 `.venv` 或系统 Python（先安装依赖：`pip install pyelftools pyusb libusb-package pycryptodome fonttools`），并在 Windows PowerShell 下前置 `$env:PYTHONUTF8 = "1"`。

### Phase 1：宿主机离线体检与五代环境导入（不连相机）

1. **离线自检预编译载荷与滤镜包**：
   ```powershell
   $env:PYTHONUTF8 = "1"
   uv run python astra_usb.py doctor --offline
   ```
   确认 `prebuilt/armv7/` 8 件载荷 SHA-256 与 4 包 100 款 `.zplook` 滤镜校验通过。
2. **导入用户自备的 ZV-1M2 官方固件解包目录（BYOF）**：
   - 若 `.astra_local/gen5_staged/` 尚未就绪，向用户询问其本地合法持有的 **ZV-1M2 官方固件解包根目录**（需包含 `lib/` 与 `share/app/` 232 项资源；若用户只有固件升级包尚未解包，指引查阅 `docs/firmware-extraction.md`）。
   - 执行纯 Python 转换（自动完成 SONAME 改写、GNU Hash 符号隔离、`libappFwBoot_g5.so` 派生、本地合并生成中文字库 `cn_wIcon.ttf` 及 CC0 快门音）：
   ```powershell
   uv run python astra_usb.py import-gen5 --from "<用户的_ZV1M2_解包根目录>"
   ```
   - **放行判据**：输出 `PASS | GEN5_BYOF_IMPORT_OK`。

### Phase 2：相机端物理准备与 `doctor` 连机只读体检

1. **向用户确认以下 5 项机身状态**：
   - **机身已安装好 E 卡口镜头**（切勿无镜头空机身操作），且机身顶部模式已切换至 **「静止影像（拍照）」模式**（不要停在视频或 S&Q 模式）；
   - 相机系统版本为官方 **`FW 2.03`**，电池电量 **≥ 50%（至少 2 格）**；
   - 四代原厂菜单 `MENU -> 设置 -> USB 连接` 已设为 **「大容量存储」（Mass Storage）**，`USB LUN 设定` 为默认/多个；
   - 相机拨 `ON` 开机停在四代拍照取景画面，**本次开机后没有按过 `Fn` 或 `C1`**；
   - 使用可靠 USB-C 数据线直插电脑主板后置 USB 口（避开松动扩展坞）。
2. **Windows 用户首次 Zadig 双 PID 驱动引导**：
   - 让用户打开 [Zadig](https://zadig.akeo.ie/) → `Options -> List All Devices` → 先选中 **`054C:0D95`** 替换为 **`WinUSB`**。
   - 运行第一次连机体检：
     ```powershell
     uv run python astra_usb.py doctor
     ```
   - 阶段 1 握手成功后相机会自动重枚举为 **`054C:0336`**。若终端提示 `054C:0336` 未绑定驱动，让用户在 Zadig 下拉框选中新出现的 **`054C:0336`** 同样替换为 **`WinUSB`**，再重跑一次 `uv run python astra_usb.py doctor`。
   - *(macOS / Linux 无需 Zadig；Linux 如遇权限不足提示使用 `sudo` 或配置 `054c` udev 规则)*。
3. **放行判据**：`doctor` 输出固件版本 `30110_06.2026060501`、`MAPS_V4_HITS=0`、`USR_MOUNT_RO=1`，**`/setting/mode/preload: 未启用 (空)` 且 `dmode != 3p`**，并且 `启动形态` 为以下二者之一并打印 `[OK]`：
   - **`WBI1`**（标准原厂暖启动快照头）；或
   - **`WBI_DROPPED | upm_bootmode=NORM`**（曾运行 `WBI_DROP` 清零前 512 字节、但 `0x200` 起快照流完好的合法冷启动态；H16 已原生兼容，按首 4KB 计算专属 `vault_id` 如 `19a15ad4396a`，**无需也不允许写 `/dev/nflasha5` 恢复 `WBI1` 头**）。
   - **硬停条件**：① 若报 `启动形态: INVALID`（如前 4KB 全零或损坏魔数）或 `WBI_DROPPED` 但 `upm_bootmode != NORM`，**必须立即停手拒绝写入**；② 若报 **`/setting/mode/preload 冲突` / `F_PRELOAD_CONFLICT`**（检测到残留第三方 `LD_PRELOAD` 插件或 `dmode=3p`，如 `ZVE10-Plugin` 的 `/log/libzve10plugin.so`），**严禁强刷**（与五代 ASTRA 在 `im.elf` 同进程抢占 GPU/VDF/输入会致按 `C1` 黑屏），必须先引导用户用原插件卸载（`ZVE10-Plugin` 可在 SD 卡根目录新建无后缀空文件 **`ZVP_UNINSTALL`** 开机一次，或运行原脚本 `--uninstall` + `--restore-warmboot` + `--reboot`）直至 `doctor` 显示 `preload` 为空后再继续。

### Phase 3：一键原厂金库备份 + 专属 Bundle 合成 + 6 级防撕裂固化

> **Agent 执行注意**：设置终端命令超时 **≥ 900 秒（15 分钟）**，切勿并发运行其他 USB 命令，告知用户期间相机黑屏或显示 USB 模式属正常现象，请勿触碰数据线或开关。

```powershell
uv run python astra_usb.py install --confirm
```

- 默认绑定 `--c1-idx 63`（**［阶段曝光中自拍定时］**，在四代**静止影像（拍照）模式**下单按一次 `C1` 直达五代，无二级列表弹窗；**切勿在四代动态影像/视频或 S&Q 模式下按 `C1`**；备选 `--c1-idx 18`［变焦范围］、`--c1-idx 27`［闪光补偿］；`11` 与 `28` 为防误触硬黑名单）。
- **放行判据**：正序提交 `10 -> 20 -> 25 -> 30 -> 40 -> 50`，整盘 300 MiB `O_DIRECT` SHA-256 核验一致，最终打印 **`PASS | ASTRA_USB_SOLIDIFIED`**。

### Phase 4：刷后安全退场与拍照模式单按 `C1` 直达激活（必按顺序引导用户）

看到 `PASS | ASTRA_USB_SOLIDIFIED` 后，按顺序提示用户：
1. **先拨相机电源至 `OFF`**，等待约 3 秒直至底盘指示灯完全熄灭；
2. **拔掉电脑 USB 数据线**，确认**镜头已安装**，再拨 `ON` 开机（此时进入原厂四代界面）；
3. **绑定一次 `C1` 触发项并确认拍照模式（仅首次需要）**：
   - 进入四代 `MENU -> 拍摄设置2（相机图标2）-> 第8/9页［自定义键］（静止影像）` → 将 **［自定义按钮 1］（`C1`）** 设为 **［阶段曝光中自拍定时］**；
   - 按机身顶部 Still/Movie/S&Q 模式键，确认机身处于 **「静止影像（拍照）」模式**（P / A / S / M 等，不要停在视频或 S&Q 模式）；
   - **将相机拨 `OFF` 等 3 秒再拨 `ON`**（让四代将自定义键与开机拍照模式持久化保存）；
4. **开始体验**：每次开机确保**已装镜头且处于四代「静止影像（拍照）」取景界面**，**单按一次 `C1`**，约 1~2 秒即平滑切入五代 ASTRA 新菜单与触控系统（进入五代后再切换视频/S&Q 录制均可正常使用）；在四代界面按物理 **`Fn`** 依然零延迟秒开原厂四代快捷菜单。

---

## 3. 日常免重刷热更新与一键 100% 无损还原原厂

- **日常更新 `appFwBoot_ramlive.so` 或切换 `C1` 绑定索引（零触碰 `/usr`，约 10 秒）**：
  ```powershell
  # 相机拨 OFF -> ON 停在四代界面（勿按 Fn/C1）插 USB 执行：
  uv run python astra_usb.py update-ramlive --c1-idx 63
  ```
  *(注：若在开机态更新了 `--c1-idx` 数值，拔线后需扣电池静置 5 秒重装一次，使冷启动会话重新读取新的 `c1_v4_idx`)*。

- **一键 6 级逆序对称还原 100% 原厂 `/usr` 分区（约 3~4 分钟，超时设 `>= 600s`）**：
  ```powershell
  # 仅将 /dev/nflasha15 逐字节还原回本机 .astra_local/vault/ 原厂金库 SHA-256：
  uv run python astra_usb.py restore --confirm

  # 还原 /usr 的同时彻底清理 /log/astra_g5 与 /log/astra_backup 外置目录：
  uv run python astra_usb.py restore --confirm --purge-g5
  ```
  看到 `PASS | ASTRA_USB_FACTORY_RESTORED` 后，同样遵守 **先拨 `OFF` 等 3 秒 → 拔掉 USB 线 → 拨 `ON`**。

---

## 4. 常见踩坑症状与秒级排障速查表

| 常见症状 / 报错 | 真实原因 | 标准解决动作 |
| :--- | :--- | :--- |
| Windows 跑 `doctor` 卡在阶段 2 或报找不到 `054C:0336` 驱动 | 只给 `054C:0D95` 装了 WinUSB，相机重枚举为 `054C:0336` 后无 WinUSB 驱动 | 保持相机连线，打开 Zadig → `Options -> List All Devices` → 选中 **`054C:0336`** 安装 **`WinUSB`**，重跑 `doctor` |
| 报 `MAPS_V4_HITS != 0` 拒绝写入 | 本次开机插 USB 前按过 `Fn` 或 `C1`，`im.elf` 已映射 `viewUnified4.so` | 拔线 → 相机拨 `OFF` 等 3 秒 → 拨 `ON`（**不要按任何按键**）→ 重新插 USB 重跑 |
| 刷完后按 `C1` 没进五代（弹出原厂提示、黑屏卡死或没反应） | ① 机身残留第三方 `LD_PRELOAD` 插件（`dmode=3p` / `/setting/mode/preload` 非空）与五代热切抢占 GPU/VDF/输入；或 ② 未装镜头，或在四代动态影像（视频）/ S&Q 模式下按 `C1` 导致卡死并触发 2 次自动熔断 (`fail_v2 >= 2`)；或 ③ 还插着电脑 USB 线 / 四代 `C1` 未绑为［阶段曝光中自拍定时］ | ① 先跑 `doctor` 确认 `/setting/mode/preload` 为空（若有残留按下方 `F_PRELOAD_CONFLICT` 行先卸载）；② **装好镜头、切回四代「静止影像（拍照）」模式并开关机一次**，随后同时按住 **`PLAY + DELETE` 再按 `C1`**（或 SD 卡根目录放空文件 **`ASTRA_RESET`** 开机按一次 `C1`）清零熔断；③ 拔掉 USB 线、核对 Phase 4 绑定并开关机保存；若排除以上仍黑屏，在四代开机（勿按 `C1`/`Fn`）插 USB 运行 `uv run python tools/flash/pull_live_c1_logs.py` 提取 `build_out/live_c1_logs/` 定位 |
| 报 `F_PRELOAD_CONFLICT` 或 `doctor` 提示 `/setting/mode/preload 冲突`（`dmode=3p`） | 机身之前安装过第三方 `LD_PRELOAD` 插件（如 `ZVE10-Plugin` 的 `/log/libzve10plugin.so`）且尚未卸载，与五代 ASTRA 不能共存于 `im.elf` | **严禁绕过拦截强刷**；先用原插件完整卸载：`ZVE10-Plugin` 用户在 **SD 卡根目录新建无后缀空文件 `ZVP_UNINSTALL`** 插卡开机一次（或用原脚本跑 `--uninstall` + `--restore-warmboot` + `--reboot`），其他插件按原说明清空 `/setting/mode/preload` 并恢复 `dmode=3`，再重跑 `doctor` 见 `[OK]` 后执行 `install --confirm` |
| 首按 `C1` 先弹四代「图片配置文件」列表，再进子项才切五代 | 四代 `C1` 仍绑在旧方案的「图片配置文件」（`idx=11->51` 两步视图） | 将四代 `C1` 改绑为 **［阶段曝光中自拍定时］** 并运行 `astra_usb.py update-ramlive --c1-idx 63` |
| 刷写中途 USB 线被碰掉或终端意外超时中断，显示 `PARTIAL_RECOVERABLE` | 6 级防撕裂事务停在中间幂等阶段（未破坏挂载态只读一致性） | 无需惊慌，重连 USB 直接**原样重跑** `uv run python astra_usb.py install --confirm`（或 `restore --confirm`）即可自动断点续跑收敛 |
| 装了 WinUSB 后平时想用 USB 线拷照片电脑不弹盘符 | `054C:0D95` 当前绑定为 WinUSB 维护驱动而非系统大容量存储驱动 | 直接用 SD 读卡器拷片（最快）；或在 Windows 设备管理器找到该 USB 设备 → `更新驱动程序 -> 浏览我的电脑 -> 让我从列表中选取 -> USB 大容量存储设备` |
| 报 `F02_WBI1_MAGIC:b'\x00\x00\x00\x00'` 或 `G-WBI` 拒绝，但 `upm_bootmode=NORM` 且 `nflasha5` `0x200` 起快照流完好（整区非全零） | 机身曾执行过 `WBI_DROP`（常见于 5GHz 解锁/第三方插件），且本地仓库为 H16 之前的旧版 | **严禁魔改脚本绕过门禁，也严禁向 `/dev/nflasha5` 写入或尝试恢复 `WBI1` 头**；执行 `git pull` 升级到最新 `main`（确认 `prebuilt/armv7/astra_usb_v4_tx` 为 `13,032 B`），重跑 `doctor` 看到 `启动形态: WBI_DROPPED \| upm_bootmode=NORM` 即可直接 `install --confirm`（若 `WBI_MODE=INVALID` 则立即硬停） |
| 想在户外免电脑临时关闭五代留在原厂四代 | 现场临时需求或排查对比 | 开机后按住 **`MENU + C1`**（本轮开机锁定四代）；或在 SD 卡根目录新建空文件 **`ASTRA_OFF`**（插卡期间永久留在四代，删掉即恢复） |

---

## 5. 进阶与底层开发者索引（仅源码修改 / QEMU / Pico 硬件救砖时查阅）

- **日常纯 USB 用户无需查阅以下进阶开发索引**；仅当用户明确要求修改 `src/` C 源码、运行 QEMU `-M zve10` 仿真，或在 `/usr` 无法开机启动需动用 RP2040 Pico 硬件救砖时，Agent 按需路由至：
  - 纯 USB 底层固化/还原端到端测试编排：`AGENT_USB_SOLIDIFY_INDEX.md`
  - H10..H13 遥测日志拉取与量化审计：`AGENT_UX_FIX_INDEX.md`
  - RP2040 Pico BootROM 串口注入（仅限 `stage1.bin` + `ToolkitFastbootClient`，严禁混用旧 `fastboot_zve10.bin` / `check_image.py`）：`AGENT_FLASH_INDEX.md`
  - 逆向工程实证账本与已排除死胡同：`RE_LEDGER.md`
  - 模块化 AI Skills：`.agents/skills/`（`zve10-astra-pure-usb`、`zve10-astra-overview`、`zve10-astra-qemu`、`zve10-astra-porting`、`zve10-astra-methodology`）
