//
//  MX68KiOSViewModel.swift
//  MX68K-iOS
//
//  P703: iOS ターゲット用の**最小** ViewModel。
//
//  macOS 側の EmulatorViewModel(1800 行)は ArchiveMountService / ScreenshotService /
//  約 20 枚のモニタパネルを芋づるで引き込むため、本サイクルでも共有しない。
//  ここが担うのは「config から BIOS/ハードウェア設定を Bridge へ push →
//  mx68k_init() → FDD0 マウント → engine.start()」だけである。
//
//  P706: 設定画面の配線。ハードコードされていた機種/メモリ/クロックの 3 行と、
//        固定パスのブートディスクを廃し、**共有された EmulatorConfig を唯一の
//        真実**とする(iOS 専用の設定ストアを新規に作らない — P706 計画 §S-5)。
//        ★`ConfigManager` はここでは **所有しない**。2 インスタンスが同じ
//        config.json へ書くと片方の変更が消えるため、所有はルートビュー 1 箇所に
//        限り、この VM へは値(EmulatorConfig)として渡す(P706 §D-1 / R-11)。
//
//  P712: SASI / 内蔵SCSI / MO / CD のマウント配線を追加。ファイル取り込みは
//        FDD/BIOS のコピーイン方式ではなく、セキュリティスコープブックマーク方式
//        (`DiskBookmarkStore`)—— 大容量イメージのコピー時間/ストレージ二重消費を
//        避けるためのユーザーの選択(2026-08-30)。
//
//  意図的な非実装(P706 計画 §0-2 の非ゴール表のうち P712 でも扱わない残り、
//  うっかりの漏れではない):
//    General/Input/Windrv の各設定タブ /
//    スクリーンショット / 録画 / モニタパネル。
//    (セーブステートは P725 でクイックセーブ/ロード方式として実装済み。
//     音声出力は P757、Audio 設定タブは P761 で実装済み —— ただし
//     Mercury Unit は P1104 で、MIDI ボード設定は P830/P831 で、それぞれ iOS 対応済み。
//     ターボ・ノーウェイト・FD アクセス高速化は P762 で実装済み。)
//

import Foundation
import CoreGraphics
import Combine
import AVFoundation   // P757: AVAudioSession
import UIKit          // P773: UIApplication.didEnterBackgroundNotification

/// ★スレッド規約は macOS 側 EmulatorViewModel と同じ —— クラス自体に `@MainActor` は
/// 付けず、書き込みは常にメインスレッドから行う。X68KRenderer は
/// `DispatchQueue.main.async` 越しに `framebufferSize` / `displayGeometry` を書き、
/// `EmulatorEngine.onStatusUpdate` も同じくメインスレッドで発火する。
final class MX68KiOSViewModel: ObservableObject, RendererHost {

    // MARK: - RendererHost(X68KRenderer が publish してくる面)

    @Published var framebufferSize: CGSize = .zero
    @Published var displayGeometry: DisplayGeometry = .identity

    // MARK: - 画面に出す 1 行の状態表示

    @Published var statusText: String = String(localized: "Not started")
    /// P766 — 実行中の詳細ステータス(CPU/MEM/Speed/FD0/FD1/HDD)を項目ごとに
    /// 保持する。空配列 = 詳細状態なし(`statusText` の単純な状態文言を表示する)。
    /// side帯は項目ごとに縦積み、bottom帯は結合して横並び表示する——同じデータを
    /// 配置先ごとに異なるレイアウトへ描画するための構造化(文言の重複定義はしない)。
    @Published var statusFields: [String] = []
    /// P777 — ランプ表示1項目(ラベル+在席+稼働中)。macOS版StatusBarView.swift
    /// の色分けロジック(緑=アイドル/赤=ビジー/グレー=非在席)を移植するための
    /// データ。点滅は実装しない(ユーザー決定、2026-09-24)。
    struct StatusLampField {
        let label: String    // "FD0:" / "FD1:" / "HDD:"
        let present: Bool    // media/HDD在席
        let active: Bool     // アクセス中(FD)/ビジー(HDD)
        var writeProtected: Bool = false   // P937: 書込み禁止トグルON(FD0/FD1のみ、HDDは常にfalse)
    }
    /// P777 — FD0/FD1/HDD のランプ表示用(`statusFields` から分離)。
    /// 空配列 = 詳細状態なし(`statusFields` と同じタイミングでクリアする)。
    @Published var statusLamps: [StatusLampField] = []
    /// P723 — 状態表示の Speed% 項目。macOS 版 `EmulatorViewModel` と同名・同型・同既定値。
    @Published var speedPercent: Double = 100   // P658: StatusBar常時表示用
    /// P730 — マウント/イジェクト成功のたびにインクリメントするだけの値。
    /// どのビューからも値そのものは参照されない —— `@Published` 変更を発火させ、
    /// `fddMenu` の Eject `.disabled()` 判定(`mx68k_fdd_is_inserted` を直接呼ぶ)を
    /// 即座に再評価させるためだけのトリガー。これが無いと ZIP 単一イメージ経路
    /// (`mountFDDFromArchive`)は他に `@Published` 変更を起こさず、既存の 1Hz
    /// `onStatusUpdate` ポーリングまで最悪約1秒 Eject の有効化が遅延する。
    @Published var fddMountGeneration: Int = 0
    /// P937 — FDD書込み禁止トグルの状態(macOS版`EmulatorViewModel.fdd0WriteProtect`/
    /// `fdd1WriteProtect`と同型)。P1047でFDD2/FDD3を追加し4台分を持つ。
    /// `start(config:)`でconfigから無条件に初期化し、変更時は
    /// `onFDDWriteProtectChanged`経由でルートビュー側がconfigへ永続化する。
    @Published var fdd0WriteProtect: Bool = false
    @Published var fdd1WriteProtect: Bool = false
    @Published var fdd2WriteProtect: Bool = false
    @Published var fdd3WriteProtect: Bool = false
    /// P937 — 書込み禁止トグルの変更通知(macOS版`EmulatorViewModel.swift:214`と同型)。
    /// config永続化はこのクロージャを登録したルートビュー側の一箇所に集約する
    /// (トグル操作・Eject・ZIP強制保護・ゲスト起点イジェクト追従のすべてがここを通る)。
    ///
    /// P1193/D-164 — `didSet`で、起動時WPリセットのうちクロージャ登録前に保留された分を
    /// 流す(`.onAppear`での登録と`.task`での`start()`の順序に依存しないため)。
    /// 実装メモ: `didSet`内でクロージャを呼んでも再入は起きない——登録されるクロージャ
    /// (`IOSSettingsPresentation.swift`)はconfigの更新と`save()`だけを行い、このVMの
    /// プロパティを書かない。保留配列は呼ぶ前にローカルへ移して空にしておく。
    var onFDDWriteProtectChanged: ((Int, Bool) -> Void)? {
        didSet {
            guard let cb = onFDDWriteProtectChanged, !pendingLaunchWPResets.isEmpty else { return }
            let drives = pendingLaunchWPResets
            pendingLaunchWPResets.removeAll()
            for d in drives {
                cb(d, false)
                mx68k_log("[Swift][iOS][P1193-WPRESET] drive=\(d) persisted on closure registration")
            }
        }
    }
    /// P1193/D-164 — 起動時のWPリセットを、保存クロージャの登録前に行った場合の保留分。
    /// ★`@Published`にしない(ビュー更新は不要、内部の受け渡し専用)。メインスレッドでのみ触る。
    private var pendingLaunchWPResets: [Int] = []
    /// P1193 — ZIPイメージをマウントできたとき、そのドライブの lastFDDxPath を空にするための通知。
    /// (ZIPの展開先は一時ディレクトリで次回起動時に掃除されるため永続化しない。旧通常ファイルの
    ///  パスが残ると、再起動でZIPではなく旧ファイルが再マウントされる——D-164 hands-onで実測。)
    /// 登録するクロージャはconfigの更新と`save()`だけを行い、このVMのプロパティを書かない(再入なし)。
    var onFDDArchiveMounted: ((Int) -> Void)?
    /// P937 — 前回ステータス更新時点のメディア在席状態(`reconcileFDDWriteProtect`の
    /// エッジトリガ判定用。在席→非在席の遷移でのみトグルをOFFへ戻す)。
    private var fdd0MediaPresent = false
    private var fdd1MediaPresent = false
    private var fdd2MediaPresent = false
    private var fdd3MediaPresent = false
    /// Metal 初期化に失敗したときの理由(EmulatorMetalView_iOS が設定する)。
    /// ★iOS では metallib の同梱漏れが現実的な失敗モードなので、macOS 側の
    /// `fatalError` とは違い、クラッシュさせずに画面へ出す(P703 計画 §D-2)。
    @Published var metalError: String?

    /// P706 §D-3 — BIOS が未設定/実体不在で起動を保留している状態。
    /// ルートビューがこれを見て `SettingsView(showCloseButton: false)` を全画面で出す
    /// (macOS の `RootView`(MX68KApp.swift:37-49)と同じ形)。
    @Published var needsConfiguration: Bool = false

    /// P846 — CoreMIDI デバイス一覧(macOS `EmulatorViewModel.midiOutputDeviceNames`/
    /// `midiInputDeviceNames`/`midiWired`/`refreshMidiDeviceList()`と同型)。
    /// Bridge 側のデバイス列挙・選択 API はプラットフォーム非依存のため、iOS でも
    /// macOS と同じ選択式 UI(Audio 設定タブの Output/Input Device Picker)を提供する。
    @Published var midiOutputDeviceNames: [String] = []
    @Published var midiInputDeviceNames: [String] = []
    @Published var midiWired: Bool = false

    let engine = EmulatorEngine()

    /// P757 — macOS `EmulatorViewModel.audio` と同型。
    /// P761 — Audio 設定タブの追加により、起動後も UI から値を変更できる
    /// (下の `setSoundEnabled(_:)` / `setVolume(_:)` 経由)。
    let audio = AudioEngine()

    /// `.task` / `.onAppear` はビューの再生成で複数回発火し得る。engine.start() 自身も
    /// `guard !isRunning` で冪等だが、BIOS 探索や Bridge への push をやり直す意味は
    /// 無いのでここでも一度きりに落とす。
    /// ★P706: 起動に**成功した**ときにだけ立てる。BIOS 未設定で保留した場合は false の
    /// ままなので、設定を Apply したあとアプリを再起動せずに再試行できる(§R-4)。
    private var didStart = false

    /// P830 — 内蔵 MT-32 の設定値(macOS `EmulatorViewModel` の同名 private プロパティと同型)。
    /// pushConfig で config から写し、requestMT32Reconfigure() で Bridge へ渡す。
    private var mt32Enabled = false
    private var mt32ControlRomPath = ""
    private var mt32PcmRomPath = ""
    private var mt32PartialCount = 32

    /// P831 — 内蔵 SC-55 の設定値・ワーカー(macOS `EmulatorViewModel` の
    /// 同名 private プロパティ・`sc55Worker`と同型)。
    private var sc55Enabled = false
    private var sc55Rom1Path = ""
    private var sc55Rom2Path = ""
    private var sc55WaveRom1Path = ""
    private var sc55WaveRom2Path = ""
    private var sc55WaveRom3Path = ""
    private var sc55Worker: SC55Worker?

    // MARK: - 起動
    //
    // ★P706: パスは **すべて config 由来**になった。P703 が持っていた
    //   `appSupportDir` / `biosDir` / `bootDiskPath` の固定パス組み立ては削除。
    //   コピーイン先の規約(bios/ と disks/)は `FilePickerButton.swift` の
    //   `ImportedFileStore.directory(for:)` が唯一の定義箇所であり、ここへ
    //   二重定義しない(値が割れる余地を残さない)。BIOS 未設定でも
    //   `ConfigManager.autodetectBIOS()` が bios/ 直下を拾うため、
    //   手動配置済みの環境は自動で引き継がれる(§S-13 / R-7)。

