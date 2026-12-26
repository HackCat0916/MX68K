/* ===========================================================================
 *  P1210: じょいぽーとU君 NOTIFY 本体の通信層(1ポート)[P1210-JPU-USB]
 * ---------------------------------------------------------------------------
 *  接続手順(.mx68k_cycles/P1210_plan.md「装置状態前提表」(1)):
 *   S0 走査 / S1 開設(TIOCEXCL+HUPCL、DTR/RTS を一度下げて上げる)/ S2 'v'(0x76)→7バイト /
 *   S3 モード 0x31 → エコー 0x31(同じ転送で来る現在値 A,B,C は破棄せず分類器へ)/
 *   S4 受信開始 / S5 READY。以後このスレッドが受信を1バイトずつ分類する。
 *  P1221(COMMAND、.mx68k_cycles/P1221_plan.md): 版を確かめて(NEW だけ)S3 を 0x37 → エコー 0x37 に替え、
 *   以後の受信は分類せず輪状バッファへ積む(送信側が応答として順に取り出す)。
 *  P1221 改訂5(COMMAND、.mx68k_cycles/P1221_plan_rev5.md): 返事が100ms無いとき、接続を切らずにこのスレッドが
 *   見分ける(jpub_probe)。1 遅れを聞く → 2 19・3A で生きているかを見る → 3a 閉じずに再開 / 3b 閉じてつなぎ直す。
 *   S8 切断: 装置へはバイトを送らず、DTR/RTS を下げて閉じる。
 *  P1223(モードの選択、.mx68k_cycles/P1223_plan.md): モードは設定か環境変数で決め、替わったら閉じて開き直す。
 *   最後に送ったモードと違うモードで開くときは、閉じてから5秒空ける(通信スレッドの最初で待つ)。
 *  走査・開設・閉鎖・1バイト送信・分類器は Bridge/joyportu_slice.c(P1196、実機で確かめた形)の
 *  複製(名前だけ変えた)。スライス自体は変えない(U-3(a))。
 *  実装は MX 独自(参照したのは装置とやり取りするバイト列の並びだけ)。
 * =========================================================================== */

#include "joyportu_usb.h"

#include <stdlib.h>
#include <string.h>

extern void debug_log(const char* fmt, ...);          /* Bridge/EmulatorBridge.c で定義 */

#if defined(X68K_IOS)
/* ===========================================================================
 *  iOS: スタブ(IOKit・USB シリアルは使わない。ログも出さない。常に「未接続」)
 * =========================================================================== */
void     mx68k_joyportu_usb_init(int config_enabled) { (void)config_enabled; }
void     mx68k_joyportu_usb_set_config_mode(int mode) { (void)mode; }
void     mx68k_joyportu_usb_shutdown(void) {}
void     mx68k_joyportu_usb_request_teardown(const char* reason) { (void)reason; }
int      mx68k_joyportu_usb_is_enabled(void) { return 0; }
int      mx68k_joyportu_usb_state(void) { return MX68K_JPU_ST_OFF; }
uint32_t mx68k_joyportu_usb_generation(void) { return 0; }
int      mx68k_joyportu_usb_send_wait_ack(uint8_t b, int timeout_ms, uint32_t* rtt_us)
{
    (void)b; (void)timeout_ms;
    if (rtt_us) *rtt_us = 0;
    return MX68K_JPU_TX_NOTCONN;
}
int      mx68k_joyportu_usb_mode(void) { return MX68K_JPU_MODE_NOTIFY; }
int      mx68k_joyportu_usb_cmd_send(uint8_t b, int timeout_ms)
{
    (void)b; (void)timeout_ms;
    return MX68K_JPU_TX_NOTCONN;
}
int      mx68k_joyportu_usb_cmd_request(uint8_t b, uint8_t* resp, int timeout_ms, uint32_t* rtt_us)
{
    (void)b; (void)timeout_ms;
    if (resp) *resp = 0xFF;
    if (rtt_us) *rtt_us = 0;
    return MX68K_JPU_TX_NOTCONN;
}
int      mx68k_joyportu_usb_cmd_recv(uint8_t* buf, int n, int64_t timeout_us, int* got)
{
    (void)buf; (void)n; (void)timeout_us;
    if (got) *got = 0;
    return MX68K_JPU_TX_NOTCONN;
}
int      mx68k_joyportu_usb_cmd_probe(void) { return 0; }
void     mx68k_joyportu_usb_get_cmd_stats(mx68k_jpu_cmd_stats* out) { if (out) memset(out, 0, sizeof(*out)); }
uint8_t  mx68k_joyportu_usb_cache_a(void) { return 0xFF; }
uint8_t  mx68k_joyportu_usb_cache_b(void) { return 0xFF; }
uint8_t  mx68k_joyportu_usb_cache_c(void) { return 0x00; }
void     mx68k_joyportu_usb_get_stats(mx68k_jpu_usb_stats* out) { if (out) memset(out, 0, sizeof(*out)); }
int64_t  mx68k_joyportu_usb_now_us(void) { return 0; }
int32_t  mx68k_joyportu_usb_device_present(void) { return -2; }

#else  /* macOS */

#include <errno.h>
#include <fcntl.h>
#include <poll.h>
#include <pthread.h>
#include <stdatomic.h>
#include <stdio.h>
#include <sys/ioctl.h>
#include <termios.h>
#include <time.h>
#include <unistd.h>

#include <CoreFoundation/CoreFoundation.h>
#include <IOKit/IOKitLib.h>
#include <IOKit/serial/IOSerialKeys.h>

#define JPUB_TAG            "[P1210-JPU-USB]"
#define JPUB_ENV_USB        "MX68K_JOYPORTU_USB"
#define JPUB_ENV_SLICE      "MX68K_JOYPORTU_SLICE"
#define JPUB_ENV_MODE       "MX68K_JOYPORTU_MODE"
#define JPUB_CMD_TAG        "[P1221-JPU-CMD]"     /* COMMAND のとき(と不正な MODE の警告)だけ出す */

/* ---- 記号表(P1210_plan.md) ---- */
#define JPUB_VID            0x04D8
#define JPUB_PID            0xE6B3
#define JPUB_DESC_PREFIX    "8255 emulator"
#define JPUB_CMD_VERSION    0x76     /* 'v' */
#define JPUB_V_REPLY_LEN    7        /* "v2.40\r\n"(実機 J-1) */
#define JPUB_CMD_NOTIFY     0x31
#define JPUB_CMD_COMMAND    0x37     /* COMMAND(NEW)。FW v2 以上だけに送る */
#define JPUB_CMD_GAP_US     1000     /* 応答の無い送信が戻ってから次の送信までの最短。設計値で一次資料なし。約30µs で
                                      * 続けると装置が応答しなくなり、200µs・1ms・5ms では各 0/1500 だった(借用1台) */
#define JPUB_MODE_GAP_MS    5000     /* 閉じてから、最後に送ったモードと違うモードで開くまでの最短(P1223)。一次資料なし、
                                      * 実測だけ(COMMAND→NOTIFY は約5秒空けた3回が挿し直し無しで通った、借用1台) */
#define JPUB_RING_SIZE      256      /* COMMAND の受信の輪状バッファ(1回の応答は最大 1+127 バイト) */
#define JPUB_ACK            0x3F
#define JPUB_HS_TIMEOUT_MS  500      /* 'v' 応答・エコー待ち(JPU_HS_TIMEOUT_MS) */
#define JPUB_SCAN_RETRY_MS  500
#define JPUB_SCAN_TOTAL_MS  5000
#define JPUB_POLL_SLICE_MS  50       /* 中断要求を確認する間隔 */
#define JPUB_BAUD           B115200
#define JPUB_PATH_MAX       256
#define JPUB_PROD_MAX       128
#define JPUB_MAX_CAND       4
#define JPUB_BURST_MAX      16

/* 返事なしの見分け(P1221_plan_rev5.md 記号表。いずれも設計値) */
#define JPUB_PROBE_LATE_US    1000000   /* 段1: 返事の無かった送信からこの時間まで聞く */
#define JPUB_PROBE_QUIET_US   50000     /* 届いた後、これだけ静かになれば次へ */
#define JPUB_PROBE_REPLY_US   500000    /* 段2: 19・3A の返事を待つ上限 */
#define JPUB_REOPEN_N         7
static const int k_reopen_s[JPUB_REOPEN_N] = { 5, 15, 30, 60, 90, 120, 180 };   /* 段3b: 閉じた時からの秒数 */
#define JPUB_LATE_MAX         512
#define JPUB_WAKE_MAX         32

/* I/O の戻り値(負値) */
enum {
    JPUB_IO_TIMEOUT = -2,
    JPUB_IO_HUP     = -3,
    JPUB_IO_EIO     = -4,
    JPUB_IO_EOF     = -5,
    JPUB_IO_ABORT   = -6,
};

/* 分類 */
enum { JK_A = 0, JK_B, JK_C, JK_ACK, JK_MODE, JK_UNK };

/* ---- 状態 ---- */
static _Atomic int      s_state      = MX68K_JPU_ST_OFF;
static _Atomic uint32_t s_gen        = 0;
static _Atomic int      s_enabled    = 0;
static _Atomic int      s_teardown   = 0;          /* 切断要求 */
static _Atomic int      s_hold_td    = 0;          /* selftest: teardown の処理を止める */
static _Atomic int      s_running    = 0;          /* 接続スレッドが動いている */
static _Atomic int      s_joinable   = 0;
static _Atomic int      s_slice_logged = 0;
static pthread_t        s_thread;
static char             s_td_reason[32] = "-";    /* s_info_mu の下で読み書き */

static pthread_mutex_t  s_fd_mu  = PTHREAD_MUTEX_INITIALIZER;
static int              s_fd     = -1;             /* s_fd_mu の下で読み書き(送信側が使う) */

/* ACK 待ち(述語の更新と signal は同じ mutex 下、付録A 改訂2 M-1) */
static pthread_mutex_t  s_ack_mu = PTHREAD_MUTEX_INITIALIZER;
static pthread_cond_t   s_ack_cv = PTHREAD_COND_INITIALIZER;
static uint64_t         s_ack_seq = 0;
static int              s_pending = 0;
static int              s_disconnected = 1;

