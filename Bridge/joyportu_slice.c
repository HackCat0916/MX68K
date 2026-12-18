/* ===========================================================================
 *  P1196: じょいぽーとU君 診断スライス(使い捨て診断)[P1196-JPU-SLICE]
 * ---------------------------------------------------------------------------
 *  段階(.mx68k_cycles/P1196_plan.md「装置状態前提表」):
 *   S0 走査 / S1 開設 / pre 開設直後に溜まっていた受信の記録 / S2 版問合せ 0x76 →7バイト /
 *   S3 モード指定 0x31 → エコー0x31 / Q 静穏窓(P1198、受信のみ600ms)/ P1 相1 0x00 → ACK 0x3F + 観測 /
 *   P2 相2 0x4A → ACK 0x3F + 観測 / 閉鎖(どの段で止まっても必ず通る)
 *  MX68K_JOYPORTU_SLICE="v" のときは S2 の後に 500ms の余剰受信窓を置いて閉鎖へ進む
 *  (0x31 以降は送らない)。
 *  受信は読み捨てない: 相ごとの区間(送信直後〜観測窓の終わり)に届いたバイトは、ACK待ちの
 *  間に届いたものも含めて、到着順位・相内の相対時刻つきで全部記録する。
 *  実装は MX 独自(参照したのは装置とやり取りするバイト列の並びだけ)。
 *  IOKit 走査・termios・poll の処理は Bridge/floppyu_usb_transport.c と同じ考え方を
 *  このファイル内に独立して持つ(ふろっぴU君側のコードには依存しない)。
 * =========================================================================== */

#include "joyportu_slice.h"

#include <stdlib.h>
#include <string.h>

extern void debug_log(const char* fmt, ...);          /* Bridge/EmulatorBridge.c で定義 */
extern void mx68k_debug_log_force_on(void);            /* 同上(宣言は floppyu_vslice.h にしか無いため自前で宣言) */

#if defined(X68K_IOS)
/* ===========================================================================
 *  iOS: スタブ(IOKit・USB シリアルは使わない。ログも出さない)
 * =========================================================================== */
void mx68k_joyportu_slice_start(void) {}
void mx68k_joyportu_slice_shutdown(void) {}
int  mx68k_joyportu_slice_run_once(const char* path_or_null)
{
    (void)path_or_null;
    return MX68K_JPU_RC_UNSUPPORTED;
}

#else  /* macOS */

#include <errno.h>
#include <fcntl.h>
#include <poll.h>
#include <pthread.h>
#include <stdatomic.h>
#include <stdint.h>
#include <stdio.h>
#include <sys/ioctl.h>
#include <termios.h>
#include <time.h>
#include <unistd.h>

#include <CoreFoundation/CoreFoundation.h>
#include <IOKit/IOKitLib.h>
#include <IOKit/serial/IOSerialKeys.h>

#define JPU_TAG            "[P1196-JPU-SLICE]"
#define JPU_ENV_SLICE      "MX68K_JOYPORTU_SLICE"
#define JPU_ENV_LISTEN     "MX68K_JOYPORTU_SLICE_LISTEN_MS"

/* ---- 記号表(P1196_plan.md) ---- */
#define JPU_VID            0x04D8
#define JPU_PID            0xE6B3
#define JPU_DESC_PREFIX    "8255 emulator"
#define JPU_CMD_VERSION    0x76     /* 'v' */
#define JPU_V_REPLY_LEN    7
#define JPU_CMD_NOTIFY     0x31
#define JPU_ACK            0x3F
#define JPU_P1_BYTE        0x00     /* 相1: PortC 上位(リセット直後相当) */
#define JPU_P2_BYTE        0x4A     /* 相2: CW 0x92 の符号 */
#define JPU_STEP_WAIT_MS   500      /* 'v' 応答・エコー待ち */
#define JPU_ACK_WAIT_MS    100      /* 相1/相2 の ACK 待ち */
#define JPU_V_EXTRA_MS     500      /* "v" のときの余剰受信窓 */
/* P1198: エコー後・相1送信前の受信のみの静穏窓(固定定数、環境変数にしない)。初期化バースト(エコー直後の
 * A/B/C通知、XM6t経由の実記録ではエコーの+1ms以内)を相1の数え方から切り離す。600msは、XM6tがエコーから
 * 最初の書込みまであけていた時間(502/551ms)より後に相1を送るための値(P1198_plan.md Q-2b) */
#define JPU_POST_ECHO_MS   600
#define JPU_VALS_MAX       16       /* 要約行の vals= に出す通知の件数上限 */
#define JPU_LISTEN_DEFAULT 1500
#define JPU_LISTEN_MIN     500
#define JPU_LISTEN_MAX     10000
#define JPU_SCAN_RETRY_MS  500
#define JPU_SCAN_TOTAL_MS  5000
#define JPU_POLL_SLICE_MS  50       /* 中断要求を確認する間隔 */
#define JPU_BAUD           B115200
#define JPU_PATH_MAX       256
#define JPU_PROD_MAX       128
#define JPU_MAX_CAND       4
#define JPU_REC_MAX        256      /* 区間あたり記録するバイト数の上限(超過は件数のみ) */
#define JPU_RX_PER_LINE    32

enum { JPU_MODE_OFF = 0, JPU_MODE_ALL = 1, JPU_MODE_V = 2 };

/* I/O の戻り値(負値) */
enum {
    JPU_IO_TIMEOUT = -2,
    JPU_IO_HUP     = -3,
    JPU_IO_EIO     = -4,
    JPU_IO_EOF     = -5,
    JPU_IO_ABORT   = -6,
};

