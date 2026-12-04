/* ===========================================================================
 *  P1169 (D-155 段階①): FDC Seek/Recalibrate 完了のゲスト時間待ち [P1169-FDSEEK]
 * ---------------------------------------------------------------------------
 *  内蔵ドライブ向け Seek/Recalibrate の最終パラメータバイトを Core へ渡すのを、
 *  (16−SRT)ms×ステップ数+0.64ms(XEiJ/XM6 準拠、セトリング無し)だけゲスト時間で
 *  遅らせる。Core(fdc.c)は最終バイト受信と同時に完了割込みを出すため、渡す時点を
 *  遅らせることが完了割込みの遅延になる。Fast FD Access ON では遅延しない。
 *
 *  ★Core 向けの $E94001-7 書込みは、観測ラッパー(floppyu_regprobe.c)と
 *    ふろっぴU君振り分け器(floppyu_fdc_passthrough_probe.c)の両経路とも、必ず
 *    mx68k_fdseek_core_write() を通すこと(保留バイトの順序を保つため)。
 *  ★スレッド: set_fast のみ Swift メインスレッドから呼ばれる(値の格納だけ)。
 *    それ以外はエミュレーションスレッド上の同期呼出し。
 * =========================================================================== */
#ifndef MX68K_FD_SEEK_TIMING_H
#define MX68K_FD_SEEK_TIMING_H

#include <stdint.h>

enum { FDSEEK_ENTRY_PROBE = 0, FDSEEK_ENTRY_RELAY = 1, FDSEEK_ENTRY_RELAY_RAW = 2 };

/* Core FDC への唯一の書込み口 */
void mx68k_fdseek_core_write(uint32_t adr, uint8_t data, int entry);
/* Seek/Recal(P1170 以降は RD/WR/RID も)の最終バイトを保留中なら 1 */
int  mx68k_fdseek_holding(void);
/* 走査線ごと(ゲスト時間の加算と解放判定) */
void mx68k_fdseek_tick_line(int32_t fc, int32_t vl, int32_t vt);
/* 保留バイトを今すぐ Core へ渡す(保留中でなければ何もしない) */
void mx68k_fdseek_flush(const char *reason);
/* FDC_Init() 直後に呼ぶ。保留は渡さずに破棄する(Core 側が初期化済みのため) */
void mx68k_fdseek_reset(const char *site);
void mx68k_fdseek_set_fast(int enabled);
/* 保留中の MSR 読出しを、そのときの割込みマスク別に数える(戻り値には影響しない) */
void mx68k_fdseek_note_msr_read(void);
/* 振り分け器の継続判定が保留中に呼ばれた回数(期待値0、防御用) */
void mx68k_fdseek_note_desync_relay(void);

/* ---- P1170 (D-155-b): READ/WRITE/READ ID の回転待ち・ヘッドロード [P1170-FDROT] ----
 *  同じ深さ1の遅延線で、RD(6/12)・WR(5/9)・RID(10) の最終パラメータバイトも保留する。
 *  環境変数 MX68K_FDROT_MODE=hold(既定)|measure|off、MX68K_FDROT_INTERP=a|b|r(init 時に1回読む)。 */
/* 保留中の書込みを記録する。READ/RID 保留中の $E94003 なら Core へ渡さず捨てて 1 を返す
 * (実機 FDC も実行中のデータレジスタ書込みを受け付けない)。保留中でなければ何もせず 0 */
int mx68k_fdseek_absorb_w3(uint32_t adr, uint8_t data, int entry);
/* 保留中 || Core の CB=1。owner の判定は振り分け器側で行う */
int mx68k_fdseek_core_busy_for_relay(void);

/* ---- P1181 (D-161): READ DIAGNOSTIC の診断プローブ [P1181-DIAG](観測のみ・挙動不変) ----
 *  READ DIAG の最終パラメータ受信からリザルト7バイト読出し(または次コマンド/排出/リセット)
 *  までを open とする。 */
/* open 中なら 1(読出し側で FDC_Read 前の採取をするかどうかの判定用) */
int  mx68k_fddiag_active(void);
/* Core の FDC_Read を呼んだ読出しごとに常に呼ぶ。data_ready_before/msr_before は FDC_Read の前に
 * 採取した FDC_IsDataReady()/FDC_Read(0xE94001)(open 中の $E94003 のときだけ。それ以外は -1/0) */
void mx68k_fddiag_note_read(uint32_t adr, uint8_t ret, int data_ready_before, uint8_t msr_before);

#endif /* MX68K_FD_SEEK_TIMING_H */
