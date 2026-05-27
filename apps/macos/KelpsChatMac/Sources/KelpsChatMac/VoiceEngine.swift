@preconcurrency import AVFAudio
import AVFoundation
import Foundation

// Wire format: 16-bit signed PCM, 16 kHz, mono
// Packet size: 320 samples = 20 ms per packet, 640 bytes
private let kWireSampleRate: Double = 16_000
private let kFramesPerPacket: Int   = 320
private let kPacketVADThreshold: Float   = 0.004
private let kSpeakingVADThreshold: Float = 0.010

/// Tamanho do cabeçalho de nick que o servidor prefixa nos pacotes UDP
/// retransmitidos.  Deve ser igual a KC_MAX_NICK definido em protocol.h (32).
private let kNickHeaderSize: Int = 32

// MARK: - Thread-safe accumulator
//
// Runs entirely on the realtime audio thread — never touches @MainActor state.
private final class AudioAccumulator: @unchecked Sendable {
    private let lock = NSLock()
    private var buffer = [Float]()

    func push(_ samples: [Float]) -> [Data] {
        lock.lock()
        defer { lock.unlock() }

        buffer.append(contentsOf: samples)
        var result: [Data] = []

        while buffer.count >= kFramesPerPacket {
            let chunk = Array(buffer.prefix(kFramesPerPacket))
            buffer.removeFirst(kFramesPerPacket)

            let rms = sqrt(chunk.map { $0 * $0 }.reduce(0, +) / Float(chunk.count))
            guard rms >= kPacketVADThreshold else { continue }

            var int16 = [Int16](repeating: 0, count: chunk.count)
            for (i, s) in chunk.enumerated() {
                int16[i] = Int16(max(-1.0, min(1.0, s)) * 32_767.0)
            }
            result.append(Data(bytes: int16, count: chunk.count * 2))
        }
        return result
    }

    func reset() {
        lock.lock()
        buffer.removeAll()
        lock.unlock()
    }
}

// MARK: - PacketSender
//
// Thread-safe wrapper around the onSendPacket callback.
// @unchecked Sendable + NSLock — safe to call from any thread.
private final class PacketSender: @unchecked Sendable {
    private let lock    = NSLock()
    private var callback: ((Data) -> Void)?

    init(callback: ((Data) -> Void)?) { self.callback = callback }

    func deliver(_ packets: [Data]) {
        lock.lock(); let cb = callback; lock.unlock()
        guard let cb else { return }
        for pkt in packets { cb(pkt) }
    }

    func invalidate() {
        lock.lock(); callback = nil; lock.unlock()
    }
}

// MARK: - SpeakingRelay
//
// Detects transitions between speaking and silence on the realtime thread and
// delivers the state-change callback on the main thread via GCD.
//
// Silence debounce: the indicator stays "speaking" for 500 ms after the last
// detected speech frame.  This prevents flickering during natural pauses.
private final class SpeakingRelay: @unchecked Sendable {
    private let lock        = NSLock()
    private var callback:   ((Bool) -> Void)?
    private var isSpeaking  = false
    private var silentSince: Double = 0   // Date.timeIntervalSinceReferenceDate
    private let silenceGap:  Double = 0.5 // seconds

    init(callback: ((Bool) -> Void)?) { self.callback = callback }

    /// Call from the realtime tap closure with the RMS-based speaking flag.
    func update(speaking hasSpeech: Bool) {
        let now = Date().timeIntervalSinceReferenceDate
        lock.lock()
        let cb = callback
        var fire: Bool? = nil

        if hasSpeech {
            silentSince = 0
            if !isSpeaking { isSpeaking = true; fire = true }
        } else if isSpeaking {
            if silentSince == 0 { silentSince = now }
            else if now - silentSince >= silenceGap {
                isSpeaking  = false
                silentSince = 0
                fire        = false
            }
        }
        lock.unlock()

        if let v = fire, let cb {
            DispatchQueue.main.async { cb(v) }
        }
    }

    func invalidate() {
        lock.lock(); callback = nil; lock.unlock()
    }
}

