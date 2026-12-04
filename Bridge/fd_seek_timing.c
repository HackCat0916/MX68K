/* ===========================================================================
 *  P1169 (D-155 段階①): FDC Seek/Recalibrate 完了のゲスト時間待ち [P1169-FDSEEK]
 *  P1170 (D-155-b 段階②): READ/WRITE/READ ID の回転待ち・ヘッドロード [P1170-FDROT]
 * ---------------------------------------------------------------------------
 *  仕組み(Core 無改変):
 *   - Core:fdc.c の Seek(cmd 15)/Recal(cmd 7)は最終パラメータバイトを受け取った
 *     FDC_Write() の中で即座にシリンダを代入し割込みを出す(:281-293, :349-359)。
 *     READ/WRITE/READ ID も最終バイトを受けた FDC_Write の中で即 FDC_ExecCmd する(:537-547)。
 *   - 本モジュールは Core 向け書込みを全て受け、Core の状態(MSR/FDC_IsDataReady)で
 *     バイトを分類し、対象コマンドの最終バイトだけを深さ1の遅延線に保留する。
 *   - 保留中に別の書込みが来たら、先に保留バイトを渡してから処理する(順序を保つ)。
 *     例外: READ/RID 保留中の $E94003 は捨てる(Core:fdc.c:524 は bufnum>0 なら READ 中でも
 *     DataBuf を上書きするため、渡すと読出しデータが化ける。Fable5 M-1)。
 *   - 保留中の MSR は Core の自然な値 0x90(CB=1)。IOCS の完了待ち($FF937C、
 *     MSR&0x1F==0 待ち)はこれで解放まで待つ(不変条件: 保留中は MSR&0x1F≠0)。
 *  Seek の遅延量: steps≥1 のとき steps×(16−SRT)ms + 0.64ms、
 *          steps=0 は即時。ステップ単位は XEiJ(FDC.java:1971)、0.64ms と同一シリンダ
 *          即時は XM6(vm/fdd.cpp:1452-1453)に合わせる。Seek 完了割込みに整定待ちは含めない。
 *  RD/WR/RID の遅延量: 回転位置(XM6 fdi.cpp:1655-1760/3782-3799)から目的セクタまでの待ち。
 *          ヘッド未ロードで待ちが HLT より短ければ +1回転(RID は加えない)。HLT/HUT の解釈は
 *          A=XM6 / B=データシート / R=回転のみ(計測のみモードでは3つを同時に仮想計算する)。
 *  整定待ち(P1174/P1175、D-155-c): 同じドライブでステップ数≥1 の Seek/Recal を実際に解放してから
 *          settle_ticks(既定15ms、テクニカルデータブック表4-13)経つまで、RD/WR/RID は目的セクタを
 *          読めない(回転待ちの起点を整定終了へずらす)。実機ACE計測(G-S)で割込み側ではなく RW 側と確定。
 *          環境変数 MX68K_FDSEEK_SETTLE_MS(0〜50)で変更できる。MX68K_FDROT_MODE=off では整定も入らない。
 *  WRITE ID(P1179、D-158): 最終パラメータ D を保留し、次の INDEX までの待ち+1回転(書込み1周)で解放する
 *          (XM6 fdi.cpp:1438-1441/fdc.cpp:2232-2234、Inside X68000 図17)。HLT は加えない(Inside p.419)。
 *  時間の単位: 0.1µs tick(名目10MHz、fd_latency_experiment.c と同じ加算式)。
 *
 *  ★素の FDC_Write/FDC_Read を呼ぶ(floppyu_regprobe_shim.h は include しない)。
 * =========================================================================== */

#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "fd_seek_timing.h"
#include "fdc.h"              /* 素の FDC_Write/FDC_Read/FDC_IsDataReady(Core、読取りのみ) */
#include "fdd.h"              /* P1181: FDCID・FDD_GetCurrentID(Core、読取りのみ) */
#include "disk_xdf.h"         /* P1182/P1183: XDF_Seek(D-161 巻き戻し ON 時のみ呼ぶ。Core は無変更) */
#include "disk_dim.h"         /* P1182: DIM_Seek(同上) */
#include "mx_cpu_iface.h"     /* mx_cpu_get_sr()/mx_cpu_get_pc() */

extern void    debug_log(const char* fmt, ...);   /* Bridge/EmulatorBridge.c で定義 */
extern int     g_mx68k_frame_num;                 /* EmulatorBridge.c で定義 */
extern int32_t FDD_IsReady(int32_t drv);          /* Core:fdd.h:33 */
extern int32_t FDD_IsReadOnly(int32_t drv);       /* Core:fdd.h:34 */
/* Bridge:floppyu_fdc_passthrough_probe.c。振り分け器無効なら -1、0=CORE(release 行の記録専用) */
extern int     mx68k_floppyu_fdcpt_owner_for_probe(void);

#define FDSEEK_TAG              "[P1169-FDSEEK]"
#define FDSEEK_CMD_SPECIFY      0x03u
#define FDSEEK_CMD_RECAL        0x07u
#define FDSEEK_CMD_SEEK         0x0Fu
#define FDSEEK_SRT_DEFAULT      0x0Du           /* IPLROM $FF9498 の SPECIFY 03 D0 10 */
#define FDSEEK_CYL_MAX          81              /* XM6 fdd.cpp StepIn の頭打ち */
#define FDSEEK_TICKS_PER_MS     10000ull
#define FDSEEK_TAIL_TICKS       6400ull         /* XM6 fdd.cpp:1452-1453 srt += 1280(hus) = 0.64ms */
/* テクニカルデータブック表4-13「シークセトリング時間15msec」。ステップ数≥1 の Seek/Recal の後だけ適用 */
#define FDSEEK_SETTLE_TICKS_DEFAULT 150000ull
#define FDSEEK_SETTLE_MS_MAX    50u
#define FDSEEK_LOG_MAX          1000u
#define FDSEEK_SUM_PERIOD       600

/* ---- P1170: 回転待ちの定数(記号表は .mx68k_cycles/P1170_plan.md) ---- */
#define FDROT_TAG               "[P1170-FDROT]"
#define FDROT_ROT_TICKS         1666667ull      /* 360rpm(テクニカルデータブック表4-13)=166.667ms */
#define FDROT_TRK_TOTAL         10399ull        /* XM6 fdi.cpp:1691「XVIでの実測値」10193+146+60 */
#define FDROT_GAP1              146ull          /* XM6 fdi.cpp:1660 */
#define FDROT_IDOFS             60ull           /* XM6 fdi.cpp:1734-1736 */
#define FDROT_SEC_OVH           178ull          /* XM6 fdi.cpp:1771-1803、GAP3=0x74(2HD・N=3 のみ正しい) */
#define FDROT_RID_SECTORS       8               /* XM6 fdi.cpp:893-985、2HD 固定 */
#define FDROT_HUT_A_UNIT        163840ull       /* XM6 fdc.cpp:1234-1247 */
#define FDROT_HLT_A_UNIT        20480ull
#define FDROT_HUT_B_UNIT        160000ull       /* µPD765 データシート p.16 の文面 */
#define FDROT_HLT_B_UNIT        20000ull
#define FDROT_HUT_RAW_DEFAULT   0x00u           /* IPLROM $FF9498 = 03 D0 10 */
#define FDROT_HLT_RAW_DEFAULT   0x08u
#define FDROT_CMD_LOG_MAX       4000u           /* P1170 専用の別枠(H-1 解析で全件の gt 推移が要る) */
#define FDROT_REL_LOG_MAX       4000u
#define FDROT_W3_LOG_MAX        200u
#define FDROT_GT_NONE           UINT64_MAX

enum { FDROT_MODE_HOLD = 0, FDROT_MODE_MEASURE, FDROT_MODE_OFF };
enum { FDROT_I_A = 0, FDROT_I_B, FDROT_I_R, FDROT_NI };
/* 保留の種類。HK_SEEK 以外が P1170 の対象(HK_FMT は P1179 の WRITE ID) */
enum { HK_SEEK = 0, HK_RD, HK_WR, HK_RID, HK_FMT, HK_N };
/* 実機ACE計測(G-H、P1174)で解釈Aを支持する明確な差を確認したため、解釈A(HUT 0→262ms・HLT 0→128、既定262ms/16.4ms)を既定とする */
#define FDROT_HOLD_INTERP       FDROT_I_A

static const char *const s_mode_name[3]   = { "hold", "measure", "off" };
static const char *const s_interp_name[3] = { "A", "B", "R" };
static const char *const s_kind_name[HK_N] = { "seek", "rd", "wr", "rid", "fmt" };

/* Core:fdc.c:15-16 CMD_TABLE の逐語コピー(コマンド別パラメータバイト数) */
static const uint8_t FDSEEK_CMD_TABLE[32] = {0, 0, 8, 2, 1, 8, 8, 1, 0, 8, 1, 0, 8, 5, 0, 2,
                                             0, 8, 0, 0, 0, 0, 0, 0, 0, 8, 0, 0, 0, 8, 0, 0};

enum {
    REL_TIME = 0, REL_WRITE1, REL_WRITE3, REL_WRITE5, REL_WRITE7,
    REL_RELAY_W1, REL_RELAY_W3, REL_RELAY_W5, REL_RELAY_W7,
    REL_FAST, REL_SAVE, REL_LOAD, REL_OTHER, REL_N
};
static const char *const s_rel_name[REL_N] = {
    "time", "write1", "write3", "write5", "write7",
    "relay_w1", "relay_w3", "relay_w5", "relay_w7",
    "fast", "state_save", "state_load", "other"
};
static const char *const s_entry_name[3] = { "probe", "relay", "relay_raw" };

/* ---- 状態 ---- */
static volatile int s_fast = 0;     /* 書込み=メインスレッド(set_fast)、読取り=エミュレーションスレッド */
static uint64_t s_gt = 0;
static int      s_hold = 0;
static int      s_hold_kind = HK_SEEK;
static uint32_t s_hold_adr = 0;
static uint8_t  s_hold_byte = 0;
static uint64_t s_hold_start = 0;
static uint64_t s_release = 0;
static uint32_t s_hold_ipl7_rd = 0;
static uint32_t s_hold_other_rd = 0;

static uint8_t  s_cmd = 0;
static uint8_t  s_left = 0;
static uint8_t  s_idx = 0;
static uint8_t  s_prm[8];
static uint8_t  s_srt = FDSEEK_SRT_DEFAULT;
static int      s_srt_from_specify = 0;
static int32_t  s_drv = 0;          /* Core fdc.drv のミラー(FDC_Init の memset で 0) */
static int      s_pcn[4];

/* ---- P1170 状態 ---- */
static int      s_rot_mode = FDROT_MODE_HOLD;
static int      s_interp = FDROT_HOLD_INTERP;
static const char *s_env_mode_str = "(unset)";
static const char *s_env_interp_str = "(unset)";
static int      s_env_mode_rejected = 0, s_env_interp_rejected = 0;
static uint8_t  s_hut_raw = FDROT_HUT_RAW_DEFAULT, s_hlt_raw = FDROT_HLT_RAW_DEFAULT;
static int      s_hlthut_from_specify = 0;
static uint64_t s_hut_ticks[FDROT_NI], s_hlt_ticks[FDROT_NI];
static int      s_head_loaded = 0;             /* hold モードの実ヘッド(選んだ解釈で HUT を判定) */
static int      s_vhead[FDROT_NI];             /* 計測のみモードの仮想ヘッド */
static uint64_t s_vofs[FDROT_NI];              /* 計測のみモードの累積仮想オフセット(=予測される延長) */
static uint64_t s_idle_since = 0;
static uint64_t s_last_end_gt = FDROT_GT_NONE; /* 前の RW/RID の終了(E-Phase 終了または即エラー) */
static int      s_seek_since = 0;              /* 前の RW/RID 以降に Seek があった */
static int      s_rw_track = 0, s_rw_was_ready = 0;
static int      s_rw_post_kind = HK_SEEK;      /* 素通しした RW/RID の最終バイトを Core へ渡した直後の判定用 */
/* 計測のみモードの仮想 hold 窓(選んだ解釈の待ち)。窓内の最初の縮退書込みを数える */
static int      s_vwin = 0, s_vwin_kind = HK_SEEK;
static uint64_t s_vrel = 0;

/* ---- P1175 整定待ち(D-155-c) ---- */
static uint64_t s_settle_ticks = FDSEEK_SETTLE_TICKS_DEFAULT;
static uint64_t s_settle_until[4];             /* ドライブ別の整定終了 gt(Seek を実際に解放した時刻+settle) */
static uint32_t s_hold_us = 0;                 /* 保留中の Seek/Recal の US */
static const char *s_env_settle_str = "(unset)";
static int      s_env_settle_rejected = 0;

/* ---- READ DIAG 開始セクタの巻き戻し(D-161 部分修正。P1182 で実験導入、P1183 で既定 ON) ----
 * MX68K_DEBUG_FDDIAG_FROM_INDEX が未設定/"1"/不正値なら ON、"0" のときだけ OFF(対照・緊急回避用)。
 * ON のとき、条件(R==1・N==3・準備完了・同一トラック・Cur!=0)を満たす READ DIAGNOSTIC の直前に
 * XDFCur/DIMCur をトラック先頭(R=1)へ戻す。名前に INDEX とあるが、P1170 の INDEX 位相
 * (回転位相モデル、s_vofs 等)とは別物——ここで動かすのは Core の論理セクタポインタ(XDFCur/DIMCur)だけ。
 * 根拠: Inside X68000 §5-7 書籍 p.411「INDEX 信号の直後のセクタから…強制的に読み出す」。
 * Core 修正(Class B)は採らない(P1183): XDF_ReadDiag は開始と継続(FDC_NextTrack)を区別できず、
 * 常に先頭から読むと連続読出しの回帰になるため。Bridge 側は開始時だけ介入する。撤去予定なし */
