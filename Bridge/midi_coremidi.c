/*
 * Bridge/midi_coremidi.c — CoreMIDI 連携層(macOS)
 *
 * P633: 従来 `Core/px68k/x68k/midi_darwin.c` が担っていた「win32api の
 * midiOut* 互換 API を CoreMIDI で実装する」層を Bridge 側へ移設した実装。
 * `midi_darwin.c` は project.pbxproj の Compile Sources から除外され、
 * ファイル自体は Core 無改変のまま残っている(CLAUDE.md の Core File
 * Modification Policy に従い、Core ファイルは 1 バイトも編集しない)。
 * 上流 x11/SDL 層の責務を Bridge へ再実装するのと同じパターン。
 *
 * 移設元: Core/px68k/x68k/midi_darwin.c(全 359 行、kameya 2022/3/27)。
 * 外部から見える 10 個の公開関数 + 受信コールバックの振る舞いは踏襲し、
 * P633 Fix Plan が挙げた 3 点の欠陥のみ修正した:
 *
 *  (1) SysEx 187 バイト以上の無言破棄
 *      移設元は `MIDIPacketListAdd(packetList, sizeof(packetBuf), ...)` に
 *      `MIDBUF_SIZE`=200(win32api/mmsystem.h:49)固定のバッファを渡し、
 *      戻り値(NULL)を検査していなかった。ゲスト側の送信バッファは
 *      `MIDIBUFFERS`=1024(x68k/midi.c:29 `Tx_buff`/`MIDI_EXCVBUF`)まで
 *      使えるため、187 バイト以上の SysEx が空の PacketList のまま
 *      MIDISend() され、実機器へ何も届かなかった。
 *      → ゲスト最大長 1024 バイトを 1 パケットで収容できる容量を確保し、
 *        さらに `MIDIPacketListAdd()` の戻り値を必ず検査して、万一
 *        収まらない場合はチャンク分割して送り切る(無言破棄しない)。
 *
 *  (2) F1/F2/F3 のデータバイト切り捨て
 *      移設元は `(status & 0xf0) == 0xf0` を一律 1 バイト長として扱って
 *      いたため、F1(MTC quarter frame, 2B)・F2(song position pointer, 3B)・
 *      F3(song select, 2B)のデータバイトが落ちていた。送信元である
 *      `midi_data_out()`(x68k/midi.c:388-396)は既に正しい長さで
 *      組み立てているので、誤っていたのは送出側のみ。
 *
 *  (3) CFStringRef のリーク
 *      移設元はデバイス列挙ループ内で取得した CFStringRef を解放せず、
 *      ループ終了後に最後の 1 個だけ CFRelease していた。
 *      → 各周回で確実に解放する。
 *
 * ★P490 の回避コードについて: 移設元の `packetBuf` は `const uint8_t[]` で
 *   read-only セクションに置かれるため、`MIDIPacketListInit()` が書き込んだ
 *   瞬間に SIGBUS になる欠陥があり、P490 は Bridge から `packetList`
 *   ポインタを書込可能バッファへ付け替えて回避していた。本実装は最初から
 *   書込可能な static バッファを自前で所有するため、その回避策は不要
 *   (EmulatorBridge.c 側の extern 宣言・付け替えコードは P633 で削除済み)。
 */

/* CoreMIDI ヘッダは px68k 側ヘッダ(win32api 互換層)より前に置く
 * (移設元 midi_darwin.c:10-12 と同じ順序)。#import + CLANG_ENABLE_MODULES=YES
 * により CoreMIDI.framework が自動リンクされる。 */
#import <CoreMIDI/MIDIServices.h>
#import <CoreMIDI/CoreMIDI.h>
#import <mach/mach_time.h>

#include <stdatomic.h>
#include <stdbool.h>
#include <stdint.h>
#include <string.h>

#include "../Core/px68k/common.h"          /* p6logd() */
#include "../Core/px68k/x68k/midi.h"       /* midiOut* 宣言 / Rx_buff / MIDI_R35 等 */
#include "../Core/px68k/x68k/irqh.h"       /* IRQH_Int() */
#include "px68k_compat.h"                  /* menu_items -> mx68k_menu_items */
#include "midi_shadow.h"                   /* P693: MIDI Viewer 用の送受信カウンタ */
#include "midi_note_shadow.h"              /* P929: MIDI Keyboard Viewer 用のノート状態 */
#include "EmulatorBridge.h"                /* P693: mx68k_midi_get_* の宣言と照合するため */
#include "mt32_bridge.h"                   /* P825: mt32_bridge_send_bytes() */
#include "sc55_bridge.h"                   /* P826: sc55_bridge_send_bytes() */

extern int g_mx68k_frame_num;                /* P1165: 現在のゲストフレーム番号、EmulatorBridge.c で定義 */
extern uint64_t g_mx68k_guest_ns;            /* P1165: 実行済みゲスト時間[ns]、EmulatorBridge.c で定義 */

/* ---- CoreMIDI 側の状態(移設元 midi_darwin.c:20-34 と同じ役割) ----
 * 移設元では非 static のグローバルだったが、外部から参照する利用者は
 * P490 の `packetList` 付け替えのみで、それは本サイクルで削除したため
 * すべてファイルスコープに閉じる。 */
static MIDIClientRef   mid_client   = 0;
static MIDIPortRef     mid_out_port = 0;
static MIDIEndpointRef mid_endpoint = 0;
static MIDIDeviceRef   mid_device   = 0;

static MIDIPortRef     mid_in_port  = 0;
static MIDIEndpointRef mid_source   = 0;

/* `*phmo` へ入れるダミーハンドル(移設元 midi_darwin.c:34,126,192)。
 * HANDLE は `void *`(win32api/windows.h:58)なので const は付けない。 */
static char mid_name[] = "px68k-MIDI";

