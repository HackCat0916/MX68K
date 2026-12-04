#include "status.h"

/* Bridge 側の宣言: StatBar_SetFDD/ParamFDD はプラットフォーム用スタブである。
   fdd.c がこれらを呼ぶ。定義は Core/px68k/x68k/status.h ではなくここにある。 */
void StatBar_SetFDD(int32_t drive, const char* filename);
void StatBar_ParamFDD(int32_t drive, int32_t state, int32_t emask, int32_t blink);

/* P160: FDD アクセス(リード/シーク)動作インジケータ。Core fdd.c は、あるドライブが
 * 能動的に選択されたドライブであるとき(ドライブ選択 $E94007 への書き込み時の
 * FDD_SetAccess)、state==2 で StatBar_ParamFDD を呼ぶ。ドライブごとにそうした
 * 最後のイベントのフレームを記録し、mx68k_fdd_accessing() は短い減衰窓の間
 * 「アクセス中」を報告する。これにより操作ごとの短いパルスもステータスバーで見える。 */
extern int g_mx68k_frame_num;   /* フレームカウンタ(EmulatorBridge.c で定義) */
/* P684: FDD 2 台 → 4 台。Core fdd.c は元から drive 0-3 の範囲チェックを持ち
 * (fdd.c:91,113,133,149 の `drive>3`)、ドライブ 2/3 に対しても
 * StatBar_ParamFDD() を呼んでいる。本配列が 2 要素だった間、その呼び出しは
 * 下の `drive > 1` ガードで捨てられていた。 */
static int s_fdd_present[4]     = { 0, 0, 0, 0 };
static int s_fdd_last_access[4] = { -100000, -100000, -100000, -100000 };
static int s_fdd_selected       = 0;   /* P181: 最後に能動的に選択されたドライブ (fdd.Access) */

void StatBar_SetFDD(int32_t drive, const char* filename)
{
    (void)drive;
    (void)filename;
}

void StatBar_ParamFDD(int32_t drive, int32_t state, int32_t emask, int32_t blink)
{
    (void)emask;
    (void)blink;
    if (drive < 0 || drive > 3) return;   /* P684: 2 台 → 4 台 */
    s_fdd_present[drive] = (state != 0);
    if (state == 2) s_fdd_selected = drive;   /* P181: 選択ドライブを追跡する。単なる選択だけでは点灯させない */
}

/* P181: DMAC ch0 (FDD 専用) が実際に転送中 = 実際のディスク Read/Write のときに
 * DMA_Exec(0) の呼び出し箇所から呼ばれる。現在選択中のドライブのランプを点灯させる。 */
void mx68k_fdd_note_rw(void);
void mx68k_fdd_note_rw(void)
{
    s_fdd_last_access[s_fdd_selected] = g_mx68k_frame_num;
}

int mx68k_fdd_accessing(int drive);
int mx68k_fdd_accessing(int drive)
{
    if (drive < 0 || drive > 3) return 0;   /* P684: 2 台 → 4 台 */
    if (!s_fdd_present[drive]) return 0;
    /* P1109(D-130): 12→90フレーム(約1.5秒)へ拡大、P1097のmx68k_floppyu_status_active()
     * と同一設計。EmulatorEngine(1Hz=約56-60フレーム周期)・DebuggerView/
     * DisassemblyMonitorView(0.5秒=約28-30フレーム周期)いずれのポーリング周期より
     * 十分大きい窓にすることで、dir a:等の短時間READバーストが次回ポーリングまでに
     * 取りこぼされないようにする。非消費型(値を変更しない)なので複数の読み手が同時に
     * 読んでも互いに干渉しない */
    return (g_mx68k_frame_num - s_fdd_last_access[drive]) < 90;
}

/* P443 (D-7): メディア有無のアクセサ。Core fdd.c は FDD_EjectFD() から(ゲスト起点の
 * イジェクトも含めて)StatBar_ParamFDD(drive, 0, ...) を呼ぶため、s_fdd_present[] は
 * 既に実際のメディア状態を追跡している。mx68k_get_status() がこれを Swift 層へ渡せる
 * ようここで公開し、Swift 層は自身の fdd0Path/fdd1Path をこれと突き合わせる。
 * 情報源は FDD_IsReady() ではなく s_fdd_present[] である: FDD_IsReady() は挿入直後の
 * SetDelay 猶予窓の間 false を返すため、1 Hz のステータスポーリングがそれを拾うと
 * 挿入したばかりのパスを誤ってクリアしかねない。 */
