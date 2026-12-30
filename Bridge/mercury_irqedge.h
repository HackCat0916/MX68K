/* Bridge/mercury_irqedge.h — 内部専用(m68000_bridge.c と selftest が取り込む)。
 *
 * P1234 (D-171): Mercury Unit の FM 音源(YMF288)の余分な割込み要求を「出さない」ための判定。
 * Core の fmgen は $27(タイマ制御)の1回の書込みでタイマA→Bの順にフラグを消し、B が残っている間に
 * Intr(true) をもう1度呼ぶ(Core:fmgen/fmtimer.cpp:22-25、Core:fmgen/opna.cpp:744-755)。片方の
 * フラグが立ったままもう片方が満了した時も同じ。実機の Mercury-Unit V4 は線が 0→1 に変わった瞬間だけ
 * 要求を覚える(lunar.abl.txt:295-308)ので、その間だけ割込みの出口($29 の bit0・1)を閉じ、
 * すぐ元の値へ戻す。Core は無改変。$29 の書込みは値を持つだけで割込みを動かさない
 * (Core:fmgen/opna.cpp:2114-2117)。
 *
 * 取り込む側が先に Core の fmgen/fmg_wrap.h(M288_Write の宣言)を取り込むこと。 */
#ifndef MERCURY_IRQEDGE_H
#define MERCURY_IRQEDGE_H

#include <stdint.h>

#define MCRY_IE_DATA0_ADDR  0x00ECC0C3u  /* バンク0のデータ口(Core:x68k/mercury.c:214-218) */
#define MCRY_IE_REG_CTL     0x27u        /* タイマ制御。bit4・5 = A・B のフラグ消去 */
#define MCRY_IE_REG_GATE    0x29u        /* 割込みの出口。bit0・1 = A・B の割込みを許すか */
#define MCRY_IE_GATE_INIT   0x1Fu        /* $29 のリセット時の値(Core:fmgen/opna.cpp:1946) */

/* a = 実際にデバイスへ届く番地(語の書込みは呼出し側が (addr&~1)+1 にそろえる)、
 * latch0 = バンク0のレジスタ番号の控え。 */
static inline int mcry_ie_is_ctl(uint32_t a, uint8_t latch0) {
    return a == MCRY_IE_DATA0_ADDR && latch0 == MCRY_IE_REG_CTL;
}

/* 割込みの線が立っているか。Core の status & stmask & reg29 の写し
 * (Y288 の stmask は常に bit0・1 を通すので省く)。 */
static inline int mcry_ie_line(uint8_t status, uint8_t r29) {
    return (status & r29 & 3u) != 0;
}

/* $29 へ v を書き、最後にゲストのレジスタ番号を戻す。 */
static inline void mcry_ie_set_gate(uint8_t v, uint8_t latch0) {
    M288_Write(0, MCRY_IE_REG_GATE);
    M288_Write(1, v);
    M288_Write(0, latch0);
}

#endif /* MERCURY_IRQEDGE_H */
