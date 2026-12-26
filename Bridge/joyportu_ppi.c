/* ===========================================================================
 *  P1210: じょいぽーとU君 NOTIFY 本体のラッパー(表 0x4D 差替え)[P1210-JPU-PPI]
 * ---------------------------------------------------------------------------
 *  ゲートの順(.mx68k_cycles/P1210_plan.md「全ゲート判定表」):
 *   G2 ワードアクセスは表を2回通る(偶数・奇数の2回のバイト呼出し)
 *   G4 偶数番地は元関数を呼ぶだけ(課金・送信・写しの更新・計数をしない)
 *   W1 書込みは元の PPI_Write を必ず先に呼ぶ / W2 写しは接続の有無にかかわらず毎回更新
 *   G5 CPU 実行中でなければ装置へ送らず待たず課金しない(D-4)
 *   G6 接続中(READY・同じ世代・故障停止でない)。未同期なら初期同期 S6 をここで行う
 *   RA/RC/W 各ゲートの課金(100µs、U-1(b)=停止負債)・保留 CW の送出・写像・ACK 待ち・故障停止
 *  MX の逸脱(U-5): D-1 BSR 記憶を PortC 全書込み・CW・初期同期・install で消す /
 *   D-4 CPU 実行外は送らない / D-5'(a) install で写し A/B/C=0・ゲスト CW 保持 /
 *   D-6(a) ゲスト CW が未知なら初期同期は PortC だけ / D-7(a) 未知の受信は無視して計数(通信層)。
 *  P1221(COMMAND モード、.mx68k_cycles/P1221_plan.md「変更内容 2」): ACK を待たず、CW は保留せず即時に送る。
 *   PortA/B 読出しは課金して 0x3A/0x3B を送り1バイト受ける。PortA の応答が 1..127 なら続くその数のバイトを
 *   列として受け、以後の PortA 読出しへ1バイトずつ返す。BSR(PC4)は応答を1バイト受け、FF なら条件つきで列を捨てる。
 *   どの応答も上限 100ms。NOTIFY の経路とログは変えない。
 *  P1221 改訂5: 100ms 返事が無いときは、表も接続もそのままで通信層へ見分けを頼む(mx68k_joyportu_usb_cmd_probe)。
 *   見分け中は通信層が READY でないので jpp_link が 0 を返し、未接続と同じ扱い(送らない・課金しない・元の関数)。
 *   再開すれば世代が変わっているので初期同期からやり直す。戻らなければ次の PPI アクセスで故障停止にする。
 *  P1222: COMMAND で装置へ送らないアクセス(列から返す PortA 読出し・同じ値で送らない BSR)には課金しない(既定)。
 *   この2種類の課金だけは、環境変数 MX68K_JOYPORTU_CHARGE_US(0〜100、または alt)で変えられる(診断用)。
 *   送るアクセスと NOTIFY は変えない。
 *  実装は MX 独自(参照したのは装置とやり取りするバイト列の写像だけ)。
 * =========================================================================== */

#include "joyportu_ppi.h"
#include "joyportu_usb.h"

#include <math.h>
#include <stdatomic.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

extern void debug_log(const char* fmt, ...);                 /* Bridge/EmulatorBridge.c */
extern int  g_mx68k_frame_num;                               /* Bridge/EmulatorBridge.c */
extern double mx68k_p972_clock_mhz(void);                    /* Bridge/EmulatorBridge.c(MHz=num/den) */
extern int  mx68k_p808_overshoot_fix_value(void);            /* Bridge/EmulatorBridge.c */
extern int  m68000_in_execute(void);                         /* Bridge/m68000_bridge.c(s_p657_in_execute) */
extern void m68000_charge_stall_cycles(uint64_t stall);      /* Bridge/m68000_bridge.c(U-1(b)) */
extern void m68000_jpu_charge_stats(uint64_t* debt_add, uint64_t* rel_rem, uint64_t* path5,
                                    uint64_t* sup_nz, uint64_t* debt_now);

extern uint8_t (*MemReadTable[])(uint32_t);
extern void    (*MemWriteTable[])(uint32_t, uint8_t);

#define JPP_TAG            "[P1210-JPU-PPI]"
#define JPP_TABLE_IDX      0x4D        /* (0xE9A000>>13)&0xFF、Core:mem_wrap.c:58-68 */
#define JPP_WAIT_US        100.0       /* XEiJ+t の設計値(PPI.java:156) */
#define JPP_ACK_TIMEOUT_MS 100         /* D-2(ユーザー決定) */
#define JPP_SUM_FRAMES     60          /* 要約行の定期出力の間隔(F-12) */
#define JPP_VALS_MAX       16

/* ---- COMMAND モード(P1221_plan.md 記号表) ---- */
#define JPC_TAG            "[P1221-JPU-CMD]"
#define JPC_READ_A         0x3A
#define JPC_READ_B         0x3B
#define JPC_PF_MAX         127         /* 長さ前置の最大(1..127) */
#define JPC_KILL_POS       35          /* 消費がこれ以上なら BSR 応答 FF で列を捨てる(PPI.java:1406) */
#define JPC_T_FIRST        64          /* 生記録(a): install ごとに最初の何往復を1行ずつ出すか */
#define JPC_T_RING         128         /* 生記録(b): 出来事のときに吐く直近の往復数 */
#define JPC_T_PER_LINE     16
#define JPC_NR_LIMIT       5           /* 歯止め: 60秒の間にこの回数の返事なしで、続けずに故障停止(改訂5、設計値) */
#define JPC_NR_WINDOW_US   60000000
#define JPC_T_STR          100         /* 1往復の文字列の長さの上限 */
#define JPC_T_FRAMES       600         /* 生記録(c): 直近16往復を出す間隔(フレーム) */
#define JPC_PF_FRAMES      15          /* 列の生記録(pf 行)の最短間隔(フレーム) */

/* ---- 装置へ送らないアクセスの課金 x(P1222_plan.md「変更内容 A」) ---- */
#define JPC_ENV_CHARGE     "MX68K_JOYPORTU_CHARGE_US"
#define JPC_CHARGE_DEF_US  0           /* 既定。装置とやりとりしないアクセスには、やりとりの時間を足さない(100 なら P1221 までと同じ動き) */
#define JPC_CHARGE_MAX_US  100
#define JPC_ALT_FRAMES     1800        /* alt: 100 と 0 を入れ替える間隔(フレーム、約30秒) */

/* 送信の種類 */
enum { TK_A = 0, TK_B, TK_C, TK_BSR, TK_CW, TK_N };
static const char* const k_tk_name[TK_N] = { "a", "b", "c", "bsr", "cw" };

/* ---- 表 ---- */
static uint8_t (*s_orig_read)(uint32_t)           = NULL;
static void    (*s_orig_write)(uint32_t, uint8_t) = NULL;
static int      s_installed = 0;     /* 表が自分を指しているか */
static int      s_ever      = 0;     /* 一度でも導入したか(要約行の有無) */
static int      s_next_sum_f = 0;

/* ---- 写し(ゲスト側)・装置側 ---- */
static int      s_guest_cw  = -1;    /* ゲストが最後に書いた有効な CW((d&0x84)==0x80)。-1=未知 */
static uint8_t  s_guest_pa  = 0, s_guest_pb = 0, s_guest_pc = 0;
static int      s_dev_cw     = -1;   /* 装置側 CW(送って ACK を得た値)。-1=未知 */
static uint32_t s_dev_cw_gen = 0;    /* s_dev_cw が有効な接続世代 */
/* 改訂5(K-1、COMMAND だけ): 見分けを頼んだ時の装置側 CW の控え。-1=無し。見分けからの再開の初期同期で、ゲスト CW が
 * 未知(状態ロードの後)のときだけ使う。使った後・install・故障停止で捨てる(⌘R の後の新しい接続では使わない=D-6(a) のまま) */
static int      s_dev_cw_keep = -1;
static int      s_dev_cw_next = -1;  /* 保留中の CW(CW 遅延送信)。-1=無し */
static int      s_bsr_last  = -1;    /* BSR 重複抑止の記憶。-1=無し */

/* ---- 接続世代・故障停止 ---- */
static uint32_t s_sync_gen  = 0;     /* 初期同期を済ませた世代(0=未同期) */
static uint32_t s_fault_gen = 0;     /* 故障停止した世代(この世代では接続中として振る舞わない、B-3) */
static _Atomic int s_fault  = 0;
static char     s_fault_reason[24] = "-";