static _Atomic int s_abort    = 0;
static _Atomic int s_started  = 0;
static _Atomic int s_joinable = 0;
static pthread_t   s_thread;
#if defined(MX68K_JOYPORTU_SLICE_SELFTEST)
static char        s_test_path[JPU_PATH_MAX];   /* pthread_create 前に書き、スレッド内で読むだけ */
#endif

static int jpu_env_mode(void)
{
    const char* v = getenv(JPU_ENV_SLICE);
    if (v == NULL) return JPU_MODE_OFF;
    if (strcmp(v, "1") == 0) return JPU_MODE_ALL;
    if (strcmp(v, "v") == 0) return JPU_MODE_V;
    return JPU_MODE_OFF;
}

static int64_t jpu_now_us(void)
{
    struct timespec ts;
    clock_gettime(CLOCK_MONOTONIC, &ts);
    return (int64_t)ts.tv_sec * 1000000 + ts.tv_nsec / 1000;
}

static int jpu_aborted(void) { return atomic_load(&s_abort) != 0; }

static int jpu_parse_listen(const char* raw)
{
    if (raw == NULL || raw[0] == '\0') return JPU_LISTEN_DEFAULT;
    char* end = NULL;
    errno = 0;
    long v = strtol(raw, &end, 10);
    if (end == raw || *end != '\0' || errno != 0) return JPU_LISTEN_DEFAULT;
    if (v < JPU_LISTEN_MIN || v > JPU_LISTEN_MAX) return JPU_LISTEN_DEFAULT;
    return (int)v;
}

static int jpu_match_vidpid(int vid, int pid) { return vid == JPU_VID && pid == JPU_PID; }

/* 候補数から結論: 0=not_found / 1=ok / 2=multiple */
static int jpu_pick(int ncand) { return ncand <= 0 ? 0 : (ncand == 1 ? 1 : 2); }

/* 製品文字列の照合: 取得できなければ照合せず続行(1)、取得できて前方一致しなければ 0 */
static int jpu_desc_ok(const char* product)
{
    if (product == NULL || product[0] == '\0') return 1;
    return strncmp(product, JPU_DESC_PREFIX, strlen(JPU_DESC_PREFIX)) == 0;
}

static const char* jpu_reason(int io)
{
    switch (io) {
    case JPU_IO_TIMEOUT: return "timeout";
    case JPU_IO_HUP:     return "hup";
    case JPU_IO_EIO:     return "eio";
    case JPU_IO_EOF:     return "eof";
    case JPU_IO_ABORT:   return "aborted";
    default:             return "unknown";
    }
}

/* 切断・I/Oエラーを検出したら直ちにその理由を返して中止させる(M8 の変異点) */
static int jpu_link_down(int reason) { return reason; }

/* ---- 受信の記録 ---- */
enum { K_A = 0, K_B, K_C, K_ACK, K_MODE, K_UNK, K_RAW, K_N };
#define JPU_CLASSIFY    1
#define JPU_NO_CLASSIFY 0

typedef struct { uint8_t v; int64_t rel_us; } jpu_ent;

typedef struct {
    const char* name;
    int      classify;        /* 0 なら分類せず K_RAW に数える('v' 応答・エコー区間など) */
    int64_t  t0;              /* 区間の起点(送信完了時刻) */
    jpu_ent  ent[JPU_REC_MAX];
    int      kept;
    int      total;
    int      hist[K_N];
    int      ack_pos;         /* 区間内で最初の 0x3F の順位(1始まり)、無ければ -1 */
    int64_t  ack_us;
    int      notify_before_ack;
    int      notify_after_ack;
    int      nv_n;                    /* P1198: 区間内の通知(A/B/C)の件数(vals= 用、上限 JPU_VALS_MAX まで保持) */
    uint8_t  nv_kind[JPU_VALS_MAX];
    uint8_t  nv_val[JPU_VALS_MAX];
    int64_t  first_us, last_us;
} jpu_rec;

static void jpu_rec_init(jpu_rec* r, const char* name, int classify)
{
    memset(r, 0, sizeof(*r));
    r->name = name;
    r->classify = classify;
    r->t0 = jpu_now_us();
    r->ack_pos = -1;
    r->ack_us = -1;
    r->first_us = -1;
    r->last_us = -1;
}

/* 通知の分類(記号表): A=(b&0x90)==0x80 / B=(b&0x90)==0x90 / C=b<=0x0F、ほかに ACK・モード値・未知 */
static int jpu_kind(uint8_t b)
{
    if (b == JPU_ACK) return K_ACK;
    if (b == JPU_CMD_NOTIFY) return K_MODE;
    if ((b & 0x90) == 0x80) return K_A;
    if ((b & 0x90) == 0x90) return K_B;
    if (b <= 0x0F) return K_C;
    return K_UNK;
}

static void jpu_rec_add(jpu_rec* r, uint8_t b, int64_t t_us)
{
    int64_t rel = t_us - r->t0;
    r->total++;
    if (r->kept < JPU_REC_MAX) {
        r->ent[r->kept].v = b;
        r->ent[r->kept].rel_us = rel;
        r->kept++;
    }
    if (r->first_us < 0) r->first_us = rel;
    r->last_us = rel;
    if (!r->classify) { r->hist[K_RAW]++; return; }
    int k = jpu_kind(b);
    r->hist[k]++;
    if (k == K_ACK) {
        if (r->ack_pos < 0) { r->ack_pos = r->total; r->ack_us = rel; }
    } else if (k == K_A || k == K_B || k == K_C) {
        if (r->ack_pos < 0) r->notify_before_ack++;
        else                r->notify_after_ack++;
        if (r->nv_n < JPU_VALS_MAX) {
            r->nv_kind[r->nv_n] = (uint8_t)k;
            r->nv_val[r->nv_n] = b;
        }
        r->nv_n++;
    }
}