/* COMMAND の受信(P1221)。s_ack_mu の下で読み書きし、s_ack_cv で知らせる */
static _Atomic int      s_mode = MX68K_JPU_MODE_NOTIFY;   /* 接続スレッドを起こす前に決める */
static _Atomic int      s_config_mode = MX68K_JPU_MODE_NOTIFY;   /* 設定の値(P1223)。使うのは次の init */
static _Atomic int      s_last_sent_mode = -1;            /* 最後に装置へ送ったモード(-1=まだ送っていない) */
static _Atomic int64_t  s_closed_us = 0;                  /* 最後に閉じた時刻(0=一度も閉じていない) */
static uint8_t          s_ring[JPUB_RING_SIZE];
static int              s_ring_head = 0, s_ring_n = 0;
static int              s_ring_ovf = 0;                   /* この接続であふれた */
static uint64_t         s_cmd_stray = 0, s_cmd_overflow = 0;
/* 最後の応答なし送信が戻った時刻(0=直前の送信は応答つき、または接続直後)。
 * 接続スレッドが READY で消し、エミュレーションスレッドが読み書きする */
static _Atomic int64_t  s_nr_last_us = 0;
static uint64_t         s_send_nr = 0, s_gap_wait_n = 0, s_gap_wait_us = 0, s_gap_hist[4];   /* s_ack_mu の下 */
static uint32_t         s_gap_wait_max_us = 0, s_gap_last_us = 0;                            /* 同上 */

/* 返事なしの見分け(改訂5)。_Atomic でないものは s_ack_mu の下 */
static _Atomic int      s_probe_req = 0;          /* 見分けを頼まれている(エミュレーション側が立て、通信スレッドが下ろす) */
static int              s_probe_rx = 0;           /* 1 の間、届いたバイトは輪でなく s_late へ */
static int              s_probe_n = 0;
static int64_t          s_probe_t0 = 0;           /* 返事の無かった送信の時刻 */
static struct { int64_t t; uint8_t v; } s_late[JPUB_LATE_MAX];
static int              s_late_n = 0;
static _Atomic int      s_reopen_wait = 0;        /* 段3b の待ちの間だけ 1(このときだけ ⌘R の合図を受ける) */
static _Atomic int      s_retry_now = 0;          /* ⌘R の合図 */
static _Atomic int      s_probe_end = MX68K_JPU_PROBE_NONE;
static int64_t          s_last_send_us = 0, s_ready_us = 0;
static struct { int64_t t; uint32_t late; } s_wake[JPUB_WAKE_MAX];
static uint32_t         s_wake_n = 0;
static uint64_t         s_pv_late = 0, s_pv_lost = 0, s_pv_reopen = 0, s_pv_gave_up = 0, s_pv_us = 0;

static _Atomic uint8_t  s_cache_a = 0xFF;
static _Atomic uint8_t  s_cache_b = 0xFF;
static _Atomic uint8_t  s_cache_c = 0x00;

static _Atomic uint64_t s_rx_total, s_rx_a, s_rx_b, s_rx_c, s_rx_ack, s_rx_mode, s_rx_unk,
                        s_rx_ver, s_rx_echo, s_unsol;
static _Atomic int64_t  s_t_last_rx = 0;

static pthread_mutex_t  s_info_mu = PTHREAD_MUTEX_INITIALIZER;
static char             s_dev[JPUB_PATH_MAX];
static char             s_vhex[32];
#if defined(MX68K_JOYPORTU_SELFTEST)
static char             s_test_path[JPUB_PATH_MAX];    /* pthread_create 前に書き、スレッド内で読むだけ */
static _Atomic int      s_test_hupcl = -1;
#define JPUB_TEST_TX_MAX 65536
static pthread_mutex_t  s_test_tx_mu = PTHREAD_MUTEX_INITIALIZER;
static jpu_usb_selftest_tx s_test_tx[JPUB_TEST_TX_MAX];
static int              s_test_tx_n = 0;
static _Atomic int64_t  s_test_drop_until = 0;
static _Atomic int      s_test_reopen_div = 1;
static _Atomic int      s_test_resume_delay_ms = 0;
static _Atomic int      s_test_mode_gap_ms = JPUB_MODE_GAP_MS;
#endif
#if defined(MX68K_JPU_AUTOREPRO)
/* P1222: 自動の比べ(擬似装置)の接続先。走査の代わりに使うパス。未設定なら NULL */
static const char* jpub_autorepro_dev(void)
{
    const char* v = getenv("MX68K_JPU_AUTOREPRO_DEV");
    return (v != NULL && v[0] != '\0') ? v : NULL;
}
#endif

static int64_t jpub_now_us(void)
{
    struct timespec ts;
    clock_gettime(CLOCK_MONOTONIC, &ts);
    return (int64_t)ts.tv_sec * 1000000 + ts.tv_nsec / 1000;
}

int64_t mx68k_joyportu_usb_now_us(void) { return jpub_now_us(); }

static int jpub_aborted(void)
{
    if (atomic_load(&s_hold_td)) return 0;
    return atomic_load(&s_teardown) != 0;
}

static int jpub_match_vidpid(int vid, int pid) { return vid == JPUB_VID && pid == JPUB_PID; }

/* 候補数から結論: 0=not_found / 1=ok / 2=multiple */
static int jpub_pick(int ncand) { return ncand <= 0 ? 0 : (ncand == 1 ? 1 : 2); }

/* 製品文字列の照合: 取得できなければ照合せず続行(1)、取得できて前方一致しなければ 0 */
static int jpub_desc_ok(const char* product)
{
    if (product == NULL || product[0] == '\0') return 1;
    return strncmp(product, JPUB_DESC_PREFIX, strlen(JPUB_DESC_PREFIX)) == 0;
}

static const char* jpub_reason(int io)
{
    switch (io) {
    case JPUB_IO_TIMEOUT: return "timeout";
    case JPUB_IO_HUP:     return "hup";
    case JPUB_IO_EIO:     return "eio";
    case JPUB_IO_EOF:     return "eof";
    case JPUB_IO_ABORT:   return "aborted";
    default:              return "unknown";
    }
}

/* 通知の分類(記号表、X1): ACK・モード値・A=(b&0x90)==0x80 / B=(b&0x90)==0x90 / C=b<=0x0F / 未知 */
static int jpub_kind(uint8_t b)
{
    if (b == JPUB_ACK) return JK_ACK;
    if (b == JPUB_CMD_NOTIFY) return JK_MODE;
    if ((b & 0x90) == 0x80) return JK_A;
    if ((b & 0x90) == 0x90) return JK_B;
    if (b <= 0x0F) return JK_C;
    return JK_UNK;
}

/* 受信1バイトの処理(受信スレッド)。未知バイトは数えて無視し、以後の受信を続ける(D-7(a)) */
static void jpub_classify(uint8_t b)
{
    atomic_fetch_add(&s_rx_total, 1);
    atomic_store(&s_t_last_rx, jpub_now_us());
    switch (jpub_kind(b)) {
    case JK_A:
        atomic_store_explicit(&s_cache_a, (uint8_t)(0x90 | b), memory_order_release);
        atomic_fetch_add(&s_rx_a, 1);
        break;
    case JK_B:
        atomic_store_explicit(&s_cache_b, b, memory_order_release);
        atomic_fetch_add(&s_rx_b, 1);
        break;
    case JK_C:
        atomic_store_explicit(&s_cache_c, (uint8_t)(b << 4), memory_order_release);
        atomic_fetch_add(&s_rx_c, 1);
        break;
    case JK_ACK:
        atomic_fetch_add(&s_rx_ack, 1);
        pthread_mutex_lock(&s_ack_mu); /* M7a */
        if (s_pending) s_ack_seq++;
        else           atomic_fetch_add(&s_unsol, 1);
        pthread_cond_broadcast(&s_ack_cv);
        pthread_mutex_unlock(&s_ack_mu); /* M7b */
        break;
    case JK_MODE:
        atomic_fetch_add(&s_rx_mode, 1);
        break;
    default:
        atomic_fetch_add(&s_rx_unk, 1); /* M13 */
        break;
    }
}

/* COMMAND: 受信したバイトを分類せずに積む(受信スレッド)。あふれた分は捨てて数え、次の要求を失敗させる */
static void jpub_ring_push(const uint8_t* p, int n)
{
    if (n <= 0) return;
#if defined(MX68K_JOYPORTU_SELFTEST)
    if (jpub_now_us() < atomic_load(&s_test_drop_until)) return;
#endif
    atomic_fetch_add(&s_rx_total, (uint64_t)n);
    atomic_store(&s_t_last_rx, jpub_now_us());
    pthread_mutex_lock(&s_ack_mu);
    if (s_probe_rx) { /* M39 */
        int64_t t = jpub_now_us();                /* 見分け中: 輪へ積まず、時刻つきで並べる */
        for (int i = 0; i < n && s_late_n < JPUB_LATE_MAX; i++) { s_late[s_late_n].t = t; s_late[s_late_n++].v = p[i]; }
        pthread_mutex_unlock(&s_ack_mu);
        return;
    }
    for (int i = 0; i < n; i++) {
        if (s_ring_n >= JPUB_RING_SIZE) { s_cmd_overflow++; s_ring_ovf = 1; continue; }
        s_ring[(s_ring_head + s_ring_n) % JPUB_RING_SIZE] = p[i];
        s_ring_n++;
    }
    pthread_cond_broadcast(&s_ack_cv);
    pthread_mutex_unlock(&s_ack_mu);
}

/* ---- 低水準 I/O(スライスの複製) ---- */

/* fd が読めるか、時刻到達・切断・中断まで待つ。戻り: 1=読める / 0=時刻到達 / 負=JPUB_IO_* */
static int jpub_wait_rx(int fd, int64_t deadline_us)
{
    for (;;) {
        if (jpub_aborted()) return JPUB_IO_ABORT;
        int64_t rem = deadline_us - jpub_now_us();
        if (rem <= 0) return 0;
        int ms = (int)((rem + 999) / 1000);
        if (ms > JPUB_POLL_SLICE_MS) ms = JPUB_POLL_SLICE_MS;
        struct pollfd pf = { fd, POLLIN, 0 };
        int pr = poll(&pf, 1, ms);
        if (pr < 0) {
            if (errno == EINTR) continue;
            return JPUB_IO_EIO;
        }
        if (pr == 0) continue;
        if (pf.revents & POLLIN) return 1;   /* 切断か否かは read の結果で決める */
        if (pf.revents & (POLLHUP | POLLERR | POLLNVAL)) {
            return (pf.revents & POLLHUP) ? JPUB_IO_HUP : JPUB_IO_EIO;
        }
    }
}

/* ★必ず poll で POLLIN を確かめてから呼ぶこと(VMIN=0/VTIME=0 の tty はデータが無いと read が 0 を返す)。
 * POLLIN 確認後の read()==0 はハングアップ扱い。戻り: >0 受信数 / 0 今は無し / 負=JPUB_IO_* */
