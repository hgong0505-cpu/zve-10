# ZV-E10 移植五代 ASTRA：从新菜单深水区 Bug 攻坚到 WBI1 免电脑固化工程复盘

> **适用固件基线**：Sony ZV-E10 `FW 2.03` (`30110_06.2026060501`) 宿主 + ZV-1M2 (Gen 5 ASTRA `appFw.so` / `libOb5.so` / `libmp5.so`)  
> **核心引导产物**：`build_out/appFwBoot_ramlive.so` (`446,272 B`, `e_flags = 0x05000002`, `GLIBC <= 2.4`, `sha256 = b897e9951d240263265568c50b1dab6280644a4e2ce310a3aebae5137ee6ce4b`)  
> **文档定位**：完整归档从**五代新菜单全链路交互与跨代硬件联动修复（R37–R79）**、**机内按需固化三代路线演进**，到**真机 WBI1 暖启动失效与拔电池冷启动重启循环逆向破案**的全部实测地址、底层机理与防砖工程铁律。

---

## 一、阶段总览与黄金二进制基线

在打通早期跨代引导四大公理（16MB 专属构造线程栈、`libObj.so` `.dynstr` 防符号劫持、`libIMDB.so` `0x07fb` 裁剪、557 个冲突符号 `.gnu.hash` 等长同哈希隔离）后，工程推进至两个核心阶段：

1. **纯内存热接管全功能打磨（`ZVE10_RAMLIVE`, R37–R79）**：在不改写 `/setting` 原厂标定数据的前提下，于 RAM 内逐一攻克 60Hz 刷新率与静态菜单假死、单次触控直达、新菜单五表极性同步、双编码器（控制转盘+控制拨轮/我的转盘）与 106 项隐藏硬件菜单解锁、「★ 我的菜单」9 项原生融合、SD 卡 `.zplook` 3D LUT 单条 `2604 B` 流式硬件挂载、快门五项硬件联动与 `<0.5ms` 自定义快门音、5GHz Wi-Fi + BLE + 原厂 `W01` 二维码遥控传图、回放绿边/死锁/退取景黑屏修复、自动息屏半按快门唤醒，以及重力自动竖屏/EXIF 双写归一化。
2. **机内免电脑按需固化与 WBI1 架构收敛**：构建六重 Fail-Closed 防砖逃生门禁与 `M01..M09` / `S01..S10` 离线校验矩阵，并在真机实测中彻底查明 **`nflasha5.bin` (`WBI1`) LZSS 压缩页缓存覆盖机制**与**拔电池 `/sbin/init` 冷启动循环机制**，最终收敛至 `viewUnified4.so` 符号级 `C1/Fn` 分流架构。

### 原厂关键系统文件黄金哈希基线（ZV-E10 FW 2.03）

| 机内路径 | 精确字节数 | 原厂 SHA-256 | WBI1 (`nflasha5.bin`) 驻留状态 |
| :--- | ---: | :--- | :--- |
| `/usr/lib/libObj.so` | `21,305,528 B` | `cfdc59b94fa56116e9d99154ca03a2c1aaf6039dd272679b78b0b76e21c722ac` | **已压缩驻留**（含 `0x11f000`、`0x167000`、`0x8a0000` 等代码页与 GOT） |
| `/usr/lib/viewUnified2.so` | `14,284,732 B` | `bdf0690fbeef898bba1114c5804e88fdb437b5e31598eac32df05925504f6e1a` | **已压缩驻留**（开机常驻主视图库，`0x186000` 等页在快照内） |
| `/usr/lib/viewUnified4.so` | `3,287,604 B` | `ed8b50adec8192879611f300157cd03d57290e0e1ee636bcaea10fd4c560d41a` | **真正零驻留**（LZSS 扫描 `hits = []`，首次按视图快捷键时按需 `dlopen`） |

---

## 二、五代新菜单与跨代硬件联动深度修复成果（R37–R79）

### 2.1 R37–R79 核心模块与实测地址速查表