static int      s_diagfi = 1;
static const char *s_env_diagfi_str = "(unset)";
static int      s_env_diagfi_rejected = 0;
static uint32_t s_settle_set;                  /* Seek 解放で整定時刻を設定した回数 */
static uint32_t s_settle_applied[HK_N];        /* 待ちに整定(>0)を足した RW の件数 */
static uint64_t s_settle_sum_ticks;

/* ---- 計数(累積) ---- */
static uint32_t s_writes[3];
static uint32_t s_cmd3, s_cmd7, s_cmd15;
static uint32_t s_desync, s_desync_relay;
static uint32_t s_holds, s_nohold_fast, s_nohold_notready, s_nohold_zero;
static uint32_t s_rel[REL_N];
static uint32_t s_seek_before_specify, s_steps_clamped;
static uint64_t s_max_held;
static uint32_t s_msr_rd_ipl7, s_msr_rd_other, s_holds_with_ipl7;
static uint32_t s_rel_owner_not_core;
static int      s_sum_prev_f = 0;
static uint64_t s_sum_prev_sig = 0;

/* ---- P1170 計数(累積) ---- */
static uint32_t s_cmd_kind[HK_N];              /* コマンドバイトの件数(種類別、[HK_SEEK] は未使用) */
static uint32_t s_cmd_untarget;                /* 対象外の RW 系(2/17/25/29。13 は P1179 で対象化) */
static uint32_t s_rw_final[HK_N];              /* 最終バイトの件数 */
static uint32_t s_rw_hold[HK_N];
static uint32_t s_rw_nohold_readonly, s_rw_nohold_notready, s_rw_nohold_fast, s_rw_off;
static uint32_t s_rw_rel[HK_N][REL_N];
static uint64_t s_rw_max_held;
static uint32_t s_rw_holds_with_ipl7, s_rw_rel_owner_not_core;
static uint32_t s_rw_msr_rd_ipl7[HK_N], s_rw_msr_rd_other[HK_N];
static uint32_t s_rw_hist[4];                  /* hold の実 search: <5ms / 5-25ms / 25-140ms / >=140ms */
static uint64_t s_rw_sum_search;
static uint32_t s_rw_hlt_added;
static uint32_t s_v_hist[FDROT_NI][4];
static uint32_t s_v_hlt_added[FDROT_NI];
static uint32_t s_n_eend, s_unload, s_v_unload[FDROT_NI];
static uint32_t s_rw_w3_drop, s_wr_hold_w3, s_rd_ephase_w3;
static uint32_t s_hold_wr_by_reg[4];           /* RW/RID 保留中の書込み(レジスタ 1/3/5/7) */
static uint32_t s_vwr_by_reg[4];               /* 仮想 hold 窓に来た書込み(Core の E-Phase データは除く) */
static uint32_t s_vcollapse;                   /* 仮想 hold 窓を縮退させた RW 件数 */
static uint32_t s_rw_cmd_lines, s_rw_rel_lines, s_w3_lines;
static uint64_t s_rot_sum_prev_sig = 0;

/* ---- P1179 WRITE ID(FMT)の計数。RW の分母・待ちの集計には混ぜない ---- */
static uint32_t s_fmt_nohold_readonly, s_fmt_nohold_notready, s_fmt_nohold_fast, s_fmt_nohold_off;
static uint32_t s_fmt_hold_w3;                 /* FMT 保留中の $E94003 書込み(捨てずに flush) */
static uint64_t s_fmt_sum_search;
static uint64_t s_fmt_max_held;

/* ---- P1170 補助 ---- */
static int fdrot_kind_of(uint8_t cmd)
{
    switch (cmd) {
    case 6: case 12: return HK_RD;
    case 5: case 9:  return HK_WR;
    case 10:         return HK_RID;
    case 13:         return HK_FMT;
    default:        return HK_SEEK;   /* 対象外 */
    }
}

static int fdrot_bucket(uint64_t t)
{
    if (t < 5ull * FDSEEK_TICKS_PER_MS)   return 0;
    if (t < 25ull * FDSEEK_TICKS_PER_MS)  return 1;
    if (t < 140ull * FDSEEK_TICKS_PER_MS) return 2;
    return 3;
}

/* セクタ R のデータ先頭の位相(XM6 fdi.cpp:1703-1760)。64bit で計算し、トラック外は ROT−1 で頭打ち */
static uint64_t fdrot_pos(uint32_t r, uint32_t n)
{
    uint64_t s = (128ull << (n > 7u ? 7u : n)) + FDROT_SEC_OVH;
    uint64_t rr = r < 1u ? 1u : r;
    uint64_t p = ((FDROT_GAP1 + (rr - 1ull) * s + FDROT_IDOFS) * FDROT_ROT_TICKS) / FDROT_TRK_TOTAL;
    return p < FDROT_ROT_TICKS - 1ull ? p : FDROT_ROT_TICKS - 1ull;
}

/* 目的セクタまでの待ち(XM6 fdi.cpp:3782-3799)。常に 1 tick 以上 */
static uint64_t fdrot_search(uint64_t pos, uint64_t ph)
{
    return ph < pos ? pos - ph : pos + FDROT_ROT_TICKS - ph;
}

/* READ ID: 位相 ph の後に最初に来るセクタ(r=1..8)。無ければ次の周回の R=1。
 * ph と一致するセクタは CalcSearch が 1 回転を返すので、次のセクタ扱いにする(> ph) */
static uint64_t fdrot_rid_pos(uint64_t ph)
{
    for (uint32_t r = 1; r <= FDROT_RID_SECTORS; r++) {
        uint64_t p = fdrot_pos(r, 3u);
        if (p > ph) return p;
    }
    return fdrot_pos(1u, 3u);
}

/* SPECIFY の生値から3解釈の HLT/HUT を引く(XM6 fdc.cpp:1234-1247 の写像は解釈A) */
static void fdrot_calc_hlthut(void)
{
    uint64_t hut_a = s_hut_raw ? s_hut_raw : 16u;
    uint64_t hlt_a = s_hlt_raw ? s_hlt_raw : 0x80u;
    s_hut_ticks[FDROT_I_A] = hut_a * FDROT_HUT_A_UNIT;
    s_hlt_ticks[FDROT_I_A] = hlt_a * FDROT_HLT_A_UNIT;
    s_hut_ticks[FDROT_I_B] = (uint64_t)s_hut_raw * FDROT_HUT_B_UNIT;
    s_hlt_ticks[FDROT_I_B] = ((uint64_t)s_hlt_raw + 1ull) * FDROT_HLT_B_UNIT;
    s_hut_ticks[FDROT_I_R] = 0;
    s_hlt_ticks[FDROT_I_R] = 0;
}

/* 解釈 x でヘッドがロード済みか。解釈B の HUT=0 は「毎回アンロード」 */
static int fdrot_loaded(int x, int head)
{
    if (x == FDROT_I_R) return 1;
    if (s_hut_ticks[x] == 0ull) return 0;
    return head;
}

/* ---- Seek(P1169)の集計 ---- */
static uint64_t fdseek_sig(void)
{
    uint64_t sig = (uint64_t)s_writes[0] + s_writes[1] + s_writes[2] + s_cmd3 + s_cmd7 + s_cmd15
                 + s_desync + s_desync_relay + s_holds + s_nohold_fast + s_nohold_notready + s_nohold_zero
                 + s_msr_rd_ipl7 + s_msr_rd_other + s_seek_before_specify + s_steps_clamped;
    for (int i = 0; i < REL_N; i++) sig += s_rel[i];
    return sig;
}

static void fdseek_summary(const char *why)
{
    debug_log(FDSEEK_TAG " sum why=%s f=%d gt=%llu fast=%d writes_probe=%u writes_relay=%u writes_relay_raw=%u "
              "cmd3=%u cmd7=%u cmd15=%u desync=%u desync_relay=%u hold=%u nohold_fast=%u nohold_notready=%u "
              "nohold_zero=%u rel_time=%u rel_write1=%u rel_write3=%u rel_write5=%u rel_write7=%u "
              "rel_relay_w1=%u rel_relay_w3=%u rel_relay_w5=%u rel_relay_w7=%u rel_fast=%u rel_save=%u "
              "rel_load=%u rel_other=%u seek_before_specify=%u max_held_ticks=%llu msr_rd_ipl7=%u "
              "msr_rd_other=%u holds_with_ipl7=%u rel_owner_not_core=%u steps_clamped=%u srt=%u srt_src=%s\n",
              why, g_mx68k_frame_num, (unsigned long long)s_gt, (int)s_fast,
              s_writes[0], s_writes[1], s_writes[2], s_cmd3, s_cmd7, s_cmd15, s_desync, s_desync_relay,
              s_holds, s_nohold_fast, s_nohold_notready, s_nohold_zero,
              s_rel[REL_TIME], s_rel[REL_WRITE1], s_rel[REL_WRITE3], s_rel[REL_WRITE5], s_rel[REL_WRITE7],
              s_rel[REL_RELAY_W1], s_rel[REL_RELAY_W3], s_rel[REL_RELAY_W5], s_rel[REL_RELAY_W7],
              s_rel[REL_FAST], s_rel[REL_SAVE], s_rel[REL_LOAD], s_rel[REL_OTHER],
              s_seek_before_specify, (unsigned long long)s_max_held, s_msr_rd_ipl7, s_msr_rd_other,
              s_holds_with_ipl7, s_rel_owner_not_core, s_steps_clamped,
              (unsigned)s_srt, s_srt_from_specify ? "specify" : "default");
}

/* ---- P1170 の集計 ---- */
static uint64_t fdrot_sig(void)
{
    uint64_t sig = (uint64_t)s_cmd_untarget + s_rw_nohold_readonly + s_rw_nohold_notready + s_rw_nohold_fast
                 + s_rw_off + s_n_eend + s_unload + s_rw_w3_drop + s_wr_hold_w3 + s_rd_ephase_w3 + s_vcollapse
                 + s_settle_set
                 + s_fmt_nohold_readonly + s_fmt_nohold_notready + s_fmt_nohold_fast + s_fmt_nohold_off
                 + s_fmt_hold_w3;
    for (int k = 0; k < HK_N; k++) {
        sig += (uint64_t)s_cmd_kind[k] + s_rw_final[k] + s_rw_hold[k] + s_settle_applied[k];
        for (int i = 0; i < REL_N; i++) sig += s_rw_rel[k][i];
    }
    for (int r = 0; r < 4; r++) sig += (uint64_t)s_hold_wr_by_reg[r] + s_vwr_by_reg[r];
    return sig;
}

/* 種類 k の release reason のうち 0 でないものを "name:n," で並べる */
static void fdrot_rel_str(int k, char *buf, size_t cap)
{
    size_t len = 0;
    buf[0] = '\0';
    for (int i = 0; i < REL_N && len + 1 < cap; i++) {
        if (s_rw_rel[k][i] == 0u) continue;
        int w = snprintf(buf + len, cap - len, "%s%s:%u", len ? "," : "", s_rel_name[i], s_rw_rel[k][i]);
        if (w < 0) break;
        len += (size_t)w;
    }
    if (len == 0 && cap > 1) { buf[0] = '-'; buf[1] = '\0'; }
}