/* ---- 計数 ---- */
static uint64_t s_calls_r, s_calls_w, s_active_r, s_active_w, s_noncpu_r, s_noncpu_w, s_gc_fallback_r;
static uint64_t s_tx_bytes, s_tx_kind[TK_N], s_tx_c_samehi, s_tx_bsr_dup, s_acks;
static uint64_t s_rtt_max_us, s_rtt_sum_us;
static int64_t  s_t_last_tx_us = 0;
static uint32_t s_last_rtt_us = 0;      /* 直近の jpp_tx の ACK 往復時間(sync 行用) */
static uint64_t s_wait_cyc_sum, s_wait_n, s_wait_n_r, s_wait_n_w;
static uint64_t s_guest_chg_a, s_guest_chg_b;
static int      s_last_ret_a = -1, s_last_ret_b = -1;   /* 変化の基準点(接続後の最初の読出しで置く) */
static uint64_t s_syncs;
/* P1212(U-2(a)): CPU 実行中(count=1)の PortA/B 読出しの経路別計数。
 * dev=装置キャッシュを返した / nocw=装置側 CW 未設定で写しを返した / out=装置側 CW でそのポートが出力扱いで写しを返した */
static uint64_t s_rd_a_dev, s_rd_b_dev, s_rd_a_nocw, s_rd_b_nocw, s_rd_a_out, s_rd_b_out;
static int      s_vals_n[TK_N];
static uint8_t  s_vals[TK_N][JPP_VALS_MAX];

/* ---- COMMAND モードの状態(P1221)。NOTIFY では使わない(s_last_addr だけは更新される) ---- */
static uint8_t  s_pf[JPC_PF_MAX];       /* まとめて届いた値の列 */
static int      s_pf_len = 0, s_pf_pos = 0;   /* 長さ(0=列なし)・消費した数。使い切っても次の読出しか破棄までは「列あり」 */
static int      s_last_addr = -1;       /* 直前に CPU がアクセスした奇数番地の下位3bit。-1=無し */
static int      s_cmd_ret_a = -1, s_cmd_ret_b = -1;   /* 直前にゲストへ返した値(CPU 実行外の読出し用)。-1=無し */

/* 計数(累計。install では消さない) */
static uint64_t s_c_x3a, s_c_x3a_1b, s_c_x3a_pf, s_c_x3a_fail, s_c_x3b, s_c_pf_hit, s_c_pf_exhaust;
static uint64_t s_c_bsr18, s_c_bsr19, s_c_bsr4, s_c_bsr4_00, s_c_bsr4_ff, s_c_bsr4_other, s_c_bsr4_fail;
static uint64_t s_c_ff_nocache, s_c_ff_keep, s_c_kill7, s_c_kill35;
static uint64_t s_c_rda_other, s_c_rda_other_pf, s_c_rd_c_unsup;
static uint64_t s_c_wait_us, s_c_wait_n, s_c_resp_bytes;
static uint32_t s_c_wait_max_us;
static uint64_t s_c_hist1b[256];        /* 0x3A への1バイト応答の値ごとの数 */
static int      s_c_x3a_run = 0, s_c_x3a_run_max = 0;   /* 最後の 0x18 からの 0x3A の連続回数・最大 */
static int      s_c_pf_len_min = 0, s_c_pf_len_max = 0;

/* 生記録(1往復=番号・フレーム・送信・受信・µs・その時点の列の位置) */
typedef struct {
    uint32_t n;            /* 通し番号 */
    int      f;            /* フレーム */
    uint8_t  tx;
    int16_t  rx;           /* 最初の受信バイト。-1=応答を待たない送信、-2=応答なし(失敗) */
    int16_t  rx_more;      /* 続けて受けた数(列の長さ) */
    uint32_t us;
    int16_t  pos, len;     /* 往復の後の列の位置・長さ */
    int64_t  ts, rdy;      /* 送信の直前の時刻と、その接続が READY になった時刻(改訂5) */
    uint32_t w;            /* この送信の前に、通信層が間隔を空けるために待ったµs(0=待たず) */
} jpc_trip;
static jpc_trip s_trip[JPC_T_RING];
static uint32_t s_trip_n = 0;           /* 記録した総数 */
static int      s_t_left = 0;           /* (a) の残り */
static int      s_t_next_f = 0;         /* (c) の次のフレーム */
enum { TE_FAULT = 0, TE_PF, TE_KILL, TE_RUN4, TE_RUN64, TE_RUN512, TE_N };
static const char* const k_te_name[TE_N] = { "fault", "pf_first", "kill_first", "run4", "run64", "run512" };
static int      s_te_done[TE_N];        /* (b) install ごとに同じ理由は1回 */
/* 列の生記録(pf 行) */
static uint8_t  s_pf_logged[JPC_PF_MAX];
static int      s_pf_logged_len = 0, s_pf_next_f = 0;
static uint64_t s_pf_same = 0, s_pf_sup = 0;   /* 前回出した列と同じで出さなかった数・間隔で抑えた数 */

/* 返事なし(改訂5) */
static int      s_probe_open = 0;                 /* 見分けを頼んで、まだ結末を見ていない */
static uint64_t s_c_noresp = 0, s_c_nr_repeat = 0, s_c_rtt10 = 0;
static int64_t  s_nr_hist[JPC_NR_LIMIT];          /* 直近の返事なしの時刻 */
static uint32_t s_nr_hist_n = 0;
static int64_t  s_last_nr_us = 0;                 /* 最後の応答なし送信の時刻・その時の転送数 */
static uint64_t s_last_nr_tr = 0, s_sync_tr = 0;  /* 転送数は 0x18 の数で数える。s_sync_tr=同期した時の値 */
static int64_t  s_fr_t = 0, s_fr_gap_us = -1;     /* フレーム番号が変わって最初の PPI アクセスの時刻・その前との間 */
static int      s_fr_f = -1, s_fr_gap_f = 0;

/* 装置へ送らないアクセスの課金(P1222)。install で環境変数から決める */
static int      s_x_us = JPC_CHARGE_DEF_US;
static int      s_x_alt = 0, s_x_alt_f0 = -1;     /* alt か・入れ替えの起点のフレーム(-1=まだ) */
static uint64_t s_wait_free_n = 0;                /* x=0 で課金しなかったアクセス数 */
static uint64_t s_c_rd_c = 0;                     /* COMMAND の PortC 読出し(1回で2回課金するので、アクセス数の計算で引く) */

static int jpp_is_cmd(void) { return mx68k_joyportu_usb_mode() == MX68K_JPU_MODE_COMMAND; }

/* 列・直前番地・直前に返した値を捨てる(install・初期同期・状態ロード・故障停止。世代の変化は初期同期が受け持つ) */
static void jpc_drop(void)
{
    s_pf_len = 0;
    s_pf_pos = 0;
    s_last_addr = -1;
    s_cmd_ret_a = -1;
    s_cmd_ret_b = -1;
}

static int jpc_trip_str(char* out, size_t outsz, const jpc_trip* t)
{
    char rx[16];
    if (t->rx == -1)          snprintf(rx, sizeof(rx), "-");
    else if (t->rx < 0)       snprintf(rx, sizeof(rx), "none");
    else if (t->rx_more > 0)  snprintf(rx, sizeof(rx), "%02X+%d", (unsigned)t->rx, t->rx_more);
    else                      snprintf(rx, sizeof(rx), "%02X", (unsigned)t->rx);
    char w[16] = "";
    if (t->w) snprintf(w, sizeof(w), "/w%u", (unsigned)t->w);
    return snprintf(out, outsz, "#%u/f%d/%02X>%s/%uus/%d:%d%s@%.3f", (unsigned)t->n, t->f, t->tx, rx,
                    (unsigned)t->us, t->pos, t->len, w, (double)(t->ts - t->rdy) / 1000.0);
}

/* 直近 cnt 往復を古い順に、1行16往復で出す */
static void jpc_dump(const char* win, const char* reason, uint32_t cnt)
{
    if (cnt > s_trip_n) cnt = s_trip_n;
    if (cnt > JPC_T_RING) cnt = JPC_T_RING;
    uint32_t parts = cnt ? (cnt + JPC_T_PER_LINE - 1) / JPC_T_PER_LINE : 1;
    for (uint32_t p = 0; p < parts; p++) {
        char ln[JPC_T_PER_LINE * JPC_T_STR + 8];
        size_t o = 0;
        ln[0] = '\0';
        for (uint32_t i = p * JPC_T_PER_LINE; i < cnt && i < (p + 1) * JPC_T_PER_LINE; i++) {
            char one[JPC_T_STR];
            jpc_trip_str(one, sizeof(one), &s_trip[(s_trip_n - cnt + i) % JPC_T_RING]);
            o += (size_t)snprintf(ln + o, sizeof(ln) - o, " %s", one);
        }
        debug_log(JPC_TAG " t win=%s reason=%s f=%d part=%u/%u n=%u total=%u :%s\n", win, reason,
                  g_mx68k_frame_num, (unsigned)(p + 1), (unsigned)parts, (unsigned)cnt, (unsigned)s_trip_n, ln);
    }
}