| 模块文件 | 核心修复目标 | 关键二进制与偏移（RVA / 队列 ID） |
| :--- | :--- | :--- |
| `astra_ramlive_r37_ui60.h` | 60Hz 锁相环、静态菜单 `tmout_ms=-1` 假死修复、恢复原生竖屏 | `appFw` `+0x0054fa5a/fad4/fae6` (`9900/9901us`), `GOT[osal_rcv_msg_tmo]` `+0x0377ae68`, `check_needs_update` `+0x0054f2ca` |
| `astra_ramlive_r40_cal.h` / `r54_menu_render.h` | 机背 LCD 纯内存校色（80ms 防丢帧）与索尼橙 8 栏同构渲染 | `appFw` `MENU_2CE` `+0x07432a90`, `640x480` `RGBA4444` 叠加层 |
| `astra_ramlive_r43_sdwav.h` | 自定义快门音「SD 卡优先 + `/log` 只读兜底」与 Sony F0 转码 | `PrFILE2` `B:/ASTRA/sounds` -> `/log/astra_g5/sounds` -> `/tmp/astra_ramlive/shutter_active.bin` |
| `astra_ramlive_r44_pb_sht.h` | 回放绿边/旋转压扁修复、SDF 350ms 防死锁、MPR 空回执防崩 | `qid=0x0056000f` (`mid=1..5`), `appFw` `+0x02b3a24c/3a8`, `+0x02b81384` (`lr=+0x02b883c6`), `GOT` `+0x0377ad48/b534` |
| `astra_ramlive_r60_ble_app.h` / `r61_wireless.h` | 缺失 ODL 模块零泄漏虚拟化、BLE 配对放行、2.4G/5GHz 频段桥接 | `ODL` `0x0094016a`, `NetService` `0x013e8402` (`cmd=0x21/0x22`), `BLE` `0x01a00581`, 异步等待器 `+0x02bb6244` |
| `astra_ramlive_r62_net_menu.h` | 新菜单五表同步、隐藏 Creators' Cloud、解锁 Wi-Fi/USB 流式传输 | `Tab[6]` `+0x03908a08`, `variant_idx` `+0x011e1bd4`, `FUNC/SUB/ITEM/MAP4` `+0x011e5e59/58a1/603d/61f9` |
| `astra_ramlive_r64_mymenu.h` / `r74_minss.h` | 「★ 我的菜单」原生融合 9 项拓展能力（含 `ISO AUTO 最小速度`） | `Tab[0]` `+0x03902b44`, `libOb5` `+0x001a85de/7bc6` (`0x02ff0000`), `minss` `0x0164` (`+0x039538e4`, `+0x013db3b4/504`) |
| `astra_ramlive_r65_sm_remote.h` / `r67_sm_qr.h` | 智能手机控制开关、P2P GO 拉起与原厂 `W01` 二维码页闭环 | `0x021a -> 0x01b5 -> 0x01b4` (`+0x01b10784/08de`), `0x021c -> 0x026c`, 连接武装 `+0x01c85bcf` |
| `astra_ramlive_r70_sdcore.h` / `r70_seed.h` | SD/`/log` 双引擎零锁争抢、单线程帧边界 UI 同步、`config.ini` 持久化 | `B:/ASTRA/config.ini` (`cfg_ver=4`), `sigsetjmp` 隔离插件沙盒 `/tmp/astra_ramlive/plugins` |
| `astra_ramlive_r72_lut.h` / `r72_lut_hw.h` | 三层架构 `.zplook` 硬件 3D LUT 单条 `2604 B` 流式挂载与唤醒自愈 | `ZPLOOK01` 自动分页 (`<=26` 款/组), `RL_R72_COLOR_SHM_PA` 128 帧探活 + YAP 硬件颗粒 |
| `astra_ramlive_r73_remocon.h` | 释放四代 `ObjRemote` 独占队列 `0x01690472`，打通手机无线遥控 | `libObj` `+0x003a1d2c(proxy)`, `0x016a8471 <-> 0x01690472`, `appFw` `+0x02fd489c[5]: 4->1` |
| `astra_ramlive_r75_touch_snd.h` | `<0.5ms` 内联快门声（`750ms` 清道）与全界面单击直达触控 | `adf_stop` `+0x02b28734`, 触控门控 `+0x0054ebde/ec5e/f84c`, `MenuTab` `+0x00780b38/0d5e` (`80ms`), `ws+0x4dc` |
| `astra_ramlive_r76_hw_menu.h` / `r76_dial.h` | 解锁 ZV-E10 双编码器（转盘+拨轮/我的转盘）与 106 项原生硬件菜单 | `0x02ceba50: 2->3`, `+0x011da2bc/+0x01840970/+0x01842f30 -> model_id=5`, 分配表 `+0x02ddaf7c` & `+0x02deb890` |
| `astra_ramlive_r77_pwrsave.h` | 四代 UPM 队列隔离、背光/自动关屏跟踪、VDF 端口 `180ms` 自愈 | `qid=0x00924579`, `appFw` `+0x02bbc9d8`, `+0x02b1d558/57c`, `+0x02b25ca0`, `+0x02b2cbf0/cc60`, `libOb5` `+0x0011fff0/+0x00125a30` |
| `astra_ramlive_r78_shutter.h` | 快门/静音/前帘/无镜头/无卡五项硬件联动 + 16 档菜单音量缩放 | `+0x074359cc/5a2c/5a4c/5a5c/5a6c`, 镜头在位 `+0x0742a0f4` (`0x2053`), 音量 `+0x07437a3c` (`15 - raw`) |
| `astra_ramlive_r79_wake_orient.h` | 休眠期快门防盲拍唤醒 + 重力传感器横竖屏 UI / EXIF 双写自愈 | `0x00924579` (20B 唤醒包), `0x13000001` (`status&0xf` 双写 `status`+`ex_info`), `0x01170319` (`{64,80,05,01}`) |