// MARK: - Audio tap block factory
//
// ⚠️  THIS FUNCTION MUST STAY AT FILE SCOPE — NOT INSIDE VoiceEngine.
//
// Why: VoiceEngine is @MainActor.  In Swift 6 every closure formed inside a
// @MainActor function inherits @MainActor isolation — even if it captures
// nothing from the actor.  AVFoundation calls the tap from
// RealtimeMessenger.mServiceQueue; _swift_task_checkIsolatedSwift detects the
// wrong executor and fires EXC_BREAKPOINT (SIGTRAP).
//
// A file-scope function has NO actor context, so the returned closure is
// completely isolation-free.
private func makeAudioTapBlock(
    acc:        AudioAccumulator,
    sender:     PacketSender,
    speakRelay: SpeakingRelay,
    conv:       AVAudioConverter,
    mono16k:    AVAudioFormat,
    ratio:      Double
) -> (AVAudioPCMBuffer, AVAudioTime) -> Void {

    return { buffer, _ in

        // 1. Resample hardware format → 16 kHz mono Float32
        let capacity = AVAudioFrameCount(Double(buffer.frameLength) * ratio + 2)
        guard let outBuf = AVAudioPCMBuffer(pcmFormat: mono16k,
                                            frameCapacity: capacity) else { return }

        final class Once: @unchecked Sendable { var done = false }
        let once = Once()
        let src  = buffer
        conv.convert(to: outBuf, error: nil) { _, outStatus in
            if once.done { outStatus.pointee = .noDataNow; return nil }
            outStatus.pointee = .haveData
            once.done = true
            return src
        }

        guard outBuf.frameLength > 0,
              let ch = outBuf.floatChannelData?[0]
        else { return }

        let samples = Array(UnsafeBufferPointer(start: ch,
                                                count: Int(outBuf.frameLength)))

        // 2. Speaking detection — compute RMS and notify relay.
        //    This is independent of packet accumulation so the indicator
        //    responds even before a full 20-ms packet is assembled.
        let sumSq   = samples.map { $0 * $0 }.reduce(0, +)
        let rms     = sqrt(sumSq / Float(samples.count))
        speakRelay.update(speaking: rms >= kSpeakingVADThreshold)

        // 3. Accumulate samples into 20-ms packets (VAD inside acc.push)
        let packets = acc.push(samples)
        guard !packets.isEmpty else { return }

        // 4. Deliver via GCD — NOT Task { @MainActor in }
        DispatchQueue.main.async {
            sender.deliver(packets)
        }
    }
}

// MARK: - VoiceEngine

/// Handles real-time audio capture and playback for voice rooms.
///
/// Capture path: mic → hardware tap (file-scope closure, no actor isolation)
///               → resample 16 kHz mono → AudioAccumulator → PacketSender
///               → DispatchQueue.main → onSendPacket (UDP)
///
/// Speaking detection: SpeakingRelay measures RMS on the realtime thread and
///   fires onSpeakingChanged on the main thread (local user).
///   For remote users, receivePacket() parses the 32-byte nick header added by
///   the server and fires onRemoteSpeaking on the main thread.
///
/// Playback path: receivePacket(_:) → decode Int16 → AVAudioPlayerNode
@MainActor
final class VoiceEngine {

    /// Called (on main actor) with a 640-byte Int16 PCM packet to send via UDP.
    var onSendPacket: ((Data) -> Void)?

    /// Called (on main actor) when the local user starts (true) or stops (false)
    /// speaking.  Uses 500 ms silence debounce.
    var onSpeakingChanged: ((Bool) -> Void)?

    /// Called (on main actor) with the nickname of a remote user whose audio
    /// packet just arrived.  Fires once per 20-ms packet.
    var onRemoteSpeaking: ((String) -> Void)?

    private(set) var isRunning = false

    private var engine:           AVAudioEngine?
    private var playerNode:       AVAudioPlayerNode?
    private var playFormat:       AVAudioFormat?
    private var captureConverter: AVAudioConverter?
    private let accumulator     = AudioAccumulator()
    private var packetSender:   PacketSender?
    private var speakingRelay:  SpeakingRelay?

    // MARK: - Public