static void jpc_event(int te)
{
    if (s_te_done[te]) return;
    s_te_done[te] = 1;
    jpc_dump("event", k_te_name[te], JPC_T_RING);
}

/* 1往復を記録する((a) の窓なら1行出す)。列の位置は往復を処理した後の値 */
static void jpc_note_trip(uint8_t tx, int rx, int rx_more, uint32_t us)
{
    jpc_trip* t = &s_trip[s_trip_n % JPC_T_RING];
    t->n = s_trip_n + 1;
    t->f = g_mx68k_frame_num;
    t->tx = tx;
    t->rx = (int16_t)rx;
    t->rx_more = (int16_t)rx_more;
    t->us = us;
    t->pos = (int16_t)s_pf_pos;
    t->len = (int16_t)s_pf_len;
    mx68k_jpu_cmd_stats cs;
    mx68k_joyportu_usb_get_cmd_stats(&cs);
    t->w = cs.gap_last_us;
    t->ts = cs.last_send_us;
    t->rdy = cs.ready_us;
    if (rx >= 0 && us >= 10000) s_c_rtt10++;
    s_trip_n++;
    if (s_t_left > 0) {
        char one[JPC_T_STR];
        s_t_left--;
        jpc_trip_str(one, sizeof(one), t);
        debug_log(JPC_TAG " t win=install i=%d %s\n", JPC_T_FIRST - s_t_left, one);
    }
}

static void jpc_note_wait(uint32_t us)
{
    s_c_wait_us += us;
    s_c_wait_n++;
    if (us > s_c_wait_max_us) s_c_wait_max_us = us;
}

/* 列の生16進。前回出した列と違うときだけ、15フレームに1行まで */
static void jpc_log_pf(void)
{
    if (s_pf_logged_len == s_pf_len && memcmp(s_pf_logged, s_pf, (size_t)s_pf_len) == 0) { s_pf_same++; return; }
    if (g_mx68k_frame_num < s_pf_next_f) { s_pf_sup++; return; }
    char hx[JPC_PF_MAX * 2 + 1];
    for (int i = 0; i < s_pf_len; i++) snprintf(hx + i * 2, 3, "%02X", s_pf[i]);
    debug_log(JPC_TAG " pf f=%d x3a_pf=%llu len=%d same=%llu sup=%llu hex=%s\n", g_mx68k_frame_num,
              (unsigned long long)s_c_x3a_pf, s_pf_len, (unsigned long long)s_pf_same,
              (unsigned long long)s_pf_sup, hx);
    memcpy(s_pf_logged, s_pf, (size_t)s_pf_len);
    s_pf_logged_len = s_pf_len;
    s_pf_next_f = g_mx68k_frame_num + JPC_PF_FRAMES;
}

static int jpp_cw_ok(int d) { return (d & 0x84) == 0x80; }
static uint8_t jpp_cw_encode(int cw) { return (uint8_t)(0x40 | ((cw & 0x78) >> 1) | (cw & 0x03)); }

static void jpp_note_val(int kind, uint8_t v)
{
    for (int i = 0; i < s_vals_n[kind]; i++) if (s_vals[kind][i] == v) return;
    if (s_vals_n[kind] < JPP_VALS_MAX) s_vals[kind][s_vals_n[kind]++] = v;
}

static void jpp_restore_table(void)
{
    if (MemReadTable[JPP_TABLE_IDX] == mx68k_joyportu_ppi_read && s_orig_read != NULL)
        MemReadTable[JPP_TABLE_IDX] = s_orig_read;
    if (MemWriteTable[JPP_TABLE_IDX] == mx68k_joyportu_ppi_write && s_orig_write != NULL)
        MemWriteTable[JPP_TABLE_IDX] = s_orig_write;
    s_installed = 0;
}

/* 故障停止(W7)。エミュレーションスレッド上で同期的に、この世代を無効にしてから切断を頼む(B-3) */
static void jpp_fault(const char* reason)
{
    uint32_t gen = mx68k_joyportu_usb_generation();
    atomic_store(&s_fault, 1);
    snprintf(s_fault_reason, sizeof(s_fault_reason), "%s", reason);
    s_fault_gen = gen; s_sync_gen = 0; /* M9 */
    jpp_restore_table();
    mx68k_joyportu_usb_request_teardown(reason);
    debug_log(JPP_TAG " fault f=%d reason=%s gen=%u tx_bytes=%llu acks=%llu table=restored\n",
              g_mx68k_frame_num, reason, (unsigned)gen,
              (unsigned long long)s_tx_bytes, (unsigned long long)s_acks);
    if (jpp_is_cmd()) {
        s_probe_open = 0;
        s_dev_cw_keep = -1;
        s_nr_hist_n = 0;                                      /* 歯止めの数えは、故障停止で始めからにする */
        jpc_event(TE_FAULT);
        jpc_drop();
    }
}

/* COMMAND: 送受信の失敗を故障停止にする。timeout_reason は応答が期限内に来なかったときの理由 */
static void jpc_fail(int rc, const char* timeout_reason)
{
    jpp_fault(rc == MX68K_JPU_TX_TIMEOUT   ? timeout_reason
            : rc == MX68K_JPU_TX_TXTIMEOUT ? "tx_timeout"
            : rc == MX68K_JPU_TX_OVERFLOW  ? "cmd_rx_overflow"
            : rc == MX68K_JPU_TX_NOTCONN   ? "notconn" : "ioerr");
}

/* 返事なしの記録(noresp 行と直近128往復)。失敗した往復は記録済み */
static void jpc_log_noresp(int no, uint8_t b, const char* reason)
{
    mx68k_jpu_cmd_stats cs;
    mx68k_joyportu_usb_get_cmd_stats(&cs);
    const jpc_trip* t = &s_trip[(s_trip_n - 1) % JPC_T_RING];
    int64_t prev = (s_trip_n >= 2) ? t->ts - s_trip[(s_trip_n - 2) % JPC_T_RING].ts : -1;
    debug_log(JPC_TAG " noresp #%d tx=%02X reason=%s f=%d at_ms=%.3f waited_us=%u since_prev_tx_us=%lld since_nr_tx_us=%lld"
              " since_nr_transfers=%lld pos=%d:%d transfers=%llu wake_late_us=%u wake_n=%u frame_gap_us=%lld frame_gap_frames=%d noresp=%llu\n",
              no, b, reason, g_mx68k_frame_num, (double)(t->ts - cs.ready_us) / 1000.0, (unsigned)t->us, (long long)prev,
              s_last_nr_us ? (long long)(t->ts - s_last_nr_us) : -1LL,
              s_last_nr_us ? (long long)(s_c_bsr18 - s_last_nr_tr) : -1LL, s_pf_pos, s_pf_len,
              (unsigned long long)(s_c_bsr18 - s_sync_tr), (unsigned)cs.wake_late_us, (unsigned)cs.wake_n,
              (long long)s_fr_gap_us, s_fr_gap_f, (unsigned long long)s_c_noresp);
    jpc_dump("event", "noresp", JPC_T_RING);
}

/* COMMAND: 応答の要る送信の失敗。返事が無い(100ms)だけなら、故障停止にせず通信層へ見分けを頼む(改訂5)。
 * それ以外(送信の失敗・切断・あふれ)と、60秒に5回目の返事なしは、これまでどおり故障停止 */
static void jpc_fail_req(int rc, uint8_t b, const char* timeout_reason)
{
    if (rc == MX68K_JPU_TX_TIMEOUT) {
        int64_t now = mx68k_joyportu_usb_now_us();
        s_c_noresp++;
        s_nr_hist[s_nr_hist_n % JPC_NR_LIMIT] = now;
        s_nr_hist_n++;
        if (s_nr_hist_n >= JPC_NR_LIMIT && now - s_nr_hist[s_nr_hist_n % JPC_NR_LIMIT] <= JPC_NR_WINDOW_US) { /* M37 */
            s_c_nr_repeat++;
            jpc_log_noresp(0, b, timeout_reason);
            jpp_fault("noresp_repeat");
            return;
        }
        int no = mx68k_joyportu_usb_cmd_probe();
        if (no > 0) {
            s_probe_open = 1;
            s_dev_cw_keep = s_dev_cw;
            jpc_log_noresp(no, b, timeout_reason);
            return;
        }
    }
    jpc_fail(rc, timeout_reason);
}