static int jpub_read_some(int fd, uint8_t* buf, size_t max)
{
    ssize_t n = read(fd, buf, max);
    if (n > 0) return (int)n;
    if (n < 0 && (errno == EAGAIN || errno == EINTR)) return 0;
    return n == 0 ? JPUB_IO_EOF : JPUB_IO_EIO;
}

/* 1バイト送信。O_NONBLOCK のため EAGAIN は POLLOUT で待つ。戻り: 0 / 負=JPUB_IO_* */
static int jpub_send_byte(int fd, uint8_t b, int64_t deadline_us, int check_abort)
{
    for (;;) {
        if (check_abort && jpub_aborted()) return JPUB_IO_ABORT;
        ssize_t n = write(fd, &b, 1);
        if (n == 1) return 0;
        if (n < 0 && errno == EINTR) continue;
        if (n < 0 && errno != EAGAIN) return JPUB_IO_EIO; /* M15 */
        int64_t rem = deadline_us - jpub_now_us();
        if (rem <= 0) return JPUB_IO_TIMEOUT;
        int ms = (int)((rem + 999) / 1000);
        if (ms > JPUB_POLL_SLICE_MS) ms = JPUB_POLL_SLICE_MS;
        struct pollfd pf = { fd, POLLOUT, 0 };
        int pr = poll(&pf, 1, ms);
        if (pr < 0 && errno != EINTR) return JPUB_IO_EIO;
        if (pr > 0 && (pf.revents & (POLLHUP | POLLERR | POLLNVAL))) {
            return (pf.revents & POLLHUP) ? JPUB_IO_HUP : JPUB_IO_EIO;
        }
    }
}

/* ---- S0 走査(IOKit、スライスの複製) ---- */
static int jpub_cf_int(CFTypeRef v, int* out)
{
    if (!v) return 0;
    int ok = 0;
    if (CFGetTypeID(v) == CFNumberGetTypeID()) {
        int32_t x = 0;
        if (CFNumberGetValue((CFNumberRef)v, kCFNumberSInt32Type, &x)) { *out = (int)x; ok = 1; }
    }
    CFRelease(v);
    return ok;
}

static int jpub_cf_str(CFTypeRef v, char* out, size_t outsz)
{
    out[0] = '\0';
    if (!v) return 0;
    int ok = 0;
    if (CFGetTypeID(v) == CFStringGetTypeID()) {
        ok = CFStringGetCString((CFStringRef)v, out, (CFIndex)outsz, kCFStringEncodingUTF8) ? 1 : 0;
    }
    CFRelease(v);
    return ok && out[0] != '\0';
}

static CFTypeRef jpub_parent_prop(io_object_t svc, CFStringRef key)
{
    return IORegistryEntrySearchCFProperty(svc, kIOServicePlane, key, kCFAllocatorDefault,
                                           kIORegistryIterateRecursively | kIORegistryIterateParents);
}

/* 一致する候補を数える(paths/prods へ最大 JPUB_MAX_CAND 件)。log=1 なら候補ごとに1行。
 * 戻り: 候補数 / -1=照会失敗 */
static int jpub_enumerate(char paths[][JPUB_PATH_MAX], char prods[][JPUB_PROD_MAX], int* serial_total, int log)
{
    int cand = 0, total = 0;
    io_iterator_t it = IO_OBJECT_NULL;
    kern_return_t kr = IOServiceGetMatchingServices(kIOMainPortDefault,
                                                    IOServiceMatching(kIOSerialBSDServiceValue), &it);
    if (kr != KERN_SUCCESS) {
        if (serial_total) *serial_total = 0;
        return -1;
    }
    io_object_t svc;
    while ((svc = IOIteratorNext(it)) != IO_OBJECT_NULL) {
        total++;
        int vid = -1, pid = -1;
        int hv = jpub_cf_int(jpub_parent_prop(svc, CFSTR("idVendor")), &vid);
        int hp = jpub_cf_int(jpub_parent_prop(svc, CFSTR("idProduct")), &pid);
        if (hv && hp && jpub_match_vidpid(vid, pid)) {
            char path[JPUB_PATH_MAX];
            char prod[JPUB_PROD_MAX];
            const char* src = "none";
            (void)jpub_cf_str(IORegistryEntryCreateCFProperty(svc, CFSTR(kIOCalloutDeviceKey),
                                                              kCFAllocatorDefault, 0),
                              path, sizeof(path));
            if (jpub_cf_str(jpub_parent_prop(svc, CFSTR("USB Product Name")), prod, sizeof(prod))) {
                src = "usb_product_name";
            } else if (jpub_cf_str(jpub_parent_prop(svc, CFSTR("kUSBProductString")), prod, sizeof(prod))) {
                src = "kUSBProductString";
            }
            if (log) {
                debug_log(JPUB_TAG " scan cand path=%s vid=0x%04x pid=0x%04x product=\"%s\" product_src=%s\n",
                          path[0] ? path : "(none)", vid, pid, prod, src);
            }
            if (path[0]) {
                if (paths && cand < JPUB_MAX_CAND) {
                    strlcpy(paths[cand], path, JPUB_PATH_MAX);
                    strlcpy(prods[cand], prod, JPUB_PROD_MAX);
                }
                cand++;
            }
        }
        IOObjectRelease(svc);
    }
    IOObjectRelease(it);
    if (serial_total) *serial_total = total;
    return cand;
}

/* 戻り: 1=1件確定(out にパス) / 0=not_found / 2=multiple / 3=desc_mismatch / 4=query_failed / JPUB_IO_ABORT */
static int jpub_scan(char* out, size_t outsz, int* cand_out)
{
    int64_t t0 = jpub_now_us();
    for (int tries = 1; ; tries++) {
        char paths[JPUB_MAX_CAND][JPUB_PATH_MAX];
        char prods[JPUB_MAX_CAND][JPUB_PROD_MAX];
        int serial_total = 0;
        int cand = jpub_enumerate(paths, prods, &serial_total, 1);
        long long el = (long long)((jpub_now_us() - t0) / 1000);
        debug_log(JPUB_TAG " scan try=%d serial_total=%d cand=%d elapsed_ms=%lld\n",
                  tries, serial_total, cand, el);
        if (cand_out) *cand_out = cand;
        if (cand < 0) return 4;
        int p = jpub_pick(cand);
        if (p == 2) return 2;
        if (p == 1) {
            if (!jpub_desc_ok(prods[0])) {
                debug_log(JPUB_TAG " scan result=desc_mismatch path=%s product=\"%s\" expect_prefix=\"%s\"\n",
                          paths[0], prods[0], JPUB_DESC_PREFIX);
                return 3;
            }
            debug_log(JPUB_TAG " scan result=ok path=%s product=\"%s\" desc_checked=%d\n",
                      paths[0], prods[0], prods[0][0] ? 1 : 0);
            strlcpy(out, paths[0], outsz);
            return 1;
        }
        if (jpub_now_us() - t0 >= (int64_t)JPUB_SCAN_TOTAL_MS * 1000) return 0;
        for (int w = 0; w < JPUB_SCAN_RETRY_MS; w += JPUB_POLL_SLICE_MS) {
            if (jpub_aborted()) return JPUB_IO_ABORT;
            usleep(JPUB_POLL_SLICE_MS * 1000);
        }
        if (jpub_aborted()) return JPUB_IO_ABORT;
    }
}

/* ---- S1 開設 / S8 閉鎖(スライスの複製) ---- */
static int jpub_open(const char* path)
{
    int fd = open(path, O_RDWR | O_NOCTTY | O_NONBLOCK);
    if (fd < 0) {
        debug_log(JPUB_TAG " open path=%s fd=-1 errno=%d\n", path, errno);
        return -1;
    }
    if (ioctl(fd, TIOCEXCL) != 0) {
        int e = errno;
        debug_log(JPUB_TAG " open path=%s fd=%d excl_rc=-1 excl_errno=%d reason=open_busy\n", path, fd, e);
        close(fd);
        return -1;
    }
    int m0 = 0, m1 = 0, m2 = 0;
    int m0_rc = ioctl(fd, TIOCMGET, &m0);
    int lines = TIOCM_DTR | TIOCM_RTS;
    int down_rc = ioctl(fd, TIOCMBIC, &lines);
    int m1_rc = ioctl(fd, TIOCMGET, &m1);

    struct termios t;
    int attr_rc = tcgetattr(fd, &t);
    int speed_rc = -1, hupcl = -1;
    if (attr_rc == 0) {
        cfmakeraw(&t);
        t.c_cflag |= (CLOCAL | CREAD);
        t.c_cflag &= ~(CSIZE | PARENB | CSTOPB | CRTSCTS);
        t.c_cflag |= CS8;
        t.c_cflag |= HUPCL;
        t.c_cc[VMIN]  = 0;
        t.c_cc[VTIME] = 0;
        speed_rc = cfsetspeed(&t, JPUB_BAUD);
        attr_rc = tcsetattr(fd, TCSANOW, &t);
        struct termios rb;
        if (tcgetattr(fd, &rb) == 0) hupcl = (rb.c_cflag & HUPCL) ? 1 : 0;
    }
    int up_rc = ioctl(fd, TIOCMBIS, &lines);
    int m2_rc = ioctl(fd, TIOCMGET, &m2);
#if defined(MX68K_JOYPORTU_SELFTEST)
    atomic_store(&s_test_hupcl, hupcl);
#endif
    debug_log(JPUB_TAG " open path=%s fd=%d excl_rc=0 modem_open=0x%x modem_open_rc=%d dtr_down_rc=%d"
              " modem_down=0x%x modem_down_rc=%d attr_rc=%d speed_rc=%d hupcl=%d dtr_up_rc=%d"
              " modem_up=0x%x modem_up_rc=%d\n",
              path, fd, m0, m0_rc, down_rc, m1, m1_rc, attr_rc, speed_rc, hupcl, up_rc, m2, m2_rc);
    return fd;
}

static void jpub_close(int fd)
{
    if (fd < 0) return;
    int lines = TIOCM_DTR | TIOCM_RTS;
    int down_rc = ioctl(fd, TIOCMBIC, &lines);
    int m = 0;
    int m_rc = ioctl(fd, TIOCMGET, &m);
    (void)ioctl(fd, TIOCNXCL);
    int crc = close(fd);
    debug_log(JPUB_TAG " close fd=%d dtr_down_rc=%d modem=0x%x modem_rc=%d close_rc=%d\n",
              fd, down_rc, m, m_rc, crc);
}

