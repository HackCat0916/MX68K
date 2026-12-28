/* Bridge/fast_clear_xeij.h — 内部専用(EmulatorBridge.c と Scripts/fastclr_selftest_main.c が取り込む)。
 *
 * P1225 (D-170): グラフィック画面の高速クリア(CRTC 動作ポート $E80480 の bit1)を、
 * XEiJ と同じ時刻・長さ・範囲・見え方で動かすための式。
 *   - 始まりと終わりは垂直表示の先頭。長さは1フィールド、インターレースは2フィールド。
 *   - 消去は1ラスタずつ、そのラスタを描いた後。
 *   - 実行中のグラフィックは、全ページが 0 番の色に見える(表示の色だけ。メモリの内容ではない)。
 *
 * 考え方の出典(式は自前で書いた。ソースは写していない):
 *   XEiJ 0.26.12.24 CRTC.java:1485-1594(説明と範囲)、:1971(インターレース)、
 *     :2069-2091・:3197-3204(垂直表示の先頭)、:2225-2227(ラスタごとの消去)。
 *   XEiJ 0.26.12.24 VideoController.java:3561-3597(実行中の見え方)。
 *   テクニカルデータブック p.32・p.34、Inside X68000 p.203。
 *
 * 全部 static inline の純粋な式で、エミュレータの大域変数には触れない(単体試験から直接使うため)。
 * r20_lo / r20_hi は CRTC R20($E80028)の下位 / 上位バイト、r21 は R21($E8002A)の下位バイト。 */
#ifndef FAST_CLEAR_XEIJ_H
#define FAST_CLEAR_XEIJ_H

#include <stdint.h>
#include <string.h>

/* 垂直表示の先頭をまたいで持ち越す状態。 */
typedef struct {
    uint8_t in_interlace;   /* 直前のフィールドがインターレースだったか */
    uint8_t parity;         /* 今のフィールドの偶奇(0=偶数)。インターレースでなければ常に0 */
} fc_state;

/* fc_vdisp_tick の戻り値(その回に起きた事) */
enum { FC_EV_NONE = 0, FC_EV_START = 1, FC_EV_END = 2 };

/* fc_code0_kind の戻り値(ビットの組合せ) */
enum {
    FC_CODE0_NONE = 0,   /* 0 のままにする */
    FC_CODE0_FILL = 1,   /* 0 番のパレットの色で埋める */
    FC_CODE0_SP   = 2    /* 特殊優先のバッファを 0 にして、特殊優先を有効にする */
};

/* インターレースか(VRES > HF)。 */
static inline int fc_is_interlace(uint8_t r20_lo) {
    unsigned vres = (r20_lo >> 2) & 3u;
    unsigned hf   = (r20_lo >> 4) & 1u;
    return vres > hf;
}

/* 消去の長さ(フィールド数)。 */
static inline uint8_t fc_length(uint8_t r20_lo) {
    return fc_is_interlace(r20_lo) ? 2u : 1u;
}

/* 垂直表示の先頭で1回呼ぶ。mode は CRTC_Mode、fastclr は CRTC_FastClr。
 * 終わった回には次を始めない(XEiJ と同じ)。インターレースは偶数フィールドだけで始める。 */
static inline int fc_vdisp_tick(fc_state *st, uint8_t r20_lo, uint8_t *mode, uint8_t *fastclr) {
    const int req = (*mode & 0x02u) != 0;   /* 入った時点の要求 */
    int ev = FC_EV_NONE;

    if (!fc_is_interlace(r20_lo)) {
        st->in_interlace = 0;
        st->parity = 0;
    } else if (!st->in_interlace) {
        st->in_interlace = 1;
        st->parity = 0;
    } else {
        st->parity ^= 1u;
    }

    if (*fastclr != 0) {
        *fastclr = (uint8_t)(*fastclr - 1u);
        if (*fastclr == 0) {
            *mode &= (uint8_t)~0x02u;
            ev = FC_EV_END;
        }
    } else if (req && st->parity == 0) {
        *fastclr = fc_length(r20_lo);
        ev = FC_EV_START;
    }
    return ev;
}

/* 表示の先頭から raster 本目の走査線で消す行(スクロールを足す前)。 */
static inline uint32_t fc_row(uint8_t r20_lo, uint32_t raster, uint8_t parity) {
    if (fc_is_interlace(r20_lo)) return raster * 2u + parity;
    if ((r20_lo & 0x1Cu) == 0x10u) return raster / 2u;   /* 31kHz・VRES=0 = 2度読み */
    return raster;
}

