# zve10菜单插件

[English](README.en.md) | [简体中文](README.md) | **繁體中文** | [日本語](README.ja.md)

> **📌 重要提示：完整且最新的 H8 + RAM-Live 文件請以 [簡體中文 README](README.md)、[English README](README.en.md) 與 [GitHub Pages 展示頁](docs/index.html) 為準。**

> 將 **Sony ZV-1M2（Gen 5 ASTRA）** 新版觸控選單 UI 與完整互動體系跨代移植至 **Sony ZV-E10（Gen 4）** 的工程工具鏈、QEMU 模擬環境、建置腳本、方法論與 AI Agent Skills。

<p>
  <img src="https://img.shields.io/badge/Audience-Developers%20Only-critical" height="20" alt="Audience: Developers Only">
  <a href="LICENSE"><img src="https://img.shields.io/badge/License-GPLv3-blue.svg" height="20" alt="License: GPLv3"></a>
  <a href="https://github.com/hgong0505-cpu/zve-10/stargazers"><img src="https://img.shields.io/github/stars/hgong0505-cpu/zve-10?style=flat" height="20" alt="GitHub Stars"></a>
  <a href="https://github.com/hgong0505-cpu/zve-10/issues"><img src="https://img.shields.io/github/issues/hgong0505-cpu/zve-10" height="20" alt="GitHub Issues"></a>
  <a href="docs/index.html"><img src="https://img.shields.io/badge/Showcase-GitHub%20Pages-181717?logo=githubpages&logoColor=white" height="20" alt="Showcase Page"></a>
</p>

> [!CAUTION]
> **僅面向開發者 · 禁止一般使用者刷入（防變磚警示）**
> 本專案目前處於實驗性工程研發階段，**僅面向具備嵌入式 Linux、ARM 逆向、Fastboot/UART 硬體除錯及救磚能力的開發者**。**嚴禁一般使用者直接編譯或向實機刷入韌體**，否則極易因分區基線不符、熔斷計數未重置或誤操作 `WBI1` 磁區導致相機無法開機（變磚）。