static void jpub_hex(char* out, size_t outsz, const uint8_t* b, int n)
{
    size_t o = 0;
    out[0] = '\0';
    for (int i = 0; i < n && o + 3 < outsz; i++) o += (size_t)snprintf(out + o, outsz - o, "%02X", b[i]);
    if (o == 0) snprintf(out, outsz, "-");
}

static void jpub_ascii(char* out, size_t outsz, const uint8_t* b, int n)
{
    size_t o = 0;
    for (int i = 0; i < n && o + 1 < outsz; i++) out[o++] = (b[i] >= 0x20 && b[i] <= 0x7E) ? (char)b[i] : '.';
    out[o] = '\0';
    if (o == 0) snprintf(out, outsz, "-");
}

static void jpub_set_state(int st, const char* reason)
{
    atomic_store(&s_state, st);
    debug_log(JPUB_TAG " state=%d reason=%s gen=%u\n", st, reason ? reason : "-", (unsigned)atomic_load(&s_gen));
}

/* 1回分の接続(改訂5 で接続スレッドから分けた。中の順序・待ち・ログは変えていない) */
typedef struct {
    int         fd;            /* 開いた fd(-1=なし)。失敗したときも閉じるのは呼び手 */
    int         cand;
    const char* reason;
    int         final_state;
    int         was_ready;
} jpub_conn;

/* S0〜S5。戻り: 1=READY / 0=失敗(reason・final_state に理由) */
static int jpub_connect_once(jpub_conn* c)
{
    char path[JPUB_PATH_MAX];
    int fd = -1;
    int cand = -1;
    const char* reason = "-";
    const int cmd = (atomic_load(&s_mode) == MX68K_JPU_MODE_COMMAND);          /* P1221 */
    const uint8_t mode_byte = cmd ? JPUB_CMD_COMMAND : JPUB_CMD_NOTIFY;
    c->fd = -1;
    c->cand = -1;
    c->reason = "-";
    c->final_state = MX68K_JPU_ST_FAILED;

    /* S0 走査 */
#if defined(MX68K_JOYPORTU_SELFTEST)
    if (s_test_path[0]) {
        strlcpy(path, s_test_path, sizeof(path));
        cand = 1;
        debug_log(JPUB_TAG " scan skipped=path_given path=%s\n", path);
    } else
#endif
#if defined(MX68K_JPU_AUTOREPRO)
    if (jpub_autorepro_dev() != NULL) {
        strlcpy(path, jpub_autorepro_dev(), sizeof(path));
        cand = 1;
        debug_log(JPUB_TAG " scan skipped=autorepro path=%s\n", path);
    } else
#endif
    {
        int r = jpub_scan(path, sizeof(path), &cand);
        if (r != 1) {
            reason = (r == 0) ? "not_found" : (r == 2) ? "multiple" : (r == 3) ? "desc_mismatch"
                   : (r == 4) ? "query_failed" : jpub_reason(r);
            c->final_state = MX68K_JPU_ST_WAITING;
            c->reason = reason;
            c->cand = cand;
            debug_log(JPUB_TAG " connect result=wait reason=%s cand=%d\n", reason, cand);
            return 0;
        }
    }

    /* S1 開設 */
    fd = jpub_open(path);
    if (fd < 0) { reason = "open_failed"; goto fail; }

    /* 開設直後に既に届いていたバイト(記録のみ、分類しない) */
    {
        uint8_t pre[64];
        int pre_n = 0;
        for (;;) {
            struct pollfd pf = { fd, POLLIN, 0 };
            if (poll(&pf, 1, 0) <= 0 || !(pf.revents & POLLIN)) break;
            uint8_t buf[64];
            int n = jpub_read_some(fd, buf, sizeof(buf));
            if (n <= 0) break;
            for (int i = 0; i < n && pre_n < (int)sizeof(pre); i++) pre[pre_n++] = buf[i];
        }
        char h[2 * sizeof(pre) + 4];
        jpub_hex(h, sizeof(h), pre, pre_n);
        debug_log(JPUB_TAG " pre rx_n=%d hex=%s\n", pre_n, h);
    }

    /* S2 版問合せ 'v' → 7バイト(読み切るまで分類器へ流さない) */
    {
        uint8_t v[JPUB_V_REPLY_LEN];
        int vn = 0;
        int64_t ts = jpub_now_us();
        int64_t dl = ts + (int64_t)JPUB_HS_TIMEOUT_MS * 1000;
        int w = jpub_send_byte(fd, JPUB_CMD_VERSION, dl, 1);
        if (w < 0) { reason = (w == JPUB_IO_TIMEOUT) ? "v_tx_timeout" : jpub_reason(w); goto fail; }
        int r = 1;
        while (vn < JPUB_V_REPLY_LEN) {
            r = jpub_wait_rx(fd, dl);
            if (r <= 0) break;
            uint8_t b;
            int n = jpub_read_some(fd, &b, 1);
            if (n < 0) { r = n; break; }
            if (n == 1) v[vn++] = b;
        }
        char h[2 * JPUB_V_REPLY_LEN + 4], a[JPUB_V_REPLY_LEN + 4];
        jpub_hex(h, sizeof(h), v, vn);
        jpub_ascii(a, sizeof(a), v, vn);
        debug_log(JPUB_TAG " v tx=%02X result=%s rx_n=%d hex=%s ascii=%s us=%lld\n",
                  JPUB_CMD_VERSION, vn == JPUB_V_REPLY_LEN ? "ok" : (r < 0 ? jpub_reason(r) : "timeout"),
                  vn, h, a, (long long)(jpub_now_us() - ts));
        atomic_fetch_add(&s_rx_ver, (uint64_t)vn);
        atomic_fetch_add(&s_rx_total, (uint64_t)vn);
        if (vn > 0) atomic_store(&s_t_last_rx, jpub_now_us());
        if (vn != JPUB_V_REPLY_LEN) { reason = (r < 0) ? jpub_reason(r) : "v_timeout"; goto fail; }
        pthread_mutex_lock(&s_info_mu);
        strlcpy(s_vhex, h, sizeof(s_vhex));
        pthread_mutex_unlock(&s_info_mu);
        if (cmd) {   /* P1221: OLD(v1 系)は COMMAND のエコー・応答の形が違うので 0x37 を送らない */
            int is_new = (v[0] == 'v' && v[1] >= '2'); /* M30 */
            debug_log(JPUB_CMD_TAG " fw v_hex=%s new=%d\n", h, is_new);
            if (!is_new) { reason = "fw_old"; goto fail; }
            pthread_mutex_lock(&s_ack_mu);
            s_ring_head = 0; s_ring_n = 0; s_ring_ovf = 0;
            pthread_mutex_unlock(&s_ack_mu);
        }
    }

    /* キャッシュの初期値(echo 後の3件が来なければこのまま、PPI.java:246-248 と同じ値) */
    atomic_store(&s_cache_a, 0xFF);
    atomic_store(&s_cache_b, 0xFF);
    atomic_store(&s_cache_c, 0x00);

    /* S3 モード指定 0x31 → エコー 0x31。エコーと同じ read で来た残りは分類器へ渡す(S4)。
     * COMMAND(P1221)は 0x37 → エコー 0x37 で、残りは輪状バッファへ積む(次の要求の前に stray として捨てる) */
    {
        int64_t ts = jpub_now_us();
        int64_t dl = ts + (int64_t)JPUB_HS_TIMEOUT_MS * 1000;
        int w = jpub_send_byte(fd, mode_byte, dl, 1);
        if (w < 0) { reason = (w == JPUB_IO_TIMEOUT) ? "echo_tx_timeout" : jpub_reason(w); goto fail; }
        atomic_store(&s_last_sent_mode, cmd ? MX68K_JPU_MODE_COMMAND : MX68K_JPU_MODE_NOTIFY);   /* P1223 */
        uint8_t pre[16]; int pre_n = 0;
        uint8_t burst[JPUB_BURST_MAX]; int burst_n = 0;
        int got = 0, r = 0;
        int64_t echo_us = -1;
        while (!got) {
            r = jpub_wait_rx(fd, dl);
            if (r <= 0) break;
            uint8_t buf[64];
            int n = jpub_read_some(fd, buf, sizeof(buf));
            if (n < 0) { r = n; break; }
            for (int i = 0; i < n; i++) {
                if (!got) {
                    if (buf[i] == mode_byte) {
                        got = 1;
                        echo_us = jpub_now_us() - ts;
                        atomic_fetch_add(&s_rx_echo, 1);
                        atomic_fetch_add(&s_rx_total, 1);
                        atomic_store(&s_t_last_rx, jpub_now_us());
                    } else {
                        if (pre_n < (int)sizeof(pre)) pre[pre_n++] = buf[i];
                        atomic_fetch_add(&s_rx_unk, 1);
                        atomic_fetch_add(&s_rx_total, 1);
                    }
                } else {
                    if (burst_n < JPUB_BURST_MAX) burst[burst_n] = buf[i];
                    burst_n++;
                    if (cmd) {
                        jpub_ring_push(&buf[i], 1);
                    } else {
                        jpub_classify(buf[i]); /* M10 */
                    }
                }
            }
        }
        char hp[2 * sizeof(pre) + 4], hb[2 * JPUB_BURST_MAX + 4];
        jpub_hex(hp, sizeof(hp), pre, pre_n);
        jpub_hex(hb, sizeof(hb), burst, burst_n < JPUB_BURST_MAX ? burst_n : JPUB_BURST_MAX);
        debug_log(JPUB_TAG " echo tx=%02X result=%s us=%lld pre_n=%d pre=%s burst_n=%d burst=%s\n",
                  mode_byte, got ? "ok" : (r < 0 ? jpub_reason(r) : "timeout"),
                  (long long)echo_us, pre_n, hp, burst_n, hb);
        if (!got) { reason = (r < 0) ? jpub_reason(r) : "echo_timeout"; goto fail; }
    }

    /* S4/S5: 送信側へ fd を渡し READY へ */
    atomic_store(&s_nr_last_us, 0);   /* 前の接続の時刻を持ち越さない */
    pthread_mutex_lock(&s_ack_mu);
    s_disconnected = 0;
    s_pending = 0;
    s_ready_us = jpub_now_us();
    pthread_mutex_unlock(&s_ack_mu);
    pthread_mutex_lock(&s_fd_mu);
    s_fd = fd;
    pthread_mutex_unlock(&s_fd_mu);
    pthread_mutex_lock(&s_info_mu);
    strlcpy(s_dev, path, sizeof(s_dev));
    pthread_mutex_unlock(&s_info_mu);
    atomic_fetch_add(&s_gen, 1);
    c->was_ready = 1;
    c->fd = fd;
    c->cand = cand;
    atomic_store(&s_state, MX68K_JPU_ST_READY);
    {
        char vh[32];
        pthread_mutex_lock(&s_info_mu);
        strlcpy(vh, s_vhex, sizeof(vh));
        pthread_mutex_unlock(&s_info_mu);
        debug_log(JPUB_TAG " ready gen=%u dev=%s v=%s cand=%d cache_a=%02X cache_b=%02X cache_c=%02X\n",
                  (unsigned)atomic_load(&s_gen), path, vh, cand,
                  atomic_load(&s_cache_a), atomic_load(&s_cache_b), atomic_load(&s_cache_c));
    }

    return 1;

fail:
    debug_log(JPUB_TAG " connect result=fail reason=%s cand=%d\n", reason, cand);
    c->reason = reason;
    c->cand = cand;
    c->fd = fd;
    return 0;
}