/* P1198: 通知を「種別:ワイヤ値/復号値」で到着順に(例 A:CF/DF,B:FF/FF,C:00/00)。空なら "-"。
 * 復号は A=ワイヤ|0x10(bit4を1へ戻す)、B=ワイヤのまま、C=ワイヤ<<4(上位4bit)。上限超過は ",+N" */
static void jpu_vals(char* out, size_t outsz, const jpu_rec* r)
{
    size_t o = 0;
    out[0] = '\0';
    int shown = r->nv_n < JPU_VALS_MAX ? r->nv_n : JPU_VALS_MAX;
    for (int i = 0; i < shown && o + 12 < outsz; i++) {
        uint8_t w = r->nv_val[i];
        char kc;
        uint8_t d;
        switch (r->nv_kind[i]) {
        case K_A: kc = 'A'; d = (uint8_t)(w | 0x10); break;
        case K_B: kc = 'B'; d = w; break;
        default:  kc = 'C'; d = (uint8_t)(w << 4); break;
        }
        o += (size_t)snprintf(out + o, outsz - o, "%s%c:%02X/%02X", o ? "," : "", kc, w, d);
    }
    if (r->nv_n > shown && o + 8 < outsz) snprintf(out + o, outsz - o, ",+%d", r->nv_n - shown);
    if (out[0] == '\0') snprintf(out, outsz, "-");
}

/* 連続16進(区切り無し)。空なら "-" */
static void jpu_hex(char* out, size_t outsz, const jpu_rec* r, int from, int to)
{
    size_t o = 0;
    out[0] = '\0';
    for (int i = from; i < to && i < r->kept && o + 3 < outsz; i++) {
        o += (size_t)snprintf(out + o, outsz - o, "%02X", r->ent[i].v);
    }
    if (o == 0) snprintf(out, outsz, "-");
}

static void jpu_ascii(char* out, size_t outsz, const jpu_rec* r)
{
    size_t o = 0;
    for (int i = 0; i < r->kept && o + 1 < outsz; i++) {
        uint8_t c = r->ent[i].v;
        out[o++] = (c >= 0x20 && c <= 0x7E) ? (char)c : '.';
    }
    out[o] = '\0';
    if (o == 0) snprintf(out, outsz, "-");
}

/* rx 行: "<区間> rx [i-j] 順位:値@相対µs ..."(1行最大32バイト) */
static void jpu_rec_dump(const jpu_rec* r)
{
    for (int i = 0; i < r->kept; i += JPU_RX_PER_LINE) {
        char line[JPU_RX_PER_LINE * 24 + 8];
        size_t o = 0;
        int end = i + JPU_RX_PER_LINE < r->kept ? i + JPU_RX_PER_LINE : r->kept;
        line[0] = '\0';
        for (int j = i; j < end && o + 24 < sizeof(line); j++) {
            o += (size_t)snprintf(line + o, sizeof(line) - o, "%s%d:%02X@%lld",
                                  o ? " " : "", j + 1, r->ent[j].v, (long long)r->ent[j].rel_us);
        }
        debug_log(JPU_TAG " %s rx [%d-%d] %s\n", r->name, i + 1, end, line);
    }
    if (r->total > r->kept) {
        debug_log(JPU_TAG " %s rx_overflow kept=%d total=%d\n", r->name, r->kept, r->total);
    }
}

static void jpu_rec_summary(const jpu_rec* r, const char* label, int listen_ms, const char* env_raw)
{
    char vals[JPU_VALS_MAX * 12 + 16];
    jpu_vals(vals, sizeof(vals), r);   /* P1198 */
    debug_log(JPU_TAG " %s rx_total=%d a=%d b=%d c=%d ack=%d mode=%d unknown=%d ack_pos=%d"
              " notify_before_ack=%d notify_after_ack=%d vals=%s first_us=%lld last_us=%lld listen_ms=%d env=%s\n",
              label, r->total, r->hist[K_A], r->hist[K_B], r->hist[K_C], r->hist[K_ACK],
              r->hist[K_MODE], r->hist[K_UNK], r->ack_pos, r->notify_before_ack, r->notify_after_ack, vals,
              (long long)r->first_us, (long long)r->last_us, listen_ms, env_raw ? env_raw : "(null)");
}

/* ---- 低水準 I/O ---- */

/* fd が読めるか、時刻到達・切断・中断まで待つ。戻り: 1=読める / 0=時刻到達 / 負=JPU_IO_* */
static int jpu_wait_rx(int fd, int64_t deadline_us)
{
    for (;;) {
        if (jpu_aborted()) return JPU_IO_ABORT;
        int64_t rem = deadline_us - jpu_now_us();
        if (rem <= 0) return 0;
        int ms = (int)((rem + 999) / 1000);
        if (ms > JPU_POLL_SLICE_MS) ms = JPU_POLL_SLICE_MS;
        struct pollfd pf = { fd, POLLIN, 0 };
        int pr = poll(&pf, 1, ms);
        if (pr < 0) {
            if (errno == EINTR) continue;
            int d = jpu_link_down(JPU_IO_EIO);
            if (d) return d;
            continue;
        }
        if (pr == 0) continue;
        if (pf.revents & POLLIN) return 1;   /* 切断か否かは read の結果で決める */
        if (pf.revents & (POLLHUP | POLLERR | POLLNVAL)) {
            int d = jpu_link_down((pf.revents & POLLHUP) ? JPU_IO_HUP : JPU_IO_EIO);
            if (d) return d;
        }
    }
}