static void fdrot_summary(const char *why)
{
    char rrd[160], rwr[160], rrid[160], rfmt[160];
    fdrot_rel_str(HK_RD, rrd, sizeof(rrd));
    fdrot_rel_str(HK_WR, rwr, sizeof(rwr));
    fdrot_rel_str(HK_RID, rrid, sizeof(rrid));
    fdrot_rel_str(HK_FMT, rfmt, sizeof(rfmt));
    debug_log(FDROT_TAG " sum why=%s f=%d gt=%llu mode=%s interp=%s fast=%d "
              "cmd_rd=%u cmd_wr=%u cmd_rid=%u cmd_untarget=%u final_rd=%u final_wr=%u final_rid=%u "
              "hold_rd=%u hold_wr=%u hold_rid=%u nohold_readonly=%u nohold_notready=%u nohold_fast=%u off=%u "
              "rel_rd=%s rel_wr=%s rel_rid=%s max_held_ticks=%llu "
              "search_hist=%u/%u/%u/%u sum_search_ticks=%llu hlt_added=%u "
              "vofs_A=%llu vofs_B=%llu vofs_R=%llu vhist_A=%u/%u/%u/%u vhist_B=%u/%u/%u/%u vhist_R=%u/%u/%u/%u "
              "vhlt_added_A=%u vhlt_added_B=%u n_eend=%u unload=%u vunload_A=%u vunload_B=%u "
              "rw_w3_drop=%u wr_hold_w3=%u rd_ephase_w3=%u hold_wr_by_reg=%u/%u/%u/%u "
              "vwr_by_reg=%u/%u/%u/%u vcollapse=%u rw_holds_with_ipl7=%u rw_rel_owner_not_core=%u "
              "msr_rd_ipl7=%u/%u/%u msr_rd_other=%u/%u/%u hut_raw=%u hlt_raw=%u hlt_src=%s "
              "settle_ticks=%llu settle_set=%u settle_applied=%u/%u/%u settle_sum_ticks=%llu "
              "cmd_fmt=%u final_fmt=%u hold_fmt=%u rel_fmt=%s fmt_nohold_readonly=%u fmt_nohold_notready=%u "
              "fmt_nohold_fast=%u fmt_nohold_off=%u fmt_hold_w3=%u settle_applied_fmt=%u msr_rd_ipl7_fmt=%u "
              "msr_rd_other_fmt=%u fmt_sum_search_ticks=%llu fmt_max_held_ticks=%llu\n",
              why, g_mx68k_frame_num, (unsigned long long)s_gt, s_mode_name[s_rot_mode], s_interp_name[s_interp],
              (int)s_fast,
              s_cmd_kind[HK_RD], s_cmd_kind[HK_WR], s_cmd_kind[HK_RID], s_cmd_untarget,
              s_rw_final[HK_RD], s_rw_final[HK_WR], s_rw_final[HK_RID],
              s_rw_hold[HK_RD], s_rw_hold[HK_WR], s_rw_hold[HK_RID],
              s_rw_nohold_readonly, s_rw_nohold_notready, s_rw_nohold_fast, s_rw_off,
              rrd, rwr, rrid, (unsigned long long)s_rw_max_held,
              s_rw_hist[0], s_rw_hist[1], s_rw_hist[2], s_rw_hist[3],
              (unsigned long long)s_rw_sum_search, s_rw_hlt_added,
              (unsigned long long)s_vofs[FDROT_I_A], (unsigned long long)s_vofs[FDROT_I_B],
              (unsigned long long)s_vofs[FDROT_I_R],
              s_v_hist[0][0], s_v_hist[0][1], s_v_hist[0][2], s_v_hist[0][3],
              s_v_hist[1][0], s_v_hist[1][1], s_v_hist[1][2], s_v_hist[1][3],
              s_v_hist[2][0], s_v_hist[2][1], s_v_hist[2][2], s_v_hist[2][3],
              s_v_hlt_added[FDROT_I_A], s_v_hlt_added[FDROT_I_B], s_n_eend, s_unload,
              s_v_unload[FDROT_I_A], s_v_unload[FDROT_I_B],
              s_rw_w3_drop, s_wr_hold_w3, s_rd_ephase_w3,
              s_hold_wr_by_reg[0], s_hold_wr_by_reg[1], s_hold_wr_by_reg[2], s_hold_wr_by_reg[3],
              s_vwr_by_reg[0], s_vwr_by_reg[1], s_vwr_by_reg[2], s_vwr_by_reg[3], s_vcollapse,
              s_rw_holds_with_ipl7, s_rw_rel_owner_not_core,
              s_rw_msr_rd_ipl7[HK_RD], s_rw_msr_rd_ipl7[HK_WR], s_rw_msr_rd_ipl7[HK_RID],
              s_rw_msr_rd_other[HK_RD], s_rw_msr_rd_other[HK_WR], s_rw_msr_rd_other[HK_RID],
              (unsigned)s_hut_raw, (unsigned)s_hlt_raw, s_hlthut_from_specify ? "specify" : "default",
              (unsigned long long)s_settle_ticks, s_settle_set,
              s_settle_applied[HK_RD], s_settle_applied[HK_WR], s_settle_applied[HK_RID],
              (unsigned long long)s_settle_sum_ticks,
              s_cmd_kind[HK_FMT], s_rw_final[HK_FMT], s_rw_hold[HK_FMT], rfmt,
              s_fmt_nohold_readonly, s_fmt_nohold_notready, s_fmt_nohold_fast, s_fmt_nohold_off,
              s_fmt_hold_w3, s_settle_applied[HK_FMT], s_rw_msr_rd_ipl7[HK_FMT], s_rw_msr_rd_other[HK_FMT],
              (unsigned long long)s_fmt_sum_search, (unsigned long long)s_fmt_max_held);
}

/* RW/RID の最終バイトを Core へ渡した直後: E-Phase に入ったら終了を監視、即エラーなら今を終了とする */
static void fdrot_after_exec(int kind)
{
    if (kind == HK_RID || !FDC_IsDataReady()) {
        s_last_end_gt = s_gt;
        s_rw_track = 0;
        s_rw_was_ready = 0;
    } else {
        s_rw_track = 1;
        s_rw_was_ready = 1;
    }
}

static void fdseek_flush_idx(int idx)
{
    if (!s_hold) return;
    s_hold = 0;
    uint64_t held    = s_gt - s_hold_start;
    uint64_t planned = s_release - s_hold_start;
    int owner = mx68k_floppyu_fdcpt_owner_for_probe();
    if (s_hold_kind != HK_SEEK) {
        /* P1170: RD/WR/RID は専用の計数とログ上限(Seek の計数は Seek だけのまま) */
        int kind = s_hold_kind;
        /* P1179: FMT の保留時間は RW の最大値に混ぜない */
        if (kind == HK_FMT) { if (held > s_fmt_max_held) s_fmt_max_held = held; }
        else if (held > s_rw_max_held) s_rw_max_held = held;
        s_rw_rel[kind][idx]++;
        if (s_hold_ipl7_rd > 0u) s_rw_holds_with_ipl7++;
        if (owner > 0) s_rw_rel_owner_not_core++;
        if (s_rw_rel_lines < FDROT_REL_LOG_MAX) {
            s_rw_rel_lines++;
            debug_log(FDROT_TAG " release#%u f=%d gt=%llu kind=%s cmd=%u reason=%s planned=%llu held=%llu "
                      "ipl7_rd=%u other_rd=%u relay_owner=%d byte=0x%02x\n",
                      (unsigned)s_rw_rel_lines, g_mx68k_frame_num, (unsigned long long)s_gt, s_kind_name[kind],
                      (unsigned)s_cmd, s_rel_name[idx], (unsigned long long)planned, (unsigned long long)held,
                      (unsigned)s_hold_ipl7_rd, (unsigned)s_hold_other_rd, owner, (unsigned)s_hold_byte);
        }
        FDC_Write(s_hold_adr, s_hold_byte);
        s_head_loaded = 1;
        s_idle_since = s_gt;
        fdrot_after_exec(kind);
        return;
    }
    if (held > s_max_held) s_max_held = held;
    s_rel[idx]++;
    if (s_hold_ipl7_rd > 0u) s_holds_with_ipl7++;
    if (owner > 0) s_rel_owner_not_core++;
    /* P1175: 整定の起点は実際に解放した時刻(早期 flush でも予定時刻 s_release ではない)。
     * Seek の保留はステップ数≥1 のときだけ始まるので、ステップ数0・not ready・fast は設定しない */
    uint32_t us = s_hold_us & 3u;
    if (idx != REL_FAST && s_settle_ticks > 0ull) {
        s_settle_until[us] = s_gt + s_settle_ticks;
        s_settle_set++;
    }
    uint32_t n = 0;
    for (int i = 0; i < REL_N; i++) n += s_rel[i];
    if (n <= FDSEEK_LOG_MAX) {
        debug_log(FDSEEK_TAG " release#%u f=%d gt=%llu reason=%s planned=%llu held=%llu ipl7_rd=%u other_rd=%u "
                  "relay_owner=%d byte=0x%02x us=%u settle_until=%llu\n",
                  (unsigned)n, g_mx68k_frame_num, (unsigned long long)s_gt, s_rel_name[idx],
                  (unsigned long long)planned, (unsigned long long)held,
                  (unsigned)s_hold_ipl7_rd, (unsigned)s_hold_other_rd, owner, (unsigned)s_hold_byte,
                  (unsigned)us, (unsigned long long)s_settle_until[us]);
    }
    FDC_Write(s_hold_adr, s_hold_byte);
}

static int fdseek_reason_idx(const char *reason)
{
    if (reason == NULL) return REL_OTHER;
    for (int i = 0; i < REL_N; i++) {
        if (strcmp(reason, s_rel_name[i]) == 0) return i;
    }
    return REL_OTHER;
}

/* Seek/Recal の最終バイト。保留したら 1 を返す(呼出し元は FDC_Write しない) */
static int fdseek_try_hold(uint32_t adr, uint8_t data, int entry)
{
    uint32_t us = s_prm[0] & 3u;
    if (!s_srt_from_specify) s_seek_before_specify++;
    int ready = (s_drv >= 0) && FDD_IsReady(s_drv);
    if (!ready) { s_nohold_notready++; return 0; }   /* Core も同条件でシリンダを動かさない(fdc.c:351) */

    int target = 0;
    if (s_cmd == FDSEEK_CMD_SEEK) {
        target = data;
        if (target > FDSEEK_CYL_MAX) { target = FDSEEK_CYL_MAX; s_steps_clamped++; }
    }
    int pcn_from = s_pcn[us];
    int steps = target > pcn_from ? target - pcn_from : pcn_from - target;
    s_pcn[us] = target;   /* fast の間もヘッドは動く扱い(OFF へ戻したときの距離を保つ) */

    if (s_fast)      { s_nohold_fast++; return 0; }
    if (steps == 0)  { s_nohold_zero++; return 0; }

    uint64_t delay = (uint64_t)steps * (uint64_t)(16u - s_srt) * FDSEEK_TICKS_PER_MS
                   + FDSEEK_TAIL_TICKS;
    s_hold = 1;
    s_hold_kind = HK_SEEK;
    s_hold_us = us;
    s_hold_adr = adr;
    s_hold_byte = data;
    s_hold_start = s_gt;
    s_release = s_gt + delay;
    s_hold_ipl7_rd = 0;
    s_hold_other_rd = 0;
    s_holds++;
    if (s_holds <= FDSEEK_LOG_MAX) {
        debug_log(FDSEEK_TAG " hold#%u f=%d gt=%llu entry=%s cmd=%u us=%u drv=%d ready=%d pcn_from=%d target=%d "
                  "ncn_raw=%u steps=%d srt=%u srt_src=%s fast=%d delay_ticks=%llu release=%llu\n",
                  (unsigned)s_holds, g_mx68k_frame_num, (unsigned long long)s_gt, s_entry_name[entry],
                  (unsigned)s_cmd, (unsigned)us, (int)s_drv, ready, pcn_from, target,
                  (unsigned)(s_cmd == FDSEEK_CMD_SEEK ? data : 0u), steps, (unsigned)s_srt,
                  s_srt_from_specify ? "specify" : "default", (int)s_fast,
                  (unsigned long long)delay, (unsigned long long)s_release);
    }
    return 1;
}

/* P1170: RD/WR/RID の最終バイト。保留したら 1 を返す(呼出し元は FDC_Write しない)。
 * 0 を返した場合、呼出し元は FDC_Write の直後に fdrot_after_exec(s_rw_post_kind) を呼ぶ */