    /// P706 §D-3 — config 駆動の起動。BIOS が揃っていなければ起動を保留し、
    /// `needsConfiguration` を立てて設定画面へ誘導する(旧実装の statusText 行き止まりを置換)。
    func start(config: EmulatorConfig) {
        guard !didStart else { return }

        // P729 — 前回起動時に残った zip 展開先を掃除する(macOS `MX68KApp.swift:77`
        // の `ArchiveMountService.sweepStaleTempDirs()` 呼び出しに相当する、
        // アプリ起動時 1 回のベストエフォート掃除)。
        //
        // ★`guard !didStart` より**後**に置くこと(計画は「先頭へ」と書いているが、
        //   そのまま前へ置くと実害がある)。`.task` はビューの再出現で再発火し得る
        //   ため、ガードより前に置くと「zip をマウント済みの状態で start() が再入
        //   → 使用中の一時ディレクトリごと掃除される → マウント中のディスクの実体が
        //   消える」という経路が生まれる。ガードの後なら、起動に成功した後の再発火は
        //   ここへ到達しない。BIOS 未設定で保留中の再試行ではまだ到達し得るが、その
        //   状態では設定画面が全画面を占めており FDD メニュー自体に触れられないため、
        //   掃除対象になる一時ディレクトリは存在しない。
        IOSArchiveMountService.sweepStaleTempDirs()

        let fm = FileManager.default
        let iplrom = config.bios.iplromPath
        let cgrom = config.bios.cgromPath

        var missing: [String] = []
        if iplrom.isEmpty || !fm.fileExists(atPath: iplrom) { missing.append("IPLROM.DAT") }
        if cgrom.isEmpty  || !fm.fileExists(atPath: cgrom)  { missing.append("CGROM.DAT") }

        guard missing.isEmpty else {
            needsConfiguration = true
            statusText = String(localized: "BIOS not configured — missing \(missing.joined(separator: ", "))")
            statusFields = []
            statusLamps = []
            mx68k_log("[Swift][iOS] start deferred, missing: \(missing.joined(separator: ", "))")
            return
        }

        didStart = true
        needsConfiguration = false

        pushConfig(config)

        mx68k_log("[Swift][iOS] calling mx68k_init()")
        mx68k_init()
        mx68k_log("[Swift][iOS] mx68k_init() returned")

        // P773 — バックグラウンド遷移時に SRAM を保存する。iOS はサスペンド後の
        // タスクキルでアプリコードが一切実行されない(macOS 版の
        // applicationWillTerminate / .onDisappear に相当する契機が存在しない)ため、
        // mx68k_shutdown()(SRAM 保存を含む)を呼ぶタイミングが無く、SRAM 常駐
        // プログラムのインストール等の変更がタスクキルで失われていた
        // (ユーザー報告、2026-09-20)。バックグラウンド遷移はタスクキルの前に
        // 必ず経由する唯一確実な契機のため、ここで SRAM だけを保存する
        // (mx68k_shutdown() 全体は呼ばない——scsi_real_install_teardown() 等の
        // 他の後処理は実行継続前提のバックグラウンド遷移と矛盾するため)。
        // `EmulatorMetalView_iOS.swift` のキーボード/仮想パッド押しっぱなし解除と
        // 同じ契機・同じ `queue: .main` パターン。
        //
        // このオブザーバは `start(config:)` 冒頭の `guard !didStart else { return }`
        // により、関数本体が生涯で 1 回だけ実行されることが保証されているため、
        // 二重登録防止の追加ガードは不要。
        NotificationCenter.default.addObserver(
            forName: UIApplication.didEnterBackgroundNotification,
            object: nil,
            queue: .main
        ) { [weak self] _ in
            // ★iOS も P762 でノーウェイト(ターボ)が配線済みであり、ノーウェイト中は
            //   `mx68k_run_frame()` が専用のバックグラウンドスレッドで実行される
            //   (`EmulatorEngine.swift` の `emulationLock` ——メイン/専用スレッドの
            //   同時アクセスを排他する既存の共有ロック)。生の `fwrite` を行う
            //   `mx68k_sram_save_all()` を無防備に呼ぶと、ノーウェイト中の背景遷移で
            //   SRAM[] の書込み途中状態を読む競合が理論上あり得るため、
            //   `mx68k_run_frame()` と同じ `engine.withEmulationLock` で必ず囲む
            //   (P674 で確立済みの既存パターン、`insertMO` / `ejectMO` 等で実績あり)。
            self?.engine.withEmulationLock {
                mx68k_sram_save_all()
            }
            mx68k_log("[Swift][iOS] SRAM saved on didEnterBackground")
        }

        // ------------------------------------------------------------------
        // P757 — 音声出力の配線。順序を厳守すること:
        // AVAudioSession の設定は audio.initialize() より必ず先に行う。RemoteIO は
        // AudioUnitInitialize() 時点でアクティブな AVAudioSession のフォーマットを
        // 参照するため、順序を誤ると初期化に失敗しうる。
        // カテゴリはユーザー決定(消音スイッチを無視し、他アプリの音と共存)により
        // .playback + .mixWithOthers。
        // ------------------------------------------------------------------
        let session = AVAudioSession.sharedInstance()
        do {
            try session.setCategory(.playback, mode: .default, options: [.mixWithOthers])
            try session.setActive(true)
        } catch {
            // 失敗してもクラッシュ・動作停止はしない(音が出ないだけ)が、原因は残す。
            mx68k_log("[Swift][iOS] AVAudioSession setup failed: \(error)")
        }

        // macOS `EmulatorViewModel.startEmulation` と同じく、Bridge 側で実際に受理された
        // レートを読み戻してから AudioUnit を作る(Swift 側にレート集合を複製しない)。
        let sr = Double(mx68k_get_audio_sample_rate())
        audio.initialize(sampleRate: sr)
        // P830: 内蔵 MT-32 を AudioUnit の確定レートで構成する(macOS
        // `EmulatorViewModel.startEmulation` の audio.initialize 直後と同じ位置)。
        // これが無いと再起動後、Apply かハードリセットまで MT-32 が無効のままになる。
        requestMT32Reconfigure()
        requestSC55Reconfigure()   // P831: 内蔵 SC-55 も同じ位置で構成する
        audio.enabled = config.audio.enabled
        setFddAccessSound(config.audio.fddAccessSound)   // P1160
        audio.volume = Float(config.audio.volume)
        // チップ別音量は macOS 側では EmulatorViewModel 専用の 1 行ラッパー
        // (setAdpcmVolume / setOpmVolume)経由だが、iOS からは流用できないため
        // 同一のクランプ付きで Bridge 関数を直接呼ぶ。
        mx68k_set_adpcm_volume(Int32(max(0, min(16, config.audio.adpcmVolume))))
        mx68k_set_opm_volume(Int32(max(0, min(16, config.audio.opmVolume))))
        // P1006: 内蔵 MT-32/SC-55 の出力音量も同じ方針で Bridge 関数を直接呼ぶ。
        mx68k_set_mt32_output_gain(Float(max(0, min(300, config.extensions.mt32OutputGainPercent))) / 100.0)
        mx68k_set_sc55_output_gain(Float(max(0, min(300, config.extensions.sc55OutputGainPercent))) / 100.0)
        audio.start()

        // P706 §D-3: ブートディスクは config 由来。空でも**起動は止めない** ——
        // BIOS さえあれば IPL 画面までは進み、そこから「Boot Disk…」で入れられる。
        // P937 — 書込み禁止トグルの初期状態をconfigから復元する。★ブートディスク挿入の
        // `if`分岐の**外側で無条件に**行うこと——内側に置くと、ブートディスク未設定時に
        // FD0の設定が復元されず、ブート挿入経路に乗らないFD1は常にfalseで起動してしまう。
        fdd0WriteProtect = config.fdd.fdd0WriteProtect
        fdd1WriteProtect = config.fdd.fdd1WriteProtect
        fdd0MediaPresent = false
        fdd1MediaPresent = false
        fdd2MediaPresent = false
        fdd3MediaPresent = false
        // P1193/D-164 — ドライブごとに起動時に挿入できたかを記録する(未挿入ドライブのWPリセット用)。
        var insertedAtLaunch = [false, false, false, false]
        let bootDisk = config.fdd.lastFDD0Path
        if !bootDisk.isEmpty, fm.fileExists(atPath: bootDisk) {
            let inserted = bootDisk.withCString { mx68k_fdd_insert(0, $0) }
            mx68k_log("[Swift][iOS] mx68k_fdd_insert(0) -> \(inserted)")
            if inserted == 0 { insertedAtLaunch[0] = true }
            // P937 — `mountDisk`を経由しない直接挿入のため、トグル状態の再適用をここで個別に行う。
            if inserted == 0 && fdd0WriteProtect {
                mx68k_fdd_set_write_protect(0, 1)
            }
        } else {
            mx68k_log("[Swift][iOS] no boot disk in config (fdd.lastFDD0Path=\"\(bootDisk)\")")
        }
        // P1047 — FD1も起動時に自動復元する(macOS版`EmulatorViewModel`のFD0〜FD3復元と対称)。
        let fdd1Disk = config.fdd.lastFDD1Path
        if !fdd1Disk.isEmpty, fm.fileExists(atPath: fdd1Disk) {
            let inserted = fdd1Disk.withCString { mx68k_fdd_insert(1, $0) }
            mx68k_log("[Swift][iOS] mx68k_fdd_insert(1) -> \(inserted)")
            if inserted == 0 { insertedAtLaunch[1] = true }
            if inserted == 0 && fdd1WriteProtect {
                mx68k_fdd_set_write_protect(1, 1)
            }
        }
        // P1047: FD2/FD3の自動復元は外付けFDDユニット有効時のみ(D-115再発防止——
        // 外付けOFFのままFD2/3にメディアがあるとCore側SenseDeviceStatusが接続台数を
        // 見ず、IPLROM起動試行ループ[白帯点滅]が再現し得る)。
        fdd2WriteProtect = config.fdd.fdd2WriteProtect
        fdd3WriteProtect = config.fdd.fdd3WriteProtect
        if config.extensions.externalFDDUnit {
            let fdd2Disk = config.fdd.lastFDD2Path
            if !fdd2Disk.isEmpty, fm.fileExists(atPath: fdd2Disk) {
                let inserted = fdd2Disk.withCString { mx68k_fdd_insert(2, $0) }
                mx68k_log("[Swift][iOS] mx68k_fdd_insert(2) -> \(inserted)")
                if inserted == 0 { insertedAtLaunch[2] = true }
                if inserted == 0 && fdd2WriteProtect {
                    mx68k_fdd_set_write_protect(2, 1)
                }
            }
            let fdd3Disk = config.fdd.lastFDD3Path
            if !fdd3Disk.isEmpty, fm.fileExists(atPath: fdd3Disk) {
                let inserted = fdd3Disk.withCString { mx68k_fdd_insert(3, $0) }
                mx68k_log("[Swift][iOS] mx68k_fdd_insert(3) -> \(inserted)")
                if inserted == 0 { insertedAtLaunch[3] = true }
                if inserted == 0 && fdd3WriteProtect {
                    mx68k_fdd_set_write_protect(3, 1)
                }
            }
        }
        // P1193/D-164 — 起動時に挿入できなかったドライブは、復元したWPをOFFへ戻す。
        // (ZIP直接マウントはlastFDDxPathを残さないため、再起動後は必ず未挿入になるが、
        //  configにはZIP強制保護のWP=trueだけが残っていた。挿入できたドライブは
        //  macOS版と同じく前の状態のまま=P937の無条件復元を維持する。)
        // FD2/FD3は外付けユニットOFFのとき挿入を試みないので、残した通常ファイルの
        // WPを守るため、lastFDDxPathが空か不在(=守るべきファイルが無い)のときだけ落とす(Q-3案(ii))。
        // Core側のWPは触らない(未挿入ドライブのROnlyはもともと0で、解除関数も無い)。
        for d in 0..<4 where !insertedAtLaunch[d] && fddWriteProtect(d) {
            if d >= 2 && !config.extensions.externalFDDUnit {
                let p = (d == 2) ? config.fdd.lastFDD2Path : config.fdd.lastFDD3Path
                if !p.isEmpty && fm.fileExists(atPath: p) { continue }   // 外付けONで再起動したときに再マウントされるファイルのWPは残す
            }
            setFddWriteProtect(d, false)
            persistWriteProtectResetAtLaunch(d)
            mx68k_log("[Swift][iOS][P1193-WPRESET] drive=\(d) wp reset at launch (not inserted)")
        }

        /* ★登録するコールバックはこの 2 本だけ(P723 で onSpeedUpdate を追加)。
         * 他の約 18 本のモニタ用コールバックは登録しない —— iOS にはモニタパネルが
         * 1 枚も無く、*Visible フラグは常に false なので、登録しても毎フレーム
         * 無駄になるだけ。 */

        /* P723: 状態表示から PC アドレスを外し、代わりに実行速度 % を出す。
         * 項目の並びは macOS 版 `StatusBarView.swift` と同じ
         * CPU → MEM → Speed → FD0 → FD1 → HDD。
         * ★TIMER はユーザーの明示確認により対象外(2026-09-02)。
         * speedPercent は下の onSpeedUpdate 経由。EmulatorEngine 側で
         * onSpeedUpdate → onStatusUpdate の順にメインキューへ enqueue されるため
         * (EmulatorEngine.swift:748-750、シリアル FIFO)、ここで読む値は
         * 同じ 1 秒周期で算出された最新値になる。 */
        engine.onStatusUpdate = { [weak self] status in
            // EmulatorEngine 側で DispatchQueue.main.async 済み(メインスレッド)。
            guard let self else { return }
            self.statusFields = [
                String(format: String(localized: "CPU: %dMHz"), status.clock_mhz),
                status.high_memory_mb > 0
                    ? String(format: String(localized: "MEM: %dMB+%dMB"), status.memory_mb, status.high_memory_mb)   // P887
                    : String(format: String(localized: "MEM: %dMB"), status.memory_mb),
                String(format: String(localized: "Spd: %3d%%"), Int(self.speedPercent.rounded())),
            ]
            // P777 — 在席判定は macOS 版 StatusBarView.swift と同じ fdd*_inserted
            // (FDD_IsReady() 由来)を使う(fdd*_media_present は別目的のフィールド)。
            // P937 — ゲスト起点イジェクトへの書込み禁止トグル追従(macOS版
            // `reconcileFDDMedia`相当)。ランプの在席判定(fdd*_inserted)とは別に、
            // こちらは fdd*_media_present を使う。
            self.reconcileFDDWriteProtect(status)
            self.statusLamps = [
                StatusLampField(label: "FD0: ", present: status.fdd0_inserted, active: status.fdd0_active,
                                writeProtected: self.fdd0WriteProtect),
                StatusLampField(label: "FD1: ", present: status.fdd1_inserted, active: status.fdd1_active,
                                writeProtected: self.fdd1WriteProtect),
                // P1047 — FD2/FD3は外付けFDDユニット設定と無関係に常時表示(未使用ならグレー)。
                StatusLampField(label: "FD2: ", present: status.fdd2_media_present, active: status.fdd2_active,
                                writeProtected: self.fdd2WriteProtect),
                StatusLampField(label: "FD3: ", present: status.fdd3_media_present, active: status.fdd3_active,
                                writeProtected: self.fdd3WriteProtect),
                StatusLampField(label: "HDD: ", present: status.hdd0_inserted || status.hdd1_inserted, active: status.hdd_busy),
            ]
        }
        engine.onSpeedUpdate = { [weak self] pct in   // P658
            self?.speedPercent = pct
        }

        engine.start()
        statusText = String(localized: "Running")
    }