> [!WARNING]
> **版權、免責與目前功能邊界聲明（必讀）**
> 1. **零專有韌體分發**：本儲存庫**不包含**任何索尼專有韌體、映像檔、共享函式庫或 UI 資源（`appFw.so`、`libObj.so`、`nflasha15.bin` 等）。重現者需自行從合法擁有的裝置或官方更新檔中提取所需基線檔案至本地 `firmware/` 目錄（已由 `.gitignore` 忽略）。
> 2. **保留載荷說明**：儲存庫僅額外保留非索尼的底層刷機輔助載荷（`tools/flash/stage2.bin`、`tools/flash/stage2_turbo_cmd25.bin`、`tools/flash/hardware/fastboot_zve10.bin`）及開源 `pmca` 元件（詳見 [THIRD_PARTY_NOTICES.md](THIRD_PARTY_NOTICES.md)）。
> 3. **已知未打通能力（FL / VV 風格外觀與自訂 LUT）**：
>    - **風格外觀 / 濾鏡（`FL`、`VV` 等）**：目前底層參數表與管線尚未打通，需開發者自行從其他支援機型提取適配（參考：[751K/sony-look-bridge](https://github.com/751K/sony-look-bridge)）。
>    - **自訂 LUT**：關於 User LUT 支援，需配合 [Erlla/sony-a7m4-custom-firmware](https://github.com/Erlla/sony-a7m4-custom-firmware) 的自訂 LUT 方案進行訓練與生成。
> 4. **刷機前置備份**：實機進行任何寫入操作前，務必完整備份本機原廠 `nflasha15.bin` 與 `nflasha5.bin`，並嚴格遵守 `0x2C000` (`WBI1`) 磁區保護規程。

---

## 成果展示（實機實拍）

| 實機拍攝主畫面（新觸控 OSD） | 實機新版直向分組選單（我的選單） | 實機風格外觀拍攝畫面（實機實拍） |
| :---: | :---: | :---: |
| ![實機拍攝主畫面](docs/assets/demo-shooting-ui.jpg) | ![實機新版直向選單](docs/assets/demo-new-menu.jpg) | ![實機風格外觀拍攝畫面](docs/assets/demo-creative-look-fl.jpg) |

> 以上照片均為開發者本人白色 ZV-E10（FW 2.03）實機實拍。

---

## 核心能力

> [!TIP]
> **已正式上線：免 Pico / 免 Zig 純 USB 四步刷入與對稱無損還原（`astra_usb.py`）** —— 無需 RP2040 Pico 硬體注入器與 `ziglang` 編譯環境（`prebuilt/armv7/` 內建 8 件零專有位元組 GPL-3.0 開源預編譯載荷與 4 組 100 款 `.zplook` 膠片濾鏡，源自 `nolan2628/ZVE10-Plugin`）。支援自動 `O_DIRECT` 原廠金庫備份（H16 相容 `WBI1` 與 `WBI_DROPPED/NORM`）、動態合成專屬 Bundle、6 級防撕裂固化（預設 `--c1-idx 63`［階段曝光中自拍定時］單按 `C1` 秒進五代，含 **H14–H21** 真 STR 休眠秒醒、機械快門/EFCS 零漏拍、RAW `.ARW` 錄圖回放、L 點跟手與 3× 平移 / 2× 雙指縮放最佳化，以及 **R80/R82/R83** 監看偽色與 AWB/錄影鎖定）及一鍵還原原廠。**重要前置要求：刷機前務必先安裝好 E 接環鏡頭，且日常開機需在原廠四代「靜態影像（拍照）」模式下按 `C1` 進入五代（切勿在四代動態影像/S&Q 模式下按 `C1`，進入五代後再切換錄影模式）**。可直接複製根目錄 **[`AGENTS.md`](AGENTS.md)** 中的提示詞交給 Claude Code / Cursor / Codex / Gemini CLI 全程防踩坑引導刷機（完整教學見 [簡體中文 README](README.md)）。

- **跨代執行期墊片（`src/appFwBoot_g4host.c`）**：
  - 獨立 **16MB 專屬堆疊執行緒**載入 `appFw.so`，規避 2,730 個 `.init_array` 建構函式（單幀最高 3.28MB）導致的預設執行緒堆疊溢位與 32-bit VMA 耗盡。
  - **等長同 GNU Hash 符號隔離**（`tools/build/elf_samehash_rename.py` + `manifests/rename_plan.json`）：消除四代與五代 557 個衝突符號（如 `fault=0x234` 崩潰）。
  - **四代硬體底盤復用與交接**：保留四代 `im.elf`、`libObj.so`、`libInfraSKD.so`（明文）、`libInfraLensCommunicator.so` 與 `/sabin/`，透過 `libMWF.so` 影子繼承補丁與 `g4_handoff_real_device` 實現 E 接環鏡頭、觸控（`0x026c`）與硬體顯示記憶體無縫交接。
- **QEMU 軟體光柵模擬與 Web 觸控台（`tools/qemu/`）**：
  - 支援在無實機的情況下透過 QEMU `-M zve10` 執行完整 ZV-1M2 新選單，軟體光柵同步輸出 **640×480 Morton Z-order RGBA4444** 畫面緩衝。
  - 提供基於瀏覽器畫布的即時 Web UI（`astra_web_qemu.py` + `astra_web_ui.html`），支援滑鼠點擊/拖曳觸控、實體按鍵、冷開機模式直達（`menu` / `shooting` / `normal`）與即時序列埠日誌監控。
- **實機 USB 沙盒預檢、差量刷寫與救磚（`tools/flash/`）**：
  - `camtool`（Jiritsu/MSC）線上健康檢查與 `/log/g5/` 零刷機沙盒閉包驗證。
  - `flash_robust.py` 支援斷點續傳與秒級 `--diff-from` 差量刷寫，並於程式碼層級鎖定保護 `0x2C000` (`WBI1`) 磁區。
  - `restore_factory_pure.py` 與 `restore_wbi_auto.py` 提供完整原廠回退與紅燈不亮救磚能力。
- **AI 協作 Skills（`.agents/skills/`）**：
  - 內建 4 套面向 Antigravity / Claude Code / Codex 的標準化 Skill，涵蓋總覽導覽、QEMU 除錯、實機刷寫與跨代逆向方法論。

---

## 系統架構速覽

```mermaid
flowchart LR
    Inputs["自備韌體\nZV-E10 nflasha15.bin + ZV-1M2 解包"] --> Prep["tools/build/prepare_inputs.py\n提取基線至 firmware/"]
    Prep --> Build["交叉編譯與二進位補丁\nappFwBoot_g4host.c / libObjShim.S\nelf_samehash_rename / patch_mwf_shadow"]
    Build --> Target{驗證目標}
    Target -->|"QEMU 模擬"| Qemu["prepare_astra_qemu.sh -> astra.cpio\nstart-astra-web.ps1 (Web 觸控驗收)"]
    Target -->|"實機生產"| Prod["build_prod_image.py -> 300MB ext2\nflash_robust.py (保護 0x2C000 差量刷入)"]
```

完整 4 張詳細架構圖請查閱 [docs/architecture.md](docs/architecture.md)，工程原理與四大公理請查閱 [docs/methodology.md](docs/methodology.md)。

---

## 前置依賴與開源上游

| 資源 / 元件 | 來源 / 說明 | 本地放置 / 環境變數約定 |
| :--- | :--- | :--- |
| **ZV-E10 2.03 韌體更新包** | [Sony 官方下載頁面](https://www.sony.com/electronics/support/e-mount-body-zv-e-series/zv-e10/downloads) | 儲存庫根目錄或工作區下的 `Update_ZVE10V203.dmg` |
| **Sony Linux 原始碼** | [linux-kernel.tar.gz](https://prodgpl.blob.core.windows.net/download/DI/ZV-E10_Ver.2.02/linux-kernel.tar.gz) | `work/linux-kernel.tar.gz` |
| **QEMU 11.1.2 原始碼** | [qemu-11.1.2.tar.xz](https://download.qemu.org/qemu-11.1.2.tar.xz) | `work/qemu-11.1.2.tar.xz` |
| **ARM 交叉工具鏈** | [Bootlin armv7-eabihf，2020.08-1](https://toolchains.bootlin.com/downloads/releases/toolchains/armv7-eabihf/tarballs/armv7-eabihf--glibc--stable-2020.08-1.tar.bz2) | `work/armv7-toolchain.tar.bz2` |
| **前置開源研究儲存庫** | [chocotan/zve10-qemu](https://github.com/chocotan/zve10-qemu)<br>[chocotan/a7c2-qemu](https://github.com/chocotan/a7c2-qemu)<br>[DavidBuchanan314/ILCE-7M4-RE](https://github.com/DavidBuchanan314/ILCE-7M4-RE)<br>[erlla/sony-a7m4-custom-firmware](https://github.com/erlla/sony-a7m4-custom-firmware)<br>[751K/sony-look-bridge](https://github.com/751K/sony-look-bridge) | 用於搭建 `-M zve10` QEMU 機器模型、韌體解包、自訂 LUT 訓練與風格外觀（`FL`/`VV`）提取適配 |
| **USB 除錯與 Camtool 工具鏈** | [nolan2628/Sony-ZVE-10-Camtool](https://github.com/nolan2628/Sony-ZVE-10-Camtool) | 實機 USB Jiritsu/MSC 通訊、線上除錯與補丁套件上游（內建於 `tools/flash/camtool/`） |
| **Fastboot 與硬體刷寫工具鏈** | [dino2048/zv-e10-toolkit](https://github.com/dino2048/zv-e10-toolkit) | 索尼相機 Fastboot 協定與刷寫架構上游：`stage1.bin` + `stage2-flash.bin` 1 MiB Sparse 分片刷寫、Darwin `0x16` 硬體看門狗保活長會話，與 Windows `libusb-package` 原生直連（內建於 `tools/flash/toolkit_fastboot/`） |
| **Python & Zig 工具鏈** | [`uv`](https://docs.astral.sh/uv/)（自動按需拉取 `ziglang`、`pyelftools`、`pyusb` 等） | 宿主機安裝 `uv` 與 WSL2（用於 `e2fsck`/`debugfs`/QEMU） |

---

## 快速開始（重現流程）

### Step 1：準備韌體輸入

按照 [docs/firmware-extraction.md](docs/firmware-extraction.md) 從個人備份/官方更新包提取基線後執行：

```powershell
uv run python tools/build/prepare_inputs.py `
  --gen4-image firmware/backup/nflasha15.bin `
  --gen5-root <你的_ZV1M2_解包根目錄>
```

### Step 2：建置補丁庫與跨代引導墊片

```powershell
# 1. 四代宿主前置處理（im.elf 後台接力補丁 + libMWF 影子繼承 + libIMDB 裁剪）
uv run python tools/build/patch_im_elf.py
uv run python tools/build/patch_mwf_shadow.py
uv run python tools/build/patch_libobj.py
uv run python tools/build/generate_hybrid_imdb.py --variant dump

# 2. 五代函式庫 SONAME 改寫與等長同 Hash 符號重新命名
uv run python tools/build/p2_patch_soname.py
uv run python tools/build/batch_rename_g5.py

# 3. 交叉編譯樁庫與跨代引導墊片 (e_flags=0x05000002, GLIBC<=2.4)
uv run --with ziglang python tools/build/build_libobjshim.py
uv run --with ziglang --with pyelftools python tools/build/build_appfwboot.py --target all
```

### Step 3A：在 QEMU Web UI 中驗證新選單與觸控

確認已參照 [docs/qemu-prerequisites.md](docs/qemu-prerequisites.md) 準備好 `-M zve10` QEMU、核心與基礎 `initramfs-ui`（預設位於 `~/zve10-qemu/work`，可透過 `ZVE10_QEMU_WORK` 覆蓋）：

```powershell
wsl -e bash tools/qemu/prepare_astra_qemu.sh
.\tools\qemu\start-astra-web.ps1 -Port 8765 -OpenBrowser
```

### Step 3B：建置實機生產映像檔並安全刷入

請先閱讀完整安全規程 [docs/hardware-flashing-and-recovery.md](docs/hardware-flashing-and-recovery.md)：

```powershell
uv run python tools/build/build_prod_image.py --output build_out/nflasha15_astra_prod.bin
uv run python tools/build/verify_prod_image.py --image build_out/nflasha15_astra_prod.bin

uv run python tools/flash/check_image.py
uv run python tools/flash/flash_robust.py `
  --image build_out/nflasha15_astra_prod.bin `
  --diff-from firmware/backup/nflasha15.bin `
  --flash
```

---

## 捐贈與支持

> 這個專案在實機上跑了很多輪、修了很多 Bug，也燒了不少 Token 才完成。如果它對你有幫助，歡迎掃碼支持一下作者。

<p align="center">
  <img src="docs/assets/donate-wechat.jpg" alt="微信支付捐贈二維碼" width="260">
  &nbsp;&nbsp;&nbsp;
  <img src="docs/assets/donate-alipay.jpg" alt="支付寶捐贈二維碼" width="260">
</p>

<p align="center"><sub>微信 / 支付寶 掃一掃 · 感謝你的支持</sub></p>

---

## 文件與 AI Skills 索引

- **架構與方法論文件** *(目前提供簡體中文版本)*：
  - [docs/architecture.md](docs/architecture.md) —— 4 張系統架構圖與核心元件對映
  - [docs/methodology.md](docs/methodology.md) —— 跨代移植四大工程公理與逆向方法論
  - [docs/firmware-extraction.md](docs/firmware-extraction.md) —— 韌體提取與基線校驗教學
  - [docs/qemu-prerequisites.md](docs/qemu-prerequisites.md) —— QEMU `-M zve10` 與核心搭建指南
  - [docs/hardware-flashing-and-recovery.md](docs/hardware-flashing-and-recovery.md) —— 硬體注入、USB 沙盒、差量刷機與救磚指南
- **內建 Project Skills（`.agents/skills/`）**：
  - [`zve10-astra-overview`](.agents/skills/zve10-astra-overview/SKILL.md)
  - [`zve10-astra-qemu`](.agents/skills/zve10-astra-qemu/SKILL.md)
  - [`zve10-astra-porting`](.agents/skills/zve10-astra-porting/SKILL.md)
  - [`zve10-astra-methodology`](.agents/skills/zve10-astra-methodology/SKILL.md)

---

## 上游致謝 / Acknowledgements

本專案建立在以下開源研究與工程工作之上，謹向各上游作者與社群致謝：

- [nolan2628/ZVE10-Astra-Public](https://github.com/nolan2628/ZVE10-Astra-Public)（GPL-3.0）—— 上游基礎架構與早期跨代移植工程基線（含 `camtool` 上游；詳見 [CITATION.cff](CITATION.cff)）。
- [nolan2628/ZVE10-Plugin](https://github.com/nolan2628/ZVE10-Plugin)（GPL-3.0）—— 4 組 100 款 `ZPLOOK01` 膠片濾鏡包（含 `01_default_67.zplook` 與 `04_vlog_alchemy_11.zplook`）、LIRO 硬體 3D LUT / 色彩矩陣鉤子與 SHM 協定（`r72_lut_blob.h` / `r72_lut_hw.h` / `r72_lut.h` / `r72_lut_dec.h`）、33 位點影片超採樣表（`r72_hires_tbl.h` / `r38_og.h`）、機背螢幕即時校色最佳化（`r40_cal.h`）及 AWB/RAW 位深/監看偽色/錄影鎖定（`r80_avcam_patch.h` / `r82_monitor.h` / `r83_assist.h`）的上游實作來源。
- [dino2048/zv-e10-toolkit](https://github.com/dino2048/zv-e10-toolkit)（MIT）—— 索尼微單 Fastboot 協定、`stage1.bin` / `stage2-flash.bin` 1 MiB Sparse 刷寫與 Darwin `0x16` 硬體保活。
- [dino2048/ZV-E10-Mods](https://github.com/dino2048/ZV-E10-Mods)（GPL-3.0）—— ISO AUTO 最小快門速度（`r74_minss`）移植來源。
- [chocotan/zve10-qemu](https://github.com/chocotan/zve10-qemu) —— QEMU `-M zve10` 機器模型與 ZV-E10 模擬環境。
- [DavidBuchanan314/ILCE-7M4-RE](https://github.com/DavidBuchanan314/ILCE-7M4-RE) —— Sony Gen4/Gen5 逆向研究與韌體解包支援。
- [erlla/sony-a7m4-custom-firmware](https://github.com/erlla/sony-a7m4-custom-firmware) —— 自訂固件、刷寫流程與自訂 LUT 訓練方案。
- [751K/sony-look-bridge](https://github.com/751K/sony-look-bridge) —— Creative Look `FL`/`VV` 提取與跨機型橋接。

其他第三方元件（`ma1co/Sony-PMCA-RE`、`ma1co/fwtool.py`、`chocotan/a7c2-qemu` 等）與授權歸屬詳見 [THIRD_PARTY_NOTICES.md](THIRD_PARTY_NOTICES.md)。

---

## License

本儲存庫整體（含程式碼、腳本、`prebuilt/armv7/` 預編譯載荷、`.zplook` 濾鏡資產與文件）採用 **[GNU General Public License v3.0 (GPL-3.0)](LICENSE)** 開源；任何衍生作品須保留原版權與出處署名（參見 [CITATION.cff](CITATION.cff) 與 [THIRD_PARTY_NOTICES.md](THIRD_PARTY_NOTICES.md)）並以相同 GPL-3.0 授權公開。內建之寬鬆授權第三方元件（如 MIT 授權的 `Sony-PMCA-RE`、`zv-e10-toolkit`）保留其各自授權聲明。