int mx68k_fdd_media_present(int drive);
int mx68k_fdd_media_present(int drive)
{
    if (drive < 0 || drive > 3) return 0;   /* P684: 2 台 → 4 台 */
    return s_fdd_present[drive];
}

/* P201: HD BUSY アクセスインジケータ。Core sasi.c は SASI バスが動作中のとき
 * StatBar_HDD((SASI_Phase)?2:0) を呼ぶ (busy=2 / idle=0)。status.c の空スタブは
 * ビルドから除外している (pbxproj の Compile Sources) ため、この定義が有効になる。
 * 最後の busy パルスのフレームを記録し、mx68k_hdd_accessing() は短い減衰窓
 * (FDD ランプと同じ約 12 フレーム)の間「busy」を報告する。これにより短いパルスも
 * ステータスバーで見える。 */
static int s_hdd_last_access = -100000;

void StatBar_HDD(int32_t sw)
{
    if (sw != 0) s_hdd_last_access = g_mx68k_frame_num;   /* busy パルス */
}

int mx68k_hdd_accessing(void);
int mx68k_hdd_accessing(void)
{
    return (g_mx68k_frame_num - s_hdd_last_access) < 12;   /* 約 200 ms で減衰 */
}

/* ====================================================================
 *  P1160: 仮想FDDアクセス音(シーク音)。m68000_bridge.c の p509_fdc_write_note が
 *  Seek のパラメータ完了を検出して mx68k_fdd_sound_note_seek を呼び(エミュレーション
 *  スレッド)、AudioEngine の audioCallback が MT-32/SC-55 の直後に
 *  mx68k_fdd_sound_render_mix で飽和加算する(CoreAudio I/O スレッド)。両者の受け渡しは
 *  単調増加の atomic シーケンス番号のみ。render_mix はロック・確保・ログを一切しない。
 * ==================================================================== */
#include <stdatomic.h>
#include "fdd_seek_click_pcm.h"
#include "fdd_motor_pcm.h"
#include "fdd_recal_click_pcm.h"

int mx68k_floppyu_status_assigned(int drive);   /* Bridge/floppyu_fdc_passthrough_probe.c */

#define FDD_SND_VOICES      2
#define FDD_SND_GAIN_Q15    39322   /* 1.2 */
#define FDD_SND_MIN_GAP_MS  15

static _Atomic uint32_t s_seek_pulses      = 0;   /* エミュレーションスレッドが書く */
static _Atomic uint32_t s_seek_excluded    = 0;
static _Atomic uint32_t s_seek_us_mismatch = 0;
static _Atomic uint32_t s_seek_trigger_seq = 0;   /* エミュレーション → オーディオ */
static _Atomic int      s_fdd_sound_enabled = 0;  /* メインスレッドが書く */
static _Atomic uint32_t s_seek_played      = 0;   /* オーディオスレッドが書く */
static _Atomic uint32_t s_seek_dropped     = 0;

/* 以下はオーディオスレッド専用(非 atomic) */
static uint32_t s_consumed_seq = 0;
static int      s_voice_active[FDD_SND_VOICES];
static uint32_t s_voice_pos_q16[FDD_SND_VOICES];
static int      s_voice_last_started = 0;
static uint32_t s_frames_since_last_start = 0x7FFFFFFFu;

void mx68k_fdd_sound_note_seek(int drv, int us);
void mx68k_fdd_sound_note_seek(int drv, int us)
{
    if (drv != us) atomic_fetch_add_explicit(&s_seek_us_mismatch, 1u, memory_order_relaxed);
    int unit = drv;
    /* -1(非選択)は Core も FDD_IsReady(-1) が偽で Seek を適用しない */
    if (unit < 0 || unit > 3 || !s_fdd_present[unit] || mx68k_floppyu_status_assigned(unit)) {
        atomic_fetch_add_explicit(&s_seek_excluded, 1u, memory_order_relaxed);
        return;
    }
    atomic_fetch_add_explicit(&s_seek_pulses, 1u, memory_order_relaxed);
    atomic_fetch_add_explicit(&s_seek_trigger_seq, 1u, memory_order_release);
}

