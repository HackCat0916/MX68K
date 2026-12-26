/* ===========================================================================
 *  P1210: じょいぽーとU君 NOTIFY 本体の通信層(1ポート)[P1210-JPU-USB]
 * ---------------------------------------------------------------------------
 *  じょいぽーとU君(USB CDC、VID 0x04D8/PID 0xE6B3、製品名 "8255 emulator")を
 *  ハードリセットの install で1回だけ走査・接続し(U-4(a))、接続を保持したまま
 *  NOTIFY モードの受信(通知 A/B/C・ACK)を専用スレッドで分類する。
 *  送信はエミュレーションスレッドから mx68k_joyportu_usb_send_wait_ack() だけ。
 *  有効化: 環境変数 MX68K_JOYPORTU_USB(1=強制ON / 0=強制OFF / 未設定=設定に従う)。
 *  モード: 設定(mx68k_joyportu_usb_set_config_mode、既定 NOTIFY)で選ぶ(P1223)。環境変数 MX68K_JOYPORTU_MODE が
 *  notify・command ならそちらを優先(検証用。その他の値は警告1行を出して設定に従う。これだけでは有効にならない)。
 *  P1221: COMMAND では受信を分類せず輪状バッファへ積み、
 *  エミュレーションスレッドが mx68k_joyportu_usb_cmd_*() で「要求→応答」の順に取り出す。
 *  無効時はスレッド・IOKit・ログとも0。スライス(MX68K_JOYPORTU_SLICE=1/v/c、"c" は P1218 の
 *  COMMAND モード診断)と排他。
 *  iOS ではスタブ(常に「未接続」)。
 *  装置と接する関数(走査・開設・閉鎖・1バイト送信・分類器)は Bridge/joyportu_slice.c
 *  (P1196、実機で確かめた形)を複製して名前を変えたもの(スライス自体は変えない、U-3(a))。
 *  手順・待ち上限の根拠は .mx68k_cycles/P1210_plan.md の記号表・装置状態前提表。
 * =========================================================================== */
#ifndef MX68K_JOYPORTU_USB_H
#define MX68K_JOYPORTU_USB_H

#include <stdint.h>

/* 通信層の状態 */
enum {
    MX68K_JPU_ST_OFF          = 0,   /* 無効(スレッド無し) */
    MX68K_JPU_ST_WAITING      = 1,   /* 装置が見つからない(次のハードリセットまで再走査しない) */
    MX68K_JPU_ST_CONNECTING   = 2,   /* 走査・開設・'v'・モード指定の途中 */
    MX68K_JPU_ST_READY        = 3,   /* 接続中(NOTIFY または COMMAND) */
    MX68K_JPU_ST_FAILED       = 4,   /* 接続失敗('v' 応答・エコー無し、開設失敗) */
    MX68K_JPU_ST_DISCONNECTED = 5,   /* 接続後に切断(read 失敗・teardown) */
    MX68K_JPU_ST_PROBING      = 7,   /* COMMAND: 返事が無く、通信スレッドが見分けている・つなぎ直している(P1221 改訂5) */
    MX68K_JPU_ST_SLICE        = 6,   /* スライスが有効(MX68K_JOYPORTU_SLICE=1/v/c)なので起動しない */
};

/* send_wait_ack の戻り値 */
#define MX68K_JPU_TX_OK          0
#define MX68K_JPU_TX_NOTCONN   (-1)
#define MX68K_JPU_TX_TIMEOUT   (-2)
#define MX68K_JPU_TX_IOERR     (-3)
#define MX68K_JPU_TX_TXTIMEOUT (-4)   /* 送信自体が期限内に書けなかった(EAGAIN が続いた、T-S4(f)) */

#define MX68K_JPU_TX_OVERFLOW  (-5)   /* COMMAND: 受信の輪状バッファがあふれた(P1221) */

/* 装置のモード(P1221) */
#define MX68K_JPU_MODE_NOTIFY    0
#define MX68K_JPU_MODE_COMMAND   1

/* ハードリセット(エミュレーションスレッド)から。有効なら走査・接続スレッドを起こす。
 * 接続中なら、モードが同じなら何もせず、違えば閉じて新しいモードで開き直す(P1223)。待機・接続失敗・切断なら再走査する。無効なら接続を teardown する(B-6)。 */