/* menu_items[8]/[9] の列挙上限(移設元 midi_darwin.c:108,174 の i<8)。 */
#define P633_MIDI_DEV_MAX 8

/* ゲストが 1 メッセージで送りうる最大バイト数。
 * x68k/midi.c:29 `#define MIDIBUFFERS 1024` に由来し、SysEx は
 * `MIDI_Sendexclusive()`(midi.c:227-232)経由で最大この長さになる。 */
#define P633_MIDI_MAX_MSG_BYTES 1024

/* MIDIPacketList 用バッファ。P633_MIDI_MAX_MSG_BYTES のデータに
 * MIDIPacketList/MIDIPacket のヘッダとアライメント調整分を加えても
 * 十分収まる容量(実測上のオーバーヘッドは十数バイト程度)。
 * 容量が足りない場合でも下記 p633_midi_send_bytes() が
 * MIDIPacketListAdd() の戻り値を検査して分割送信へ落とすため、
 * このサイズの見積り誤りが無言破棄に化けることはない。 */
#define P633_MIDI_PKTLIST_BYTES 4096
static uint8_t g_midi_packet_buf[P633_MIDI_PKTLIST_BYTES] __attribute__((aligned(16)));

/* -----------------------------------------------------------------
 *  P693: MIDI Viewer 用カウンタの実体(宣言は Bridge/midi_shadow.h)。
 *  レイアウト隣接事故を避けるため、本ファイル(MIDI 送受信経路そのもの)に
 *  閉じて定義する —— opm_shadow / mercury_opn_shadow と同じ方針。
 * ----------------------------------------------------------------- */
_Atomic(unsigned long long) g_midi_tx_messages = 0;
_Atomic(unsigned long long) g_midi_tx_bytes    = 0;
_Atomic(uint32_t)           g_midi_tx_last     = 0;
_Atomic(unsigned long long) g_midi_rx_messages = 0;
_Atomic(unsigned long long) g_midi_rx_bytes    = 0;
_Atomic(uint32_t)           g_midi_rx_last     = 0;

/* -----------------------------------------------------------------
 *  P929: MIDI Keyboard Viewer 用のノート状態の実体(宣言は Bridge/midi_note_shadow.h)。
 *  P693 のカウンタと同じく、MIDI 送出経路そのものを持つ本ファイルに閉じて定義する。
 * ----------------------------------------------------------------- */
_Atomic(uint8_t) g_midi_note_vel[16][128];

static void
p929_note_clear_channel(int ch)
{
	for (int k = 0; k < 128; k++) {
		atomic_store_explicit(&g_midi_note_vel[ch][k], 0, memory_order_relaxed);
	}
}

void
midi_note_shadow_clear_all(void)
{
	for (int ch = 0; ch < 16; ch++) {
		p929_note_clear_channel(ch);
	}
}

/* 音源全体をリセットする SysEx か。デバイス ID 相当のバイトは機器設定で変わりうるため
 * 比較から外す(mask=0x00 のバイトは任意値を許す)。
 *   GM System On : F0 7E 7F 09 01 F7                    (data[2] = デバイス ID)
 *   GS Reset     : F0 41 10 42 12 40 00 7F 00 41 F7     (data[2] = デバイス ID)
 *   XG System On : F0 43 10 4C 00 00 7E 00 F7           (data[2] 下位 4bit = デバイス番号)
 *   MT-32 系リセット(Core/px68k/x68k/midi.c:115 の EXCV_LARESET):
 *                  F0 41 10 16 12 7F 01 F7              (data[2] = デバイス ID)
 * GM/GS/XG の 3 つは Core/px68k/x68k/midi.c:116-118 が MIDI_Reset() 時に送る列とも一致する。 */
static bool
p929_is_reset_sysex(const uint8_t *data, uint32_t len)
{
	static const struct {
		uint8_t bytes[11];
		uint8_t mask[11];
		uint32_t len;
	} k_resets[] = {
		{ { 0xF0, 0x7E, 0x7F, 0x09, 0x01, 0xF7 },
		  { 0xFF, 0xFF, 0x00, 0xFF, 0xFF, 0xFF }, 6 },
		{ { 0xF0, 0x41, 0x10, 0x42, 0x12, 0x40, 0x00, 0x7F, 0x00, 0x41, 0xF7 },
		  { 0xFF, 0xFF, 0x00, 0xFF, 0xFF, 0xFF, 0xFF, 0xFF, 0xFF, 0xFF, 0xFF }, 11 },
		{ { 0xF0, 0x43, 0x10, 0x4C, 0x00, 0x00, 0x7E, 0x00, 0xF7 },
		  { 0xFF, 0xFF, 0xF0, 0xFF, 0xFF, 0xFF, 0xFF, 0xFF, 0xFF }, 9 },
		{ { 0xF0, 0x41, 0x10, 0x16, 0x12, 0x7F, 0x01, 0xF7 },
		  { 0xFF, 0xFF, 0x00, 0xFF, 0xFF, 0xFF, 0xFF, 0xFF }, 8 },
	};
	for (size_t i = 0; i < sizeof(k_resets) / sizeof(k_resets[0]); i++) {
		if (len != k_resets[i].len) continue;
		bool match = true;
		for (uint32_t j = 0; j < len; j++) {
			if ((data[j] & k_resets[i].mask[j]) != (k_resets[i].bytes[j] & k_resets[i].mask[j])) {
				match = false;
				break;
			}
		}
		if (match) return true;
	}
	return false;
}

/* 1 メッセージ分を解釈してノート状態へ反映する。呼び出し元(midiOutShortMsg /
 * midiOutLongMsg)は 1 回の呼び出しで 1 メッセージを渡す(ランニングステータスは
 * Core/px68k/x68k/midi.c の midi_data_out() で解決済み)。
 * CC64(ホールド)は意図的に無視する — 表示は Note On〜Note Off のみで決める。 */