/* --------------------------------------------------------------------
 *  P1178: Recalibrate音。シーク音のボイスプールとは独立した専用1ボイス。
 *  段数に関わらず常に k_fdd_recal_click 全体を再生する。新しいトリガは再生中でも頭から上書き。
 * -------------------------------------------------------------------- */
static _Atomic uint32_t s_recal_pulses      = 0;   /* エミュレーションスレッドが書く */
static _Atomic uint32_t s_recal_excluded    = 0;
static _Atomic uint32_t s_recal_trigger_seq = 0;   /* エミュレーション → オーディオ */
static _Atomic uint32_t s_recal_played      = 0;   /* オーディオスレッドが書く */

/* 以下はオーディオスレッド専用(非 atomic) */
static uint32_t s_recal_consumed_seq = 0;
static int      s_recal_voice_active = 0;
static uint32_t s_recal_voice_pos_q16 = 0;

void mx68k_fdd_sound_note_recal(int drv);
void mx68k_fdd_sound_note_recal(int drv)
{
    int unit = drv;
    if (unit < 0 || unit > 3 || !s_fdd_present[unit] || mx68k_floppyu_status_assigned(unit)) {
        atomic_fetch_add_explicit(&s_recal_excluded, 1u, memory_order_relaxed);
        return;
    }
    atomic_fetch_add_explicit(&s_recal_pulses, 1u, memory_order_relaxed);
    atomic_fetch_add_explicit(&s_recal_trigger_seq, 1u, memory_order_release);
}

static void fdd_recal_render(int16_t* stereo_buf, int32_t frames, int32_t out_rate)
{
    uint32_t seq = atomic_load_explicit(&s_recal_trigger_seq, memory_order_acquire);
    if (seq != s_recal_consumed_seq) {
        s_recal_voice_active  = 1;
        s_recal_voice_pos_q16 = 0;
        s_recal_consumed_seq  = seq;
        atomic_fetch_add_explicit(&s_recal_played, 1u, memory_order_relaxed);
    }
    if (!s_recal_voice_active) return;

    uint32_t step_q16 = (uint32_t)(((uint64_t)FDD_RECAL_CLICK_RATE << 16) / (uint64_t)out_rate);
    uint32_t pos = s_recal_voice_pos_q16;
    for (int32_t f = 0; f < frames; f++) {
        uint32_t idx = pos >> 16;
        if (idx >= FDD_RECAL_CLICK_LEN) { s_recal_voice_active = 0; break; }
        int32_t a = k_fdd_recal_click[idx];
        int32_t b = (idx + 1 < FDD_RECAL_CLICK_LEN) ? k_fdd_recal_click[idx + 1] : 0;
        int32_t s = a + (int32_t)(((int64_t)(b - a) * (int64_t)(pos & 0xFFFFu)) >> 16);
        s = (s * FDD_SND_GAIN_Q15) >> 15;
        int32_t l = (int32_t)stereo_buf[2 * f]     + s;
        int32_t r = (int32_t)stereo_buf[2 * f + 1] + s;
        if (l > 32767) l = 32767; else if (l < -32768) l = -32768;
        if (r > 32767) r = 32767; else if (r < -32768) r = -32768;
        stereo_buf[2 * f]     = (int16_t)l;
        stereo_buf[2 * f + 1] = (int16_t)r;
        pos += step_q16;
    }
    s_recal_voice_pos_q16 = pos;
}

/* --------------------------------------------------------------------
 *  P1161: モーター音。ゲストの $E94007 bit7(ドライブセレクト有効 = モーターON)に連動する。
 *  OFF はゲストが決める。往復の吸収に OFF を FDD_MOTOR_OFF_HOLD_MS 保留してから
 *  FDD_MOTOR_FADE_OUT_MS でフェードアウトする(ポップ防止のみ)。フレームが
 *  FDD_MOTOR_STALL_MS 進まなければ(一時停止・デバッガ停止・電源OFF)OFF 扱い。
 *  受け渡しは atomic の要求値・シーケンス番号・ハートビートのみ。
 * -------------------------------------------------------------------- */