#if defined(MX68K_JOYPORTU_SELFTEST)
/* 試験用(製品ビルドには含まれない): 歯止めの数えを始めからにする(H-P が返事なしを続けて20回作るため) */
void jpu_ppi_selftest_reset_limit(void);
void jpu_ppi_selftest_reset_limit(void) { s_nr_hist_n = 0; }
#endif

/* 見分けの結末を見る(PPI アクセスのたび)。再開していれば何もしない(世代が変わったので jpp_link が同期する)。
 * 戻らずに終わっていれば故障停止にする */
static void jpc_check_probe(void)
{
    int st = mx68k_joyportu_usb_state();
    if (st == MX68K_JPU_ST_PROBING) return;
    s_probe_open = 0;
    if (st == MX68K_JPU_ST_READY) return;
    mx68k_jpu_cmd_stats cs;
    mx68k_joyportu_usb_get_cmd_stats(&cs);
    if (cs.probe_end == MX68K_JPU_PROBE_GAVE_UP)         jpp_fault("gave_up");
    else if (cs.probe_end == MX68K_JPU_PROBE_DISCONNECT) jpp_fault("ioerr");
}

/* COMMAND: 装置へ届いた送信を数える(NOTIFY と同じ計数。tx_bytes・vals は両モード共通) */
static void jpc_count_tx(int rc, uint8_t b, int kind)
{
    if (rc == MX68K_JPU_TX_NOTCONN || rc == MX68K_JPU_TX_TXTIMEOUT) return;
    s_tx_bytes++;
    if (kind >= 0) {
        s_tx_kind[kind]++;
        jpp_note_val(kind, b);
    }
    s_t_last_tx_us = mx68k_joyportu_usb_now_us();
}

/* COMMAND: 応答を待たない1バイト送信(A/B/C 書込み・CW・BSR n>4)。成功で 1、失敗で故障停止して 0 */
static int jpc_tx(uint8_t b, int kind)
{
    int64_t t0 = mx68k_joyportu_usb_now_us();
    int rc = mx68k_joyportu_usb_cmd_send(b, JPP_ACK_TIMEOUT_MS);
    jpc_count_tx(rc, b, kind);
    jpc_note_trip(b, rc == MX68K_JPU_TX_OK ? -1 : -2, 0, (uint32_t)(mx68k_joyportu_usb_now_us() - t0));
    if (rc == MX68K_JPU_TX_OK) {
        s_last_nr_us = s_trip[(s_trip_n - 1) % JPC_T_RING].ts;
        s_last_nr_tr = s_c_bsr18;
        return 1;
    }
    jpc_fail(rc, "tx_timeout");
    return 0;
}

/* 1バイト送信→ACK 待ち。成功で 1、失敗で故障停止して 0 */
static int jpp_tx(uint8_t b, int kind)
{
    if (jpp_is_cmd()) { s_last_rtt_us = 0; return jpc_tx(b, kind); }   /* P1221: COMMAND は ACK が来ない */
    uint32_t rtt = 0;
    int rc = mx68k_joyportu_usb_send_wait_ack(b, JPP_ACK_TIMEOUT_MS, &rtt);
    if (rc != MX68K_JPU_TX_NOTCONN && rc != MX68K_JPU_TX_TXTIMEOUT) {
        s_tx_bytes++;
        s_tx_kind[kind]++;
        jpp_note_val(kind, b);
        s_t_last_tx_us = mx68k_joyportu_usb_now_us();
    }
    s_last_rtt_us = rtt;
    if (rc == MX68K_JPU_TX_OK) {
        s_acks++;
        s_rtt_sum_us += rtt;
        if (rtt > s_rtt_max_us) s_rtt_max_us = rtt;
        return 1;
    }
    jpp_fault(rc == MX68K_JPU_TX_TIMEOUT   ? "ack_timeout"
            : rc == MX68K_JPU_TX_TXTIMEOUT ? "tx_timeout"
            : rc == MX68K_JPU_TX_NOTCONN   ? "notconn" : "ioerr");
    return 0;
}

/* ゲスト時間を cyc サイクル課金する(U-1(b): 既存の停止負債経路を新関数で流用) */
static void jpp_charge_cyc(long cyc, int is_read)
{
    if (cyc <= 0) return;
    m68000_charge_stall_cycles((uint64_t)cyc);
    s_wait_cyc_sum += (uint64_t)cyc;
    s_wait_n++;
    if (is_read) s_wait_n_r++; else s_wait_n_w++;
}

/* 100µs を課金する */
static void jpp_charge(int is_read)
{
    long cyc = lround(JPP_WAIT_US * mx68k_p972_clock_mhz()); /* M18 */
    jpp_charge_cyc(cyc, is_read);
}

/* COMMAND で装置へ送らないアクセスの課金(P1222)。x=0 なら課金の関数を呼ばず、数えるだけ */
static void jpc_charge_nosend(int is_read)
{
    if (s_x_us == 0) { s_wait_free_n++; return; }
    jpp_charge_cyc(lround((double)s_x_us * mx68k_p972_clock_mhz()), is_read);
}

/* MX68K_JOYPORTU_CHARGE_US を読む(P1222)。0〜100 の整数か alt。それ以外は既定に戻す。決めた値を1行出す */
static void jpc_charge_init(void)
{
    const char* v = getenv(JPC_ENV_CHARGE);
    const char* src = "env";
    s_x_us = JPC_CHARGE_DEF_US;
    s_x_alt = 0;
    s_x_alt_f0 = -1;
    if (v == NULL) src = "default";
    else if (strcmp(v, "alt") == 0) { s_x_alt = 1; s_x_us = JPC_CHARGE_MAX_US; }
    else {
        size_t n = strlen(v);
        if (n >= 1 && n <= 3 && strspn(v, "0123456789") == n && atoi(v) <= JPC_CHARGE_MAX_US) s_x_us = atoi(v);
        else src = "invalid";
    }
    debug_log("[P1222-JPU-SPOFF] charge f=%d x=%d alt=%d src=%s value=\"%.32s\"\n", g_mx68k_frame_num, s_x_us, s_x_alt,
              src, v ? v : "");
}

/* 初期同期 S6(READY 後の最初のラッパー呼出し、CPU 実行中のみ) */
static int jpp_initial_sync(uint32_t gen)
{
    char sent[64];
    size_t o = 0;
    sent[0] = '\0';
    if (s_dev_cw_gen != gen) { s_dev_cw = -1; s_dev_cw_gen = gen; }
    s_dev_cw_next = -1;
    s_bsr_last = -1;   /* D-1 */
    if (jpp_is_cmd()) { jpc_drop(); s_sync_tr = s_c_bsr18; }
    int cw = s_guest_cw;
    if (jpp_is_cmd()) {
        if (cw < 0 && s_dev_cw_keep >= 0) cw = s_dev_cw_keep; /* M41 */
        s_dev_cw_keep = -1;
    }
    if (cw >= 0 && jpp_cw_ok(cw)) {
        uint8_t e = jpp_cw_encode(cw);
        if (!jpp_tx(e, TK_CW)) return 0;
        s_dev_cw = cw;
        o += (size_t)snprintf(sent + o, sizeof(sent) - o, "cw:%02X/%uus", e, (unsigned)s_last_rtt_us);
    }
    uint8_t c = (uint8_t)(s_guest_pc >> 4);
    if (!jpp_tx(c, TK_C)) return 0;
    snprintf(sent + o, sizeof(sent) - o, "%sc:%02X/%uus", o ? "," : "", c, (unsigned)s_last_rtt_us);
    s_sync_gen = gen;
    s_last_ret_a = -1;
    s_last_ret_b = -1;
    s_syncs++;
    debug_log(JPP_TAG " sync f=%d gen=%u sent=%s guest_cw=%d guest_pc=%02X dev_cw=%d\n",
              g_mx68k_frame_num, (unsigned)gen, sent, s_guest_cw, s_guest_pc, s_dev_cw);
    return 1;
}

/* G6: 接続中か。do_sync=1 なら未同期の世代で初期同期を行う */
static int jpp_link(int do_sync)
{
    if (atomic_load(&s_fault)) return 0;
    if (mx68k_joyportu_usb_state() != MX68K_JPU_ST_READY) return 0;
    uint32_t gen = mx68k_joyportu_usb_generation();
    if (gen == s_fault_gen) return 0;
    if (gen == s_sync_gen) return 1; /* M4 */
    if (!do_sync) return 0;
    return jpp_initial_sync(gen);
}

/* 保留 CW の送出(RA2・RC2・W5)。失敗で 0 */
static int jpp_flush_cw(void)
{
    if (s_dev_cw_next < 0) return 1;
    int cw = s_dev_cw_next;
    s_dev_cw_next = -1;
    if (!jpp_tx(jpp_cw_encode(cw), TK_CW)) return 0;
    s_dev_cw = cw;
    return 1;
}