/* 実画面が 1024×1024(16色)か。5〜7 は XEiJ の拡張で、MX にはメモリが無いので 512 と同じ扱い。 */
static inline int fc_is_1024(uint8_t r20_hi) { return (r20_hi & 7u) == 4u; }

/* GVRAM の1行を消す。gvram は px68k の並び(512×512 の16ビット語、リトルエンディアン。
 * 語の bit 4n〜4n+3 が 16色ページ n)。scry は垂直表示の先頭で控えた縦スクロール、
 * scrx は今の横スクロール(どちらもページ0)、width は表示の幅(ドット)。 */
static inline void fc_clear_row(uint8_t *gvram, uint32_t row, uint32_t scry, uint32_t scrx,
                                int32_t width, uint8_t r21, uint8_t r20_hi) {
    const uint32_t y = row + scry;
    uint32_t x = scrx & 510u;                 /* 奇数は偶数へ切捨て */
    uint32_t w, i, erase = 0;
    uint8_t *line = gvram + ((y & 511u) << 10);

    if (width <= 0) return;
    w = (uint32_t)width;
    if (w >= 512u) { x = 0; w = 512u; }

    if (fc_is_1024(r20_hi)) {
        /* R21 は使わない。左右2つの 512×512 は、同じ語の隣り合う4ビット2つ */
        erase = (y & 512u) ? 0xFF00u : 0x00FFu;
    } else {
        for (i = 0; i < 4u; i++)
            if ((r21 >> i) & 1u) erase |= 0x000Fu << (4u * i);
    }
    if (erase == 0) return;

    for (i = 0; i < w; i++) {
        uint8_t *p = line + ((x + i) & 511u) * 2u;   /* 端で折り返す */
        p[0] &= (uint8_t)~erase;
        p[1] &= (uint8_t)~(erase >> 8);
    }
}

/* 要求を書いた時の R21 の下位4ビットを、Core が固定したマスク(CRTC_FastClrMask)から逆算する。
 * マスクは4ビットごとに、消すページが 0、残すページが F(Core crtc.c の FastClearMask)。 */
static inline uint8_t fc_r21_from_mask(uint16_t mask) {
    uint8_t r21 = 0;
    unsigned i;
    for (i = 0; i < 4u; i++)
        if (((mask >> (4u * i)) & 0xFu) == 0u) r21 |= (uint8_t)(1u << i);
    return r21;
}

/* 実行中の行の作り方。GVRAM が全部 0 の時に、今の合成部(Grp_DrawLine* の振分け)が作る結果と同じにする。
 * vc0_lo=VCReg0[1]、vc2_hi=VCReg2[0]、vc2_lo=VCReg2[1]。 */
static inline int fc_code0_kind(uint8_t vc0_lo, uint8_t vc2_hi, uint8_t vc2_lo) {
    int kind = FC_CODE0_NONE;
    if ((vc2_lo & 0x0Fu) == 0) return FC_CODE0_NONE;     /* グラフィックは全部 OFF */
    switch (vc0_lo & 3u) {
        case 0:                                          /* 16色(4ページ・1024) */
            return FC_CODE0_FILL;
        case 3:                                          /* 65536色: 0 のまま */
            return FC_CODE0_NONE;
        default:                                         /* 256色 */
            if ((vc2_lo & 4u) || ((vc2_lo & 1u) && (vc2_hi & 0x14u) != 0x14u))
                kind |= FC_CODE0_FILL;
            if ((vc2_hi & 0x10u) && (vc2_lo & 1u))
                kind |= FC_CODE0_SP;
            return kind;
    }
}

/* fc_code0_kind の結果どおりに行バッファを作る。line は呼ぶ前に 0 で消してあること。
 * width は埋める幅、disp_w は特殊優先のバッファを消す幅(今の合成部の memset と同じ)。
 * 戻り値は特殊優先を有効にするか(合成部の sp_active)。 */
static inline int fc_code0_row(int kind, uint32_t color0, int32_t width, int32_t disp_w,
                               uint32_t *line, uint32_t *sp, uint32_t *sp2, uint16_t *sp_tr) {
    int32_t i;
    if (kind & FC_CODE0_SP) {
        if (disp_w > 0) {
            memset(sp,  0, sizeof(uint32_t) * (size_t)disp_w);
            memset(sp2, 0, sizeof(uint32_t) * (size_t)disp_w);
        }
        for (i = 0; i < width; i++) { sp[i] = 0; sp2[i] = 0; sp_tr[i] = 0; }
    }
    if (kind & FC_CODE0_FILL)
        for (i = 0; i < width; i++) line[i] = color0;
    return (kind & FC_CODE0_SP) != 0;
}

#endif /* FAST_CLEAR_XEIJ_H */