/* 待たずに1回だけ受信可否を見る(poll の待ち時間0)。戻り: 1=読める / 0=今は無し / 負=JPU_IO_* */
static int jpu_poll_rx_now(int fd)
{
    for (;;) {
        struct pollfd pf = { fd, POLLIN, 0 };
        int pr = poll(&pf, 1, 0);
        if (pr < 0) {
            if (errno == EINTR) continue;
            return jpu_link_down(JPU_IO_EIO);
        }
        if (pr == 0) return 0;
        if (pf.revents & POLLIN) return 1;
        if (pf.revents & (POLLHUP | POLLERR | POLLNVAL)) {
            return jpu_link_down((pf.revents & POLLHUP) ? JPU_IO_HUP : JPU_IO_EIO);
        }
        return 0;
    }
}

/* ★必ず poll で POLLIN を確かめてから呼ぶこと。VMIN=0/VTIME=0 の tty は、データが無いと
 * read が 0 を返す(EAGAIN にならない)ため、POLLIN 確認なしの 0 はハングアップと区別できない。
 * POLLIN 確認後の read()==0 はハングアップ扱い(Bridge/floppyu_usb_transport.c の read 規約と同じ)。
 * 戻り: >0 受信数 / 0 今は無し(EAGAIN・EINTR) / 負=JPU_IO_* */
static int jpu_read_some(int fd, uint8_t* buf, size_t max)
{
    ssize_t n = read(fd, buf, max);
    if (n > 0) return (int)n;
    if (n < 0 && (errno == EAGAIN || errno == EINTR)) return 0;
    return jpu_link_down(n == 0 ? JPU_IO_EOF : JPU_IO_EIO);
}

/* 1バイト送信。O_NONBLOCK のため EAGAIN は POLLOUT で待つ。戻り: 0 / 負=JPU_IO_* */
static int jpu_send_byte(int fd, uint8_t b, int64_t deadline_us)
{
    for (;;) {
        if (jpu_aborted()) return JPU_IO_ABORT;
        ssize_t n = write(fd, &b, 1);
        if (n == 1) return 0;
        if (n < 0 && errno == EINTR) continue;
        if (n < 0 && errno != EAGAIN) {
            int d = jpu_link_down(JPU_IO_EIO);
            if (d) return d;
        }
        int64_t rem = deadline_us - jpu_now_us();
        if (rem <= 0) return JPU_IO_TIMEOUT;
        int ms = (int)((rem + 999) / 1000);
        if (ms > JPU_POLL_SLICE_MS) ms = JPU_POLL_SLICE_MS;
        struct pollfd pf = { fd, POLLOUT, 0 };
        int pr = poll(&pf, 1, ms);
        if (pr < 0 && errno != EINTR) {
            int d = jpu_link_down(JPU_IO_EIO);
            if (d) return d;
        }
        if (pr > 0 && (pf.revents & (POLLHUP | POLLERR | POLLNVAL))) {
            int d = jpu_link_down((pf.revents & POLLHUP) ? JPU_IO_HUP : JPU_IO_EIO);
            if (d) return d;
        }
    }
}

/* 区間 r へ記録しながら受信する。
 *  until_n>0: r->total が until_n に達したら 1 を返す(取り過ぎないよう1バイトずつ読む)
 *  stop_byte>=0: そのバイトを受けたら 1 を返す(同上)
 *  どちらも無ければ deadline まで受け続けて 0 を返す。負=JPU_IO_* */
static int jpu_recv(int fd, jpu_rec* r, int64_t deadline_us, int until_n, int stop_byte)
{
    int single = (until_n > 0 || stop_byte >= 0);
    for (;;) {
        if (until_n > 0 && r->total >= until_n) return 1;
        int w = jpu_wait_rx(fd, deadline_us);
        if (w <= 0) return w;
        uint8_t buf[64];
        int n = jpu_read_some(fd, buf, single ? 1 : sizeof(buf));
        if (n < 0) return n;
        int64_t tn = jpu_now_us();
        for (int i = 0; i < n; i++) {
            jpu_rec_add(r, buf[i], tn);
            if (stop_byte >= 0 && buf[i] == (uint8_t)stop_byte) return 1;
        }
    }
}

/* ---- S0 走査(IOKit) ---- */
static int jpu_cf_int(CFTypeRef v, int* out)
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

static int jpu_cf_str(CFTypeRef v, char* out, size_t outsz)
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

/* シリアルサービスから親方向(USB デバイス側)へ属性を探す */
static CFTypeRef jpu_parent_prop(io_object_t svc, CFStringRef key)
{
    return IORegistryEntrySearchCFProperty(svc, kIOServicePlane, key, kCFAllocatorDefault,
                                           kIORegistryIterateRecursively | kIORegistryIterateParents);
}

