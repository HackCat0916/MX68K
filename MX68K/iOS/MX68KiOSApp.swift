//
//  MX68KiOSApp.swift
//  MX68K-iOS
//
//  P702: iOS/iPadOS ターゲットの足場(雛形)を作成。
//  P703: PlaceholderView を廃し、Metal 表示 + CADisplayLink フレーム駆動の
//        実アプリ本体へ差し替えた。
//  P705: 物理/Bluetooth キーボード入力を配線。
//  P706: 設定画面(BIOS / Hardware)とブートディスク選択を配線し、
//        `xcrun simctl` による手動プロビジョニング手順を廃止した。
//  P708: 横向き(上下余白 0pt)で帯が映像へ重なる問題を解消するため、
//        余白のある軸を `DisplayViewport.face()` で判定し、余白が十分広ければ
//        左右のピラーボックス余白へ帯を再配置する。縦向きは同じ式が構造的に
//        従来の上下配置を選ぶため無変更。
//

import SwiftUI
import UIKit   // BIOS 未設定オーバーレイの下地に UIColor.systemBackground を使う。

/// P710改訂2 — `SoftKeyboardView`の実描画サイズを子から親へ伝搬するための
/// `PreferenceKey`。固定定数(静的読解による見積もり)がiPhone横向きで実測と
/// 食い違っていた反省(§改訂2)から、実サイズを都度測定する設計へ切り替えた。
private struct SoftKeyboardSizeKey: PreferenceKey {
    static var defaultValue: CGSize = .zero
    static func reduce(value: inout CGSize, nextValue: () -> CGSize) {
        value = nextValue()
    }
}

/// P835(診断専用) — 右帯の状態表示(`statusLines(axis: .vertical)`)が折り返さず
/// 収まるために必要な理想幅を、隠し計測用コピーから親へ伝搬する。
/// `SoftKeyboardSizeKey` と同型。
private struct BandContentIdealWidthKey: PreferenceKey {
    static var defaultValue: CGFloat = 0
    static func reduce(value: inout CGFloat, nextValue: () -> CGFloat) {
        value = nextValue()
    }
}

@main
struct MX68KiOSApp: App {
    var body: some Scene {
        WindowGroup {
            MX68KiOSRootView()
        }
    }
}

/// P703 — iOS のルートビュー。
///
/// ★`@StateObject` は App 構造体ではなくこのビューが持つ。App 構造体へ
/// `@StateObject` を置く設計は Monitor メニュー階層化(P566-P569)で
/// 実際に不具合の真因になった箇所であり、同じ形を再現しない。
///
/// P706 §D-1 — `ConfigManager` / `SettingsViewModel` も**このビューが所有する**。
/// ★`ConfigManager()` の生成は iOS 側でここ **1 箇所だけ**でなければならない
/// (2 インスタンスが同じ config.json へ書くと片方の変更が消える — §R-11 / CR-7)。
/// `MX68KiOSViewModel` には `ConfigManager` を持たせず、値(`EmulatorConfig`)を
/// 引数として渡す。
struct MX68KiOSRootView: View {
    @StateObject private var viewModel = MX68KiOSViewModel()
    @StateObject private var configManager = ConfigManager()
    @StateObject private var settingsViewModel = SettingsViewModel()
    /// P824 — 物理ゲームパッドのポート割当状態。`gamepadControllers` の変化で
    /// `body` を再評価させるためだけに保持する。
    /// ★`body` 内でこのプロパティを直接参照していないが、**削除してはならない**:
    ///   `@ObservedObject` はオブジェクト単位で `objectWillChange` を購読する
    ///   (プロパティ単位の読み取り追跡ではない)ため、`Self.virtualPadAvailable` が
    ///   内部で `IOSGamepadInput.shared` を静的に読む現行の設計のままで、
    ///   コントローラの接続/切断時にオーバーレイと「Pad」ボタンの状態が追随する。
    ///   `static var` 単体は値取得時点のスナップショットで、SwiftUI へ変化を通知しない。
    ///   シングルトンの寿命はプロセスと同じなので `@StateObject` ではなくこちらを使う。
    @ObservedObject private var gamepadInput = IOSGamepadInput.shared

    @State private var activeSheet: IOSSheetKind?
    /// ブートディスク取り込みの失敗文言(§B-6: 無言で何も起きない状態を作らない)。
    @State private var importError: String?
    /// P710 — 画面上ソフトキーボードの表示状態。所有者はこのルートビュー
    /// (`IOSSettingsBarButtons` へは `@Binding` で渡す)。
    /// P1225(乙) — 環境変数 `MX68K_TEST_SHOW_SKBD=1` の時だけ、出した状態で始める(試験専用。
    /// `simctl` に画面を押す命令が無く、キーボードを出した状態を自動で撮れないため)。
    @State private var showSoftKeyboard =
        ProcessInfo.processInfo.environment["MX68K_TEST_SHOW_SKBD"] == "1"
    /// P713 — FDD の Menu から「Select…」が選ばれたドライブ番号(nil = ピッカー非表示)。
    /// 所有者はこのルートビュー(`importError` / `showSoftKeyboard` と同じ流儀で
    /// `IOSSettingsBarButtons` へ `@Binding` で渡す)。FDD0/FDD1 で **1 つの状態を
    /// 共有**し、提示側も単一の共有 `.fileImporter` 1 個へ集約する(P712c の教訓)。
    @State private var pendingFDDDrive: Int?
    /// P714 — 仮想ジョイスティック(P715 でアナログスティック風パッドへ、P717 でボタン表記を A/B へ変更)の表示状態。
    /// P718 — 既定 false(ユーザーの明示的要望、2026-09-01)。起動時は非表示とし、
    /// ツールバーの「Pad」ボタンから手動で ON にする。`mouseModeEnabled` と揃う。
    /// 所有者はこのルートビュー(`showSoftKeyboard` と同じ流儀)。
    @State private var showVirtualPad = false
    /// P714 — タッチマウス(全画面相対トラックパッド)モード。既定 false。
    /// 仮想パッドとは排他 —— ON の間は仮想パッドを表示しない。
    @State private var mouseModeEnabled = false
    /// P716 — トリガーボタンのサイズ段階(0=Small / 1=Medium / 2=Large)。
    /// ★`TouchJoystickView` が同名キーを**独自に**読んでいるのと同じキーを、
    ///   ここでも読む。二重宣言だが、幅ゲート
    ///   (`TouchJoystickView.requiredWidth(forTriggerLevel:)`)の計算は
    ///   `rootGeo.size` を持つこのビュー側でしか行えないため必要な最小限の重複である
    ///   (`virtualPadOpacity` は描画側だけで完結するのでこの重複を持たない)。
    ///   閾値そのものは `TouchJoystickView` の static 関数 1 本に閉じており、
    ///   ここで再計算はしない。
    @AppStorage("triggerButtonSizeLevel") private var triggerButtonSizeLevel: Int = 0
    /// P720 — ソフトキーボード帯の不透明度。既定 1.0(= 現状の完全不透明な見た目を維持)、
    /// 範囲 0.3〜1.0。`virtualPadOpacity` と同じ理由で `@AppStorage`(ホスト側の純粋な
    /// 表示設定であり `config.json` / ハードリセット同期の対象外)。
    /// ★`SoftKeyboardView` 自体(macOS と共有)は無変更のまま、iOS 専用の呼び出し側
    ///   `softKeyboardBand(containerSize:)` が帯全体へ 1 回だけ `.opacity()` を掛ける
    ///   —— P714 の `TouchJoystickView` がコンテナ全体へ 1 回だけ適用した設計と同原則で、
    ///   個々のキーへ個別に適用はしない(macOS 側の別ウィンドウ表示への影響はゼロ)。
    @AppStorage("softKeyboardOpacity") private var softKeyboardOpacity: Double = 1.0
    /// P710改訂2 — `SoftKeyboardView`の実測サイズ。初期値は§記号表の定数(未計測時の
    /// 目安)、実際に描画されると`GeometryReader`+`PreferenceKey`で更新される。
    @State private var measuredKeyboardSize = CGSize(
        width: MX68KiOSRootView.softKeyboardIntrinsicWidth,
        height: MX68KiOSRootView.softKeyboardIntrinsicHeight)
    /// P835(診断専用) — 側方帯の実描画フレーム(`.global`)と右帯の理想幅。
    /// ログ出力にのみ使い、`body` からは読まない(レイアウトへ影響させない)。
    @State private var p835LeftBandFrame: CGRect = .zero
    @State private var p835RightBandFrame: CGRect = .zero
    @State private var p835RightIdealWidth: CGFloat = 0
    /// P840(診断専用) — ソフトキーボード帯のセーフエリア計測値。
    /// ログ出力にのみ使い、`body` からは読まない(レイアウトへ影響させない)。
    @State private var p839ChildSafeArea = EdgeInsets()
    @State private var p839BandFrame: CGRect = .zero
    @State private var p839BandSafeArea = EdgeInsets()
    /// P1225(乙) — 上下配置(`stacked`)の帯の実測の高さ。機種や文字の大きさで行数が変わるので
    /// (iPhone の縦では上の帯が2行に折り返す)決め打ちにしない。`stacked` でない間は最後の値を残す。
    /// `topBandH` はゲスト画面の上端の計算に使う(メニューの分の空きより大きい時だけ効く)。
    /// `bottomBandH` はログにだけ使う。
    @State private var topBandH: CGFloat = DisplayViewport.minBandThickness
    @State private var bottomBandH: CGFloat = DisplayViewport.minBandThickness
    /// P1225(乙、診断専用) — 実際に描かれた枠(`.global`)。`[P1226-PORTRAIT]` にだけ使う。
    @State private var p1226TopBandFrame: CGRect = .zero
    @State private var p1226MetalFrame: CGRect = .zero
    @State private var p1226BottomBandFrame: CGRect = .zero
    /// P1225(乙) — iOS の文字の大きさの設定。上のメニューの高さがこれに比例して伸びるので、
    /// ゲスト画面の上端(`stackedMenuReserve`)の計算に使う。
    @Environment(\.dynamicTypeSize) private var dynamicTypeSize

