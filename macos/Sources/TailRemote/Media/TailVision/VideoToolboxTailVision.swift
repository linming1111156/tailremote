import CTailRTC
import CTailVision
import CoreVideo
import Foundation
import VideoToolbox
import os

typealias EncoderPropertyWriter = (VTCompressionSession, CFString, CFTypeRef?) -> OSStatus

final class VideoToolboxTailVision {
    struct Submission {
        let ticket: tailvision_ticket
        let refinement: Bool
        var status: OSStatus = noErr
        var seconds: Double = 0
    }

    private let analyzer: OpaquePointer?
    private let engine: OpaquePointer
    private let lock = OSAllocatedUnfairLock()
    private let streamID: UInt64
    private let peak: Double
    private let writeProperty: EncoderPropertyWriter
    private var needsFirstFrameDrain = VideoToolboxCapabilities.requiresRateControlDrain
    #if !TAILREMOTE_RELEASE_APP
    var onEncodedSample: ((UInt64, CMSampleBuffer) -> Void)?
    #endif
    var completeFrames = VTCompressionSessionCompleteFrames
    let constantRate: Bool

    init?(session: VTCompressionSession, width: Int32, height: Int32, bitsPerSecond: Int,
          fps: Int, hdr: Bool, dynamicQuality: Bool, writeProperty: @escaping EncoderPropertyWriter = VTSessionSetProperty) {
        self.writeProperty = writeProperty
        let identity = DispatchTime.now().uptimeNanoseconds
        var config = tailvision_config()
        config.stream_id = identity
        config.width = UInt32(clamping: width)
        config.height = UInt32(clamping: height)
        config.bits_per_second = UInt32(clamping: bitsPerSecond)
        config.fps = UInt16(clamping: fps)
        config.ten_bit = hdr
        config.control = dynamicQuality ? TAILVISION_QUALITY : TAILVISION_BITRATE
        guard let state = tailvision_create(&config) else { return nil }
        guard Self.apply(tailvision_current(state), to: session, write: writeProperty) == noErr else {
            tailvision_destroy(state)
            return nil
        }
        constantRate = !dynamicQuality
        streamID = identity
        engine = state
        analyzer = tailvision_analyzer_create()
        peak = hdr ? 1023 : 255
        if #available(macOS 14.4, *) {
            VTSessionSetProperty(session, key: kVTCompressionPropertyKey_CalculateMeanSquaredError,
                                 value: kCFBooleanTrue)
        }
    }

    deinit {
        tailvision_analyzer_destroy(analyzer)
        tailvision_destroy(engine)
    }

    private static func apply(_ value: tailvision_setting, to session: VTCompressionSession, write: EncoderPropertyWriter) -> OSStatus {
        if value.bits_per_second > 0 {
            return write(session, kVTCompressionPropertyKey_ConstantBitRate,
                                        NSNumber(value: Int(value.bits_per_second)))
        }
        return write(session, kVTCompressionPropertyKey_Quality,
                                    NSNumber(value: value.quality))
    }

    func prepare(session: VTCompressionSession, image: CVPixelBuffer, bitsPerSecond: Int, rateLimit: Int, fps: Int,
                 refresh: Bool, keyframe: Bool, timestamp: UInt32, sourceNs: UInt64) -> Submission? {
        var frame = tailvision_frame()
        frame.time_ns = DispatchTime.now().uptimeNanoseconds
        frame.source_ns = sourceNs
        frame.timestamp = timestamp
        frame.bits_per_second = UInt32(clamping: bitsPerSecond)
        frame.rate_limit_bps = UInt32(clamping: rateLimit)
        frame.fps = UInt16(clamping: fps)
        frame.refresh = refresh
        frame.keyframe = keyframe
        if !refresh, let analyzer { frame.content = analyze(image, using: analyzer) }

        var decision = tailvision_decision()
        guard lock.withLockUnchecked({ tailvision_decide(engine, &frame, &decision) }) else { return nil }
        let staticKeyframe = keyframe && !constantRate && decision.ticket.sequence > 1 &&
            frame.content.available && frame.content.changed == 0
        var item = Submission(ticket: decision.ticket, refinement: refresh || staticKeyframe)
        if !decision.needs_write { return item }
        if VideoToolboxCapabilities.requiresRateControlDrain {
            item.status = completeFrames(session, .invalid)
            guard item.status == noErr else { return item }
        }
        let before = DispatchTime.now().uptimeNanoseconds
        item.status = Self.apply(decision.setting, to: session, write: writeProperty)
        item.seconds = Double(DispatchTime.now().uptimeNanoseconds - before) * 1e-9
        return item
    }

    private func analyze(_ image: CVPixelBuffer, using analyzer: OpaquePointer) -> tailvision_content {
        let size: UInt8
        switch CVPixelBufferGetPixelFormatType(image) {
        case kCVPixelFormatType_420YpCbCr10BiPlanarVideoRange,
             kCVPixelFormatType_420YpCbCr10BiPlanarFullRange: size = 2
        case kCVPixelFormatType_420YpCbCr8BiPlanarFullRange,
             kCVPixelFormatType_420YpCbCr8BiPlanarVideoRange: size = 1
        default: return tailvision_content()
        }
        guard CVPixelBufferLockBaseAddress(image, .readOnly) == kCVReturnSuccess else { return tailvision_content() }
        defer { CVPixelBufferUnlockBaseAddress(image, .readOnly) }
        guard let plane = CVPixelBufferGetBaseAddressOfPlane(image, 0) else { return tailvision_content() }
        let width = CVPixelBufferGetWidthOfPlane(image, 0)
        let height = CVPixelBufferGetHeightOfPlane(image, 0)
        let pitch = CVPixelBufferGetBytesPerRowOfPlane(image, 0)
        return tailvision_analyze(analyzer, plane.assumingMemoryBound(to: UInt8.self), pitch * height, pitch,
                                  UInt32(clamping: width), UInt32(clamping: height), size)
    }

    func submit(_ item: Submission, tag: UInt64) -> Bool {
        lock.withLockUnchecked {
            tailvision_submit(engine, item.ticket, item.status == noErr, item.seconds, tag)
        }
    }

    private func ticket(_ sequence: UInt64) -> tailvision_ticket {
        tailvision_ticket(stream_id: streamID, sequence: sequence)
    }

    func tag(for sequence: UInt64) -> UInt64? {
        var tag: UInt64 = 0
        let live = lock.withLockUnchecked { tailvision_tag(engine, ticket(sequence), &tag) }
        return live ? tag : nil
    }

    private var stopReason: UnsafePointer<CChar>?

    func diagnosticFields() -> [String: Any] {
        let (setting, count, reason) = lock.withLockUnchecked {
            (tailvision_current(engine), tailvision_refinements(engine), stopReason)
        }
        var fields: [String: Any] = ["tailVisionMode": constantRate ? "bitrate" : "quality",
                                     "settleRefinements": count]
        if constantRate {
            fields["encoderBitrateBps"] = setting.bits_per_second
            fields["fallbackReason"] = "dynamic-quality-unavailable"
        } else {
            fields["quality"] = setting.quality
        }
        if let reason { fields["settleStopReason"] = String(cString: reason) }
        return fields
    }

    func nextRefresh() -> Refresh {
        lock.withLockUnchecked {
            var seconds = 0.0
            stopReason = tailvision_refresh_status(engine, DispatchTime.now().uptimeNanoseconds, &seconds)
            guard stopReason == nil else { return .done }
            return seconds > 0 ? .wait(seconds) : .ready
        }
    }

    enum Refresh {
        case done, ready, wait(Double)
    }

    func drainFirstFrameIfNeeded(_ session: VTCompressionSession) {
        guard needsFirstFrameDrain else { return }
        _ = completeFrames(session, .invalid)
        needsFirstFrameDrain = false
    }

    func failed(_ sequence: UInt64) {
        var result = tailvision_result()
        result.time_ns = DispatchTime.now().uptimeNanoseconds
        _ = lock.withLockUnchecked { tailvision_complete(engine, ticket(sequence), &result) }
    }

    func observe(bytes: Int, sent: Bool, sample: CMSampleBuffer, timeNs: UInt64, sequence: UInt64) {
        #if !TAILREMOTE_RELEASE_APP
        onEncodedSample?(sequence, sample)
        #endif
        let error = Self.rmsError(sample, peak: peak)
        var result = tailvision_result()
        result.time_ns = timeNs
        result.bytes = UInt32(clamping: bytes)
        result.sent = sent
        result.has_error = error != nil
        result.rms_error = error ?? 0
        _ = lock.withLockUnchecked { tailvision_complete(engine, ticket(sequence), &result) }
    }
}