/* 戻り: 1=1件確定(out にパス) / 0=not_found / 2=multiple / 3=desc_mismatch / JPU_IO_ABORT */
static int jpu_scan(char* out, size_t outsz)
{
    int64_t t0 = jpu_now_us();
    for (int tries = 1; ; tries++) {
        char paths[JPU_MAX_CAND][JPU_PATH_MAX];
        char prods[JPU_MAX_CAND][JPU_PROD_MAX];
        int  cand = 0, serial_total = 0;
        io_iterator_t it = IO_OBJECT_NULL;
        kern_return_t kr = IOServiceGetMatchingServices(kIOMainPortDefault,
                                                        IOServiceMatching(kIOSerialBSDServiceValue), &it);
        if (kr == KERN_SUCCESS) {
            io_object_t svc;
            while ((svc = IOIteratorNext(it)) != IO_OBJECT_NULL) {
                serial_total++;
                int vid = -1, pid = -1;
                int hv = jpu_cf_int(jpu_parent_prop(svc, CFSTR("idVendor")), &vid);
                int hp = jpu_cf_int(jpu_parent_prop(svc, CFSTR("idProduct")), &pid);
                if (hv && hp && jpu_match_vidpid(vid, pid)) {
                    char path[JPU_PATH_MAX];
                    char prod[JPU_PROD_MAX];
                    const char* src = "none";
                    (void)jpu_cf_str(IORegistryEntryCreateCFProperty(svc, CFSTR(kIOCalloutDeviceKey),
                                                                     kCFAllocatorDefault, 0),
                                     path, sizeof(path));
                    if (jpu_cf_str(jpu_parent_prop(svc, CFSTR("USB Product Name")), prod, sizeof(prod))) {
                        src = "usb_product_name";
                    } else if (jpu_cf_str(jpu_parent_prop(svc, CFSTR("kUSBProductString")), prod, sizeof(prod))) {
                        src = "kUSBProductString";
                    }
                    debug_log(JPU_TAG " scan cand path=%s vid=0x%04x pid=0x%04x product=\"%s\" product_src=%s\n",
                              path[0] ? path : "(none)", vid, pid, prod, src);
                    if (path[0]) {
                        if (cand < JPU_MAX_CAND) {
                            strlcpy(paths[cand], path, JPU_PATH_MAX);
                            strlcpy(prods[cand], prod, JPU_PROD_MAX);
                        }
                        cand++;
                    }
                }
                IOObjectRelease(svc);
            }
            IOObjectRelease(it);
        }
        long long el = (long long)((jpu_now_us() - t0) / 1000);
        debug_log(JPU_TAG " scan try=%d kr=%d serial_total=%d cand=%d elapsed_ms=%lld\n",
                  tries, (int)kr, serial_total, cand, el);
        int p = jpu_pick(cand);
        if (p == 2) {
            debug_log(JPU_TAG " scan result=multiple cand=%d\n", cand);
            return 2;
        }
        if (p == 1) {
            if (!jpu_desc_ok(prods[0])) {
                debug_log(JPU_TAG " scan result=desc_mismatch path=%s product=\"%s\" expect_prefix=\"%s\"\n",
                          paths[0], prods[0], JPU_DESC_PREFIX);
                return 3;
            }
            debug_log(JPU_TAG " scan result=ok path=%s product=\"%s\" desc_checked=%d\n",
                      paths[0], prods[0], prods[0][0] ? 1 : 0);
            strlcpy(out, paths[0], outsz);
            return 1;
        }
        if (jpu_now_us() - t0 >= (int64_t)JPU_SCAN_TOTAL_MS * 1000) {
            debug_log(JPU_TAG " scan result=not_found tries=%d\n", tries);
            return 0;
        }
        for (int w = 0; w < JPU_SCAN_RETRY_MS; w += JPU_POLL_SLICE_MS) {
            if (jpu_aborted()) return JPU_IO_ABORT;
            usleep(JPU_POLL_SLICE_MS * 1000);
        }
        if (jpu_aborted()) return JPU_IO_ABORT;
    }
}

/* ---- S1 開設 / 閉鎖 ---- */
static int jpu_open(const char* path)
{
    int fd = open(path, O_RDWR | O_NOCTTY | O_NONBLOCK);
    if (fd < 0) {
        debug_log(JPU_TAG " open path=%s fd=-1 errno=%d\n", path, errno);
        return -1;
    }
    if (ioctl(fd, TIOCEXCL) != 0) {
        int e = errno;
        debug_log(JPU_TAG " open path=%s fd=%d excl_rc=-1 excl_errno=%d reason=busy\n", path, fd, e);
        close(fd);
        return -1;
    }
    /* open 直後のモデム線の状態(DTR が既に上がっているかを記録) */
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
        speed_rc = cfsetspeed(&t, JPU_BAUD);
        attr_rc = tcsetattr(fd, TCSANOW, &t);
        struct termios rb;
        if (tcgetattr(fd, &rb) == 0) hupcl = (rb.c_cflag & HUPCL) ? 1 : 0;
    }
    int up_rc = ioctl(fd, TIOCMBIS, &lines);
    int m2_rc = ioctl(fd, TIOCMGET, &m2);

    debug_log(JPU_TAG " open path=%s fd=%d excl_rc=0 modem_open=0x%x modem_open_rc=%d dtr_down_rc=%d"
              " modem_down=0x%x modem_down_rc=%d attr_rc=%d speed_rc=%d hupcl=%d dtr_up_rc=%d"
              " modem_up=0x%x modem_up_rc=%d\n",
              path, fd, m0, m0_rc, down_rc, m1, m1_rc, attr_rc, speed_rc, hupcl, up_rc, m2, m2_rc);
    return fd;
}

static void jpu_close(int fd)
{
    if (fd < 0) {
        debug_log(JPU_TAG " close fd=-1\n");
        return;
    }
    int lines = TIOCM_DTR | TIOCM_RTS;
    int down_rc = ioctl(fd, TIOCMBIC, &lines);
    int m = 0;
    int m_rc = ioctl(fd, TIOCMGET, &m);
    (void)ioctl(fd, TIOCNXCL);
    int crc = close(fd);
    debug_log(JPU_TAG " close fd=%d dtr_down_rc=%d modem=0x%x modem_rc=%d close_rc=%d\n",
              fd, down_rc, m, m_rc, crc);
}

/* ---- 相1/相2: 1バイト送信 → ACK 待ち(100ms) → 観測窓 ----
 * 区間は送信の直後から観測窓の終わりまで。ACK待ちの間の受信もすべて同じ区間へ記録する。
 * ACK が来なくても(送信はここで止めるが)観測窓の終わりまで受信を続ける。
 * 戻り: 1=ACK受信 / 0=ACK無し / 負=JPU_IO_*(送信失敗・切断・中断) */