/* 送信側へ切断を知らせ、fd を外してから閉じる(装置へはバイトを送らない) */
static void jpub_release(jpub_conn* c)
{
    pthread_mutex_lock(&s_ack_mu);
    s_disconnected = 1;
    pthread_cond_broadcast(&s_ack_cv);
    pthread_mutex_unlock(&s_ack_mu);
    pthread_mutex_lock(&s_fd_mu);
    s_fd = -1;
    pthread_mutex_unlock(&s_fd_mu);
    if (c->fd >= 0) {
        jpub_close(c->fd);
        atomic_store(&s_closed_us, jpub_now_us());   /* P1223: モードを替えて開くまでの間を、ここから測る */
    }
    c->fd = -1;
#if defined(MX68K_JOYPORTU_SELFTEST)
    atomic_store(&s_test_hupcl, -1);
#endif
    if (c->was_ready) atomic_fetch_add(&s_gen, 1);
}

/* ---- COMMAND: 返事なしの見分け(改訂5、段1〜3)。通信スレッドだけが呼ぶ ---- */

static int jpub_cmd_tx(uint8_t b, int64_t deadline);

static int jpub_late_count(int64_t* t_last)
{
    pthread_mutex_lock(&s_ack_mu);
    int n = s_late_n;
    if (t_last) *t_last = n ? s_late[n - 1].t : 0;
    pthread_mutex_unlock(&s_ack_mu);
    return n;
}

/* 時刻 dl まで聞く。want>0 なら、from 番目から数えて want 個届いた時点で戻る。quiet=1 なら、from 番目より後に
 * 届いた後 50ms 静かになった時点で戻る。戻り: 0=ここまで / 負=JPUB_IO_*(切断・中断) */
static int jpub_probe_listen(int fd, int64_t dl, int from, int want, int quiet)
{
    for (;;) {
        int64_t tl = 0, d = dl;
        int n = jpub_late_count(&tl);
        if (want > 0 && n - from >= want) return 0;
        if (quiet && n > from) d = tl + JPUB_PROBE_QUIET_US;
        int r = jpub_wait_rx(fd, d);
        if (r < 0) return r;
        if (r == 0) return 0;
        uint8_t buf[64];
        n = jpub_read_some(fd, buf, sizeof(buf));
        if (n < 0) return n;
        jpub_ring_push(buf, n);
    }
}

/* 届いたバイト(from 番目から to の手前)を「値@返事の無かった送信からのµs」で1行に出す。同じ時刻に届いた分はまとめる */
static void jpub_probe_log_rx(int no, const char* what, int from, int to)
{
    char ln[2400];
    size_t o = 0;
    ln[0] = '\0';
    pthread_mutex_lock(&s_ack_mu);
    for (int i = from; i < to && o + 40 < sizeof(ln); i++) {
        o += (size_t)snprintf(ln + o, sizeof(ln) - o, "%s%02X", (i == from || s_late[i].t != s_late[i - 1].t) ? " " : "", s_late[i].v);
        if (i + 1 == to || s_late[i + 1].t != s_late[i].t)
            o += (size_t)snprintf(ln + o, sizeof(ln) - o, "@%lld", (long long)(s_late[i].t - s_probe_t0));
    }
    pthread_mutex_unlock(&s_ack_mu);
    debug_log(JPUB_CMD_TAG " probe #%d %s rx_n=%d rx=%s\n", no, what, to - from, to > from ? ln + 1 : "-");
}

static void jpub_verdict(int no, const char* kind, int64_t t0, uint64_t* counter)
{
    int64_t now = jpub_now_us();
    pthread_mutex_lock(&s_ack_mu);
    if (counter) (*counter)++;
    s_pv_us += (uint64_t)(now - t0);
    int64_t rdy = s_ready_us;
    pthread_mutex_unlock(&s_ack_mu);
    debug_log(JPUB_CMD_TAG " verdict #%d kind=%s gap_ms=%lld at_ms=%.3f gen=%u state=%d\n", no, kind, (long long)((now - t0) / 1000),
              (double)(now - rdy) / 1000.0, (unsigned)atomic_load(&s_gen), atomic_load(&s_state));
}

/* 戻り: 1=再開した(c->fd は今の接続)/ 0=再開しない(c->reason に理由、c->final_state=DISCONNECTED) */
static int jpub_probe(jpub_conn* c)
{
    pthread_mutex_lock(&s_ack_mu);
    int no = s_probe_n;
    int64_t t0 = s_probe_t0;
    pthread_mutex_unlock(&s_ack_mu);
    c->final_state = MX68K_JPU_ST_DISCONNECTED;

    /* 段1: 送らずに、遅れた返事を聞く */
    int64_t dl1 = t0 + JPUB_PROBE_LATE_US; /* M35 */
    int r = jpub_probe_listen(c->fd, dl1, 0, 0, 1);
    int n1 = jpub_late_count(NULL), n2 = n1, n3 = n1;
    jpub_probe_log_rx(no, "stage=1", 0, n1);
    if (r < 0) goto broken;

    /* 段2: 19 → 3A を各1回。前の返事か時間切れを待ってから次を送る */
    {
        int64_t ts = jpub_now_us();
        int w = jpub_cmd_tx(0x19, ts + JPUB_PROBE_REPLY_US);
        if (w == MX68K_JPU_TX_OK) r = jpub_probe_listen(c->fd, ts + JPUB_PROBE_REPLY_US, n1, 1, 0);
        else if (w != MX68K_JPU_TX_TXTIMEOUT) r = JPUB_IO_EIO;
        n2 = n3 = jpub_late_count(NULL);
        char what[64];
        snprintf(what, sizeof(what), "stage=2 tx=19 tx_rc=%d at_us=%lld", w, (long long)(ts - t0));
        jpub_probe_log_rx(no, what, n1, n2);
        if (r < 0) goto broken;

        ts = jpub_now_us();
        int64_t dl = ts + JPUB_PROBE_REPLY_US;
        w = jpub_cmd_tx(0x3A, dl);
        if (w == MX68K_JPU_TX_OK) r = jpub_probe_listen(c->fd, dl, n2, 1, 0);
        else if (w != MX68K_JPU_TX_TXTIMEOUT) r = JPUB_IO_EIO;
        if (r == 0 && jpub_late_count(NULL) > n2) {
            pthread_mutex_lock(&s_ack_mu);
            int len = s_late[n2].v;
            pthread_mutex_unlock(&s_ack_mu);
            if (len >= 1 && len <= 127) r = jpub_probe_listen(c->fd, dl, n2, 1 + len, 0);     /* 列の残り */
            if (r == 0) r = jpub_probe_listen(c->fd, jpub_now_us() + JPUB_PROBE_QUIET_US, n2, 0, 1);   /* 余分が来ないか */
        }
        n3 = jpub_late_count(NULL);
        snprintf(what, sizeof(what), "stage=2 tx=3A tx_rc=%d at_us=%lld", w, (long long)(ts - t0));
        jpub_probe_log_rx(no, what, n2, n3);
        if (r < 0) goto broken;
    }

    if (n3 > n1) {
        /* 段3a: 返事がある。余分が1つでもあれば「遅れ」(1秒より遅い返事が段2に混じった) */
        int extra = (n2 - n1 > 1);
        if (n3 > n2) {
            pthread_mutex_lock(&s_ack_mu);
            int v = s_late[n2].v;
            pthread_mutex_unlock(&s_ack_mu);
            if (n3 - n2 > ((v >= 1 && v <= 127) ? 1 + v : 1)) extra = 1;
        }
        if (jpub_aborted()) { r = JPUB_IO_ABORT; goto broken; }
        pthread_mutex_lock(&s_ack_mu);
        s_ring_head = 0; s_ring_n = 0; s_ring_ovf = 0;
        s_probe_rx = 0;
        pthread_mutex_unlock(&s_ack_mu);
        atomic_store(&s_probe_req, 0);
        atomic_store(&s_nr_last_us, 0);
        /* ★順序: 世代 → READY。逆だと、間に来たゲストのアクセスが古い世代(=同期済み)のまま送る */
        atomic_fetch_add(&s_gen, 1); /* M40a */
#if defined(MX68K_JOYPORTU_SELFTEST)
        if (atomic_load(&s_test_resume_delay_ms)) usleep((useconds_t)atomic_load(&s_test_resume_delay_ms) * 1000);
#endif
        atomic_store(&s_state, MX68K_JPU_ST_READY); /* M40b */
        if (n1 > 0 || extra) jpub_verdict(no, n1 > 0 ? "late(遅れ)" : "late(遅れ、段2で余分に届いた)", t0, &s_pv_late);
        else                 jpub_verdict(no, "lost(抜け。遅れの可能性を含む)", t0, &s_pv_lost);
        return 1;
    }

    /* 段3b: 返事が無い。閉じて、閉じた時から 5〜180秒の時点でつなぎ直す */
    pthread_mutex_lock(&s_ack_mu);
    s_probe_rx = 0;
    pthread_mutex_unlock(&s_ack_mu);
    atomic_store(&s_probe_req, 0);
    jpub_release(c);
    c->was_ready = 0;
    int64_t tc = jpub_now_us();
    int div = 1;
#if defined(MX68K_JOYPORTU_SELFTEST)
    div = atomic_load(&s_test_reopen_div);
#endif
    debug_log(JPUB_CMD_TAG " probe #%d stage=3 closed at_us=%lld\n", no, (long long)(tc - t0));
    for (int i = 0; i < JPUB_REOPEN_N; ) {
        int64_t due = tc + (int64_t)k_reopen_s[i] * 1000000 / div;
        int manual = 0;
        atomic_store(&s_retry_now, 0);
        atomic_store(&s_reopen_wait, 1);
        while (jpub_now_us() < due) {
            if (jpub_aborted()) break; /* M38 */
            if (atomic_exchange(&s_retry_now, 0)) { manual = 1; break; }     /* ⌘R: 待ちをやめてすぐ試す */
            usleep(10000);
        }
        atomic_store(&s_reopen_wait, 0);
        if (jpub_aborted()) { r = JPUB_IO_ABORT; goto broken; }
        int64_t ta = jpub_now_us();
        int ok = jpub_connect_once(c);
        debug_log(JPUB_CMD_TAG " probe #%d stage=3 try=%d/%d manual=%d planned_s=%d at_ms=%lld result=%s reason=%s usb_seen=%d\n", no,
                  manual ? i : i + 1, JPUB_REOPEN_N, manual, manual ? -1 : k_reopen_s[i], (long long)((ta - tc) / 1000), ok ? "ok" : "fail",
                  c->reason, c->cand);
        if (ok) {
            c->final_state = MX68K_JPU_ST_DISCONNECTED;
            jpub_verdict(no, "reopen(閉じ直しで戻った)", t0, &s_pv_reopen);
            return 1;
        }
        jpub_release(c);
        if (jpub_aborted()) { r = JPUB_IO_ABORT; goto broken; }
        if (!manual) i++;                                     /* ⌘R の分は回数に入れない。残りの予定はそのまま */
    }
    atomic_store(&s_probe_end, MX68K_JPU_PROBE_GAVE_UP);
    jpub_verdict(no, "gave_up(戻らない)", t0, &s_pv_gave_up);
    c->reason = "gave_up";
    c->final_state = MX68K_JPU_ST_DISCONNECTED;
    return 0;

broken:
    pthread_mutex_lock(&s_ack_mu);
    s_probe_rx = 0;
    pthread_mutex_unlock(&s_ack_mu);
    atomic_store(&s_probe_req, 0);
    atomic_store(&s_probe_end, r == JPUB_IO_ABORT ? MX68K_JPU_PROBE_ABORTED : MX68K_JPU_PROBE_DISCONNECT);
    jpub_verdict(no, r == JPUB_IO_ABORT ? "aborted(終了・OFF・切替え)" : "disconnect(切断)", t0, NULL);
    c->reason = jpub_reason(r);
    c->final_state = MX68K_JPU_ST_DISCONNECTED;
    return 0;
}

