<!--
  このファイルは github.com/HackCat0916/MX68K（公開リポジトリ）に
  README.md として置く下書き(2026-08-24、「保留」解除・公開作業
  開始。同日、日本語の後ろに英訳を併記する形式へ変更。2026-09、ソース
  コード一式(mac/iOS)を公開する方針転換に伴い全面改訂)。

  README.md（本リポジトリのトップ）と共通する節(機能一覧・動作環境・
  対応ディスクイメージ形式・キーボードマッピング・ライセンス・謝辞)を
  編集した場合は、このファイルの対応箇所も同時に更新すること。

  各節は「日本語 → English」の順で併記する。表は日本語版の下に英語版を
  追加する形とし、キーボードマッピング表のようにキー名主体で言語非依存な
  表は見出しのみ英訳し表自体は共有する。
-->

# MX68K

**Sharp X68000 Emulator for macOS and iOS**

Sharp X68000のエミュレータを、macOS/iOS向けにSwiftUIとMetalでネイティブ実装したものです。
エミュレーションコアには実績のある [px68k](https://github.com/hissorii/px68k)（hissorii氏作）のC/C++ソースを流用し、GUIレイヤーをSwift/SwiftUIで構築しています。

このリポジトリでは、**ソースコード一式**（macOS/iOS両ターゲット）を公開しています。
ビルド方法は [USAGE.md](USAGE.md) を参照してください。macOS版のビルド済み実行モジュール
（`.dmg`）は [Releases](../../releases) でも配布しています。

A native macOS/iOS port of the Sharp X68000 emulator, built with SwiftUI and Metal.
The emulation core reuses the proven C/C++ sources of [px68k](https://github.com/hissorii/px68k) (by hissorii), with the GUI layer built in Swift/SwiftUI.

This repository publishes the **full source code** (both the macOS and iOS targets).
See [USAGE.md](USAGE.md) for build instructions. Pre-built macOS binaries
(`.dmg`) are also distributed via [Releases](../../releases).

---

## 主な機能 / Features

- **ネイティブmacOSアプリ** — SwiftUI + Metal で構築されたモダンなmacOSアプリ
- **px68kコア** — 実績のあるpx68kエミュレーションコアをベースに実機ソフトの動作を目指す
- **Apple Silicon ネイティブ** — arm64アーキテクチャに最適化（M1/M2/M3/M4シリーズ対応）
- **X68030対応** — 機種選択でX68000（SASI/SCSI世代）に加えX68030（MC68EC030、Musashi CPUコア）を選択可能。ハイメモリ（TS-6BE16相当／060turbo相当、16〜768MB）にも対応。さらにX68030のCPU換装相当として040turbo（MC68040）・060turbo（MC68060相当）も選択可能
- **FPU 68881/68882**（X68030選択時のみ）— 設定画面からFPU有効化・チップ選択（68881/68882）が可能
- **FPUボード CZ-6BP1相当**（X68000の SASI/SCSI 機種、MC68881）— 設定画面「Hardware」タブの「FPU Board」トグルで装着（FLOAT3.X 等の浮動小数点ドライバから使用、CZ-6BP2 は未対応）
- **多様なディスクフォーマット対応** — XDF, DIM, D88, HDM, 2HD, IMG, HDF, HDS, MOS, ISO, **ZIP**（FD、単一/複数イメージ対応）に対応
- **ドラッグ&ドロップマウント** — ディスクイメージをウィンドウにドロップしてFDDマウント（**FD のみ** — HDD/SCSI/CD-ROM/MOイメージは各設定画面の該当行へD&D可）
- **フロッピードライブ最大4台** — FD0/FD1に加え、設定画面「Hardware」タブの「外付けFDDユニット」を有効にするとFD2/FD3も使用可能（FD2/FD3の挿入・イジェクトはmacOS版のFileメニューのみ）
- **ふろっぴU君対応（macOS版のみ）** — TNB製作所製「ふろっぴU君」をUSB接続し、実機の5インチFDDに入れた本物のフロッピーディスクを読み書き・FORMAT（書込み・FORMATは既定オフ）。**専用ハードウェアが必要**（[詳細](#ふろっぴu君実機fdd接続--floppyu-real-floppy-drive-connection)）
- **じょいぽーとU君対応（macOS版のみ）** — TNB製作所製「じょいぽーとU君」をUSB接続し、X68000用のコントローラ（普通のパッド・サイバースティック）をそのまま使えます（既定オフ）。**専用ハードウェアが必要**（設定方法は [USAGE.md](USAGE.md) の「じょいぽーとU君」の項）
- **キーボード入力** — X68000のJISキーボードレイアウトに対応、キーリマップ設定・ソフトウェアキーボード対応（ソフトウェアキーボードの通常キーは押し続けるとキーリピート）
- **クロック設定** — 10〜25MHz（実機・改造機相当の8段階）と50/100/200MHz（実験的）の固定選択肢、または1〜64,000MHzの任意値（カスタム入力）。ハードリセット不要で反映
- **ターボ / ノーウェイト** — 2x〜5x固定倍率、または上限無しの専用スレッド駆動ノーウェイトモード
- **ゲームパッド対応** — 2ポート対応、複数ボタンプロファイル（Standard / CPSF-MD / マジカルパッド / XPD-1LR[リブルラブル・クレイジークライマー用]）
- **ステートセーブ/ロード** — `*.mxstate`形式、個数無制限。クイックセーブ（⌘⇧S、ファイル名を自動で付けて即保存）/クイックロード（⌘⇧O、直近の1件を即読込）にも対応
- **スクリーンショット** — PNG保存（保存先変更可）
- **動画録画** — H.264（映像）+AAC（音声）のmp4録画（保存先変更可、録画中はターボ/ノーウェイトを禁止）
- **電源ボタン** — ステータスバーの電源ボタンで電源OFF（画面フェード+電源ランプ点滅）/ON。ゲストソフト側からのソフトウェア電源OFF要求も自動検出し、電源ボタンと同じ電源OFF処理を行う（macOS版のみ）
- **SASI / SCSI HDD** — SASI 8台・外付けSCSI/内蔵SCSI対応
- **MOドライブ** — SCSI ID5固定スロット、実行中のライブ媒体交換対応
- **CD-ROM（ISO・Mode1）マウント** — SCSI ID6固定スロット（CD-DA・CDブートは非対応）
- **Windrv** — Macのフォルダを共有ドライブとしてゲストからファイル読み書き
- **走査線エフェクト** — CRTディスプレイ風の表示効果をオン/オフ切替
- **FDDアクセス音** — ディスクイメージへのアクセス時に、実機X68000のドライブの録音をもとにしたモーター音・シーク音・リキャリブレート音を再生（設定画面「Audio」タブの「FDDアクセス音」、既定オフ。ふろっぴU君のドライブでは鳴りません）
- **実機相当のFDアクセスタイミング** — ディスクイメージ使用時のシーク・回転待ち・シーク後の整定待ち・FORMATにかかる時間を実機X68000のドライブに近づけています（既定）。設定画面「Hardware」タブの「FD アクセス高速化」をオンにすると、これらの待ち時間を入れずに動作します
- **拡張ボード** — MIDI（CZ-6BM1相当、外部MIDI出力）・Mercury Unit（MK-MU1相当）。両方を同時に装着可能
- **内蔵MIDI音源** — Roland MT-32（mt32emu）・Roland SC-55（Nuked-SC55）のソフトウェアエミュレーション内蔵。外部MIDI機器不要（ROMファイルは別途ご用意ください）
- **28種のモニタパネル** — CPU/CRTC/ビデオコントローラ/BG/サウンド/パレット/入力/ストレージ/MIDI/RTC/スプライト/OPMキーボード/OPMオペレータ/MIDIキーボード/逆アセンブル/DMAC/割込みレジスタ/デバッガ/ログビューワー等（System/Processor/Device/Sound/Peripherals/Video/Rendererの7グループに整理）
- **多言語対応** — 日本語/英語切り替え対応

**English:**

- **Native macOS App** — a modern macOS app built with SwiftUI + Metal
- **px68k Core** — based on the proven px68k emulation core, aiming for compatibility with real X68000 software
- **Apple Silicon Native** — optimized for arm64 (M1/M2/M3/M4 series)
- **X68030 Support** — in addition to X68000 (SASI/SCSI-era machines), select X68030 (MC68EC030, via the Musashi CPU core). High memory support included (TS-6BE16-equivalent / 060turbo-equivalent, 16–768 MB). 040turbo (MC68040) and 060turbo (MC68060-equivalent), the X68030 CPU-upgrade configurations, can also be selected
- **FPU 68881/68882** (X68030 only) — enable the FPU and select the chip (68881/68882) from the settings screen
- **FPU board, CZ-6BP1-equivalent** (X68000 SASI/SCSI models, MC68881) — install it with the "FPU Board" toggle in the Hardware settings tab (used through a floating-point driver such as FLOAT3.X; CZ-6BP2 is not supported)
- **Multiple Disk Formats** — XDF, DIM, D88, HDM, 2HD, IMG, HDF, HDS, MOS, ISO, **ZIP** (FD, single/multi-image archives)
- **Drag & Drop Mounting** — drop a disk image onto the window to mount it as FDD (**FD only** — HDD/SCSI/CD-ROM/MO images can be dropped onto the corresponding row in each settings tab)
- **Up to 4 Floppy Drives** — in addition to FD0/FD1, enabling "External FDD Unit" in the "Hardware" settings tab adds FD2/FD3 (inserting/ejecting FD2/FD3 is available only from the File menu on macOS)
- **FloppyU Support (macOS only)** — connect TNB製作所's "FloppyU" (ふろっぴU君) over USB to read, write, and FORMAT real floppy disks in real 5.25-inch drives (writing and FORMAT are off by default). **Requires the dedicated hardware** ([details](#ふろっぴu君実機fdd接続--floppyu-real-floppy-drive-connection))
- **JoyPortU Support (macOS only)** — connect TNB製作所's "JoyPortU" (じょいぽーとU君) over USB to use X68000 controllers (standard pads and the CyberStick) as they are (off by default). **Requires the dedicated hardware** (see the "JoyPortU" section of [USAGE.md](USAGE.md) for setup)
- **Keyboard Input** — X68000 JIS keyboard layout support, key remapping, on-screen software keyboard (regular keys on the software keyboard repeat while held down)
- **Clock Speed** — fixed choices of 10–25 MHz (8 steps matching real and modified machines) and 50/100/200 MHz (experimental), or any value from 1 to 64,000 MHz (custom input). Applies without a hard reset
- **Turbo / No-Wait** — fixed 2x–5x multipliers, or an uncapped dedicated-thread no-wait mode
- **Gamepad Support** — 2 ports, multiple button profiles (Standard / CPSF-MD / Magical Pad / XPD-1LR [for Libble Rabble and Crazy Climber])
- **State Save / Load** — `*.mxstate` format, unlimited slots. Also supports Quick Save (⌘⇧S, saves instantly with an auto-generated file name) and Quick Load (⌘⇧O, instantly loads the most recent save)
- **Screenshot** — saved as PNG (destination configurable)
- **Video Recording** — H.264 video + AAC audio, saved as mp4 (destination configurable; Turbo/No-Wait are disabled while recording)
- **Power Button** — the status bar's power button powers the machine off (screen fade + blinking power lamp) and back on. A software power-off request from the guest is also detected automatically and handled the same way as the power button (macOS only)
- **SASI / SCSI HDD** — up to 8 SASI drives, internal/external SCSI support
- **MO Drive** — dedicated SCSI ID5 slot, live media swap while running
- **CD-ROM (ISO / Mode1) Mount** — dedicated SCSI ID6 slot (CD-DA and CD-boot are not supported)
- **Windrv** — share a Mac folder as a guest-accessible drive for file read/write
- **Scanline Effect** — toggleable CRT-style display effect
- **FDD Access Sound** — plays motor, seek, and recalibrate sounds based on recordings of a real X68000 drive when a disk image is accessed ("FDD Access Sound" in the "Audio" settings tab, off by default; not played for FloppyU drives)
- **Real-Hardware FD Access Timing** — when using disk images, seek, rotational wait, post-seek settling, and FORMAT times are brought close to a real X68000 drive (default). Turning on "Fast FD Access" in the "Hardware" settings tab runs without these waits
- **Extension Boards** — MIDI (CZ-6BM1 equivalent, external MIDI output), Mercury Unit (MK-MU1 equivalent). Both can be installed at the same time
- **Internal MIDI Synthesizers** — built-in software emulation of the Roland MT-32 (via mt32emu) and Roland SC-55 (via Nuked-SC55). No external MIDI device required (you must supply your own ROM files)
- **28 Monitor Panels** — CPU/CRTC/video controller/BG/sound/palette/input/storage/MIDI/RTC/sprite/OPM keyboard/OPM operator/MIDI keyboard/disassembly/DMAC/interrupt registers/debugger/log viewer, etc. (organized into 7 groups: System/Processor/Device/Sound/Peripherals/Video/Renderer)
- **Localization** — switchable Japanese/English UI

---

## 動作環境 / System Requirements

| 項目 | 要件 |
|------|-------------|
| macOS | 13.0 Ventura 以降・Apple Silicon (arm64) |
| iOS | 16.0以降（ソースからビルド。詳細は[USAGE.md](USAGE.md)） |

| Item | Requirement |
|------|-------------|
| macOS | 13.0 Ventura or later, Apple Silicon (arm64) |
| iOS | 16.0 or later (build from source — see [USAGE.md](USAGE.md)) |

---

## iOS版について / About the iOS Version

iOS版（iPhone/iPad）はmacOS版と同じエミュレーションコア・設定画面を共有しつつ、タッチ操作向けに構成しています。ビルド方法・操作方法は [USAGE.md](USAGE.md) を参照してください。

**iOS版で使える主な機能:**

- **仮想パッド** — 画面上のジョイスティック+トリガーボタン（A/Bのオートファイア、A/B入れ替え、ボタンサイズ・不透明度の調整に対応）
- **タッチマウス** — 画面全体をトラックパッドとして使用（1本指ドラッグ=移動、1本指タップ=左クリック、2本指タップ=右クリック）
- **ソフトウェアキーボード** — 画面下部に重ねて表示するX68000配列のキーボード（iPadおよびiPhone横向きなど、十分な画面幅がある場合。通常キーは押し続けるとキーリピート）
- **物理キーボード** — Bluetooth等で接続したハードウェアキーボードからの入力（キーリピート対応）
- **物理ゲームパッド** — Bluetooth/MFi対応コントローラ
- **内蔵MIDI音源** — Roland MT-32（mt32emu）・Roland SC-55（Nuked-SC55）(macOS版と同じソフトウェアエミュレーション、ROMファイルは別途ご用意ください)
- **外部MIDI出力** — USB-C/Lightning接続のUSB MIDIインターフェース経由で外部MIDI音源へ演奏可能。macOS版と同じ出力/入力デバイス選択UIに対応（実機hands-on確認済み）
- **Mercury Unit** — 設定画面「Audio」タブで装着（一部のiPadでは音が途切れることがあります。その場合はオフにしてください）
- **ステートセーブ/ロード** — ワンタップでの即時保存と、保存済み一覧からの読込
- **ZIP圧縮FDイメージ** — ZIP内のFDイメージを展開してマウント（複数イメージ格納時は選択シート表示）
- **HDD/SCSI/MO/CD-ROMのマウント** — ファイルをアプリ内へコピーせず、選択した元の場所を参照してマウント
- **一時停止・ターボ/ノーウェイト・FDアクセス高速化**
- **FDDの書込み禁止切替** — FDDメニューの「Write Protect」トグルで切替、ステータス表示にロックマーク表示
- **設定タブ** — General / BIOS / Hardware / Audio / SASI / SCSI の6タブ（iOS版のGeneralタブはデバッグログのオン/オフのみ）

**iOS版で現在使えない機能:**

- スクリーンショット・動画録画
- モニタパネル全般
- Windrv（共有フォルダ）
- ドラッグ&ドロップによるマウント
- Input / Windrv の各設定タブ（キーリマップ設定を含む）
- FD2/FD3の挿入・イジェクト
- 電源ボタン・ゲストソフトからの電源OFF要求の検出（現状macOS版のみ）
- ふろっぴU君（実機FDD接続、macOS版のみ）
- じょいぽーとU君（X68000用コントローラの接続、macOS版のみ）

**English:**

The iOS version (iPhone/iPad) shares the same emulation core and settings screens as the macOS version, arranged for touch operation. See [USAGE.md](USAGE.md) for build instructions and how to operate it.

**Main features available on iOS:**

- **Virtual Pad** — an on-screen joystick with trigger buttons (supports A/B auto-fire, A/B swap, and adjustable button size and opacity)
- **Touch Mouse** — uses the whole screen as a trackpad (one-finger drag = move, one-finger tap = left click, two-finger tap = right click)
- **Software Keyboard** — an X68000-layout keyboard overlaid at the bottom of the screen (when the screen is wide enough, e.g. on iPad or an iPhone in landscape; regular keys repeat while held down)
- **Physical Keyboard** — input from a hardware keyboard connected via Bluetooth etc. (with key repeat)
- **Physical Gamepad** — Bluetooth/MFi-compatible controllers
- **Internal MIDI Synthesizers** — Roland MT-32 (mt32emu) and Roland SC-55 (Nuked-SC55), the same software emulation as the macOS version (you must supply your own ROM files)
- **External MIDI Output** — play external MIDI gear via a USB-C/Lightning USB MIDI interface, with the same output/input device picker as the macOS version (verified hands-on)
- **Mercury Unit** — install it from the "Audio" settings tab (audio may stutter on some iPad models; if so, turn it off)
- **State Save / Load** — one-tap instant save, and loading from a list of saved states
- **ZIP-compressed FD Images** — extracts and mounts FD images inside a ZIP (a selection sheet appears for multi-image archives)
- **HDD/SCSI/MO/CD-ROM Mounting** — mounts the selected file in place, without copying it into the app
- **Pause, Turbo/No-Wait, and Fast FD Access**
- **FDD Write-Protect Toggle** — switch it from the FDD menu's "Write Protect" item; a lock mark appears in the status display
- **Settings Tabs** — six tabs: General / BIOS / Hardware / Audio / SASI / SCSI (on iOS, the General tab only has the debug log on/off switch)

**Features not currently available on iOS:**

- Screenshots and video recording
- Monitor panels
- Windrv (shared folder)
- Drag & drop mounting
- The Input / Windrv settings tabs (including key remapping)
- Inserting/ejecting FD2/FD3
- The power button and detection of guest power-off requests (currently macOS only)
- FloppyU (real floppy drive connection, macOS only)
- JoyPortU (X68000 controller connection, macOS only)

---

## インストール / Installation

**macOS:**

1. [Releases](../../releases) から最新の `.dmg` をダウンロード
2. マウントして `MX68K.app` を `/Applications` へドラッグ
3. 初回起動時はGatekeeperの確認が出る場合があります（右クリック→開く）

ソースからビルドする場合や、**iOS版**（ビルド済み配布物なし、ソースからのビルドのみ）
については [USAGE.md](USAGE.md) を参照してください。

**English:**

**macOS:**

1. Download the latest `.dmg` from [Releases](../../releases)
2. Mount it and drag `MX68K.app` to `/Applications`
3. On first launch, Gatekeeper may show a warning (right-click → Open)

To build from source, or for the **iOS** target (no pre-built distribution —
build from source only), see [USAGE.md](USAGE.md).

---

## 必要なBIOSファイル / Required BIOS Files

本エミュレータの動作には、実機由来のX68000 BIOS ROMファイルが必要です。**実機から吸い出したものをご用意ください**（本リポジトリには含まれていません）。最低限必要なのは`IPLROM.DAT`・`CGROM.DAT`の2つで、他はいずれも用途に応じた任意ファイルです。

| ファイル | 内容 | サイズ | 必須/任意 |
|------|------|------|------|
| `IPLROM.DAT` | IPL ROM（無印〜XVI） | 131,072 バイト | 必須 |
| `CGROM.DAT` | キャラクタジェネレータROM | 786,432 バイト | 必須 |
| `IPLROM30.DAT` | IPL ROM（X68030・040turbo・060turbo使用時のみ） | 131,072 バイト | 任意 |
| `ROM30.DAT` | X68030用ROM（$FC0000〜$FDFFFF）、対応する`IPLROM30.DAT`と組で使用 | 131,072 バイト | 任意（設定画面「BIOS」タブで明示指定、自動検出されない。X68030/060turboのみ有効、040turboでは使用しない） |
| `SCSIINROM.DAT` | 内蔵SCSI起動用IPL ROM | 8,192 バイト | 任意（内蔵SCSIから起動する場合） |
| `SCSIEXROM.DAT` | 外付けSCSIボード（CZ-6BS1相当）起動用IPL ROM | 8,192 バイト | 任意（外付けSCSIから起動する場合） |

**配置先（既定）:**
```
~/Library/Application Support/MX68K/bios/
```

**English:**

The emulator requires original X68000 BIOS ROM files, obtained from a real machine (they are **not included** in this repository). Only `IPLROM.DAT`/`CGROM.DAT` are strictly required; the rest are optional, depending on which features you use.

| File | Description | Size | Required |
|------|-------------|------|----------|
| `IPLROM.DAT` | IPL ROM (Original–XVI) | 131,072 bytes | Yes |
| `CGROM.DAT` | Character Generator ROM | 786,432 bytes | Yes |
| `IPLROM30.DAT` | IPL ROM (used only for X68030 / 040turbo / 060turbo) | 131,072 bytes | Optional |
| `ROM30.DAT` | X68030 ROM ($FC0000–$FDFFFF), paired with its matching `IPLROM30.DAT` | 131,072 bytes | Optional (set the path explicitly in the BIOS settings tab — not auto-detected; used only on X68030/060turbo, never on 040turbo) |
| `SCSIINROM.DAT` | Internal SCSI boot IPL ROM | 8,192 bytes | Optional (booting from internal SCSI) |
| `SCSIEXROM.DAT` | External SCSI board (CZ-6BS1) boot IPL ROM | 8,192 bytes | Optional (booting from external SCSI) |

**Default location:**
```
~/Library/Application Support/MX68K/bios/
```

---

## 対応ディスクイメージ形式 / Supported Disk Image Formats

| 拡張子 | 形式 | 備考 |
|-----------|--------|-------|
| `.xdf` | X68000 FDイメージ | 標準（human302.xdf 等） |
| `.dim` | DIM形式 | 一般的なFDイメージ形式 |
| `.d88` | D88形式 | PC-8801系と互換 |
| `.hdm` | HDM形式 | |
| `.2hd` | 2HDフロッピーイメージ | |
| `.hdf` | ハードディスクイメージ（SASI） | 設定画面（SASIタブ）からマウント、各行へD&D可 |
| `.hds` | ハードディスクイメージ（SCSI） | 設定画面（SCSIタブ）からマウント、各行へD&D可 |
| `.mos` | MOイメージ | 設定画面（SCSIタブ、ID5固定）からマウント、実行中のライブ交換対応 |
| `.iso` | CD-ROMイメージ（ISO・Mode1） | 設定画面（SCSIタブ、ID6固定）からマウント。CD-DA・CDブートは非対応 |
| `.img` | 汎用イメージ | |
| `.zip` | 圧縮FDイメージ | FD専用、複数イメージ格納時は選択シート表示 |

**English:**

| Extension | Format | Notes |
|-----------|--------|-------|
| `.xdf` | X68000 FD image | Primary target (e.g. human302.xdf) |
| `.dim` | DIM format | Common FD image format |
| `.d88` | D88 format | PC-8801 compatible |
| `.hdm` | HDM format | |
| `.2hd` | 2HD floppy image | |
| `.hdf` | Hard disk image (SASI) | Mount from the SASI settings tab; drag & drop onto each row |
| `.hds` | Hard disk image (SCSI) | Mount from the SCSI settings tab; drag & drop onto each row |
| `.mos` | MO image | Mount from the SCSI settings tab (fixed ID5); live swap while running |
| `.iso` | CD-ROM image (ISO, Mode1) | Mount from the SCSI settings tab (fixed ID6); CD-DA and CD-boot are not supported |
| `.img` | Generic image | |
| `.zip` | Compressed FD image | FD only; a selection sheet appears for multi-image archives |

### ふろっぴU君（実機FDD接続） / FloppyU (Real Floppy Drive Connection)

ディスクイメージの代わりに、**本物のフロッピーディスク**をMX68Kから直接扱う機能です（macOS版のみ）。

- **必要なもの:** TNB製作所製の「ふろっぴU君」本体（実機の5インチFDDをUSB経由でホストPCに接続する専用ユニット）と、それに接続した実機の5インチFDD、USBケーブル。**エミュレータ単体では使えません。** 対応するのはTNB製作所製のふろっぴU君のみです。
- **他のエミュレータとの関係:** TNB製作所は専用の改造版エミュレータ（XM6t ver2.0.6.37 / XEiJ+t ver t23）でふろっぴU君に対応しています（XM6本家・XEiJ本家は非対応）。MX68Kの対応はこれらとは別に、MX68K自身が独自に実装したものです。
- **できること:** 読み取り（ふろっぴU君のドライブからのHuman68k起動を含む）、書き込み、FORMAT。書き込みとFORMATは**既定でオフ**で、設定画面で個別に許可します。
- **主な制限:**
  - 書き込みは通常のHuman68kのファイル操作（COPY等の1セクタ単位の書き込み）が対象です。マルチセクタ書き込みなど一部の書き込み要求は「書込み禁止」エラーで拒否します（XM6t/XEiJ+tはこれらも中継するため、動作に差があります）。
  - 実ディスクを守るため、MX68K独自の安全柵（同じセクタへの異常な連続書き込みの検知、書き込み結果の読み戻し照合など）があります。実機FDCからの通常の書き込みエラー（書込み禁止ディスクの挿入など）はHuman68k側へそのまま伝わり、書き込み機能自体は継続します——安全柵が異常を検知した場合のみ、MX68Kを再起動するまで書き込みを停止します（読み取りは継続できます）。ディスクを交換してすぐに書き込んでも、通常はMX68K側で拒否されません（Human68k自身の媒体交換処理に委ねられます）。ただし、アプリ起動後（ふろっぴU君再接続後）の最初の書き込みの前には、一度ディスクを読んでおく必要があります（FORMATの前には不要です）。
  - FORMATは、標準2HD（1024バイト×8セクタ、物理シリンダ0〜76）と、9SCDRV系の形式（9SCFMT.Xを既定のオプションで実行して作る2HS・2HDE・2HC、物理シリンダ0〜79）へのFORMATに対応します。9SCDRV系の形式は9SCFMT.Xの既定のオプションで作るものだけが対象で、既定以外のオプションや、他のソフトウェアが別のパラメータで出す同種の形式のFORMATは、安全のため拒否します。既にフォーマット済みのディスクであれば、旧形式で記録された媒体（コピープロテクト等）も含め形式を問わず対応し、Human68k付属のFORMAT.X以外のソフトウェア（ゲームのユーザーディスク作成機能など）からのFORMATも受け付けます。未フォーマットのディスクはコード上は対応済みですが、実機での動作確認はまだ行えていません。同じディスクへのFORMATは続けて2回までです（ディスクを入れ直すと再びFORMATできます）。FORMATが途中で止まった場合、装置の状態によっては再起動不要でそのまま次のFORMATへ進められることがあります（装置の状態が分からない場合のみ「FORMAT: 再起動まで停止中」と表示され、その場合はMX68Kの再起動が必要です）。
  - 標準2HDでは物理シリンダ77（C77）はFORMATしません（XEiJ・XM6と同じ。Human68kの2HDはシリンダ0〜76のみを使います）。9SCDRV系の形式はシリンダ0〜79をFORMATします。
  - 9SCFMT の 2HT にも対応しました(ふろっぴU君ファーム 0.81 で確認。配布済みの全版で受信バッファが 16KB)。2HTCPY による 2HT のディスクのコピーは未確認です。9SCFMT.XのZ（2HDE98）の選択には対応していません（不整合なディスクになることがあります）。9SCFMT.X の 2DD9 には、まだ対応していません(フォーマットの後の FAT・ディレクトリの書込みが失敗して止まります)。同じ9SCFMT.Xの実行の中で2枚目の2HDEを作ると拒否されるので、2枚目は9SCFMT.Xを起動し直してから作ってください。2HDEの作成の最後に9SCFMT.Xが出す、シリンダ0の再FORMATは送りません（9SCFMT.Xは気にせず先へ進みます）。2HT へのフォーマットの最後のトラックで書込みが送れなかった場合、そのディスクへの以後の書込みは止まります(ディスクの入替え・次のフォーマット・MX68K の再起動で解除)。このときディスクは IPL・FAT の無い状態になるので、DIR で確かめて、フォーマットし直してください。
  - 9SCDRV のベリファイ(書いた内容の照合)を、実機のふろっぴU君へ中継するようにしました。実機で確認した形式: 2HT・2HS(安全優先・高速の両方の書込みモード)。それ以外の形式(標準 2HD、2HDE、2HC など)でのベリファイは確認中です。
  - 9SCDRVは、ベリファイが合わなかったトラックを、フォーマットし直してから書き直すことがあります。MX68Kは、このフォーマットのし直しをまだ送れません。確認した範囲では書き直しだけで回復しましたが、不一致が続くディスクでは、安全のため、そのドライブへの書込みが止まることがあります。
  - 読込みは、ふろっぴU君の読込みキャッシュのため、既定では実機より速く終わります。設定「実機X68000のドライブの読込みタイミングに近づける」(既定オフ)で、ロード全体の合計時間を実機に近づけられます。これは**部分的な対策の近似**で、計測では実機より平均約9%短く、回ごとに±5%程度のばらつきがあります(原因は未解明)。
  - 書き込み・FORMATの対象には、ゲーム原盤などのディスクも含まれ得ます。大切なディスクは**書込み保護タブ**で保護してください。

設定方法は [USAGE.md](USAGE.md) の「ふろっぴU君」の項を参照してください。

**English:**

This feature lets MX68K work with **real floppy disks** directly, instead of disk images (macOS only).

- **Requirements:** a "FloppyU" (ふろっぴU君) unit made by TNB製作所 — a dedicated unit that connects real 5.25-inch floppy drives to a host computer over USB — plus the real 5.25-inch drives attached to it and a USB cable. **This feature cannot be used with the emulator alone.** Only TNB製作所's FloppyU is supported.
- **Relation to other emulators:** TNB製作所 supports FloppyU in its own modified emulator builds (XM6t ver2.0.6.37 / XEiJ+t ver t23); mainline XM6 and XEiJ do not support it. MX68K's support is a separate, independent implementation of its own.
- **What it can do:** read (including booting Human68k from a FloppyU drive), write, and FORMAT. Writing and FORMAT are **off by default** and are enabled separately in the settings.
- **Main limitations:**
  - Writing covers ordinary Human68k file operations (single-sector writes such as COPY). Some write requests, such as multi-sector writes, are refused with a "write-protected" error (XM6t/XEiJ+t pass these through, so behavior differs).
  - To protect real disks, MX68K adds its own safety checks (abnormal repeated writes to the same sector are detected; written data is verified by reading it back; and more). An ordinary write error reported by the real FDC (such as inserting a write-protected disk) is passed straight through to Human68k, and writing keeps working — writing stops until MX68K is restarted (reading continues to work) only when one of MX68K's own safety checks detects a problem. Writing right after a disk swap is usually not refused by MX68K (it is left to Human68k's own media-change handling). However, after launching the app (or reconnecting FloppyU), the disk must be read once before the first write (this is not needed before FORMAT).
  - FORMAT supports standard 2HD (1024 bytes × 8 sectors, physical cylinders 0–76) and the 9SCDRV formats (2HS, 2HDE, and 2HC as created by running 9SCFMT.X with its default options, physical cylinders 0–79). For the 9SCDRV formats, only those created with 9SCFMT.X's default options are covered; FORMAT requests for these formats with non-default options, or with different parameters from other software, are refused for safety. Any already-formatted real disk is supported regardless of its existing physical format (including copy-protected disks recorded in other formats), and FORMAT requests from software other than Human68k's own FORMAT.X (such as a game's user-disk-creation feature) are also accepted. Unformatted disks are supported in code but have not yet been confirmed on real hardware. The same disk can be formatted at most twice in a row (re-inserting the disk allows formatting again). If FORMAT stops partway, it may be possible to continue with the next FORMAT without restarting, depending on the drive's state (only when the drive's state is unknown does the status show "Formatting: Stopped until restart," which requires restarting MX68K).
  - With standard 2HD, physical cylinder 77 (C77) is not formatted (same as XEiJ and XM6; Human68k 2HD uses only cylinders 0–76). The 9SCDRV formats are formatted on cylinders 0–79.
  - 9SCFMT's 2HT format is also supported (verified with FloppyU firmware 0.81; all released firmware versions have a 16KB receive buffer). Copying 2HT disks with 2HTCPY has not been verified. 9SCFMT.X's Z (2HDE98) option is not supported (it can leave the disk in an inconsistent state). 9SCFMT.X's 2DD9 format is not supported yet (the FAT/directory writes after formatting fail and stop). Creating a second 2HDE disk within the same 9SCFMT.X run is refused, so restart 9SCFMT.X before creating the second one. The re-FORMAT of cylinder 0 that 9SCFMT.X issues at the end of creating a 2HDE disk is not sent (9SCFMT.X simply continues). If a write cannot be sent on the last track while formatting a disk as 2HT, further writes to that disk are stopped (cleared by swapping the disk, starting the next format, or restarting MX68K). The disk is then left without an IPL or FAT, so check it with DIR and format it again.
  - 9SCDRV's verify (comparing the written data) is now passed through to the real FloppyU. Formats verified on real hardware: 2HT and 2HS (in both the Safe and Fast write modes). Verify with other formats (standard 2HD, 2HDE, 2HC, etc.) is still being confirmed.
  - When a verify mismatch occurs, 9SCDRV may re-format that track before rewriting it. MX68K cannot pass this re-format through yet. In our tests the rewrite alone was enough to recover, but with a disk that keeps failing to verify, writing to that drive may be stopped for safety.
  - Because of FloppyU's read cache, reading finishes faster than on real hardware by default. The setting "Approximate real X68000 drive read timing" (off by default) brings the total load time closer to a real X68000. It is a **partial-fix approximation**: in measurements, loading was on average about 9% shorter than on real hardware and varied by about ±5% from run to run (the cause is not yet understood).
  - Writing and FORMAT can also reach disks such as original game disks. Protect important disks with their **write-protect tab**.

See the "FloppyU" section of [USAGE.md](USAGE.md) for setup instructions.

---

## キーボードマッピング / Keyboard Mapping

X68000はJIS配列のキーボードを採用しています。macOSのキーコードをX68000のスキャンコードへマッピングしています。

X68000 uses a JIS keyboard layout. macOS keycodes are mapped to X68000 scan codes.

| X68000キー / X68000 Key | macOSキー / macOS Key |
|-----------|-----------|
| XF1〜XF5 | F6〜F10 |
| SHIFT | Shift |
| CTRL | Control |
| OPT.1 | F11 |
| OPT.2 | F12 |
| HELP | F13 |
| ROLL UP | Page Up（HELPとは別キー / a separate key from HELP） |
| COPY | F14 |
| BREAK | F15 |

---

## ライセンス・法的事項 / License & Legal Notice

本プロジェクトは**GPL-2.0-or-later**の下でソースコードを公開しています
(C68Kを静的リンクしているため)。各コンポーネントの由来・ライセンスは
[LICENSE](LICENSE)・[ATTRIBUTION.md](ATTRIBUTION.md) を、XM6由来コードの
許諾経緯は [NOTICE-THIRD-PARTY.md](NOTICE-THIRD-PARTY.md) を参照してください。

- SHARP純正のBIOS ROMは含まれていません。実機から吸い出したものをご利用ください。
- Human68k自体は2000年にシャープ・ハドソン等により無償配布が許諾されていますが、著作権の移転ではありません。詳細は[許諾条件](http://retropc.net/x68000/software/sharp/license.htm)を参照してください。

**English:**

This project's source code is published under **GPL-2.0-or-later** (it
statically links C68K). See [LICENSE](LICENSE) and
[ATTRIBUTION.md](ATTRIBUTION.md) for the provenance and license of each
component, and [NOTICE-THIRD-PARTY.md](NOTICE-THIRD-PARTY.md) for the XM6
permission.

- Genuine SHARP BIOS ROMs are not included. Dump your own from real hardware.
- Human68k itself was freely released in 2000 by Sharp, Hudson, and other rights holders — this is not a transfer of copyright. See the [license terms](http://retropc.net/x68000/software/sharp/license.htm) (Japanese) for details.

---

## 謝辞 / Acknowledgements

- [px68k](https://github.com/hissorii/px68k) by hissorii — X68000エミュレータコア / X68000 emulator core
- [c68k](https://github.com/kenyahiro/px68k/tree/master/m68000/c68k) by Stephane Dallongeville（Yabause同梱版、kenyahiro氏のpx68kフォーク経由） — MC68000 CPUエミュレータ（ARM64対応） / MC68000 CPU emulator (via kenyahiro's px68k fork, ARM64-compatible)
- [fmgen](http://retropc.net/cisc/m88/) by cisc — FM音源生成ライブラリ / FM sound generator library
- [Musashi](https://github.com/kstenerud/Musashi) by Karl Stenerud — X68030/040turbo/060turbo用CPUエミュレータ / CPU emulator for X68030/040turbo/060turbo
- [mt32emu](https://github.com/munt/munt)（munt） — 内蔵Roland MT-32エミュレーション / built-in Roland MT-32 emulation
- [Nuked-SC55](https://github.com/nukeykt/Nuked-SC55) by nukeykt — 内蔵Roland SC-55エミュレーション / built-in Roland SC-55 emulation
- SoftFloat 2a / M68040 FPSP由来の浮動小数点演算（[Hatari](https://github.com/hatari/hatari)経由） — FPU（68881/68882/68040/060turbo）の浮動小数点処理 / floating-point support for the FPU (68881/68882/68040/060turbo), via Hatari
- [ZIPFoundation](https://github.com/weichsel/ZIPFoundation) — iOS版のZIP展開 / ZIP extraction for the iOS version
- XM6 SASI/SCSI/MO/CD-ROM移植コード（原作者ＰＩ氏の許諾、詳細は[NOTICE-THIRD-PARTY.md](NOTICE-THIRD-PARTY.md)） — SASI/SCSI/MO/CD-ROM実装の一部 / part of the SASI/SCSI/MO/CD-ROM implementation (ported from XM6, by permission of the original author ＰＩ — see [NOTICE-THIRD-PARTY.md](NOTICE-THIRD-PARTY.md))

---

*本プロジェクトは開発中です。 / This project is under active development.*