#define FDD_MOTOR_GAIN_Q15      39322   /* 1.2(シーク音と同値) */
#define FDD_MOTOR_OFF_HOLD_MS   100     /* 暫定 */
#define FDD_MOTOR_FADE_OUT_MS   30      /* 暫定(実機は「スッと止まる」) */
#define FDD_MOTOR_FADE_IN_MS    5       /* 暫定 */
#define FDD_MOTOR_STALL_MS      150     /* 暫定 */
#define FDD_MOTOR_HIST_N        5       /* [0, 1-5, 6-30, 31-90, >90] フレーム */

enum { FDD_MOTOR_SILENT = 0, FDD_MOTOR_PLAYING = 1, FDD_MOTOR_FADING = 2 };

/* エミュレーションスレッドが書く */
static _Atomic uint32_t s_motor_wr        = 0;
static _Atomic uint32_t s_motor_on_edges  = 0;
static _Atomic uint32_t s_motor_off_edges = 0;
static _Atomic uint32_t s_motor_excluded  = 0;
static _Atomic int      s_motor_req       = 0;
static _Atomic uint32_t s_motor_on_seq    = 0;
static _Atomic uint32_t s_motor_gap[FDD_MOTOR_HIST_N];
static _Atomic uint32_t s_motor_onlen[FDD_MOTOR_HIST_N];
static _Atomic uint32_t s_emu_heartbeat   = 0;
/* エミュレーションスレッド専用(非 atomic) */
static int s_motor_req_prev       = 0;
static int s_motor_last_on_frame  = 0;
static int s_motor_last_off_frame = 0;
static int s_motor_has_off        = 0;   /* gap の起点となる OFF がまだ無い間は記録しない */
/* オーディオスレッドが書く */
static _Atomic uint32_t s_motor_starts   = 0;
static _Atomic uint32_t s_motor_resumes  = 0;
static _Atomic uint32_t s_motor_fadeouts = 0;
static _Atomic uint32_t s_motor_stalls   = 0;
/* オーディオスレッド専用(非 atomic) */
static int      s_motor_state          = FDD_MOTOR_SILENT;
static uint32_t s_motor_pos_q16        = 0;
static int32_t  s_motor_gain_q15       = 0;
static uint32_t s_motor_hold_frames    = 0;
static uint32_t s_motor_seen_seq       = 0;
static uint32_t s_motor_seen_heartbeat = 0;
static uint32_t s_motor_stall_frames   = 0;

static int fdd_motor_hist_bucket(int d)
{
    if (d <= 0)  return 0;
    if (d <= 5)  return 1;
    if (d <= 30) return 2;
    if (d <= 90) return 3;
    return 4;
}

void mx68k_fdd_sound_note_drvsel(int drv);
void mx68k_fdd_sound_note_drvsel(int drv)
{
    atomic_fetch_add_explicit(&s_motor_wr, 1u, memory_order_relaxed);
    int on = 0;
    if (drv >= 0 && drv <= 3) {
        if (s_fdd_present[drv] && !mx68k_floppyu_status_assigned(drv)) {
            on = 1;
        } else {
            atomic_fetch_add_explicit(&s_motor_excluded, 1u, memory_order_relaxed);
        }
    }
    int now = g_mx68k_frame_num;
    if (on && !s_motor_req_prev) {
        atomic_fetch_add_explicit(&s_motor_on_edges, 1u, memory_order_relaxed);
        if (s_motor_has_off) {
            atomic_fetch_add_explicit(&s_motor_gap[fdd_motor_hist_bucket(now - s_motor_last_off_frame)],
                                      1u, memory_order_relaxed);
        }
        s_motor_last_on_frame = now;
        atomic_fetch_add_explicit(&s_motor_on_seq, 1u, memory_order_release);
    } else if (!on && s_motor_req_prev) {
        atomic_fetch_add_explicit(&s_motor_off_edges, 1u, memory_order_relaxed);
        atomic_fetch_add_explicit(&s_motor_onlen[fdd_motor_hist_bucket(now - s_motor_last_on_frame)],
                                  1u, memory_order_relaxed);
        s_motor_last_off_frame = now;
        s_motor_has_off = 1;
    }
    s_motor_req_prev = on;
    atomic_store_explicit(&s_motor_req, on, memory_order_release);
}