    var body: some View {
        // P834(D-80) — GeometryReader を body 最上位へ移し、帯配置(else 分岐)と
        // Metal ビューの padding を**同一の `rootGeo.size` から同一レンダーパスで**
        // 導出する。`@State` 経由の非同期更新だと起動/回転直後の 1 フレームだけ
        // 帯とゲスト画面が重なる(修正対象そのものが一瞬再現する)ため採らない。
        GeometryReader { rootGeo in
            let layout = DisplayViewport.bandLayout(container: rootGeo.size)
            ZStack(alignment: .top) {
                Color.black
                    .ignoresSafeArea()

                // P834 — reservedSide 時のみ左右を帯幅ぶん縮め、その余白へ側方帯を置く。
                EmulatorMetalView_iOS(viewModel: viewModel)
                    .padding(.horizontal, layout.placement == .reservedSide ? layout.sideWidth : 0)
                    // P1225(乙) — 上下配置の時は、高さを 4:3 に縮めて、上のメニュー(FD0… の3項目)を
                    // 開いても重ならない固定の位置に置く(外側の `ZStack(alignment: .top)` が上に揃える)。ビュー自体が 4:3 になるので、
                    // 共有の `DisplayViewport.face()` は余白 0 を返す。
                    // ★`if/else` で2つのビューに分けない —— 作り直しになり、描画の準備と
                    //   キー入力の受け手が失われる。側方配置では値が `nil` と 0 で、今までと同じ。
                    .frame(height: layout.placement == .stacked ? Self.stackedFaceHeight(container: rootGeo.size) : nil)
                    .background(bandFrameProbe { frame in
                        p1226MetalFrame = frame
                        logPortraitGeometry(container: rootGeo.size, metal: frame, trigger: "metalFrame")
                    })
                    .padding(.top, layout.placement == .stacked
                             ? Self.stackedMetalTop(container: rootGeo.size, topBandH: topBandH,
                                                    menuReserve: Self.stackedMenuReserve(dynamicTypeSize)) : 0)

                if viewModel.needsConfiguration {
                    // P706 §D-1 — BIOS 未設定時は設定画面を**全画面**で出す
                    // (macOS の RootView フォールバック MX68KApp.swift:39-40 と同じ形)。
                    // ★Metal ビューは裏で生かしたまま重ねる。ビュー階層から外して
                    //   再マウントさせると、Apply 直後にレンダラを作り直すことになる。
                    ZStack {
                        Color(uiColor: .systemBackground)
                            .ignoresSafeArea()
                        SettingsView(showCloseButton: false)
                    }
                    .frame(maxWidth: .infinity, maxHeight: .infinity)
                } else {
                    // ★P706追記(2026-08-30、ユーザー指摘): macOSは
                    //   ToolbarView(上部・Hard/Soft Reset/Interrupt/FDD)と
                    //   StatusBarView(下部・状態表示)の2段構成——同一ユーザーが
                    //   macOS版とiOS版を行き来する際の違和感を減らすため、iOSも
                    //   同じ上下配置に揃える(帯のスタイル自体は既存の半透明オーバーレイを
                    //   踏襲し、描画を覆う面積は増やさない)。
                    //
                    // ★P708: 横向きでは 4:3 面が画面高いっぱいまで拡がり**上下余白が 0pt**に
                    //   なるため、上端/下端に貼り付く帯は幾何的に必ず映像へ重なる。そこで
                    //   「向き」ではなく「**どちらの軸に余白があるか**」で配置を決める
                    //   (§C-1)。判定には新しい幾何計算を作らず、レンダラが実際に使う
                    //   `DisplayViewport.face()` と同一の純関数を呼ぶ(単一情報源)。
                    //   縦向きは `face().x == 0` により構造的に上下配置を選ぶ。
                    // ★P1225(乙): 上下配置の時だけ、ゲスト画面を上寄り(開いたメニューのすぐ下)に置き、
                    //   ソフトキーボードを状態表示1行分だけ上に置く。ここでも向きは見ず、
                    //   同じ `layout.placement == .stacked` の判定だけを使う。
                    // ★P834(D-80): 4:3 に近い横長画面(iPad Pro 12.9 等)では左右・上下とも
                    //   余白が閾値未満になり、従来の上下配置は映像へ重なっていた。判定は
                    //   `DisplayViewport.bandLayout()` へ集約し、両軸とも不足する場合は
                    //   Metal ビューを左右に縮めて帯の場所を確保する(reservedSide)。
                    let sideW = layout.sideWidth
                    // P710 §C-2 — 幅ゲート。判定式は `softKeyboardAvailable(width:)`
                    // ただ 1 本であり、ボタンの表示可否とオーバーレイの表示可否は
                    // **同じ値**を使う(閾値リテラルを 2 箇所に書かない = CR-7)。
                    let canShowKeyboard = Self.softKeyboardAvailable(width: rootGeo.size.width)
                    // P716 §変更内容 4 — 仮想パッド帯の幅ゲート。ソフトキーボードの
                    // `canShowKeyboard` と**同型**(オーバーレイの表示可否とトグル
                    // ボタンの有効/無効が同じ 1 つの値を共有する)だが、必要幅が
                    // トリガーサイズ設定に依存するため閾値は定数ではなく
                    // `requiredWidth(forTriggerLevel:)` の戻り値である。
                    // 判定式そのものは `TouchJoystickView` 側 1 本に閉じている。
                    let canShowVirtualPad =
                        rootGeo.size.width >= TouchJoystickView.requiredWidth(forTriggerLevel: triggerButtonSizeLevel)
                    // P710 §C-2 — キーボード帯は `ZStack` の後段に重ねるだけで
                    // **レイアウトに参加しない**(Metal ビューの寸法も `rootGeo.size` も
                    // 変えない)。これにより `DisplayViewport.face()` の入力が不変となり、
                    // P708 の帯配置はキーボードの表示/非表示にかかわらずビット同一になる。
                    // P1225(乙) — 位置は、側方配置では画面の下端、上下配置では下端から
                    // 状態表示1行分だけ上の固定の位置。状態表示の行が増えても動かさず、
                    // 代わりに帯をキーボードより手前に描く(下の `zIndex`)。
                    // ★帯の `VStack` の中へは移さない —— 回転のたびに作り直され、
                    //   押したままにしている SHIFT 等が外れる。
                    ZStack(alignment: .bottom) {
                        // P714 — タッチ入力のオーバーレイ。
                        //
                        // ★帯(`Group` 以下)よりも **先**に置く = 帯の下へ重ねる。
                        //   タッチマウスは画面全域を覆うため、帯より後に置くと
                        //   ツールバーのボタン(マウスモードを解除する唯一の手段)まで
                        //   飲み込んでしまい、モードから抜けられなくなる。
                        //   帯の実描画部は `.background(.black.opacity(0.6))` を持つ
                        //   細い領域だけなので、そこ以外のタッチは下のレイヤーへ届く。
                        //
                        // ★どちらもレイアウトに参加しない(Metal ビューの寸法も
                        //   `rootGeo.size` も変えない)—— P710 のソフトキーボード帯と同じ原則。
                        if mouseModeEnabled {
                            TouchMouseView()
                                .frame(maxWidth: .infinity, maxHeight: .infinity)
                        } else if showVirtualPad && Self.virtualPadAvailable && canShowVirtualPad {
                            TouchJoystickView(sideInset: sideW)
                                .frame(maxWidth: .infinity, maxHeight: .infinity)
                        }

                        Group {
                            if layout.placement != .stacked {
                                // 側方配置: 左=操作 / 右=状態(macOS の上=Toolbar / 下=StatusBar を
                                // 90° 回した先へそのまま写す。読み順も操作→状態で保たれる)。
                                HStack(spacing: 0) {
                                    // ★`width:` と `maxHeight:` は同一オーバーロードに無いため、
                                    //   可変長 frame で幅を上下限同値に固定する。
                                    //   `maxHeight: .infinity` が無いと alignment が効かず
                                    //   (高さ=内容高になり)HStack 既定の中央寄せになってしまう。
                                    sideButtonBand(canShowKeyboard: canShowKeyboard,
                                                   canShowVirtualPad: canShowVirtualPad)
                                        .frame(minWidth: sideW, maxWidth: sideW,
                                               maxHeight: .infinity, alignment: .top)
                                        // P835(診断専用) — 左帯の実描画フレーム。
                                        .background(bandFrameProbe { frame in
                                            p835LeftBandFrame = frame
                                            logBandFrame(container: rootGeo.size,
                                                         left: frame,
                                                         right: p835RightBandFrame,
                                                         rightIdealW: p835RightIdealWidth,
                                                         trigger: "leftFrame")
                                        })
                                    Spacer(minLength: 0)
                                    sideStatusBand
                                        .frame(minWidth: sideW, maxWidth: sideW,
                                               maxHeight: .infinity, alignment: .bottom)
                                        // P835(診断専用) — 右帯の実描画フレーム。
                                        .background(bandFrameProbe { frame in
                                            p835RightBandFrame = frame
                                            logBandFrame(container: rootGeo.size,
                                                         left: p835LeftBandFrame,
                                                         right: frame,
                                                         rightIdealW: p835RightIdealWidth,
                                                         trigger: "rightFrame")
                                        })
                                        // P835(診断専用) — 右帯の中身の理想幅(隠し計測用コピー)。
                                        // `.background` 内なので帯のレイアウトサイズには参加しない。
                                        .background(alignment: .topLeading) {
                                            statusLines(axis: .vertical)
                                                .fixedSize(horizontal: true, vertical: false)
                                                .background(
                                                    GeometryReader { g in
                                                        Color.clear.preference(key: BandContentIdealWidthKey.self,
                                                                               value: g.size.width)
                                                    }
                                                )
                                                .opacity(0)
                                                .allowsHitTesting(false)
                                                .accessibilityHidden(true)
                                                .onPreferenceChange(BandContentIdealWidthKey.self) { w in
                                                    guard w > 0, w != p835RightIdealWidth else { return }
                                                    p835RightIdealWidth = w
                                                    logBandFrame(container: rootGeo.size,
                                                                 left: p835LeftBandFrame,
                                                                 right: p835RightBandFrame,
                                                                 rightIdealW: w,
                                                                 trigger: "rightIdeal")
                                                }
                                        }
                                }
                            } else {
                                VStack(spacing: 0) {
                                    topBand(canShowKeyboard: canShowKeyboard,
                                            canShowVirtualPad: canShowVirtualPad)
                                        // P1225(乙) — 上の帯の高さ(高さ 0 は未確定なので捨てる)。
                                        .background(bandFrameProbe { frame in
                                            guard frame.height > 0 else { return }
                                            topBandH = frame.height
                                            p1226TopBandFrame = frame
                                            logPortraitGeometry(container: rootGeo.size, topBand: frame,
                                                                trigger: "topBandFrame")
                                        })
                                    Spacer(minLength: 0)
                                    bottomBand
                                        // P1225(乙、診断専用) — 下の帯の高さ。位置の計算には使わない。
                                        .background(bandFrameProbe { frame in
                                            guard frame.height > 0 else { return }
                                            bottomBandH = frame.height
                                            p1226BottomBandFrame = frame
                                            logPortraitGeometry(container: rootGeo.size, bottomBand: frame,
                                                                trigger: "bottomBandFrame")
                                        })
                                }
                            }
                        }
                        .frame(maxWidth: .infinity, maxHeight: .infinity)
                        // P1225(乙) — 上下配置では、帯をソフトキーボードより手前に描く。文が出て
                        // 状態表示が2行になった間も、CPU・MEM の行がキーボードに隠れない。
                        // 変えるのは重なりの順だけで、並びは変えない(作り直しは起きない)。
                        .zIndex(layout.placement == .stacked ? 1 : 0)

                        if showSoftKeyboard && canShowKeyboard {
                            // P760 — 側方ボタン帯を避ける。`leadingInset:` は帯の内部の
                            // 幅計算(スクロール要否・`minWidth`)を実際に使える幅へ
                            // 合わせる役割(縦向きは `sideW == 0` で従来どおり)。
                            // ★P772 —— 右側の状態帯も同じ `sideW` 幅なので `trailingInset:`
                            //   としても渡す。`.padding(.leading, sideW)` は廃止した:
                            //   `softKeyboardBand` が既に `availableWidth`(= 左右対称に
                            //   `sideW` ずつ差し引いた幅)ぴったりの `.frame(width:)` を
                            //   報告するため、位置決めは外側の `ZStack(alignment: .bottom)`
                            //   (水平方向は中央寄せ)の既定配置に委ねる —— 対称な幅であれば
                            //   自動的に左右へ `sideW` ずつの余白が残る。
                            softKeyboardBand(containerSize: rootGeo.size, leadingInset: sideW, trailingInset: sideW,
                                             rootSafeArea: rootGeo.safeAreaInsets)
                                // P1225(乙) — `.transition` より前に付ける(後だと、引っ込む動きが途中で切れる)。
                                .padding(.bottom, Self.keyboardBottomInset(placement: layout.placement))
                                .transition(.move(edge: .bottom))
                        }
                    }
                    .frame(maxWidth: .infinity, maxHeight: .infinity)
                    // ★ログは `body` の中では出さない(SwiftUI の body 計算は副作用を
                    //   置く場所ではない)。回転 / Stage Manager のリサイズ時だけ発火する。
                    //   ★`.onChange` は iOS 16 互換の**単一引数クロージャ形式**を使う
                    //     (iOS 17 の 2 引数形式は本ターゲットの deployment target 16.0 で使えない)。
                    .onAppear {
                        logBandGeometry(container: rootGeo.size)
                        logPortraitGeometry(container: rootGeo.size, trigger: "appear")
                    }
                    .onChange(of: rootGeo.size) { newSize in
                        logBandGeometry(container: newSize)
                        logPortraitGeometry(container: newSize, trigger: "size")
                    }
                    // P710 — トグル操作の 1 行。★ここで `showSoftKeyboard` を
                    // **書き換えない**(読むだけ)。表示可否は上の `if` の
                    // `canShowKeyboard` が担っているので、縦へ回せばキーボードは消え、
                    // 横へ戻せば元の状態のまま復帰する(§C-2)。
                    .onChange(of: showSoftKeyboard) { _ in
                        logSoftKeyboardGeometry(container: rootGeo.size, tag: "P710-SKBD-TOGGLE")
                    }
                    // P714 §変更内容 5(Code Review R-2)—— 仮想パッドが画面から
                    // 消える契機では、指を離す前でも必ず押しっぱなしを解除する。
                    // これを怠ると方向ビットが送出されたままになり、ゲスト側の
                    // キャラクターが勝手に動き続ける。
                    .onChange(of: mouseModeEnabled) { enabled in
                        if enabled {
                            // マウスモード ON = 仮想パッドは隠れる(排他)。
                            TouchJoystickInput.shared.releaseVirtualPad(reason: "mouseModeOn")
                        }
                    }
                    .onChange(of: showVirtualPad) { shown in
                        if !shown {
                            TouchJoystickInput.shared.releaseVirtualPad(reason: "padHidden")
                        }
                    }
                    // P716 — 幅ゲートは P714 §変更内容 5 が列挙した「仮想パッドが画面から
                    // 消える契機」の **3 本目**である(1: マウスモード ON / 2: トグル OFF)。
                    // 指で TRIG1 を押したまま横→縦へ回す、あるいは設定で Small→Large へ
                    // 変えて必要幅を超えると、パッドは消えるのに押下ビットは送出されたまま
                    // 残り、ゲスト側のキャラクターが勝手に動き続ける。上の 2 本と同じ
                    // 解除処理をこのゲートにも掛ける。
                    .onChange(of: canShowVirtualPad) { canShow in
                        if !canShow {
                            TouchJoystickInput.shared.releaseVirtualPad(reason: "padWidthGate")
                        }
                    }
                }
            }
            // 環境オブジェクトの付与はここ 1 箇所に集約する(macOS の MX68KApp.swift:82-86
            // と同じ方針)。シート経路では IOSSettingsSheet が明示的に付け直す。
            .environmentObject(configManager)
            .environmentObject(settingsViewModel)
            .environmentObject(viewModel)
            .iosSettingsSheet(activeSheet: $activeSheet,
                              configManager: configManager,
                              settingsViewModel: settingsViewModel,
                              viewModel: viewModel)
            // P729 — zip 展開の結果として出る選択シートの配線。
            //
            // 他のシート(`.settings` / `.loadState`)はボタンが `activeSheet` を直接
            // 立てるが、これだけは VM 側の処理結果(zip に複数イメージがあった)から
            // 出るため、起点が `viewModel.showArchivePicker` になる。提示器は
            // P578/P585 以来の規約どおり単一の `.sheet(item:)` のままにしたいので、
            // ここで**片方向に転写**する。
            // ★`.onChange` は iOS 16 互換の単一引数クロージャ形式(既存の 5 本と同じ)。
            .onChange(of: viewModel.showArchivePicker) { shown in
                // true 方向のみ駆動する。false 方向をここで `activeSheet = nil` に
                // するとシート自身の dismiss と二重に競合するため、閉じる側は
                // `.sheet(item:)` の標準的な dismiss 経路へ任せる。
                if shown { activeSheet = .archivePicker }
            }
            // ★スワイプで閉じられた場合の後始末。行タップ / Cancel ボタンの経路は
            //   `completeArchiveSelection` / `cancelArchiveSelection` が
            //   `showArchivePicker` を false へ戻すが、**スワイプ dismiss ではその
            //   どちらも呼ばれない**。その場合 `activeSheet` だけが nil に戻り、
            //   `showArchivePicker` は true のまま取り残される —— 展開先の一時
            //   ディレクトリがリークするうえ、次に zip を選んでも true→true で
            //   上の `.onChange` が発火せずシートが二度と出なくなる。
            //   ここで取りこぼしを拾い、キャンセル扱い(一時ディレクトリの破棄)にする。
            .onChange(of: activeSheet) { sheet in
                if sheet == nil && viewModel.showArchivePicker {
                    viewModel.cancelArchiveSelection()
                }
            }
            // P706 改訂 1 — 帯の Hard Reset ボタンの確認ダイアログ。
            // 文言・ボタン・ロールは macOS `ToolbarView.swift:20-28` を逐語再利用し、
            // 新しい文言を発明しない。★`.keyboardShortcut` は付けない(タッチ操作専用 UI で
            // あり、Bluetooth キーボード接続時のみ意味を持つ副次機能は本改訂のスコープ外)。
            .alert("Hard Reset", isPresented: $viewModel.showHardResetConfirm) {
                Button("Cancel", role: .cancel) { }
                Button("Reset", role: .destructive) {
                    viewModel.hardReset()
                }
            } message: {
                Text("The current state will be lost. Execute a hard reset?")
            }
            // ★`.task` はビュー ID ごとに 1 回発火するが、再出現で再発火し得る。
            //   MX68KiOSViewModel.start() 自身が `didStart` で一度きりに落とし、
            //   さらに EmulatorEngine.start() も `guard !isRunning` を持つため、
            //   多重呼び出しは無害。BIOS 未設定で保留した場合の再試行は Apply 経由
            //   (MX68KiOSViewModel.applySettings)であり、ここではない。
            .task {
                viewModel.start(config: configManager.config)
            }
            // P824 — 物理ゲームパッドの監視開始。上の `.task` とは独立させる。
            // 再発火しても `startMonitoring()` 自身の冪等ガードで多重登録されない。
            .task {
                IOSGamepadInput.shared.startMonitoring()
            }
        }
    }

