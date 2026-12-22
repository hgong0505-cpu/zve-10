# zve10菜单插件

[English](README.en.md) | [简体中文](README.md) | [繁體中文](README.zh-TW.md) | **日本語**

> **📌 重要なお知らせ：完全かつ最新の H8 + RAM-Live ドキュメントは [簡体字中国語 README](README.md)、[English README](README.en.md)、[GitHub Pages ショーケース](docs/index.html) を正としてください。**

> **Sony ZV-1M2（Gen 5 ASTRA）** の新タッチメニュー UI とフル操作系を **Sony ZV-E10（Gen 4）** へ世代を超えて移植するためのエンジニアリング・ツールチェーン、QEMU エミュレーション環境、ビルド／パッチスクリプト、開発手法、および AI Agent Skills です。

<p>
  <img src="https://img.shields.io/badge/Audience-Developers%20Only-critical" height="20" alt="Audience: Developers Only">
  <a href="LICENSE"><img src="https://img.shields.io/badge/License-GPLv3-blue.svg" height="20" alt="License: GPLv3"></a>
  <a href="https://github.com/hgong0505-cpu/zve-10/stargazers"><img src="https://img.shields.io/github/stars/hgong0505-cpu/zve-10?style=flat" height="20" alt="GitHub Stars"></a>
  <a href="https://github.com/hgong0505-cpu/zve-10/issues"><img src="https://img.shields.io/github/issues/hgong0505-cpu/zve-10" height="20" alt="GitHub Issues"></a>
  <a href="docs/index.html"><img src="https://img.shields.io/badge/Showcase-GitHub%20Pages-181717?logo=githubpages&logoColor=white" height="20" alt="Showcase Page"></a>
</p>

> [!CAUTION]
> **開発者専用 · 一般ユーザーの実機フラッシュ厳禁（文鎮化防止の警告）**
> 本プロジェクトは現在実験的な研究開発段階にあり、**組み込み Linux、ARM リバースエンジニアリング、Fastboot/UART ハードウェアデバッグ、および復旧（文鎮復旧）の知識を持つ開発者のみを対象としています**。**一般ユーザーによるビルドや実機へのファームウェア書き込みは厳禁です**。パーティション基準の不一致、ヒューズカウンタの未リセット、`WBI1` セクタへの誤書き込みにより、カメラが起動不能（文鎮化）になる恐れがあります。

