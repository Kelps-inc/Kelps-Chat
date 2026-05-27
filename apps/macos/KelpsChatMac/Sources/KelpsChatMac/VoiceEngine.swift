@preconcurrency import AVFAudio
import AVFoundation
import Foundation

// Wire format: 16-bit signed PCM, 16 kHz, mono
// Packet size: 320 samples = 20 ms per packet, 640 bytes
private let kWireSampleRate: Double = 16_000
private let kFramesPerPacket: Int   = 320
private let kVADThreshold: Float    = 0.004

// MARK: - Thread-safe accumulator
//
// Runs entirely on the realtime audio thread — never touches @MainActor state.
// Uses NSLock instead of an actor so it's safe to call from any thread without
// going through Swift concurrency's isolation checks (which crash on realtime threads
// in macOS 26 / Swift 6 when using Task { @MainActor in }).
private final class AudioAccumulator: @unchecked Sendable {
    private let lock = NSLock()
    private var buffer = [Float]()

    /// Append new samples and return all complete 20-ms packets ready to send.
    func push(_ samples: [Float]) -> [Data] {
        lock.lock()
        defer { lock.unlock() }

        buffer.append(contentsOf: samples)
        var result: [Data] = []

        while buffer.count >= kFramesPerPacket {
            let chunk = Array(buffer.prefix(kFramesPerPacket))
            buffer.removeFirst(kFramesPerPacket)

            // Simple VAD — skip silent frames
            let rms = sqrt(chunk.map { $0 * $0 }.reduce(0, +) / Float(chunk.count))
            guard rms >= kVADThreshold else { continue }

            // Encode Float32 → Int16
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

// MARK: - VoiceEngine

/// Handles real-time audio capture and playback for voice rooms.
///
/// Capture path: mic → hardware tap → convert to 16 kHz mono → pack to Int16
///               → AudioAccumulator → DispatchQueue.main → onSendPacket (UDP)
///
/// Playback path: receivePacket(_:) → decode Int16 → AVAudioPlayerNode
@MainActor
final class VoiceEngine {

    /// Called on the main actor with a 640-byte Int16 audio packet ready to send via UDP.
    var onSendPacket: ((Data) -> Void)?

    private(set) var isRunning = false

    private var engine: AVAudioEngine?
    private var playerNode: AVAudioPlayerNode?
    private var playFormat: AVAudioFormat?   // Float32, 16 kHz, mono
    private var captureConverter: AVAudioConverter?

    // Thread-safe accumulator — safe to access from the realtime audio thread
    private let accumulator = AudioAccumulator()

    // MARK: - Public

    func start() {
        guard !isRunning else { return }

        let eng = AVAudioEngine()

        // ── Playback format ──────────────────────────────────────────────────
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

        // ── Input ────────────────────────────────────────────────────────────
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

        // Pre-compute conversion ratio (used inside the realtime callback)
        let ratio = kWireSampleRate / hwFormat.sampleRate

        // ── Install tap ──────────────────────────────────────────────────────
        //
        // ⚠️  This closure runs on AVAudio's REALTIME thread (RealtimeMessenger.mServiceQueue).
        //
        // Rules for this closure:
        //   • MUST NOT create Task { @MainActor in } — crashes on macOS 26 / Swift 6
        //     because _swift_task_checkIsolatedSwift fails on non-actor queues.
        //   • MUST NOT access any @MainActor-isolated property of self directly.
        //   • Thread-safe objects (acc, conv, mono16k, ratio) are captured by value.
        //   • Hop back to main thread via DispatchQueue.main.async (GCD, not Swift concurrency).
        //
        let acc = accumulator  // @unchecked Sendable — safe capture

        inputNode.installTap(onBus: 0, bufferSize: 1024, format: hwFormat) { [weak self, acc] buffer, _ in

            // 1. Resample to wire format
            let capacity = AVAudioFrameCount(Double(buffer.frameLength) * ratio + 2)
            guard let outBuf = AVAudioPCMBuffer(pcmFormat: mono16k, frameCapacity: capacity) else { return }

            // AVAudioConverter input provider — called once per convert() call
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

            // 2. Accumulate samples and get complete packets
            let samples = Array(UnsafeBufferPointer(start: ch, count: Int(outBuf.frameLength)))
            let packets = acc.push(samples)
            guard !packets.isEmpty else { return }

            // 3. Deliver on main thread using GCD (no Swift concurrency isolation check)
            DispatchQueue.main.async { [weak self] in
                guard let self else { return }
                for pkt in packets {
                    self.onSendPacket?(pkt)
                }
            }
        }

        // ── Start engine ─────────────────────────────────────────────────────
        do {
            try eng.start()
        } catch {
            print("[VoiceEngine] Engine start failed: \(error)")
            inputNode.removeTap(onBus: 0)
            return
        }

        player.play()
        self.engine     = eng
        self.playerNode = player
        self.isRunning  = true
    }

    func stop() {
        engine?.inputNode.removeTap(onBus: 0)
        playerNode?.stop()
        engine?.stop()
        engine           = nil
        playerNode       = nil
        captureConverter = nil
        accumulator.reset()
        isRunning = false
    }

    /// Feed an incoming UDP packet into the playback engine.
    func receivePacket(_ data: Data) {
        guard
            let player = playerNode,
            let format  = playFormat,
            let eng    = engine, eng.isRunning
        else { return }

        let sampleCount = data.count / 2   // 2 bytes per Int16 sample
        guard sampleCount > 0 else { return }

        guard let buf = AVAudioPCMBuffer(
            pcmFormat:     format,
            frameCapacity: AVAudioFrameCount(sampleCount)
        ) else { return }
        buf.frameLength = AVAudioFrameCount(sampleCount)

        data.withUnsafeBytes { raw in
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