    /// P710 §記号表 — ソフトキーボードを**提示してよい**最小 container 幅(pt)。
    ///
    /// 一次情報源は無く、本サイクルが新規に定める規約である。導出: 許容帯 (440, 667]
    /// —— 下限 440 = 現行 iPhone 縦向きの最大幅(iPhone 16 Pro Max)、
    /// 上限 667 = 現行 iPhone 横向きの最小幅(iPhone SE 3rd、安全領域インセット 0)。
    /// 512 はその内側にあり、かつ `766 × 2/3 ≈ 510.67` に近い丸めた近似値なので
    /// 「キャンバスの約 2/3 以上が一度に見える」という機能的な意味も持つ。
    ///
    /// ★デバイス種別(`userInterfaceIdiom`)も向き(`orientation`)も使わない ——
    ///   P708 が確立した「向きではなく、実際に効く幾何量で判定する」方針の踏襲。
    ///   幅ゲート 1 本で iPad 全向き=提示 / iPhone 横=提示 / iPhone 縦=非提示 を満たし、
    ///   さらに iPad の Slide Over・1/3 split(幅 320〜375pt)という**デバイス種別では
    ///   表現できないコンテキスト**まで正しく非提示にできる。
    private static let softKeyboardMinWidth: CGFloat = 512.0
    /// `SoftKeyboardView` の固有幅: キャンバス 766 + `.padding(12)` の左右分 12×2。
    private static let softKeyboardIntrinsicWidth: CGFloat = 790.0
    /// 同・固有高: キャンバス 218 + `.padding(12)` の上下分 12×2。
    private static let softKeyboardIntrinsicHeight: CGFloat = 242.0