static const char* jpub_teardown_reason(void)
{
    static char rs[48];
    pthread_mutex_lock(&s_info_mu);
    snprintf(rs, sizeof(rs), "teardown_%s", s_td_reason);
    pthread_mutex_unlock(&s_info_mu);
    return rs;
}

static const char* jpub_mode_name(int mode) { return mode == MX68K_JPU_MODE_COMMAND ? "command" : "notify"; }

/* P1223: これから使うモードが最後に送ったモードと違い、閉じてから5秒たっていなければ、残りを待つ。
 * つながったまま替えた・OFF を挟んだ・故障停止や切断の後、のどれでも同じ条件。戻り: 0=開いてよい / JPUB_IO_ABORT */
static int jpub_mode_gap(void)
{
    int mode = atomic_load(&s_mode), last = atomic_load(&s_last_sent_mode);
    int64_t closed = atomic_load(&s_closed_us);
    if (last < 0 || closed == 0 || last == mode) return 0; /* M46 */
    int64_t gap = (int64_t)JPUB_MODE_GAP_MS * 1000;
#if defined(MX68K_JOYPORTU_SELFTEST)
    gap = (int64_t)atomic_load(&s_test_mode_gap_ms) * 1000;
#endif
    int64_t t0 = jpub_now_us();
    int64_t due = closed + gap;
    if (t0 >= due) return 0; /* M45 */
    int ab = 0;
    while (jpub_now_us() < due) {
        if (jpub_aborted()) { ab = 1; break; }
        usleep(10000);
    }
    debug_log(JPUB_TAG " mode_gap last=%s mode=%s since_close_ms=%lld waited_ms=%lld result=%s\n", jpub_mode_name(last),
              jpub_mode_name(mode), (long long)((t0 - closed) / 1000), (long long)((jpub_now_us() - t0) / 1000), ab ? "aborted" : "ok");
    return ab ? JPUB_IO_ABORT : 0;
}

/* ---- 接続スレッド(接続手順→受信ループ→閉鎖) ---- */
static void* jpub_thread_main(void* arg)
{
    (void)arg;
    pthread_setname_np("mx68k.joyportu.usb");
    const int cmd = (atomic_load(&s_mode) == MX68K_JPU_MODE_COMMAND);          /* P1221 */
    jpub_conn c = { .fd = -1, .cand = -1, .reason = "-", .final_state = MX68K_JPU_ST_FAILED, .was_ready = 0 };

    jpub_set_state(MX68K_JPU_ST_CONNECTING, "begin");
    if (jpub_mode_gap() != 0) {      /* 待ちの間に OFF・終了・さらにモードの切替え */
        c.reason = jpub_teardown_reason();
        c.final_state = MX68K_JPU_ST_DISCONNECTED;
        goto out;
    }
    if (!jpub_connect_once(&c)) goto out;

    /* 受信ループ(read 失敗・teardown で抜ける) */
    c.final_state = MX68K_JPU_ST_DISCONNECTED;
    for (;;) {
        int64_t wd = jpub_now_us() + (int64_t)JPUB_POLL_SLICE_MS * 1000;
        int r = jpub_wait_rx(c.fd, wd);
        if (r == JPUB_IO_ABORT && !atomic_load(&s_probe_req)) { c.reason = jpub_teardown_reason(); break; }
        if (r == 0) {
            if (cmd) {      /* 目覚めの遅れ(時間切れで起きた回だけ測れる) */
                int64_t t = jpub_now_us();
                pthread_mutex_lock(&s_ack_mu);
                s_wake[s_wake_n % JPUB_WAKE_MAX].t = t;
                s_wake[s_wake_n % JPUB_WAKE_MAX].late = (uint32_t)(t > wd ? t - wd : 0);
                s_wake_n++;
                pthread_mutex_unlock(&s_ack_mu);
            }
        } else if (r > 0) {
            uint8_t buf[64];
            int n = jpub_read_some(c.fd, buf, sizeof(buf));
            if (n < 0) r = n;
            else if (cmd) jpub_ring_push(buf, n);
            else for (int i = 0; i < n; i++) jpub_classify(buf[i]);
        }
        if (cmd && atomic_load(&s_probe_req)) {
            /* 読取りが失敗していれば jpub_probe の最初の待ちも同じ理由で失敗し、「切断」になる */
            if (jpub_probe(&c)) continue;
            if (strcmp(c.reason, "aborted") == 0) c.reason = jpub_teardown_reason();
            break;
        }
        if (r < 0) { c.reason = jpub_reason(r); break; }
    }

out:
    {
        int was = c.was_ready;
        int final_state = c.final_state;
        jpub_release(&c);
        if (!atomic_load(&s_enabled)) final_state = MX68K_JPU_ST_OFF;
        atomic_store(&s_state, final_state);
        debug_log(JPUB_TAG " %s gen=%u state=%d reason=%s\n", was ? "disconnect" : "end",
                  (unsigned)atomic_load(&s_gen), final_state, c.reason);
    }
    atomic_store(&s_running, 0);
    return NULL;
}

static int jpub_env_tri(void)
{
    const char* v = getenv(JPUB_ENV_USB);
    if (v == NULL) return -1;
    if (strcmp(v, "1") == 0) return 1;
    if (strcmp(v, "0") == 0) return 0;
    return -1;
}

/* 使うモードを決める(P1223)。環境変数 MX68K_JOYPORTU_MODE が notify・command ならそれを優先(検証用の上書き)。
 * 未設定なら設定に従う。その他の値は警告1行を出し、設定に従う。from_env には環境変数から決めたか(1/0) */
static int jpub_decide_mode(int* from_env)
{
    static _Atomic int warned = 0;
    int cfg = atomic_load(&s_config_mode);
    const char* v = getenv(JPUB_ENV_MODE); /* M47 */
    *from_env = 1;
    if (v != NULL && strcmp(v, "notify") == 0)  return MX68K_JPU_MODE_NOTIFY;
    if (v != NULL && strcmp(v, "command") == 0) return MX68K_JPU_MODE_COMMAND;
    *from_env = 0;
    if (v != NULL && !atomic_exchange(&warned, 1))
        debug_log(JPUB_CMD_TAG " mode_env_invalid value=\"%.32s\" use=config mode=%s\n", v, jpub_mode_name(cfg));
    return cfg;
}

/* 設定のモード(MX68K_JPU_MODE_*)。値だけ控え、使うのは次の init。知らない値は NOTIFY */
void mx68k_joyportu_usb_set_config_mode(int mode)
{
    atomic_store(&s_config_mode, mode == MX68K_JPU_MODE_COMMAND ? MX68K_JPU_MODE_COMMAND : MX68K_JPU_MODE_NOTIFY);
}

/* スライス(Bridge/joyportu_slice.c)を起動する値のとき本体は起動しない。値の集合はスライス側の
 * jpu_env_mode() と同じ {"1","v","c"} にすること(P1218 で "c"=COMMAND モード診断を追加) */
static int jpub_slice_active(void)
{
    const char* v = getenv(JPUB_ENV_SLICE);
    return v != NULL && (strcmp(v, "1") == 0 || strcmp(v, "v") == 0 || strcmp(v, "c") == 0);
}

static void jpub_join_if_done(int wait)
{
    if (!atomic_load(&s_joinable)) return;
    if (!wait && atomic_load(&s_running)) return;
    pthread_join(s_thread, NULL);
    atomic_store(&s_joinable, 0);
}

void mx68k_joyportu_usb_request_teardown(const char* reason)
{
    if (!atomic_load(&s_running)) return;
    pthread_mutex_lock(&s_info_mu);
    strlcpy(s_td_reason, reason ? reason : "-", sizeof(s_td_reason));
    pthread_mutex_unlock(&s_info_mu);
    atomic_store(&s_teardown, 1);
    debug_log(JPUB_TAG " teardown_request reason=%s gen=%u\n", reason ? reason : "-",
              (unsigned)atomic_load(&s_gen));
}