static void
p929_note_track(const uint8_t *data, uint32_t len)
{
	uint8_t status = data[0];

	if (status == 0xFF) {			/* System Reset */
		midi_note_shadow_clear_all();
		return;
	}
	if (status == 0xF0) {
		if (p929_is_reset_sysex(data, len)) {
			midi_note_shadow_clear_all();
		}
		return;
	}
	if (status < 0x80 || status >= 0xF0 || len < 3) {
		return;
	}

	int     ch  = status & 0x0F;
	uint8_t d1  = data[1] & 0x7F;
	uint8_t d2  = data[2] & 0x7F;

	switch (status & 0xF0) {
	case 0x90:
		atomic_store_explicit(&g_midi_note_vel[ch][d1], d2, memory_order_relaxed);
		break;
	case 0x80:
		atomic_store_explicit(&g_midi_note_vel[ch][d1], 0, memory_order_relaxed);
		break;
	case 0xB0:
		/* 0x78 All Sound Off / 0x7B All Notes Off。0x7C-0x7F(Omni/Mono/Poly 切替)も
		 * MIDI 規格上 All Notes Off を伴うため同様に扱う。 */
		if (d1 == 0x78 || d1 >= 0x7B) {
			p929_note_clear_channel(ch);
		}
		break;
	default:
		break;
	}
}

/* P825/P826: MIDI 出力先。0 = 外部 CoreMIDI、1 = 内蔵 MT-32(Bridge/mt32_bridge.c)、
 * 2 = 内蔵 SC-55(Bridge/sc55_bridge.c)。 */
static _Atomic(int) g_midi_output_destination = 0;

/* P832: p633_midi_send_bytes() の到達確認用診断ログの出力回数(先頭 MIDI_P832_LOG_MAX 回のみ出力)。 */
#define MIDI_P832_LOG_MAX 2000
static _Atomic(uint32_t) g_p832_midi_tx_log_count = 0;

/* P1165: ノートオン送出時刻の診断ログ(D-156、先頭 MIDI_P1165_LOG_MAX 回のみ出力)。 */
#define MIDI_P1165_LOG_MAX 2000
static _Atomic(uint32_t) g_p1165_miditx_log_count = 0;

void mx68k_set_midi_output_destination(int destination)
{
	if (destination < 0 || destination > 2) {
		destination = 0;
	}
	atomic_store_explicit(&g_midi_output_destination, destination, memory_order_relaxed);
}

/* 直近 1 メッセージを 1 ワードへ畳む(midi_shadow.h のパッキング契約の実装)。
 * 呼び出し側は data != NULL かつ len >= 1 を保証すること。
 *
 * ★len は 8bit しか無いので min(len, 0xff) へクランプする(SysEx は最大
 *   P633_MIDI_MAX_MSG_BYTES=1024 まで来るため、実長そのものは入らない
 *   —— あくまで表示用の目安値)。
 * ★data[1] / data[2] は実長がそこまで届いているときだけ読む。1 バイト
 *   メッセージ(例: 0xf8 クロックバイト)で呼び出し元バッファの外を
 *   読まないための必須ガード(P693 Code Review 指摘)。 */
static uint32_t
p693_pack_last_msg(const uint8_t *data, uint32_t len)
{
	uint32_t packed = (uint32_t)data[0];
	packed |= (uint32_t)((len > 0xffu) ? 0xffu : len) << 8;
	if (len >= 2) packed |= (uint32_t)data[1] << 16;
	if (len >= 3) packed |= (uint32_t)data[2] << 24;
	return packed;
}

/* -----------------------------------------------------------------
 *  共通送出ヘルパ(P633 追加)
 *  MIDIPacketListAdd() の戻り値を必ず検査し、1 回で収まらなければ
 *  チャンクを半分にしながら必ず全バイトを送り切る。
 * ----------------------------------------------------------------- */
