import Foundation
import CoreAudio
import AudioToolbox
import os

class AudioEngine {
    private var audioUnit: AudioUnit?
    private let runningLock = OSAllocatedUnfairLock(initialState: false)

    /// 0.0–1.0。CoreAudio の I/O スレッドから読む。読み取りが途中で割れても(torn read)、1 バッファ分のゲインが乱れるだけで無害。
    var volume: Float = 1.0
    /// false = ミュート(バックプレッシャーを避けるため、リングバッファの読み出しは継続する)。
    var enabled: Bool = true
    /// P825: `initialize(sampleRate:)` が最後に AudioUnit へ要求した出力レート。
    /// 内蔵 MT-32 のリサンプラへ渡すレートはこれに揃える。`mx68k_get_audio_sample_rate()` は
    /// Apply 直後に「次回ハードリセットで適用される予定値」へ変わり、AudioUnit の実レートと
    /// 食い違い得るため使わない。
    private(set) var currentSampleRate: Double = 44100.0

    /// P629 (D-64) — 診断専用ロガー。`initialize()` が投げる各 `OSStatus` と、
    /// `AudioUnitInitialize()` 後に実際に確定したストリームフォーマットを unified log
    /// へ記録する(Console.app / `log show --predicate 'subsystem == "com.mx68k.emulator"'`
    /// で確認できる)。**ログ出力のみで挙動は一切変えない** — AudioUnit の実消費ペースが
    /// 要求サンプルレートに関わらず約 44100Hz 相当へ固着する現象(P629 Code
    /// Investigation 2回目、`[runtime log]`)の「なぜ」を将来判別するための備え。
    /// 従来は OSStatus を一切チェックしていなかったため、要求が実際に受理されたのかを
    /// 原理的に判別できなかった。
    private static let log = Logger(subsystem: "com.mx68k.emulator", category: "AudioEngine")

    func initialize(sampleRate: Double = 44100.0, bufferFrames: UInt32 = 512) {
        self.currentSampleRate = sampleRate
        // P757: kAudioUnitSubType_DefaultOutput は iOS SDK では未定義
        // (AUComponent.h の `#if !TARGET_OS_IPHONE` ガード内)。iOS の
        // ハードウェア出力ユニットは RemoteIO。
        #if os(iOS)
        let outputSubType = kAudioUnitSubType_RemoteIO
        #else
        let outputSubType = kAudioUnitSubType_DefaultOutput
        #endif
        var desc = AudioComponentDescription(
            componentType: kAudioUnitType_Output,
            componentSubType: outputSubType,
            componentManufacturer: kAudioUnitManufacturer_Apple,
            componentFlags: 0,
            componentFlagsMask: 0
        )

        guard let component = AudioComponentFindNext(nil, &desc) else { return }

        var au: AudioUnit?
        let status = AudioComponentInstanceNew(component, &au)
        guard status == noErr, let audioUnit = au else {
            // P629: 従来は無言 return。失敗理由が残らないため記録のみ追加(挙動不変)。
            AudioEngine.log.error(
                "[P629] AudioComponentInstanceNew failed: OSStatus=\(status, privacy: .public)")
            return
        }
        self.audioUnit = audioUnit

        var input = AURenderCallbackStruct(
            inputProc: audioCallback,
            inputProcRefCon: Unmanaged.passUnretained(self).toOpaque()
        )

        let cbStatus = AudioUnitSetProperty(
            audioUnit,
            kAudioUnitProperty_SetRenderCallback,
            kAudioUnitScope_Input,
            0,
            &input,
            UInt32(MemoryLayout<AURenderCallbackStruct>.size)
        )
        if cbStatus != noErr {
            AudioEngine.log.error(
                "[P629] AudioUnitSetProperty(SetRenderCallback) failed: OSStatus=\(cbStatus, privacy: .public)")
        }

        var streamFormat = AudioStreamBasicDescription(
            mSampleRate: sampleRate,
            mFormatID: kAudioFormatLinearPCM,
            mFormatFlags: kAudioFormatFlagIsSignedInteger | kAudioFormatFlagIsPacked,
            mBytesPerPacket: 4,
            mFramesPerPacket: 1,
            mBytesPerFrame: 4,
            mChannelsPerFrame: 2,
            mBitsPerChannel: 16,
            mReserved: 0
        )

        let fmtStatus = AudioUnitSetProperty(
            audioUnit,
            kAudioUnitProperty_StreamFormat,
            kAudioUnitScope_Input,
            0,
            &streamFormat,
            UInt32(MemoryLayout<AudioStreamBasicDescription>.size)
        )
        if fmtStatus != noErr {
            AudioEngine.log.error(
                "[P629] AudioUnitSetProperty(StreamFormat) failed: OSStatus=\(fmtStatus, privacy: .public) requested=\(sampleRate, privacy: .public)Hz")
        }

        let initStatus = AudioUnitInitialize(audioUnit)
        if initStatus != noErr {
            // ★挙動不変のため early return はしない(従来も戻り値を見ずに続行していた)。
            AudioEngine.log.error(
                "[P629] AudioUnitInitialize failed: OSStatus=\(initStatus, privacy: .public)")
        } else {
            // P629: 初期化成功後に実際に確定したフォーマットを読み戻す。要求値と食い違って
            // いれば、AudioUnit が本当に要求レートを拒否しているのか、それとも別の理由で
            // 見かけ上 44100 相当になっているだけなのかを将来判別できる。
            var readback = AudioStreamBasicDescription()
            var size = UInt32(MemoryLayout<AudioStreamBasicDescription>.size)
            let getStatus = AudioUnitGetProperty(
                audioUnit,
                kAudioUnitProperty_StreamFormat,
                kAudioUnitScope_Input,
                0,
                &readback,
                &size
            )
            if getStatus != noErr {
                AudioEngine.log.error(
                    "[P629] AudioUnitGetProperty(StreamFormat) failed: OSStatus=\(getStatus, privacy: .public)")
            } else if readback.mSampleRate != sampleRate {
                AudioEngine.log.error(
                    "[P629] StreamFormat mismatch: requested=\(sampleRate, privacy: .public)Hz actual=\(readback.mSampleRate, privacy: .public)Hz bytesPerFrame=\(readback.mBytesPerFrame, privacy: .public) channels=\(readback.mChannelsPerFrame, privacy: .public) bitsPerChannel=\(readback.mBitsPerChannel, privacy: .public)")
            } else {
                AudioEngine.log.info(
                    "[P629] StreamFormat confirmed: \(readback.mSampleRate, privacy: .public)Hz bytesPerFrame=\(readback.mBytesPerFrame, privacy: .public) channels=\(readback.mChannelsPerFrame, privacy: .public)")
            }
        }
    }