static int jpu_phase(int fd, jpu_rec* r, const char* name, uint8_t tx, int listen_ms, const char* env_raw)
{
    char label[24];
    int64_t ts = jpu_now_us();
    int wrc = jpu_send_byte(fd, tx, ts + (int64_t)JPU_ACK_WAIT_MS * 1000);
    debug_log(JPU_TAG " %s_tx byte=%02X rc=%d us=%lld\n", name, tx, wrc, (long long)(jpu_now_us() - ts));
    if (wrc < 0) return wrc;

    jpu_rec_init(r, name, JPU_CLASSIFY);
    int64_t ack_dl = r->t0 + (int64_t)JPU_ACK_WAIT_MS * 1000;
    int64_t end = ack_dl;
    int ack = -1;   /* -1=未決 / 1=受信 / 0=タイムアウト */
    int rc = 0;
    for (;;) {
        int64_t now = jpu_now_us();
        if (ack < 0) {
            if (r->ack_pos >= 0) {
                ack = 1;
                debug_log(JPU_TAG " %s_ack rx=%02X pos=%d us=%lld\n", name, JPU_ACK, r->ack_pos,
                          (long long)r->ack_us);
                end = r->t0 + r->ack_us + (int64_t)listen_ms * 1000;
            } else if (now >= ack_dl) {
                ack = 0;
                debug_log(JPU_TAG " %s_ack result=timeout waited_us=%lld\n", name, (long long)(now - r->t0));
                end = now + (int64_t)listen_ms * 1000;
            }
        }
        if (ack >= 0 && now >= end) break;
        int w = jpu_wait_rx(fd, ack < 0 ? ack_dl : end);
        if (w < 0) { rc = w; break; }
        if (w == 0) continue;
        uint8_t buf[64];
        int n = jpu_read_some(fd, buf, sizeof(buf));
        if (n < 0) { rc = n; break; }
        int64_t tn = jpu_now_us();
        for (int i = 0; i < n; i++) {
            jpu_rec_add(r, buf[i], tn); /* M7 */
        }
    }
    jpu_rec_dump(r);
    snprintf(label, sizeof(label), "%s_listen", name);
    jpu_rec_summary(r, label, listen_ms, env_raw);
    if (rc < 0) return rc;
    return ack == 1 ? 1 : 0;
}

static const char* jpu_build(void)
{
#ifdef DEBUG
    return "debug";
#else
    return "release";
#endif
}