---

### 2.2 关键技术突破与踩坑经验详解

#### （1）60Hz 刷新率与「有符号 `-1` 超时」静态假死 (`r37`)
- 反汇编 `appFw.so + 0x0054f486` 发现，UI 空闲（`rc == 2`）时主线程向 `osal_rcv_msg_tmo` 传入 `tmout_ms = -1` (`0xffffffff`)。早期钳制条件 `if (eff_ms > 2) eff_ms = 2;` 采用有符号比较，对 `-1` 恒为假，导致静态菜单或拓展页在无输入时永久阻塞。改为 `(eff_ms < 0 || eff_ms > 2)` 并在 `2 mod 4` 非对齐入口 `+0x0054f2ca` 采用 12B 匿名页跳板消费 `g_rl_ge_need_present` 后彻底根治。

#### （2）单击直达触控与 `WidgetSystem` 邻槽覆写事故 (`r75`)
- **触控链路三层瓶颈**：`appFw` 入队处（`+0x0054ebde` / `+0x0054ec5e`）与 `0x026c` 分支（`+0x0054f84c`）存在瞬态吞点击门控；`GestureAnalyzer` (`ws + 0x20`) 默认 `300ms` 双击等待窗 + `5px` 极窄容差；`MenuTab` 切换定时器（`+0x00780b38` / `+0x00780d5e`）高达 `300ms`。
- **`+0x4e0` 踩内存教训**：反汇编 `libOb5.so` (`+0x00106ee0` / `+0x00107574`) 证实，`WidgetSystem` 仅 4 个 `20 B` 指针槽（基址 `ws + 0x4d8`）：`+0x4dc/+0x4de` 为 `int16_t last_x / last_y`（哨兵 `0x7fff`），而紧邻的 **`+0x4e0` 为 `uint32_t button_down_mask`**。早期用 `int32_t*` 写 `slot_xy[1] = -1` 把 `+0x4e0` 覆写成了 `0xffffffff`，导致控件树判定触屏永远处于按下态。修正为严格 `int16_t` 写 `0x7fff` 并保留 `scr = 0x280` 下 `MenuItem + 0x3f8 = 1` 向 `MenuGroup`（左一级栏真实宽度 `x = 0..53`，二级组号栏 `x = 54..95`）的原生点击穿透后，一级菜单与取景底栏实现单击一次即响。