    /// P710 §C-5 — 提示可否の判定は**この純関数 1 本**に閉じる。
    /// 閾値リテラルを 2 箇所に書くと「片方だけ直す」事故が必ず起きる(CR-7)。
    static func softKeyboardAvailable(width: CGFloat) -> Bool {
        width >= softKeyboardMinWidth
    }

    /// P1225(乙) — 上下配置の時のゲスト画面の高さ(幅いっぱいの 4:3)。
    /// 切り上げるのは、端数で高さが足りずに幅が縮むのを防ぐため。
    private static func stackedFaceHeight(container: CGSize) -> CGFloat {
        ceil(container.width * 3 / 4)
    }

    /// P1225(乙) — 上のメニュー(FD0…・FD1… の3項目)を開いた時の下端までの空き。安全領域の上端から数える
    /// (メニューは押したボタンの上端から開くので、上の帯の下端を基準にすると機種で足りなくなる)。
    /// 値は iOS 27.2 のシミュレータ4機種で測った物をもとにした固定値: 1項目 42 が3つ分 +
    /// 34(ボタンの上端まで・メニューの上下の余白・余裕)。標準の文字で 160。
    /// 1項目の高さは文字の大きさに比例して伸びるが、「特大」(`.xxxLarge`)で止める ——
    /// 伸ばし続けると、画面が元の真ん中より下がるため。標準(`.large`)より小さい設定でも、標準と同じ 160 で
    /// 止める(小さい側のメニューの高さは測っていないので、空きを減らさない)。
    private static func stackedMenuReserve(_ size: DynamicTypeSize) -> CGFloat {
        let category = UIContentSizeCategory(min(max(size, .large), .xxxLarge))
        let rowH = UIFontMetrics(forTextStyle: .body)
            .scaledValue(for: 42, compatibleWith: UITraitCollection(preferredContentSizeCategory: category))
        return 34 + 3 * rowH
    }