static void
p633_midi_send_bytes(const uint8_t *data, uint32_t len)
{
	if (data == NULL || len == 0) {
		return;
	}

	/* P693: 「ゲストが送信しようとした回数」を、送出の成否より前に計上する。
	 * ★意図的に下のポートガードより前に置く —— Fix Plan の自己反証可能性節が
	 *   求める切り分け(tx_messages>0 かつ tx_bytes==0 なら送出層で落ちている、
	 *   tx_bytes>0 で無音なら外部機器側)を成立させるには、messages が
	 *   「試行回数」、bytes が「実際に CoreMIDI へ渡せたバイト数」という
	 *   別々の意味を持っていなければならない。両方を MIDISend() 直前で
	 *   一緒に加算すると必ず同時に増えるため、ゼロ表示の解釈が
	 *   1 つに絞れなくなる(デバイス未オープンと「そもそも送っていない」が
	 *   区別できない)。 */
	atomic_fetch_add_explicit(&g_midi_tx_messages, 1, memory_order_relaxed);
	atomic_store_explicit(&g_midi_tx_last, p693_pack_last_msg(data, len),
	                      memory_order_relaxed);

	/* P929: 出力先(内蔵 MT-32 / 内蔵 SC-55 / 外部)の分岐より前に置き、3 経路で共通に記録する。 */
	p929_note_track(data, len);

	/* P832: 内蔵/外部の分岐前に到達を記録する(ログが 1 行も無ければ本関数自体が呼ばれていない)。 */
	{
		uint32_t n = atomic_fetch_add_explicit(&g_p832_midi_tx_log_count, 1,
		                                       memory_order_relaxed);
		if (n < MIDI_P832_LOG_MAX) {
			debug_log("[P832-MIDITX] destination=%d len=%u tx_messages=%llu tx_bytes=%llu (count=%u)\n",
			          atomic_load_explicit(&g_midi_output_destination, memory_order_relaxed),
			          len,
			          (unsigned long long)atomic_load_explicit(&g_midi_tx_messages, memory_order_relaxed),
			          (unsigned long long)atomic_load_explicit(&g_midi_tx_bytes, memory_order_relaxed),
			          n + 1);
		}
	}

	/* P1165: ノートオンのみ、フレーム番号・ホスト時刻・ゲスト時刻と対で記録する(D-156)。 */
	if (len >= 3 && (data[0] & 0xF0) == 0x90 && data[2] > 0) {
		uint32_t n = atomic_fetch_add_explicit(&g_p1165_miditx_log_count, 1,
		                                       memory_order_relaxed);
		if (n < MIDI_P1165_LOG_MAX) {
			debug_log("[P1165-MIDITS] f=%d host_ms=%u guest_us=%llu note=%u vel=%u tx_messages=%llu (count=%u)\n",
			          g_mx68k_frame_num,
			          (unsigned)Get_msecCount(),
			          (unsigned long long)(g_mx68k_guest_ns / 1000u),
			          (unsigned)data[1],
			          (unsigned)data[2],
			          (unsigned long long)atomic_load_explicit(&g_midi_tx_messages, memory_order_relaxed),
			          n + 1);
		}
	}

	/* P825/P826: 出力先が内蔵音源なら外部 CoreMIDI へは送らない(排他、MPX68K と同じ UX)。
	 * ★上の tx_messages / tx_last は内蔵・外部どちらのルートでも共通に計上するが、
	 *   tx_bytes は「CoreMIDI へ実際に渡したバイト数」なので内蔵ルートでは増えない。 */
	switch (atomic_load_explicit(&g_midi_output_destination, memory_order_relaxed)) {
	case 1:
		mt32_bridge_send_bytes(data, len);
		return;
	case 2:
		sc55_bridge_send_bytes(data, len);
		return;
	default:
		break;   /* 0 = 外部。下の CoreMIDI 送出へ進む */
	}

	if (mid_out_port == 0 || mid_endpoint == 0) {
		return;	/* デバイス未オープン(移設元は無効な endpoint へ送っていた) */
	}

	uint32_t sent = 0;
	while (sent < len) {
		uint32_t chunk = len - sent;
		if (chunk > P633_MIDI_MAX_MSG_BYTES) {
			chunk = P633_MIDI_MAX_MSG_BYTES;
		}

		MIDIPacketList *plist = (MIDIPacketList *)g_midi_packet_buf;
		MIDIPacket     *cur   = MIDIPacketListInit(plist);
		MIDIPacket     *added = MIDIPacketListAdd(plist,
		                                          (ByteCount)sizeof(g_midi_packet_buf),
		                                          cur, mach_absolute_time(),
		                                          (ByteCount)chunk, data + sent);

		/* 収まらなければ半分ずつ縮めて再試行(無言破棄しない)。 */
		while (added == NULL && chunk > 1) {
			chunk >>= 1;
			cur   = MIDIPacketListInit(plist);
			added = MIDIPacketListAdd(plist,
			                          (ByteCount)sizeof(g_midi_packet_buf),
			                          cur, mach_absolute_time(),
			                          (ByteCount)chunk, data + sent);
		}
		if (added == NULL) {
			/* 1 バイトすら入らない = 想定外。ここで諦めるが、移設元と違い
			 * 失敗した事実をログに残す。 */
			p6logd("MIDI:CoreMIDI: packet build failed (len=%u sent=%u)\n",
			       (unsigned)len, (unsigned)sent);
			return;
		}

		/* P693: 実際に CoreMIDI へ渡したバイト数(チャンク分割後の確定値)。
		 * Fix Plan §A / Code Review §3 が指定した「MIDISend() 直前」の位置。 */
		atomic_fetch_add_explicit(&g_midi_tx_bytes, (unsigned long long)chunk,
		                          memory_order_relaxed);

		MIDISend(mid_out_port, mid_endpoint, plist);
		sent += chunk;
	}
}

/* -----------------------------------------------------------------
 *  デバイス名の取得(P633: CFStringRef を各周回で確実に解放する)
 *  endpoint 名と device 名が異なる場合は "device:endpoint" 形式に
 *  組み立てる(移設元 midi_darwin.c:109-117,175-183 と同じ表示規則)。
 * ----------------------------------------------------------------- */
static void
p633_store_endpoint_name(MIDIEndpointRef endpoint, char *dst, size_t dst_size)
{
	CFStringRef epstrRef  = NULL;
	CFStringRef devstrRef = NULL;
	CFStringRef strRef    = NULL;
	MIDIEntityRef entity  = 0;

	dst[0] = '\0';

	if (MIDIObjectGetStringProperty(endpoint, kMIDIPropertyName, &epstrRef) != noErr) {
		epstrRef = NULL;
	}
	/* endpoint -> entity -> device。仮想ポートは entity を持たないことが
	 * あるため、成功したときだけ device 名を引く(移設元は失敗時に
	 * 直前のデバイスの名前を使い回していた)。 */
	if (MIDIEndpointGetEntity(endpoint, &entity) == noErr) {
		if (MIDIEntityGetDevice(entity, &mid_device) == noErr) {
			if (MIDIObjectGetStringProperty(mid_device, kMIDIPropertyName,
			                                &devstrRef) != noErr) {
				devstrRef = NULL;
			}
		}
	}

	if (epstrRef != NULL && devstrRef != NULL
	    && CFStringCompare(epstrRef, devstrRef, 0) != kCFCompareEqualTo) {
		strRef = CFStringCreateWithFormat(NULL, NULL, CFSTR("%@:%@"),
		                                  devstrRef, epstrRef);
	} else if (epstrRef != NULL) {
		strRef = (CFStringRef)CFRetain(epstrRef);
	}

	if (strRef != NULL) {
		/* kCFStringEncodingUTF8: UTF-8 でポート名を取り出す */
		if (!CFStringGetCString(strRef, dst, (CFIndex)dst_size, kCFStringEncodingUTF8)) {
			dst[0] = '\0';
		}
		CFRelease(strRef);
	}

	/* P633: 各周回で確実に解放する(移設元は解放漏れ)。 */
	if (epstrRef  != NULL) CFRelease(epstrRef);
	if (devstrRef != NULL) CFRelease(devstrRef);
}