> [!WARNING]
> **著作権・免責事項・現在の機能制限について（必読）**
> 1. **独自ファームウェアの非同梱**：本リポジトリにはソニー独自のファームウェア、パーティションダンプ、共有ライブラリ、UI アセット（`appFw.so`、`libObj.so`、`nflasha15.bin` など）は**一切含まれていません**。再現にあたっては、ご自身が正当に所有する実機または公式アップデートパッケージから必要なベースラインファイルをローカルの `firmware/` ディレクトリ（`.gitignore` 対象）へ抽出してください。
> 2. **同梱されている非ソニー製ペイロード**：リポジトリに含まれるバイナリは、非ソニー製の低レベル書き込み補助ペイロード（`tools/flash/stage2.bin`、`tools/flash/stage2_turbo_cmd25.bin`、`tools/flash/hardware/fastboot_zve10.bin`）および OSS の `pmca` コンポーネントのみです（詳細は [THIRD_PARTY_NOTICES.md](THIRD_PARTY_NOTICES.md) を参照）。
> 3. **未対応機能（FL / VV クリエイティブルックおよびカスタム LUT）**：
>    - **クリエイティブルック / フィルター（`FL`、`VV` など）**：現在、下層のパラメータテーブルおよびパイプラインは未接続です。対応機種からご自身で抽出・ブリッジする必要があります（参考：[751K/sony-look-bridge](https://github.com/751K/sony-look-bridge)）。
>    - **カスタム LUT**：ユーザー LUT を使用する場合は、[Erlla/sony-a7m4-custom-firmware](https://github.com/Erlla/sony-a7m4-custom-firmware) のカスタム LUT 方式を用いて学習・生成を行う必要があります。
> 4. **書き込み前の必須バックアップ**：実機への書き込みを行う前に、必ず純正の `nflasha15.bin` と `nflasha5.bin` を完全にバックアップし、`0x2C000`（`WBI1`）セクタ保護ルールを厳守してください。

---

## デモ・成果（実機撮影）

| 撮影メイン画面（Gen 5 タッチ OSD） | 新しい縦型グループメニュー（マイメニュー） | クリエイティブルック撮影画面（実機撮影） |
| :---: | :---: | :---: |
| ![撮影メイン画面](docs/assets/demo-shooting-ui.jpg) | ![新版縦型メニュー](docs/assets/demo-new-menu.jpg) | ![クリエイティブルック撮影画面](docs/assets/demo-creative-look-fl.jpg) |

> 上記の写真はすべて開発者本人の白い ZV-E10（FW 2.03）による実機撮影です。

---

## 主な機能

> [!TIP]
> **正式公開済み：Pico 不要・Zig 不要の純 USB 4 ステップ導入＆対称無損失復元（`astra_usb.py`）** —— RP2040 Pico インジェクタや `ziglang` コンパイラなしで（`prebuilt/armv7/` に独自バイトゼロの GPL-3.0 オープンソース事前ビルド ARMv7 バイナリ 8 種と 4 パック 100 種 `.zplook` フィルムルック（`nolan2628/ZVE10-Plugin` 由来）を同梱）、`O_DIRECT` 工場出荷バックアップ（H16 で `WBI1` / `WBI_DROPPED` 両対応）、専用 Bundle 動的合成、6 段階耐断電固化（既定 `--c1-idx 63` ブラケット時セルフタイマーで `C1` 単押し起動、**H14–H21** 真 STR 復帰・機械シャッター/EFCS・RAW `.ARW` 記録再生・スポット L 追従・3× パン / 2× ピンチズーム最適化および **R80–R83** 拡張済み）、および 100% 純正復元が可能です。**重要前提：書き込み前および日常起動時は必ず E マウントレンズを装着し、純正 Gen 4 の「静止画（写真）モード」で起動してから `C1` を押してください（Gen 4 の動画／S&Q モードからは `C1` を押さず、Gen 5 起動後に動画モードへ切り替えてください）**。AI エージェント（Claude Code / Cursor / Codex 等）で安全に導入するためのプロンプトは **[`AGENTS.md`](AGENTS.md)** / **[`CLAUDE.md`](CLAUDE.md)** を参照してください（詳細は [簡体字 README](README.md)）。

- **世代間ランタイムシム（`src/appFwBoot_g4host.c`）**：
  - `appFw.so` の 2,730 個の `.init_array` コンストラクタ（単一フレーム最大 3.28 MB）によるデフォルトスタック溢れと 32-bit VMA 枯渇を防ぐため、**専用の 16 MB スレッドスタック**でロードを実行。
  - **同長・同一 GNU Hash シンボル隔離**（`tools/build/elf_samehash_rename.py` + `manifests/rename_plan.json`）：Gen 4 と Gen 5 間で衝突する 557 個のシンボルを改名し、仮想テーブル不整合クラッシュ（`fault=0x234`）を根絶。
  - **Gen 4 ハードウェア基盤の再利用と引き継ぎ**：Gen 4 の `im.elf`、`libObj.so`、`libInfraSKD.so`（平文）、`libInfraLensCommunicator.so`、`/sabin/` を保持し、`libMWF.so` シャドウ継承パッチと `g4_handoff_real_device` により E マウントレンズ通信、ネイティブタッチ（`0x026c`）、ハードウェア GLES をシームレスに引き継ぎ。
- **QEMU ソフトウェアラスタライザ & Web タッチコンソール（`tools/qemu/`）**：
  - 実機なしで QEMU `-M zve10` 上に ZV-1M2 メニュー一式を起動し、**640×480 Morton Z-order RGBA4444** VRAM を同期出力。
  - ブラウザ上の対話キャンバス（`astra_web_qemu.py` + `astra_web_ui.html`）でクリック／ドラッグ操作、物理キー送信、起動モード指定（`menu` / `shooting` / `normal`）、シリアルログ監視が可能。
- **実機 USB サンドボックス検証・差分フラッシュ・復旧（`tools/flash/`）**：
  - `camtool`（Jiritsu/MSC）によるオンライン診断と `/log/g5/` 上での非破壊クローズ検証。
  - レジューム機能・高速 `--diff-from` 差分書き込み・`0x2C000` (`WBI1`) セクタ保護ロックを備えた `flash_robust.py`。
  - 工場出荷状態への完全復元（`restore_factory_pure.py`）および `WBI1` 復旧ツール（`restore_wbi_auto.py`）。
- **AI エージェント Skills（`.agents/skills/`）**：
  - Antigravity / Claude Code / Codex 向けに、プロジェクト案内・QEMU デバッグ・実機フラッシュ・世代間 RE 手法を網羅した 4 つの標準 Skill を同梱。

---

## アーキテクチャ概要

```mermaid
flowchart LR
    Inputs["各自用意したファームウェア\nZV-E10 nflasha15.bin + ZV-1M2 展開"] --> Prep["tools/build/prepare_inputs.py\nfirmware/ へベースライン抽出"]
    Prep --> Build["クロスコンパイル & パッチ\nappFwBoot_g4host.c / libObjShim.S\nelf_samehash_rename / patch_mwf_shadow"]
    Build --> Target{ターゲット}
    Target -->|"QEMU 検証"| Qemu["prepare_astra_qemu.sh -> astra.cpio\nstart-astra-web.ps1 (Web タッチ確認)"]
    Target -->|"実機ビルド"| Prod["build_prod_image.py -> 300MB ext2\nflash_robust.py (0x2C000 保護差分書込)"]
```

詳細な 4 枚のアーキテクチャ図は [docs/architecture.md](docs/architecture.md)、4 つの設計公理は [docs/methodology.md](docs/methodology.md) を参照してください。

---

## 前提環境とアップストリーム・リポジトリ

| リソース / コンポーネント | 入手元 / 説明 | 配置先 / 環境変数 |
| :--- | :--- | :--- |
| **ZV-E10 2.03 アップデータ** | [Sony 公式ダウンロードページ](https://www.sony.com/electronics/support/e-mount-body-zv-e-series/zv-e10/downloads) | リポジトリ直下または作業フォルダ内の `Update_ZVE10V203.dmg` |
| **Sony Linux カーネルソース** | [linux-kernel.tar.gz](https://prodgpl.blob.core.windows.net/download/DI/ZV-E10_Ver.2.02/linux-kernel.tar.gz) | `work/linux-kernel.tar.gz` |
| **QEMU 11.1.2 ソース** | [qemu-11.1.2.tar.xz](https://download.qemu.org/qemu-11.1.2.tar.xz) | `work/qemu-11.1.2.tar.xz` |
| **ARM クロスツールチェーン** | [Bootlin armv7-eabihf, 2020.08-1](https://toolchains.bootlin.com/downloads/releases/toolchains/armv7-eabihf/tarballs/armv7-eabihf--glibc--stable-2020.08-1.tar.bz2) | `work/armv7-toolchain.tar.bz2` |
| **前提リサーチ・リポジトリ** | [chocotan/zve10-qemu](https://github.com/chocotan/zve10-qemu)<br>[chocotan/a7c2-qemu](https://github.com/chocotan/a7c2-qemu)<br>[DavidBuchanan314/ILCE-7M4-RE](https://github.com/DavidBuchanan314/ILCE-7M4-RE)<br>[erlla/sony-a7m4-custom-firmware](https://github.com/erlla/sony-a7m4-custom-firmware)<br>[751K/sony-look-bridge](https://github.com/751K/sony-look-bridge) | `-M zve10` QEMU マシンモデル、ファームウェア展開、カスタム LUT 学習、クリエイティブルック（`FL`/`VV`）抽出に利用 |
| **USB デバッグ / Camtool** | [nolan2628/Sony-ZVE-10-Camtool](https://github.com/nolan2628/Sony-ZVE-10-Camtool) | ZV-E10 用 USB Jiritsu/MSC オンラインデバッグ＆パッチツール（`tools/flash/camtool/` に同梱） |
| **Fastboot & ハードウェア書き込みツール** | [dino2048/zv-e10-toolkit](https://github.com/dino2048/zv-e10-toolkit) | ソニーミラーレス Fastboot プロトコルおよび書き込みアーキテクチャのアップストリーム：`stage1.bin` + `stage2-flash.bin` 1 MiB Sparse 分割フラッシュ、Darwin `0x16` ウォッチドッグ自動リセット解除、および Windows `libusb-package` ネイティブ接続（`tools/flash/toolkit_fastboot/` に同梱） |
| **Python & Zig ツールチェーン** | [`uv`](https://docs.astral.sh/uv/)（`ziglang`、`pyelftools`、`pyusb` 等を自動取得） | ホストに `uv` + WSL2（`e2fsck`/`debugfs`/QEMU 用） |

---

## クイックスタート（再現手順）

### Step 1：ファームウェア入力の準備

[docs/firmware-extraction.md](docs/firmware-extraction.md) に従って正規バックアップ／アップデートから抽出後、以下を実行します：

```powershell
uv run python tools/build/prepare_inputs.py `
  --gen4-image firmware/backup/nflasha15.bin `
  --gen5-root <展開した_ZV1M2_ルートディレクトリ>
```

### Step 2：パッチ適用と世代間ブートローダのビルド

```powershell
# 1. Gen 4 ホスト前処理（im.elf リレーパッチ + libMWF シャドウ継承 + libIMDB 整理）
uv run python tools/build/patch_im_elf.py
uv run python tools/build/patch_mwf_shadow.py
uv run python tools/build/patch_libobj.py
uv run python tools/build/generate_hybrid_imdb.py --variant dump

# 2. Gen 5 ライブラリの SONAME 書き換え & 同 Hash シンボル改名
uv run python tools/build/p2_patch_soname.py
uv run python tools/build/batch_rename_g5.py

# 3. スタブとブートローダシムのクロスコンパイル (e_flags=0x05000002, GLIBC<=2.4)
uv run --with ziglang python tools/build/build_libobjshim.py
uv run --with ziglang --with pyelftools python tools/build/build_appfwboot.py --target all
```

### Step 3A：QEMU Web UI でのメニュー・タッチ動作検証

[docs/qemu-prerequisites.md](docs/qemu-prerequisites.md) に従い `-M zve10` QEMU、カーネル `Image`、ベース `initramfs-ui` を準備してください（デフォルトは `~/zve10-qemu/work`、`ZVE10_QEMU_WORK` で変更可能）：

```powershell
wsl -e bash tools/qemu/prepare_astra_qemu.sh
.\tools\qemu\start-astra-web.ps1 -Port 8765 -OpenBrowser
```

### Step 3B：実機用イメージのビルドと安全なフラッシュ（開発者限定）

事前に [docs/hardware-flashing-and-recovery.md](docs/hardware-flashing-and-recovery.md) を必ず熟読してください：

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

## 寄付・サポート

> 本プロジェクトは実機での多数のテスト、数多くのバグ修正、そして大量のトークンを費やして完成しました。役に立ったと感じていただけたら、QR コードから作者をサポートしていただけると嬉しいです。

<p align="center">
  <img src="docs/assets/donate-wechat.jpg" alt="WeChat Pay 寄付 QR コード" width="260">
  &nbsp;&nbsp;&nbsp;
  <img src="docs/assets/donate-alipay.jpg" alt="Alipay 寄付 QR コード" width="260">
</p>

<p align="center"><sub>WeChat / Alipay でスキャン · ご支援ありがとうございます</sub></p>

---

## ドキュメント & AI Skills 索引

- **技術ドキュメント** *(現在、詳細ガイドは中国語簡体字で記述されています)*：
  - [docs/architecture.md](docs/architecture.md) —— 4 枚の Mermaid アーキテクチャ図と構成一覧
  - [docs/methodology.md](docs/methodology.md) —— 世代間移植の 4 公理と解析手法
  - [docs/firmware-extraction.md](docs/firmware-extraction.md) —— ファームウェア抽出と検証手順
  - [docs/qemu-prerequisites.md](docs/qemu-prerequisites.md) —— QEMU `-M zve10` およびカーネル構築ガイド
  - [docs/hardware-flashing-and-recovery.md](docs/hardware-flashing-and-recovery.md) —— UART 注入、USB サンドボックス、差分書込および復旧手順
- **同梱 Project Skills（`.agents/skills/`）**：
  - [`zve10-astra-overview`](.agents/skills/zve10-astra-overview/SKILL.md)
  - [`zve10-astra-qemu`](.agents/skills/zve10-astra-qemu/SKILL.md)
  - [`zve10-astra-porting`](.agents/skills/zve10-astra-porting/SKILL.md)
  - [`zve10-astra-methodology`](.agents/skills/zve10-astra-methodology/SKILL.md)

---

## 謝辞 / Acknowledgements

本プロジェクトは以下のオープンソース研究・エンジニアリング成果の上に成り立っています。各アップストリームの作者およびコミュニティに感謝いたします：

- [nolan2628/ZVE10-Astra-Public](https://github.com/nolan2628/ZVE10-Astra-Public)（GPL-3.0）—— アップストリームの基盤アーキテクチャと初期の世代間移植エンジニアリング（`camtool` のアップストリームを含む；[CITATION.cff](CITATION.cff) 参照）。
- [nolan2628/ZVE10-Plugin](https://github.com/nolan2628/ZVE10-Plugin)（GPL-3.0）—— 4 グループ 100 種の `ZPLOOK01` フィルムルックパック（`01_default_67.zplook` / `04_vlog_alchemy_11.zplook` を含む）、LIRO ハードウェア 3D LUT／カラーマトリックスフックおよび SHM プロトコル（`r72_lut_blob.h` / `r72_lut_hw.h` / `r72_lut.h` / `r72_lut_dec.h`）、33 サイト動画オーバーサンプリングテーブル（`r72_hires_tbl.h` / `r38_og.h`）、背面液晶リアルタイムキャリブレーション改善（`r40_cal.h`）、および AWB・RAW ビット深度・モニター復元／フォルスカラー・録画自動ロック（`r80_avcam_patch.h` / `r82_monitor.h` / `r83_assist.h`）のアップストリーム実装元。
- [dino2048/zv-e10-toolkit](https://github.com/dino2048/zv-e10-toolkit)（MIT）—— ソニーミラーレス Fastboot プロトコル、`stage1.bin` / `stage2-flash.bin` 1 MiB Sparse 書き込み、Darwin `0x16` ハードウェアキープアライブ。
- [dino2048/ZV-E10-Mods](https://github.com/dino2048/ZV-E10-Mods)（GPL-3.0）—— ISO AUTO 最小シャッタースピード（`r74_minss`）移植元。
- [chocotan/zve10-qemu](https://github.com/chocotan/zve10-qemu) —— QEMU `-M zve10` マシンモデルと ZV-E10 エミュレーション環境。
- [DavidBuchanan314/ILCE-7M4-RE](https://github.com/DavidBuchanan314/ILCE-7M4-RE) —— Sony Gen4/Gen5 リバースエンジニアリング研究とファームウェア展開支援。
- [erlla/sony-a7m4-custom-firmware](https://github.com/erlla/sony-a7m4-custom-firmware) —— カスタムファームウェア、書き込み手順、カスタム LUT 学習ソリューション。
- [751K/sony-look-bridge](https://github.com/751K/sony-look-bridge) —— Creative Look `FL`/`VV` の抽出と機種間ブリッジ。

その他のサードパーティコンポーネント（`ma1co/Sony-PMCA-RE`、`ma1co/fwtool.py`、`chocotan/a7c2-qemu` 等）およびライセンス帰属は [THIRD_PARTY_NOTICES.md](THIRD_PARTY_NOTICES.md) をご覧ください。

---

## License

本リポジトリ全体（コード、スクリプト、`prebuilt/armv7/` 事前ビルドバイナリ、`.zplook` フィルターアセット、ドキュメント）は **[GNU General Public License v3.0 (GPL-3.0)](LICENSE)** の下で公開されています。派生物の配布にあたっては元の著作権・出典表示（[CITATION.cff](CITATION.cff) および [THIRD_PARTY_NOTICES.md](THIRD_PARTY_NOTICES.md) を参照）を保持し、同一の GPL-3.0 ライセンスで公開する必要があります。同梱のパーミッシブ系サードパーティコンポーネント（MIT の `Sony-PMCA-RE`、`zv-e10-toolkit` 等）はそれぞれのライセンス表示を保持します。