int mx68k_joyportu_slice_run_once(const char* path_or_null)
{
    int64_t t_begin = jpu_now_us();
    const char* env = getenv(JPU_ENV_SLICE);
    int v_only = (env != NULL && strcmp(env, "v") == 0);
    const char* lenv = getenv(JPU_ENV_LISTEN);
    int listen_ms = jpu_parse_listen(lenv);
    debug_log(JPU_TAG " begin env=%s mode=%s listen_ms=%d listen_env=%s build=%s path_given=%s\n",
              env ? env : "(null)", v_only ? "v" : "all", listen_ms, lenv ? lenv : "(null)",
              jpu_build(), path_or_null ? path_or_null : "(null)");

    /* 区間ごとの記録(未到達の区間は0件のまま最終行の合計に入る) */
    static jpu_rec r_pre, r_v, r_vx, r_echo, r_post, r_p1, r_p2;   /* スライスは同時に1本しか走らない */
    jpu_rec_init(&r_pre, "pre", JPU_NO_CLASSIFY);
    jpu_rec_init(&r_v, "v", JPU_NO_CLASSIFY);
    jpu_rec_init(&r_vx, "v_extra", JPU_CLASSIFY);
    jpu_rec_init(&r_echo, "echo", JPU_NO_CLASSIFY);
    jpu_rec_init(&r_p1, "p1", JPU_CLASSIFY);
    jpu_rec_init(&r_p2, "p2", JPU_CLASSIFY);
    jpu_rec_init(&r_post, "post_echo", JPU_CLASSIFY);   /* P1198: 分類するが合計では区間名の欄(rx_post_echo)で数える */

    char path[JPU_PATH_MAX];
    const char* stage = "scan";
    const char* reason = "-";
    int pass = 0;
    int fd = -1;
    int r;

    /* S0 走査 */
    if (path_or_null != NULL) {
        strlcpy(path, path_or_null, sizeof(path));
        debug_log(JPU_TAG " scan skipped=path_given path=%s\n", path);
    } else {
        r = jpu_scan(path, sizeof(path));
        if (r != 1) {
            reason = (r == 0) ? "not_found" : (r == 2) ? "multiple" : (r == 3) ? "desc_mismatch" : jpu_reason(r);
            goto out;
        }
    }

    /* S1 開設 */
    stage = "open";
    fd = jpu_open(path);
    if (fd < 0) { reason = "open_failed"; goto out; }

    /* 開設直後に既に届いていたバイト(読み捨てずに記録するだけ) */
    stage = "pre";
    for (;;) {
        int pr = jpu_poll_rx_now(fd);   /* 待たない。読めるときだけ read する */
        if (pr < 0) { reason = jpu_reason(pr); goto out; }
        if (pr == 0) break;
        uint8_t buf[64];
        int n = jpu_read_some(fd, buf, sizeof(buf));
        if (n < 0) { reason = jpu_reason(n); goto out; }
        if (n == 0) break;
        int64_t tn = jpu_now_us();
        for (int i = 0; i < n; i++) jpu_rec_add(&r_pre, buf[i], tn);
    }
    {
        char h[2 * JPU_REC_MAX + 4];
        jpu_hex(h, sizeof(h), &r_pre, 0, r_pre.kept);
        debug_log(JPU_TAG " pre rx_n=%d hex=%s\n", r_pre.total, h);
    }

    /* S2 版問合せ 'v' → 7バイト(読み切るまで分類器へ流さない) */
    stage = "v";
    {
        int64_t ts = jpu_now_us();
        int64_t dl = ts + (int64_t)JPU_STEP_WAIT_MS * 1000;
        int w = jpu_send_byte(fd, JPU_CMD_VERSION, dl);
        if (w < 0) {
            debug_log(JPU_TAG " v tx=%02X rc=%d\n", JPU_CMD_VERSION, w);
            reason = (w == JPU_IO_TIMEOUT) ? "tx_timeout" : jpu_reason(w);
            goto out;
        }
        r_v.t0 = jpu_now_us();
        r = jpu_recv(fd, &r_v, dl, JPU_V_REPLY_LEN, -1);
        char h[2 * JPU_REC_MAX + 4], a[JPU_REC_MAX + 4];
        jpu_hex(h, sizeof(h), &r_v, 0, r_v.kept);
        jpu_ascii(a, sizeof(a), &r_v);
        debug_log(JPU_TAG " v tx=%02X result=%s rx_n=%d hex=%s ascii=%s us=%lld\n",
                  JPU_CMD_VERSION, r == 1 ? "ok" : (r == 0 ? "timeout" : jpu_reason(r)),
                  r_v.total, h, a, (long long)r_v.last_us);
        if (r < 0)  { reason = jpu_reason(r); goto out; }
        if (r == 0) { reason = "timeout"; goto out; }
    }

    if (v_only) goto v_tail; /* M9 */

    /* S3 モード指定 0x31 → エコー0x31(エコー前に届いたバイトも全部記録) */
    stage = "echo";
    {
        int64_t ts = jpu_now_us();
        int64_t dl = ts + (int64_t)JPU_STEP_WAIT_MS * 1000;
        int w = jpu_send_byte(fd, JPU_CMD_NOTIFY, dl);
        if (w < 0) {
            debug_log(JPU_TAG " echo tx=%02X rc=%d\n", JPU_CMD_NOTIFY, w);
            reason = (w == JPU_IO_TIMEOUT) ? "tx_timeout" : jpu_reason(w);
            goto out;
        }
        r_echo.t0 = jpu_now_us();
        r = jpu_recv(fd, &r_echo, dl, 0, JPU_CMD_NOTIFY);
        int pre_n = (r == 1) ? r_echo.total - 1 : r_echo.total;
        char h[2 * JPU_REC_MAX + 4];
        jpu_hex(h, sizeof(h), &r_echo, 0, pre_n);
        debug_log(JPU_TAG " echo tx=%02X result=%s val=%s us=%lld pre_n=%d pre=%s\n",
                  JPU_CMD_NOTIFY, r == 1 ? "ok" : (r == 0 ? "timeout" : jpu_reason(r)),
                  r == 1 ? "31" : "-", (long long)r_echo.last_us, pre_n, h);
        if (r_echo.kept > 0) jpu_rec_dump(&r_echo);
        if (r < 0)  { reason = jpu_reason(r); goto out; }
        if (r == 0) { reason = "timeout"; goto out; }
    }

    /* P1198: エコー後の静穏窓(受信のみ、送信なし)。期限到達で jpu_recv が 0 を返すのは正常、エラーは負のみ */
    stage = "post_echo";
    {
        int64_t echo_abs = r_echo.t0 + (r_echo.last_us > 0 ? r_echo.last_us : 0);   /* エコーを受けた時刻 */
        r_post.t0 = jpu_now_us();   /* rx 行の相対µsを静穏窓の開始(=エコー受信直後)基準にする */
        r = jpu_recv(fd, &r_post, r_post.t0 + (int64_t)JPU_POST_ECHO_MS * 1000, 0, -1);
        int64_t t_exit = jpu_now_us();
        char vals[JPU_VALS_MAX * 12 + 16];
        jpu_vals(vals, sizeof(vals), &r_post);
        debug_log(JPU_TAG " post_echo rx_total=%d a=%d b=%d c=%d ack=%d mode=%d unknown=%d vals=%s window_ms=%d"
                  " elapsed_us=%lld t_end_us=%lld first_us=%lld last_us=%lld\n",
                  r_post.total, r_post.hist[K_A], r_post.hist[K_B], r_post.hist[K_C], r_post.hist[K_ACK],
                  r_post.hist[K_MODE], r_post.hist[K_UNK], vals, JPU_POST_ECHO_MS,
                  (long long)(t_exit - r_post.t0), (long long)(t_exit - echo_abs),
                  (long long)r_post.first_us, (long long)r_post.last_us);
        jpu_rec_dump(&r_post);
        if (r < 0) { reason = jpu_reason(r); goto out; }
    }

    /* P1 相1 */
    stage = "p1";
    r = jpu_phase(fd, &r_p1, "p1", JPU_P1_BYTE, listen_ms, lenv);
    if (r < 0) { reason = (r == JPU_IO_TIMEOUT) ? "tx_timeout" : jpu_reason(r); goto out; }
    if (r == 0) { stage = "p1_ack"; reason = "no_ack"; goto out; } /* M5 */

    /* P2 相2 */
    stage = "p2";
    r = jpu_phase(fd, &r_p2, "p2", JPU_P2_BYTE, listen_ms, lenv);
    if (r < 0) { reason = (r == JPU_IO_TIMEOUT) ? "tx_timeout" : jpu_reason(r); goto out; }
    if (r == 0) { stage = "p2_ack"; reason = "no_ack"; goto out; }

    stage = "done";
    pass = 1;
    goto out;

v_tail:
    /* 'v' 相のみ: 7バイト目より後に来る余剰バイトを 500ms 記録してから閉鎖へ */
    stage = "v_extra";
    r_vx.t0 = jpu_now_us();
    r = jpu_recv(fd, &r_vx, r_vx.t0 + (int64_t)JPU_V_EXTRA_MS * 1000, 0, -1);
    {
        char h[2 * JPU_REC_MAX + 4];
        jpu_hex(h, sizeof(h), &r_vx, 0, r_vx.kept);
        /* hex= は全相実行の echo 行の pre= と同じ書式(H-D1c の比較用) */
        char vals[JPU_VALS_MAX * 12 + 16];
        jpu_vals(vals, sizeof(vals), &r_vx);   /* P1198 */
        debug_log(JPU_TAG " v_extra rx_n=%d hex=%s window_ms=%d a=%d b=%d c=%d ack=%d mode=%d unknown=%d vals=%s\n",
                  r_vx.total, h, JPU_V_EXTRA_MS, r_vx.hist[K_A], r_vx.hist[K_B], r_vx.hist[K_C],
                  r_vx.hist[K_ACK], r_vx.hist[K_MODE], r_vx.hist[K_UNK], vals);
        jpu_rec_dump(&r_vx);
    }
    if (r < 0) { reason = jpu_reason(r); goto out; }
    stage = "done";
    pass = 1;

out:
    /* 閉鎖(どの段で止まっても必ず通る) */
    jpu_close(fd);
    int aborted = jpu_aborted();
    if (aborted) { pass = 0; reason = "aborted"; }

    /* 合計: 分類しない区間は区間名の欄へ、分類する区間は種別の欄へ */
    const jpu_rec* all[] = { &r_pre, &r_v, &r_echo, &r_vx, &r_p1, &r_p2 };
    int sum[K_N] = { 0 };
    int total_all = 0;
    for (size_t i = 0; i < sizeof(all) / sizeof(all[0]); i++) {
        total_all += all[i]->total;
        if (all[i]->classify) {
            for (int k = 0; k < K_RAW; k++) sum[k] += all[i]->hist[k];
        }
    }
    /* P1198: 静穏窓は分類集計 sum[] へ入れず、区間名の欄(rx_post_echo)だけで数える */
    total_all += r_post.total; /* M11 */
    debug_log(JPU_TAG " result=%s stage=%s reason=%s mode=%s rx_total_all=%d rx_pre=%d rx_v=%d rx_echo=%d"
              " rx_post_echo=%d rx_ack=%d rx_a=%d rx_b=%d rx_c=%d rx_mode=%d rx_unknown=%d total_ms=%lld\n",
              pass ? "pass" : "fail", stage, reason, v_only ? "v" : "all", total_all,
              r_pre.hist[K_RAW], r_v.hist[K_RAW], r_echo.hist[K_RAW], r_post.total,
              sum[K_ACK], sum[K_A], sum[K_B], sum[K_C], sum[K_MODE], sum[K_UNK],
              (long long)((jpu_now_us() - t_begin) / 1000));
    if (aborted) return MX68K_JPU_RC_ABORTED;
    return pass ? MX68K_JPU_RC_PASS : MX68K_JPU_RC_FAIL;
}