/* -----------------------------------------------------------------
 *  P935 (D-73): MIDI 受信用 SPSC ロックフリーリング
 *
 *  書き手: CoreMIDI の受信スレッド(mid_In_callback、唯一の書き手)
 *  読み手: エミュレーションスレッド(mx68k_midi_rx_pump / mx68k_midi_rx_ring_clear、唯一の読み手)
 *
 *  旧実装は callback が Core 側の Rx_buff / RxW_point / MIDI_IntFlag / MIDI_IntVect を
 *  直接書き、IRQH_Int() まで呼んでいた。c68k 経路では IRQH_Int → C68k_Set_IRQ が
 *  実行中 CPU のサイクルカウンタを書き換えるため、別スレッドから呼ぶとライン予算が
 *  狂いうる。callback はリングへ積むだけにし、Core 状態への反映と割込み発行は
 *  エミュレーションスレッド(MIDI_Timer の直前)に移す。
 *
 *  インデックスの規律は sc55_bridge.c の入力リングと同一: 自分のインデックスは relaxed で
 *  load、相手のインデックスは acquire で load、自分のインデックス更新は release で store。
 *  インデックスは [0, MIDI_RX_RING_SIZE) に剰余で保ち、満杯と空を区別するため 1 バイトは
 *  常に空けておく(実効容量 4095)。満杯時は残りを破棄して s_midi_rx_dropped に計上する。
 * ----------------------------------------------------------------- */
#define MIDI_RX_RING_SIZE 4096
static uint8_t           s_midi_rx_ring[MIDI_RX_RING_SIZE];
static _Atomic(uint32_t) s_midi_rx_write   = 0;
static _Atomic(uint32_t) s_midi_rx_read    = 0;
static _Atomic(uint32_t) s_midi_rx_dropped = 0;

/* -----------------------------------------------------------------
 *  OS からの受信コールバック(移設元 midi_darwin.c:39-63)
 *  P935: Core 変数には一切触れず、受信バイトを上のリングへ積むだけにした。
 * ----------------------------------------------------------------- */
static void
mid_In_callback(const MIDIPacketList *packetList,
                void *readProcRefCon,
                void *srcConnRefCon)
{
	(void)readProcRefCon;
	(void)srcConnRefCon;

	/* P935: 旧実装の「MIDI_R35 bit0 = 0(Rx-FIFO 受信禁止)なら即 return」は削除した。
	 * R35 は Core 変数で、ここで読むこと自体が D-73 の無同期共有にあたるため。
	 * 受信禁止中のバイトは mx68k_midi_rx_pump() が pop して捨てる(実機同様に消失)。 */

	uint32_t w = atomic_load_explicit(&s_midi_rx_write, memory_order_relaxed);
	uint32_t r = atomic_load_explicit(&s_midi_rx_read, memory_order_acquire);
	uint32_t dropped = 0;

	MIDIPacket *packet = (MIDIPacket *)packetList->packet;
	uint32_t count = packetList->numPackets;
	for (uint32_t j = 0; j < count; j++) {
		for (uint32_t i = 0; i < packet->length; i++) {
			uint32_t next = (w + 1) % MIDI_RX_RING_SIZE;
			if (next == r) {
				dropped++;	/* 満杯: 破棄 */
				continue;
			}
			s_midi_rx_ring[w] = packet->data[i];
			w = next;
		}

		/* P693: 受信の計上。★Rx_buff / RxW_point / RxR_point は一切読まない
		 * (Docs/09 の D-73 の無同期共有に読み手を足さないため)。ここで触るのは atomic だけ。
		 *
		 * ★計上の単位は CoreMIDI パケット。1 パケットに複数の MIDI
		 *   メッセージが載ることがあるので rx_messages は厳密な
		 *   「メッセージ数」ではなく「受信パケット数」だが、
		 *   rx_bytes(実バイト数)の分母として機能するという役割は同じ。
		 * ★P935 で挙動が変わった: 旧実装は MIDI_R35 bit0 = 0(Rx-FIFO 受信禁止)のとき
		 *   この計上より前で return していたが、R35 の判定をエミュレーションスレッド側の
		 *   mx68k_midi_rx_pump() へ移したため、ゲストが受信を禁止している間に届いた
		 *   バイトもここで計上されるようになった(診断表示のみへの影響)。
		 *   rx が増えているのにゲストが受け取っていない場合は、レジスタ節の MIDI_R35 を
		 *   見て受信禁止かどうかを判断する。 */
		if (packet->length > 0) {
			atomic_fetch_add_explicit(&g_midi_rx_messages, 1,
			                          memory_order_relaxed);
			atomic_fetch_add_explicit(&g_midi_rx_bytes,
			                          (unsigned long long)packet->length,
			                          memory_order_relaxed);
			atomic_store_explicit(&g_midi_rx_last,
			                      p693_pack_last_msg(packet->data,
			                                         packet->length),
			                      memory_order_relaxed);
		}

		packet = MIDIPacketNext(packet);
	}

	atomic_store_explicit(&s_midi_rx_write, w, memory_order_release);
	if (dropped > 0) {
		atomic_fetch_add_explicit(&s_midi_rx_dropped, dropped, memory_order_relaxed);
	}
}

