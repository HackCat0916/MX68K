<!--
  このファイルは公開リポジトリ（github.com/HackCat0916/MX68K）に
  `USAGE.md` として置く使い方ガイドの下書き。README_public.md と同様、
  開発者向けの内部設計への言及はしない前提で書く。ソースコード一式を
  公開する方針(2026-09)のため、ビルド方法(macOS/iOS)も含む。

  README.md/README_public.md の機能一覧を更新した場合、本ファイルの
  対応箇所（メニュー構成・ショートカット等）も同時に確認すること。

  各節は「日本語 → English」の順で併記する(2026-08-24追加)。
-->

# MX68K 使い方ガイド / Usage Guide

## 0. ビルド方法 / Building from Source

### macOS

1. `MX68K/MX68K.xcodeproj` をXcodeで開き、`MX68K`スキームを選択して実行(⌘R)します。
   コマンドラインの場合: `xcodebuild -project MX68K/MX68K.xcodeproj -scheme MX68K -destination 'platform=macOS'`
2. 必要環境: macOS 13.0以降・Xcode 15.0以降。

### iOS

1. `MX68K-iOS`スキームを選択し、シミュレータまたは実機を実行先に指定して実行(⌘R)します。
2. **実機へインストールする場合**（App Store・Apple Developer Program加入いずれも不要）:
   - iPhone/iPadをUSB（またはWi-Fi）でMacに接続します。
   - Xcodeの「Signing & Capabilities」タブで、Teamに自分のApple ID（無料の
     Personal Team。Xcode → Settings → Accountsで未サインインの場合は
     ここでサインインすると自動的に作成されます）を選択します。
   - 実行先に接続した実機を選び、⌘Rでビルド・署名・インストールします。
   - 初回起動時はiOS側で「信頼されていない開発者」として拒否されます。
     設定 → 一般 → VPNとデバイス管理 で自分のApple IDを選び「信頼」を
     タップしてください。
   - **無料アカウントの署名は7日間で失効します。** 失効後は再度Xcodeから
     実行し直せば再署名されます（Apple側の制約で、MX68K固有の制限では
     ありません）。
3. BIOSファイルの配置: iOS版はファイルシステムへ直接コピーする代わりに、
   設定画面の「BIOS」タブからFilesアプリ経由でIPLROM.DAT/CGROM.DAT等を
   選択します。設定画面はBIOS未設定時には起動時に全画面で表示され、設定後は
   画面上の操作帯にある歯車ボタンから開けます（iOS版にはメニューバーは
   ありません）。選択したファイルはアプリ内のストレージへ自動的にコピー
   されます。
4. 必要環境: iOS 16.0以降、Xcode 15.0以降。

**English:**

### macOS

1. Open `MX68K/MX68K.xcodeproj` in Xcode, select the `MX68K` scheme, and
   run it (⌘R). Command line: `xcodebuild -project MX68K/MX68K.xcodeproj -scheme MX68K -destination 'platform=macOS'`
2. Requirements: macOS 13.0+, Xcode 15.0+.

### iOS

1. Select the `MX68K-iOS` scheme, pick a Simulator or a connected device as
   the run destination, and run it (⌘R).