static int fdrot_on_final(uint32_t adr, uint8_t data, int entry, int kind)
{
    s_rw_final[kind]++;
    s_rw_post_kind = kind;
    /* 前の E-Phase の終了を tick より先に見つけた場合(同じ走査線内) */
    if (s_rw_track && !FDC_IsDataReady()) {
        s_last_end_gt = s_gt;
        s_n_eend++;
        s_rw_track = 0;
        s_rw_was_ready = 0;
    }

    /* 1. 判定の順序は Core に合わせる(fdc.c:227-230: WRITE は書込み禁止を先に見る)。
     *    両方が真の場合、計上されるのは readonly だけ */
    if (kind == HK_WR && s_drv >= 0 && FDD_IsReadOnly(s_drv)) { s_rw_nohold_readonly++; return 0; }
    int ready = (s_drv >= 0) && FDD_IsReady(s_drv);
    if (!ready) { s_rw_nohold_notready++; return 0; }
    int ro = (s_drv >= 0) ? (FDD_IsReadOnly(s_drv) ? 1 : 0) : 0;

    if (s_rot_mode == FDROT_MODE_OFF) { s_rw_off++; return 0; }
    uint32_t us = s_prm[0] & 3u;

    /* 2. 位置(s_prm: [0]=US [1]=C [2]=H [3]=R [4]=N [5]=EOT [6]=GPL [7]=DTL、Core FDCPRM0) */
    uint32_t r = s_prm[3], n = s_prm[4];
    uint64_t pos_rw = fdrot_pos(r, n);

    /* 3. ゲストの折返し(前の RW/RID の終了から) */
    long long delta = (s_last_end_gt == FDROT_GT_NONE) ? -1LL : (long long)(s_gt - s_last_end_gt);
    int after_seek = s_seek_since;
    s_seek_since = 0;

    /* 4. 計測のみモード: 3解釈を累積仮想オフセットで同時に計算し、Core へは素通し */
    if (s_rot_mode == FDROT_MODE_MEASURE) {
        /* P1175: 整定待ち。measure は fast でも仮想計算するのでここで計数してよい */
        uint64_t sw = s_settle_until[us] > s_gt ? s_settle_until[us] - s_gt : 0ull;
        if (sw > 0ull) { s_settle_applied[kind]++; s_settle_sum_ticks += sw; }
        uint64_t vph[FDROT_NI], vpos[FDROT_NI], sx[FDROT_NI];
        int vhlt[FDROT_NI];
        for (int x = 0; x < FDROT_NI; x++) {
            vph[x]  = (s_gt + sw + s_vofs[x]) % FDROT_ROT_TICKS;
            vpos[x] = (kind == HK_RID) ? fdrot_rid_pos(vph[x]) : pos_rw;
            sx[x]   = sw + fdrot_search(vpos[x], vph[x]);
            vhlt[x] = 0;
            if (x != FDROT_I_R && kind != HK_RID && !fdrot_loaded(x, s_vhead[x]) && sx[x] < s_hlt_ticks[x]) {
                sx[x] += FDROT_ROT_TICKS;
                vhlt[x] = 1;
                s_v_hlt_added[x]++;
            }
            s_vofs[x] += sx[x];
            s_vhead[x] = 1;
            s_v_hist[x][fdrot_bucket(sx[x])]++;
        }
        s_idle_since = s_gt;
        /* 仮想 hold 窓(選んだ解釈の待ち)。H-1 の vcollapse 用 */
        s_vwin = 1;
        s_vwin_kind = kind;
        s_vrel = s_gt + sx[s_interp];
        if (s_rw_cmd_lines < FDROT_CMD_LOG_MAX) {
            s_rw_cmd_lines++;
            debug_log(FDROT_TAG " cmd#%u f=%d gt=%llu mode=measure interp=%s entry=%s kind=%s cmd=%u us=%u drv=%d "
                      "ready=%d fast=%d ro=%d C=%u H=%u R=%u N=%u EOT=%u pos=%llu hlt_raw=%u hut_raw=%u "
                      "delta=%lld after_seek=%d "
                      "vph_A=%llu sx_A=%llu hlt_A=%d vofs_A=%llu hlt_ticks_A=%llu hut_ticks_A=%llu "
                      "vph_B=%llu sx_B=%llu hlt_B=%d vofs_B=%llu hlt_ticks_B=%llu hut_ticks_B=%llu "
                      "vph_R=%llu sx_R=%llu vofs_R=%llu vpos_A=%llu vpos_B=%llu vpos_R=%llu "
                      "settle_wait=%llu settle_until=%llu\n",
                      (unsigned)s_rw_cmd_lines, g_mx68k_frame_num, (unsigned long long)s_gt, s_interp_name[s_interp],
                      s_entry_name[entry], s_kind_name[kind], (unsigned)s_cmd, (unsigned)us, (int)s_drv, ready,
                      (int)s_fast, ro, (unsigned)s_prm[1], (unsigned)s_prm[2], (unsigned)r, (unsigned)n,
                      (unsigned)s_prm[5], (unsigned long long)pos_rw, (unsigned)s_hlt_raw, (unsigned)s_hut_raw,
                      delta, after_seek,
                      (unsigned long long)vph[0], (unsigned long long)sx[0], vhlt[0], (unsigned long long)s_vofs[0],
                      (unsigned long long)s_hlt_ticks[0], (unsigned long long)s_hut_ticks[0],
                      (unsigned long long)vph[1], (unsigned long long)sx[1], vhlt[1], (unsigned long long)s_vofs[1],
                      (unsigned long long)s_hlt_ticks[1], (unsigned long long)s_hut_ticks[1],
                      (unsigned long long)vph[2], (unsigned long long)sx[2], (unsigned long long)s_vofs[2],
                      (unsigned long long)vpos[0], (unsigned long long)vpos[1], (unsigned long long)vpos[2],
                      (unsigned long long)sw, (unsigned long long)s_settle_until[us]);
        }
        return 0;
    }

    /* 5. hold モード */
    if (s_fast) {
        s_rw_nohold_fast++;
        s_head_loaded = 1;
        s_idle_since = s_gt;
        return 0;
    }
    /* P1175: 整定待ち。fast で抜けた RW は計数も整定もしない */
    uint64_t sw = s_settle_until[us] > s_gt ? s_settle_until[us] - s_gt : 0ull;
    if (sw > 0ull) { s_settle_applied[kind]++; s_settle_sum_ticks += sw; }
    uint64_t ph = (s_gt + sw) % FDROT_ROT_TICKS;
    uint64_t pos = (kind == HK_RID) ? fdrot_rid_pos(ph) : pos_rw;
    uint64_t search = sw + fdrot_search(pos, ph);
    int head_loaded = s_head_loaded;
    int hlt_added = 0;
    if (s_interp != FDROT_I_R && kind != HK_RID && !fdrot_loaded(s_interp, s_head_loaded)
        && search < s_hlt_ticks[s_interp]) {
        search += FDROT_ROT_TICKS;
        hlt_added = 1;
        s_rw_hlt_added++;
    }
    s_hold = 1;
    s_hold_kind = kind;
    s_hold_adr = adr;
    s_hold_byte = data;
    s_hold_start = s_gt;
    s_release = s_gt + search;
    s_hold_ipl7_rd = 0;   /* Fable5 S-3: RW の開始経路でも 0 に戻す */
    s_hold_other_rd = 0;
    s_rw_hold[kind]++;
    s_rw_hist[fdrot_bucket(search)]++;
    s_rw_sum_search += search;
    if (s_rw_cmd_lines < FDROT_CMD_LOG_MAX) {
        s_rw_cmd_lines++;
        debug_log(FDROT_TAG " cmd#%u f=%d gt=%llu mode=hold interp=%s entry=%s kind=%s cmd=%u us=%u drv=%d ready=%d "
                  "fast=%d ro=%d C=%u H=%u R=%u N=%u EOT=%u phase=%llu pos=%llu search=%llu hlt_raw=%u hut_raw=%u "
                  "hlt_ticks=%llu hut_ticks=%llu head_loaded=%d hlt_added=%d delta=%lld after_seek=%d release=%llu "
                  "settle_wait=%llu settle_until=%llu\n",
                  (unsigned)s_rw_cmd_lines, g_mx68k_frame_num, (unsigned long long)s_gt, s_interp_name[s_interp],
                  s_entry_name[entry], s_kind_name[kind], (unsigned)s_cmd, (unsigned)us, (int)s_drv, ready,
                  (int)s_fast, ro, (unsigned)s_prm[1], (unsigned)s_prm[2], (unsigned)r, (unsigned)n,
                  (unsigned)s_prm[5], (unsigned long long)ph, (unsigned long long)pos, (unsigned long long)search,
                  (unsigned)s_hlt_raw, (unsigned)s_hut_raw, (unsigned long long)s_hlt_ticks[s_interp],
                  (unsigned long long)s_hut_ticks[s_interp], head_loaded, hlt_added, delta, after_seek,
                  (unsigned long long)s_release, (unsigned long long)sw, (unsigned long long)s_settle_until[us]);
    }
    return 1;
}

/* P1179(D-158): WRITE ID の最終バイト(D)。保留したら 1 を返す(呼出し元は FDC_Write しない)。
 * s_prm の配置は [0]=US [1]=N [2]=SC [3]=GPL [4]=D(Core FDCPRM2)で、fdrot_on_final の R/N とは違う。
 * 待ち=整定+次の INDEX(位相0)まで+1回転(書込み1周、XM6 fdi.cpp:1438-1441/fdc.cpp:2232-2234)。HLT は加えない。
 * 0 を返した場合、呼出し元は FDC_Write の直後に fdrot_after_exec(HK_FMT) を呼ぶ */
static int fdrot_on_final_fmt(uint32_t adr, uint8_t data, int entry)
{
    const int kind = HK_FMT;
    s_rw_final[kind]++;
    s_rw_post_kind = kind;
    if (s_rw_track && !FDC_IsDataReady()) {
        s_last_end_gt = s_gt;
        s_n_eend++;
        s_rw_track = 0;
        s_rw_was_ready = 0;
    }

    /* 判定の順序は Core に合わせる(fdc.c:337-341: 書込み禁止 → Ready) */
    if (s_drv >= 0 && FDD_IsReadOnly(s_drv)) { s_fmt_nohold_readonly++; return 0; }
    int ready = (s_drv >= 0) && FDD_IsReady(s_drv);
    if (!ready) { s_fmt_nohold_notready++; return 0; }
    int ro = (s_drv >= 0) ? (FDD_IsReadOnly(s_drv) ? 1 : 0) : 0;

    if (s_rot_mode == FDROT_MODE_OFF) { s_fmt_nohold_off++; return 0; }
    uint32_t us = s_prm[0] & 3u;

    long long delta = (s_last_end_gt == FDROT_GT_NONE) ? -1LL : (long long)(s_gt - s_last_end_gt);
    int after_seek = s_seek_since;
    s_seek_since = 0;

    if (s_rot_mode == FDROT_MODE_MEASURE) {
        uint64_t sw = s_settle_until[us] > s_gt ? s_settle_until[us] - s_gt : 0ull;
        if (sw > 0ull) { s_settle_applied[kind]++; s_settle_sum_ticks += sw; }
        uint64_t vph[FDROT_NI], sx[FDROT_NI];
        for (int x = 0; x < FDROT_NI; x++) {
            vph[x] = (s_gt + sw + s_vofs[x]) % FDROT_ROT_TICKS;
            sx[x]  = sw + fdrot_search(0ull, vph[x]) + FDROT_ROT_TICKS;
            s_vofs[x] += sx[x];
            s_vhead[x] = 1;
            s_v_hist[x][fdrot_bucket(sx[x])]++;
        }
        s_idle_since = s_gt;
        s_vwin = 1;
        s_vwin_kind = kind;
        s_vrel = s_gt + sx[s_interp];
        if (s_rw_cmd_lines < FDROT_CMD_LOG_MAX) {
            s_rw_cmd_lines++;
            debug_log(FDROT_TAG " cmd#%u f=%d gt=%llu mode=measure interp=%s entry=%s kind=%s cmd=%u us=%u drv=%d "
                      "ready=%d fast=%d ro=%d N=%u SC=%u GPL=%u D=0x%02x delta=%lld after_seek=%d "
                      "vph_A=%llu sx_A=%llu vofs_A=%llu vph_B=%llu sx_B=%llu vofs_B=%llu "
                      "vph_R=%llu sx_R=%llu vofs_R=%llu settle_wait=%llu settle_until=%llu\n",
                      (unsigned)s_rw_cmd_lines, g_mx68k_frame_num, (unsigned long long)s_gt, s_interp_name[s_interp],
                      s_entry_name[entry], s_kind_name[kind], (unsigned)s_cmd, (unsigned)us, (int)s_drv, ready,
                      (int)s_fast, ro, (unsigned)s_prm[1], (unsigned)s_prm[2], (unsigned)s_prm[3],
                      (unsigned)s_prm[4], delta, after_seek,
                      (unsigned long long)vph[0], (unsigned long long)sx[0], (unsigned long long)s_vofs[0],
                      (unsigned long long)vph[1], (unsigned long long)sx[1], (unsigned long long)s_vofs[1],
                      (unsigned long long)vph[2], (unsigned long long)sx[2], (unsigned long long)s_vofs[2],
                      (unsigned long long)sw, (unsigned long long)s_settle_until[us]);
        }
        return 0;
    }

    if (s_fast) {
        s_fmt_nohold_fast++;
        s_head_loaded = 1;
        s_idle_since = s_gt;
        return 0;
    }
    uint64_t sw = s_settle_until[us] > s_gt ? s_settle_until[us] - s_gt : 0ull;
    if (sw > 0ull) { s_settle_applied[kind]++; s_settle_sum_ticks += sw; }
    uint64_t ph = (s_gt + sw) % FDROT_ROT_TICKS;
    uint64_t idxwait = fdrot_search(0ull, ph);
    uint64_t search = sw + idxwait + FDROT_ROT_TICKS;
    int head_loaded = s_head_loaded;
    s_hold = 1;
    s_hold_kind = kind;
    s_hold_adr = adr;
    s_hold_byte = data;
    s_hold_start = s_gt;
    s_release = s_gt + search;
    s_hold_ipl7_rd = 0;
    s_hold_other_rd = 0;
    s_rw_hold[kind]++;
    s_fmt_sum_search += search;
    if (s_rw_cmd_lines < FDROT_CMD_LOG_MAX) {
        s_rw_cmd_lines++;
        debug_log(FDROT_TAG " cmd#%u f=%d gt=%llu mode=hold interp=%s entry=%s kind=%s cmd=%u us=%u drv=%d ready=%d "
                  "fast=%d ro=%d N=%u SC=%u GPL=%u D=0x%02x phase=%llu idxwait=%llu search=%llu head_loaded=%d "
                  "delta=%lld after_seek=%d release=%llu settle_wait=%llu settle_until=%llu\n",
                  (unsigned)s_rw_cmd_lines, g_mx68k_frame_num, (unsigned long long)s_gt, s_interp_name[s_interp],
                  s_entry_name[entry], s_kind_name[kind], (unsigned)s_cmd, (unsigned)us, (int)s_drv, ready,
                  (int)s_fast, ro, (unsigned)s_prm[1], (unsigned)s_prm[2], (unsigned)s_prm[3], (unsigned)s_prm[4],
                  (unsigned long long)ph, (unsigned long long)idxwait, (unsigned long long)search, head_loaded,
                  delta, after_seek, (unsigned long long)s_release, (unsigned long long)sw,
                  (unsigned long long)s_settle_until[us]);
    }
    return 1;
}