    func start() {
        guard let audioUnit = audioUnit else { return }
        let wasRunning = runningLock.withLock { state in
            let old = state
            state = true
            return old
        }
        guard !wasRunning else { return }
        AudioOutputUnitStart(audioUnit)
    }

    func stop() {
        guard let audioUnit = audioUnit else { return }
        let wasRunning = runningLock.withLock { state in
            let old = state
            state = false
            return old
        }
        guard wasRunning else { return }
        AudioOutputUnitStop(audioUnit)
    }

    func teardown() {
        stop()
        if let audioUnit = audioUnit {
            AudioUnitUninitialize(audioUnit)
            AudioComponentInstanceDispose(audioUnit)
            self.audioUnit = nil
        }
    }
}

private func audioCallback(
    inRefCon: UnsafeMutableRawPointer,
    _: UnsafeMutablePointer<AudioUnitRenderActionFlags>,
    _: UnsafePointer<AudioTimeStamp>,
    _: UInt32,
    _: UInt32,
    ioData: UnsafeMutablePointer<AudioBufferList>?
) -> OSStatus {
    let engine = Unmanaged<AudioEngine>.fromOpaque(inRefCon).takeUnretainedValue()
    guard let buffers = ioData else { return noErr }
    let buffer = buffers.pointee.mBuffers
    guard let data = buffer.mData else { return noErr }
    let frames = Int(buffer.mDataByteSize) / 4
    let ptr = data.assumingMemoryBound(to: Int16.self)
    mx68k_audio_read(ptr, Int32(frames))
    // P825: 内蔵 MT-32 の出力を volume/mute・録画より「前」に加算する(FM/ADPCM と同じ経路に
    // 乗せることで、マスター音量・ミュート・動画録画が自動的に効く)。無効時・再構成中は即 return。
    mx68k_mt32_render_mix(ptr, Int32(frames))
    // P826: 内蔵 SC-55 も同じ位置(volume/mute・録画より前)で加算する。こちらはコアを直接
    // 呼ばず、専用ワーカーが埋めた出力リングを読むだけ(ロック無し、無効時・iOS では何も足さない)。
    mx68k_sc55_render_mix(ptr, Int32(frames))
    // P1160: FDDアクセス音もMT-32/SC-55と同じ位置(音量/ミュート・録画より前)で加算する。
    mx68k_fdd_sound_render_mix(ptr, Int32(frames), Int32(engine.currentSampleRate))
    let n = frames * 2   // ステレオ: 1 フレームあたり Int16 × 2
    if !engine.enabled {
        for i in 0..<n { ptr[i] = 0 }
    } else {
        let vol = engine.volume
        if vol < 0.999 {
            for i in 0..<n { ptr[i] = Int16(Float(ptr[i]) * vol) }
        }
    }

    /* P698 — 動画録画への音声同梱。★volume/mute 適用「後」のバッファを渡すので、
     * 録画される音 = 実際に耳に聞こえる音(ミュート中は無音が録画される)。
     *
     * ここは CoreAudio 実時間 I/O スレッドであり、録画中かどうかの判定を Swift 側で
     * 持つと(ロック取得なり別フラグの読み取りなり)実時間スレッドへ余計な同期を
     * 持ち込むことになる。判定は mx68k_rec_audio_write() 内部の atomic load 1 回に
     * 完全に閉じ込め、ここからは**無条件に呼ぶ** —— 非録画時のコストはその
     * atomic load 1 回だけ(P693 MIDI の教訓「実時間スレッドはロック不可」を
     * 録画経路にも厳格適用)。 */
    mx68k_rec_audio_write(ptr, Int32(frames))
    return noErr
}