extension TailRTCSession {
    var usesTailVision: Bool { encodeLock.withLock { vtEncoder?.callbackBox.tailVision != nil } }

    func refinement() -> VideoToolboxTailVision.Refresh? {
        let engine = encodeLock.withLock { vtEncoder?.callbackBox.tailVision }
        return engine?.nextRefresh()
    }
}

extension TailRTCSession {
    @MainActor
    func sampleOutputRate(bytes: UInt64, now: UInt64) {
        let elapsed = now - outputSample.time
        guard elapsed > 0 else { return }
        let bps = Int(Double(bytes - outputSample.bytes) * 8e9 / Double(elapsed))
        outputSample = (now, bytes, bps)
    }

    @MainActor
    func qualityFields(_ stats: inout tailrtc_stats_t) -> [String: Any] {
        let (engine, active, failed, hevc) = encodeLock.withLock {
            (vtEncoder?.callbackBox.tailVision, vtEncoder != nil, encoderFallbackReason != nil, isHEVC)
        }
        var fields = engine?.diagnosticFields() ?? [:]
        if active && engine == nil {
            fields["tailVisionMode"] = "passthrough"
            fields["fallbackReason"] = failed ? "controller-unavailable" : (hevc ? "disabled" : "codec")
        }
        if stats.negotiated_video_pt != 0 { fields["codec"] = hevc ? "H265" : "H264" }
        let (format, refinements, reason) = statsLock.withLock { ($0.keyframeFormat, $0.fixedRefinements, $0.fixedStopReason) }
        if active && engine == nil {
            fields["settleRefinements"] = refinements
            fields["settleStopReason"] = reason
        }
        codecCache.update(format)
        fields["codecProfile"] = codecCache.profile
        fields["codecLevel"] = codecCache.level
        let fmtp = withUnsafeBytes(of: &stats.negotiated_fmtp) { String(decoding: $0.prefix { $0 != 0 }, as: UTF8.self) }
        if !fmtp.isEmpty { fields["codecParameters"] = fmtp }
        fields["targetBitrateBps"] = stateLock.withLock { min($0.targetBitrateBps, $0.maxBitrateCapBps) }
        fields["outputBitrateBps"] = outputSample.bps
        return fields
    }
}

struct CodecFormatCache {
    private var previous: CMFormatDescription?
    private(set) var profile: UInt8?
    private(set) var level: UInt8?

    mutating func update(_ format: CMFormatDescription?) {
        guard previous !== format else { return }
        previous = format
        profile = nil
        level = nil
        if let format, let atoms = CMFormatDescriptionGetExtension(format, extensionKey: kCMFormatDescriptionExtension_SampleDescriptionExtensionAtoms) as? [String: Data] {
            if let config = atoms["hvcC"], config.count >= 13 {
                profile = config[1] & 31
                level = config[12]
            } else if let config = atoms["avcC"], config.count >= 4 {
                profile = config[1]
                level = config[3]
            }
        }
    }
}