#### （3）新菜单「五表同改」定律与极性反转铁律 (`r61`, `r62`, `r64`, `r74`, `r76`)
- `MenuCacheMgr` (`vt2 @ 0x0368d748`) 同时校验 **`MenuTabTable` + `FUNC_MAP` + `SUB_MAP` + `ITEM_MAP` + `MAP4`** 五张表，必须在启动静态初始化（`query_maps = 0`）与 `MenuCacheMgr` 建表后首次回调 `variant_idx`（`query_maps = 1`）双时机全量同步。
- **极性相反**：可见性 `vis / sup_fn` 为 `1 = 显示、0 = 隐藏`；而禁能门控 `inhibit_fn / .bss +8..+12` 为 **`0 = 白字可用、1 = 置灰禁能`**（弹 `0x0200a05d`）。虚线占位项 (`0x0200a0d7`) 必须保留原厂 `sup_fn`，`sub44` 仅写 `+0x0c` 起 `12 B` 以免破坏 `+0x18` 图标资源 ID。

#### （4）ZV-E10 双编码器（控制转盘 + 控制拨轮 / 我的转盘）纯内存移植 (`r76`)
- ZV-1M2 源自无右肩转盘的卡片机构型（`0x02ceba44[3] == 2`, `model_id == 7`, `vidx == 2`），直接打开「我的转盘」或「自定键/转盘设置」会命中空表崩溃（`+0x01a690da fault=0x8`）或显示 `2055/0` (`0x0807/0`)。
- 将 `0x02ceba50` 切为 `3`（单转盘+后拨轮），将三处查表函数重定向至 `model_id = 5`，并将 `ZV-E1 (vidx = 4)` 在 `0x02ddaf7c`（17 项我的转盘功能）与 `0x02deb890`（4 个转盘列 + 我的转盘切换键 `0x049f..0x04a5` + 硬件自定键）的权限位同步至 `vidx = 2`，实现了物理双编码器与 106 项原生硬件菜单的端到端闭环。

#### （5）「★ 我的菜单」融合、三层流式 3D LUT、快门五项联动与双引擎并发隔离 (`r64`, `r70`, `r72`, `r74`, `r78`)
- **零串字纹理缓存**：为 `Tab[0]` 胶片滤镜子项按 `(cur_grp << 6) + k` 分配独立字符串 ID（`0x02ff1000..0x02ff133f`），切换滤镜包时同步刷新子项数与五表映射，零残留串字；单次切换仅从 SD 卡或 `/log/astra_g5/luts` `seek` 读取 `2604 B` 写入 LIRO 硬件 3D LUT 与 YAP 颗粒。
- **PrFILE2 零争抢铁律 (`r70`)**：仅在拍摄待机 (`sys_mode == 2/3`)、未录像且无 USB 挂载时访问 `B:/`，且后台线程绝不跨线程调用 `appFw` 函数，统一交由 `THREAD_APP` 主循环 `rl_r70_ui_tick` 执行。
- **快门三元组与 16 档音量 (`r78`)**：静音模式 (`+0x074359cc`)、快门类型 (`+0x07435a2c`)、电子前帘 (`+0x07435a4c`, 四代 `0x4099`: `0=ON, 1=OFF`) 实时映射为 `(0x4105, 0x4099, 0x40e3)` 下发四代 AV-CAM；菜单音量 (`+0x07437a3c`, `ui_vol = 15 - raw`) 对 Sony F0 32B 块做 Q10 定点重缩放。

#### （6）手机无线遥控 `/dev/uipc` `0x01690472` 队列夺回 (`r60`–`r67`, `r73`)
- 四代 `im.elf` 开机创建的 `ObjRemote` 提前占用了 `/dev/uipc` 内核同步队列 `0x01690472`，导致五代 `appFw` 注册报 `EBUSY` (`+0x02b9f15e`) 且 `libInfraRemote.so` 回执全部落入休眠的四代 `libObj.so`，引发 3.5s 超时断连。在 Stage 3 交接期调用四代原厂卸载函数 `libObj.so + 0x003a1d2c(proxy)` 释放该队列，配合缺失 ODL 模块虚拟化、5GHz 频段 `msg+12 <-> msg+9` 重映射与 `0x01b5 -> 0x01b4` 原厂 `W01` 二维码跳转，彻底打通无线传图与遥控。