void mx68k_fdd_sound_frame_tick(void);
void mx68k_fdd_sound_frame_tick(void)
{
    atomic_fetch_add_explicit(&s_emu_heartbeat, 1u, memory_order_relaxed);
}

void mx68k_fdd_sound_motor_reset(void);
void mx68k_fdd_sound_motor_reset(void)
{
    atomic_store_explicit(&s_motor_req, 0, memory_order_release);
    s_motor_req_prev = 0;
    s_motor_has_off  = 0;   /* リセットを跨いだ gap は記録しない */
}

/* オーディオスレッドから呼ぶ。ロック・確保・ログは一切しない。 */
static void fdd_motor_render(int16_t* stereo_buf, int32_t frames, int32_t out_rate)
{
    uint32_t hb = atomic_load_explicit(&s_emu_heartbeat, memory_order_relaxed);
    if (hb != s_motor_seen_heartbeat) {
        s_motor_seen_heartbeat = hb;
        s_motor_stall_frames = 0;
    } else if (s_motor_stall_frames < 0x7FFFFFFFu - (uint32_t)frames) {
        s_motor_stall_frames += (uint32_t)frames;
    }
    int stall = s_motor_stall_frames >= (uint32_t)out_rate * FDD_MOTOR_STALL_MS / 1000u;

    uint32_t seq = atomic_load_explicit(&s_motor_on_seq, memory_order_acquire);
    int req = atomic_load_explicit(&s_motor_req, memory_order_acquire);
    /* コールバックの間に ON→OFF が両方起きても取りこぼさないよう、seq の変化も ON とみなす */
    int want_on = (req || seq != s_motor_seen_seq) && !stall;
    s_motor_seen_seq = seq;

    if (want_on) {
        s_motor_hold_frames = 0;
        if (s_motor_state == FDD_MOTOR_SILENT) {
            s_motor_pos_q16  = 0;
            s_motor_gain_q15 = 32767;
            s_motor_state    = FDD_MOTOR_PLAYING;
            atomic_fetch_add_explicit(&s_motor_starts, 1u, memory_order_relaxed);
        } else if (s_motor_state == FDD_MOTOR_FADING) {
            s_motor_state = FDD_MOTOR_PLAYING;   /* 位置はそのまま、ゲインをフェードインで戻す */
            atomic_fetch_add_explicit(&s_motor_resumes, 1u, memory_order_relaxed);
        }
    } else if (s_motor_state == FDD_MOTOR_PLAYING) {
        if (stall) {
            s_motor_state = FDD_MOTOR_FADING;
            atomic_fetch_add_explicit(&s_motor_stalls, 1u, memory_order_relaxed);
        } else {
            if (s_motor_hold_frames < 0x7FFFFFFFu - (uint32_t)frames) {
                s_motor_hold_frames += (uint32_t)frames;
            }
            if (s_motor_hold_frames >= (uint32_t)out_rate * FDD_MOTOR_OFF_HOLD_MS / 1000u) {
                s_motor_state = FDD_MOTOR_FADING;
            }
        }
    }
    if (s_motor_state == FDD_MOTOR_SILENT) return;

    uint32_t in_len  = (uint32_t)out_rate * FDD_MOTOR_FADE_IN_MS / 1000u;
    uint32_t out_len = (uint32_t)out_rate * FDD_MOTOR_FADE_OUT_MS / 1000u;
    int32_t in_step  = (int32_t)(32767u / (in_len  ? in_len  : 1u));
    int32_t out_step = (int32_t)(32767u / (out_len ? out_len : 1u));
    if (in_step  < 1) in_step  = 1;
    if (out_step < 1) out_step = 1;
    uint32_t step_q16 = (uint32_t)(((uint64_t)FDD_MOTOR_RATE << 16) / (uint64_t)out_rate);
    uint32_t pos  = s_motor_pos_q16;
    int32_t  gain = s_motor_gain_q15;

    for (int32_t f = 0; f < frames; f++) {
        if (s_motor_state == FDD_MOTOR_FADING) {
            gain -= out_step;
            if (gain <= 0) {
                gain = 0;
                s_motor_state = FDD_MOTOR_SILENT;
                atomic_fetch_add_explicit(&s_motor_fadeouts, 1u, memory_order_relaxed);
                break;
            }
        } else if (gain < 32767) {
            gain += in_step;
            if (gain > 32767) gain = 32767;
        }
        uint32_t idx = pos >> 16;
        if (idx >= FDD_MOTOR_LEN) {
            pos -= (uint32_t)FDD_MOTOR_LOOP_LEN << 16;
            idx = pos >> 16;
        }
        uint32_t nidx = idx + 1;
        if (nidx >= FDD_MOTOR_LEN) nidx = FDD_MOTOR_LOOP_START;   /* 継ぎ目の補間もループ先頭へ */
        int32_t a = k_fdd_motor[idx];
        int32_t b = k_fdd_motor[nidx];
        int32_t s = a + (int32_t)(((int64_t)(b - a) * (int64_t)(pos & 0xFFFFu)) >> 16);
        s = (s * gain) >> 15;
        s = (s * FDD_MOTOR_GAIN_Q15) >> 15;
        int32_t l = (int32_t)stereo_buf[2 * f]     + s;
        int32_t r = (int32_t)stereo_buf[2 * f + 1] + s;
        if (l > 32767) l = 32767; else if (l < -32768) l = -32768;
        if (r > 32767) r = 32767; else if (r < -32768) r = -32768;
        stereo_buf[2 * f]     = (int16_t)l;
        stereo_buf[2 * f + 1] = (int16_t)r;
        pos += step_q16;
    }
    s_motor_pos_q16  = pos;
    s_motor_gain_q15 = gain;
}