/* -----------------------------------------------------------------
 *  P935: エミュレーションスレッド専用。リングの中身を Core の Rx_buff へ移し、
 *  必要なら Rx 割込みを発行する(旧 callback 本体の処理をこちらへ移したもの)。
 *  EmulatorBridge.c の毎ライン処理から、MIDI_Timer() の直前(g_midi_installed ゲート内)で呼ぶ。
 *
 *  ★R35 の状態に関わらず、呼ばれたら必ずリングを空にする(read を進める)。
 *    受信禁止中(MIDI_R35 bit0 = 0)のバイトは Rx_buff へ移さず捨てる —— 実機/上流と同じく
 *    禁止中のデータは消失させ、リングにバックログを残さない(残すと受信再開時に
 *    溜まったバイトが一括流入する)。
 *  ★割込みは「1 回の汲み出しで 1 バイト以上移した」ときに 1 回だけ発行する。
 *    旧実装の「1 CoreMIDI パケットごと」から、同一ライン内に来た複数パケットが
 *    1 回に合流する形に変わる(IRQH はレベル保留なので実害は無いと推定、Fix Plan 残留リスク(b))。
 * ----------------------------------------------------------------- */
void
mx68k_midi_rx_pump(void)
{
	uint32_t w = atomic_load_explicit(&s_midi_rx_write, memory_order_acquire);
	uint32_t r = atomic_load_explicit(&s_midi_rx_read, memory_order_relaxed);
	if (r == w) {
		return;
	}

	bool rx_enabled = (MIDI_R35 & 0x01) != 0;	/* Rx-FIFO 受信許可? */
	bool any = false;
	while (r != w) {
		uint8_t b = s_midi_rx_ring[r];
		r = (r + 1) % MIDI_RX_RING_SIZE;
		if (rx_enabled) {
			Rx_buff[RxW_point] = b;
			if (RxW_point < 250) { RxW_point++; }	/* バッファ満杯 */
			any = true;
		}
	}
	atomic_store_explicit(&s_midi_rx_read, r, memory_order_release);

	if (any && (MIDI_IntEnable & 0x20)) {	/* 割り込み許可? */
		MIDI_IntFlag |= 0x20;		/* Rx int 発生 */
		MIDI_IntVect  = 0x0a;		/* ベクタ設定 */
		IRQH_Int(MIDI_IrqLevel, &MIDI_Int);	/* 割り込みレベル(P1143: Mercury 装着時 2、未装着時 4) */
	}
}

/* P935: リングを空にする(エミュレーションスレッド専用、mx68k_reset_hard() から呼ぶ)。
 * 読み手が自分の read を現在の write へ揃えるだけなので、書き手と並走しても安全。 */
void
mx68k_midi_rx_ring_clear(void)
{
	uint32_t w = atomic_load_explicit(&s_midi_rx_write, memory_order_acquire);
	atomic_store_explicit(&s_midi_rx_read, w, memory_order_release);
}

/* -----------------------------------------------------------------
 *  MIDI out port Open (CoreMIDI synth)  (移設元 midi_darwin.c:68-130)
 * ----------------------------------------------------------------- */
uint32_t
mid_outDevList(LPHMIDIOUT phmo)
{
	uint32_t Device_num = 0;
	OSStatus err_sts;

	/* CoreMIDI 用のクライアントを作成 */
	err_sts = MIDIClientCreate(CFSTR("px68k"), NULL, NULL, &mid_client);
	if (err_sts != noErr) {
		p6logd("MIDI:CoreMIDI: No out client created.\n");
		debug_log("[P832-MIDIDEV] reason=client_fail err_sts=%d destination=%d\n",
		          (int)err_sts,
		          atomic_load_explicit(&g_midi_output_destination, memory_order_relaxed));
		return Device_num;
	}

	/* クライアント用の出力ポートを作成 */
	err_sts = MIDIOutputPortCreate(mid_client, CFSTR("px68k MIDI out_Port"), &mid_out_port);
	if (err_sts != noErr) {
		p6logd("MIDI:CoreMIDI: No out port created.\n");
		debug_log("[P832-MIDIDEV] reason=port_fail err_sts=%d destination=%d\n",
		          (int)err_sts,
		          atomic_load_explicit(&g_midi_output_destination, memory_order_relaxed));
		return Device_num;
	}

	/* MIDIEndPoint を取得 */
	mid_endpoint = 0;
	uint32_t core_mid_num = (uint32_t)MIDIGetNumberOfDestinations();	/* 仮想ポート含む */
	if (core_mid_num == 0) {
		debug_log("[P832-MIDIDEV] reason=zero_dest core_mid_num=0 destination=%d\n",
		          atomic_load_explicit(&g_midi_output_destination, memory_order_relaxed));
		/* P833(D-79): 出力先が内蔵MT-32/SC-55のときは、外部CoreMIDI出力先が
		 * 0件でも hOut を有効化する。外部への実送出が起きないのは主として
		 * p633_midi_send_bytes() の destination スイッチ自体が case 1/2 で
		 * 即座に return し、外部 CoreMIDI 送出コードへ一歩も進まないため
		 * (下記スイッチ参照)。実行時に destination が 0(外部)へ切り替わった
		 * 場合の保険として、mid_out_port==0/mid_endpoint==0 判定(既存、
		 * 本修正では変更しない)も独立に効く——ここでは mid_endpoint は
		 * 0 のまま(下のデバイス列挙ループを通らないため)なので、その
		 * 経路でも誤送出しない。*phmo に代入する mid_name は既存の成功パス
		 * (本関数の末尾)・mid_inDevList() と同じダミー非NULLポインタの
		 * 再利用。
		 *
		 * ★Code Review指摘により追加: この早期returnは、本来この分岐へ
		 * 到達した際に実行されるはずだった menu_items[8] のリセット
		 * (Core/px68k/x68k/midi.c の else節「No Device Found.」書込み)を
		 * バイパスしてしまう。MIDI_Init()はApply/ハードリセットのたびに
		 * MIDI_Cleanup()(hOutを0へ戻す)→MIDI_Init()の順で毎回呼ばれる
		 * (Bridge/EmulatorBridge.c:1658/1672・2452/2459、「常に呼ぶ」と
		 * コメント済み)ため、「外部機器を接続してdestination=0で使用→
		 * 機器を外してdestination=1/2へ切替・Apply」という手順で
		 * menu_items[8][0]に古いデバイス名が残存し続ける経路が実在する。
		 * これを防ぐため、bypass時も menu_items[8][0] を明示的に空にする。 */
		int destination = atomic_load_explicit(&g_midi_output_destination,
		                                        memory_order_relaxed);
		if (destination == 1 || destination == 2) {
			menu_items[8][0][0] = '\0';	/* 外部デバイス一覧の陳腐化防止(Code Review指摘) */
			*phmo = (HANDLE)mid_name;
			debug_log("[P833-MIDIFORCE] forced hOut for internal destination=%d (core_mid_num=0)\n",
			          destination);
			return 1;
		}
		return Device_num;	/* 外部destination選択時は従来どおり見つからない扱い */
	}

	/* MIDI 出力ポート一覧を格納 */
	for (uint32_t i = 0; i < core_mid_num; i++) {
		mid_endpoint = MIDIGetDestination(i);
		if ((mid_endpoint) && (i < P633_MIDI_DEV_MAX)) {	/* MAX item check(8 個まで) */
			p633_store_endpoint_name(mid_endpoint,
			                         menu_items[8][Device_num],
			                         sizeof(menu_items[8][Device_num]));
			p6logd("Find MIDI out:%s\n", menu_items[8][Device_num]);
			debug_log("[P845-MIDIDEVNAME] index=%u name=\"%s\"\n", Device_num, menu_items[8][Device_num]);
			Device_num++;
		}
	}
	menu_items[8][Device_num][0] = '\0';	/* メニュー終端 */

	if (core_mid_num != 0) {
		*phmo = (HANDLE)mid_name;	/* MIDI Active!(ダミーを代入しておく) */
	}

	debug_log("[P832-MIDIDEV] reason=ok core_mid_num=%u destination=%d\n",
	          core_mid_num,
	          atomic_load_explicit(&g_midi_output_destination, memory_order_relaxed));
	return core_mid_num;
}