void     mx68k_joyportu_usb_init(int config_enabled);
/* 設定のモード(MX68K_JPU_MODE_*、知らない値は NOTIFY)。値だけ控え、反映は次の init(P1223)。 */
void     mx68k_joyportu_usb_set_config_mode(int mode);
/* mx68k_shutdown から。teardown→join。冪等。 */
void     mx68k_joyportu_usb_shutdown(void);
/* 非同期の切断要求(呼出し元は待たない)。 */
void     mx68k_joyportu_usb_request_teardown(const char* reason);

int      mx68k_joyportu_usb_is_enabled(void);    /* 直近の init で有効だったか */
int      mx68k_joyportu_usb_state(void);         /* MX68K_JPU_ST_* */
uint32_t mx68k_joyportu_usb_generation(void);    /* 接続と切断で +1 */

/* 1バイト送信→ACK(0x3F)待ち。rtt_us は送信開始から ACK 受信までの時間。 */
int      mx68k_joyportu_usb_send_wait_ack(uint8_t b, int timeout_ms, uint32_t* rtt_us);

/* ---- COMMAND モード(P1221)。呼ぶのはエミュレーションスレッドだけ ---- */
/* 直近に接続スレッドを起こしたときのモード(MX68K_JPU_MODE_*) */
int      mx68k_joyportu_usb_mode(void);
/* cmd_send・cmd_request とも、直前の送信が応答の無いもの(cmd_send)だったときは、それが戻ってから 1ms たつまで
 * 待ってから送る(実時間だけ。空けないと装置が応答しなくなった記録がある、P1221_plan_rev4.md)。 */
/* 1バイト送るだけ(応答を待たない)。timeout_ms は送信自体の上限。戻り: MX68K_JPU_TX_* */
int      mx68k_joyportu_usb_cmd_send(uint8_t b, int timeout_ms);
/* 残っている受信を捨てて(stray に数える)から1バイト送り、応答を1バイト待つ。
 * rtt_us は送信開始から応答(または諦め)までの時間(上の 1ms の待ちは含まない)。戻り: MX68K_JPU_TX_* */
int      mx68k_joyportu_usb_cmd_request(uint8_t b, uint8_t* resp, int timeout_ms, uint32_t* rtt_us);
/* 返事が100ms無かったときに、見分けを通信スレッドへ頼む(改訂5)。READY → 見分け中(7)へ入れ替え、輪に残っている
 * バイトは「遅れて届いた分」へ移す。呼出し元は待たない。戻り: 見分けの番号(1から)/ 0=接続中でない(頼めない)。
 * 通信スレッドは、1秒まで聞く → 19・3A を各1回送る → 返事があれば世代を進めて READY へ戻す /
 * 無ければ閉じて 5〜180秒後に7回までつなぎ直す → 戻らなければ終わる(probe_end)。 */
int      mx68k_joyportu_usb_cmd_probe(void);
/* 続く n バイトを最大 timeout_us 待って buf へ取り出す。got には取り出せた数。戻り: MX68K_JPU_TX_* */
int      mx68k_joyportu_usb_cmd_recv(uint8_t* buf, int n, int64_t timeout_us, int* got);

typedef struct {
    uint64_t stray;       /* 要求の直前に残っていて捨てたバイト数 */
    uint64_t overflow;    /* 輪状バッファに入らなかったバイト数 */
    uint32_t ring_now;    /* いま残っているバイト数 */
    /* 応答の無い送信の後の間隔(P1221 改訂4) */
    uint64_t send_nr;         /* 応答の無い送信(cmd_send)の総数 */
    uint64_t gap_wait_n;      /* 次の送信の前に待った回数 */
    uint64_t gap_wait_us;     /* 待った時間の合計(実測) */
    uint32_t gap_wait_max_us;
    uint32_t gap_last_us;     /* 直近の cmd_send・cmd_request の前に待った時間(0=待たず) */
    uint64_t gap_hist[4];     /* 直前が応答の無い送信だったとき、待つ前の経過: 50µs未満/200µs未満/1ms未満/1ms以上 */
    /* 返事なしの見分け(P1221 改訂5) */
    int64_t  last_send_us;    /* 直近の cmd_send・cmd_request の送信の直前の時刻 */
    int64_t  ready_us;        /* 今の接続が READY になった時刻(閉じずに再開した場合は変わらない) */
    uint32_t wake_late_us;    /* 通信スレッドの、直前1秒で最も長かった目覚めの遅れ(時間切れで起きた回だけ) */
    uint32_t wake_n;          /* その標本数 */
    uint64_t late, lost, reopen_ok, gave_up;   /* 見分けの結果の数 */
    uint64_t probe_us;        /* 返事なしから、再開または終わりまでの時間の合計 */
    int      probe_end;       /* 再開せずに終わった理由 MX68K_JPU_PROBE_* */
} mx68k_jpu_cmd_stats;
enum { MX68K_JPU_PROBE_NONE = 0, MX68K_JPU_PROBE_GAVE_UP, MX68K_JPU_PROBE_DISCONNECT, MX68K_JPU_PROBE_ABORTED };
void     mx68k_joyportu_usb_get_cmd_stats(mx68k_jpu_cmd_stats* out);