void mx68k_fdd_sound_set_enabled(int on)
{
    atomic_store_explicit(&s_fdd_sound_enabled, on ? 1 : 0, memory_order_relaxed);
}

void mx68k_fdd_sound_render_mix(int16_t* stereo_buf, int32_t frames, int32_t out_rate)
{
    uint32_t seq = atomic_load_explicit(&s_seek_trigger_seq, memory_order_acquire);
    if (!atomic_load_explicit(&s_fdd_sound_enabled, memory_order_relaxed)) {
        /* 有効化した瞬間に過去の分がまとめて鳴らないよう、無効中も消費しておく */
        s_consumed_seq = seq;
        for (int v = 0; v < FDD_SND_VOICES; v++) s_voice_active[v] = 0;
        /* P1178: Recalibrate音も同様に消費して止める */
        s_recal_consumed_seq = atomic_load_explicit(&s_recal_trigger_seq, memory_order_acquire);
        s_recal_voice_active = 0;
        /* P1161: モーター音も同様に無音へ戻し、過去の ON を消費しておく */
        s_motor_state          = FDD_MOTOR_SILENT;
        s_motor_gain_q15       = 0;
        s_motor_hold_frames    = 0;
        s_motor_seen_seq       = atomic_load_explicit(&s_motor_on_seq, memory_order_acquire);
        s_motor_seen_heartbeat = atomic_load_explicit(&s_emu_heartbeat, memory_order_relaxed);
        s_motor_stall_frames   = 0;
        return;
    }
    if (stereo_buf == NULL || frames <= 0 || out_rate <= 0) return;

    if (seq != s_consumed_seq) {
        uint32_t pending = seq - s_consumed_seq;
        uint32_t started = 0;
        uint32_t min_gap = (uint32_t)out_rate * FDD_SND_MIN_GAP_MS / 1000u;
        if (s_frames_since_last_start >= min_gap) {
            int vi = -1;
            for (int v = 0; v < FDD_SND_VOICES; v++) {
                if (!s_voice_active[v]) { vi = v; break; }
            }
            if (vi < 0) vi = (s_voice_last_started + 1) % FDD_SND_VOICES;   /* 古い方 */
            s_voice_active[vi] = 1;
            s_voice_pos_q16[vi] = 0;
            s_voice_last_started = vi;
            s_frames_since_last_start = 0;
            started = 1;
            atomic_fetch_add_explicit(&s_seek_played, 1u, memory_order_relaxed);
        }
        if (pending > started) {
            atomic_fetch_add_explicit(&s_seek_dropped, pending - started, memory_order_relaxed);
        }
        s_consumed_seq = seq;
    }

    uint32_t step_q16 = (uint32_t)(((uint64_t)FDD_SEEK_CLICK_RATE << 16) / (uint64_t)out_rate);
    for (int v = 0; v < FDD_SND_VOICES; v++) {
        if (!s_voice_active[v]) continue;
        uint32_t pos = s_voice_pos_q16[v];
        for (int32_t f = 0; f < frames; f++) {
            uint32_t idx = pos >> 16;
            if (idx >= FDD_SEEK_CLICK_LEN) { s_voice_active[v] = 0; break; }
            int32_t a = k_fdd_seek_click[idx];
            int32_t b = (idx + 1 < FDD_SEEK_CLICK_LEN) ? k_fdd_seek_click[idx + 1] : 0;
            int32_t s = a + (int32_t)(((int64_t)(b - a) * (int64_t)(pos & 0xFFFFu)) >> 16);
            s = (s * FDD_SND_GAIN_Q15) >> 15;
            int32_t l = (int32_t)stereo_buf[2 * f]     + s;
            int32_t r = (int32_t)stereo_buf[2 * f + 1] + s;
            if (l > 32767) l = 32767; else if (l < -32768) l = -32768;
            if (r > 32767) r = 32767; else if (r < -32768) r = -32768;
            stereo_buf[2 * f]     = (int16_t)l;
            stereo_buf[2 * f + 1] = (int16_t)r;
            pos += step_q16;
        }
        s_voice_pos_q16[v] = pos;
    }

    if (s_frames_since_last_start < 0x7FFFFFFFu - (uint32_t)frames) {
        s_frames_since_last_start += (uint32_t)frames;
    } else {
        s_frames_since_last_start = 0x7FFFFFFFu;
    }

    fdd_recal_render(stereo_buf, frames, out_rate);
    fdd_motor_render(stereo_buf, frames, out_rate);
}