    // MARK: - 設定の反映

    /// P706 §D-3 — 設定画面の Apply から呼ばれる。
    ///
    /// P706 改訂 1 — 設定値は Bridge へ push するだけで、**確定は明示的な Reset ボタン
    /// 待ち**。macOS `EmulatorViewModel` の「『設定値』として保持され、配線は
    /// ハードリセット(⌘R)で確定する」と同じ意味論であり、iOS も同じ操作モデルになった
    /// (帯の Hard Reset ボタンが ⌘R の役割を担う)。
    func applySettings(_ config: EmulatorConfig) {
        guard didStart else {
            // まだ起動していない = BIOS 未設定で保留していた経路。ここで再試行する
            // (アプリの再起動を要求しない — §R-4)。これは「リセット」ではなく
            // 初回起動そのものなので、改訂 1 でもこの経路は維持する。
            start(config: config)
            return
        }
        pushConfig(config)
        // P830: 内蔵 MT-32 はハードリセット不要で、次のフレーム境界で反映される
        // (macOS `EmulatorViewModel.applySettings` と同じ)。
        requestMT32Reconfigure()
        requestSC55Reconfigure()   // P831: 内蔵 SC-55 も同じくハードリセット不要
        mx68k_log("[Swift][iOS] applySettings -> config pushed (pending reset)")
    }

    // MARK: - 音声制御(P761)

    // macOS `EmulatorViewModel.setSoundEnabled(_:)` 以下 4 メソッドと同一内容。
    // setVolume(_:) までが Swift 側 AudioEngine のポストミックスゲイン、
    // setAdpcmVolume/setOpmVolume は Bridge 経由で Core の音量ステートを直接
    // 書き換える別レイヤー(P512 の macOS 側コメントと同じ区別)。
    func setSoundEnabled(_ on: Bool) { audio.enabled = on }
    func setFddAccessSound(_ on: Bool) { mx68k_fdd_sound_set_enabled(on ? 1 : 0) }   // P1160
    func setVolume(_ v: Double)      { audio.volume = Float(max(0.0, min(1.0, v))) }
    func setAdpcmVolume(_ v: Int) { mx68k_set_adpcm_volume(Int32(max(0, min(16, v)))) }
    func setOpmVolume(_ v: Int)   { mx68k_set_opm_volume(Int32(max(0, min(16, v)))) }
    // P1006: 内蔵 MT-32/SC-55 の出力音量(%、0〜300。100 = 既定)。
    func setMt32OutputGain(_ percent: Int) { mx68k_set_mt32_output_gain(Float(max(0, min(300, percent))) / 100.0) }
    func setSc55OutputGain(_ percent: Int) { mx68k_set_sc55_output_gain(Float(max(0, min(300, percent))) / 100.0) }

    // MARK: - ターボ / 高速化(P762)

    // macOS `EmulatorViewModel`(:1272-1371)の逐語移植。意図的な差分は 2 点だけ:
    //   (a) `guard !isRecording`(P697)は移植しない —— iOS に録画機能自体が無い。
    //   (b) `isRunning` は `didStart` へ置換(P759 で確立した既存パターン)。
    // ノーウェイト機構(`EmulatorEngine.startNoWaitThread` / `stopNoWaitThread`)は
    // P703 以来 iOS ターゲットでもコンパイル対象であり、駆動元が CADisplayLink =
    // メインスレッドであるため、macOS(CVDisplayLink 専用スレッド)に存在する
    // 「表示リンク側と start/stop 呼出しが重なる窓」が構造的に消える。

    /// ターボ(高速実行)が現在有効か。永続化しない(起動時は常に OFF)。
    @Published var isTurboActive = false

    /// P762 — ターボ ON 時に使う目標倍率(2〜5、または `kTurboNoWaitMultiplier`)。
    /// macOS 版 `EmulatorViewModel.swift:32` と同型(config.json から復元、
    /// `SettingsViewModel` とは別の同期複製)。
    @Published var turboTargetMultiplier = 3

    func toggleTurbo() {
        isTurboActive.toggle()
        applyTurboState()
        // P556: ノーウェイトは倍率で表現できないため文言を分岐する。
        showTransientMessage(isTurboActive
            ? (turboTargetMultiplier == kTurboNoWaitMultiplier
                ? String(localized: "Turbo: ON (No Wait)")
                : String(localized: "Turbo: ON (\(turboTargetMultiplier)x)"))
            : String(localized: "Turbo: OFF"))
    }

    /// 現在の `isTurboActive` / `turboTargetMultiplier` をフレームループと Bridge へ
    /// 反映する。**メインスレッドから呼ぶこと**(engine 側の start/stopNoWaitThread が
    /// メインスレッド限定のため。呼び出し元は toggleTurbo / setTurboTargetMultiplier /
    /// pushConfig の 3 つで、いずれも UI 由来のメインスレッド実行)。
    private func applyTurboState() {
        // `didStart` ガード: エミュレーション未起動(Core 未 init)で専用スレッドを
        // 走らせると mx68k_run_frame() が無効な Core 状態を触る(macOS の `isRunning`
        // ガードと同じ役割)。
        let useNoWait = isTurboActive && turboTargetMultiplier == kTurboNoWaitMultiplier && didStart
        if useNoWait {
            engine.setTurboMultiplier(1)
            engine.startNoWaitThread()
        } else {
            // ★先に専用スレッドを確実に合流させてから倍率を反映する。未起動なら実質 no-op。
            engine.stopNoWaitThread()
            engine.setTurboMultiplier(isTurboActive ? turboTargetMultiplier : 1)
        }
        // ★ノーウェイト判定にここで `useNoWait` を使わないこと: `useNoWait` は
        //   `didStart` も条件に含むため、未起動状態でノーウェイト設定のままターボ ON に
        //   すると等倍扱いになり、負の倍率(-1)を渡してしまう。
        if !isTurboActive {
            let rate = mx68k_get_audio_sample_rate()
            mx68k_set_turbo_audio_rate(Int32(
                rate > 44100 ? MX68K_TURBO_AUDIO_RATE_AUTO : MX68K_TURBO_AUDIO_RATE_UNITY))
        } else if turboTargetMultiplier == kTurboNoWaitMultiplier {
            mx68k_set_turbo_audio_rate(Int32(MX68K_TURBO_AUDIO_RATE_AUTO))
        } else {
            mx68k_set_turbo_audio_rate(Int32(turboTargetMultiplier) << 16)
        }
    }

    /// 設定画面の目標倍率 Picker から呼ばれる。ターボが現在 ON なら即座に反映する。
    func setTurboTargetMultiplier(_ multiplier: Int) {
        turboTargetMultiplier = clampTurboMultiplier(multiplier)
        if isTurboActive { applyTurboState() }
    }

    /// 設定画面の「Fast FD Access」トグルから呼ばれる。クロック速度やターボ倍率と
    /// 同じ即時反映(リセット不要)。
    func setFDFastAccess(_ enabled: Bool) {
        mx68k_set_fd_fast_access(enabled ? 1 : 0)
    }

    // MARK: - リセット(P706 改訂 1 / 改訂 2)

    /// 帯の Hard Reset ボタンが立てる確認ダイアログのフラグ。
    /// macOS `EmulatorViewModel` と同名・同型(規範をそのまま踏襲する)。
    @Published var showHardResetConfirm: Bool = false