#### （7）回放绿边/黑屏、PCM `0x3f6` 越界、节电唤醒与横竖屏双写 (`r44`, `r77`, `r79`)
- **回放与 PCM 守卫**：`sdf_resize_rotate` 全零背景 `(0,0,0)` 在 YUV 下为亮绿色，修正为 `(0x00, 0x80, 0x80)` 纯黑并修补 `resizeAreaSelect=1`；退出回放 `4 -> 2/3` 成对补发 `vdf_set_yuv_mute` (`b1=1 -> b1=0`) 根除回取景黑屏；在 `pcm::enqueue_open (+0x0167c968)` 拦截 `sid >= 0x3f6` 越界，回放 `Fn` 安全指向 `0x026c`。
- **节电唤醒与方向双写**：隔离共享队列 `0x00924579` 防止四代桩抢先 `free` 广播包；休眠期按 S1/S2 发 20B 唤醒包并吞键防盲拍（150ms 主线程兜底唤醒 + VDF 端口 CAS 自愈）；针对 `0x13000001` 旋转事件优先取 `status & 0xf` 新象限 `{1,3,6,8}` **同步双写 `status`（拍照 EXIF）与 `ex_info`（取景竖屏 UI）**，根除横竖屏失步。

---

## 三、机内免电脑固化三代演进与 WBI1 压缩快照破案复盘

### 3.1 六重 Fail-Closed 防砖安全门禁与构建校验体系 (`M01..M09` & `S01..S10`)
- **物理分区红线**：**0 字节触碰 `/setting` (`nflasha2`) 与 `/dev/nflasha5` (`WBI1` `0x2C000` 扇区)**；所有自启动状态独立落于 `/log/astra_state`（`fail_v2` 连续 2 次未出帧自动熔断，出帧稳定后自动清零）。
- **免电脑硬件逃生**：启动前通过 `InfraInput::GetPhyKeyStatus` 直查物理按键——单按住 `MENU (0x01ab)` / `PLAY (0x01f7)` / `DELETE (0x01f8)` 触发即锁定本轮留原厂四代；**同时按住 `PLAY + DELETE` 触发免电脑一键清零 `fail_v2` 熔断计数**；插电脑 USB（UDC 枚举态）自动留四代维护，充电宝纯供电不误拦；SD 卡放 `ASTRA_OFF` 离线禁用。
- **本地一键构建加固**：`tools/build/build_ramlive.py` 顶部已内置 Windows 宿主只读环境变量隔离（自动重定向 `ZIG_GLOBAL_CACHE_DIR` / `LOCALAPPDATA` / `TEMP` 至 `build_out/.zig_env/*`），`build_solidify.py` 覆盖 `S01..S10` 全矩阵 ABI（`GLIBC_2.4`、零 `__isoc99`、`e_flags=0x05000002`）与红线扫描。

### 3.2 三代固化触发方案对比与真机实测表现

| 代数 | 触发入口设计 | `nflasha5.bin` (WBI1) LZSS 实测驻留证据 | 真机实测表现与判定 |
| :--- | :--- | :--- | :--- |
| **第一代** | `/usr/lib/viewUnified4.so` 83 符号透明转发垫片 | `0x004000` 页 `hits = []`（**真正零驻留**） | **WBI1 暖启动 100% 秒级生效且稳定**；但因对 83 个符号无差别触发，按 `Fn` (`idx=28`) 也会进五代，占用了四代原生 `Fn` 菜单。 |
| **第二代** | `/usr/lib/viewUnified2.so` `DT_NEEDED` 透传 + C1 轮询线程 | `0x186000` 页命中 `0x10e74cc`、`0x148be9c`（**已驻留**） | 弃用：快照制作时已常驻内存，WBI1 暖启动不会重跑 `initializeViewConfig`。 |
| **第三代** | `/usr/lib/libObj.so` 原地补丁 (`0x11fd46`/`0x11fe50` -> `0x167f48` -> `/log/astra_g5/c1.so`) | `0x11f000` 页命中 `0x10b79cd`；`0x167000` 页命中 `0x1117c51`、`0x1117c63`、`0xfbe729`（**已驻留**） | **双故障复现**：① 暖启动按 `C1` 完全无反应；② 拔电池重装后陷入冷启动无限重启循环。 |

### 3.3 深度破案：为什么「暖启动按 C1 无反应」且「拔电池无限重启」？