void mx68k_fdd_sound_get_stats(uint32_t* pulses, uint32_t* excluded, uint32_t* played,
                               uint32_t* dropped, uint32_t* us_mismatch, int32_t* enabled)
{
    if (pulses)      *pulses      = atomic_load_explicit(&s_seek_pulses, memory_order_relaxed);
    if (excluded)    *excluded    = atomic_load_explicit(&s_seek_excluded, memory_order_relaxed);
    if (played)      *played      = atomic_load_explicit(&s_seek_played, memory_order_relaxed);
    if (dropped)     *dropped     = atomic_load_explicit(&s_seek_dropped, memory_order_relaxed);
    if (us_mismatch) *us_mismatch = atomic_load_explicit(&s_seek_us_mismatch, memory_order_relaxed);
    if (enabled)     *enabled     = atomic_load_explicit(&s_fdd_sound_enabled, memory_order_relaxed);
}

void mx68k_fdd_motor_get_stats(uint32_t* wr, uint32_t* on_edges, uint32_t* off_edges,
                               uint32_t* excluded, int32_t* req, uint32_t* gap5, uint32_t* onlen5,
                               uint32_t* starts, uint32_t* resumes, uint32_t* fadeouts,
                               uint32_t* stalls)
{
    if (wr)        *wr        = atomic_load_explicit(&s_motor_wr, memory_order_relaxed);
    if (on_edges)  *on_edges  = atomic_load_explicit(&s_motor_on_edges, memory_order_relaxed);
    if (off_edges) *off_edges = atomic_load_explicit(&s_motor_off_edges, memory_order_relaxed);
    if (excluded)  *excluded  = atomic_load_explicit(&s_motor_excluded, memory_order_relaxed);
    if (req)       *req       = atomic_load_explicit(&s_motor_req, memory_order_relaxed);
    for (int i = 0; i < FDD_MOTOR_HIST_N; i++) {
        if (gap5)   gap5[i]   = atomic_load_explicit(&s_motor_gap[i], memory_order_relaxed);
        if (onlen5) onlen5[i] = atomic_load_explicit(&s_motor_onlen[i], memory_order_relaxed);
    }
    if (starts)    *starts    = atomic_load_explicit(&s_motor_starts, memory_order_relaxed);
    if (resumes)   *resumes   = atomic_load_explicit(&s_motor_resumes, memory_order_relaxed);
    if (fadeouts)  *fadeouts  = atomic_load_explicit(&s_motor_fadeouts, memory_order_relaxed);
    if (stalls)    *stalls    = atomic_load_explicit(&s_motor_stalls, memory_order_relaxed);
}