    /// macOS `EmulatorViewModel.hardReset()` のうち、iOS に存在する部分だけ。
    /// AudioEngine 再初期化と `InputManager.shared.requestMouseHoming()`
    /// (iOS はマウス非対応)は持ち込まない —— 新しい挙動を発明せず、
    /// iOS に無い機能への呼び出しを削るだけ。
    /// ★P761 で Audio 設定タブを追加したが、この再初期化は P761 のスコープ外。
    ///   したがって iOS のサンプルレート変更は macOS のようなハードリセット反映ではなく
    ///   アプリ再起動で反映される(タブの「takes effect at next launch」表記どおり)。
    func hardReset() {
        mx68k_log("[Swift][iOS] hardReset() -> schedule hard reset")
        // P830: macOS `EmulatorViewModel.hardReset()` と同じく、リセット予約の前に
        // 内蔵 MT-32 を再構成する(macOS は AudioEngine 再初期化の直後に呼ぶが、
        // iOS はその再初期化を持たないため、対応位置は mx68k_schedule_hard_reset の直前)。
        requestMT32Reconfigure()
        requestSC55Reconfigure()   // P831: 内蔵 SC-55 も同じ位置で再構成する
        mx68k_schedule_hard_reset()
    }

    /// P830 — macOS `EmulatorViewModel.requestMT32Reconfigure()` の逐語移植。
    /// 内蔵 MT-32 の再構成を要求する(fire-and-forget、実行は次のフレーム境界)。
    /// サンプルレートは必ず AudioUnit に実際に設定済みの `audio.currentSampleRate` を渡す。
    private func requestMT32Reconfigure() {
        let rate = Int32(audio.currentSampleRate)
        let partials = Int32(mt32PartialCount)
        mt32ControlRomPath.withCString { control in
            mt32PcmRomPath.withCString { pcm in
                mx68k_request_mt32_reconfigure(mt32Enabled, control, pcm, rate, partials)
            }
        }
    }

    /// P831 — macOS `EmulatorViewModel.requestSC55Reconfigure()` の逐語移植。
    /// 内蔵 SC-55 の再構成を要求する(fire-and-forget、実行はワーカー上)。
    private func requestSC55Reconfigure() {
        if sc55Worker == nil && (sc55Enabled || SC55Worker.selfTestRequested) {
            sc55Worker = SC55Worker()
        }
        sc55Worker?.requestReconfigure(SC55Worker.Settings(
            enabled: sc55Enabled,
            rom1Path: sc55Rom1Path,
            rom2Path: sc55Rom2Path,
            waveRom1Path: sc55WaveRom1Path,
            waveRom2Path: sc55WaveRom2Path,
            waveRom3Path: sc55WaveRom3Path,
            sampleRate: audio.currentSampleRate))
    }

    /// macOS `ToolbarView` の Soft Reset ボタンと同じく**確認ダイアログ無し**で即時実行
    /// (Hard Reset より破壊的でないため)。
    func softReset() {
        mx68k_log("[Swift][iOS] softReset() -> schedule soft reset")
        mx68k_schedule_soft_reset()
    }

    /// P709 — macOS `EmulatorViewModel.nmi()`(:740-743)のうち、iOS に存在する部分だけ。
    /// `showTransientMessage` は iOS 未実装(一時メッセージ UI そのものが無い)ため
    /// 持ち込まない —— 新しい挙動を発明せず、iOS に無い機能への呼び出しを削るだけ
    /// (hardReset / softReset と同型)。
    func nmi() {
        mx68k_log("[Swift][iOS] nmi() -> mx68k_nmi()")
        mx68k_nmi()
    }

    /// P721 — 設定画面の「Clear SRAM…」ボタンが立てる確認ダイアログのフラグ。
    /// macOS `EmulatorViewModel` と同名・同型(規範をそのまま踏襲する)。
    @Published var showSRAMClearConfirm: Bool = false

    /// P721 — macOS `EmulatorViewModel.clearSRAM()`(:733-738)のうち、iOS に存在する
    /// 部分だけ。バッテリバックアップ SRAM を工場出荷時設定(ROM 内蔵既定値)へ戻す
    /// (実機のバックアップ電池を外す操作に相当)。破壊的操作のため呼出し側で確認
    /// ダイアログを経由すること。
    /// `showTransientMessage` は iOS 未実装(一時メッセージ UI そのものが無い)ため
    /// 持ち込まない —— 新しい挙動を発明せず、iOS に無い機能への呼び出しを削るだけ
    /// (hardReset / softReset / nmi と同型)。
    func clearSRAM() {
        mx68k_log("[Swift][iOS] clearSRAM() -> schedule sram clear")
        mx68k_schedule_sram_clear()   // フレーム境界で安全にクリア(直接 mx68k_sram_clear は run_frame とレース)。
    }

    // MARK: - 一時停止(P759)

    /// P759 — macOS `EmulatorViewModel`(:1157-1196)と同型の一時停止機構。
    /// P706 以来 iOS には意図的に `isPaused` 概念を持たせていなかったが、その理由は
    /// 「手動の一時停止/再開 UI が無く、自動一時停止の pair 呼出しの片方だけが失敗すると
    /// 止まったままになる」ことだった。本サイクルで手動トグルボタンを同時に用意したため
    /// この前提が解消され、自動一時停止を導入できるようになった。
    /// `isPausedByDebugger`(macOS P749)は iOS にデバッガ機能が無いため移植しない。
    @Published var isPaused = false
    private var autoPauseRequests = 0
    private var didAutoPause = false

    /// モーダル UI(ファイル選択ダイアログ等)を開く直前に呼ぶ。
    func requestAutoPause() {
        autoPauseRequests += 1
        guard didStart, !isPaused, !didAutoPause else { return }
        engine.pause()
        statusText = String(localized: "Paused")
        statusFields = []
        statusLamps = []
        isPaused = true
        didAutoPause = true
    }

    /// モーダル UI を閉じた直後に呼ぶ。全ての要求が解放され、かつ
    /// `requestAutoPause()` が実際に一時停止させていた場合のみ再開する。
    func releaseAutoPause() {
        autoPauseRequests = max(0, autoPauseRequests - 1)
        guard autoPauseRequests == 0, didAutoPause else { return }
        didAutoPause = false
        engine.resume()
        statusText = String(localized: "Running")
        isPaused = false
    }

    func togglePause() {
        didAutoPause = false   // macOS 版 P229 と同じ: 手動トグルは自動一時停止の追跡から所有権を奪う。
        if isPaused {
            engine.resume()
            statusText = String(localized: "Running")
        } else {
            engine.pause()
            statusText = String(localized: "Paused")
            statusFields = []
            statusLamps = []
        }
        isPaused.toggle()
    }

    // MARK: - ステートのセーブ/ロード(P725)

    /// 一時的な一回限りの通知メッセージ(macOS `EmulatorViewModel.transientMessage`
    /// に相当)。`MX68KiOSApp.swift` の `statusLines` が 1 行として表示し、3 秒後に
    /// 自動で消える(`showTransientMessage(_:)`)。
    /// ★P728 でセーブ/ロード結果専用(`stateOperationMessage`)として作られたが、
    /// 実装内容は macOS 版と同型の汎用一時通知機構であり、P731 で名称を一般化した
    /// —— 1 秒周期で無条件に上書きされる `statusText` は、この種の通知には使わない。
    @Published var transientMessage: String?

    /// ★Code Review 指摘 2 により追加 —— 現在セーブ/ロード操作が進行中(ポーリング待ち)か。
    /// Menu 側でこれが true の間 `.disabled` にし、ポーリング未完了のまま 2 つ目の
    /// save/load がキューされて `stateOpTask?.cancel()` が 1 つ目の結果通知を
    /// 無言で握り潰す競合(狭いが実在するレース)を防ぐ。
    @Published var isStateOperationPending: Bool = false

    /// ★P726改訂——`Timer`(RunLoop依存)から`Task`(`@MainActor`、構造化並行性)へ
    /// 置き換えた。P725で報告された「結果メッセージが一度も表示されない」不具合
    /// (ユーザーhands-on確認、2026-09-03)への対応。RunLoopモード依存によるTimer
    /// 未発火、またはメインスレッド外での`@Published`変更という2つの仮説を
    /// 同時に排除する——`@MainActor`修飾により、ループの各反復が確実にメイン
    /// アクター上で実行されることをコンパイラが保証する。
    private var stateOpTask: Task<Void, Never>?

    /// macOS `EmulatorViewModel.showTransientMessage(_:)`(:749-757)の逐語移植。
    /// 世代カウンタで「表示中に次の操作が来て新しいメッセージへ上書きされた場合、
    /// 古い(3秒前にスケジュールされた)消去タイマーがそれを誤って消さない」ことを
    /// 保証する。
    private var transientMessageGeneration = 0

    /// `transientMessage`を設定し、3秒後に自動で消す(ユーザー要望、
    /// 2026-09-03、P727で表示は直ったが自動消去が無いことを指摘された)。
    private func showTransientMessage(_ text: String) {
        transientMessageGeneration += 1
        let generation = transientMessageGeneration
        transientMessage = text
        DispatchQueue.main.asyncAfter(deadline: .now() + 3) { [weak self] in
            guard let self, self.transientMessageGeneration == generation else { return }
            self.transientMessage = nil
        }
    }

    private static let stateFileExtension = "mxstate"

    /// クイックセーブの保存先。`DiskBookmarkStore` と同じ
    /// `~/Library/Application Support/MX68K/` 配下(macOS 版の
    /// `~/Documents/MX68K/states/` とは意図的に異ならせる —— iOS の `~/Documents` は
    /// Files.app 経由でユーザーに公開されうる場所であり、ファイルピッカーを介さない
    /// 内部管理というクイックセーブ方式の設計選択とは相性が悪いため)。
    ///
    /// ★`DiskBookmarkStore`(このディレクトリ規約自体の一次情報源)は「保存/解決の
    /// 失敗を無言にしない」自己反証可能性の規律(全経路で 1 行ログ)を確立済み。
    /// 同じディレクトリへ触れる新規 iOS コードはこの規律に揃える(「macOS 版の逐語
    /// 移植だから」は、この箇所については `try?` 握り潰しの免責にならない ——
    /// 移植元の macOS 版が書かれた時点ではこの規律自体が存在しなかった)。
    private func statesDirectory() -> URL {
        let dir = URL(fileURLWithPath: NSHomeDirectory())
            .appendingPathComponent("Library/Application Support/MX68K/states", isDirectory: true)
        do {
            try FileManager.default.createDirectory(at: dir, withIntermediateDirectories: true)
        } catch {
            mx68k_log("[Swift][iOS][P725-STATE] statesDirectory createDirectory failed: \(error)")
        }
        return dir
    }

    /// クイックセーブ: ファイルピッカーを介さず、タップ一つで自動命名保存する。
    /// ファイル名フォーマットは macOS 版 `EmulatorViewModel.saveState()`(:895-900)
    /// からの逐語移植 —— `yyyyMMdd_HHmmss` は辞書順ソートが時刻順と一致するため、
    /// `listSavedStates()` 側でファイル名文字列のソートだけで新しい順に並べられる
    /// (ファイル属性の読み出しが不要)。
    func saveState() {
        let fmt = DateFormatter()
        fmt.locale = Locale(identifier: "en_US_POSIX")
        fmt.dateFormat = "yyyyMMdd_HHmmss"
        let name = "mx68k_\(fmt.string(from: Date())).\(Self.stateFileExtension)"
        let url = statesDirectory().appendingPathComponent(name)
        let seq0 = mx68k_state_op_seq()
        guard mx68k_save_state(url.path) == 0 else {
            showTransientMessage(String(localized: "Failed to save state."))
            return
        }
        mx68k_log("[Swift][iOS][P725-STATE] saveState queued name=\(name)")
        awaitStateOp(seq0, isLoad: false, name: name)
    }

    /// クイックロード: 一覧(`StateListView`)でユーザーが選んだファイルを読み込む。
    func loadState(url: URL) {
        let seq0 = mx68k_state_op_seq()
        guard mx68k_load_state(url.path) == 0 else {
            showTransientMessage(String(localized: "Failed to load state."))
            return
        }
        mx68k_log("[Swift][iOS][P725-STATE] loadState queued name=\(url.lastPathComponent)")
        awaitStateOp(seq0, isLoad: true, name: url.lastPathComponent)
    }

