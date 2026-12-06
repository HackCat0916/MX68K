/* Bridge/opm_shadow.h — 内部専用。m68000_bridge.c(書き手、CPU 書き込みフック経由)
 * と EmulatorBridge.c(読み手/書き手、ステートのセーブ/ロード経由)で共有する。
 * Swift 向けの契約には含まれない。
 *
 * P479 (D-41 症状1): OPM (YM2151) チップには、レジスタファイルを読み戻す Core 側の
 * API が無い(opm.h:88 の GetReg は宣言のみで定義されておらず、class OPM は
 * 生のレジスタ配列を保持しない)ため、ステートのスナップショットはチップ自体から
 * 音色パラメータを取り込めない。そこで Bridge が OPM バスポートへ届くゲストの
 * 書き込みをすべてシャドウし、そのシャドウをステートファイル内へ保存して、
 * ロード時にチップへ再生(リプレイ)する。
 *
 * 既知の制限: DMA 駆動の書き込みは CPU 書き込みフックを通らないため、
 * シャドウされない。OPM を DMA 転送先とする X68000 の音楽ドライバは存在しない
 * (DMAC のデバイス割り当てに OPM の DREQ 相当が無い、dmac.c:398-403)ため、
 * これは理論上の抜けにすぎない。 */
#ifndef OPM_SHADOW_H
#define OPM_SHADOW_H

#include <stdint.h>

/* 各 OPM レジスタ番号へ最後に書き込まれた値(添字 = レジスタ番号)と、
 * レジスタごとの「一度でも書き込まれたか」フラグ。ロード時はゲストが実際に
 * 設定したレジスタだけをリプレイする。 */
extern uint8_t g_opm_shadow[256];
extern uint8_t g_opm_written[256];

/* レジスタ 0x19 は 1 つのレジスタ番号に独立した 2 つの変数を持ち、bit7 で
 * 選択される (opm.cpp:219-221): bit7=1 -> PMD, bit7=0 -> AMD。単純な 256 要素の
 * シャドウでは最後に書かれた方しか残らないため、両者それぞれに専用の格納先 +
 * 書き込み済みフラグを持たせる。 */
extern uint8_t g_opm_reg19_pmd, g_opm_reg19_amd;
extern uint8_t g_opm_reg19_pmd_written, g_opm_reg19_amd_written;

/* レジスタ 0x08 (KEYON) はデータバイト自体にチャンネル番号 (bits0-2) を、
 * bits3-6 にオペレータごとのゲートマスクを持つため、単純な 256 要素のシャドウでは
 * 最後のチャンネルのマスクしか残らない(レジスタ番号は常に 0x08 で、チャンネル
 * ごとには分かれない)。チャンネルごとの専用配列が必要となる。
 * ビット配置は Core/px68k/fmgen/fmgen.cpp:793-799 と照合済み
 * (Channel4::KeyControl): bit0=op0, bit1=op1, bit2=op2, bit3=op3。 */
extern uint8_t g_opm_keyon[8];

/* OPM バスは 2 段ラッチ(アドレス書き込み→データ書き込み)であり、これは
 * Core 内部の CurReg の Bridge 側ミラーである。 */
extern uint8_t g_opm_curreg;

/* シャドウ全体をクリアする。実チップを(再)初期化するすべての箇所から呼ばれ、
 * シャドウとチップの同期を保つ。定義は m68000_bridge.c。 */
void p479_opm_shadow_reset(void);

/* P1190 (D-163): OPM レジスタ書込み列を XEiJ opmlog.dat 互換形式で出力する診断プローブ。
 * コンパイル時に 1 でも、実行時は環境変数 MX68K_DEBUG_OPMLOG=1 のときだけ有効(既定 OFF)。
 * m68000_bridge.c(薄いフック: 計数・時刻算出・PC/IPL 取得)から呼び、状態とファイル I/O は
 * すべて EmulatorBridge.c 側に置く(状態の置き場所は1か所)。ゲストに対しては read-only。 */
#define P1190_OPMLOG_ENABLE 1
#if P1190_OPMLOG_ENABLE
extern int      g_p1190_opmlog_on;     /* 環境変数で有効化されたか(フック側は分岐1回で抜ける) */
extern uint64_t g_p1190_opmlog_ns0;    /* ログ開始時の g_mx68k_guest_ns(t_us の起点) */
void p1190_opmlog_load_env(void);
void p1190_opmlog_frame_begin(int frame, int clock_mhz, int32_t clk_num, int32_t clk_den);
void p1190_opmlog_frame_gen(int frame, int audio_frames, double vsync_hz);
void p1190_opmlog_shutdown(void);
void p1190_opmlog_record(uint8_t reg, uint8_t data, uint32_t t_us, uint64_t gns_base,
                         int32_t raw, uint32_t pc, uint8_t ipl, int32_t num, int32_t den);
void p1190_opmlog_count_addr(void);         /* wr_addr(アドレスラッチ書込み数) */
void p1190_opmlog_count_adpcm(void);        /* adpcm_w($E92000-$E92003 奇数側への書込み数) */
void p1190_opmlog_count_raw_outside(void);  /* raw_outside(m68000_execute 外でのデータ書込み数) */
#endif

#endif /* OPM_SHADOW_H */