int mx68k_fdseek_absorb_w3(uint32_t adr, uint8_t data, int entry)
{
    if (!s_hold || s_hold_kind == HK_SEEK) return 0;
    if (entry < 0 || entry > 2) entry = FDSEEK_ENTRY_PROBE;
    s_hold_wr_by_reg[((adr & 7u) >> 1) & 3u]++;
    if ((adr & 7u) != 0x03u) return 0;
    if (s_hold_kind == HK_RD || s_hold_kind == HK_RID) {
        s_rw_w3_drop++;
        if (s_w3_lines < FDROT_W3_LOG_MAX) {
            s_w3_lines++;
            debug_log(FDROT_TAG " w3_drop f=%d gt=%llu kind=%s cmd=%u byte=0x%02x PC=0x%06x entry=%s n=%u\n",
                      g_mx68k_frame_num, (unsigned long long)s_gt, s_kind_name[s_hold_kind], (unsigned)s_cmd,
                      (unsigned)data, (unsigned)(mx_cpu_get_pc() & 0xFFFFFFu), s_entry_name[entry],
                      (unsigned)s_rw_w3_drop);
        }
        return 1;
    }
    /* P1179: WRITE ID の保留も捨てない(ID 表の先頭バイトを守る)。件数は FMT 専用に数える */
    if (s_hold_kind == HK_FMT) {
        s_fmt_hold_w3++;
        if (s_w3_lines < FDROT_W3_LOG_MAX) {
            s_w3_lines++;
            debug_log(FDROT_TAG " fmt_hold_w3 f=%d gt=%llu cmd=%u byte=0x%02x PC=0x%06x entry=%s n=%u\n",
                      g_mx68k_frame_num, (unsigned long long)s_gt, (unsigned)s_cmd, (unsigned)data,
                      (unsigned)(mx_cpu_get_pc() & 0xFFFFFFu), s_entry_name[entry], (unsigned)s_fmt_hold_w3);
        }
        return 0;
    }
    /* WRITE の保留は捨てない(ポーリング型の書込みドライバの最初のデータバイトは、flush してから渡すのが正しい) */
    s_wr_hold_w3++;
    if (s_w3_lines < FDROT_W3_LOG_MAX) {
        s_w3_lines++;
        debug_log(FDROT_TAG " wr_hold_w3 f=%d gt=%llu cmd=%u byte=0x%02x PC=0x%06x entry=%s n=%u\n",
                  g_mx68k_frame_num, (unsigned long long)s_gt, (unsigned)s_cmd, (unsigned)data,
                  (unsigned)(mx_cpu_get_pc() & 0xFFFFFFu), s_entry_name[entry], (unsigned)s_wr_hold_w3);
    }
    return 0;
}

int mx68k_fdseek_core_busy_for_relay(void)
{
    if (s_hold) return 1;
    return (FDC_Read(0xE94001u) & 0x10u) ? 1 : 0;
}

/* ===========================================================================
 *  P1181 (D-161): READ DIAGNOSTIC(cmd 2)の診断プローブ [P1181-DIAG](観測のみ・挙動不変)
 * ---------------------------------------------------------------------------
 *  - 書込み側: mx68k_fdseek_core_write() の既存の分類(s_cmd/s_left)に相乗りし、
 *    コマンドバイトのヒストグラム・READ DIAG の最終パラメータ・$E94005/$E94007 を記録する。
 *  - 読出し側: mx68k_fddiag_note_read()(floppyu_regprobe.c から常に呼ばれる)。
 *    加算(rd_hook_total/rd_hook_data)は常時、データ/リザルトの採取は open 中だけ。
 *  - Core に対して呼ぶのは FDD_GetCurrentID/FDD_IsReady/FDC_IsDataReady/FDC_Read(0xE94001)
 *    のみ(いずれも状態を書かない。記号表は .mx68k_cycles/P1181_plan.md)。
 *    ★P1182/P1183: MX68K_DEBUG_FDDIAG_FROM_INDEX が ON(P1183 から既定 ON、"0" で OFF)のとき、
 *    条件を満たす READ DIAG でだけ fddiag_rewind() が XDF_Seek/DIM_Seek を呼ぶ(Core の
 *    XDFTrk/XDFCur・DIMTrk/DIMCur を書く)。"0"(OFF)では従来どおり状態を書かない。
 *  - 出力は debug_log のみ(ログ OFF なら即 return)。P1181 自体は環境変数フラグを作らない
 *    (D-161 巻き戻しスイッチ[P1182 導入、P1183 で既定 ON]は別。記号表は .mx68k_cycles/P1182_plan.md)。
 *  - 相対時間 dF/dGT はすべて「その READ DIAG の最終パラメータ受信時(open)」からの差。
 * =========================================================================== */
#define FDDIAG_TAG            "[P1181-DIAG]"
#define FDDIAG_DETAIL_MAX     256u
#define FDDIAG_RING           8
#define FDDIAG_AFTER_WIN      8u
#define FDDIAG_AFTER_MAX      512u
#define FDDIAG_EJECT_MAX      64u
#define FDDIAG_REST_BYTES     32u
#define FDDIAG_FNV_OFFSET     0x811C9DC5u
#define FDDIAG_FNV_PRIME      0x01000193u

enum { DGC_RES = 0, DGC_NEXT_CMD, DGC_EJECT, DGC_RESET, DGC_N };
static const char *const s_dg_close_name[DGC_N] = { "res", "next_cmd", "eject", "reset" };

/* P1182: 巻き戻しの判定結果(READ DIAG 1件につき必ずどれか1つ) */
enum { RW_OFF = 0, RW_OK_XDF, RW_OK_DIM, RW_SKIP_R, RW_SKIP_N, RW_SKIP_TRK, RW_SKIP_CUR0,
       RW_SKIP_NOTREADY, RW_SKIP_NOPRE, RW_NA, RW_N };
static const char *const s_rw_name[RW_N] = { "off", "ok_xdf", "ok_dim", "skip_r", "skip_n", "skip_trk",
                                             "skip_cur0", "skip_notready", "skip_nopre", "na" };

typedef struct {
    uint32_t seq;
    int32_t  f;
    uint64_t gt;
    uint32_t pc;
    int32_t  drv;
    int      pcn;
    uint8_t  b0;
    uint8_t  prm[8];                 /* us,C,H,R,N,EOT,GSL,DTL(生値) */
    FDCID    pre, post, end;         /* 必ず零初期化し、ok で有効性を示す(C-3) */
    int      pre_ok, post_ok, end_ok;
    uint8_t  msr_open;               /* open 直後の MSR 生値 */
    int      dr_open;                /* open 直後の FDC_IsDataReady() */
    uint32_t xfer;                   /* データ相で受け取ったバイト数(複数セクタ継続も累積) */
    uint8_t  res[7];
    uint8_t  res_n;
    uint32_t fnv, fnv1k, fnvrest;
    uint8_t  rest[FDDIAG_REST_BYTES];
    uint8_t  rest_n;
    int      log_on;                 /* open 時に debug_log が ON だったか(OFF なら FNV 等を省く) */
    int      close;
    int      rw;                     /* P1182: 巻き戻しの判定(RW_*) */
    FDCID    rwid;                   /* P1182: 巻き戻し直後(FDC_Write の前)の FDD_GetCurrentID */
    int      rwid_ok;
} fddiag_rec_t;

static fddiag_rec_t s_dg_cur;
static int      s_dg_open = 0;
static uint8_t  s_dg_b0 = 0;
static fddiag_rec_t s_dg_ring[FDDIAG_RING];
static uint32_t s_dg_ring_n = 0;              /* 格納済み件数(累積) */
/* after 窓(直前に閉じた READ DIAG の後続イベント) */
static int      s_dg_after_active = 0;
static uint32_t s_dg_after_seq = 0;
static uint32_t s_dg_after_k = 0;
static int32_t  s_dg_after_f = 0;
static uint64_t s_dg_after_gt = 0;
/* 直前に閉じた READ DIAG(eject 行用) */
static uint32_t s_dg_last_seq = 0;
static int32_t  s_dg_last_f = 0;
static uint64_t s_dg_last_gt = 0;
static int      s_dg_last_st1 = -1;
static int      s_dg_first_done = 0;
static uint64_t s_dg_sum_prev_sig = 0;

/* 計数(累積。reset でも零にしない) */
static uint32_t s_dg_cmd_hist[32];
static uint32_t s_dg_cmd2_total, s_dg_diag_total;
static uint32_t s_dg_n_hist[9];               /* [8] = N>7 */
static uint32_t s_dg_st1_hist[256];
static uint32_t s_dg_st0ic_hist[4];
static uint32_t s_dg_res_incomplete, s_dg_r_eq_eot, s_dg_mt_bit, s_dg_sk_bit;
static uint32_t s_dg_same_trk, s_dg_req_r_eq_ret_r, s_dg_xfer_over_1k, s_dg_xfer_short;
static uint32_t s_dg_close_hist[DGC_N];
static uint64_t s_dg_rd_hook_total;           /* MSR ポーリングを含む全件(高頻度なので 64bit、C-3) */
static uint64_t s_dg_rd_hook_data;            /* うち $E94003(データ・リザルトとも) */
static uint32_t s_dg_rd_data_open;            /* open 中の $E94003 読出し数(累積、C-1) */
static uint32_t s_dg_e5_writes, s_dg_eject_total, s_dg_eject_after_diag;
static uint32_t s_dg_detail_lines, s_dg_detail_dropped, s_dg_after_lines, s_dg_after_dropped;
static uint32_t s_dg_eject_lines, s_dg_log_on_cmds;
static uint32_t s_dg_rw_hist[RW_N];           /* P1182: 判定結果別の件数(累積) */
static uint32_t s_dg_rewind_post_mismatch;    /* P1182: 巻き戻した後、Core 実行後の post のトラックが pre と違う件数 */

extern int mx68k_get_debug_log_enabled(void);   /* Bridge/EmulatorBridge.c */

/* 期待転送量。Core:fdc.c:202 は `bufnum = (retid.n) ? (128<<prm0->n) : prm0->dtl`——分岐は
 * **返された ID の N(retid.n)**、大きさは**要求 N**。retid は Bridge から見えないため、
 * 最終パラメータ直後の FDD_GetCurrentID(post)の N で代用する: XDF は retid.n=3 固定
 * (Core:disk_xdf.c:179)で post.n も 3、DIM は同一トラックの SetID なので一致。
 * D88 の post は「次のセクタ」(Core:disk_d88.c:284-287)なので一致しない場合がある。post 不明なら -1 */
static int64_t fddiag_exp(const fddiag_rec_t *r)
{
    if (!r->post_ok) return -1;
    if (r->post.n == 0u) return (int64_t)r->prm[7];   /* retid.n==0 → DTL */
    uint8_t n = r->prm[4];
    if (n > 16u) return -1;                            /* 表示上の頭打ち(シフト量の未定義回避) */
    return (int64_t)128 << n;                          /* 要求 N=0 なら 128 */
}

/* ret_r_est: XDF/DIM・単一セクタ(R==EOT)・正常終了(res_n==7 かつ IC==0)のときだけ有効。無効なら -1。
 * ★D88 では post が「次のセクタ」を指すため(Core:disk_d88.c:284-287)、この値は意味を持たない */
static int fddiag_ret_r_est(const fddiag_rec_t *r)
{
    if (r->res_n != 7u || (r->res[0] >> 6) != 0u) return -1;
    if (r->prm[3] != r->prm[5]) return -1;
    if (!r->post_ok) return -1;
    return ((r->post.r + 6) & 7) + 1;
}

static int fddiag_same_trk(const fddiag_rec_t *r)
{
    if (!r->pre_ok || !r->post_ok) return -1;
    return (r->pre.c == r->post.c && r->pre.h == r->post.h) ? 1 : 0;
}

static void fddiag_id_str(char *buf, size_t cap, int ok, const FDCID *id)
{
    snprintf(buf, cap, "%d:%u/%u/%u/%u", ok, (unsigned)id->c, (unsigned)id->h,
             (unsigned)id->r, (unsigned)id->n);
}