static void jpp_note_chg(uint32_t adr, uint8_t v)
{
    if ((adr & 7) == 1) {
        if (s_last_ret_a >= 0 && v != (uint8_t)s_last_ret_a) s_guest_chg_a++;
        s_last_ret_a = v;
    } else if ((adr & 7) == 3) {
        if (s_last_ret_b >= 0 && v != (uint8_t)s_last_ret_b) s_guest_chg_b++;
        s_last_ret_b = v;
    }
}

/* 接続中の PortA/B の値(RA3〜RA5)。装置側 CW で入出力を判定し、元関数は呼ばない */
static uint8_t jpp_portab(uint32_t adr, int count)
{
    int is_a = ((adr & 7) == 1);
    int mask = is_a ? 0x10 : 0x02;
    if (s_dev_cw >= 0 && (s_dev_cw & mask)) {
        uint8_t v;
        if (is_a) v = mx68k_joyportu_usb_cache_a(); /* M5 */
        else      v = mx68k_joyportu_usb_cache_b();
        if (count) {
            jpp_note_chg(adr, v);
            if (is_a) s_rd_a_dev++;
            else      s_rd_b_dev++; /* M20 */
        }
        return v;
    }
    if (count) {   /* P1212(U-2(a)): 計数だけ。戻り値は変えない */
        if (s_dev_cw < 0) { if (is_a) s_rd_a_nocw++; else s_rd_b_nocw++; }
        else              { if (is_a) s_rd_a_out++;  else s_rd_b_out++; }
    }
    return is_a ? s_guest_pa : s_guest_pb;
}

/* 接続中の PortC の値(RC3) */
static uint8_t jpp_portc(uint32_t adr)
{
    uint8_t core = s_orig_read(adr);
    if (s_dev_cw >= 0 && (s_dev_cw & 0x08))
        return (uint8_t)((mx68k_joyportu_usb_cache_c() & 0xF0) | (core & 0x0F));
    return core;
}

/* ---- COMMAND モードの読み書き(P1221)。呼ぶのは接続中・CPU 実行中だけ ---- */

/* PortA 読出し。装置が列を返しても返さなくても同じ分岐で返す */
static uint8_t jpc_read_a(uint32_t adr)
{
    /* 列から返す読出し(下の M21 の枝)だけは装置へ送らないので、課金を x にする(P1222) */
    if (s_dev_cw >= 0 && (s_dev_cw & 0x10) && s_pf_len > 0 && s_pf_pos < s_pf_len) jpc_charge_nosend(1);
    else jpp_charge(1); /* M42 */
    if (s_dev_cw < 0 || !(s_dev_cw & 0x10)) {                 /* 出力(または装置側 CW 未設定)なら写し */
        if (s_dev_cw < 0) s_rd_a_nocw++; else s_rd_a_out++;
        s_cmd_ret_a = s_guest_pa;
        return s_guest_pa;
    }
    /* 直前のアクセスが PortA でも BSR(番地7)でもなかった読出し=転送の外の読出しの目安(直前が無い -1 は数えない) */
    int other = (s_last_addr >= 0 && s_last_addr != 1 && s_last_addr != 7);
    if (other) s_c_rda_other++;
    if (s_pf_len > 0 && s_pf_pos < s_pf_len) { /* M21 */
        uint8_t v = s_pf[s_pf_pos++];
        s_c_pf_hit++;
        if (other) s_c_rda_other_pf++;
        jpp_note_chg(adr, v);
        s_rd_a_dev++;
        s_cmd_ret_a = v;
        return v;
    }
    if (s_pf_len > 0) { s_c_pf_exhaust++; s_pf_len = 0; s_pf_pos = 0; }

    uint8_t r = 0xFF;
    uint32_t us = 0;
    int64_t t0 = mx68k_joyportu_usb_now_us();
    int rc = mx68k_joyportu_usb_cmd_request(JPC_READ_A, &r, JPP_ACK_TIMEOUT_MS, &us);
    jpc_count_tx(rc, JPC_READ_A, -1);
    s_c_x3a++;
    s_c_x3a_run++;
    if (s_c_x3a_run > s_c_x3a_run_max) s_c_x3a_run_max = s_c_x3a_run;
    if (rc != MX68K_JPU_TX_OK) {
        jpc_note_wait(us);
        s_c_x3a_fail++;
        jpc_note_trip(JPC_READ_A, -2, 0, us);
        jpc_fail_req(rc, JPC_READ_A, "cmd_a_timeout");
        return s_orig_read(adr);
    }
    s_c_resp_bytes++;
    uint8_t v = r;
    int more = 0;
    if (r >= 1 && r <= JPC_PF_MAX) {                          /* 長さ前置: 続く r バイトが列 */
        int64_t rem = (int64_t)JPP_ACK_TIMEOUT_MS * 1000 - (mx68k_joyportu_usb_now_us() - t0);
        rc = mx68k_joyportu_usb_cmd_recv(s_pf, r, rem > 0 ? rem : 0, &more);
        us = (uint32_t)(mx68k_joyportu_usb_now_us() - t0);
        jpc_note_wait(us);
        s_c_resp_bytes += (uint64_t)more;
        if (rc != MX68K_JPU_TX_OK) {
            s_c_x3a_fail++;
            jpc_note_trip(JPC_READ_A, r, more, us);
            jpc_fail_req(rc, JPC_READ_A, "cmd_pf_short");
            return s_orig_read(adr);
        }
        s_pf_len = r;
        s_pf_pos = 1;
        v = s_pf[0];
        s_c_x3a_pf++;
        if (other) s_c_rda_other_pf++;
        if (s_c_pf_len_min == 0 || r < s_c_pf_len_min) s_c_pf_len_min = r;
        if (r > s_c_pf_len_max) s_c_pf_len_max = r;
    } else {
        jpc_note_wait(us);
        s_c_x3a_1b++;
        s_c_hist1b[r]++;
    }
    jpc_note_trip(JPC_READ_A, r, more, us);
    if (more) { jpc_log_pf(); jpc_event(TE_PF); }
    if (s_c_x3a_run == 4)   jpc_event(TE_RUN4);
    if (s_c_x3a_run == 64)  jpc_event(TE_RUN64);
    if (s_c_x3a_run == 512) jpc_event(TE_RUN512);
    jpp_note_chg(adr, v);
    s_rd_a_dev++;
    s_cmd_ret_a = v;
    return v;
}

/* PortB 読出し(列は使わない。応答はそのまま返す) */
static uint8_t jpc_read_b(uint32_t adr)
{
    jpp_charge(1);
    if (s_dev_cw < 0 || !(s_dev_cw & 0x02)) {
        if (s_dev_cw < 0) s_rd_b_nocw++; else s_rd_b_out++;
        s_cmd_ret_b = s_guest_pb;
        return s_guest_pb;
    }
    uint8_t r = 0xFF;
    uint32_t us = 0;
    int rc = mx68k_joyportu_usb_cmd_request(JPC_READ_B, &r, JPP_ACK_TIMEOUT_MS, &us);
    jpc_count_tx(rc, JPC_READ_B, -1);
    jpc_note_wait(us);
    s_c_x3b++;
    if (rc != MX68K_JPU_TX_OK) {
        jpc_note_trip(JPC_READ_B, -2, 0, us);
        jpc_fail_req(rc, JPC_READ_B, "cmd_b_timeout");
        return s_orig_read(adr);
    }
    s_c_resp_bytes++;
    jpc_note_trip(JPC_READ_B, r, 0, us);
    jpp_note_chg(adr, r);
    s_rd_b_dev++;
    s_cmd_ret_b = r;
    return r;
}

/* PortC 読出し。装置へは送らず Core の値を返す(0x3C は実機で未接触) */
static uint8_t jpc_read_c(uint32_t adr)
{
    jpp_charge(1);
    jpp_charge(1);                                            /* 参照実装は PortC だけ 100µs を2回足す(PPI.java:1212・1220) */
    s_c_rd_c++;
    if (s_dev_cw >= 0 && (s_dev_cw & 0x08)) s_c_rd_c_unsup++;
    return s_orig_read(adr);
}

/* CPU 実行外の読出し。装置へ送らず列も消費しない。PortA/B は直前にゲストへ返した値(無ければ FF) */
static uint8_t jpc_read_noncpu(uint32_t adr)
{
    switch (adr & 7) {
    case 1:  return (s_cmd_ret_a >= 0) ? (uint8_t)s_cmd_ret_a : 0xFF;
    case 3:  return (s_cmd_ret_b >= 0) ? (uint8_t)s_cmd_ret_b : 0xFF;
    default: return s_orig_read(adr);
    }
}