    /// macOS `EmulatorViewModel.awaitStateOp`(:955-978)の非同期完了待ちを
    /// `Task`ベースへ再実装したもの(ロジックの意味論——ポーリング間隔0.05秒・
    /// タイムアウト2.0秒・rc判定——はP725から不変、実行機構のみ変更)。
    /// ★iOSには`isPaused`概念が無い前提はP725から不変(変更なし)。
    ///
    /// ★Code Review指摘により訂正——`@MainActor`は関数自体にではなく`Task`の
    ///   クロージャへ付ける。`awaitStateOp`は非`@MainActor`・非`async`の
    ///   `saveState()`/`loadState(url:)`から同期的に呼ばれる(このクラス全体は
    ///   意図的に`@MainActor`化していない、ファイル冒頭のスレッド規約コメント
    ///   参照)。関数自体を`@MainActor`にすると、非同期コンテキストを持たない
    ///   呼び出し元から直接呼べずコンパイルエラーになる(Code Reviewが実際に
    ///   `swiftc -typecheck`で再現・確認済み)。
    private func awaitStateOp(_ seq0: UInt32, isLoad: Bool, name: String) {
        stateOpTask?.cancel()
        isStateOperationPending = true
        let deadline = Date().addingTimeInterval(2.0)
        stateOpTask = Task { @MainActor [weak self] in
            while true {
                guard let self, !Task.isCancelled else { return }
                if mx68k_state_op_seq() != seq0 {
                    self.isStateOperationPending = false
                    let rc = mx68k_last_state_rc()
                    self.showTransientMessage(rc == 0
                        ? String(localized: isLoad ? "State loaded: \(name)" : "State saved: \(name)")
                        : Self.stateErrorText(rc: rc, isLoad: isLoad))
                    // ★自己反証可能性——完了処理へ実際に到達したことを示す1行。
                    mx68k_log(String(format: "[Swift][iOS][P725-STATE] awaitStateOp completed rc=%d isLoad=%d",
                                     Int(rc), isLoad ? 1 : 0))
                    return
                }
                if Date() >= deadline {
                    self.isStateOperationPending = false
                    self.showTransientMessage(String(localized:
                        "State operation did not complete (emulation stopped or paused)."))
                    mx68k_log(String(format: "[Swift][iOS][P725-STATE] awaitStateOp timedOut isLoad=%d",
                                     isLoad ? 1 : 0))
                    return
                }
                try? await Task.sleep(nanoseconds: 50_000_000)   // 0.05秒、P725から不変
            }
        }
    }

    /// macOS `EmulatorViewModel.stateErrorText(rc:isLoad:)`(:983-998)の逐語移植。
    private static func stateErrorText(rc: Int32, isLoad: Bool) -> String {
        switch rc {
        case -11:
            return String(localized: "This state file was saved by an older, incompatible version of MX68K and cannot be loaded.")
        case -15:
            return String(localized: "This state file does not match the current memory size setting.")
        case -16:   // P872: 保存したCPUコア/型と実行中のものが違う
            return String(localized: "This state file was saved with a different CPU model (X68000 / X68030 / 040turbo / 060turbo) and cannot be loaded.")
        case -18:   // P890: 保存時のハイメモリ構成(種別・サイズ)が現在の設定と異なる
            return String(localized: "This state file was saved with different High Memory settings and cannot be loaded. Match the High Memory setting in Hardware settings, then reset, before loading.")
        case -2:
            return String(localized: "Could not read or write the state file.")
        case -10, -12, -13, -14:
            return String(localized: "This state file is corrupted or invalid.")
        default:
            return isLoad
                ? String(localized: "Failed to load state.")
                : String(localized: "Failed to save state.")
        }
    }

    /// `StateListView` が表示する一覧。ファイル名文字列の降順ソートで新しい順になる
    /// (`yyyyMMdd_HHmmss` は辞書順 = 時刻順)。
    ///
    /// ★`try?` で失敗を空配列へ握り潰すと、「本当に保存ファイルが 0 件」と
    /// 「ディレクトリ読み取りに失敗した」が `StateListView` 側で区別できなくなる
    /// (自己反証可能性: 1 つの出力に複数の説明が収束する典型形)。失敗時は
    /// `DiskBookmarkStore` と同じ流儀で 1 行ログを出してから空配列を返す。
    func listSavedStates() -> [URL] {
        let dir = statesDirectory()
        do {
            let files = try FileManager.default.contentsOfDirectory(
                at: dir, includingPropertiesForKeys: nil)
            return files
                .filter { $0.pathExtension == Self.stateFileExtension }
                .sorted { $0.lastPathComponent > $1.lastPathComponent }
        } catch {
            mx68k_log("[Swift][iOS][P725-STATE] listSavedStates contentsOfDirectory failed: \(error)")
            return []
        }
    }

    /// `StateListView` のスワイプ削除から呼ばれる。
    ///
    /// ★`try?` の成否を見ずに常に同じログ文言を出すと、削除に失敗しても成功した
    /// かのような行が残る(`DiskBookmarkStore.remove(key:)` が確立した「成否を
    /// `ok:` 相当で受けてログへ埋め込む」流儀と不一致になる)。
    func deleteState(url: URL) {
        do {
            try FileManager.default.removeItem(at: url)
            mx68k_log("[Swift][iOS][P725-STATE] deleteState name=\(url.lastPathComponent) result=ok")
        } catch {
            mx68k_log("[Swift][iOS][P725-STATE] deleteState name=\(url.lastPathComponent) result=failed error=\(error)")
        }
    }

    /// P846 — Core が保持する MIDI 入出力デバイス名一覧を Swift 側へ取り込む
    /// (macOS `EmulatorViewModel.refreshMidiDeviceList()` の逐語移植)。
    /// 一覧は MIDI_Init()(init / ハードリセット)でしか更新されないため、
    /// 設定画面を開いたタイミングで読み直せば足りる。未装着時は count=0 で空になる。
    func refreshMidiDeviceList() {
        midiWired = mx68k_midi_is_wired()
        func names(count: Int32, fetch: (Int32, UnsafeMutablePointer<CChar>, Int32) -> Bool) -> [String] {
            var result: [String] = []
            var buf = [CChar](repeating: 0, count: 256)
            for i in 0..<count {
                let ok = buf.withUnsafeMutableBufferPointer { p -> Bool in
                    fetch(i, p.baseAddress!, Int32(p.count))
                }
                guard ok else { break }
                result.append(String(cString: buf))
            }
            return result
        }
        midiOutputDeviceNames = names(count: mx68k_midi_get_output_device_count()) {
            mx68k_midi_get_output_device_name($0, $1, $2)
        }
        midiInputDeviceNames = names(count: mx68k_midi_get_input_device_count()) {
            mx68k_midi_get_input_device_name($0, $1, $2)
        }
    }

