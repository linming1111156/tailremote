import CTailRTC
import CTailVision
import VideoToolbox
import Foundation

struct TailVisionStreamBudget {
    var dataSaver: Bool
    var maximum: Int

    func limit(width: Int32, height: Int32, fps: Int) -> Int {
        let limit = tailvision_bitrate_limit(dataSaver, UInt32(clamping: width), UInt32(clamping: height),
                                             UInt16(clamping: fps), UInt32(maximum))
        return max(300_000, Int(limit))
    }
}

extension TailRTCSession {
    static func bitrateCap(_ mbps: Int?) -> Int {
        let maximumMbps = 50
        return min(maximumMbps, max(1, mbps ?? maximumMbps)) * 1_000_000
    }

    func setBitrateCap(_ cap: Int) -> Bool {
        stateLock.withLock { state in
            guard state.fixedBenchmarkBitrateBps == nil, state.maxBitrateCapBps != cap else { return false }
            state.maxBitrateCapBps = cap
            if state.targetBitrateBps > cap || (state.pendingBitrateBps ?? 0) > cap {
                state.targetBitrateBps = min(cap, state.targetBitrateBps)
                state.pendingBitrateBps = state.targetBitrateBps
            }
            return true
        }
    }

    func applyBitrateLimit() {
        packetizeLock.withLock {
            guard let packetizeRTC else { return }
            let cap = stateLock.withLock { $0.maxBitrateCapBps }
            tailrtc_set_bitrate_limits(packetizeRTC, 300_000, UInt32(cap))
        }
    }

    @discardableResult
    func applyBitrateProperties(
        _ vtSession: VTCompressionSession,
        bps: Int,
        isFixed: Bool = false,
        isSettle: Bool = false,
        isKeyFrame: Bool = false,
        pixels: Int = 0,
        lowLatency: Bool,
        dataRateLimitBps: Int? = nil
    ) -> Bool {
        let effectiveBps: Int
        if isFixed {
            effectiveBps = bps
        } else if isSettle && !isKeyFrame {
            let floorBps: Int
            if pixels > 2560 * 1440 {
                floorBps = 5_000_000
            } else if pixels > 1920 * 1080 {
                floorBps = 3_500_000
            } else {
                floorBps = 2_500_000
            }
            let capBps = stateLock.withLock { $0.maxBitrateCapBps }
            effectiveBps = min(capBps, max(bps, floorBps))
        } else if isSettle {
            effectiveBps = bps
        } else {
            effectiveBps = Int(Double(bps) * 0.80)
        }
        let clamped = max(300_000, effectiveBps)
        guard writeEncoderProperty(vtSession, kVTCompressionPropertyKey_AverageBitRate, NSNumber(value: clamped)) == noErr
        else { return false }
        if !lowLatency {
            let windowSec = 0.5
            let burstMultiplier = isSettle ? 2.0 : 1.50
            let limitBps = max(300_000, dataRateLimitBps ?? clamped)
            let bytesLimit = max(30_000, Int(Double(limitBps) / 8.0 * burstMultiplier * windowSec))
            let dataRateLimits: [NSNumber] = [NSNumber(value: bytesLimit), NSNumber(value: windowSec)]
            _ = VTSessionSetProperty(
                vtSession,
                key: kVTCompressionPropertyKey_DataRateLimits,
                value: dataRateLimits as CFArray
            )
        }
        return true
    }
}