/* BSR(n>=4)の送信。n==4(d=08/09)だけ応答を1バイト受け、FF なら条件つきで列を捨てる。成功で 1 */
static int jpc_bsr(uint8_t d)
{
    uint8_t b = (uint8_t)(0x10 | (d & 0x0F));
    if (((d >> 1) & 7) != 4) return jpc_tx(b, TK_BSR); /* M22 */
    uint8_t r = 0;
    uint32_t us = 0;
    int rc = mx68k_joyportu_usb_cmd_request(b, &r, JPP_ACK_TIMEOUT_MS, &us);
    jpc_count_tx(rc, b, TK_BSR);
    jpc_note_wait(us);
    s_c_bsr4++;
    if (d & 1) s_c_bsr19++;
    else       { s_c_bsr18++; s_c_x3a_run = 0; }
    if (rc != MX68K_JPU_TX_OK) {
        s_c_bsr4_fail++;
        jpc_note_trip(b, -2, 0, us);
        jpc_fail_req(rc, b, "cmd_bsr_timeout");
        return 0;
    }
    s_c_resp_bytes++;
    int killed = 0;
    if (r == 0xFF) {
        s_c_bsr4_ff++;
        if (s_pf_len == 0)                 s_c_ff_nocache++;
        else if (s_last_addr == 7)         { s_c_kill7++;  killed = 1; } /* M23 */
        else if (s_pf_pos >= JPC_KILL_POS) { s_c_kill35++; killed = 1; } /* M24 */
        else                               s_c_ff_keep++;
        if (killed) { s_pf_len = 0; s_pf_pos = 0; }
    } else if (r == 0x00) s_c_bsr4_00++;
    else                  s_c_bsr4_other++;
    jpc_note_trip(b, r, 0, us);
    if (killed) jpc_event(TE_KILL);
    return 1;
}

static void jpp_periodic(void)
{
    if (jpp_is_cmd()) {
        if (g_mx68k_frame_num != s_fr_f) {                    /* 改訂5: MX 側が止まっていなかったかの目安 */
            int64_t t = mx68k_joyportu_usb_now_us();
            if (s_fr_f >= 0) { s_fr_gap_us = t - s_fr_t; s_fr_gap_f = g_mx68k_frame_num - s_fr_f; }
            s_fr_t = t;
            s_fr_f = g_mx68k_frame_num;
        }
        if (s_probe_open) jpc_check_probe();
    }
    if (s_installed && jpp_is_cmd() && g_mx68k_frame_num >= s_t_next_f) {   /* P1221: 生記録(c) */
        s_t_next_f = g_mx68k_frame_num + JPC_T_FRAMES;
        jpc_dump("periodic", "-", JPC_T_PER_LINE);
    }
    if (s_installed && g_mx68k_frame_num >= s_next_sum_f) {
        s_next_sum_f = g_mx68k_frame_num + JPP_SUM_FRAMES;
        mx68k_joyportu_ppi_summary("periodic");
    }
}

static uint8_t jpp_read_body(uint32_t adr)
{
    jpp_periodic();
    s_calls_r++;
    if (!(adr & 1)) return s_orig_read(adr);                 /* G4 */
    unsigned r = adr & 7;
    if (!m68000_in_execute()) {                               /* G5(D-4): 送らず待たず課金しない */
        s_noncpu_r++;
        if (r != 7 && jpp_link(0)) {
            if (jpp_is_cmd()) return jpc_read_noncpu(adr); /* M28 */
            if (r == 5) return jpp_portc(adr);
            return jpp_portab(adr, 0);
        }
        return s_orig_read(adr);
    }
    if (!jpp_link(1)) {                                       /* RA1・RC1 */
        uint8_t v = s_orig_read(adr);
        if (r == 1 || r == 3) {
            s_gc_fallback_r++; /* M17 */
        }
        return v;
    }
    if (r == 7) return s_orig_read(adr);                     /* RC4 */
    s_active_r++;
    if (jpp_is_cmd()) return (r == 1) ? jpc_read_a(adr) : (r == 3) ? jpc_read_b(adr) : jpc_read_c(adr);
    if (r == 5) {
        jpp_charge(1);                                        /* RC2: 課金→保留 CW の送出 */
        if (!jpp_flush_cw()) return s_orig_read(adr);
        return jpp_portc(adr);
    }
    if (!jpp_flush_cw()) return s_orig_read(adr);             /* RA2(PortA/B 読出しは課金しない) */
    return jpp_portab(adr, 1);
}

static void jpp_write_body(uint32_t adr, uint8_t d)
{
    jpp_periodic();
    s_calls_w++;
    s_orig_write(adr, d); /* M2 */
    if (!(adr & 1)) return;                                   /* G4 */ /* M16 */
    unsigned r = adr & 7;
    uint8_t prev_pc = s_guest_pc;
    int cw_accepted = 0;
    /* W2: 写しの更新(接続の有無にかかわらず毎回) */
    switch (r) {
    case 1: s_guest_pa = d; break;
    case 3: s_guest_pb = d; break;
    case 5:
        s_guest_pc = d;
        /* COMMAND(P1221)では上位ニブルが変わったときだけ消す(参照実装は PortC 書込みで消さない) */
        if (!jpp_is_cmd() || (prev_pc >> 4) != (d >> 4)) { /* M26 */
            s_bsr_last = -1; /* M12 */
        }
        break;
    default: /* 7 */
        if (d & 0x80) {
            if (jpp_cw_ok(d)) {
                s_guest_cw = d; /* M14 */
                s_bsr_last = -1; /* M12 */
                cw_accepted = 1;
            }
        } else {
            uint8_t mask = (uint8_t)(1u << ((d >> 1) & 7));
            if (d & 1) s_guest_pc |= mask;
            else       s_guest_pc &= (uint8_t)~mask;
        }
        break;
    }
    if (!m68000_in_execute()) { s_noncpu_w++; return; }       /* W3(D-4) */
    if (!jpp_link(1)) return;
    s_active_w++;
    switch (r) {
    case 1:
        jpp_charge(0);
        if (!jpp_flush_cw()) return;
        (void)jpp_tx((uint8_t)(0x80 | (d & 0x6F)), TK_A); /* M1 */
        break;
    case 3:
        jpp_charge(0);
        if (!jpp_flush_cw()) return;
        (void)jpp_tx((uint8_t)(0x90 | (d & 0x6F)), TK_B);
        break;
    case 5:
        jpp_charge(0);
        if (!jpp_flush_cw()) return;
        if ((prev_pc >> 4) == (d >> 4)) s_tx_c_samehi++;
        (void)jpp_tx((uint8_t)(d >> 4), TK_C);
        break;
    default: /* 7 */
        if (d & 0x80) {
            if (!cw_accepted) return;                         /* bit2=1(グループB モード1)は送らない */
            jpp_charge(0);
            if (jpp_is_cmd()) {                               /* P1221: 保留せず即時に送る */
                if (jpp_tx(jpp_cw_encode(d), TK_CW)) s_dev_cw = d;
                return;
            }
            if (d == s_dev_cw) s_dev_cw_next = -1;            /* 保留中に装置側と同じ値 → 取消し */
            else               s_dev_cw_next = d;             /* 保留(次の A/B/C アクセスで送る) */
        } else {
            unsigned n = (d >> 1) & 7;
            if (n < 4) return;                                /* PortC 下位(ADPCM)は送らない */
            /* 重複で送らない場合も課金する。COMMAND の重複だけは x にする(P1222) */
            if (jpp_is_cmd() && d == s_bsr_last) jpc_charge_nosend(0);
            else jpp_charge(0); /* M43 */
            if (d == s_bsr_last) { s_tx_bsr_dup++; return; }
            if (jpp_is_cmd()) { if (jpc_bsr(d)) s_bsr_last = d; return; }
            if (jpp_tx((uint8_t)(0x10 | (d & 0x0F)), TK_BSR)) s_bsr_last = d;
        }
        break;
    }
}

/* 直前番地の更新(P1221): CPU 実行中の奇数番地のアクセスすべての最後に、接続の有無・送信の有無によらず行う */
static void jpp_note_last_addr(uint32_t adr)
{
    if (!(adr & 1) || !m68000_in_execute()) return;
    s_last_addr = (int)(adr & 7); /* M25 */
}

uint8_t mx68k_joyportu_ppi_read(uint32_t adr)
{
    uint8_t v = jpp_read_body(adr);
    jpp_note_last_addr(adr);
    return v;
}

void mx68k_joyportu_ppi_write(uint32_t adr, uint8_t d)
{
    jpp_write_body(adr, d);
    jpp_note_last_addr(adr);
}