    /// P706 §D-3 — macOS `EmulatorViewModel.pushConfig(_:)` の BIOS + ハードウェア部分
    /// だけを抜き出した小関数。★iOS 用に新しい既定値・新しい写像を発明しない。
    ///
    /// P712 — SASI / 内蔵SCSI / MO / CD の再送を追加した(下半分)。
    /// Windrv 系の setter は引き続き **呼ばない**
    /// (iOS 未対応、P706 §0-2 非ゴールのうち P712 でも扱わない残り)。
    /// P830 — MIDI ボード・出力先・内蔵 MT-32 の setter を追加した(CoreMIDI デバイス
    /// 選択は引き続き iOS 非対応)。P831 — 内蔵 SC-55 の設定値も写すようにした。
    /// P846 — CoreMIDI デバイス index(出力/入力)も macOS と同じ経路で送るようにした。
    private func pushConfig(_ config: EmulatorConfig) {
        // P872: CPUモデル(nil=68000、"EC030"=X68030、"68040"=X68030+040turbo[P910]、
        // "68060"=X68030+060turbo[P916])。ハードリセットで反映される
        let cpuModelValue: Int32
        switch config.hardware.cpuModel {
        case "EC030": cpuModelValue = 1
        case "68040": cpuModelValue = 2
        case "68060": cpuModelValue = 3
        default:      cpuModelValue = 0
        }
        mx68k_set_cpu_model(cpuModelValue)
        // P887: ハイメモリ(nil=なし、16=TS-6BE16相当)。X68030以外ではBridge側で無効。ハードリセットで反映
        mx68k_set_high_memory_mb(Int32(config.hardware.highMemoryMB ?? 0))
        // P889: 060turbo相当ハイメモリ(nil=なし、16〜768MB)。TS-6BE16相当とは排他(両方ならBridge側でTS-6BE16優先)
        mx68k_set_high_memory_060_mb(Int32(config.hardware.highMemory060MB ?? 0))
        config.bios.iplromPath.withCString { ipl in
            config.bios.cgromPath.withCString { cg in
                mx68k_set_bios_path(ipl, cg)
            }
        }
        // P872: 空でも常に渡す(パスを消したら Bridge 側も空にする)
        config.bios.iplrom30Path.withCString { mx68k_set_bios_path_030($0) }
        // P988: 060turbo専用 IPLROM30。空でも常に渡す(空なら Bridge 側で共有パスを使う)
        config.bios.iplrom30_060Path.withCString { mx68k_set_bios_path_030_060($0) }
        // P986: ROM30。受け渡しのみ(iOSの設定UIは無い)。空でも常に渡す
        config.bios.rom30Path.withCString { mx68k_set_rom30_path($0) }
        // P712c — SCSI ROM の再送(macOS EmulatorViewModel.swift:476-490 の逐語移植)。
        // これを呼ばないと Bridge 側 s_scsi_in_rom_loaded が false のままとなり、
        // scsi_in_bridge_install() の gate_machine && gate_rom が成立せず
        // SCSI I/O ウィンドウが恒久的に未配線になる(内蔵SCSI が認識されない)。
        if !config.bios.scsiExtRomPath.isEmpty {
            config.bios.scsiExtRomPath.withCString { path in
                mx68k_set_scsi_ext_rom_path(path)
            }
        }
        if !config.bios.scsiInRomPath.isEmpty {
            config.bios.scsiInRomPath.withCString { path in
                mx68k_set_scsi_in_rom_path(path)
            }
        }
        mx68k_set_machine_type(Int32(Self.machineTypeValue(config.hardware.machineType)))
        mx68k_set_memory_size(Int32(config.hardware.memoryMB))
        mx68k_set_clock(Int32(config.hardware.clockMHz))
        mx68k_set_fpu_enabled(config.hardware.fpuEnabled)
        mx68k_set_fpu_model(Int32(config.hardware.fpuModel ?? 68882))   // P898
        // P901: FPU ボード CZ-6BP1。設定値のみ push し、配線はハードリセットで確定する(68000系機種のみ)。
        mx68k_set_fpuboard_enabled(config.extensions.fpuBoard)
        // P1104: Mercury Unit(MK-MU1 / $ECC000)の装着設定。macOS EmulatorViewModel.swift:705と同じ
        // 位置・同じ呼出し。値はBridge側で「設定値」として保持され、配線はハードリセットで確定する。
        mx68k_set_mercury_enabled(config.extensions.mercuryUnit)
        // P757 — 音声サンプルレート(macOS `EmulatorViewModel.pushConfig` と同一呼出し)。
        // Core 側チップ(ADPCM / OPM / Mercury)の初期化レートはここで渡した値が
        // mx68k_init / ハードリセットで確定する。これを呼ばないと Core は常に
        // 44100 固定で初期化され、AudioEngine 側の読み戻し値と食い違う(P626 と同型)。
        mx68k_set_audio_sample_rate(Int32(config.audio.sampleRate))
        // ★P706 Step 5b の判断: 以下 2 本は §D-3 の setter 列挙には無いが、
        //   §C-3 の表が iOS でも **表示する**と定めた 2 つのコントロール
        //   (Machine Configuration の「External FDD Unit」と SRAM の「Capacity」)の
        //   反映先である。呼ばなければ「値だけ設定できて効かないトグル」になり、
        //   §0-4 提案(3)が禁じた壊れた UI そのものになる。§D-3 が明示的に除外して
        //   いるのは SCSI/SASI/MIDI/Mercury/Windrv 系であり、この 2 本は含まれない。
        mx68k_set_ext_fdd_enabled(config.extensions.externalFDDUnit)   // P686
        mx68k_set_sram_64k_enabled(config.extensions.sram64kEnabled)   // P493
        // P830 — MIDI ボード(CZ-6BM1)と出力先(macOS `EmulatorViewModel.pushConfig`
        // :669-686 と同内容)。内蔵 SC-55 は P831 で対応。装着・リセット送信・音源種別は
        // ハードリセットで確定、送信遅延と出力先は即時反映。
        // P846 — CoreMIDI デバイス index(midi_set_output/input_device)も、iOS 版に
        // デバイス一覧選択 UI を追加したのに合わせて macOS と同じ経路で送る
        // (macOS `EmulatorViewModel.pushConfig`:676-677 と同内容)。
        mx68k_set_midi_enabled(config.extensions.midiEnabled)
        mx68k_set_midi_reset_enabled(config.extensions.midiResetOnInit)
        mx68k_set_midi_reset_type(Int32(config.extensions.midiResetType))
        mx68k_set_midi_delay_ms(Int32(config.extensions.midiDelayMs))
        let midiDest = config.extensions.midiOutputDestination
        mx68k_set_midi_output_destination(Int32(midiDest))
        mx68k_midi_set_output_device(Int32(config.extensions.midiOutDeviceIndex))
        mx68k_midi_set_input_device(Int32(config.extensions.midiInDeviceIndex))
        mt32Enabled = (midiDest == 1)
        mt32ControlRomPath = config.extensions.mt32ControlRomPath
        mt32PcmRomPath = config.extensions.mt32PcmRomPath
        mt32PartialCount = config.extensions.mt32PartialCount
        sc55Enabled = (midiDest == 2)
        sc55Rom1Path = config.extensions.sc55Rom1Path
        sc55Rom2Path = config.extensions.sc55Rom2Path
        sc55WaveRom1Path = config.extensions.sc55WaveRom1Path
        sc55WaveRom2Path = config.extensions.sc55WaveRom2Path
        sc55WaveRom3Path = config.extensions.sc55WaveRom3Path
        // P762 — ターボの目標倍率を config から復元する(macOS
        // `EmulatorViewModel.pushConfig`:669-677 と同内容)。ターボ ON/OFF 自体は
        // 永続化しないため、ここで反映されるのは「次に ON にしたときの倍率」。
        // 既に ON の状態で設定を適用した場合だけ即時反映する。
        turboTargetMultiplier = clampTurboMultiplier(config.performance.turboTargetMultiplier)
        if isTurboActive { applyTurboState() }
        // FD アクセス高速化。Bridge 側が毎回読み直す単純グローバルなので即時反映
        // (リセット不要)。既定 false = 従来挙動。
        mx68k_set_fd_fast_access(config.fdd.fdFastAccess ? 1 : 0)

        // ------------------------------------------------------------------
        // P712 §方針3 — SASI / 内蔵SCSI / MO / CD の再送。
        //
        // macOS `EmulatorViewModel.pushConfig`(:492-580)のロジックを、実在チェック
        // (`fileExists`)だけ「ブックマーク解決 **かつ** アクセス開始の両方が成功」へ
        // 置き換えた形で移植する。macOS 側の 3 つの設計点はそのまま維持する:
        //   (1) 空文字も必ず push する(skip ではなく明示的な clear — P450 の教訓)
        //   (2) 機種ゲートは付けない(判定は Bridge が一手に担う)。ただし
        //       scsi0Path〜scsi6Path が内蔵/外付けで **共有** フィールドである
        //       ことに由来する `scsiMode == "internal"` ゲートだけは Swift 側に残る
        //       (macOS :495-506 と同じ理由。MO/CD は専用フィールドなので不要)
        //   (3) 実在チェック相当のゲートのみ掛ける
        // ------------------------------------------------------------------
        let useInternalSCSI = (config.extensions.scsiMode == "internal")
        for id in 0..<7 {
            let key = "scsi\(id)"
            // 外付けモードでは同じキー "scsi<id>" のアクセス中URLは insertSCSI/ejectSCSI が
            // ライブマウントとして管理している。pushConfig は start()/applySettings() の
            // 両方から呼ばれるため、ここで replaceAccessURL(key:with:nil) を呼ぶと
            // SCSI と無関係な設定を Apply しただけでライブマウント中のアクセスが
            // 打ち切られてしまう。外付けモードではアクセス状態に一切触れない。
            let path = useInternalSCSI ? resolvedPath(key: key) : ""
            path.withCString { mx68k_set_scsi_in_disk_path(Int32(id), $0) }
        }
        resolvedPath(key: "mo").withCString { mx68k_set_mo_path($0) }
        resolvedPath(key: "cd").withCString { mx68k_set_cd_path($0) }
        for unit in 0..<ExtensionsConfig.hddUnitCount {
            resolvedPath(key: "hdd\(unit)").withCString { mx68k_set_hdd_path(Int32(unit), $0) }
        }
        // SASI / SCSI タブ自体の前提条件なので同時に持ち込む(macOS :576/:580)。
        mx68k_set_memsw_auto_update(config.extensions.memSwitchAutoUpdate)
        mx68k_set_scsi_ext_board_installed(config.extensions.scsiMode == "external")
    }

    // P221b/P706: 新 2 値(SASI/SCSI)を C 側 enum 値へ。**macOS の
    // `EmulatorViewModel.machineTypeValue()`(:672-678)と同一の写像**を使う
    // (P706 §S-14 / §記号表)。
    private static func machineTypeValue(_ type: String) -> Int {
        switch MachineTypeMigration.normalize(type) {
        case "SASI": return 0
        case "SCSI": return 4
        default: return 4
        }
    }

    // MARK: - ディスク

    /// P706 §D-3 / 改訂 2 — 指定ドライブへディスクイメージを入れる。
    ///
    /// ★`EmulatorViewModel.mountFDD`(:1306-1332)と同じく、**メインスレッドから
    /// エミュレーションロック無しで** `mx68k_fdd_insert` を呼ぶ(macOS で確立済みの
    /// 既存方式を踏襲し、新方式を発明しない — §S-15)。
    ///
    /// 意味論も macOS `mountFDD` と同一 —— 稼働中は**ライブ差し替えのみ**でリセットせず、
    /// 確定は明示的な Reset ボタン待ち(改訂 1 で iOS も同じ挙動へ統一済み)。
    /// write protect は P937 で対応——マウント成功時に現在のトグル状態を再適用する。
    /// config への保存は ConfigManager を所有するルートビュー側で行う。
    /// - Returns: 挿入に成功したか。
    @discardableResult
    func mountDisk(drive: Int, path: String) -> Bool {
        // P729 — macOS `mountFDD`(:1306-1332)と同じく、**通常ファイル経路も含めた
        // すべてのマウント経路の入口で**、そのドライブの旧 zip 一時ディレクトリを
        // 破棄する。zip 由来のドライブへ eject を経ずに別の通常ファイルを上書き
        // マウントするケースを取りこぼさないための必須の対称性 —— これが無いと
        // 一時ディレクトリが次回起動時のスイープまでリークする。
        releaseArchiveTempDir(drive: drive)
        let result = path.withCString { mx68k_fdd_insert(Int32(drive), $0) }
        mx68k_log("[Swift][iOS] mountDisk drive=\(drive) mx68k_fdd_insert -> \(result) path=\(path)")
        guard result == 0 else {
            // P731 — `statusText` は `engine.onStatusUpdate` が約1秒周期で無条件に
            // 上書きするため、一回限りのエラー通知の宛先としては成立しない
            // (最悪1秒未満で消え、体感上「一度も表示されない」)。文言は据え置き、
            // 表示経路のみ `showTransientMessage`(3秒自動消去)へ変更。
            showTransientMessage(String(localized: "Failed to mount \((path as NSString).lastPathComponent) on FD\(drive)"))
            return false
        }
        // P937 — 現在のトグル状態を維持してマウントする(macOS版
        // `resolvedWriteProtectForNewMount`と同じ考え方)。トグル状態自体は変えない
        // (configの既存状態を再適用するだけ)ため`onFDDWriteProtectChanged`は呼ばない。
        if fddWriteProtect(drive) {
            mx68k_fdd_set_write_protect(Int32(drive), 1)
        }
        // P730 — 通常ファイル経路・ZIP単一/複数イメージ経路(`mountFDDFromArchive` は
        // 内部でここを呼ぶ)を一括カバーする Eject 再描画トリガー。
        fddMountGeneration += 1
        return true
    }

    /// P713 — macOS `EmulatorViewModel.ejectFDD(drive:)`(:1354-1368)のうち、
    /// iOS に存在する部分だけ。
    ///
    /// ★P729 で更新 —— P713 時点のこの doc は「archive 一時ディレクトリ解放・
    ///   write protect 解除はどちらも iOS 未実装機能なので持ち込まない」と
    ///   書いていたが、**その前提の片方が本サイクルで崩れた**。zip 対応を
    ///   追加した以上、archive 一時ディレクトリの解放は iOS でも必要な処理で
    ///   あり、省略は成立しない。
    ///   - archive 一時ディレクトリ解放 …… **持ち込む**(P729 で zip 対応追加)。
    ///   - write protect 解除(`restoreWriteProtectIfNeeded` 相当)…… 引き続き
    ///     **持ち込まない**。iOS には書込み禁止トグルの UI がそもそも無く
    ///     (P706 §0-2 非ゴール継続)、復元すべき「ユーザーが設定した元の状態」が
    ///     存在しない。新しい挙動を発明せず、iOS に無い機能への呼び出しを削る
    ///     だけ(hardReset / softReset / nmi と同型)。
    ///   ★P937 で更新 —— iOS にも書込み禁止トグルを追加したため、イジェクト時に
    ///     トグルを OFF へ戻す処理(macOS `resetWriteProtectOnEject` 相当)は持ち込む。
    ///     ZIP 展開前の状態への復元(`restoreWriteProtectIfNeeded`)は引き続き
    ///     持ち込まない(P937 のスコープ外、計画で明示)。
    func ejectFDD(drive: Int) {
        releaseArchiveTempDir(drive: drive)
        mx68k_log("[Swift][iOS] ejectFDD drive=\(drive)")
        mx68k_fdd_eject(Int32(drive))
        // P937 — イジェクト時は書込み禁止トグルをOFFへ戻す(macOS版
        // `resetWriteProtectOnEject`相当)。config永続化はクロージャ経由。
        setFddWriteProtect(drive, false)
        onFDDWriteProtectChanged?(drive, false)
        // P730 — Eject 自体の直後反映を明示的に保証(既存の configManager.save() 頼みの
        // 暗黙的な反映に依存しない)。
        fddMountGeneration += 1
    }

    // MARK: - 書込み禁止トグル(P937)

    /// macOS版`EmulatorViewModel.fddWriteProtect`(:1517-1525)相当。
    /// P1047 — FDD0〜FDD3の4台分。FDDメニューのトグル表示から参照するためinternal公開。
    func fddWriteProtect(_ drive: Int) -> Bool {
        switch drive {
        case 0: return fdd0WriteProtect
        case 1: return fdd1WriteProtect
        case 2: return fdd2WriteProtect
        case 3: return fdd3WriteProtect
        default: return false
        }
    }