    /// P1225(乙) — 上下配置の時のゲスト画面の上端。メニューの分の空けた所に置く
    /// (上の帯の実測の方が大きい時だけ実測を使う)。背が足りない時は、映像が下へはみ出さない方を優先する。
    /// ★上限をソフトキーボードの上端にしない —— iOS 標準のキーボードで安全領域が縮んだ時に
    ///   残りが負になり、画面が上へ跳ぶため。
    private static func stackedMetalTop(container: CGSize, topBandH: CGFloat, menuReserve: CGFloat) -> CGFloat {
        min(max(topBandH, menuReserve), max(0, container.height - stackedFaceHeight(container: container)))
    }

    /// P1225(乙) — 状態表示1行分の高さ。`statusLines` の文字(10pt の等幅。固定の大きさなので
    /// iOS の文字の大きさの設定では変わらない)の1行 + `bottomBand` の `.padding(6)` の上下分 12。
    private static let statusLineBandHeight: CGFloat =
        ceil(UIFont.monospacedSystemFont(ofSize: 10, weight: .regular).lineHeight) + 12

    /// P1225(乙) — ソフトキーボードの下に空ける高さ。上下配置の時だけの**固定値**で、
    /// 状態表示の行が増えても変えない(ユーザーの指定: 状態表示に関わらず1行上)。
    private static func keyboardBottomInset(placement: DisplayViewport.BandPlacement) -> CGFloat {
        placement == .stacked ? statusLineBandHeight : 0
    }

    /// P714 §変更内容 3/4 — 仮想パッドを提示してよいか。**オーバーレイの自動非表示と
    /// トグルボタンの無効化はこの 1 つの値を共有する**(条件を 2 箇所に書かない)。
    ///
    /// = 「port0(JOY1)に物理コントローラが割り当てられていないか」。
    /// macOS 版の `inputManager.gamepadControllers[0] == nil` と同じ意味論。
    ///
    /// P824 — iOS 版が物理 Bluetooth / MFi ゲームパッドに対応したため、P714 当時の
    /// 恒真値(`true` 固定)から、`IOSGamepadInput` が管理する実際の port0 割当状態へ
    /// 差し替えた(P714 のコメントが予告していた拡張点)。port0 に物理パッドが
    /// 割り当てられている間は仮想パッドを隠し、port0 の取り合いを避ける。
    /// ★`IOSGamepadInput` は `GCController.controllers()` を直接見るのではなく、
    ///   実際にハンドラを登録してポートを割り当てたコントローラだけを記録するため、
    ///   「入力できない物理パッドのために仮想パッドを消す」事態は起きない。
    static var virtualPadAvailable: Bool {
        IOSGamepadInput.shared.gamepadControllers[0] == nil
    }

    /// macOS `ToolbarView`(上部)に対応する帯——Hard/Soft Reset・FDD0/FDD1・歯車。
    /// 描画を隠さないよう上端の細い帯だけを使う(P703以来の設計方針を継続)。
    /// ★歯車の右寄せは`IOSSettingsBarButtons`自身のHStack内Spacerが担うため、
    ///   ここでは単に全幅を与えるだけでよい(二重にSpacerを持たない)。
    /// P710 — `canShowKeyboard` を受け取るだけの関数化。帯のスタイル
    /// (`.padding(6)` / `.frame` / `.background`)は P708 から**不変**。
    /// P716 — `canShowVirtualPad`(幅ゲート)も受け取る。オーバーレイの表示条件と
    /// 「Pad」ボタンの有効/無効が**同じ値**を共有する(`canShowKeyboard` と同型)。
    private func topBand(canShowKeyboard: Bool, canShowVirtualPad: Bool) -> some View {
        IOSSettingsBarButtons(viewModel: viewModel,
                              activeSheet: $activeSheet,
                              importError: $importError,
                              showSoftKeyboard: $showSoftKeyboard,
                              canToggleSoftKeyboard: canShowKeyboard,
                              pendingFDDDrive: $pendingFDDDrive,
                              showVirtualPad: $showVirtualPad,
                              mouseModeEnabled: $mouseModeEnabled,
                              canToggleVirtualPad: Self.virtualPadAvailable && canShowVirtualPad)
            .padding(6)
            .frame(maxWidth: .infinity, alignment: .leading)
            .background(.black.opacity(0.6))
    }

    /// P708 — `topBand` の側方版。左のピラーボックス余白へ縦積みで置く。
    /// 帯のスタイル(`.padding(6)` / `.black.opacity(0.6)`)は上下配置と**共通**にする
    /// ——見た目の情報源を 2 つに割らない(§C-2)。
    /// P710 — `topBand` と同じく `canShowKeyboard` を受け取るだけの関数化。
    /// `axis: .vertical` を含め帯のスタイルは P708 から**不変**。
    /// P716 — `topBand` と同じく `canShowVirtualPad`(幅ゲート)も受け取る。
    private func sideButtonBand(canShowKeyboard: Bool, canShowVirtualPad: Bool) -> some View {
        IOSSettingsBarButtons(viewModel: viewModel,
                              activeSheet: $activeSheet,
                              importError: $importError,
                              axis: .vertical,
                              showSoftKeyboard: $showSoftKeyboard,
                              canToggleSoftKeyboard: canShowKeyboard,
                              pendingFDDDrive: $pendingFDDDrive,
                              showVirtualPad: $showVirtualPad,
                              mouseModeEnabled: $mouseModeEnabled,
                              canToggleVirtualPad: Self.virtualPadAvailable && canShowVirtualPad)
            .padding(6)
            .frame(maxWidth: .infinity, alignment: .leading)
            .background(.black.opacity(0.6))
    }

    /// 状態表示の中身。上下配置(`bottomBand`)と側方配置(`sideStatusBand`)で
    /// **同じものを共有**する —— 文言・書式を 2 箇所に複製しない。
    /// P766 — `axis` により配置先ごとの並べ方だけを切り替える(文言は共有のまま)。
    private func statusLines(axis: Axis) -> some View {
        VStack(alignment: .leading, spacing: 2) {
            if let error = viewModel.metalError {
                Text(error)
                    .foregroundStyle(.red)
            }
            if viewModel.statusFields.isEmpty && viewModel.statusLamps.isEmpty {
                Text(viewModel.statusText)
                    .foregroundStyle(.green)
            } else if axis == .vertical {
                // 側方帯: 項目ごとに1行(要望どおりの縦積み)。
                // P923 — 全行を改行(\n)で連結した単一の Text にする(D-90)。
                // P922 では行ごとに独立した Text + .lineLimit(1) にしたが、minimumScaleFactor は
                // Text 単位で独立に計算されるため、長い行(「MEM: 12MB+256MB」)だけが縮小され
                // 行ごとにフォントサイズが不揃いになった。単一 Text にすれば帯の
                // minimumScaleFactor(0.7)が内容全体に1つの縮小率として一律に適用される。
                // P777 — FD0/FD1/HDD ランプは `Text + Text` 連結で色分けを保持する(点滅なし)。
                let fieldLines = viewModel.statusFields.map { Text($0) }
                let lampLines = viewModel.statusLamps.map { lamp in
                    Text(lamp.label)
                        + Text(lamp.present ? "●" : "○")
                            .foregroundColor(lampColor(present: lamp.present, active: lamp.active))
                        // P937 — 書込み禁止トグルON時はランプ記号の直後にロックマーク
                        // (macOS `ToolbarView.swift` と同じ SF Symbol `lock.fill`)を連結する。
                        + (lamp.writeProtected ? Text(Image(systemName: "lock.fill")) : Text(""))
                }
                let lines = fieldLines + lampLines
                // 先頭行のみ改行を前置しない(項目が空でランプのみの場合も先頭から正しく連結される)。
                lines.enumerated().reduce(Text("")) { acc, item in
                    item.offset == 0 ? item.element : acc + Text("\n") + item.element
                }
                .foregroundStyle(.green)
                // 行数ちょうどに制限する: 帯全体の .lineLimit(nil)(P708)のままだと SwiftUI は
                // 縮小より折り返しを優先し、MEM 行が2行に割れる D-89 が再発する。行数を固定すると
                // 折り返しの余地が無くなり、はみ出す場合は全体が同じ率で縮小される。
                .lineLimit(lines.count)
            } else {
                // 下部帯: 従来どおり2スペース区切りの1行(横画面以外の既存見た目を維持)。
                // P777 — ランプは `Text + Text` で同じ1行へ連結(セグメントごとの色を保持)。
                viewModel.statusLamps.reduce(Text(viewModel.statusFields.joined(separator: "  "))) { line, lamp in
                    line
                        + Text("  " + lamp.label)
                        + Text(lamp.present ? "●" : "○")
                            .foregroundColor(lampColor(present: lamp.present, active: lamp.active))
                        // P937 — 縦積み版と同じくロックマークを連結する。
                        + (lamp.writeProtected ? Text(Image(systemName: "lock.fill")) : Text(""))
                }
                .foregroundStyle(.green)
            }
            // P725 — セーブ/ロード結果(成功/失敗どちらも 1 行で表示)。
            // ★P727改訂——`.secondary`(セマンティック色)は、このファイル内の他の
            //   帯要素(`statusText`=`.green`・`importError`=`.red`、いずれも明示色)
            //   という既存パターンから外れており、固定の`.black.opacity(0.6)`背景
            //   (システムのライト/ダーク設定に追従しない)との組み合わせで低コントラスト
            //   になり視認できていなかったと判断(P726適用後もメッセージが一度も
            //   表示されないというユーザーの再確認、および`awaitStateOp completed`
            //   ログにより代入自体は確実に実行されていることの独立確認による)。
            //   `.green`(実行中)・`.red`(エラー)と区別できる明示色として`.yellow`を採用。
            if let transientMessage = viewModel.transientMessage {
                Text(transientMessage)
                    .foregroundStyle(.yellow)
            }
            if let importError {
                Text(importError)
                    .foregroundStyle(.red)
            }
        }
        .font(.system(size: 10, design: .monospaced))
    }