void mx68k_joyportu_ppi_install(const char* site, int enabled)
{
    if (s_ever) mx68k_joyportu_ppi_summary(site);             /* 前区間の要約 */
    int usb_en = mx68k_joyportu_usb_is_enabled();
    int slice = (mx68k_joyportu_usb_state() == MX68K_JPU_ST_SLICE);
    int effective = usb_en && !slice;
    const char* reason = effective ? "on" : slice ? "slice_active" : enabled ? "usb_off" : "off";

    if (MemReadTable[JPP_TABLE_IDX]  != mx68k_joyportu_ppi_read)  s_orig_read  = MemReadTable[JPP_TABLE_IDX];
    if (MemWriteTable[JPP_TABLE_IDX] != mx68k_joyportu_ppi_write) s_orig_write = MemWriteTable[JPP_TABLE_IDX];

    /* 故障停止は「次のハードリセットまで」。ON/OFF のどちらの install でも解く(OFF+⌘R の後に状態 5 が残らない) */
    atomic_store(&s_fault, 0);
    snprintf(s_fault_reason, sizeof(s_fault_reason), "-");

    const char* table;
    if (effective) {
        /* D-5'(a): 写し A/B/C=0、ゲスト CW は保持(初回だけ未知)。装置へは何も送らない(D-5) */
        s_guest_pa = 0; s_guest_pb = 0; s_guest_pc = 0;
        if (!s_ever) s_guest_cw = -1;
        s_bsr_last = -1;   /* D-1 */
        s_dev_cw_next = -1; /* M8 */
        if (jpp_is_cmd()) {                                   /* P1221: 列を捨て、生記録の窓を開き直す */
            jpc_charge_init();
            jpc_drop();
            s_dev_cw_keep = -1;
            s_c_x3a_run = 0;
            s_t_left = JPC_T_FIRST; /* M31 */
            s_t_next_f = g_mx68k_frame_num + JPC_T_FRAMES;
            s_pf_next_f = 0;
            memset(s_te_done, 0, sizeof(s_te_done));
            if (mx68k_joyportu_usb_state() != MX68K_JPU_ST_PROBING) s_probe_open = 0;   /* 前の接続の結末は持ち越さない */
        }
        MemReadTable[JPP_TABLE_IDX]  = mx68k_joyportu_ppi_read;
        MemWriteTable[JPP_TABLE_IDX] = mx68k_joyportu_ppi_write;
        s_installed = 1;
        s_ever = 1;
        s_next_sum_f = g_mx68k_frame_num + JPP_SUM_FRAMES;
        table = "pt";
    } else {
        int was = (MemReadTable[JPP_TABLE_IDX] == mx68k_joyportu_ppi_read ||
                   MemWriteTable[JPP_TABLE_IDX] == mx68k_joyportu_ppi_write);
        jpp_restore_table();
        table = was ? "restored" : "orig";
        if (!s_ever) return;                                  /* 一度も導入していなければログ0行 */
    }
    int slot_ok = effective
        ? (MemReadTable[JPP_TABLE_IDX] == mx68k_joyportu_ppi_read &&
           MemWriteTable[JPP_TABLE_IDX] == mx68k_joyportu_ppi_write)
        : (MemReadTable[JPP_TABLE_IDX] != mx68k_joyportu_ppi_read &&
           MemWriteTable[JPP_TABLE_IDX] != mx68k_joyportu_ppi_write);
    debug_log(JPP_TAG " install site=%s f=%d enabled=%d effective=%d reason=%s table=%s slot_ok=%d"
              " overshoot_fix=%d usb_state=%d gen=%u sync_gen=%u guest_cw=%d dev_cw=%d\n",
              site ? site : "(null)", g_mx68k_frame_num, enabled ? 1 : 0, effective, reason, table, slot_ok,
              mx68k_p808_overshoot_fix_value(), mx68k_joyportu_usb_state(),
              (unsigned)mx68k_joyportu_usb_generation(), (unsigned)s_sync_gen, s_guest_cw, s_dev_cw);
}

void mx68k_joyportu_ppi_on_state_loaded(void)
{
    if (!s_installed) return;
    if (!jpp_link(0)) return;
    /* PortC の写しを Core の値へ合わせ、ゲスト CW を未知にし、次の呼出しで PortC だけ送り直す(U-12(a))。
     * 装置側 CW は保持する(PortA/B 読出しはゲストが CW を書き直さなくても装置の値を返す、N-3) */
    s_guest_pc = s_orig_read(0xE9A005);
    s_guest_cw = -1;
    s_sync_gen = 0; /* M19 */
    if (jpp_is_cmd()) jpc_drop();
    debug_log(JPP_TAG " state_loaded f=%d guest_pc=%02X dev_cw=%d resync=1\n",
              g_mx68k_frame_num, s_guest_pc, s_dev_cw);
}

int mx68k_joyportu_ppi_fault(void) { return atomic_load(&s_fault); }

int mx68k_joyportu_ppi_cmd_linked(void) { return s_installed && jpp_is_cmd() && jpp_link(0); }

void mx68k_joyportu_ppi_charge_snap(mx68k_jpu_charge_snap* out)
{
    out->acc = s_wait_n + s_wait_free_n - s_c_rd_c;
    out->wait_cyc = s_wait_cyc_sum;
    out->wait_free_n = s_wait_free_n;
    out->transfers = s_c_bsr18;
    out->x_us = s_x_us;
}

void mx68k_joyportu_ppi_charge_alt_tick(void)
{
    if (!s_x_alt) return;
    if (s_x_alt_f0 < 0) s_x_alt_f0 = g_mx68k_frame_num;
    s_x_us = (((g_mx68k_frame_num - s_x_alt_f0) / JPC_ALT_FRAMES) & 1) ? 0 : JPC_CHARGE_MAX_US;
}

static void jpp_vals_str(char* out, size_t outsz)
{
    size_t o = 0;
    out[0] = '\0';
    for (int k = 0; k < TK_N; k++) {
        o += (size_t)snprintf(out + o, outsz - o, "%s%s:", k ? ";" : "", k_tk_name[k]);
        if (s_vals_n[k] == 0) o += (size_t)snprintf(out + o, outsz - o, "-");
        for (int i = 0; i < s_vals_n[k] && o + 4 < outsz; i++)
            o += (size_t)snprintf(out + o, outsz - o, "%s%02X", i ? "," : "", s_vals[k][i]);
        if (o >= outsz) break;
    }
}

/* COMMAND の要約行(P1221_plan.md §自己反証可能性)。S_D/S_A 等の判定名は出さず、生の hist1b だけを出す。
 * 分母: x3a = x3a_1b + x3a_pf + x3a_fail / bsr4 = bsr4_00 + bsr4_ff + bsr4_other + bsr4_fail /
 *       bsr4_ff = kill7 + kill35 + ff_nocache + ff_keep / rda_other_prev の分母 = x3a + pf_hit /
 *       gap_hist(待つ前の経過 50µs未満,200µs未満,1ms未満,1ms以上)の合計 = 直前が応答の無い送信だった送信の数、
 *       その分母 = send_nr(改訂4)。
 * 改訂5: noresp = late + lost + reopen_ok + gave_up +(見分け中・終了や切断で終わった分)。gave_up には歯止めの分を含む */
