/* ===========================================================================
 *  P1196: じょいぽーとU君 診断スライス(使い捨て診断)[P1196-JPU-SLICE]
 * ---------------------------------------------------------------------------
 *  環境変数 MX68K_JOYPORTU_SLICE が "1"(全相)または "v"('v'相のみ)のときだけ、
 *  起動時に専用スレッドで1回、じょいぽーとU君(USB CDC、VID 0x04D8/PID 0xE6B3)と
 *  接続手順の一部をやり取りし、送受信の生値を debug.log へ記録する。
 *  送るバイトは 0x76('v')・0x31・0x00・0x4A の4種のみ("v" のときは 0x76 のみ)。
 *  P1218: "c"(COMMAND モード診断)のときは、'v' の後に 0x37(COMMAND NEW)を送り、エコー0x37を
 *  受けたら 0x4A・0x00・0x3A・0x3B・0x19・0x18・0x1B・0x1A を ACK を待たずに送って、各送信の後の
 *  受信を生値で [P1218-JPU-CMD] として記録する(0x3C・0x32・0x31 は送らない。'v' が NEW でなければ
 *  0x37 も送らない)。手順・送るバイト列の根拠は .mx68k_cycles/P1218_plan.md の記号表。
 *  P1220: "c" に加えて次の2変数を読む("1"・"v" では読まない。診断専用)。
 *   MX68K_JOYPORTU_SLICE_SEQ    = 区切り無しの16進(例 19183A)、1〜64バイト、0x3A/0x3B/0x18/0x19/0x1A/0x1B だけ。
 *     0x37 のエコーと 0x4A・0x00 の後、固定の並びの代わりにこの列を1バイトずつ送る。未設定なら P1218 の手順のまま。
 *   MX68K_JOYPORTU_SLICE_WIN_MS = 列の各送信の後の受信窓(10進ms、2〜1000、未設定300)。SEQ が無ければ無視。
 *   どちらかの値が誤っていれば、走査もせず何も送らずに終わる(stage=seq reason=bad_seq)。
 *  それ以外の値・未設定なら、ログ0行・スレッド0・USBアクセス0。
 *  MX68K_JOYPORTU_SLICE_LISTEN_MS(任意、既定1500、範囲500〜10000)は各相の観測時間。
 *  iOS ではスタブ(何もしない)。
 *  ★Swift には公開しない(EmulatorBridge.h・Bridging Header には含めない)。
 *  送信バイト列・待ち上限の根拠は .mx68k_cycles/P1196_plan.md 記号表。
 * =========================================================================== */
#ifndef MX68K_JOYPORTU_SLICE_H
#define MX68K_JOYPORTU_SLICE_H

/* run_once() の戻り値 */
#define MX68K_JPU_RC_PASS          0
#define MX68K_JPU_RC_FAIL          1
#define MX68K_JPU_RC_ABORTED     (-98)
#define MX68K_JPU_RC_UNSUPPORTED (-97)   /* iOS */

/* mx68k_init() から1回。環境変数判定→専用スレッド起動。 */
void mx68k_joyportu_slice_start(void);
/* mx68k_shutdown() から。中断要求→join。冪等。未起動ならログ0行。 */
void mx68k_joyportu_slice_shutdown(void);
/* 同期実行本体(呼出しスレッドをブロックする)。path が NULL なら IOKit で装置を探す。
 * selftest は擬似装置(pty)のパスを渡す。全相か'v'相のみかは環境変数で決まる("v" 以外は全相)。
 * P1218: "c" のときは 'v' の後 COMMAND モードの手順へ進む(全相の 0x31 以降は送らない)。 */
int  mx68k_joyportu_slice_run_once(const char* path_or_null);

#if defined(MX68K_JOYPORTU_SLICE_SELFTEST) && !defined(X68K_IOS)
/* selftest 専用(製品ビルドには含まれない) */
int  jpu_selftest_match_vidpid(int vid, int pid);      /* 1=じょいぽーとU君に一致 */
int  jpu_selftest_pick(int ncand);                     /* 0=not_found / 1=ok / 2=multiple */
int  jpu_selftest_desc_ok(const char* product);        /* 1=続行(一致 or 取得不可) / 0=不一致 */
int  jpu_selftest_listen_ms(const char* raw);          /* 観測時間の解釈結果 */
void jpu_selftest_set_path(const char* path);          /* スレッドが IOKit 走査の代わりに使うパス */
void jpu_selftest_reset(void);                         /* 起動済みフラグ等を初期状態へ戻す */
#endif

#endif /* MX68K_JOYPORTU_SLICE_H */