static void* jpu_thread_main(void* arg)
{
    (void)arg;
    pthread_setname_np("mx68k.joyportu.slice");
#if defined(MX68K_JOYPORTU_SLICE_SELFTEST)
    mx68k_joyportu_slice_run_once(s_test_path[0] ? s_test_path : NULL);
#else
    mx68k_joyportu_slice_run_once(NULL);
#endif
    return NULL;
}

void mx68k_joyportu_slice_start(void)
{
    if (jpu_env_mode() == JPU_MODE_OFF) return; /* M6 */
    if (atomic_exchange(&s_started, 1)) {
        debug_log(JPU_TAG " skip reason=already_started\n");
        return;
    }
    mx68k_debug_log_force_on();
    int e = pthread_create(&s_thread, NULL, jpu_thread_main, NULL);
    if (e != 0) {
        debug_log(JPU_TAG " skip reason=pthread_create_failed err=%d\n", e);
        return;
    }
    atomic_store(&s_joinable, 1);
}

void mx68k_joyportu_slice_shutdown(void)
{
    if (!atomic_load(&s_joinable)) return;   /* 未起動(OFF 時)はログ0行 */
    atomic_store(&s_abort, 1);
    if (!atomic_exchange(&s_joinable, 0)) return;
    int64_t t0 = jpu_now_us();
    pthread_join(s_thread, NULL);
    debug_log(JPU_TAG " shutdown joined=1 wait_ms=%lld\n", (long long)((jpu_now_us() - t0) / 1000));
}

#if defined(MX68K_JOYPORTU_SLICE_SELFTEST)
int  jpu_selftest_match_vidpid(int vid, int pid) { return jpu_match_vidpid(vid, pid); }
int  jpu_selftest_pick(int ncand)                { return jpu_pick(ncand); }
int  jpu_selftest_desc_ok(const char* product)   { return jpu_desc_ok(product); }
int  jpu_selftest_listen_ms(const char* raw)     { return jpu_parse_listen(raw); }
void jpu_selftest_set_path(const char* path)
{
    if (path) strlcpy(s_test_path, path, sizeof(s_test_path));
    else      s_test_path[0] = '\0';
}
void jpu_selftest_reset(void)
{
    atomic_store(&s_abort, 0);
    atomic_store(&s_started, 0);
    atomic_store(&s_joinable, 0);
}
#endif

#endif /* X68K_IOS */