/* -----------------------------------------------------------------
 *  Search and Store MIDI in Device LIST  (移設元 midi_darwin.c:135-196)
 * ----------------------------------------------------------------- */
uint32_t
mid_inDevList(LPHMIDIOUT phmo)
{
	uint32_t Device_num = 0;
	OSStatus err_sts;

	/* Client は mid_outDevList() が作ったものを共用する
	 * (移設元 midi_darwin.c:143-149 でも同様にコメントアウト済み)。 */

	/* 入力ポートを作成 */
	err_sts = MIDIInputPortCreate(mid_client, CFSTR("px68k MIDI in_Port"),
	                              mid_In_callback, NULL, &mid_in_port);
	if (err_sts != noErr) {
		p6logd("MIDI:CoreMIDI: No port in created.\n");
		return Device_num;	/* 見つからない */
	}

	uint32_t core_mid_num = (uint32_t)MIDIGetNumberOfSources();
	if (core_mid_num == 0) {
		return Device_num;	/* 見つからない */
	}

	/* MIDI 入力ポート一覧を格納 */
	mid_source = 0;
	for (uint32_t i = 0; i < core_mid_num; i++) {
		mid_source = MIDIGetSource(i);
		if ((mid_source) && (i < P633_MIDI_DEV_MAX)) {	/* MAX item check(8 個まで) */
			p633_store_endpoint_name(mid_source,
			                         menu_items[9][Device_num],
			                         sizeof(menu_items[9][Device_num]));
			p6logd("Find MIDI in :%s\n", menu_items[9][Device_num]);
			Device_num++;
		}
	}
	menu_items[9][Device_num][0] = '\0';	/* メニュー終端 */

	if (core_mid_num != 0) {
		*phmo = (HANDLE)mid_name;	/* MIDI Active!(ダミーを代入しておく) */
	}

	return core_mid_num;
}

/* -----------------------------------------------------------------
 *  set/change MIDI out Port  (移設元 midi_darwin.c:201-222)
 * ----------------------------------------------------------------- */
void
midOutChg(uint32_t port_no, uint32_t bank)
{
	(void)bank;	/* Bank select は移設元でもコメントアウト済み */

	/* 全ノートオフ */
	for (uint32_t msg = 0x7bb0; msg < 0x7bc0; msg++) {
		midiOutShortMsg((HMIDIOUT)0, msg);
	}

	/* CoreMIDI エンドポイント変更 */
	mid_endpoint = MIDIGetDestination(port_no);
	if (mid_endpoint == 0) {
		p6logd("MIDI Change error.\n");
	}
}

/* -----------------------------------------------------------------
 *  set/change MIDI in Port  (移設元 midi_darwin.c:226-238)
 * ----------------------------------------------------------------- */
void
midInChg(uint32_t port_no)
{
	OSStatus err_sts;

	/* CoreMIDI エンドポイント変更 */
	mid_source = MIDIGetSource(port_no);
	err_sts = MIDIPortConnectSource(mid_in_port, mid_source, NULL);
	if (err_sts != noErr) {
		p6logd("MIDI in Change error.\n");
	}
}

/* -----------------------------------------------------------------
 *  MIDI Port close  (移設元 midi_darwin.c:243-271)
 * ----------------------------------------------------------------- */