    /// macOS版`EmulatorViewModel.setFddWriteProtect`(:1527-1535)相当。P1047でFDD0〜FDD3の4台分。
    private func setFddWriteProtect(_ drive: Int, _ v: Bool) {
        switch drive {
        case 0: fdd0WriteProtect = v
        case 1: fdd1WriteProtect = v
        case 2: fdd2WriteProtect = v
        case 3: fdd3WriteProtect = v
        default: break
        }
    }

    /// P1193/D-164 — 起動時の未挿入ドライブのWPリセットをconfigへ保存する。
    /// 保存クロージャが未登録なら保留し、`onFDDWriteProtectChanged`の`didSet`で流す。
    private func persistWriteProtectResetAtLaunch(_ drive: Int) {
        if let cb = onFDDWriteProtectChanged {
            cb(drive, false)
            mx68k_log("[Swift][iOS][P1193-WPRESET] drive=\(drive) persisted immediately")
        } else {
            pendingLaunchWPResets.append(drive)
            mx68k_log("[Swift][iOS][P1193-WPRESET] drive=\(drive) persist deferred (closure not registered yet)")
        }
    }

    /// FDDメニューの「Write Protect」トグルから呼ばれる公開API。
    func setWriteProtect(drive: Int, protect: Bool) {
        setFddWriteProtect(drive, protect)
        if protect && mx68k_fdd_is_inserted(Int32(drive)) {
            mx68k_fdd_set_write_protect(Int32(drive), 1)
        }
        // protect == false はCore側に解除関数が無くno-op
        // (Bridge/EmulatorBridge.h:262-263のコメント通り、macOS版と同じ既知の制約を継承)
        mx68k_log("[Swift][iOS] setWriteProtect drive=\(drive) protect=\(protect)")
        onFDDWriteProtectChanged?(drive, protect)   // config永続化はクロージャ経由
    }

    /// macOS版`reconcileFDDMedia`(`EmulatorViewModel.swift:1824-1857`、P443/D-7)相当の
    /// ゲスト起点イジェクト追従。iOSはSwift側にマウント済みパス追跡を持たないため、
    /// 前回ステータス更新時点の在席状態との比較(在席→非在席の遷移)でのみ判定する
    /// エッジトリガ方式とする——「挿入前に予めトグルONにしておく」使い方を誤って
    /// 即リセットしないため。
    private func reconcileFDDWriteProtect(_ status: MX68KStatus) {
        if fdd0MediaPresent && !status.fdd0_media_present {
            setFddWriteProtect(0, false)
            onFDDWriteProtectChanged?(0, false)
        }
        fdd0MediaPresent = status.fdd0_media_present
        if fdd1MediaPresent && !status.fdd1_media_present {
            setFddWriteProtect(1, false)
            onFDDWriteProtectChanged?(1, false)
        }
        fdd1MediaPresent = status.fdd1_media_present
        if fdd2MediaPresent && !status.fdd2_media_present {
            setFddWriteProtect(2, false)
            onFDDWriteProtectChanged?(2, false)
        }
        fdd2MediaPresent = status.fdd2_media_present
        if fdd3MediaPresent && !status.fdd3_media_present {
            setFddWriteProtect(3, false)
            onFDDWriteProtectChanged?(3, false)
        }
        fdd3MediaPresent = status.fdd3_media_present
    }

    // MARK: - ディスク(ZIP圧縮イメージ、P729)

    /// アーカイブ選択シートの表示状態。`showArchivePicker`が立っている間、
    /// ルートビューが`IOSSheetKind.archivePicker`を提示する。
    @Published var showArchivePicker = false
    @Published var archivePickerImages: [URL] = []
    private var archivePickerTempDir: URL?
    private var archivePickerDrive: Int = 0

    /// FDD0〜FDD3それぞれのzip展開用一時ディレクトリ(macOS版
    /// `fdd0ArchiveTempDir`〜`fdd3ArchiveTempDir`に相当)。P1047で4台分へ拡張——
    /// 旧来の`drive == 0 ? fdd0 : fdd1`三項演算のままではdrive=2/3がFD1と混線していた。
    private var fdd0ArchiveTempDir: URL?
    private var fdd1ArchiveTempDir: URL?
    private var fdd2ArchiveTempDir: URL?
    private var fdd3ArchiveTempDir: URL?

    private func archiveTempDir(_ drive: Int) -> URL? {
        switch drive {
        case 0: return fdd0ArchiveTempDir
        case 1: return fdd1ArchiveTempDir
        case 2: return fdd2ArchiveTempDir
        case 3: return fdd3ArchiveTempDir
        default: return nil
        }
    }
    private func setArchiveTempDir(_ drive: Int, _ v: URL?) {
        switch drive {
        case 0: fdd0ArchiveTempDir = v
        case 1: fdd1ArchiveTempDir = v
        case 2: fdd2ArchiveTempDir = v
        case 3: fdd3ArchiveTempDir = v
        default: break
        }
    }

    /// macOS `EmulatorViewModel.handleArchiveSelection`(:1424-1455)のうち、
    /// iOSに存在する部分だけ。requestAutoPause/releaseAutoPauseはiOSに
    /// 存在しない概念のため呼ばない(P706 §D-3で確立済みの「iOSに無い機能への
    /// 呼び出しを削るだけ、新しい挙動を発明しない」方針、hardReset等と同型)。
    /// ★P731で更新——P729時点のこのdocは「一時メッセージ表示(`showTransientMessage`
    /// 相当)もiOS未実装のため、失敗時は`statusText`へ書く」と書いていたが、その前提は
    /// 誤りだった(P728の`stateOperationMessage`機構が実質同型の一時通知機構として
    /// 既に存在していた)。P731でその機構を`showTransientMessage`へ一般化し、
    /// 失敗時はmacOS版(:1447-1453)と同じくそちらへ書く。
    func handleArchiveSelection(drive: Int, zipURL: URL) {
        let result = IOSArchiveMountService.extract(zipURL: zipURL)
        switch result {
        case .success(let archive):
            if archive.images.count == 1 {
                mountFDDFromArchive(drive: drive, extractedPath: archive.images[0].path, tempDir: archive.tempDir)
            } else {
                archivePickerImages = archive.images
                archivePickerTempDir = archive.tempDir
                archivePickerDrive = drive
                showArchivePicker = true
            }
        case .failure(let error):
            if let extractError = error as? IOSArchiveMountService.ExtractError,
               case .noDiskImageFound = extractError {
                showTransientMessage(String(localized: "No disk image found in the archive"))
            } else {
                showTransientMessage(String(localized: "Failed to extract the archive"))
            }
        }
    }

    /// macOS `EmulatorViewModel.completeArchiveSelection`(:1458-1464)の逐語移植。
    func completeArchiveSelection(_ url: URL) {
        let drive = archivePickerDrive
        let tempDir = archivePickerTempDir
        clearArchivePickerState()
        guard let tempDir else { return }
        mountFDDFromArchive(drive: drive, extractedPath: url.path, tempDir: tempDir)
    }

    /// macOS `EmulatorViewModel.cancelArchiveSelection`(:1467-1472)の逐語移植。
    func cancelArchiveSelection() {
        if let tempDir = archivePickerTempDir {
            IOSArchiveMountService.cleanup(tempDir)
        }
        clearArchivePickerState()
    }

    private func clearArchivePickerState() {
        showArchivePicker = false
        archivePickerImages = []
        archivePickerTempDir = nil
    }

    /// macOS `EmulatorViewModel.mountFDDFromArchive`(:1372-1389)のうち、
    /// iOSに存在する部分だけ。★書込み禁止の**強制**(`mx68k_fdd_set_write_protect`)
    /// はmacOS版と同じくデータ保護のため必須で持ち込む——展開先は一時ディレクトリで
    /// アプリ終了/イジェクト時に破棄されるため、書込みを許すとゲストの保存内容が
    /// 消える。macOS版が持つ「南京錠トグル表示をONにする」処理(`setFddWriteProtect`
    /// による見た目の同期)は**持ち込まない**——iOSにはそもそも書込み禁止トグルの
    /// UIが無い(P706 §0-2非ゴール)ため、表示を同期させる対象自体が存在しない。
    /// これは新しい挙動の発明ではなく、存在しないUIへの同期呼び出しを削るだけ
    /// (ejectFDD等、既存のiOS簡略化と同型)。
    /// ★P937で更新——iOSにも書込み禁止トグルUIを追加したため、上記の
    /// 「南京錠トグル表示をONにする」同期(`setFddWriteProtect`)は持ち込むようになった。
    ///
    /// ★Code Review指摘により訂正——macOS版のコメント「マウント結果によらず
    ///   記録する。失敗時も次回のマウント/イジェクト、最悪でも次回起動時の
    ///   スイープで確実に破棄される」(`EmulatorViewModel.swift:1386-1387`)は
    ///   `setFddArchiveTempDir`を**無条件**に呼ぶことを明示的な設計として
    ///   述べている。当初案は`guard mountDisk(...) else { return }`でこれを
    ///   ガードしてしまい、マウント失敗時に`setArchiveTempDir`が呼ばれず
    ///   一時ディレクトリが追跡されないまま残る(次のマウント/イジェクトでも
    ///   最終的なアプリ再起動時のスイープでも掃除されない、次回起動まで
    ///   リークする)欠陥だった。`mountDisk`の成否に関わらず
    ///   `setArchiveTempDir`を呼び、`mx68k_fdd_set_write_protect`だけを
    ///   成功時に限定する形へ訂正する。
    func mountFDDFromArchive(drive: Int, extractedPath: String, tempDir: URL) {
        releaseArchiveTempDir(drive: drive)
        let ok = mountDisk(drive: drive, path: extractedPath)
        if ok {
            mx68k_fdd_set_write_protect(Int32(drive), 1)
            // P937 — トグル表示(ロックマーク)を実際の強制保護状態と一致させ、configにも反映する。
            // mount失敗時に表示だけONになる不一致を避けるため、この`if ok`の内側に置く。
            setFddWriteProtect(drive, true)
            // P1193/D-164 — ZIPを実際にマウントできた時点でだけ、そのドライブのlastFDDxPathを空にする
            // (展開失敗・選択キャンセル・mountDisk失敗では旧ファイルが入ったままなので旧パスを残す)。
            if let cb = onFDDArchiveMounted {
                cb(drive)
                mx68k_log("[Swift][iOS][P1193-ZIPLASTPATH] drive=\(drive) lastPath cleared")
            } else {
                mx68k_log("[Swift][iOS][P1193-ZIPLASTPATH] drive=\(drive) closure not registered, lastPath NOT cleared")
            }
            onFDDWriteProtectChanged?(drive, true)
        }
        // macOS: マウント結果によらず記録する(:1386-1387)。ここを`guard`で
        // ガードしない——失敗時も一時ディレクトリの追跡・掃除は必要。
        setArchiveTempDir(drive, tempDir)
        mx68k_log("[Swift][iOS][P729-ARCHIVE] mountFDDFromArchive drive=\(drive) ok=\(ok) writeProtect=\(ok ? "forced" : "n/a")")
    }

    /// macOS `EmulatorViewModel.releaseArchiveTempDir`(:1391-1404)のうち、
    /// iOSに存在する部分だけ。restoreWriteProtectIfNeeded相当はiOS未実装の
    /// 書込み禁止トグル機構に依存するため呼ばない(§理由は上記と同型)。
    private func releaseArchiveTempDir(drive: Int) {
        guard let tempDir = archiveTempDir(drive) else { return }
        IOSArchiveMountService.cleanup(tempDir)
        setArchiveTempDir(drive, nil)
    }