/* 1件の READ DIAG を1行で出す。head は "diag#N" または "last8 eject#E k=K n=N diag#S" */
static void fddiag_emit(const fddiag_rec_t *r, const char *head)
{
    char pre[24], post[24], end[24], rwid[24], rest[FDDIAG_REST_BYTES * 2u + 2u], rre[8], st[4];
    fddiag_id_str(pre,  sizeof(pre),  r->pre_ok,  &r->pre);
    fddiag_id_str(post, sizeof(post), r->post_ok, &r->post);
    fddiag_id_str(end,  sizeof(end),  r->end_ok,  &r->end);
    fddiag_id_str(rwid, sizeof(rwid), r->rwid_ok, &r->rwid);   /* P1182 */
    int rwc = (r->rw >= 0 && r->rw < RW_N) ? r->rw : RW_OFF;
    if (r->rest_n == 0u) {
        snprintf(rest, sizeof(rest), "-");
    } else {
        for (uint32_t i = 0; i < r->rest_n; i++) snprintf(rest + i * 2u, 3, "%02x", (unsigned)r->rest[i]);
    }
    int rr = fddiag_ret_r_est(r);
    if (rr < 0) snprintf(rre, sizeof(rre), "-"); else snprintf(rre, sizeof(rre), "%d", rr);
    int stk = fddiag_same_trk(r);
    if (stk < 0) snprintf(st, sizeof(st), "-"); else snprintf(st, sizeof(st), "%d", stk);
    char res[40];
    int p = 0;
    res[0] = '\0';
    for (uint32_t i = 0; i < r->res_n && i < 7u; i++) {
        p += snprintf(res + p, sizeof(res) - (size_t)p, "%s%02x", i ? "," : "", (unsigned)r->res[i]);
    }
    if (r->res_n == 0u) snprintf(res, sizeof(res), "-");
    /* 注: ret_r_est と exp は post(最終パラメータ直後の回転位置)からの導出値。D88 では post が
     * 「次のセクタ」を指すため意味を持たない(生の pre/post/end を併記しているので個別に読むこと) */
    debug_log(FDDIAG_TAG " %s f=%d gt=%llu PC=0x%06x drv=%d b0=0x%02x b1=0x%02x C=%u H=%u R=%u N=%u EOT=%u "
              "GSL=%u DTL=%u pcn=%d pre=%s post=%s end=%s same_trk=%s ret_r_est=%s exp=%lld xfer=%u "
              "msr_open=0x%02x dr_open=%d res_n=%u res=%s fnv=%08x fnv1k=%08x fnvrest=%08x rest32=%s "
              "log=%d close=%s rw=%s rwid=%s\n",
              head, (int)r->f, (unsigned long long)r->gt, (unsigned)r->pc, (int)r->drv,
              (unsigned)r->b0, (unsigned)r->prm[0], (unsigned)r->prm[1], (unsigned)r->prm[2],
              (unsigned)r->prm[3], (unsigned)r->prm[4], (unsigned)r->prm[5], (unsigned)r->prm[6],
              (unsigned)r->prm[7], r->pcn, pre, post, end, st, rre, (long long)fddiag_exp(r),
              (unsigned)r->xfer, (unsigned)r->msr_open, r->dr_open, (unsigned)r->res_n, res,
              (unsigned)r->fnv, (unsigned)r->fnv1k, (unsigned)r->fnvrest, rest, r->log_on,
              s_dg_close_name[r->close], s_rw_name[rwc], rwid);
}

static uint64_t fddiag_sig(void)
{
    /* 周期要約は READ DIAG 由来の変化だけで出す(通常のディスク読出し・コマンド・$E94005 では出さない)。
     * rd_hook_*・cmd_hist・e5_writes は含めない(要約行には出る) */
    uint64_t sig = (uint64_t)s_dg_cmd2_total + s_dg_diag_total + s_dg_rd_data_open + s_dg_detail_dropped;
    for (int i = 0; i < DGC_N; i++) sig += s_dg_close_hist[i];
    return sig;
}

static void fddiag_summary(const char *why)
{
    char cmdh[400], st1h[400];
    int p = 0;
    cmdh[0] = '\0';
    for (int i = 0; i < 32; i++) {
        if (s_dg_cmd_hist[i] && p < (int)sizeof(cmdh) - 16)
            p += snprintf(cmdh + p, sizeof(cmdh) - (size_t)p, "%s%d:%u", p ? "," : "", i, s_dg_cmd_hist[i]);
    }
    if (p == 0) snprintf(cmdh, sizeof(cmdh), "-");
    p = 0;
    st1h[0] = '\0';
    for (int i = 0; i < 256; i++) {
        if (s_dg_st1_hist[i] && p < (int)sizeof(st1h) - 20)
            p += snprintf(st1h + p, sizeof(st1h) - (size_t)p, "%s0x%02x:%u", p ? "," : "", i, s_dg_st1_hist[i]);
    }
    if (p == 0) snprintf(st1h, sizeof(st1h), "-");
    debug_log(FDDIAG_TAG " sum why=%s f=%d gt=%llu cmd2_total=%u diag_total=%u untarget=%u cmd_hist=%s "
              "n_hist=0:%u,1:%u,2:%u,3:%u,4:%u,5:%u,6:%u,7:%u,gt7:%u st1_hist=%s "
              "st0ic_hist=00:%u,01:%u,10:%u,11:%u res_incomplete=%u r_eq_eot=%u mt_bit=%u sk_bit=%u "
              "same_trk=%u req_r_eq_ret_r=%u xfer_over_1k=%u xfer_short=%u "
              "close=res:%u,next_cmd:%u,eject:%u,reset:%u rd_hook_total=%llu rd_hook_data=%llu "
              "rd_data_open=%u e5_writes=%u eject_total=%u eject_after_diag=%u detail_lines=%u "
              "detail_dropped=%u after_lines=%u after_dropped=%u log_on_cmds=%u open=%d "
              "rewind_env=%d rewind_applied=%u rewind_applied_xdf=%u rewind_applied_dim=%u "
              "rewind_skip=r:%u,n:%u,trk:%u,cur0:%u,notready:%u,nopre:%u rewind_na=%u "
              "rewind_post_mismatch=%u rewind_off=%u\n",
              why, g_mx68k_frame_num, (unsigned long long)s_gt, s_dg_cmd2_total, s_dg_diag_total,
              s_cmd_untarget, cmdh,
              s_dg_n_hist[0], s_dg_n_hist[1], s_dg_n_hist[2], s_dg_n_hist[3], s_dg_n_hist[4],
              s_dg_n_hist[5], s_dg_n_hist[6], s_dg_n_hist[7], s_dg_n_hist[8], st1h,
              s_dg_st0ic_hist[0], s_dg_st0ic_hist[1], s_dg_st0ic_hist[2], s_dg_st0ic_hist[3],
              s_dg_res_incomplete, s_dg_r_eq_eot, s_dg_mt_bit, s_dg_sk_bit,
              s_dg_same_trk, s_dg_req_r_eq_ret_r, s_dg_xfer_over_1k, s_dg_xfer_short,
              s_dg_close_hist[DGC_RES], s_dg_close_hist[DGC_NEXT_CMD], s_dg_close_hist[DGC_EJECT],
              s_dg_close_hist[DGC_RESET],
              (unsigned long long)s_dg_rd_hook_total, (unsigned long long)s_dg_rd_hook_data,
              s_dg_rd_data_open, s_dg_e5_writes, s_dg_eject_total, s_dg_eject_after_diag,
              s_dg_detail_lines, s_dg_detail_dropped, s_dg_after_lines, s_dg_after_dropped,
              s_dg_log_on_cmds, s_dg_open,
              /* P1182: 判定結果別の分母。rewind_env=1 なら applied+skip+na=diag_total(計数整合のみ)。
               * OFF のときは全件 rewind_off に入り、他は 0 になる */
              s_diagfi, s_dg_rw_hist[RW_OK_XDF] + s_dg_rw_hist[RW_OK_DIM],
              s_dg_rw_hist[RW_OK_XDF], s_dg_rw_hist[RW_OK_DIM],
              s_dg_rw_hist[RW_SKIP_R], s_dg_rw_hist[RW_SKIP_N], s_dg_rw_hist[RW_SKIP_TRK],
              s_dg_rw_hist[RW_SKIP_CUR0], s_dg_rw_hist[RW_SKIP_NOTREADY], s_dg_rw_hist[RW_SKIP_NOPRE],
              s_dg_rw_hist[RW_NA], s_dg_rewind_post_mismatch, s_dg_rw_hist[RW_OFF]);
    s_dg_sum_prev_sig = fddiag_sig();
}

/* 周期要約(mx68k_fdseek_tick_line の 600 フレーム判定内から呼ぶ)。最初の1回は件数に関係なく出す */
static void fddiag_period(void)
{
    if (!s_dg_first_done) {
        s_dg_first_done = 1;
        fddiag_summary("first");
        return;
    }
    if (fddiag_sig() != s_dg_sum_prev_sig) fddiag_summary("period");
}

/* after 窓へイベントを記録する(ev: "cmd"/"e5"/"e7")。戻り値は窓内の k(窓外なら 0) */
static uint32_t fddiag_after_event(const char *ev, uint8_t val, int eject)
{
    if (!s_dg_after_active) return 0;
    s_dg_after_k++;
    uint32_t k = s_dg_after_k;
    if (s_dg_after_lines < FDDIAG_AFTER_MAX) {
        s_dg_after_lines++;
        debug_log(FDDIAG_TAG " after seq=%u k=%u f=%d gt=%llu dF=%d dGT=%llu ev=%s val=0x%02x drv=%d eject=%d\n",
                  s_dg_after_seq, k, g_mx68k_frame_num, (unsigned long long)s_gt,
                  (int)(g_mx68k_frame_num - s_dg_after_f), (unsigned long long)(s_gt - s_dg_after_gt),
                  ev, (unsigned)val, (int)s_drv, eject);
    } else {
        s_dg_after_dropped++;
    }
    if (s_dg_after_k >= FDDIAG_AFTER_WIN) s_dg_after_active = 0;
    return k;
}

static void fddiag_close(int why)
{
    if (!s_dg_open) return;
    fddiag_rec_t *r = &s_dg_cur;
    s_dg_open = 0;
    r->close = why;
    memset(&r->end, 0, sizeof(r->end));
    r->end_ok = FDD_GetCurrentID(r->drv, &r->end) ? 1 : 0;

    s_dg_close_hist[why]++;
    if (r->res_n == 7u) {
        s_dg_st1_hist[r->res[1]]++;
        s_dg_st0ic_hist[(r->res[0] >> 6) & 3u]++;
    } else {
        s_dg_res_incomplete++;
    }
    if (fddiag_same_trk(r) == 1) s_dg_same_trk++;
    int rr = fddiag_ret_r_est(r);
    if (rr >= 0 && (uint8_t)rr == r->prm[3]) s_dg_req_r_eq_ret_r++;
    if (r->xfer > 1024u) s_dg_xfer_over_1k++;
    /* xfer_short: 正常終了(res_n==7・IC==0)なのに導出転送量より少なかった件 */
    int64_t exp = fddiag_exp(r);
    if (r->res_n == 7u && (r->res[0] >> 6) == 0u && exp >= 0 && (int64_t)r->xfer < exp) s_dg_xfer_short++;

    if (s_dg_detail_lines < FDDIAG_DETAIL_MAX) {
        char head[24];
        snprintf(head, sizeof(head), "diag#%u", r->seq);
        s_dg_detail_lines++;
        fddiag_emit(r, head);
    } else {
        s_dg_detail_dropped++;
    }

    /* 直近8件のリングへ(詳細行を出したかどうかに関係なく) */
    s_dg_ring[s_dg_ring_n % FDDIAG_RING] = *r;
    s_dg_ring_n++;

    s_dg_last_seq = r->seq;
    s_dg_last_f = r->f;
    s_dg_last_gt = r->gt;
    s_dg_last_st1 = (r->res_n >= 2u) ? (int)r->res[1] : -1;

    /* after 窓を張り替える(起点は open 時刻) */
    s_dg_after_active = 1;
    s_dg_after_seq = r->seq;
    s_dg_after_k = 0;
    s_dg_after_f = r->f;
    s_dg_after_gt = r->gt;
}

/* コマンドバイト受信時(mx68k_fdseek_core_write の !param 分岐) */
static void fddiag_on_cmd_byte(uint8_t data)
{
    uint8_t c = data & 0x1Fu;
    s_dg_cmd_hist[c]++;
    if (c == 2u) s_dg_cmd2_total++;
    s_dg_b0 = data;
    if (s_dg_open) fddiag_close(DGC_NEXT_CMD);
    fddiag_after_event("cmd", data, 0);
}

/* READ DIAG の最終パラメータ: Core へ渡す前の回転位置 */
static void fddiag_pre_final(FDCID *pre, int *pre_ok)
{
    memset(pre, 0, sizeof(*pre));
    *pre_ok = FDD_GetCurrentID(s_drv, pre) ? 1 : 0;
}

/* D-161 部分修正(P1182 で実験導入、P1183 で既定 ON): READ DIAG の最終パラメータを Core へ
 * 渡す直前に、論理セクタポインタをトラック先頭(R=1)へ戻す。MX68K_DEBUG_FDDIAG_FROM_INDEX は
 * 未設定/"1"/不正値で ON、"0" で OFF。実機は INDEX 直後のセクタから読む(Inside X68000 §5-7
 * 書籍 p.411)が、Core の XDF_ReadDiag は XDFCur から読むため、その開始位置だけを合わせる。
 * トラック先頭へ戻すだけで、P1170 の INDEX 位相(回転位相モデル)とは別物。
 *  - 部分修正: 照合不一致時の ST1(Core:fdc.c:203 の 0x24)・リザルト R は変えない。D88 は対象外。
 *  - 介入はこの最終パラメータ検知点(=READ DIAG の開始時)だけ。継続実行(FDC_NextTrack、
 *    Core:fdc.c:364-380)は FDC_Write を通らないので介入しない(Core 案を採らない理由)。
 *  - 方法: XDF_Seek(drv, t^1) を1回呼ぶ。別トラックへ動くので Core:disk_xdf.c:87 の副作用で
 *    XDFCur=0 になる。直後の Core 自身の FDD_Seek(目標 t、Core:fdc.c:188)は XDFTrk!=t なので
 *    もう一度 XDFCur=0 にし、XDF_ReadDiag は R=1 から読む。XDF/DIM 内部の静的変数と tmp 以外は
 *    書かない(fdc.cyl・s_pcn・ST・FDD_Seek の trk_B4/usleep には触れない)。
 *  - 条件(どれか外れたら介入しない): R==1・N==3(P1181 実測の範囲に限る)、ドライブ準備完了、
 *    pre が取れた、同一トラック(s_pcn+HD。Core の目標 (fdc.cyl<<1)+HD の代用)、Cur!=0。
 *  - XDF の成否は FDD_GetCurrentID(Core の型別ディスパッチ)で t^1・r=1 を確かめる。
 *  - DIM(C-1): SetID が 2HS は r+9、2HDE は h+0x80 を乗せ(Core:disk_dim.c:139-158)、
 *    CheckTrack(t^1) が偽なら GetCurrentID 自体が偽になる(:262-270)。このため DIM は
 *    DIM_Seek の戻り値(TRUE)で ok_dim とし、rwid はログ用の生値に留める。なお 2HS/2HDE では
 *    pre の h/r にも同じオフセットが乗るため、手前の同一トラック・Cur!=0 判定が正しく働かない
 *    (2HDE は skip_trk に落ちる、2HS は Cur=0 でも適用され得る。適用しても結果は同じで無害)。
 *    DIM で意味のある判定ができるのは 2HD だけ——本サイクルの H-1 は XDF 経路のみ使う。
 *  - 修復は入れない(Q-1)。Core の Seek が失敗して XDFTrk が t^1 に残った件は
 *    rewind_post_mismatch で数えるだけ。
 *  - 戻り値は RW_*。rwid/rwid_ok は巻き戻しを試みた件だけ有効(他は零・0) */