1. **故障 A 真相（WBI1 LZSS 快照覆盖物理内存页）**：
   - 旧 `build_solidify.py` (`S03`) 仅检查了 `.rel.dyn` 重定位脏页，并对 `nflasha5.bin` 做**未压缩原始字节** `bytes.find()`，得到 `False` 后误判 `libObj.so` 的 `0x11f000`（`callback_direct` / `callback_convert`）与 `0x167000`（`view_test_blog`）不在快照内。
   - 实测解析 `nflasha5.bin` 头部（`0x0000: 0x31494257 = "WBI1"`，`0x0018: 0x02219800` 压缩流大小，`0x0028: 0x08234000` 解压目标大小）证实其采用 **LZSS 压缩**。以 LZSS 字面量窗口（`0x00` 标志字节 + 8B 高熵指令片段）扫描证实：`libObj.so` 目标页早在出厂制作快照时就已被 `im.elf` 读入内核 Page Cache 并压缩保存在 `nflasha5` 中。
   - 每次正常拨 `OFF -> ON` 走 WBI1 暖启动时，内核直接用 `nflasha5` 快照覆盖物理内存——RAM 中的 `0x11fd46` 与 `0x11fe50` 永远是未打补丁的原厂指令（`80 b5 00 22` / `80 b5 00 af`），根本不会从 `/dev/nflasha15` 重读磁盘上的 `libObj.so`。此外反汇编 `viewUnified2.so` 还证实 `0x0059e56c` (`ViewBaseProduct::ProductMain`) 仍通过 PLT `0x00186238` (`GOT 0x00c1a548`) 引用了 `0x167f48`。
2. **故障 B 真相（拔电池强制跳过 WBI1 触发 `/sbin/init` 冷启动死循环）**：
   - 反汇编 `nflasha7.bin:/sbin/init`（`main @ 0x09a10`、`mount_partition @ 0x09244`）证实：正常 `OFF -> ON` 走 WBI1 快照恢复，磁盘改动处于“隐身”态；**拔电池断电**后，电源 MCU（Darwin / `/proc/udm/upm_bootmode`）检测到异常掉电（需对 `vfat` 分区跑 `/sbin/dosfsck -Y`），**强制跳过 WBI1 进入完整冷启动**（`/sbin/init` 挂载 `/dev/nflasha15` 为 `/usr` -> 加载 31 个 `/usr/kmod/*.ko` -> `bootin.elf` -> `im.elf`）。
   - 冷启动首次挂载曾在 WBI1 热态下 `mount -o remount,rw /usr` 原地改写过的 `ext2` 分区（`/sbin/init` 对 `ext2` 无 `e2fsck` 自愈），并在 `InputService::activate` (`0x121638`) -> `InfraInput::SendEventInitData` (`0x8c2b28`) 初始化早期首次取指执行磁盘 `libObj.so` 改动；一旦 `im.elf` 启动失败触发 500ms 硬件看门狗硬复位，未完成正常关机握手的 Darwin MCU 在复位后**继续强制跳过 WBI1 走冷启动**，从而锁死在无限重启循环中。

---

## 四、应急救砖操作与终极收敛固化架构

### 4.1 Pico Fastboot 应急恢复（解除冷启动重启循环）
由于 `astra_solidify_tx` 全程严格只读校验 `/dev/nflasha5`，`0x2C000` WBI1 引导头 100% 完好，仅需在 Fastboot (`18D1:4EE0`) 下将 `/dev/nflasha15` 稀疏写回原厂备份即可立即恢复：

```powershell
# 1. Pico 串口注入进入 Fastboot (18D1:4EE0)
uv run --with pyserial python tools/flash/hardware/inject_payload.py --port COM12 --file tools/flash/hardware/fastboot_zve10.bin --duration 15

# 2. 全量稀疏恢复纯净原厂 nflasha15.bin（自动保护 0x2C000 WBI1 扇区）
uv run --with pyusb --with libusb-package python tools/flash/restore_factory_pure.py --fresh
```

### 4.2 终极收敛架构：`libObj.so` 100% 原厂纯净 + `viewUnified4.so` 符号级 `C1/Fn` 分流

