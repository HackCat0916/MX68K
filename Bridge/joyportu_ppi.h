/* ===========================================================================
 *  P1210: じょいぽーとU君 NOTIFY 本体のラッパー(表 0x4D 差替え)[P1210-JPU-PPI]
 * ---------------------------------------------------------------------------
 *  $E9A000-$E9BFFF(8255 PPI)のディスパッチ表 index 0x4D をハードリセットの install で
 *  このラッパーへ差し替え、接続中のゲストの PPI アクセスをじょいぽーとU君へ写す。
 *  元の PPI_Write は必ず先に呼ぶ(Core の PortA/B/C/Ctrl・ADPCM パン・GamePad strobe は従来どおり)。
 *  接続中の PortA/B 読出しは装置の現在値を返す(GameController 入力は使わない=排他)。
 *  未接続・機能 OFF・故障停止では元関数へ渡す(従来どおり)。
 *  P1221: COMMAND モード(環境変数 MX68K_JOYPORTU_MODE=command)では、PortA/B の読出しごとに装置へ問い合わせ、
 *  まとめて届いた値(長さ前置+N バイト)は列として持って1読みに1バイトずつ返す。
 *  両ターゲットでコンパイル(プラットフォーム依存なし。iOS では通信層がスタブなので常に未接続)。
 *  写像・ゲートの根拠は .mx68k_cycles/P1210_plan.md の記号表・全ゲート判定表。
 * =========================================================================== */
#ifndef MX68K_JOYPORTU_PPI_H
#define MX68K_JOYPORTU_PPI_H

#include <stdint.h>

/* mx68k_reset_hard(エミュレーションスレッド)から。enabled は設定値(実効値は通信層の有効判定で決まる)。
 * 前区間の要約行を出してから、表を差し替える/元へ戻す。 */
void    mx68k_joyportu_ppi_install(const char* site, int enabled);
/* 要約行 [P1210-JPU-PPI] sum を1行(一度も導入していなければ0行)。COMMAND では [P1221-JPU-CMD] sum も1行。 */
void    mx68k_joyportu_ppi_summary(const char* site);
/* do_load_state の PPI_Read(0xE9A005) の直後(U-12(a))。機能 OFF・未接続なら即 return。 */
void    mx68k_joyportu_ppi_on_state_loaded(void);
/* 故障停止中か(1/0)。メインスレッドから読んでよい。 */
int     mx68k_joyportu_ppi_fault(void);

/* ---- P1222: 画面ごとの記録 [P1222-JPU-SPOFF] 用。呼ぶのはエミュレーションスレッドだけ ---- */
typedef struct {
    uint64_t acc;           /* ポートのアクセス数(課金の対象になるもの。ADPCM の BSR 下位は含まない) */
    uint64_t wait_cyc;      /* 課金したサイクル数 */
    uint64_t wait_free_n;   /* 装置へ送らず、課金もしなかったアクセス数(x=0 のときだけ増える) */
    uint64_t transfers;     /* 転送数(0x18 の数) */
    int      x_us;          /* 装置へ送らないアクセスの課金 x(µs)の今の値 */
} mx68k_jpu_charge_snap;
/* COMMAND で接続中(初期同期済み)か(1/0) */
int     mx68k_joyportu_ppi_cmd_linked(void);
/* 上の値(累計)を写す */
void    mx68k_joyportu_ppi_charge_snap(mx68k_jpu_charge_snap* out);
/* 画面の境目で1回呼ぶ。MX68K_JOYPORTU_CHARGE_US=alt のときだけ、1800フレームごとに x を 100 と 0 で入れ替える */
void    mx68k_joyportu_ppi_charge_alt_tick(void);

/* 表へ入れる関数本体 */
uint8_t mx68k_joyportu_ppi_read(uint32_t adr);
void    mx68k_joyportu_ppi_write(uint32_t adr, uint8_t d);

#endif /* MX68K_JOYPORTU_PPI_H */