    /// P777 — ランプ色(macOS 版 StatusBarView.swift と同一ロジック):
    /// 非在席=グレー、在席かつアクセス中/ビジー=赤、在席かつアイドル=緑。
    private func lampColor(present: Bool, active: Bool) -> Color {
        if !present { return .gray }
        return active ? .red : .green
    }

    /// macOS `StatusBarView`(下部)に対応する帯——状態表示テキスト
    /// (スクリーンショット判定用、P703以来)。
    private var bottomBand: some View {
        statusLines(axis: .horizontal)
            .padding(6)
            .frame(maxWidth: .infinity, alignment: .leading)
            .background(.black.opacity(0.6))
    }

    /// P708 §C-4 — `bottomBand` の側方版。右のピラーボックス余白へ置く。
    /// 幅が狭い(内寸 66pt 前後)なので、`statusText` 実行中相当の詳細行は
    /// P766 で項目(CPU/MEM/Speed/FD0/FD1/HDD)ごとに 1 行へ分けて縦積みする
    /// (`statusLines(axis: .vertical)`)。それでも項目単体が溢れる場合
    /// (残留リスク R-3)の保険として縮小も許す。
    private var sideStatusBand: some View {
        statusLines(axis: .vertical)
            .lineLimit(nil)
            .fixedSize(horizontal: false, vertical: true)
            .minimumScaleFactor(0.7)
            .padding(6)
            .frame(maxWidth: .infinity, alignment: .leading)
            .background(.black.opacity(0.6))
    }

    /// P710改訂2(2026-08-30、ユーザーhands-on指摘・実測ログで確定) — 最初の改訂
    /// (縦方向`needsScroll`追加)は効果が無かった。実機ログ実測: `container=750x382`
    /// (iPhone横向き)は`softKeyboardIntrinsicHeight=242`より十分大きく
    /// (`needsVScroll=0`と正しく判定されていた)、にもかかわらず最下段(XF1-5・スペース等)
    /// が押せなかった。★真因はここ——`softKeyboardIntrinsicHeight`(218キャンバス+
    /// パディング24=242という**静的読解による見積もり**)自体が、`SoftKeyboardView`の
    /// 実際の描画高さより小さかった(実測していなかった)。
    ///
    /// 固定定数に賭けるのをやめ、`GeometryReader`+`PreferenceKey`で`SoftKeyboardView`の
    /// **実際の描画サイズ**を毎回測定し、`measuredKeyboardSize`(初期値は§記号表の
    /// 定数、実測後は実測値へ更新)を根拠に`needsScroll`を決める。初回トグル直後の
    /// 1フレームだけ旧定数のままになりうるが、SwiftUIのpreference伝搬は同一レイアウト
    /// パス内で解決されるため体感的な遅延は無い。
    ///
    /// ★`.scrollDisabled(!needsScroll)`はR-1(`SoftKeyButton`の
    ///   `DragGesture(minimumDistance: 0)`とスクロールのパンの競合)への一次防壁として
    ///   維持(実測サイズが収まっていればスクロールジェスチャそのものが無効化される)。
    ///
    /// P760 —— `leadingInset` は側方ボタン帯の幅(P834 以降は `DisplayViewport.bandLayout().sideWidth`)。
    /// 帯を右へずらす `.padding(.leading:)` だけでは内部の幅計算(スクロール要否・
    /// `minWidth`)が縮小前のフル幅のままになり、需要側と供給側が食い違う。
    /// `TouchJoystickView(sideInset:)` と同型に、実際に使える幅を引数で受け取る。
    ///
    /// P772 —— `trailingInset` は右側状態帯(`sideStatusBand`、左と同じ `sideW` 幅)の分。
    /// P771 で帯が実際に幅いっぱいへ広がる設計になったことで、右側を差し引いていない
    /// 従来の `availableWidth` 計算が初めて可視化された(右の状態帯へ重なる)。
    ///
    /// P840 —— `rootSafeArea` は `[P839-SKBDGEOM]` 診断ログ専用(レイアウトには使わない)。
    private func softKeyboardBand(containerSize: CGSize, leadingInset: CGFloat = 0, trailingInset: CGFloat = 0,
                                  rootSafeArea: EdgeInsets = EdgeInsets()) -> some View {
        let availableWidth = containerSize.width - leadingInset - trailingInset
        // P771 —— 幅いっぱいに拡大する倍率。`measuredKeyboardSize`(既存の実測
        // 機構)を分母に使う。初期値は intrinsic 定数(790pt、ゼロではない)の
        // ため実質的にこのガードへは到達しないが、0除算に対する最終防壁として
        // 残す。初回描画後は実測値へ自己更新される。
        let scale = measuredKeyboardSize.width > 0
            ? availableWidth / measuredKeyboardSize.width
            : 1.0
        let scaledSize = CGSize(width: measuredKeyboardSize.width * scale,
                                height: measuredKeyboardSize.height * scale)
        // ★横スクロールは幅いっぱいに拡大するため常に不要になった(P710改訂2までの
        //   横スクロール分岐を撤廃)。縦方向だけ、極端に背が低いコンテナ(スケール後の
        //   高さがコンテナ高を超える場合)の保険として残す。
        let needsVScroll = containerSize.height < scaledSize.height
        let bandHeight = min(scaledSize.height, containerSize.height)
        // P840(診断専用) —— 計測値の更新契機ごとに同じ 1 行を出す(`trigger=` で区別)。
        // 帯側の局所値(scale 等)はここで捕捉し、計測値は引数で最新値を渡す
        // (`@State` 書き込み直後の読み戻しに依存しない)。
        let logGeom = { (child: EdgeInsets, bandFrame: CGRect, bandSafe: EdgeInsets, trigger: String) in
            logSoftKeyboardBandGeometry(rootSize: containerSize, rootSafeArea: rootSafeArea,
                                        childSafeArea: child, scale: scale, scaledSize: scaledSize,
                                        bandFrame: bandFrame, bandSafeArea: bandSafe,
                                        bandHeight: bandHeight, needsVScroll: needsVScroll,
                                        trigger: trigger)
        }
        return ScrollView(needsVScroll ? [.vertical] : [], showsIndicators: needsVScroll) {
            SoftKeyboardView()
                .background(
                    GeometryReader { contentGeo in
                        Color.clear.preference(key: SoftKeyboardSizeKey.self, value: contentGeo.size)
                            // P840(診断専用) —— 既存の preference はそのまま、ログ用に safeAreaInsets を読む。
                            .onAppear {
                                p839ChildSafeArea = contentGeo.safeAreaInsets
                                logGeom(contentGeo.safeAreaInsets, p839BandFrame, p839BandSafeArea, "childAppear")
                            }
                            .onChange(of: contentGeo.safeAreaInsets) { inset in
                                p839ChildSafeArea = inset
                                logGeom(inset, p839BandFrame, p839BandSafeArea, "childSafeArea")
                            }
                    }
                )
                // ★実測(上の GeometryReader)は scaleEffect **より前**の非スケール状態の
                //   サイズを捉える(SwiftUI の background は scaleEffect 適用前のレイアウト
                //   サイズに追従するため)。よって scale の分母が自分自身の出力に依存する
                //   循環参照にはならない。
                .scaleEffect(scale, anchor: .top)
                // `.scaleEffect` はレイアウトサイズを変えないため、スケール後の占有サイズを
                // 親レイアウトへ明示的に伝える。`anchor: .top` と揃え、alignment も
                // `.top` を明示する(P836/D-81) —— 省略時の既定 `.center` だと、
                // scaleEffect 前の未スケールなレイアウトサイズを報告し続ける子ビューが
                // 新しい(大きい)フレームの「中央」に配置され、視覚的な拡大の基準点
                // (上端固定)とずれて正味 `(scaledHeight-242)/2` だけ下方向に
                // コンテンツがずれる(最下段が画面外/操作帯の下へ押し出される)。
                .frame(width: scaledSize.width, height: scaledSize.height, alignment: .top)
        }
        .onPreferenceChange(SoftKeyboardSizeKey.self) { size in
            // ★ゼロサイズ(未計測/レイアウト前)は既定値のまま保持し、上書きしない。
            guard size.width > 0, size.height > 0 else { return }
            measuredKeyboardSize = size
        }
        .scrollDisabled(!needsVScroll)
        // ★P772 —— `ScrollView` 自体の占有幅を明示的に固定する(SwiftUI の `.frame(width:)` は
        //   親から提案された幅に関わらず、そのビュー自身が親へ報告する幅を確定させる曖昧さの
        //   無い決定的な指定 ——「ScrollView が提案幅を貪欲に占有するか」という実装依存の
        //   暗黙的挙動に一切依存しない)。これが無いと、内部コンテンツ幅だけを縮めても
        //   `ScrollView` の占有幅は縮まらず、差の半分だけ右帯へ食い込んだままになる。
        .frame(width: availableWidth, height: bandHeight)
        // P840(診断専用) —— 帯自身の `.global` フレームと safeAreaInsets。
        //   タップを奪わないよう `allowsHitTesting(false)`。
        .background(
            GeometryReader { g in
                Color.clear
                    .onAppear {
                        p839BandFrame = g.frame(in: .global)
                        p839BandSafeArea = g.safeAreaInsets
                        logGeom(p839ChildSafeArea, g.frame(in: .global), g.safeAreaInsets, "bandAppear")
                    }
                    .onChange(of: g.frame(in: .global)) { frame in
                        p839BandFrame = frame
                        logGeom(p839ChildSafeArea, frame, p839BandSafeArea, "bandFrame")
                    }
                    .onChange(of: g.safeAreaInsets) { inset in
                        p839BandSafeArea = inset
                        logGeom(p839ChildSafeArea, p839BandFrame, inset, "bandSafeArea")
                    }
            }
            .allowsHitTesting(false)
        )
        // P720 — 帯全体へ 1 回だけ適用する(`SoftKeyboardView` 内部の個々のキーには
        // 掛けない)。既定 1.0 のため、スライダーを動かすまで見た目は現状のまま。
        .opacity(softKeyboardOpacity)
    }