void mx68k_joyportu_usb_init(int config_enabled)
{
    int tri = jpub_env_tri();
    int eff = (tri >= 0) ? tri : (config_enabled ? 1 : 0);
    if (eff && jpub_slice_active()) {
        atomic_store(&s_enabled, 0);
        atomic_store(&s_state, MX68K_JPU_ST_SLICE);
        if (!atomic_exchange(&s_slice_logged, 1)) {
            debug_log(JPUB_TAG " init enabled=0 reason=slice_active\n");
        }
        return;
    }
    if (!eff) {
        int was = atomic_exchange(&s_enabled, 0);
        if (atomic_load(&s_running)) {
            mx68k_joyportu_usb_request_teardown("off");   /* B-6: OFF の install で装置を解放する */
        } else {
            jpub_join_if_done(0);
            if (atomic_load(&s_state) != MX68K_JPU_ST_OFF) atomic_store(&s_state, MX68K_JPU_ST_OFF);
        }
        if (was) debug_log(JPUB_TAG " init enabled=0 reason=%s\n", tri == 0 ? "env_off" : "config_off");
        return;
    }
    atomic_store(&s_enabled, 1);
    int mode_env = 0;
    int mode = jpub_decide_mode(&mode_env);
    if (atomic_load(&s_running)) {
        int cur = atomic_load(&s_mode);
        if (!atomic_load(&s_teardown) && mode != cur) { /* M44 */
            /* P1223: モードが替わった。閉じて、新しいモードで始めからつなぐ(5秒の空けは通信スレッドの中で待つ)。
             * 見分け中・つなぎ直し待ちでも同じで、「すぐ試す」の合図は出さない */
            int64_t t0 = jpub_now_us();
            mx68k_joyportu_usb_request_teardown("mode_change");
            jpub_join_if_done(1);
            debug_log(JPUB_TAG " mode_change from=%s to=%s join_wait_ms=%lld\n", jpub_mode_name(cur), jpub_mode_name(mode),
                      (long long)((jpub_now_us() - t0) / 1000));
        } else if (!atomic_load(&s_teardown)) {  /* 接続処理中・接続中で、モードも同じなら何もしない */
            /* 改訂5: つなぎ直しを待っている間だけ、待ちをやめてすぐ試すよう合図する(合図だけで、ここでは待たない) */
            if (atomic_load(&s_reopen_wait)) atomic_store(&s_retry_now, 1);
            return;
        }
        jpub_join_if_done(1);                     /* 切断要求の処理中なら終わるのを待ってから再走査 */
    } else {
        jpub_join_if_done(0);
    }
    atomic_store(&s_mode, mode);                  /* 接続スレッドを起こす前に決める */
    atomic_store(&s_probe_req, 0);
    atomic_store(&s_reopen_wait, 0);
    atomic_store(&s_probe_end, MX68K_JPU_PROBE_NONE);
    atomic_store(&s_teardown, 0);
    atomic_store(&s_running, 1);
    atomic_store(&s_state, MX68K_JPU_ST_CONNECTING);
    debug_log(JPUB_TAG " init enabled=1 source=%s gen=%u\n", tri == 1 ? "env" : "config",
              (unsigned)atomic_load(&s_gen));
    debug_log("%s init mode=%s source=%s\n", mode == MX68K_JPU_MODE_COMMAND ? JPUB_CMD_TAG : JPUB_TAG,
              jpub_mode_name(mode), mode_env ? "env" : "config");
    int e = pthread_create(&s_thread, NULL, jpub_thread_main, NULL);
    if (e != 0) {
        atomic_store(&s_running, 0);
        atomic_store(&s_state, MX68K_JPU_ST_FAILED);
        debug_log(JPUB_TAG " init result=fail reason=pthread_create err=%d\n", e);
        return;
    }
    atomic_store(&s_joinable, 1);
}

void mx68k_joyportu_usb_shutdown(void)
{
    if (!atomic_load(&s_joinable)) return;
    atomic_store(&s_hold_td, 0);
    mx68k_joyportu_usb_request_teardown("shutdown");
    int64_t t0 = jpub_now_us();
    jpub_join_if_done(1);
    debug_log(JPUB_TAG " shutdown joined=1 wait_ms=%lld\n", (long long)((jpub_now_us() - t0) / 1000));
}

int      mx68k_joyportu_usb_is_enabled(void) { return atomic_load(&s_enabled); }
int      mx68k_joyportu_usb_state(void)      { return atomic_load(&s_state); }
uint32_t mx68k_joyportu_usb_generation(void) { return atomic_load(&s_gen); }
uint8_t  mx68k_joyportu_usb_cache_a(void)    { return atomic_load_explicit(&s_cache_a, memory_order_acquire); }
uint8_t  mx68k_joyportu_usb_cache_b(void)    { return atomic_load_explicit(&s_cache_b, memory_order_acquire); }
uint8_t  mx68k_joyportu_usb_cache_c(void)    { return atomic_load_explicit(&s_cache_c, memory_order_acquire); }

int mx68k_joyportu_usb_send_wait_ack(uint8_t b, int timeout_ms, uint32_t* rtt_us)
{
    if (rtt_us) *rtt_us = 0;
    if (atomic_load(&s_state) != MX68K_JPU_ST_READY) return MX68K_JPU_TX_NOTCONN;
    int64_t t0 = jpub_now_us();
    int64_t deadline = t0 + (int64_t)timeout_ms * 1000;

    pthread_mutex_lock(&s_ack_mu);
    if (s_disconnected) { pthread_mutex_unlock(&s_ack_mu); return MX68K_JPU_TX_IOERR; }
    s_pending = 1;
    uint64_t s0 = s_ack_seq;
    pthread_mutex_unlock(&s_ack_mu);

    int wr;
    pthread_mutex_lock(&s_fd_mu);
    if (s_fd < 0) wr = 1;
    else          wr = jpub_send_byte(s_fd, b, deadline, 0);
    pthread_mutex_unlock(&s_fd_mu);
    if (wr != 0) {
        pthread_mutex_lock(&s_ack_mu);
        s_pending = 0;
        pthread_mutex_unlock(&s_ack_mu);
        if (wr == 1) return MX68K_JPU_TX_NOTCONN;
        return (wr == JPUB_IO_TIMEOUT) ? MX68K_JPU_TX_TXTIMEOUT : MX68K_JPU_TX_IOERR;
    }

    pthread_mutex_lock(&s_ack_mu);
    while (s_ack_seq == s0 && !s_disconnected) {
        int64_t rem = deadline - jpub_now_us();
        if (rem <= 0) break; /* M3 */
        struct timespec rts = { (time_t)(rem / 1000000), (long)((rem % 1000000) * 1000) };
        pthread_cond_timedwait_relative_np(&s_ack_cv, &s_ack_mu, &rts);
    }
    int got  = (s_ack_seq != s0);
    int disc = s_disconnected;
    s_pending = 0;
    pthread_mutex_unlock(&s_ack_mu);
    if (got) {
        if (rtt_us) *rtt_us = (uint32_t)(jpub_now_us() - t0);
        return MX68K_JPU_TX_OK;
    }
    return disc ? MX68K_JPU_TX_IOERR : MX68K_JPU_TX_TIMEOUT;
}

/* ---- COMMAND モードの送受信(P1221)。応答は「直前の要求への応答」として順序だけで対応づける ---- */

int mx68k_joyportu_usb_mode(void) { return atomic_load(&s_mode); }

/* 送信だけ(共通部)。deadline は送信自体の上限 */
static int jpub_cmd_tx(uint8_t b, int64_t deadline)
{
    int wr;
#if defined(MX68K_JOYPORTU_SELFTEST)
    pthread_mutex_lock(&s_test_tx_mu);
    int ti = s_test_tx_n < JPUB_TEST_TX_MAX ? s_test_tx_n++ : -1;
    if (ti >= 0) { s_test_tx[ti].b = b; s_test_tx[ti].t1 = 0; s_test_tx[ti].t0 = jpub_now_us(); }
    pthread_mutex_unlock(&s_test_tx_mu);
#endif
    pthread_mutex_lock(&s_fd_mu);
    if (s_fd < 0) wr = 1;
    else          wr = jpub_send_byte(s_fd, b, deadline, 0);
    pthread_mutex_unlock(&s_fd_mu);
#if defined(MX68K_JOYPORTU_SELFTEST)
    pthread_mutex_lock(&s_test_tx_mu);
    if (ti >= 0) s_test_tx[ti].t1 = jpub_now_us();
    pthread_mutex_unlock(&s_test_tx_mu);
#endif
    if (wr == 0) return MX68K_JPU_TX_OK;
    if (wr == 1) return MX68K_JPU_TX_NOTCONN;
    return (wr == JPUB_IO_TIMEOUT) ? MX68K_JPU_TX_TXTIMEOUT : MX68K_JPU_TX_IOERR;
}

/* 送信の前の確認。s_ack_mu を取った状態で呼ぶ */
static int jpub_cmd_precheck_locked(void)
{
    if (s_disconnected) return MX68K_JPU_TX_IOERR;
    if (s_ring_ovf)     return MX68K_JPU_TX_OVERFLOW;
    return MX68K_JPU_TX_OK;
}

/* 直前の送信が応答の無いものだったら、それが戻ってから JPUB_CMD_GAP_US たつまで待つ(ロックは取らずに待つ)。
 * 応答の無い1バイトの直後に次を続けると、装置が挿し直すまで応答しなくなる記録がある。
 * 参照実装は書込みごとに送り終わりを待つ(XEiJ+t:PPI.java:394 の設定と jSerialComm の tcdrain)が、
 * tcdrain は時間の上限が無いので、ここでは時間で空ける。待ちは最大 JPUB_CMD_GAP_US(時刻が戻っても超えない) */
static void jpub_cmd_gap(void)
{
    int64_t last = atomic_load(&s_nr_last_us);
    uint32_t waited = 0;
    int h = -1;
    if (last != 0) { /* M32 */
        int64_t t = jpub_now_us();
        int64_t el = t - last;
        h = el < 50 ? 0 : el < 200 ? 1 : el < 1000 ? 2 : 3;
        int64_t remain = JPUB_CMD_GAP_US - el;
        if (remain > JPUB_CMD_GAP_US) remain = JPUB_CMD_GAP_US;
        if (remain > 0) {
            int64_t dl = t + remain;
            for (;;) {
                int64_t rem = dl - jpub_now_us();
                if (rem <= 0 || rem > remain) break;
                if (rem > 500) usleep((useconds_t)(rem - 300));   /* 終わりは時刻を見直す */
            }
            waited = (uint32_t)(jpub_now_us() - t);
        }
    }
    pthread_mutex_lock(&s_ack_mu);
    s_gap_last_us = waited;
    if (h >= 0) s_gap_hist[h]++;
    if (waited) {
        s_gap_wait_n++;
        s_gap_wait_us += waited;
        if (waited > s_gap_wait_max_us) s_gap_wait_max_us = waited;
    }
    pthread_mutex_unlock(&s_ack_mu);
}