uint32_t
midiOutClose(HMIDIOUT hmo)
{
	(void)hmo;

	OSStatus err_sts;

	/* 入力ポートを切断 */
	err_sts = MIDIPortDisconnectSource(mid_in_port, mid_source);
	if (err_sts != noErr) p6logd("Disconnect MIDI-Source err\n");

	/* ポートを破棄 */
	err_sts = MIDIPortDispose(mid_out_port);
	if (err_sts != noErr) p6logd("Dispose MIDI-out Port err\n");

	/* クライアントを破棄 */
	err_sts = MIDIClientDispose(mid_client);
	if (err_sts != noErr) p6logd("Dispose MIDI-Client err\n");

	/* 移設元は破棄後もハンドルを保持したままだったが、再オープン時に
	 * 破棄済みハンドルへ送出しないよう 0 に戻す(p633_midi_send_bytes の
	 * ガードが効くようにするため)。 */
	mid_out_port = 0;
	mid_in_port  = 0;
	mid_endpoint = 0;
	mid_source   = 0;
	mid_client   = 0;

	return MMSYSERR_NOERROR;
}

/* -----------------------------------------------------------------
 *  Send Short Message (演奏データ送信)  (移設元 midi_darwin.c:276-305)
 * ----------------------------------------------------------------- */
uint32_t
midiOutShortMsg(HMIDIOUT hmo, uint32_t msg)
{
	(void)hmo;
	uint8_t messg[4];

	/* (uint32)msg を byte に分解 */
	messg[0] = (uint8_t)(msg & 0xff);
	msg >>= 8;
	messg[1] = (uint8_t)(msg & 0xff);
	msg >>= 8;
	messg[2] = (uint8_t)(msg & 0xff);
	messg[3] = 0;

	/* メッセージ長
	 * P633 修正: 移設元は 0xf0 系を一律 1 バイトにしていたため
	 * F1/F2/F3 のデータバイトが落ちていた。 */
	uint32_t len;
	uint8_t  status = messg[0];
	if ((status & 0xf0) == 0xf0) {
		switch (status) {
		case 0xf1: len = 2; break;	/* MTC クォーターフレーム   */
		case 0xf2: len = 3; break;	/* ソングポジションポインタ */
		case 0xf3: len = 2; break;	/* ソングセレクト           */
		default:   len = 1; break;	/* F0/F4-FF: 1 バイト扱い   */
		}
	} else if (((status & 0xf0) == 0xc0) || ((status & 0xf0) == 0xd0)) {
		len = 2;			/* プログラムチェンジ / チャンネルプレッシャー */
	} else {
		len = 3;			/* ノートオン/オフ、キープレッシャー、コントロールチェンジ、ピッチホイール */
	}

	p633_midi_send_bytes(messg, len);

	return MMSYSERR_NOERROR;
}

/* -----------------------------------------------------------------
 *  Exclusive GO! (設定データ送信)  (移設元 midi_darwin.c:310-331)
 * ----------------------------------------------------------------- */
uint32_t
midiOutLongMsg(HMIDIOUT hmo, LPMIDIHDR pmh, uint32_t cbmh)
{
	(void)hmo;
	(void)cbmh;

	if (pmh == NULL || pmh->dwBufferLength == 0) {	/* 長さチェック */
		return MMSYSERR_NOERROR;
	}

	p633_midi_send_bytes((const uint8_t *)pmh->lpData, pmh->dwBufferLength);

	return MMSYSERR_NOERROR;
}

/*---ダミー--*/

uint32_t
midiOutUnprepareHeader(HMIDIOUT hmo, LPMIDIHDR pmh, uint32_t cbmh)
{
	(void)hmo;
	(void)pmh;
	(void)cbmh;
	return MMSYSERR_NOERROR;
}

uint32_t
midiOutPrepareHeader(HMIDIOUT hmo, LPMIDIHDR pmh, uint32_t cbmh)
{
	(void)hmo;
	(void)pmh;
	(void)cbmh;
	return MMSYSERR_NOERROR;
}

uint32_t
midiOutReset(HMIDIOUT hmo)
{
	(void)hmo;
	return MMSYSERR_NOERROR;
}

/* -----------------------------------------------------------------
 *  P693: MIDI Viewer 向け getter(Swift から毎フレーム読まれる)
 *
 *  いずれも atomic スカラを 1 個読むだけで、生ポインタの逆参照を伴わない。
 *  よって呼び出し側(EmulatorEngine.fetchMonitorsAndPerfStats)で
 *  emulationLock を取る必要は無い —— P692 のストレージモニタが
 *  emulationLock を必要としたのは mx68k_scsi_live_* が SPC 内部の
 *  Disk* を逆参照するためであり、こちらはその条件に当たらない。
 *
 *  ★relaxed 読み: 6 個の値は互いに厳密な同一瞬間のスナップショットでは
 *    ない(MX68K_AudioBufferStatus と同じ割り切り)。モニタ表示専用。
 * ----------------------------------------------------------------- */

uint64_t mx68k_midi_get_tx_messages(void)
{
	return (uint64_t)atomic_load_explicit(&g_midi_tx_messages, memory_order_relaxed);
}

uint64_t mx68k_midi_get_tx_bytes(void)
{
	return (uint64_t)atomic_load_explicit(&g_midi_tx_bytes, memory_order_relaxed);
}

uint32_t mx68k_midi_get_tx_last(void)
{
	return atomic_load_explicit(&g_midi_tx_last, memory_order_relaxed);
}

uint64_t mx68k_midi_get_rx_messages(void)
{
	return (uint64_t)atomic_load_explicit(&g_midi_rx_messages, memory_order_relaxed);
}

uint64_t mx68k_midi_get_rx_bytes(void)
{
	return (uint64_t)atomic_load_explicit(&g_midi_rx_bytes, memory_order_relaxed);
}

uint32_t mx68k_midi_get_rx_last(void)
{
	return atomic_load_explicit(&g_midi_rx_last, memory_order_relaxed);
}