2. **Installing on a real device** (no App Store or paid Apple Developer
   Program membership required):
   - Connect your iPhone/iPad to your Mac via USB (or Wi-Fi).
   - Under Xcode's "Signing & Capabilities" tab, set Team to your own Apple
     ID (a free "Personal Team" — sign in under Xcode → Settings → Accounts
     first if you haven't; Xcode creates the Personal Team automatically).
   - Select your connected device as the run destination and run (⌘R) —
     Xcode builds, signs, and installs the app.
   - On first launch, iOS will refuse to run the app as an "Untrusted
     Developer". Go to Settings → General → VPN & Device Management, select
     your Apple ID, and tap "Trust".
   - **Free-account signatures expire after 7 days.** After that, just run
     from Xcode again to re-sign — this is an Apple platform limitation, not
     specific to MX68K.
3. BIOS files: instead of copying files directly into the filesystem, the
   iOS build's Settings screen has a "BIOS" tab that opens the Files app to
   pick `IPLROM.DAT`/`CGROM.DAT` etc. The Settings screen appears full-screen
   at launch while BIOS files are not yet configured; afterwards, open it
   with the gear button in the on-screen control bar (the iOS build has no
   menu bar). Selected files are copied into the app's own storage
   automatically.
4. Requirements: iOS 16.0+, Xcode 15.0+.

## 1. BIOSファイルの準備 / BIOS File Setup

MX68Kの動作には、実機由来のX68000 BIOS ROMファイルが必要です（著作権の都合上、本リポジトリには含まれていません）。実機をお持ちの方は吸い出しツール等でご用意ください。最低限必要なのは`IPLROM.DAT`・`CGROM.DAT`の2つで、他は用途に応じた任意ファイルです。

| ファイル | 内容 | サイズ | 必須/任意 |
|------|------|------|------|
| `IPLROM.DAT` | IPL ROM（無印〜XVI） | 131,072 バイト | 必須 |
| `CGROM.DAT` | キャラクタジェネレータROM | 786,432 バイト | 必須 |
| `IPLROM30.DAT` | IPL ROM（X68030・040turbo・060turbo使用時のみ） | 131,072 バイト | 任意 |
| `ROM30.DAT` | X68030用ROM（$FC0000〜$FDFFFF）、対応する`IPLROM30.DAT`と組で使用 | 131,072 バイト | 任意（設定画面「BIOS」タブで明示指定、自動検出されない。X68030/060turboのみ有効、040turboでは使用しない） |
| `SCSIINROM.DAT` | 内蔵SCSI起動用IPL ROM | 8,192 バイト | 任意（内蔵SCSIから起動する場合） |
| `SCSIEXROM.DAT` | 外付けSCSIボード（CZ-6BS1相当）起動用IPL ROM | 8,192 バイト | 任意（外付けSCSIから起動する場合） |

配置先: `~/Library/Application Support/MX68K/bios/`

**English:**

MX68K requires original X68000 BIOS ROM files obtained from a real machine (they are not included in this repository due to copyright). Only `IPLROM.DAT`/`CGROM.DAT` are strictly required; the rest are optional depending on which features you use.

| File | Description | Size | Required |
|------|-------------|------|----------|
| `IPLROM.DAT` | IPL ROM (Original–XVI) | 131,072 bytes | Yes |
| `CGROM.DAT` | Character Generator ROM | 786,432 bytes | Yes |
| `IPLROM30.DAT` | IPL ROM (used only for X68030 / 040turbo / 060turbo) | 131,072 bytes | Optional |
| `ROM30.DAT` | X68030 ROM ($FC0000–$FDFFFF), paired with its matching `IPLROM30.DAT` | 131,072 bytes | Optional (set the path explicitly in the BIOS settings tab — not auto-detected; used only on X68030/060turbo, never on 040turbo) |
| `SCSIINROM.DAT` | Internal SCSI boot IPL ROM | 8,192 bytes | Optional (booting from internal SCSI) |
| `SCSIEXROM.DAT` | External SCSI board (CZ-6BS1) boot IPL ROM | 8,192 bytes | Optional (booting from external SCSI) |

Location: `~/Library/Application Support/MX68K/bios/`

## 2. 初回起動 / First Launch

1. `MX68K.app` を起動します。
2. BIOSファイルが未設定の場合、設定画面が自動的に表示されます。「BIOS」タブでIPL-ROM/CG-ROMのパスを指定してください。
3. BIOS設定が完了すると、エミュレータのメイン画面が表示され、エミュレーションが開始します。

初回はフロッピーディスクが何も挿入されていない状態で起動します。X68000本体だけが起動し、`SASI/SCSI IOCS`のみが動く状態（実機と同じ）になるため、Human68kを起動するには次の手順でディスクイメージをマウントしてください。

**English:**

1. Launch `MX68K.app`.
2. If the BIOS files are not yet configured, the settings screen opens automatically. Specify the IPL-ROM/CG-ROM paths under the "BIOS" tab.
3. Once BIOS setup is complete, the main emulator screen appears and emulation starts.

On first launch, no floppy disk is inserted. Only the X68000 hardware boots, with just `SASI/SCSI IOCS` running (identical to a real machine). To boot Human68k, mount a disk image using the steps below.

## 3. ディスクイメージのマウント / Mounting Disk Images

### フロッピーディスク（FDD0/FDD1） / Floppy Disks (FDD0/FDD1)

以下のいずれかの方法でマウントできます。

- **ドラッグ&ドロップ** — ディスクイメージをエミュレータウィンドウにドロップ（FDD0が空ならFDD0へ、埋まっていればFDD1へ自動マウント）
- **ツールバー** — 上部のフォルダアイコンからファイル選択
- **File メニュー** — 「FD ドライブ (FD0)」/「FD ドライブ (FD1)」→「挿入…」（書込み禁止の状態でマウントする場合は「挿入(書込禁止)…」）

対応形式: `.xdf` `.dim` `.d88` `.hdm` `.2hd` `.img` `.zip`（複数イメージを含むzipはマウント時に選択シートが表示されます）

イジェクトはツールバーのイジェクトボタン、または File メニューから行えます。南京錠アイコンで書込み禁止（ライトプロテクト）の切り替えも可能です。

**FD2/FD3（外付けFDDユニット）:** 設定画面の「Hardware」タブで「外付け FDD ユニット(ドライブ 2 / 3)」をオンにし、「適用」後にハードリセット（⌘R）すると、FD2/FD3の2台が追加されます（実機で外付けFDDユニットを接続した状態に相当し、オフのときはHuman68kにC:/D:ドライブが現れません）。FD2/FD3の挿入・イジェクトは File メニューの「FD ドライブ (FD2)」/「FD ドライブ (FD3)」からのみ行えます（ツールバー・ドラッグ&ドロップは FD0/FD1 のみ対応）。

**アクセスタイミング:** ディスクイメージ使用時のシーク・回転待ち・シーク後の整定待ち・FORMATにかかる時間は、既定で実機X68000のドライブに近づけてあります。そのため、読込みやFORMATは実機と同じくらいの時間がかかります（以前のバージョンより遅くなります）。速さを優先する場合は、設定画面「Hardware」タブの「高速化オプション」にある「FD アクセス高速化」をオンにしてください。オンのときはこれらの待ち時間を入れません（即時反映）。なお、ディスクの回転タイミングを利用するコピープロテクトを持つソフトでは、「FD アクセス高速化」をオンにすると動作が変わることがあります。

**アクセス音:** 設定画面「Audio」タブの「FDDアクセス音」をオンにすると（既定オフ）、ディスクイメージへのアクセス時に、実機X68000のドライブの録音をもとにしたモーター音・シーク音・リキャリブレート音が鳴ります。ふろっぴU君のドライブでは鳴りません。

**English:**

You can mount a floppy disk image in any of the following ways:

- **Drag & Drop** — drop a disk image onto the emulator window (mounts to FDD0 if empty, otherwise FDD1)
- **Toolbar** — use the folder icon at the top to choose a file
- **File menu** — "FD Drive (FD0)" / "FD Drive (FD1)" → "Insert…" (use "Insert (Write-Protected)…" to mount it write-protected)

Supported formats: `.xdf` `.dim` `.d88` `.hdm` `.2hd` `.img` `.zip` (a selection sheet appears when mounting a zip containing multiple images).

Eject via the toolbar's eject button or the File menu. The padlock icon toggles write protection.

**FD2/FD3 (external FDD unit):** turn on "External FDD Unit (drives 2 and 3)" in the "Hardware" settings tab, press "Apply", then perform a hard reset (⌘R) to add two more drives, FD2/FD3 (this corresponds to attaching an external FDD unit to a real machine; when it is off, Human68k shows no C:/D: drive). FD2/FD3 can be inserted/ejected only from the File menu's "FD Drive (FD2)" / "FD Drive (FD3)" (the toolbar and drag & drop support FD0/FD1 only).

**Access timing:** when using disk images, seek, rotational wait, post-seek settling, and FORMAT times are brought close to a real X68000 drive by default. As a result, reading and FORMAT take about as long as on real hardware (slower than in earlier versions). If you prefer speed, turn on "Fast FD Access" in the "Speed-up Options" section of the "Hardware" settings tab; while it is on, these waits are not inserted (applies immediately). Note that for software with copy protection that relies on disk rotation timing, turning on "Fast FD Access" may change its behavior.

**Access sound:** turning on "FDD Access Sound" in the "Audio" settings tab (off by default) plays motor, seek, and recalibrate sounds based on recordings of a real X68000 drive when a disk image is accessed. These sounds are not played for FloppyU drives.

### ふろっぴU君（実機5インチFDD） / FloppyU (Real 5.25-inch Floppy Drives)

TNB製作所製の「ふろっぴU君」をUSBで接続すると、実機の5インチFDDに入れた本物のフロッピーディスクを、ディスクイメージの代わりにMX68Kから読み書きできます（**macOS版のみ**）。ふろっぴU君本体と実機の5インチFDDが必要で、エミュレータ単体では使えません。対応するのはTNB製作所製のふろっぴU君のみです。

**設定手順:**

1. ふろっぴU君（実機FDDを接続済み）をMacにUSBで接続します。
2. 設定画面（⌘,）の「Hardware」タブを開きます。「機種設定」欄の「ふろっぴU君: 検出済み」の表示で接続を確認できます（未接続なら「ふろっぴU君: 未検出」）。
3. 「ふろっぴU君を利用する」をオンにします。
4. 「ふろっぴU君の割当てドライブ」で、ふろっぴU君の2台のドライブをエミュレータのどのドライブとして使うかを選びます。
   - 「ドライブ0と1」— FD0/FD1として使います。この場合、本物のフロッピーディスクからHuman68kを起動できます。
   - 「ドライブ2と3」— FD2/FD3として使います。上の「外付け FDD ユニット(ドライブ 2 / 3)」もオンにする必要があります（オフのままではふろっぴU君は動作しません）。
5. 書き込みも行う場合は「ふろっぴU君のディスクへの書込みを許可する」をオンにします（既定オフ。書き込みは実際のフロッピーディスクに対して行われます）。
6. FORMATも行う場合は、さらに「ふろっぴU君のディスクのFORMATを許可する」をオンにします（既定オフ。書き込み許可がオンのときだけ選べます）。
7. 「適用」を押し、ハードリセット（⌘R）すると反映されます。

ふろっぴU君の利用中は、割当てたドライブにマウントしていたディスクイメージの代わりに、ふろっぴU君のドライブが使われます。現在の状態は同じ欄の「書込み: オン/オフ」「FORMAT: オン/オフ」の表示で確認できます。

**使い方と注意:**

- ディスクの読み書きは、通常どおりHuman68kから行います（`DIR`、`COPY`、`FORMAT.X`など）。
- ディスクを交換してすぐに書き込んでも、通常はMX68K側で拒否されません（Human68k自身の媒体交換処理に委ねられます）。ただし、アプリ起動後（ふろっぴU君再接続後）の最初の書き込みの前には、一度ディスクを読んでおく必要があります（FORMATの前には不要です）。「書込み禁止」エラーが出たら「中止」を選び、そのドライブで`DIR`を実行してから操作をやり直してください。それでも出る場合は、安全のため書き込みが停止しています（表示が「書込み: 再起動まで停止中」）。MX68Kを再起動してください。
- マルチセクタ書き込みなど一部の書き込み要求は、安全のため「書込み禁止」エラーで拒否します。
- **読込みの速さについて:** ふろっぴU君は読込みキャッシュを持っており、ほとんどのセクタをキャッシュからすぐに返します。そのため、ふろっぴU君経由の読込みは既定で実機X68000より速く終わります(ある場面の計測では、実機148秒に対して約118秒)。「実機X68000のドライブの読込みタイミングに近づける」をオンにすると(既定オフ。「適用」→ハードリセット⌘Rで反映)、ディスクの回転待ちを見積もって読込みの完了を遅らせ、**ロード全体の合計時間**を実機に近づけます。
  - これは**近似**です。セクタ1つ1つのタイミングを実機どおりにするものではなく、オンにしても大半のセクタはふろっぴU君の速さのまま返ります。
  - 計測した場面では、合計時間は実機より平均で約9%短く、回ごとに±5%程度のばらつきがありました(原因は未解明)。
  - 現時点では**部分的な対策(調整中)**です。今後のバージョンで挙動が変わる可能性があります。オフにすると、従来どおりの動作(XEiJ+t・XM6tと同じ)になります。
- FORMATは、標準2HD（1024バイト×8セクタ、物理シリンダ0〜76）と、9SCDRV系の形式（9SCFMT.Xを既定のオプションで実行して作る2HS・2HDE・2HC、物理シリンダ0〜79）へのFORMATに対応します。9SCDRV系の形式は9SCFMT.Xの既定のオプションで作るものだけが対象で、既定以外のオプションや、他のソフトウェアが別のパラメータで出す同種の形式のFORMATは、安全のため拒否します。既にフォーマット済みのディスクであれば、旧形式で記録された媒体（コピープロテクト等）も含め形式を問わず対応し、Human68k付属のFORMAT.X以外のソフトウェア（ゲームのユーザーディスク作成機能など）からのFORMATも受け付けます（未フォーマットのディスクはコード上は対応済みですが、実機での動作確認はまだ行えていません）。同じディスクへのFORMATは続けて2回まで（ディスクを入れ直すと再びFORMATできます）。標準2HDでは物理シリンダ77はFORMATしません（XEiJ・XM6と同じ）。FORMATが途中で止まった場合、装置の状態によっては再起動不要でそのまま次のFORMATへ進めることがあります（ディスクが途中まで初期化されている可能性があります）。装置の状態が分からない場合のみ「FORMAT: 再起動まで停止中」と表示されるので、その場合はMX68Kを再起動してください。
- 9SCFMT の 2HT にも対応しました(ふろっぴU君ファーム 0.81 で確認。配布済みの全版で受信バッファが 16KB)。2HTCPY による 2HT のディスクのコピーは未確認です。9SCFMT.XのZ（2HDE98）の選択には対応していません（不整合なディスクになることがあります）。9SCFMT.X の 2DD9 には、まだ対応していません(フォーマットの後の FAT・ディレクトリの書込みが失敗して止まります)。同じ9SCFMT.Xの実行の中で2枚目の2HDEを作ると拒否されるので、2枚目は9SCFMT.Xを起動し直してから作ってください。2HDEの作成の最後に9SCFMT.Xが出す、シリンダ0の再FORMATは送りません（9SCFMT.Xは気にせず先へ進みます）。2HT へのフォーマットの最後のトラックで書込みが送れなかった場合、そのディスクへの以後の書込みは止まります(ディスクの入替え・次のフォーマット・MX68K の再起動で解除)。このときディスクは IPL・FAT の無い状態になるので、DIR で確かめて、フォーマットし直してください。
- 9SCDRV のベリファイ(書いた内容の照合)を、実機のふろっぴU君へ中継するようにしました。実機で確認した形式: 2HT・2HS(安全優先・高速の両方の書込みモード)。それ以外の形式(標準 2HD、2HDE、2HC など)でのベリファイは確認中です。
- 書き込み・FORMATの対象には、ゲーム原盤などのディスクも含まれ得ます。大切なディスクは書込み保護タブで保護してください。また、アクセス中にディスクを取り出さないでください。

**English:**

Connect TNB製作所's "FloppyU" (ふろっぴU君) over USB to read and write real floppy disks in real 5.25-inch drives from MX68K, instead of disk images (**macOS only**). It requires the FloppyU unit and real 5.25-inch drives — it cannot be used with the emulator alone. Only TNB製作所's FloppyU is supported.

**Setup:**

1. Connect the FloppyU (with its real floppy drives attached) to your Mac over USB.
2. Open the "Hardware" tab of the settings window (⌘,). In the "Machine Configuration" section, "FloppyU: Detected" confirms the connection ("FloppyU: Not detected" if it is not connected).
3. Turn on "Use FloppyU".
4. Under "FloppyU drives", choose which emulator drives the FloppyU's two drives act as:
   - "Drives 0 and 1" — they act as FD0/FD1. In this case you can boot Human68k from a real floppy disk.
   - "Drives 2 and 3" — they act as FD2/FD3. "External FDD Unit (drives 2 and 3)" above must also be on (FloppyU stays inactive until it is).
5. To write as well, turn on "Allow writing to FloppyU disks" (off by default; writes go to the real floppy disk).
6. To FORMAT as well, also turn on "Allow FORMAT on FloppyU disks" (off by default; available only while writing is allowed).
7. Press "Apply", then perform a hard reset (⌘R) for the changes to take effect.

While FloppyU is in use, the assigned drives use the FloppyU drives instead of any disk images mounted on them. The "Writing: On/Off" and "Formatting: On/Off" lines in the same section show the current state.

**Usage notes:**

- Read and write disks from Human68k as usual (`DIR`, `COPY`, `FORMAT.X`, etc.).
- Writing right after a disk swap is usually not refused by MX68K (it is left to Human68k's own media-change handling). However, after launching the app (or reconnecting FloppyU), the disk must be read once before the first write (this is not needed before FORMAT). If Human68k reports a write-protect (書込み禁止) error, choose "中止" (Abort), run `DIR` on that drive, and retry. If the error persists, writing has been stopped for safety (the status shows "Writing: Stopped until restart") — restart MX68K.
- Some write requests, such as multi-sector writes, are refused with a "write-protected" error for safety.
- **About read speed:** FloppyU has a read cache and returns most sectors from it immediately, so reading through FloppyU finishes faster than on a real X68000 by default (in one measured scene, about 118 seconds versus 148 seconds on a real machine). Turning on "Approximate real X68000 drive read timing" (off by default; takes effect after "Apply" and a hard reset ⌘R) estimates the disk's rotation delays and holds back read completion, bringing the **total load time** closer to a real X68000.
  - This is an **approximation**. It does not reproduce the timing of each individual sector, and even when it is on, most sectors are still returned at FloppyU's own speed.
  - In the measured scene, the total time was on average about 9% shorter than on real hardware, and varied by about ±5% from run to run (the cause is not yet understood).
  - This is currently a **partial fix that is still being tuned**, and its behavior may change in future versions. When it is off, MX68K behaves as before (the same as XEiJ+t and XM6t).
- FORMAT supports standard 2HD (1024 bytes × 8 sectors, physical cylinders 0–76) and the 9SCDRV formats (2HS, 2HDE, and 2HC as created by running 9SCFMT.X with its default options, physical cylinders 0–79). For the 9SCDRV formats, only those created with 9SCFMT.X's default options are covered; FORMAT requests for these formats with non-default options, or with different parameters from other software, are refused for safety. Any already-formatted real disk is supported regardless of its existing physical format (including copy-protected disks recorded in other formats), and FORMAT requests from software other than Human68k's own FORMAT.X (such as a game's user-disk-creation feature) are also accepted (unformatted disks are supported in code but have not yet been confirmed on real hardware). The same disk can be formatted at most twice in a row (re-inserting the disk allows formatting again). With standard 2HD, physical cylinder 77 is not formatted (same as XEiJ and XM6). If FORMAT stops partway, depending on the drive's state it may be possible to continue with the next FORMAT without restarting (the disk may be partially formatted). Only when the drive's state is unknown does the status show "Formatting: Stopped until restart" — in that case, restart MX68K.
- 9SCFMT's 2HT format is also supported (verified with FloppyU firmware 0.81; all released firmware versions have a 16KB receive buffer). Copying 2HT disks with 2HTCPY has not been verified. 9SCFMT.X's Z (2HDE98) option is not supported (it can leave the disk in an inconsistent state). 9SCFMT.X's 2DD9 format is not supported yet (the FAT/directory writes after formatting fail and stop). Creating a second 2HDE disk within the same 9SCFMT.X run is refused, so restart 9SCFMT.X before creating the second one. The re-FORMAT of cylinder 0 that 9SCFMT.X issues at the end of creating a 2HDE disk is not sent (9SCFMT.X simply continues). If a write cannot be sent on the last track while formatting a disk as 2HT, further writes to that disk are stopped (cleared by swapping the disk, starting the next format, or restarting MX68K). The disk is then left without an IPL or FAT, so check it with DIR and format it again.
- 9SCDRV's verify (comparing the written data) is now passed through to the real FloppyU. Formats verified on real hardware: 2HT and 2HS (in both the Safe and Fast write modes). Verify with other formats (standard 2HD, 2HDE, 2HC, etc.) is still being confirmed.
- Writing and FORMAT can also reach disks such as original game disks. Protect important disks with their write-protect tab, and do not eject a disk while it is being accessed.

### ハードディスク（SASI/SCSI）・MO・CD-ROM / Hard Disks (SASI/SCSI), MO, CD-ROM

これらは設定画面（⌘,）の各タブから設定します。メイン画面へのドラッグ&ドロップは受け付けません（実機の構造上、フロッピーとは別の仕組みのため）が、**各タブ内のディスク行へは直接ドラッグ&ドロップでマウントできます**。

| タブ | 内容 |
|---|---|
| SASI | SASI HDD（最大8台）。無印〜PRO世代のマシン構成で使用 |
| SCSI | 内蔵SCSI HDD・外付けSCSI・**MOドライブ（ID5固定）**・**CD-ROMドライブ（ID6固定、`.iso`イメージ、Mode1のみ）** |

MOおよびCD-ROMをゲスト側から利用するには、`SUSIE.X`等のサードパーティ製SCSIデバイスドライバをゲスト側のディスクに用意し、常駐させる必要があります（実機と同じ仕様で、純正BIOSにはMO/CD-ROM用のブロックデバイスドライバが含まれていません）。MO・CD-ROMともライブ媒体交換（実行中の挿抜）に対応していますが、CD-ROMは音声トラック(CD-DA)およびCDブートには対応していません。

新規の空FD/SASI HDD/SCSI HDD/MOイメージは、**Tools メニュー → Create Image** から作成できます（CD-ROMは読み取り専用メディアのため対象外です）。

**English:**

These are configured from the corresponding tabs in the settings window (⌘,). Drag & drop onto the main window is not supported for these (a real X68000 handles them through a different mechanism than floppies), but **you can drag & drop directly onto the disk row inside each settings tab**.

| Tab | Contents |
|---|---|
| SASI | SASI HDDs (up to 8). Used on the Original–PRO generation machine configurations |
| SCSI | Internal SCSI HDD, external SCSI, **MO drive (fixed ID5)**, **CD-ROM drive (fixed ID6, `.iso` image, Mode1 only)** |

To use MO or CD-ROM from the guest side, a third-party SCSI device driver such as `SUSIE.X` must be present and resident on a guest disk (this matches real hardware — the genuine BIOS does not include a block-device driver for MO/CD-ROM). Both MO and CD-ROM support live media swap (insert/eject while running), but CD-ROM does not support audio tracks (CD-DA) or CD-boot.

New blank FD/SASI HDD/SCSI HDD/MO images can be created from **Tools menu → Create Image** (CD-ROM is excluded, as it is a read-only medium).

## 4. 基本操作 / Basic Operation

### ツールバー・ステータスバー / Toolbar & Status Bar

ウィンドウ上部にリセット（ハード/ソフト）・Interrupt（NMI相当）・FDDの各種操作ボタンがあります。下部のステータスバーには実行速度・CPUクロック・メモリ容量・FDD/HDDのアクセスランプ・TIMER-LEDなどが表示されます。

ステータスバー右端には電源ランプと電源ボタンがあります。電源ボタンを押すと、実機の電源OFFに近い形で約4秒かけて画面が暗転し（その間は電源ランプが点滅）、エミュレーションが停止します（ランプは赤）。もう一度押すと電源ONとなり、コールドブートします。また、ゲストソフト側からソフトウェアで電源OFFが要求された場合も自動的に検出し、電源ボタンを押したときと同じ電源OFF処理を行います。

**English:**

The top of the window has buttons for reset (hard/soft), Interrupt (NMI equivalent), and various FDD operations. The status bar at the bottom shows execution speed, CPU clock, memory size, FDD/HDD access lamps, the TIMER-LED, and more.

The right end of the status bar has a power lamp and a power button. Pressing the power button approximates a real machine's power-off: the screen fades to black over about 4 seconds (the power lamp blinks meanwhile), then emulation stops (the lamp turns red). Press it again to power on with a cold boot. A software power-off request from the guest is also detected automatically and handled the same way as pressing the power button.

### キーボードショートカット / Keyboard Shortcuts

| 操作 | ショートカット |
|------|------|
| ハードリセット | ⌘R |
| ソフトリセット | ⌘⇧R |
| Interrupt（NMI） | ⌘⇧N |
| 一時停止 | ⌘P |
| ターボ切替 | ⌘⇧T |
| スクリーンショット | ⌘S（保存先: `~/Pictures/MX68K/`、設定変更可） |
| ステートセーブ | ⌘⌥S |
| ステートロード | ⌘⌥O |
| クイックセーブ | ⌘⇧S（`~/Documents/MX68K/states/`へファイル名を自動で付けて即保存） |
| クイックロード | ⌘⇧O（直近に保存したステートを即読込） |
| 録画開始/停止 | ショートカットなし（Emulator メニューの「録画開始」/「録画停止」、保存先: `~/Movies/MX68K/`、設定変更可） |
| 設定を開く | ⌘, |
| フルスクリーン切替 | ^⌘F |
| 表示倍率 1x / 1.5x / 2x | ⌘1 / ⌘2 / ⌘3 |
| ソフトウェアキーボード | ⌘⌥K（通常キーは押し続けるとキーリピート） |
| マウスキャプチャ切替 | ⌘⌥M |

X68000本体はJIS配列キーボードを採用しているため、macOSのキーとX68000のキーの対応が一部異なります。主な対応は以下のとおりです（設定画面の「Input」タブでさらに個別リマップも可能）。

| X68000キー | macOSキー |
|-----------|-----------|
| XF1〜XF5 | F6〜F10 |
| HELP | F13 |
| ROLL UP | Page Up（HELPとは別キー） |
| COPY | F14 |
| BREAK | F15 |

**English:**

| Action | Shortcut |
|------|------|
| Hard reset | ⌘R |
| Soft reset | ⌘⇧R |
| Interrupt (NMI) | ⌘⇧N |
| Pause | ⌘P |
| Toggle turbo | ⌘⇧T |
| Screenshot | ⌘S (saved to `~/Pictures/MX68K/`, configurable) |
| State save | ⌘⌥S |
| State load | ⌘⌥O |
| Quick save | ⌘⇧S (saves instantly to `~/Documents/MX68K/states/` with an auto-generated file name) |
| Quick load | ⌘⇧O (instantly loads the most recently saved state) |
| Start/stop recording | No shortcut ("Start Recording" / "Stop Recording" in the Emulator menu; saved to `~/Movies/MX68K/`, configurable) |
| Open settings | ⌘, |
| Toggle fullscreen | ^⌘F |
| Display scale 1x / 1.5x / 2x | ⌘1 / ⌘2 / ⌘3 |
| Software keyboard | ⌘⌥K (regular keys repeat while held down) |
| Toggle mouse capture | ⌘⌥M |

The X68000 uses a JIS keyboard layout, so some macOS keys map differently to X68000 keys. The main mappings are below (further individual remapping is available under the "Input" tab in settings):

| X68000 Key | macOS Key |
|-----------|-----------|
| XF1–XF5 | F6–F10 |
| HELP | F13 |
| ROLL UP | Page Up (a separate key from HELP) |
| COPY | F14 |
| BREAK | F15 |

### ゲームパッド / Gamepad

設定画面の「Input」タブから、ポート1/ポート2へ接続するコントローラを個別に選択できます。標準2ボタンに加え、CPSF-MD（6ボタン）・マジカルパッド（4ボタン）・XPD-1LR（リブルラブル・クレイジークライマー専用、左右に十字キーがあるパッド相当。左スティック＝1つ目の十字キー、右スティック＝2つ目の十字キー）のプロファイルにも対応しています。

**English:**

From the "Input" tab in settings, you can individually choose the controller connected to Port 1 / Port 2. In addition to the standard 2-button pad, CPSF-MD (6-button), Magical Pad (4-button), and XPD-1LR (for Libble Rabble and Crazy Climber, which use a pad with two separate D-pads — the left stick drives the first D-pad, the right stick drives the second) profiles are supported.

### じょいぽーとU君（X68000用コントローラ） / JoyPortU (X68000 Controllers)

TNB製作所製の「じょいぽーとU君」をUSBで接続すると、X68000用のコントローラをMX68Kで使えます（**macOS版のみ**）。

**必要な物:**

- じょいぽーとU君の本体と、MacにつなぐUSBケーブル
- X68000用のコントローラ（普通のパッド、またはサイバースティック）

**設定手順:**

1. コントローラをじょいぽーとU君に挿し、じょいぽーとU君をMacにUSBで接続します。
2. 設定画面（⌘,）の「Input」タブを開きます。「じょいぽーとU君: 検出済み」と出れば、Macが見つけています。
3. 「じょいぽーとU君を使う」をオンにします（既定オフ）。
4. 「モード」を選びます（下の表）。
5. ハードリセット（⌘R）します。「接続済み(Notifyモード)」または「接続済み(Commandモード)」と出れば、使えます。

**モードの選び方:**

| モード | 使う時 |
|---|---|
| Notify(普通のパッド) | 普通のパッドを使う時（既定） |
| Command(サイバースティック) | サイバースティックに対応したゲームを、サイバースティックで遊ぶ時。スティックの切替は**アナログ側**にします |

- モードは自動では切り替わりません。コントローラやゲームに合わせて選び、⌘Rしてください。
- モードを切り替えると、つなぎ直しに約5秒かかります。その間は「接続中…」と出ます。
- サイバースティックで遊ぶ時は、ゲームをスティックのボタンで始めてください。始めた機器が操作に使われるゲームでは、キーボードで始めるとスティックが使われません。
- 接続中は、このMacに接続したゲームコントローラは、X68000のジョイスティックポートには使われません。

**つながらない時:**

- 「見つかりません」— USBケーブルを確かめ、⌘Rします。
- 「接続に失敗しました」— じょいぽーとU君を使っている他のアプリを終了し、⌘Rします。モードを替えてすぐMX68Kを閉じて開き直した時にも出ることがあります。その時も⌘Rします。それでもだめなら、USBを挿し直してから⌘Rします。
- 「返事がありません」— 自動でつなぎ直しています（最長約3分）。そのままお待ちください。
- 「ハードリセットまで停止中」— ⌘Rします。それでもだめなら、USBを挿し直してから⌘Rします。

**確かめた範囲（2026年12月）:**

じょいぽーとU君1台（ファームウェア v2.40）で、少ない回数を確かめました。

- 普通のパッド（Notify、ポート1）: ゲームを、方向キーとボタンで操作できました。X68000（16MHz）はv1.25で、X68000（10MHz）とX68030（25MHz）は、それより前の開発中の版で確かめました。
- サイバースティック（Command、ポート1）: 対応したゲームを操作できました。X68000（10MHz）で確かめました。
- NotifyとCommandの切り替え（両方向）と、CommandのままMX68Kを開き直してつながることも確かめました。
- 次のことは、まだ確かめていません:
  - 普通のパッドを「Command」で使うこと
  - ポート2、上に書いた以外の機種・クロック、ほかのじょいぽーとU君
  - 「Notify」のままMX68Kを開き直すこと

**English:**

Connect TNB製作所's "JoyPortU" (じょいぽーとU君) over USB to use X68000 controllers with MX68K (**macOS only**).

**What you need:**

- A JoyPortU unit and a USB cable to connect it to your Mac
- An X68000 controller (a standard pad or the CyberStick)

**Setup:**

1. Plug the controller into the JoyPortU, and connect the JoyPortU to your Mac over USB.
2. Open the "Input" tab of the settings window (⌘,). "JoyPortU: Detected" means your Mac has found it.
3. Turn on "Use JoyPortU" (off by default).
4. Choose the "Mode" (see the table below).
5. Perform a hard reset (⌘R). When "Connected (Notify mode)" or "Connected (Command mode)" appears, it is ready.

**Choosing a mode:**

| Mode | When to use it |
|---|---|
| Notify (standard pads) | For standard pads (the default) |
| Command (CyberStick) | For playing games that support the CyberStick with a CyberStick. Set the stick's switch to **analog** |

- The mode does not switch automatically. Choose it to suit the controller and the game, then press ⌘R.
- Switching modes takes about 5 seconds to reconnect. "Connecting" is shown meanwhile.
- When playing with the CyberStick, start the game with a button on the stick. In games that use whichever device started the game, starting from the keyboard means the stick is not used.
- While JoyPortU is connected, game controllers connected to this Mac are not used for the X68000 joystick ports.

**If it does not connect:**

- "Not found" — check the USB cable, then press ⌘R.
- "Connection failed" — quit other apps that are using JoyPortU, then press ⌘R. This can also appear if you change the mode and then immediately quit and reopen MX68K; press ⌘R in that case too. If it still fails, unplug and replug the USB cable, then press ⌘R.
- "No reply" — MX68K is reconnecting automatically (up to about 3 minutes). Please wait.
- "Stopped until hard reset" — press ⌘R. If it still fails, unplug and replug the USB cable, then press ⌘R.

**What has been tested (December 2026):**

Tested a small number of times with one JoyPortU (firmware v2.40).

- Standard pad (Notify, port 1): games could be played with the D-pad and buttons. This was confirmed on an X68000 (16 MHz) with v1.25, and on an X68000 (10 MHz) and an X68030 (25 MHz) with earlier development versions.
- CyberStick (Command, port 1): games that support it could be played, on an X68000 (10 MHz).
- Switching between Notify and Command (in both directions), and reopening MX68K with "Command" still selected, were also confirmed.
- Not tested yet:
  - Using a standard pad in "Command"
  - Port 2, models and clock speeds other than those above, and other JoyPortU units
  - Reopening MX68K with "Notify" selected

### MIDI出力遅延 / MIDI Output Delay

設定画面「Audio」タブでMIDIボード（CZ-6BM1）をオンにすると表示される「出力遅延」で、MIDIデータを送り出すタイミングを遅らせる時間を0〜1000msの範囲で1ms単位で調整できます（「適用」で反映）。新しく設定を作成した場合の既定値は65ms（内蔵MT-32音源に合わせた値）です。既に設定を保存している場合は、保存されている値がそのまま使われます（以前のバージョンの既定値は0msでした。必要に応じて変更してください）。

**English:**

When the MIDI board (CZ-6BM1) is turned on in the "Audio" settings tab, the "Output Delay" setting appears. It sets how long MIDI data output is delayed, from 0 to 1000 ms in 1 ms steps (applied with "Apply"). The default for newly created settings is 65 ms (a value suited to the internal MT-32 synthesizer). If you have already saved your settings, the saved value continues to be used (earlier versions defaulted to 0 ms; change it if needed).

## 5. iOS版の操作 / Operating the iOS Version

iOS版にはメニューバー・キーボードショートカットが無く、画面上の操作帯と設定画面から操作します。

### 操作帯 / Control Bar

縦向きでは画面上部に操作ボタン、下部に状態表示（CPU・メモリ・実行速度・FD0/FD1/HDDのアクセスランプ）が並びます。横向きなど左右に十分な余白がある場合は、左側に操作ボタン、右側に状態表示が縦に並びます。操作ボタンは左（上）から次の順です。

| ボタン | 動作 |
|---|---|
| ハードリセット | 確認ダイアログの後にハードリセット |
| ソフトリセット | 即時にソフトリセット |
| Interrupt | NMI相当（即時実行） |
| 一時停止/再開 | エミュレーションの一時停止・再開 |
| FD0… / FD1… | 「選択…」でFilesアプリからディスクイメージを選んでマウント、「取り出し」でイジェクト、「Write Protect」で書込み禁止の切替(状態表示にロックマーク表示) |
| ステート | 「ステートを保存」で即時保存、「ステートを読込…」で保存済み一覧を表示 |
| ソフトウェアキーボード | 画面下部のソフトウェアキーボードの表示/非表示（画面幅が足りる場合のみ表示） |
| 仮想パッド | 仮想パッドの表示/非表示 |
| タッチマウス | タッチマウスの有効/無効 |
| 歯車 | 設定画面を開く |

### タッチ操作・キーボード / Touch Controls & Keyboard

- **仮想パッド** — 画面上のジョイスティックとトリガーボタンでジョイスティック入力を行います。画面幅が選択中のトリガーボタンのサイズに対して足りない場合（iPhone縦向きでサイズを大きくしたときなど）は表示されません。
- **タッチマウス** — 有効にすると画面全体がトラックパッドになります（1本指ドラッグ=マウス移動、1本指タップ=左クリック、2本指タップ=右クリック）。タッチマウスが有効な間は仮想パッドは表示されません。
- **ソフトウェアキーボード** — iPadやiPhone横向きなど、十分な画面幅がある場合に画面下部へ重ねて表示できます。通常キーは押し続けるとキーリピートします。
- **縦向きの表示** — iPhone・iPadを縦に持つと、ゲーム画面は上寄りの、画面上のメニューを開いても重なりにくい位置に出ます。iPadのソフトウェアキーボードは、状態表示の1行上に出ます。確かめたのはiPad mini 1台で、iPhoneの実機ではまだ確かめていません。iOSの文字サイズを大きくしていると、ゲーム画面がメニューや状態表示に重なることがあります。
- **物理キーボード** — Bluetooth等で接続したハードウェアキーボードから入力できます（押し続けるとキーリピートします）。

仮想パッドの不透明度・トリガーボタンのサイズ（Small/Medium/Large）・A/Bボタンの連射（オートファイア）・A/Bボタンの入れ替え、およびソフトウェアキーボードの不透明度は、設定画面「Hardware」タブの「タッチ操作」セクションで変更できます（即時反映）。

### 設定画面 / Settings

iOS版の設定画面は **General / BIOS / Hardware / Audio / SASI / SCSI** の6タブ構成です（macOS版にある Input / Windrv タブはありません。iOS版の General タブにはデバッグログのオン/オフのみがあります）。macOS版では Emulator メニュー（⌘⇧T）で行うターボのON/OFFは、iOS版では「Hardware」タブの「高速化オプション」にあるボタンで切り替えます。設定の変更は「適用」で反映されます。

### ディスクイメージ / Disk Images

- **フロッピー（FD0/FD1）** — 操作帯の「FD0…」/「FD1…」→「選択…」でFilesアプリからイメージを選びます。選択したファイルはアプリ内のストレージへコピーされてからマウントされます。`.zip`を選ぶと中のFDイメージを展開してマウントします（複数イメージを含む場合は選択シートが表示されます）。
- **HDD（SASI/SCSI）・MO・CD-ROM** — 設定画面の「SASI」/「SCSI」タブで選択します。大容量イメージのコピーを避けるため、これらは**アプリ内へコピーせず、選択した元の場所のファイルを直接参照**します（参照情報はアプリ再起動後も保持されます）。そのため、マウント中は元のファイルを移動・削除しないでください。

### ステートセーブ/ロード / State Save & Load

操作帯の「ステート」→「ステートを保存」で、ファイル名（日時）を自動で付けて即座に保存します。「ステートを読込…」を選ぶと保存済みステートの一覧（新しい順）が表示され、タップで読込、スワイプで削除できます。保存先はアプリ内部の領域（`Library/Application Support/MX68K/states/`）で、Filesアプリには表示されません。

**English:**

The iOS version has no menu bar or keyboard shortcuts; it is operated from the on-screen control bar and the Settings screen.

### Control Bar

In portrait, the control buttons run along the top of the screen and the status display (CPU, memory, execution speed, FD0/FD1/HDD access lamps) along the bottom. When there is enough margin on the left and right (e.g. in landscape), the control buttons are stacked on the left and the status display on the right. The control buttons appear in this order, from left (or top):

| Button | Action |
|---|---|
| Hard Reset | Hard reset, after a confirmation dialog |
| Soft Reset | Immediate soft reset |
| Interrupt | NMI equivalent (runs immediately) |
| Pause/Resume | Pauses or resumes emulation |
| FD0… / FD1… | "Select…" picks a disk image from the Files app and mounts it; "Eject" ejects it; "Write Protect" toggles write protection (a lock mark appears in the status display) |
| State | "Save State" saves instantly; "Load State…" shows the list of saved states |
| Software Keyboard | Shows/hides the software keyboard at the bottom of the screen (shown only when the screen is wide enough) |
| Virtual Pad | Shows/hides the virtual pad |
| Touch Mouse | Enables/disables the touch mouse |
| Gear | Opens the Settings screen |

### Touch Controls & Keyboard

- **Virtual Pad** — an on-screen joystick with trigger buttons for joystick input. It is not shown when the screen is too narrow for the selected trigger-button size (e.g. an iPhone in portrait with a larger button size).
- **Touch Mouse** — when enabled, the whole screen acts as a trackpad (one-finger drag = move the mouse, one-finger tap = left click, two-finger tap = right click). The virtual pad is hidden while the touch mouse is enabled.
- **Software Keyboard** — can be overlaid at the bottom of the screen when it is wide enough, e.g. on iPad or an iPhone in landscape. Regular keys repeat while held down.
- **Portrait layout** — when you hold an iPhone or iPad in portrait, the game screen is placed toward the top, at a position where the on-screen menus are unlikely to overlap it when opened. On iPad, the software keyboard appears one line above the status display. This has been checked on one iPad mini; it has not been checked on a physical iPhone yet. If you use a large iOS text size, the game screen may overlap the menus or the status display.
- **Physical Keyboard** — you can type on a hardware keyboard connected via Bluetooth etc. (holding a key down repeats it).

The virtual pad's opacity, the trigger-button size (Small/Medium/Large), A/B auto-fire, A/B button swap, and the software keyboard's opacity can be changed in the "Touch Controls" section of the "Hardware" settings tab (changes apply immediately).

### Settings

The iOS Settings screen has six tabs: **General / BIOS / Hardware / Audio / SASI / SCSI** (the Input / Windrv tabs of the macOS version are not available; on iOS, the General tab only has the debug log on/off switch). Turbo, which the macOS version toggles from the Emulator menu (⌘⇧T), is toggled on iOS with the button in the "Speed-up Options" section of the "Hardware" tab. Settings changes take effect when you tap "Apply".

### Disk Images

- **Floppy disks (FD0/FD1)** — tap "FD0…" / "FD1…" → "Select…" in the control bar and pick an image from the Files app. The selected file is copied into the app's own storage and then mounted. Picking a `.zip` extracts and mounts the FD image inside it (a selection sheet appears if it contains multiple images).
- **HDD (SASI/SCSI), MO, CD-ROM** — selected from the "SASI" / "SCSI" settings tabs. To avoid copying large images, these are **not copied into the app; the file is used directly from the location you selected** (the reference is kept across app restarts). Do not move or delete the original file while it is mounted.

### State Save & Load

"State" → "Save State" in the control bar saves instantly, with a file name generated from the date and time. "Load State…" shows the list of saved states (newest first): tap one to load it, or swipe to delete it. States are stored in the app's internal area (`Library/Application Support/MX68K/states/`) and do not appear in the Files app.

## 6. モニタパネル / Monitor Panels

Monitor メニューから、CPU・CRTC・ビデオコントローラ・BG・スプライト・サウンド（OPMキーボード・OPMオペレータ含む）・パレット・入力状態・ストレージ・MIDI（MIDIキーボード含む）・RTC・逆アセンブル・DMAC・割込みレジスタなど、28種類のモニタパネルを個別に開けます（System / Processor / Device / Sound / Peripherals / Video / Renderer の7グループに分類）。ほとんどは読み取り専用の観測用ウィンドウですが、Debugger（PCブレークポイント+シングルステップ実行）とLog Viewer（診断ログのライブ表示、記録のON/OFF切替）の2つは実行制御・操作機能を持ちます。

**English:**

From the Monitor menu, you can open any of 28 monitor panels individually — CPU, CRTC, video controller, BG, sprite, sound (including an OPM keyboard view and an OPM operator view), palette, input state, storage, MIDI (including a MIDI keyboard view), RTC, disassembly, DMAC, interrupt registers, and more (organized into 7 groups: System / Processor / Device / Sound / Peripherals / Video / Renderer). Most are read-only observation windows, except for two: the Debugger (PC breakpoint + single-instruction stepping) and the Log Viewer (live diagnostic-log display with an on/off toggle for logging), which provide execution control and interactive operations.

## 7. トラブルシューティング / Troubleshooting

### 「開発元が未確認のため開けません」と表示される / "Cannot be opened because the developer cannot be verified"

配布版のDMG（GitHubのリリースページで公開しているもの）はApple公証（notarization）済みのため、通常はこの表示は出ません。ソースからビルドした`MX68K.app`は公証を受けていないため、この表示が出ることがあります。その場合は以下のいずれかで起動できます。

1. `MX68K.app` を **右クリック（またはControl+クリック）→「開く」** を選択
2. それでも開けない場合は、システム設定 →「プライバシーとセキュリティ」の最下部に表示される「このまま開く」ボタンを押す
3. ターミナルで `xattr -cr /Applications/MX68K.app` を実行してから起動する

**English:**

The distributed DMG (published on the GitHub Releases page) is notarized by Apple, so this message normally does not appear. A `MX68K.app` you build from source is not notarized and may show this message. In that case, you can launch it using any of the following:

1. **Right-click (or Control-click) `MX68K.app` → "Open"**
2. If that doesn't work, go to System Settings → "Privacy & Security" and click "Open Anyway" near the bottom of the page
3. Run `xattr -cr /Applications/MX68K.app` in Terminal, then launch it

### エミュレーションが起動しない・画面が真っ黒 / Emulation doesn't start / the screen is black

BIOSファイル（`IPLROM.DAT`/`CGROM.DAT`）が正しく配置・設定されているか、設定画面の「BIOS」タブで確認してください。

**English:**

Check that the BIOS files (`IPLROM.DAT`/`CGROM.DAT`) are correctly placed and configured, under the "BIOS" tab in settings.

### ディスクからHuman68kが起動しない / Human68k doesn't boot from disk

`human302.xdf`等、ブート可能なシステムディスクをFDD0にマウントしているか確認してください。HDD/SCSI起動の場合は、対応するタブでブート可能なイメージが正しいIDに設定されているか確認してください。

**English:**

Check that a bootable system disk (such as `human302.xdf`) is mounted in FDD0. For HDD/SCSI boot, check that a bootable image is set to the correct ID in the corresponding tab.