static int fddiag_rewind(const FDCID *pre, int pre_ok, FDCID *rwid, int *rwid_ok)
{
    memset(rwid, 0, sizeof(*rwid));
    *rwid_ok = 0;
    if (!s_diagfi) return RW_OFF;
    /* s_prm はコマンドバイトを含まない(s_idx=0 から格納): [0]=US/HD、[3]=R、[4]=N(Core:fdc.c:20-30) */
    if (s_prm[3] != 1u) return RW_SKIP_R;
    if (s_prm[4] != 3u) return RW_SKIP_N;
    if (s_drv < 0 || s_drv > 3 || !FDD_IsReady(s_drv)) return RW_SKIP_NOTREADY;
    if (!pre_ok) return RW_SKIP_NOPRE;
    if ((int)pre->c != s_pcn[s_drv] || (uint32_t)pre->h != ((s_prm[0] >> 2) & 1u)) return RW_SKIP_TRK;
    if (pre->r == 1u) return RW_SKIP_CUR0;

    int32_t t = (int32_t)pre->c * 2 + (int32_t)pre->h;
    int32_t t2 = t ^ 1;
    FDCID tmp;
    memset(&tmp, 0, sizeof(tmp));
    if (XDF_Seek(s_drv, t2, &tmp)) {
        *rwid_ok = FDD_GetCurrentID(s_drv, rwid) ? 1 : 0;
        if (*rwid_ok && (int32_t)rwid->c == (t2 >> 1) && (int32_t)rwid->h == (t2 & 1) && rwid->r == 1u)
            return RW_OK_XDF;
    }
    memset(&tmp, 0, sizeof(tmp));
    if (DIM_Seek(s_drv, t2, &tmp)) {
        memset(rwid, 0, sizeof(*rwid));
        *rwid_ok = FDD_GetCurrentID(s_drv, rwid) ? 1 : 0;
        return RW_OK_DIM;   /* C-1: DIM_Seek の戻り値で判定(rwid は生値のみ) */
    }
    return RW_NA;
}

/* READ DIAG の最終パラメータを Core へ渡した直後(Core は FDC_Write 内で同期実行済み) */
static void fddiag_open(const FDCID *pre, int pre_ok, int rw, const FDCID *rwid, int rwid_ok)
{
    if (s_dg_open) fddiag_close(DGC_NEXT_CMD);   /* 防御用(通常はコマンドバイトで閉じ済み) */
    fddiag_rec_t *r = &s_dg_cur;
    memset(r, 0, sizeof(*r));
    s_dg_diag_total++;
    r->seq = s_dg_diag_total;
    r->f = g_mx68k_frame_num;
    r->gt = s_gt;
    r->pc = mx_cpu_get_pc() & 0xFFFFFFu;
    r->drv = s_drv;
    r->pcn = (s_drv >= 0 && s_drv <= 3) ? s_pcn[s_drv] : -1;
    r->b0 = s_dg_b0;
    memcpy(r->prm, s_prm, sizeof(r->prm));
    r->pre = *pre;
    r->pre_ok = pre_ok;
    r->post_ok = FDD_GetCurrentID(s_drv, &r->post) ? 1 : 0;
    r->msr_open = FDC_Read(0xE94001u);              /* Core:fdc.c:474-478(読取りのみ) */
    r->dr_open = FDC_IsDataReady() ? 1 : 0;
    r->fnv = r->fnv1k = r->fnvrest = FDDIAG_FNV_OFFSET;
    r->log_on = mx68k_get_debug_log_enabled() ? 1 : 0;
    r->close = DGC_RES;
    if (r->log_on) s_dg_log_on_cmds++;
    /* P1182: 巻き戻しの判定を記録する */
    r->rw = (rw >= 0 && rw < RW_N) ? rw : RW_OFF;
    r->rwid = *rwid;
    r->rwid_ok = rwid_ok;
    s_dg_rw_hist[r->rw]++;
    if ((r->rw == RW_OK_XDF || r->rw == RW_OK_DIM) && r->pre_ok && r->post_ok &&
        (r->post.c != r->pre.c || r->post.h != r->pre.h)) {
        s_dg_rewind_post_mismatch++;   /* R-3/R-4 の検出用(修復はしない) */
    }

    uint8_t n = r->prm[4];
    s_dg_n_hist[n > 7u ? 8u : n]++;
    if (r->prm[3] == r->prm[5]) s_dg_r_eq_eot++;
    if (r->b0 & 0x80u) s_dg_mt_bit++;
    if (r->b0 & 0x20u) s_dg_sk_bit++;
    s_dg_open = 1;
}

/* $E94005 書込みの Core への受け渡し後。ready_before/after は 4 ドライブ分のビット列 */
static void fddiag_on_e5(uint8_t data, uint32_t ready_before, uint32_t ready_after)
{
    s_dg_e5_writes++;
    int eject = (ready_before & ~ready_after & 0x0Fu) ? 1 : 0;
    if (!eject) {
        fddiag_after_event("e5", data, 0);
        return;
    }
    s_dg_eject_total++;
    if (s_dg_open) fddiag_close(DGC_EJECT);
    uint32_t after_idx = fddiag_after_event("e5", data, 1);
    if (after_idx > 0u) s_dg_eject_after_diag++;
    if (s_dg_eject_lines < FDDIAG_EJECT_MAX) {
        s_dg_eject_lines++;
        char st1[8];
        if (s_dg_last_st1 < 0) snprintf(st1, sizeof(st1), "-");
        else snprintf(st1, sizeof(st1), "0x%02x", (unsigned)s_dg_last_st1);
        int have = (s_dg_diag_total > 0u);
        debug_log(FDDIAG_TAG " eject#%u f=%d gt=%llu PC=0x%06x data=0x%02x ready_before=%x ready_after=%x "
                  "last_diag_seq=%u dF_since_diag=%d dGT_since_diag=%llu last_st1=%s after_idx=%u\n",
                  s_dg_eject_total, g_mx68k_frame_num, (unsigned long long)s_gt,
                  (unsigned)(mx_cpu_get_pc() & 0xFFFFFFu), (unsigned)data,
                  (unsigned)ready_before, (unsigned)ready_after, s_dg_last_seq,
                  have ? (int)(g_mx68k_frame_num - s_dg_last_f) : -1,
                  have ? (unsigned long long)(s_gt - s_dg_last_gt) : 0ull, st1, (unsigned)after_idx);
        /* 直近の READ DIAG を k=1(最古)〜k=n(最新=排出直前)の順で再出力する(C-2) */
        uint32_t n = s_dg_ring_n < FDDIAG_RING ? s_dg_ring_n : FDDIAG_RING;
        for (uint32_t k = 1; k <= n; k++) {
            const fddiag_rec_t *r = &s_dg_ring[(s_dg_ring_n - n + (k - 1u)) % FDDIAG_RING];
            char head[64];
            snprintf(head, sizeof(head), "last8 eject#%u k=%u n=%u diag#%u", s_dg_eject_total, k, n, r->seq);
            fddiag_emit(r, head);
        }
    }
    fddiag_summary("eject");
}

static uint32_t fddiag_ready_bits(void)
{
    uint32_t b = 0;
    for (int d = 0; d < 4; d++) if (FDD_IsReady(d)) b |= 1u << d;
    return b;
}

int mx68k_fddiag_active(void)
{
    return s_dg_open;
}

void mx68k_fddiag_note_read(uint32_t adr, uint8_t ret, int data_ready_before, uint8_t msr_before)
{
    s_dg_rd_hook_total++;
    if ((adr & 7u) != 0x03u) return;
    s_dg_rd_hook_data++;
    if (!s_dg_open || data_ready_before < 0) return;
    s_dg_rd_data_open++;
    fddiag_rec_t *r = &s_dg_cur;
    if (data_ready_before) {
        uint32_t i = r->xfer++;
        if (r->log_on) {
            r->fnv = (r->fnv ^ ret) * FDDIAG_FNV_PRIME;
            if (i < 1024u) {
                r->fnv1k = (r->fnv1k ^ ret) * FDDIAG_FNV_PRIME;
            } else {
                r->fnvrest = (r->fnvrest ^ ret) * FDDIAG_FNV_PRIME;
                if (r->rest_n < FDDIAG_REST_BYTES) r->rest[r->rest_n++] = ret;
            }
        }
    } else if ((msr_before & 0x50u) == 0x50u) {
        if (r->res_n < 7u) r->res[r->res_n++] = ret;
        if (r->res_n == 7u) fddiag_close(DGC_RES);
    }
}

