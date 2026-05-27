@preconcurrency import AVFAudio
import AVFoundation
import Foundation

// Wire format: 16-bit signed PCM, 16 kHz, mono
// Packet size: 320 samples = 20 ms per packet, 640 bytes
private let kWireSampleRate: Double  = 16_000
private let kFramesPerPacket: Int    = 320   // 20 ms @ 16 kHz
private let kVADThreshold: Float     = 0.004 // skip silent packets

/// Handles real-time audio capture and playback for voice rooms.
/// Capture: mic → convert → pack Int16 → call onSendPacket
/// Playback: call receivePacket(_:) → decode Int16 → schedule on player
@MainActor
final class VoiceEngine {

    /// Called on the main actor with a 640-byte Int16 audio packet ready to send via UDP.
    var onSendPacket: ((Data) -> Void)?

    private(set) var isRunning = false

    private var engine: AVAudioEngine?
    private var playerNode: AVAudioPlayerNode?
    private var playFormat: AVAudioFormat?   // Float32, 16 kHz, mono
    private var captureConverter: AVAudioConverter?

    // Rolling accumulator so we always send exactly kFramesPerPacket samples
    private var sampleBuffer = [Float]()

    // MARK: - Public

    func start() {
        guard !isRunning else { return }

        let eng = AVAudioEngine()

        // ── Output side ──────────────────────────────────────────────────────
        guard let mono16k = AVAudioFormat(
            commonFormat: .pcmFormatFloat32,
            sampleRate:   kWireSampleRate,
            channels:     1,
            interleaved:  false
        ) else {
            print("[VoiceEngine] Cannot create 16 kHz format")
            return
        }
        playFormat = mono16k

        let player = AVAudioPlayerNode()
        eng.attach(player)
        eng.connect(player, to: eng.mainMixerNode, format: mono16k)

        // ── Input side ───────────────────────────────────────────────────────
        let inputNode = eng.inputNode
        let hwFormat  = inputNode.inputFormat(forBus: 0)

        guard hwFormat.sampleRate > 0 else {
            print("[VoiceEngine] No audio input device found")
            return
        }

        if let conv = AVAudioConverter(from: hwFormat, to: mono16k) {
            captureConverter = conv
        } else {
            print("[VoiceEngine] Cannot create converter from \(hwFormat) to 16 kHz mono")
            return
        }

        // Install tap on the hardware input
        inputNode.installTap(
            onBus:       0,
            bufferSize:  1024,
            format:      hwFormat
        ) { [weak self] buffer, _ in
            self?.handleCapturedBuffer(buffer, from: hwFormat)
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
        engine          = nil
        playerNode      = nil
        captureConverter = nil
        sampleBuffer.removeAll()
        isRunning = false
    }

    /// Feed incoming raw UDP audio into the playback engine.
    func receivePacket(_ data: Data) {
        guard
            let player = playerNode,
            let format  = playFormat,
            let eng    = engine, eng.isRunning
        else { return }

        let sampleCount = data.count / 2   // each sample is 2 bytes (Int16)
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

    // MARK: - Private (called from audio thread)

    private func handleCapturedBuffer(_ inputBuf: AVAudioPCMBuffer, from hwFormat: AVAudioFormat) {
        guard let conv = captureConverter, let outFmt = playFormat else { return }

        // Compute expected output frame count
        let ratio    = kWireSampleRate / hwFormat.sampleRate
        let capacity = AVAudioFrameCount(Double(inputBuf.frameLength) * ratio + 2)

        guard let outBuf = AVAudioPCMBuffer(pcmFormat: outFmt, frameCapacity: capacity) else { return }

        // Use a class-box so the closure can mutate the flag safely
        final class OnceFlag: @unchecked Sendable { var fired = false }
        let flag = OnceFlag()
        let capturedBuf = inputBuf   // explicit capture to avoid Sendable warning
        let status = conv.convert(to: outBuf, error: nil) { _, outStatus in
            if flag.fired {
                outStatus.pointee = .noDataNow
                return nil
            }
            outStatus.pointee = .haveData
            flag.fired = true
            return capturedBuf
        }

        guard status != .error,
              outBuf.frameLength > 0,
              let floatCh = outBuf.floatChannelData?[0]
        else { return }

        // Accumulate samples
        let count = Int(outBuf.frameLength)
        for i in 0..<count {
            sampleBuffer.append(floatCh[i])
        }

        // Dispatch full 20 ms packets
        let sendFn = self.onSendPacket
        while sampleBuffer.count >= kFramesPerPacket {
            let chunk = Array(sampleBuffer.prefix(kFramesPerPacket))
            sampleBuffer.removeFirst(kFramesPerPacket)

            // Simple voice activity detection – skip silent frames
            let rms = sqrt(chunk.map { $0 * $0 }.reduce(0, +) / Float(chunk.count))
            guard rms >= kVADThreshold else { continue }

            // Encode Float32 → Int16
            var int16Chunk = [Int16](repeating: 0, count: chunk.count)
            for (i, s) in chunk.enumerated() {
                int16Chunk[i] = Int16(max(-1.0, min(1.0, s)) * 32_767.0)
            }
            let packet = Data(bytes: int16Chunk, count: chunk.count * 2)

            Task { @MainActor in
                sendFn?(packet)
            }
        }
    }
}