    func start() {
        guard !isRunning else { return }

        let eng = AVAudioEngine()

        guard let mono16k = AVAudioFormat(
            commonFormat: .pcmFormatFloat32,
            sampleRate:   kWireSampleRate,
            channels:     1,
            interleaved:  false
        ) else {
            print("[VoiceEngine] Cannot create 16 kHz mono format")
            return
        }
        playFormat = mono16k

        let player = AVAudioPlayerNode()
        eng.attach(player)
        eng.connect(player, to: eng.mainMixerNode, format: mono16k)

        let inputNode = eng.inputNode
        let hwFormat  = inputNode.inputFormat(forBus: 0)

        guard hwFormat.sampleRate > 0 else {
            print("[VoiceEngine] No audio input device available")
            return
        }

        guard let conv = AVAudioConverter(from: hwFormat, to: mono16k) else {
            print("[VoiceEngine] Cannot create converter \(hwFormat) → 16 kHz mono")
            return
        }
        captureConverter = conv

        let ratio = kWireSampleRate / hwFormat.sampleRate

        // Build thread-safe relays (snapshot callbacks before entering realtime)
        let sender = PacketSender(callback: onSendPacket)
        let relay  = SpeakingRelay(callback: onSpeakingChanged)
        packetSender  = sender
        speakingRelay = relay

        // Install tap using the file-scope factory — see its comment for why
        // this avoids the @MainActor isolation crash.
        let tapBlock = makeAudioTapBlock(
            acc:        accumulator,
            sender:     sender,
            speakRelay: relay,
            conv:       conv,
            mono16k:    mono16k,
            ratio:      ratio
        )
        inputNode.installTap(onBus: 0, bufferSize: 1024, format: hwFormat,
                             block: tapBlock)

        do {
            try eng.start()
        } catch {
            print("[VoiceEngine] Engine start failed: \(error)")
            inputNode.removeTap(onBus: 0)
            packetSender?.invalidate()
            speakingRelay?.invalidate()
            packetSender  = nil
            speakingRelay = nil
            return
        }

        player.play()
        self.engine     = eng
        self.playerNode = player
        self.isRunning  = true
    }

    func stop() {
        // Invalidate relays BEFORE removing the tap so in-flight
        // DispatchQueue.main.async callbacks become no-ops.
        packetSender?.invalidate()
        speakingRelay?.invalidate()
        packetSender  = nil
        speakingRelay = nil

        engine?.inputNode.removeTap(onBus: 0)
        playerNode?.stop()
        engine?.stop()
        engine           = nil
        playerNode       = nil
        captureConverter = nil
        accumulator.reset()
        isRunning = false
    }

    /// Feed an incoming tagged UDP packet into the playback engine and report
    /// the remote speaker's identity.
    ///
    /// The server prefixes every forwarded packet with KC_MAX_NICK (32) bytes
    /// of the sender's nick (null-padded).  We strip that header, decode the
    /// nick, notify `onRemoteSpeaking`, then play the PCM tail.
    func receivePacket(_ data: Data) {
        guard data.count > kNickHeaderSize else { return }

        // ── Parse sender nick from 32-byte header ────────────────────────────
        let nickBytes = data.prefix(kNickHeaderSize)
        let nick = String(bytes: nickBytes.prefix(while: { $0 != 0 }), encoding: .utf8) ?? ""
        if !nick.isEmpty { onRemoteSpeaking?(nick) }

        // ── Decode and play PCM ──────────────────────────────────────────────
        let pcm = data.dropFirst(kNickHeaderSize)

        guard
            let player = playerNode,
            let format = playFormat,
            let eng    = engine, eng.isRunning
        else { return }

        let sampleCount = pcm.count / 2
        guard sampleCount > 0 else { return }

        guard let buf = AVAudioPCMBuffer(
            pcmFormat:     format,
            frameCapacity: AVAudioFrameCount(sampleCount)
        ) else { return }
        buf.frameLength = AVAudioFrameCount(sampleCount)

        pcm.withUnsafeBytes { raw in
            guard
                let int16Ptr = raw.baseAddress?.assumingMemoryBound(to: Int16.self),
                let floatCh  = buf.floatChannelData?[0]
            else { return }
            for i in 0..<sampleCount {
                floatCh[i] = Float(int16Ptr[i]) / 32_768.0
            }
        }

        player.scheduleBuffer(buf)
    }
}