    // MARK: - ディスク(SASI / 内蔵SCSI / MO / CD、P712)
    //
    // 戻り値は **8 関数すべて `(ok: Bool, message: String?)` に統一**する(§方針3 / R-B)。
    // macOS の `showTransientMessage` に相当する一時メッセージ UI が iOS には無いため、
    // 失敗理由も成功時の注記(「次回ハードリセットで反映」等)も同じ 1 本の経路で
    // 呼び出し側 View へ返し、View が 1 行として表示する。文言は macOS の
    // `showTransientMessage` 引数を **そのまま再利用**する(新しい文言を発明しない)。

    /// マウント中のセキュリティスコープ付き URL(キー → アクセス中 URL)。
    /// アプリ終了時はプロセスごと終わるため明示的な stop は不要。
    private var activeAccessURLs: [String: URL] = [:]

    /// 同じキーの旧 URL があればアクセスを閉じてから差し替える(§R-4)。
    /// insert / eject / pushConfig のすべてがこの 1 点を通る。
    private func replaceAccessURL(key: String, with url: URL?) {
        if let old = activeAccessURLs[key] {
            old.stopAccessingSecurityScopedResource()
        }
        activeAccessURLs[key] = url
    }

    /// 保存済みブックマークを解決し、アクセス開始まで成功したときだけパスを返す。
    ///
    /// ★§R-A: 「`resolve()` 成功」と「`startAccessingSecurityScopedResource()` 成功」は
    /// **別の失敗点**。どちらか一方でも失敗すれば空文字を返す —— macOS 版の
    /// `fileExists` 実在チェック(「実在しなければ空文字」)に対応する iOS 側のゲート。
    /// `started` を無視してパスだけ渡すと、`sasi.c:426` のデバイス在席判定が
    /// 「在席するが全リードが失敗する」壊れた状態を作ってしまう。
    private func resolvedPath(key: String) -> String {
        guard let url = DiskBookmarkStore.resolve(key: key),
              url.startAccessingSecurityScopedResource() else {
            replaceAccessURL(key: key, with: nil)
            return ""
        }
        replaceAccessURL(key: key, with: url)
        return url.path
    }

    /// 基本メッセージと永続化の注記を 1 本にまとめる(両方 nil なら nil)。
    private func combineMessages(_ base: String?, _ note: String?) -> String? {
        let parts = [base, note].compactMap { $0 }
        return parts.isEmpty ? nil : parts.joined(separator: " ")
    }

    /// マウント成功後の共通後処理。ブックマーク保存が失敗した場合だけ注記を返す。
    /// ★§R-D: 永続化の失敗を無言にしない。ライブマウント自体は成功しているので
    /// `ok` は真のまま、次回起動での復元が保証できない旨だけ伝える。
    private func rememberMount(key: String, url: URL) -> String? {
        replaceAccessURL(key: key, with: url)
        let saved = DiskBookmarkStore.save(key: key, url: url)
        return saved ? nil
                     : String(localized: "Mounted, but this may not be remembered after the app restarts")
    }

    /// アクセス開始に失敗したときの共通の戻り値。
    private func accessDeniedResult(_ what: String) -> (ok: Bool, message: String?) {
        mx68k_log("[Swift][iOS] \(what) startAccessing failed")
        return (false, String(localized: "Could not access the selected file"))
    }

    // MARK: SASI HDD (.hdf)

    /// SASI HDD イメージをマウントする。ブックマークキーは `"hdd<unit>"`。
    @discardableResult
    func insertHDD(unit: Int, url: URL) -> (ok: Bool, message: String?) {
        let key = "hdd\(unit)"
        guard url.startAccessingSecurityScopedResource() else {
            return accessDeniedResult("insertHDD unit=\(unit)")
        }
        let path = url.path
        let result = path.withCString { mx68k_hdd_insert(Int32(unit), $0) }
        mx68k_log("[Swift][iOS] insertHDD unit=\(unit) mx68k_hdd_insert -> \(result)")
        guard result == 0 else {
            url.stopAccessingSecurityScopedResource()
            switch result {
            case -3:
                return (false, String(localized: "HDD image size does not match a valid SASI capacity (10/20/40MB)"))
            case -4:
                return (false, String(localized: "This image may be SCSI-formatted (X68SCSI1 identifier detected). Try inserting it into a SCSI slot."))
            default:
                return (false, String(localized: "HDD image mount failed"))
            }
        }
        return (true, rememberMount(key: key, url: url))
    }

    @discardableResult
    func ejectHDD(unit: Int) -> (ok: Bool, message: String?) {
        let result = mx68k_hdd_eject(Int32(unit))
        mx68k_log("[Swift][iOS] ejectHDD unit=\(unit) mx68k_hdd_eject -> \(result)")
        guard result == 0 else {
            return (false, String(localized: "HDD eject failed"))
        }
        replaceAccessURL(key: "hdd\(unit)", with: nil)
        DiskBookmarkStore.remove(key: "hdd\(unit)")
        return (true, nil)
    }

    // MARK: SCSI (ID0-6)

    /// SCSI ディスクイメージを装着する。ブックマークキーは `"scsi<id>"`。
    ///
    /// - Parameter live: 外付けボード経路(`scsiMode == "external"`)なら `true` で、
    ///   macOS `EmulatorViewModel.insertSCSI` と同じく `mx68k_scsi_insert` を呼ぶ。
    ///   内蔵経路(`"internal"`)は `false` —— macOS 側も内蔵モードでは config への
    ///   書込みだけを行い、Bridge へは `pushConfig` の
    ///   `mx68k_set_scsi_in_disk_path` 経由で次回ハードリセット時に反映される
    ///   (`SCSISettingsView.swift:12-14, 208-215` と同じ分岐)。`mx68k_scsi_insert` は
    ///   配線確定機種が SCSI のとき `-2` を返して必ず拒否するため、内蔵モードで
    ///   呼んではならない。どちらの経路でもブックマーク保存とアクセス開始は行う。
    @discardableResult
    func insertSCSI(id: Int, url: URL, live: Bool) -> (ok: Bool, message: String?) {
        let key = "scsi\(id)"
        guard url.startAccessingSecurityScopedResource() else {
            return accessDeniedResult("insertSCSI id=\(id)")
        }
        if live {
            let path = url.path
            let result = path.withCString { mx68k_scsi_insert(Int32(id), $0) }
            mx68k_log("[Swift][iOS] insertSCSI id=\(id) mx68k_scsi_insert -> \(result)")
            guard result == 0 else {
                url.stopAccessingSecurityScopedResource()
                switch result {
                case -3:
                    return (false, String(localized: "SCSI image size is out of the valid range"))
                default:
                    return (false, String(localized: "SCSI image mount failed"))
                }
            }
        } else {
            mx68k_log("[Swift][iOS] insertSCSI id=\(id) internal mode — bookmark only (applies on hard reset)")
        }
        return (true, rememberMount(key: key, url: url))
    }

    @discardableResult
    func ejectSCSI(id: Int, live: Bool) -> (ok: Bool, message: String?) {
        if live {
            // macOS `ejectSCSI`(:1610-1614)と同じく `mx68k_scsi_eject` は void。
            mx68k_scsi_eject(Int32(id))
        }
        mx68k_log("[Swift][iOS] ejectSCSI id=\(id) live=\(live ? 1 : 0)")
        replaceAccessURL(key: "scsi\(id)", with: nil)
        DiskBookmarkStore.remove(key: "scsi\(id)")
        return (true, nil)
    }

    // MARK: SCSI MO (ID5 固定スロット)

    /// SCSI MO イメージを装着する。ブックマークキーは `"mo"`。
    ///
    /// ★スレッド安全性は macOS `insertMO`(:1649-1679)と同じ —— `Open`/`Eject` は
    /// `disk.dcache` を delete/new するため、描画スレッドの `mx68k_run_frame()` と
    /// 排他する必要がある。`engine.withEmulationLock` で Bridge 呼び出しを包む。
    /// iOS には `requestAutoPause` に相当する UI が無いので、そちらは持ち込まない。
    @discardableResult
    func insertMO(url: URL) -> (ok: Bool, message: String?) {
        guard url.startAccessingSecurityScopedResource() else {
            return accessDeniedResult("insertMO")
        }
        let path = url.path
        let result = engine.withEmulationLock {
            path.withCString { mx68k_mo_insert($0) }
        }
        mx68k_log("[Swift][iOS] insertMO mx68k_mo_insert -> \(result)")
        switch result {
        case 0:
            return (true, rememberMount(key: "mo", url: url))
        case 1:
            let note = rememberMount(key: "mo", url: url)
            return (true, combineMessages(
                String(localized: "MO image set: \(url.lastPathComponent) (takes effect after a hard reset ⌘R)"),
                note))
        case -3:
            url.stopAccessingSecurityScopedResource()
            return (false, String(localized: "MO image size must be exactly 128, 230, 540 or 640 MB"))
        case -5:
            url.stopAccessingSecurityScopedResource()
            return (false, String(localized: "The guest has locked the MO drive — eject it from the guest first"))
        default:
            url.stopAccessingSecurityScopedResource()
            return (false, String(localized: "MO image mount failed"))
        }
    }

    @discardableResult
    func ejectMO() -> (ok: Bool, message: String?) {
        let result = engine.withEmulationLock { mx68k_mo_eject() }
        mx68k_log("[Swift][iOS] ejectMO mx68k_mo_eject -> \(result)")
        switch result {
        case 0, 1:
            replaceAccessURL(key: "mo", with: nil)
            DiskBookmarkStore.remove(key: "mo")
            return (true, result == 1
                    ? String(localized: "MO image ejected (takes effect after a hard reset ⌘R)")
                    : nil)
        case -5:
            return (false, String(localized: "The guest has locked the MO drive — eject it from the guest first"))
        default:
            return (false, String(localized: "MO eject failed"))
        }
    }

    // MARK: SCSI CD-ROM (ID6 固定スロット)

    /// SCSI CD-ROM(ISO / Mode1)イメージを装着する。ブックマークキーは `"cd"`。
    /// スレッド安全性の理由づけは `insertMO` と完全に同一。
    @discardableResult
    func insertCD(url: URL) -> (ok: Bool, message: String?) {
        guard url.startAccessingSecurityScopedResource() else {
            return accessDeniedResult("insertCD")
        }
        let path = url.path
        let result = engine.withEmulationLock {
            path.withCString { mx68k_cd_insert($0) }
        }
        mx68k_log("[Swift][iOS] insertCD mx68k_cd_insert -> \(result)")
        switch result {
        case 0:
            return (true, rememberMount(key: "cd", url: url))
        case 1:
            let note = rememberMount(key: "cd", url: url)
            return (true, combineMessages(
                String(localized: "CD-ROM image set: \(url.lastPathComponent) (takes effect after a hard reset ⌘R)"),
                note))
        case -3:
            url.stopAccessingSecurityScopedResource()
            return (false, String(localized: "Not a valid CD-ROM image (must be a multiple of the 2048-byte or 2352-byte sector size)"))
        case -5:
            url.stopAccessingSecurityScopedResource()
            return (false, String(localized: "The guest has locked the CD-ROM drive — eject it from the guest first"))
        default:
            url.stopAccessingSecurityScopedResource()
            return (false, String(localized: "CD-ROM image mount failed"))
        }
    }

    @discardableResult
    func ejectCD() -> (ok: Bool, message: String?) {
        let result = engine.withEmulationLock { mx68k_cd_eject() }
        mx68k_log("[Swift][iOS] ejectCD mx68k_cd_eject -> \(result)")
        switch result {
        case 0, 1:
            replaceAccessURL(key: "cd", with: nil)
            DiskBookmarkStore.remove(key: "cd")
            return (true, result == 1
                    ? String(localized: "CD-ROM image ejected (takes effect after a hard reset ⌘R)")
                    : nil)
        case -5:
            return (false, String(localized: "The guest has locked the CD-ROM drive — eject it from the guest first"))
        default:
            return (false, String(localized: "CD-ROM eject failed"))
        }
    }
}