1. **严守 WBI1 驻留库零修改**：`/usr/lib/libObj.so` 与 `/usr/lib/viewUnified2.so` 永远保持 100% 原厂哈希，彻底废除在 WBI1 热态下对 `/usr` 执行在线 `remount,rw` 原地补丁的做法。
2. **在唯一 WBI1 零驻留库 `/usr/lib/viewUnified4.so` (`src/viewUnified4_astra_shim.c`) 中实现符号级精准分流**：
   - 每次 WBI1 暖启动后首次按下视图类快捷键时，`libObj.so + 0x8a032e` 必然从磁盘实时 `dlopen("/usr/lib/viewUnified4.so", RTLD_LAZY)`；
   - **四代 `Fn` 无损直通**：当 `idx == 28` (`ViewFnMenuToInstance`) 时，**绝不触发五代引导**，直接转发至 `viewUnified4_orig.so:ViewFnMenuToInstance`，确保四代模式下按物理 `Fn` (`0x7095`) 100% 秒开原厂四代 Fn 快捷菜单；
   - **物理 `C1` 专属触发**：在四代相机菜单将自定义键 `C1` 设为某个由 `viewUnified4.so` 承载的专属冷门视图（如 `idx == 51` `ViewPictureProfileToInstance`「图片配置文件」或 `idx == 56` `ViewRecallShootSetToInstance`「调出拍摄设置」，配置存于原厂 `/setting` 永久生效）；`astra_v4_dispatch()` 仅在命中该专属 `idx`（并可辅以 `InfraInput::GetPhyKeyStatus(pIn, 0x0066, phy)` 物理 `C1` 按压校验及 `/log/astra_state/c1_v4_idx` 可配置索引）时才调用 `astra_ramlive_trigger()` 经六重防砖门禁切入五代；进入五代后 `C1` 与 `Fn` 由五代输入层各自按五代原生功能接管。
3. **纯 RAM `tmpfs` 会话锁 + 离线洁净镜像差量烧录**：
   - 会话态标志（`s4` 留四代锁、`c1` 防重入锁）统一落于纯内存 `tmpfs` (`/tmp_network/`)，无需在 `.init_array` 构造函数内做磁盘 `unlink`；
   - 已落地 `src/viewUnified4_astra_shim.c` 与 `tools/build/build_v4_shim_image.py`（`V01..V08 PASS`）：采用同块组 inode 就近分配（`orig_ino=46771`）与块树零拷贝过户生成 `build_out/nflasha15_v4shim.bin`（`viewUnified4_astra.so` `20,040 B`, `sha256=3a0da95cd00803c2ac215759720c698d5759eb8df12dfede0e1f883d2dd0888d`；仅新增 `21` 个 1KB 块，相对原厂镜像仅 `5` 个 256KB 差分 Chunk，`sha256` 前缀 `f27687e2eb8354f0`），在原厂基线上使用 `flash_robust.py --image build_out/nflasha15_v4shim.bin --diff-from firmware/backup/nflasha15.bin --flash` 即可秒级差量刷入 `/dev/nflasha15`。

---

## 五、后续开发防坑核查清单（Checklist）

1. **WBI1 驻留检测铁律**：替换或修补任何 `/usr` 文件前，禁止仅用未压缩原始字节 `find()` 扫 `nflasha5.bin`，必须做 LZSS 字面量/解压扫描确认目标页在 WBI1 中真正零驻留。
2. **暖启动 + 拔电池冷启动双路径必测**：任何涉及 `/usr` (`nflasha15`) 的改动，除验证正常拨开关 `OFF -> ON`（WBI1 暖启动）外，必须在 Pico 救砖就绪前提下实测一次**拔电池 10 秒重装开机**（`/sbin/init` 冷启动），双路径均通过方可放行。
3. **ABI 与分区安全红线**：所有机内二进制强制 `-target arm-linux-gnueabi.2.4 -mcpu=cortex_a9`、`e_flags = 0x05000002`、零 `__isoc99_*` 符号、零 `/setting` 与零 `nflasha5` 写引用。
4. **五代 UI 与文件系统红线**：改菜单必同步五表（`Tab` + `FUNC_MAP` + `SUB_MAP` + `ITEM_MAP` + `MAP4`）并区分 `vis(1=显)` 与 `inhibit(0=可用)` 反极性；后台线程严禁跨线程调用 `appFw` UI 函数，USB/回放/录像期严禁触碰 `PrFILE2 (B:/)`。