void mx68k_fdseek_core_write(uint32_t adr, uint8_t data, int entry)
{
    if (entry < 0 || entry > 2) entry = FDSEEK_ENTRY_PROBE;
    s_writes[entry]++;

    /* 0. P1170: READ/RID 保留中の $E94003 は捨てる(flush より前) */
    if (mx68k_fdseek_absorb_w3(adr, data, entry)) return;

    /* 0b. P1170: 計測のみモードの仮想 hold 窓。Core の E-Phase データ書込みは hold 時には起きないので除く */
    if (s_vwin) {
        if (s_gt >= s_vrel) {
            s_vwin = 0;
        } else if (!((adr & 7u) == 0x03u && FDC_IsDataReady())) {
            s_vwr_by_reg[((adr & 7u) >> 1) & 3u]++;
            if (!((adr & 7u) == 0x03u && (s_vwin_kind == HK_RD || s_vwin_kind == HK_RID))) {
                s_vcollapse++;   /* hold なら flush で縮退していた書込み */
                s_vwin = 0;
            }
        }
    }

    /* 1. 保留中なら先に渡す(ゲストが書いた順に Core へ届ける) */
    if (s_hold) {
        static const int idx_by_reg[8] = { REL_OTHER, REL_WRITE1, REL_OTHER, REL_WRITE3,
                                           REL_OTHER, REL_WRITE5, REL_OTHER, REL_WRITE7 };
        fdseek_flush_idx(idx_by_reg[adr & 7u]);
    }

    /* 1a. P1170: READ の E-Phase 中の $E94003 を数える(挙動は変えない。全モード) */
    if ((adr & 7u) == 0x03u && FDC_IsDataReady() && fdrot_kind_of(s_cmd) == HK_RD) {
        s_rd_ephase_w3++;
        if (s_w3_lines < FDROT_W3_LOG_MAX) {
            s_w3_lines++;
            debug_log(FDROT_TAG " rd_ephase_w3 f=%d gt=%llu cmd=%u byte=0x%02x PC=0x%06x entry=%s n=%u\n",
                      g_mx68k_frame_num, (unsigned long long)s_gt, (unsigned)s_cmd, (unsigned)data,
                      (unsigned)(mx_cpu_get_pc() & 0xFFFFFFu), s_entry_name[entry], (unsigned)s_rd_ephase_w3);
        }
    }

    /* 1b. ドライブ選択ミラー(Core:fdc.c:565 と同じ式) */
    if ((adr & 7u) == 0x07u) {
        s_drv = (data & 0x80u) ? (int32_t)(data & 3u) : -1;
    }

    /* 2. データレジスタは Core の状態で分類する */
    int post_kind = HK_SEEK;
    int dg_final = 0;               /* P1181: READ DIAG の最終パラメータ */
    if ((adr & 7u) == 0x03u && !FDC_IsDataReady()) {
        int param = (FDC_Read(0xE94001u) & 0x50u) == 0x10u;   /* Core:fdc.c:474-477 */
        if (!param) {
            s_cmd  = data & 0x1Fu;
            s_left = FDSEEK_CMD_TABLE[s_cmd];
            s_idx  = 0;
            if (s_cmd == FDSEEK_CMD_SPECIFY)    s_cmd3++;
            else if (s_cmd == FDSEEK_CMD_RECAL) s_cmd7++;
            else if (s_cmd == FDSEEK_CMD_SEEK)  s_cmd15++;
            int k = fdrot_kind_of(s_cmd);
            if (k != HK_SEEK) s_cmd_kind[k]++;
            else if (s_cmd == 2u || s_cmd == 17u || s_cmd == 25u || s_cmd == 29u) s_cmd_untarget++;
            fddiag_on_cmd_byte(data);   /* P1181: 観測のみ */
        } else if (s_left == 0u) {
            s_desync++;   /* Core はパラメータ待ちだが Bridge の追跡は完了済み → 素通し */
        } else {
            if (s_cmd == FDSEEK_CMD_SPECIFY && s_idx == 0u) {
                s_srt = (uint8_t)(data >> 4);
                s_srt_from_specify = 1;
                s_hut_raw = data & 0x0Fu;                   /* P1170: XM6 fdc.cpp:1234-1247 */
            }
            if (s_cmd == FDSEEK_CMD_SPECIFY && s_idx == 1u) {
                s_hlt_raw = (uint8_t)((data >> 1) & 0x7Fu);
                s_hlthut_from_specify = 1;
                fdrot_calc_hlthut();
            }
            if (s_idx < (uint8_t)sizeof(s_prm)) s_prm[s_idx] = data;
            s_idx++;
            s_left--;
            /* 3. 最終バイト: Seek/Recal は P1169、RD/WR/RID は P1170 */
            if (s_left == 0u) {
                if (s_cmd == FDSEEK_CMD_SEEK || s_cmd == FDSEEK_CMD_RECAL) {
                    if (s_cmd == FDSEEK_CMD_SEEK) s_seek_since = 1;
                    if (fdseek_try_hold(adr, data, entry)) return;
                } else {
                    int k = fdrot_kind_of(s_cmd);
                    if (k == HK_FMT) {
                        if (fdrot_on_final_fmt(adr, data, entry)) return;
                        post_kind = k;
                    } else if (k != HK_SEEK) {
                        if (fdrot_on_final(adr, data, entry, k)) return;
                        post_kind = k;
                    } else if (s_cmd == 2u) {
                        dg_final = 1;   /* cmd 2 は保留しない(素の FDC_Write で即実行される) */
                    }
                }
            }
        }
    }

    /* 4. それ以外はそのまま */
    /* P1181: Core へ渡す前の観測(READ DIAG の回転位置、$E94005 の READY) */
    FDCID dg_pre;
    int dg_pre_ok = 0;
    FDCID dg_rwid;                  /* P1182 */
    int dg_rwid_ok = 0;
    int dg_rw = RW_OFF;
    uint32_t dg_ready_before = 0;
    memset(&dg_rwid, 0, sizeof(dg_rwid));
    /* pre は巻き戻しより前に採る(pre は「介入前の状態」、介入の有無は rw/rwid が示す) */
    if (dg_final) fddiag_pre_final(&dg_pre, &dg_pre_ok);
    /* D-161(P1183 から既定 ON): スイッチ ON かつ条件成立時だけ、Core が READ DIAG を同期実行する前にトラック先頭へ戻す */
    if (dg_final) dg_rw = fddiag_rewind(&dg_pre, dg_pre_ok, &dg_rwid, &dg_rwid_ok);
    if ((adr & 7u) == 0x05u) dg_ready_before = fddiag_ready_bits();
    FDC_Write(adr, data);
    if (post_kind != HK_SEEK) fdrot_after_exec(post_kind);
    /* P1181: Core へ渡した後の観測 */
    if (dg_final) fddiag_open(&dg_pre, dg_pre_ok, dg_rw, &dg_rwid, dg_rwid_ok);
    if ((adr & 7u) == 0x05u) fddiag_on_e5(data, dg_ready_before, fddiag_ready_bits());
    else if ((adr & 7u) == 0x07u) fddiag_after_event("e7", data, 0);
}

int mx68k_fdseek_holding(void)
{
    return s_hold;
}

void mx68k_fdseek_tick_line(int32_t fc, int32_t vl, int32_t vt)
{
    if (vt > 0 && fc > 0) {
        /* fd_latency_experiment.c:288-293 と同じ式。Σ dt = fc を厳密に満たす */
        int64_t a = ((int64_t)fc * (int64_t)(vl + 1)) / (int64_t)vt;
        int64_t b = ((int64_t)fc * (int64_t)vl) / (int64_t)vt;
        if (a > b) s_gt += (uint64_t)(a - b);
    }
    if (s_hold) {
        if (s_fast)                fdseek_flush_idx(REL_FAST);
        else if (s_gt >= s_release) fdseek_flush_idx(REL_TIME);
    }
    /* P1170: E-Phase 終了の監視(前の走査線で DataReady=1、今は 0) */
    if (s_rw_track) {
        int rdy = FDC_IsDataReady() ? 1 : 0;
        if (s_rw_was_ready && !rdy) {
            s_last_end_gt = s_gt;
            s_n_eend++;
            s_rw_track = 0;
        }
        s_rw_was_ready = rdy;
    }
    /* P1170: ヘッドのアンロード(HUT)。計測のみモードの仮想 busy は実時間の終了で代用する */
    if (s_head_loaded || s_vhead[FDROT_I_A] || s_vhead[FDROT_I_B]) {
        int busy = s_hold || (FDC_Read(0xE94001u) & 0x10u);
        if (busy) {
            s_idle_since = s_gt;
        } else {
            uint64_t idle = s_gt - s_idle_since;
            if (s_head_loaded && s_interp != FDROT_I_R && idle >= s_hut_ticks[s_interp]) {
                s_head_loaded = 0;
                s_unload++;
            }
            for (int x = FDROT_I_A; x <= FDROT_I_B; x++) {
                if (s_vhead[x] && idle >= s_hut_ticks[x]) { s_vhead[x] = 0; s_v_unload[x]++; }
            }
        }
    }
    if (g_mx68k_frame_num < s_sum_prev_f) s_sum_prev_f = g_mx68k_frame_num;   /* フレーム番号の巻き戻し対策 */
    if (vl == 0 && (g_mx68k_frame_num - s_sum_prev_f) >= FDSEEK_SUM_PERIOD) {
        s_sum_prev_f = g_mx68k_frame_num;
        uint64_t sig = fdseek_sig();
        if (sig != s_sum_prev_sig) {
            s_sum_prev_sig = sig;
            fdseek_summary("period");
        }
        uint64_t rsig = fdrot_sig();
        if (rsig != s_rot_sum_prev_sig) {
            s_rot_sum_prev_sig = rsig;
            fdrot_summary("period");
        }
        fddiag_period();   /* P1181: 最初の1回は必ず、以降は変化時のみ */
    }
}

void mx68k_fdseek_flush(const char *reason)
{
    if (!s_hold) return;
    fdseek_flush_idx(fdseek_reason_idx(reason));
}

/* P1170: 環境変数(init 時に1回) */
static void fdrot_read_env(void)
{
    const char *m = getenv("MX68K_FDROT_MODE");
    s_env_mode_str = m ? m : "(unset)";
    s_env_mode_rejected = 0;
    if (m == NULL || strcmp(m, "hold") == 0) s_rot_mode = FDROT_MODE_HOLD;
    else if (strcmp(m, "measure") == 0)      s_rot_mode = FDROT_MODE_MEASURE;
    else if (strcmp(m, "off") == 0)          s_rot_mode = FDROT_MODE_OFF;
    else { s_rot_mode = FDROT_MODE_HOLD; s_env_mode_rejected = 1; }

    const char *i = getenv("MX68K_FDROT_INTERP");
    s_env_interp_str = i ? i : "(unset)";
    s_env_interp_rejected = 0;
    if (i == NULL)                                         s_interp = FDROT_HOLD_INTERP;
    else if (strcmp(i, "a") == 0 || strcmp(i, "A") == 0)   s_interp = FDROT_I_A;
    else if (strcmp(i, "b") == 0 || strcmp(i, "B") == 0)   s_interp = FDROT_I_B;
    else if (strcmp(i, "r") == 0 || strcmp(i, "R") == 0)   s_interp = FDROT_I_R;
    else { s_interp = FDROT_HOLD_INTERP; s_env_interp_rejected = 1; }

    /* P1175: 整定待ち(ms、0〜50 の10進整数のみ受け付ける)。A/B と感度確認用 */
    const char *st = getenv("MX68K_FDSEEK_SETTLE_MS");
    s_env_settle_str = st ? st : "(unset)";
    s_env_settle_rejected = 0;
    s_settle_ticks = FDSEEK_SETTLE_TICKS_DEFAULT;
    if (st != NULL) {
        uint32_t v = 0;
        int ok = (st[0] != '\0');
        for (const char *p = st; ok && *p != '\0'; p++) {
            if (*p < '0' || *p > '9') { ok = 0; break; }
            v = v * 10u + (uint32_t)(*p - '0');
            if (v > FDSEEK_SETTLE_MS_MAX) ok = 0;
        }
        if (ok) s_settle_ticks = (uint64_t)v * FDSEEK_TICKS_PER_MS;
        else    s_env_settle_rejected = 1;
    }

    /* D-161 部分修正: READ DIAG をトラック先頭(R=1)から読ませるスイッチ(P1183 から既定 ON)。
     * 未設定/"1"=ON、"0"=OFF(対照・緊急回避用)、それ以外は既定の ON+(rejected)
     * (MX68K_FDSEEK_SETTLE_MS と同じく不正値は既定へ倒す)。P1170 の INDEX 位相とは別物 */
    const char *dfi = getenv("MX68K_DEBUG_FDDIAG_FROM_INDEX");
    s_env_diagfi_str = dfi ? dfi : "(unset)";
    s_env_diagfi_rejected = 0;
    if (dfi == NULL || strcmp(dfi, "1") == 0) s_diagfi = 1;
    else if (strcmp(dfi, "0") == 0)           s_diagfi = 0;
    else { s_diagfi = 1; s_env_diagfi_rejected = 1; }
}

void mx68k_fdseek_reset(const char *site)
{
    int discarded = s_hold;
    int discarded_kind = s_hold_kind;
    if (site != NULL && strcmp(site, "init") == 0) fdrot_read_env();
    s_hold = 0;   /* FDC_Init が Core を 0 にしたので保留バイトは渡さない */
    s_hold_kind = HK_SEEK;
    s_cmd = 0; s_left = 0; s_idx = 0;
    memset(s_prm, 0, sizeof(s_prm));
    memset(s_pcn, 0, sizeof(s_pcn));
    s_drv = 0;
    s_srt = FDSEEK_SRT_DEFAULT;
    s_srt_from_specify = 0;
    /* P1170: ヘッド・HLT/HUT・仮想オフセット・δの基準を巻き戻す */
    s_hut_raw = FDROT_HUT_RAW_DEFAULT;
    s_hlt_raw = FDROT_HLT_RAW_DEFAULT;
    s_hlthut_from_specify = 0;
    fdrot_calc_hlthut();
    s_head_loaded = 0;
    memset(s_vhead, 0, sizeof(s_vhead));
    memset(s_vofs, 0, sizeof(s_vofs));
    s_idle_since = s_gt;
    s_last_end_gt = FDROT_GT_NONE;
    s_seek_since = 0;
    s_rw_track = 0;
    s_rw_was_ready = 0;
    s_vwin = 0;
    memset(s_settle_until, 0, sizeof(s_settle_until));
    s_hold_us = 0;
    s_sum_prev_f = g_mx68k_frame_num;
    /* P1181: open 中の READ DIAG を閉じる。after 窓も閉じる。カウンタは累積のまま */
    if (s_dg_open) fddiag_close(DGC_RESET);
    s_dg_after_active = 0;
    if (s_dg_diag_total > 0u) fddiag_summary("reset");
    debug_log(FDSEEK_TAG " wire site=%s fast=%d settle_ticks=%llu settle_form=b env_settle=%s%s "
              "discarded=%d discarded_kind=%s rot_mode=%s interp=%s env_mode=%s%s env_interp=%s%s "
              "env_diagfi=%s%s diagfi=%d\n",
              site ? site : "?", (int)s_fast, (unsigned long long)s_settle_ticks,
              s_env_settle_str, s_env_settle_rejected ? "(rejected)" : "", discarded,
              s_kind_name[discarded_kind], s_mode_name[s_rot_mode], s_interp_name[s_interp],
              s_env_mode_str, s_env_mode_rejected ? "(rejected)" : "",
              s_env_interp_str, s_env_interp_rejected ? "(rejected)" : "",
              s_env_diagfi_str, s_env_diagfi_rejected ? "(rejected)" : "", s_diagfi);
}

void mx68k_fdseek_set_fast(int enabled)
{
    s_fast = enabled ? 1 : 0;
}

void mx68k_fdseek_note_msr_read(void)
{
    if (!s_hold) return;
    uint32_t sr = mx_cpu_get_sr();
    int ipl7 = ((sr >> 8) & 7u) == 7u;
    if (ipl7) s_hold_ipl7_rd++; else s_hold_other_rd++;
    if (s_hold_kind == HK_SEEK) {
        if (ipl7) s_msr_rd_ipl7++; else s_msr_rd_other++;
    } else {
        if (ipl7) s_rw_msr_rd_ipl7[s_hold_kind]++; else s_rw_msr_rd_other[s_hold_kind]++;
    }
}

void mx68k_fdseek_note_desync_relay(void)
{
    s_desync_relay++;
}