    /// P708 自己反証可能性 —— 分岐結果 `branch=` という**派生値だけ**でなく、
    /// その計算の**生入力(container)・中間値(face)・閾値**を同じ 1 行に併記する。
    /// これにより「横向きなのに帯が上下に出た」という観測に対し、
    /// (a) container が想定と違う / (b) `face()` の結果が想定と違う /
    /// (c) 閾値で弾かれた / (d) そもそもログが出ていない(分岐コードに未到達)
    /// を 1 行で区別できる。
    /// P834(D-80) —— 判定は `DisplayViewport.bandLayout()` の戻り値をそのまま出す
    /// (判定式をここへ重複記述しない)。`branch=` は 3 値の `mode=` へ置き換え、
    /// Metal ビューの左右縮小量 `reserve=` を併記する。純粋なログ出力のみ(状態は書かない)。
    private func logBandGeometry(container: CGSize) {
        let layout = DisplayViewport.bandLayout(container: container)
        let f = DisplayViewport.face(container: container)
        let aspect = container.height > 0 ? container.width / container.height : 0
        let numbers = String(format:
            "container=%.1fx%.1f aspect=%.3f face=(x=%.1f y=%.1f w=%.1f h=%.1f) sideW=%.1f thresholdSide=%.1f thresholdStacked=%.1f",
            container.width, container.height, aspect,
            f.x, f.y, f.w, f.h, layout.sideWidth,
            DisplayViewport.minSideBandContentWidth, DisplayViewport.minBandThickness)
        mx68k_log("[Swift][iOS][P708-BAND] \(numbers) mode=\(layout.placement) reserve=\(layout.placement == .reservedSide ? layout.sideWidth : 0)")

        // P710 自己反証可能性 —— P708 の既存行の書式は **1 文字も変えず**、
        // 同じ呼び出し点・同じ `container` から 2 行目として出す
        // (情報源を 2 つに割らない)。
        logSoftKeyboardGeometry(container: container, tag: "P710-SKBD")

        // P835(診断専用) —— 同じ呼び出し点から右帯の内容幅を出す。
        // ★reservedSide 以外では [P835-BANDFRAME] は意図的に出力しない
        //   (右帯内寸不足の検証は reservedSide でしか成立しないため)。side/stacked 時に
        //   この行が無いことは「分岐に未到達」を意味しない —— 分岐到達の判定は
        //   上の [P708-BAND] 行の `mode=` で行うこと。
        logBandFrame(container: container,
                     left: p835LeftBandFrame,
                     right: p835RightBandFrame,
                     rightIdealW: p835RightIdealWidth,
                     trigger: "size")

        // P837(診断専用) —— 分岐に依存せず無条件で出す(P835 の盲点対策)。
        logContentWidth()
    }

    /// P1225(乙、診断専用) —— 上下配置の位置を1行に出す。計算値(`faceH`・`menuReserve`・`metalTop`・`kbdInset`)と、
    /// その元の実測(`topBandH`・`bottomBandH`)と、実際に描かれた枠(`.global` の minY,maxY)を並べる。
    /// 測ったばかりの枠は引数で渡し、`@State` へ書いた直後の読み戻しに頼らない。
    /// 側方配置でも出す(`mode=` で見分ける)。その時の上下の帯の枠と高さは最後に測った古い値なので、
    /// 帯の判定は `mode=stacked` の行だけで行う。未計測の枠は 0 のまま出る。
    /// 行が無い時は、同じ所から出る `[P708-BAND]` の有無で、ログ OFF か未到達かを見分ける。
    private func logPortraitGeometry(container: CGSize, topBand: CGRect? = nil, metal: CGRect? = nil,
                                     bottomBand: CGRect? = nil, trigger: String) {
        let placement = DisplayViewport.bandLayout(container: container).placement
        let stacked = placement == .stacked
        let reserve = Self.stackedMenuReserve(dynamicTypeSize)
        let topH = topBand?.height ?? topBandH
        let bottomH = bottomBand?.height ?? bottomBandH
        let top = topBand ?? p1226TopBandFrame
        let face = metal ?? p1226MetalFrame
        let bottom = bottomBand ?? p1226BottomBandFrame
        let containerText = String(format: "container=%.1fx%.1f", container.width, container.height)
        let computed = String(format: "faceH=%.1f topBandH=%.1f bottomBandH=%.1f menuReserve=%.1f metalTop=%.1f kbdInset=%.1f",
                              stacked ? Self.stackedFaceHeight(container: container) : 0,
                              topH, bottomH,
                              stacked ? reserve : 0,
                              stacked ? Self.stackedMetalTop(container: container, topBandH: topH, menuReserve: reserve) : 0,
                              Self.keyboardBottomInset(placement: placement))
        let frames = String(format: "topBand=(%.1f,%.1f) metal=(%.1f,%.1f) bottomBand=(%.1f,%.1f)",
                            top.minY, top.maxY, face.minY, face.maxY, bottom.minY, bottom.maxY)
        mx68k_log("[Swift][iOS][P1226-PORTRAIT] \(containerText) mode=\(placement) \(computed) \(frames) trigger=\(trigger)")
    }