static void jpub_note_send(int64_t t)
{
    pthread_mutex_lock(&s_ack_mu);
    s_last_send_us = t;
    pthread_mutex_unlock(&s_ack_mu);
}

int mx68k_joyportu_usb_cmd_send(uint8_t b, int timeout_ms)
{
    if (atomic_load(&s_state) != MX68K_JPU_ST_READY) return MX68K_JPU_TX_NOTCONN;
    jpub_cmd_gap(); /* M33 */
    pthread_mutex_lock(&s_ack_mu);
    int rc = jpub_cmd_precheck_locked();
    pthread_mutex_unlock(&s_ack_mu);
    if (rc != MX68K_JPU_TX_OK) return rc;
    int64_t t0 = jpub_now_us();
    jpub_note_send(t0);
    rc = jpub_cmd_tx(b, t0 + (int64_t)timeout_ms * 1000);
    if (rc != MX68K_JPU_TX_OK) return rc;
    atomic_store(&s_nr_last_us, jpub_now_us());
    pthread_mutex_lock(&s_ack_mu);
    s_send_nr++;
    pthread_mutex_unlock(&s_ack_mu);
    return rc;
}

int mx68k_joyportu_usb_cmd_recv(uint8_t* buf, int n, int64_t timeout_us, int* got)
{
    int64_t deadline = jpub_now_us() + timeout_us;
    int k = 0, disc, ovf;
    pthread_mutex_lock(&s_ack_mu);
    for (;;) {
        while (k < n && s_ring_n > 0) {
            buf[k++] = s_ring[s_ring_head];
            s_ring_head = (s_ring_head + 1) % JPUB_RING_SIZE;
            s_ring_n--;
        }
        if (k >= n || s_disconnected || s_ring_ovf) break;
        int64_t rem = deadline - jpub_now_us();
        if (rem <= 0) break; /* M27 */
        struct timespec rts = { (time_t)(rem / 1000000), (long)((rem % 1000000) * 1000) };
        pthread_cond_timedwait_relative_np(&s_ack_cv, &s_ack_mu, &rts);
    }
    disc = s_disconnected;
    ovf  = s_ring_ovf;
    pthread_mutex_unlock(&s_ack_mu);
    if (got) *got = k;
    if (k >= n) return MX68K_JPU_TX_OK;
    return disc ? MX68K_JPU_TX_IOERR : ovf ? MX68K_JPU_TX_OVERFLOW : MX68K_JPU_TX_TIMEOUT;
}

int mx68k_joyportu_usb_cmd_request(uint8_t b, uint8_t* resp, int timeout_ms, uint32_t* rtt_us)
{
    if (rtt_us) *rtt_us = 0;
    if (atomic_load(&s_state) != MX68K_JPU_ST_READY) return MX68K_JPU_TX_NOTCONN;
    /* 順序: 待ち → 切断の確認と余りの破棄(待ちの間に届いた分も捨てる) → t0 → 送信 */
    jpub_cmd_gap();
    pthread_mutex_lock(&s_ack_mu);
    int rc = jpub_cmd_precheck_locked();
    if (rc == MX68K_JPU_TX_OK && s_ring_n > 0) {   /* 残りは前の応答の余り。今回の応答と取り違えない */
        s_cmd_stray += (uint64_t)s_ring_n;
        s_ring_n = 0; /* M29 */
    }
    pthread_mutex_unlock(&s_ack_mu);
    if (rc != MX68K_JPU_TX_OK) return rc;
    int64_t t0 = jpub_now_us();
    int64_t deadline = t0 + (int64_t)timeout_ms * 1000;
    jpub_note_send(t0);
    rc = jpub_cmd_tx(b, deadline);
    if (rc == MX68K_JPU_TX_OK) rc = mx68k_joyportu_usb_cmd_recv(resp, 1, deadline - jpub_now_us(), NULL);
    if (rtt_us) *rtt_us = (uint32_t)(jpub_now_us() - t0);
    if (rc == MX68K_JPU_TX_OK) atomic_store(&s_nr_last_us, 0);   /* 応答が来た=次は待たない */
    return rc;
}

int mx68k_joyportu_usb_cmd_probe(void)
{
    int no = 0;
    pthread_mutex_lock(&s_ack_mu);
    int expect = MX68K_JPU_ST_READY;
    if (!s_disconnected && atomic_compare_exchange_strong(&s_state, &expect, MX68K_JPU_ST_PROBING)) { /* M36 */
        no = ++s_probe_n;
        s_probe_t0 = s_last_send_us;
        s_probe_rx = 1;
        s_late_n = 0;
        int64_t t = jpub_now_us();                /* 打ち切りと入れ替えの間に輪へ入った分。時刻は移した時 */
        while (s_ring_n > 0) {
            s_late[s_late_n].t = t;
            s_late[s_late_n++].v = s_ring[s_ring_head];
            s_ring_head = (s_ring_head + 1) % JPUB_RING_SIZE;
            s_ring_n--;
        }
        atomic_store(&s_probe_req, 1);
    }
    pthread_mutex_unlock(&s_ack_mu);
    return no;
}

void mx68k_joyportu_usb_get_cmd_stats(mx68k_jpu_cmd_stats* o)
{
    if (!o) return;
    int64_t now = jpub_now_us();
    pthread_mutex_lock(&s_ack_mu);
    o->stray    = s_cmd_stray;
    o->overflow = s_cmd_overflow;
    o->ring_now = (uint32_t)s_ring_n;
    o->send_nr         = s_send_nr;
    o->gap_wait_n      = s_gap_wait_n;
    o->gap_wait_us     = s_gap_wait_us;
    o->gap_wait_max_us = s_gap_wait_max_us;
    o->gap_last_us     = s_gap_last_us;
    memcpy(o->gap_hist, s_gap_hist, sizeof(o->gap_hist));
    o->last_send_us = s_last_send_us;
    o->ready_us     = s_ready_us;
    o->wake_late_us = 0;
    o->wake_n       = 0;
    for (uint32_t i = 0; i < JPUB_WAKE_MAX && i < s_wake_n; i++) {
        if (now - s_wake[i].t > 1000000) continue;
        o->wake_n++;
        if (s_wake[i].late > o->wake_late_us) o->wake_late_us = s_wake[i].late;
    }
    o->late      = s_pv_late;
    o->lost      = s_pv_lost;
    o->reopen_ok = s_pv_reopen;
    o->gave_up   = s_pv_gave_up;
    o->probe_us  = s_pv_us;
    o->probe_end = atomic_load(&s_probe_end);
    pthread_mutex_unlock(&s_ack_mu);
}

void mx68k_joyportu_usb_get_stats(mx68k_jpu_usb_stats* o)
{
    if (!o) return;
    memset(o, 0, sizeof(*o));
    o->gen = atomic_load(&s_gen);
    o->state = atomic_load(&s_state);
    o->rx_total = atomic_load(&s_rx_total);
    o->rx_a = atomic_load(&s_rx_a);
    o->rx_b = atomic_load(&s_rx_b);
    o->rx_c = atomic_load(&s_rx_c);
    o->rx_ack = atomic_load(&s_rx_ack);
    o->rx_mode = atomic_load(&s_rx_mode);
    o->rx_unknown = atomic_load(&s_rx_unk);
    o->rx_version = atomic_load(&s_rx_ver);
    o->rx_echo = atomic_load(&s_rx_echo);
    o->unsolicited_acks = atomic_load(&s_unsol);
    o->t_last_rx_us = atomic_load(&s_t_last_rx);
    pthread_mutex_lock(&s_info_mu);
    strlcpy(o->dev, s_dev[0] ? s_dev : "-", sizeof(o->dev));
    strlcpy(o->vhex, s_vhex[0] ? s_vhex : "-", sizeof(o->vhex));
    pthread_mutex_unlock(&s_info_mu);
}

int32_t mx68k_joyportu_usb_device_present(void)
{
    int n = jpub_enumerate(NULL, NULL, NULL, 0);
    return (n < 0) ? -1 : (int32_t)n;
}

#if defined(MX68K_JOYPORTU_SELFTEST)
void jpu_usb_selftest_set_path(const char* path)
{
    if (path) strlcpy(s_test_path, path, sizeof(s_test_path));
    else      s_test_path[0] = '\0';
}
void jpu_usb_selftest_hold_teardown(int hold) { atomic_store(&s_hold_td, hold ? 1 : 0); }
int  jpu_usb_selftest_match_vidpid(int vid, int pid) { return jpub_match_vidpid(vid, pid); }
int  jpu_usb_selftest_pick(int ncand) { return jpub_pick(ncand); }
int  jpu_usb_selftest_kind(uint8_t b) { return jpub_kind(b); }
int  jpu_usb_selftest_tx_count(void)
{
    pthread_mutex_lock(&s_test_tx_mu);
    int n = s_test_tx_n;
    pthread_mutex_unlock(&s_test_tx_mu);
    return n;
}
int  jpu_usb_selftest_tx_get(int i, jpu_usb_selftest_tx* out)
{
    pthread_mutex_lock(&s_test_tx_mu);
    int ok = (i >= 0 && i < s_test_tx_n);
    if (ok) *out = s_test_tx[i];
    pthread_mutex_unlock(&s_test_tx_mu);
    return ok;
}
void jpu_usb_selftest_drop_ms(int ms) { atomic_store(&s_test_drop_until, jpub_now_us() + (int64_t)ms * 1000); }
void jpu_usb_selftest_reopen_div(int div) { atomic_store(&s_test_reopen_div, div > 0 ? div : 1); }
void jpu_usb_selftest_resume_delay_ms(int ms) { atomic_store(&s_test_resume_delay_ms, ms); }
void jpu_usb_selftest_set_last_nr(int64_t t_us) { atomic_store(&s_nr_last_us, t_us); }
void jpu_usb_selftest_mode_gap_ms(int ms) { atomic_store(&s_test_mode_gap_ms, ms); }
int  jpu_usb_selftest_fd_hupcl(void) { return atomic_load(&s_test_hupcl); }
void jpu_usb_selftest_wait_idle(int timeout_ms)
{
    int64_t dl = jpub_now_us() + (int64_t)timeout_ms * 1000;
    while (atomic_load(&s_running) && jpub_now_us() < dl) usleep(1000);
    jpub_join_if_done(0);
}
#endif

#endif /* X68K_IOS */