/* 装置キャッシュ(受信スレッドが通知で更新。値は復号後) */
uint8_t  mx68k_joyportu_usb_cache_a(void);
uint8_t  mx68k_joyportu_usb_cache_b(void);
uint8_t  mx68k_joyportu_usb_cache_c(void);

typedef struct {
    uint32_t gen;
    int      state;
    uint64_t rx_total, rx_a, rx_b, rx_c, rx_ack, rx_mode, rx_unknown, rx_version, rx_echo;
    uint64_t unsolicited_acks;
    int64_t  t_last_rx_us;      /* 最後の受信時刻(CLOCK_MONOTONIC µs、0=未受信) */
    char     dev[256];          /* 接続した装置の BSD パス */
    char     vhex[32];          /* 'v' 応答の16進 */
} mx68k_jpu_usb_stats;
void     mx68k_joyportu_usb_get_stats(mx68k_jpu_usb_stats* out);
int64_t  mx68k_joyportu_usb_now_us(void);

/* Swift 公開(EmulatorBridge.h にも宣言): ポートを開かない軽量列挙。
 * >=0=一致数 / -1=照会失敗 / -2=iOS */
int32_t  mx68k_joyportu_usb_device_present(void);

#if defined(MX68K_JOYPORTU_SELFTEST) && !defined(X68K_IOS)
/* selftest 専用(製品ビルドには含まれない) */
void     jpu_usb_selftest_set_path(const char* path);   /* 走査の代わりに使うパス */
void     jpu_usb_selftest_hold_teardown(int hold);      /* 1 の間は teardown 要求を処理しない */
int      jpu_usb_selftest_match_vidpid(int vid, int pid);
int      jpu_usb_selftest_pick(int ncand);
int      jpu_usb_selftest_kind(uint8_t b);              /* 0=A 1=B 2=C 3=ACK 4=MODE 5=UNK */
int      jpu_usb_selftest_fd_hupcl(void);               /* 開設中の fd の HUPCL(1/0、未接続 -1) */
void     jpu_usb_selftest_wait_idle(int timeout_ms);    /* 接続スレッドの終了を待つ */
/* COMMAND の送信側の記録(P1221 改訂4、間隔の検査用)。t0=送信の直前、t1=送信が戻った時刻(µs、未了は0) */
typedef struct { uint8_t b; int64_t t0, t1; } jpu_usb_selftest_tx;
int      jpu_usb_selftest_tx_count(void);
int      jpu_usb_selftest_tx_get(int i, jpu_usb_selftest_tx* out);   /* i 番目(0から)。無ければ 0 */
void     jpu_usb_selftest_drop_ms(int ms);              /* これから ms の間に届いたバイトを Mac 側で捨てる(返事なしの模擬) */
void     jpu_usb_selftest_reopen_div(int div);          /* つなぎ直しの時刻を割る数(既定1) */
void     jpu_usb_selftest_resume_delay_ms(int ms);      /* 再開で「世代を進める」と「READY へ戻す」の間を広げる */
void     jpu_usb_selftest_mode_gap_ms(int ms);          /* モードを替えて開くまでの空け(既定5000、P1223) */
void     jpu_usb_selftest_set_last_nr(int64_t t_us);    /* 最後の応答なし送信の時刻を差し替える(時刻が戻った場合の検査) */
#endif

#endif /* MX68K_JOYPORTU_USB_H */