    /// P837(D-80継続) —— SwiftUIのレイアウト計装(P835で機能しなかった)に頼らず、
    /// UIFont+NSAttributedStringで実際のフォントメトリクスから帯内容の必要幅を
    /// 直接測る。分岐(reservedSide到達)に依存しないため、P835のBuild&Testが
    /// 陥った「対象分岐に届かない試験がPASSする」盲点を構造的に回避する。
    private func logContentWidth() {
        let font = UIFont.monospacedSystemFont(ofSize: 10, weight: .regular)
        let attrs: [NSAttributedString.Key: Any] = [.font: font]
        func w(_ s: String) -> CGFloat { (s as NSString).size(withAttributes: attrs).width }

        let cpuWorst = String(format: String(localized: "CPU: %dMHz"), 200)
        let memWorst = String(format: String(localized: "MEM: %dMB"), 12)
        // P924(D-90追加修正) — ハイメモリ有効時の表示形式もworst-case候補に含める
        // (P837当時はハイメモリ機能が存在せず漏れていた、.mx68k_cycles/P924_width_inv.md参照)。
        let memHighWorst = String(format: String(localized: "MEM: %dMB+%dMB"), 12, 768)
        let spdWorst = String(format: String(localized: "Spd: %3d%%"), 9999)
        let widths = [("cpu", cpuWorst, w(cpuWorst)), ("mem", memWorst, w(memWorst)), ("memHigh", memHighWorst, w(memHighWorst)), ("spd", spdWorst, w(spdWorst))]
        let worst = widths.map(\.2).max() ?? 0
        let detail = widths.map { String(format: "%@=\"%@\"(%.2f)", $0.0, $0.1, $0.2) }.joined(separator: " ")
        mx68k_log("[Swift][iOS][P837-CONTENTW] worst=\(String(format: "%.2f", worst)) \(detail)")
    }

    /// P835(診断専用) —— 側方帯の実描画フレームと右帯の理想幅を 1 行に併記する。
    /// 派生値だけでなく生入力(`container=`)と利用可能幅の算出元(`layout.sideWidth`)を
    /// 同じ行に出す。`trigger=` はどの契機で出た行かを示す —— 回転直後の `size` 契機では
    /// フレーム・理想幅がまだ回転前の値のことがあるため、計測値の更新時
    /// (`leftFrame`/`rightFrame`/`rightIdeal`)にも同じ行を出して鮮度を区別できるようにした。
    /// 未計測の値は 0 のまま出る。純粋なログ出力のみ(状態は書かない)。
    private func logBandFrame(container: CGSize, left: CGRect, right: CGRect,
                              rightIdealW: CGFloat, trigger: String) {
        let layout = DisplayViewport.bandLayout(container: container)
        guard layout.placement == .reservedSide else { return }
        let availW = layout.sideWidth - 12   // `.padding(6)` の左右分
        let containerText = String(format: "container=%.1fx%.1f", container.width, container.height)
        let numbers = String(format:
            "leftFrame=(%.1f,%.1f,%.1f) rightFrame=(%.1f,%.1f,%.1f) "
            + "leftAvailW=%.1f rightAvailW=%.1f rightIdealW=%.1f",
            left.minX, left.maxX, left.width,
            right.minX, right.maxX, right.width,
            availW, availW, rightIdealW)
        mx68k_log("[Swift][iOS][P835-BANDFRAME] \(containerText) mode=\(layout.placement) \(numbers) trigger=\(trigger)")
    }

    /// P840(D-81、診断専用) —— ソフトキーボード帯の上下余白非対称(H1: 背景色のセーフエリア
    /// 自動延長)を判別する 1 行。子(`SoftKeyboardView`)と帯自身の safeAreaInsets を同じ行に
    /// 並べ、派生値(scale/scaledSize/bandHeight/needsVScroll)の生入力(rootSize/measuredSize)も
    /// 併記する。未計測の値は 0 のまま出る(`trigger=` で鮮度を区別)。純粋なログ出力のみ。
    private func logSoftKeyboardBandGeometry(rootSize: CGSize, rootSafeArea: EdgeInsets,
                                             childSafeArea: EdgeInsets, scale: CGFloat,
                                             scaledSize: CGSize, bandFrame: CGRect,
                                             bandSafeArea: EdgeInsets, bandHeight: CGFloat,
                                             needsVScroll: Bool, trigger: String) {
        func insets(_ e: EdgeInsets) -> String {
            String(format: "(%.1f,%.1f,%.1f,%.1f)", e.top, e.leading, e.bottom, e.trailing)
        }
        let root = String(format: "rootSize=%.1fx%.1f", rootSize.width, rootSize.height)
        let measured = String(format: "measuredSize=%.1fx%.1f",
                              measuredKeyboardSize.width, measuredKeyboardSize.height)
        let scaled = String(format: "scale=%.4f scaledSize=%.1fx%.1f",
                            scale, scaledSize.width, scaledSize.height)
        let band = String(format: "bandFrame=(%.1f,%.1f,%.1f,%.1f)",
                          bandFrame.minX, bandFrame.maxX, bandFrame.minY, bandFrame.maxY)
        let height = String(format: "bandHeight=%.1f", bandHeight)
        mx68k_log("[Swift][iOS][P839-SKBDGEOM] \(root) rootSafeArea=\(insets(rootSafeArea)) "
                  + "\(measured) childSafeArea=\(insets(childSafeArea)) \(scaled) "
                  + "\(band) bandSafeArea=\(insets(bandSafeArea)) \(height) "
                  + "needsVScroll=\(needsVScroll ? 1 : 0) trigger=\(trigger)")
    }

    /// P835(診断専用) —— 付与先ビューの `.global` フレームを初回表示時と変化時に通知する。
    /// タップを奪わないよう `allowsHitTesting(false)`。
    private func bandFrameProbe(onFrame: @escaping (CGRect) -> Void) -> some View {
        GeometryReader { g in
            Color.clear
                .onAppear { onFrame(g.frame(in: .global)) }
                .onChange(of: g.frame(in: .global)) { frame in onFrame(frame) }
        }
        .allowsHitTesting(false)
    }

    /// P710 自己反証可能性 —— 幅ゲートの判定を出す 1 行。
    ///
    /// 「キーボードボタンが出ない」という観測に対しては
    /// (a) 幅がしきい値未満だった / (b) `geo` が想定と違う寸法を返した /
    /// (c) 分岐コードに到達していない / (d) 出ているが視認できていない
    /// の 4 通りの解釈があるため、**`gate=off` のときも必ず 1 行出す**(分母を出す設計)。
    /// 行が 1 本も無ければ (c) が確定し、行があって `width=` が想定外なら (b)、
    /// 想定どおりで `gate=off` なら (a) である。
    ///
    /// 派生値(`gate=` / `needsScroll=`)には、その計算元である生値
    /// (`container=` / `width=`)・判定に使った定数そのもの(`threshold=`)・
    /// 比較相手(`intrinsic=`)を**同じ行に併記**する —— 読者が自分で再計算して
    /// 照合できる。`shown=` は `@State` の生値。
    private func logSoftKeyboardGeometry(container: CGSize, tag: String) {
        let gate = Self.softKeyboardAvailable(width: container.width)
        // ★改訂(2026-08-30、iPhone横向き最下段クリップ修正): 縦方向のneedsScrollも
        //   横方向と同じ生値ベースでログへ出す(片方だけ計測して片方を見落とす事故を防ぐ)。
        let needsHScroll = container.width < Self.softKeyboardIntrinsicWidth
        let needsVScroll = container.height < Self.softKeyboardIntrinsicHeight
        let numbers = String(format:
            "container=%.1fx%.1f width=%.1f threshold=%.1f intrinsic=%.0fx%.0f",
            container.width, container.height, container.width,
            Self.softKeyboardMinWidth,
            Self.softKeyboardIntrinsicWidth, Self.softKeyboardIntrinsicHeight)
        mx68k_log("[Swift][iOS][\(tag)] \(numbers) gate=\(gate ? "on" : "off") "
                  + "needsHScroll=\(needsHScroll ? 1 : 0) needsVScroll=\(needsVScroll ? 1 : 0) "
                  + "shown=\(showSoftKeyboard ? 1 : 0)")
    }
}