static void jpc_summary(const char* site)
{
    mx68k_jpu_usb_stats us;
    mx68k_jpu_cmd_stats cs;
    mx68k_joyportu_usb_get_stats(&us);
    mx68k_joyportu_usb_get_cmd_stats(&cs);
    char hist[32 * 24 + 16];
    size_t o = 0;
    int kinds = 0;
    hist[0] = '\0';
    for (int i = 0; i < 256; i++) {
        if (!s_c_hist1b[i]) continue;
        if (++kinds > 24) continue;                           /* 出すのは値の小さい順に24種まで(種類数は別に出す) */
        o += (size_t)snprintf(hist + o, sizeof(hist) - o, "%s%02X:%llu", o ? "," : "", i,
                              (unsigned long long)s_c_hist1b[i]);
    }
    debug_log(JPC_TAG " sum site=%s f=%d x3a=%llu x3a_1b=%llu x3a_pf=%llu x3a_fail=%llu pf_hit=%llu pf_exhaust=%llu"
              " pf_len_min=%d pf_len_max=%d x3a_run_max=%d hist1b_kinds=%d hist1b=%s x3b=%llu"
              " bsr4=%llu bsr18=%llu bsr19=%llu bsr4_00=%llu bsr4_ff=%llu bsr4_other=%llu bsr4_fail=%llu bsr_dup=%llu"
              " kill7=%llu kill35=%llu ff_nocache=%llu ff_keep=%llu rda_other_prev=%llu rda_other_prev_pf=%llu"
              " rd_c_unsup=%llu stray=%llu overflow=%llu ring_now=%u resp_bytes=%llu rx_total=%llu"
              " host_wait_us=%llu wait_n=%llu host_wait_max_us=%u trips=%u pf_same=%llu pf_sup=%llu"
              " noresp=%llu late=%llu lost=%llu reopen_ok=%llu gave_up=%llu probe_ms=%llu rtt10ms=%llu"
              " send_nr=%llu gap_wait_n=%llu gap_wait_us=%llu gap_wait_max_us=%u gap_hist=%llu,%llu,%llu,%llu"
              " wait_free_n=%llu charge_x_us=%d"
              " pos=%d len=%d last_addr=%d dev_cw=%d fault=%d fault_reason=%s\n",
              site ? site : "(null)", g_mx68k_frame_num,
              (unsigned long long)s_c_x3a, (unsigned long long)s_c_x3a_1b, (unsigned long long)s_c_x3a_pf,
              (unsigned long long)s_c_x3a_fail, (unsigned long long)s_c_pf_hit, (unsigned long long)s_c_pf_exhaust,
              s_c_pf_len_min, s_c_pf_len_max, s_c_x3a_run_max, kinds, hist[0] ? hist : "-",
              (unsigned long long)s_c_x3b, (unsigned long long)s_c_bsr4, (unsigned long long)s_c_bsr18,
              (unsigned long long)s_c_bsr19, (unsigned long long)s_c_bsr4_00, (unsigned long long)s_c_bsr4_ff,
              (unsigned long long)s_c_bsr4_other, (unsigned long long)s_c_bsr4_fail, (unsigned long long)s_tx_bsr_dup,
              (unsigned long long)s_c_kill7, (unsigned long long)s_c_kill35, (unsigned long long)s_c_ff_nocache,
              (unsigned long long)s_c_ff_keep, (unsigned long long)s_c_rda_other, (unsigned long long)s_c_rda_other_pf,
              (unsigned long long)s_c_rd_c_unsup, (unsigned long long)cs.stray, (unsigned long long)cs.overflow,
              (unsigned)cs.ring_now, (unsigned long long)s_c_resp_bytes, (unsigned long long)us.rx_total,
              (unsigned long long)s_c_wait_us, (unsigned long long)s_c_wait_n, (unsigned)s_c_wait_max_us,
              (unsigned)s_trip_n, (unsigned long long)s_pf_same, (unsigned long long)s_pf_sup,
              (unsigned long long)s_c_noresp, (unsigned long long)cs.late, (unsigned long long)cs.lost,
              (unsigned long long)cs.reopen_ok, (unsigned long long)(cs.gave_up + s_c_nr_repeat),
              (unsigned long long)(cs.probe_us / 1000), (unsigned long long)s_c_rtt10,
              (unsigned long long)cs.send_nr, (unsigned long long)cs.gap_wait_n, (unsigned long long)cs.gap_wait_us,
              (unsigned)cs.gap_wait_max_us, (unsigned long long)cs.gap_hist[0], (unsigned long long)cs.gap_hist[1],
              (unsigned long long)cs.gap_hist[2], (unsigned long long)cs.gap_hist[3],
              (unsigned long long)s_wait_free_n, s_x_us,
              s_pf_pos, s_pf_len, s_last_addr, s_dev_cw, atomic_load(&s_fault), s_fault_reason);
}

void mx68k_joyportu_ppi_summary(const char* site)
{
    if (!s_ever) return;
    mx68k_jpu_usb_stats us;
    mx68k_joyportu_usb_get_stats(&us);
    uint64_t debt_add = 0, rel_rem = 0, path[5] = { 0 }, sup_nz = 0, debt_now = 0;
    m68000_jpu_charge_stats(&debt_add, &rel_rem, path, &sup_nz, &debt_now);
    int64_t now = mx68k_joyportu_usb_now_us();
    long long since_tx = s_t_last_tx_us ? (long long)((now - s_t_last_tx_us) / 1000) : -1;
    long long since_rx = us.t_last_rx_us ? (long long)((now - us.t_last_rx_us) / 1000) : -1;
    char vals[TK_N * (JPP_VALS_MAX * 3 + 8) + 8];
    jpp_vals_str(vals, sizeof(vals));
    debug_log(JPP_TAG " sum site=%s f=%d calls_r=%llu calls_w=%llu active_r=%llu active_w=%llu"
              " noncpu_r=%llu noncpu_w=%llu gc_fallback_r=%llu"
              " tx_bytes=%llu tx_a=%llu tx_b=%llu tx_c=%llu tx_bsr=%llu tx_cw=%llu tx_c_samehi=%llu tx_bsr_dup=%llu"
              " vals=%s acks=%llu unsolicited_acks=%llu unknown_rx=%llu notify_a=%llu notify_b=%llu notify_c=%llu"
              " rtt_max_us=%llu rtt_sum_us=%llu t_last_tx_us=%lld t_last_rx_us=%lld"
              " wait_cyc_sum=%llu wait_n=%llu wait_n_r=%llu wait_n_w=%llu"
              " jpu_debt_add=%llu jpu_rel_rem=%llu jpu_path_rel=%llu jpu_path_deb=%llu jpu_path_add=%llu"
              " jpu_path_irq=%llu jpu_path_ets=%llu jpu_sup_nz=%llu debt_now=%llu overshoot_fix=%d"
              " gen=%u sync_gen=%u syncs=%llu fault=%d fault_reason=%s guest_chg_a=%llu guest_chg_b=%llu"
              " rx_total=%llu rx_a=%llu rx_b=%llu rx_c=%llu rx_ack=%llu rx_mode=%llu rx_echo=%llu rx_version=%llu"
              " usb_state=%d dev=%s v=%s"
              " rd_a_dev=%llu rd_b_dev=%llu rd_a_nocw=%llu rd_b_nocw=%llu rd_a_out=%llu rd_b_out=%llu dev_cw=%d\n",
              site ? site : "(null)", g_mx68k_frame_num,
              (unsigned long long)s_calls_r, (unsigned long long)s_calls_w,
              (unsigned long long)s_active_r, (unsigned long long)s_active_w,
              (unsigned long long)s_noncpu_r, (unsigned long long)s_noncpu_w,
              (unsigned long long)s_gc_fallback_r,
              (unsigned long long)s_tx_bytes, (unsigned long long)s_tx_kind[TK_A],
              (unsigned long long)s_tx_kind[TK_B], (unsigned long long)s_tx_kind[TK_C],
              (unsigned long long)s_tx_kind[TK_BSR], (unsigned long long)s_tx_kind[TK_CW],
              (unsigned long long)s_tx_c_samehi, (unsigned long long)s_tx_bsr_dup,
              vals, (unsigned long long)s_acks, (unsigned long long)us.unsolicited_acks,
              (unsigned long long)us.rx_unknown, (unsigned long long)us.rx_a,
              (unsigned long long)us.rx_b, (unsigned long long)us.rx_c,
              (unsigned long long)s_rtt_max_us, (unsigned long long)s_rtt_sum_us, since_tx, since_rx,
              (unsigned long long)s_wait_cyc_sum, (unsigned long long)s_wait_n,
              (unsigned long long)s_wait_n_r, (unsigned long long)s_wait_n_w,
              (unsigned long long)debt_add, (unsigned long long)rel_rem,
              (unsigned long long)path[0], (unsigned long long)path[1], (unsigned long long)path[2],
              (unsigned long long)path[3], (unsigned long long)path[4], (unsigned long long)sup_nz,
              (unsigned long long)debt_now, mx68k_p808_overshoot_fix_value(),
              (unsigned)us.gen, (unsigned)s_sync_gen, (unsigned long long)s_syncs,
              atomic_load(&s_fault), s_fault_reason,
              (unsigned long long)s_guest_chg_a, (unsigned long long)s_guest_chg_b,
              (unsigned long long)us.rx_total, (unsigned long long)us.rx_a, (unsigned long long)us.rx_b,
              (unsigned long long)us.rx_c, (unsigned long long)us.rx_ack, (unsigned long long)us.rx_mode,
              (unsigned long long)us.rx_echo, (unsigned long long)us.rx_version,
              us.state, us.dev, us.vhex,
              (unsigned long long)s_rd_a_dev, (unsigned long long)s_rd_b_dev,
              (unsigned long long)s_rd_a_nocw, (unsigned long long)s_rd_b_nocw,
              (unsigned long long)s_rd_a_out, (unsigned long long)s_rd_b_out, s_dev_cw);
    if (jpp_is_cmd()) jpc_summary(site);
}
