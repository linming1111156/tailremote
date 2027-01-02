import Foundation
import VideoToolbox
import XCTest
import os
@testable import TailRemote

final class VideoToolboxCapabilitiesTests: XCTestCase {
    private final class BroadcastGate: @unchecked Sendable {
        private let condition = NSCondition()
        private var opened = false

        func wait() {
            condition.lock()
            while !opened {
                condition.wait()
            }
            condition.unlock()
        }

        func open() {
            condition.lock()
            opened = true
            condition.broadcast()
            condition.unlock()
        }
    }

    func testFastCompletionCachesResultAndRunsOnce() {
        let trueRuns = OSAllocatedUnfairLock(initialState: 0)
        let trueProbe = VideoToolboxCapabilities.Probe(name: "test.true", timeout: .milliseconds(200)) {
            trueRuns.withLock { $0 += 1 }
            return true
        }
        XCTAssertEqual(trueProbe.value(), .dynamicQuality)
        XCTAssertEqual(trueProbe.value(), .dynamicQuality)
        XCTAssertEqual(trueRuns.withLock { $0 }, 1)

        let falseRuns = OSAllocatedUnfairLock(initialState: 0)
        let falseProbe = VideoToolboxCapabilities.Probe(name: "test.false", timeout: .milliseconds(200)) {
            falseRuns.withLock { $0 += 1 }
            return false
        }
        XCTAssertEqual(falseProbe.value(), .bitrateOnly)
        XCTAssertEqual(falseProbe.value(), .bitrateOnly)
        XCTAssertEqual(falseRuns.withLock { $0 }, 1)
    }

    func testConcurrentCallersShareSingleFlightProbe() {
        checkConcurrentCallers(prewarm: false)
    }

    func testConcurrentCallersJoinPrewarmedProbe() {
        checkConcurrentCallers(prewarm: true)
    }

    private func checkConcurrentCallers(prewarm: Bool) {
        let runs = OSAllocatedUnfairLock(initialState: 0)
        let started = DispatchSemaphore(value: 0)
        let waitEntered = DispatchSemaphore(value: 0)
        let gate = BroadcastGate()
        defer { gate.open() }

        let probe = VideoToolboxCapabilities.Probe(
            name: "test.singleflight",
            timeout: .seconds(5),
            wait: { group, _ in
                waitEntered.signal()
                return group.wait(timeout: .now() + .seconds(5))
            }
        ) {
            runs.withLock { $0 += 1 }
            started.signal()
            gate.wait()
            return true
        }
        if prewarm {
            probe.prewarm()
            XCTAssertEqual(started.wait(timeout: .now() + .seconds(2)), .success)
            probe.prewarm()
        }
        let results = OSAllocatedUnfairLock(initialState: [VideoToolboxCapabilities.Result]())
        let group = DispatchGroup()
        for _ in 0..<8 {
            group.enter()
            DispatchQueue.global(qos: .userInitiated).async {
                let value = probe.value()
                results.withLock { $0.append(value) }
                group.leave()
            }
        }
        for _ in 0..<8 {
            guard waitEntered.wait(timeout: .now() + .seconds(2)) == .success else {
                XCTFail("Concurrent caller did not join pending probe")
                return
            }
        }
        gate.open()
        XCTAssertEqual(group.wait(timeout: .now() + .seconds(2)), .success)
        XCTAssertEqual(runs.withLock { $0 }, 1)
        XCTAssertEqual(results.withLock { $0 }, Array(repeating: .dynamicQuality, count: 8))
    }

    func testConcurrentCallersShareOriginalDeadlineWhenStalled() {
        let runs = OSAllocatedUnfairLock(initialState: 0)
        let started = DispatchSemaphore(value: 0)
        let waitEntered = DispatchSemaphore(value: 0)
        let probeGate = BroadcastGate()
        let waitGate = BroadcastGate()
        let probeGroup = OSAllocatedUnfairLock<DispatchGroup?>(initialState: nil)
        defer {
            waitGate.open()
            probeGate.open()
            if let group = probeGroup.withLockUnchecked({ $0 }) {
                _ = group.wait(timeout: .now() + .seconds(2))
            }
        }

        let deadlines = OSAllocatedUnfairLock(initialState: [UInt64]())
        let probe = VideoToolboxCapabilities.Probe(
            name: "test.shared-deadline",
            timeout: .milliseconds(200),
            wait: { group, deadline in
                probeGroup.withLockUnchecked { $0 = group }
                deadlines.withLock { $0.append(deadline.uptimeNanoseconds) }
                waitEntered.signal()
                waitGate.wait()
                return .timedOut
            }
        ) {
            runs.withLock { $0 += 1 }
            started.signal()
            probeGate.wait()
            return true
        }

        let firstResult = OSAllocatedUnfairLock<VideoToolboxCapabilities.Result?>(initialState: nil)
        let secondResult = OSAllocatedUnfairLock<VideoToolboxCapabilities.Result?>(initialState: nil)
        let group = DispatchGroup()

        group.enter()
        DispatchQueue.global(qos: .userInitiated).async {
            let value = probe.value()
            firstResult.withLock { $0 = value }
            group.leave()
        }

        guard started.wait(timeout: .now() + .seconds(2)) == .success,
              waitEntered.wait(timeout: .now() + .seconds(2)) == .success else {
            XCTFail("First caller did not enter shared wait")
            return
        }

        group.enter()
        DispatchQueue.global(qos: .userInitiated).async {
            let value = probe.value()
            secondResult.withLock { $0 = value }
            group.leave()
        }

        guard waitEntered.wait(timeout: .now() + .seconds(2)) == .success else {
            XCTFail("Second caller did not join shared wait")
            return
        }

        waitGate.open()
        guard group.wait(timeout: .now() + .seconds(2)) == .success else {
            XCTFail("Callers did not finish after wait released")
            return
        }
        let observedDeadlines = deadlines.withLock { $0 }
        XCTAssertEqual(observedDeadlines.count, 2)
        XCTAssertEqual(observedDeadlines.first, observedDeadlines.last)
        XCTAssertEqual(firstResult.withLock { $0 }, .stalled)
        XCTAssertEqual(secondResult.withLock { $0 }, .stalled)
        XCTAssertEqual(runs.withLock { $0 }, 1)

        probeGate.open()
        guard let completionGroup = probeGroup.withLockUnchecked({ $0 }),
              completionGroup.wait(timeout: .now() + .seconds(2)) == .success else {
            XCTFail("Probe worker did not complete")
            return
        }
        XCTAssertEqual(probe.value(), .dynamicQuality)
        XCTAssertEqual(runs.withLock { $0 }, 1)
    }

    func testStalledProbeFallsBackAndBecomesNonBlockingThenPreservesLateCompletion() {
        let runs = OSAllocatedUnfairLock(initialState: 0)
        let waitCalls = OSAllocatedUnfairLock(initialState: 0)
        let started = DispatchSemaphore(value: 0)
        let gate = BroadcastGate()
        let probeGroup = OSAllocatedUnfairLock<DispatchGroup?>(initialState: nil)
        defer {
            gate.open()
            if let group = probeGroup.withLockUnchecked({ $0 }) {
                _ = group.wait(timeout: .now() + .seconds(2))
            }
        }
        let probe = VideoToolboxCapabilities.Probe(
            name: "test.stalled",
            timeout: .milliseconds(60),
            wait: { group, deadline in
                probeGroup.withLockUnchecked { $0 = group }
                waitCalls.withLock { $0 += 1 }
                return group.wait(timeout: deadline)
            }
        ) {
            runs.withLock { $0 += 1 }
            started.signal()
            gate.wait()
            return true
        }

        let firstResult = OSAllocatedUnfairLock<VideoToolboxCapabilities.Result?>(initialState: nil)
        let firstDone = DispatchGroup()
        firstDone.enter()
        DispatchQueue.global(qos: .userInitiated).async {
            let value = probe.value()
            firstResult.withLock { $0 = value }
            firstDone.leave()
        }
        guard started.wait(timeout: .now() + .seconds(2)) == .success else {
            XCTFail("Probe worker did not start")
            return
        }
        guard firstDone.wait(timeout: .now() + .seconds(2)) == .success else {
            XCTFail("First caller did not time out")
            return
        }
        XCTAssertEqual(firstResult.withLock { $0 }, .stalled)
        XCTAssertEqual(runs.withLock { $0 }, 1)
        XCTAssertEqual(waitCalls.withLock { $0 }, 1)

        let repeatValues = OSAllocatedUnfairLock(initialState: [VideoToolboxCapabilities.Result]())
        let repeatDone = DispatchGroup()
        repeatDone.enter()
        DispatchQueue.global(qos: .userInitiated).async {
            var values: [VideoToolboxCapabilities.Result] = []
            values.reserveCapacity(50)
            for _ in 0..<50 {
                values.append(probe.value())
            }
            let snapshot = values
            repeatValues.withLock { $0 = snapshot }
            repeatDone.leave()
        }
        guard repeatDone.wait(timeout: .now() + .seconds(2)) == .success else {
            XCTFail("Follow-up calls blocked after probe stalled")
            return
        }
        XCTAssertEqual(repeatValues.withLock { $0 }, Array(repeating: .stalled, count: 50))
        XCTAssertEqual(waitCalls.withLock { $0 }, 1)
        XCTAssertEqual(runs.withLock { $0 }, 1)

        gate.open()
        guard let completionGroup = probeGroup.withLockUnchecked({ $0 }),
              completionGroup.wait(timeout: .now() + .seconds(2)) == .success else {
            XCTFail("Probe worker did not complete")
            return
        }
        XCTAssertEqual(probe.value(), .dynamicQuality)
        XCTAssertEqual(waitCalls.withLock { $0 }, 1)
        XCTAssertEqual(runs.withLock { $0 }, 1)
    }

    @MainActor
    private func negotiate(_ session: TailRTCSession, dataSaver: Bool) async throws {
        let offer = """
        v=0
        o=- 1 2 IN IP4 127.0.0.1
        s=-
        t=0 0
        a=group:BUNDLE 0
        m=video 9 UDP/TLS/RTP/SAVPF 114
        c=IN IP4 127.0.0.1
        a=ice-ufrag:test
        a=ice-pwd:testpassword123456789012
        a=fingerprint:sha-256 11:22:33:44:55:66:77:88:99:AA:BB:CC:DD:EE:FF:00:11:22:33:44:55:66:77:88:99:AA:BB:CC:DD:EE:FF:00
        a=setup:active
        a=mid:0
        a=recvonly
        a=rtcp-mux
        a=rtpmap:114 H265/90000
        a=fmtp:114 level-id=120;profile-id=1;tier-flag=0;tx-mode=SRST
        """
        let options = MediaTransportOfferOptions(sdp: offer.replacingOccurrences(of: "\n", with: "\r\n") + "\r\n",
                                                 fps: 30, dataSaver: dataSaver, maxBitrateMbps: 20,
                                                 codec: "H265", hostIPs: ["127.0.0.1"])
        _ = try await session.negotiateOffer(options, onNegotiated: nil)
    }

    @MainActor
    private func prepare(_ session: TailRTCSession) async throws {
        try await negotiate(session, dataSaver: true)
        session.prepareVideoEncoder(width: 640, height: 480, color: .standard,
                                    generation: session.advanceVideoEncoderGeneration())
    }

    @MainActor
    func testStalledSessionUsesRealtimeAverageBitrate() async throws {
        let session = try TailRTCSession(useSystemAudioCapture: false, probeCapabilities: { _ in .stalled })
        defer { session.close() }
        try await prepare(session)
        try assertPassthrough(session)
        let snapshot = await session.snapshot()
        XCTAssertNil(snapshot.dataSaver)
        XCTAssertEqual(snapshot.encoderFallbackReason, "TailVision probe timed out")
    }

    @MainActor
    func testRejectedPassthroughPropertiesDiscardEncoder() async throws {
        for rejectedKey in [kVTCompressionPropertyKey_RealTime, kVTCompressionPropertyKey_AverageBitRate] {
            let session = try TailRTCSession(useSystemAudioCapture: false, probeCapabilities: { _ in .dynamicQuality },
                                              writeEncoderProperty: { encoder, key, value in
                let enablingRealtime = key == kVTCompressionPropertyKey_RealTime && (value as? NSNumber)?.boolValue == true
                if key == kVTCompressionPropertyKey_Quality || (key == rejectedKey && (enablingRealtime || key == kVTCompressionPropertyKey_AverageBitRate)) {
                    return kVTPropertyNotSupportedErr
                }
                return VTSessionSetProperty(encoder, key: key, value: value)
            })
            defer { session.close() }
            try await prepare(session)
            XCTAssertNil(session.vtEncoder)
            let snapshot = await session.snapshot()
            XCTAssertEqual(snapshot.encoderFallbackReason, "TailVision setup failed")
        }
    }

    private func isM1TestHost() throws -> Bool {
        var name = [CChar](repeating: 0, count: 256)
        var size = name.count
        guard sysctlbyname("machdep.cpu.brand_string", &name, &size, nil, 0) == 0 else {
            throw NSError(domain: NSPOSIXErrorDomain, code: Int(errno))
        }
        return String(cString: name).split(separator: " ").starts(with: ["Apple", "M1"])
    }

    @MainActor
    func testHardwareEncoderStartupAtConstantRate() async throws {
        let session = try TailRTCSession(useSystemAudioCapture: false, probeCapabilities: { _ in .bitrateOnly })
        defer { session.close() }
        try await negotiate(session, dataSaver: false)
        session.enqueueTargetBitrate(12_000_000)
        session.prepareVideoEncoder(width: 992, height: 620, color: .standard,
                                    generation: session.advanceVideoEncoderGeneration())
        let encoder = try XCTUnwrap(session.vtEncoder?.session)
        let controller = try XCTUnwrap(session.vtEncoder?.callbackBox.tailVision)
        var buffer: CVPixelBuffer?
        let attrs = [kCVPixelBufferIOSurfacePropertiesKey: [:]] as CFDictionary
        XCTAssertEqual(CVPixelBufferCreate(nil, 992, 620, kCVPixelFormatType_420YpCbCr8BiPlanarVideoRange,
                                           attrs, &buffer), kCVReturnSuccess)
        let image = try XCTUnwrap(buffer)
        var drains = 0
        let firstFrameBytes = OSAllocatedUnfairLock(initialState: 0)
        controller.onEncodedSample = { sequence, sample in
            if sequence == 1 {
                firstFrameBytes.withLock { $0 = CMSampleBufferGetTotalSampleSize(sample) }
            }
        }
        controller.completeFrames = { encoder, timestamp in
            drains += 1
            let status = VTCompressionSessionCompleteFrames(encoder, untilPresentationTimeStamp: timestamp)
            XCTAssertEqual(status, noErr)
            return status
        }
        let expected = try isM1TestHost() ? 1 : 0
        for index in 1...2 {
            XCTAssertTrue(session.pushVideoFrame(image, timestampNs: Int64(index) * 33_333_333, forceKeyFrame: true))
            XCTAssertEqual(drains, expected)
            if index == 1 && expected == 1 {
                XCTAssertGreaterThan(firstFrameBytes.withLock { $0 }, 0)
            }
        }
        XCTAssertEqual(VTCompressionSessionCompleteFrames(encoder, untilPresentationTimeStamp: .invalid), noErr)
        XCTAssertGreaterThan(firstFrameBytes.withLock { $0 }, 0)
    }

    @MainActor
    func testLiveRateControlChangesOnHardwareEncoder() async throws {
        let requiresDrain = try isM1TestHost()
        var buffer: CVPixelBuffer?
        let attrs = [kCVPixelBufferIOSurfacePropertiesKey: [:]] as CFDictionary
        XCTAssertEqual(CVPixelBufferCreate(nil, 640, 480, kCVPixelFormatType_420YpCbCr8BiPlanarVideoRange,
                                           attrs, &buffer), kCVReturnSuccess)
        let image = try XCTUnwrap(buffer)
        for capability in [VideoToolboxCapabilities.Result.dynamicQuality, .bitrateOnly] {
            let rateKey = capability == .dynamicQuality ? kVTCompressionPropertyKey_Quality : kVTCompressionPropertyKey_ConstantBitRate
            var changes = 0
            let session = try TailRTCSession(useSystemAudioCapture: false, probeCapabilities: { _ in capability },
                                              writeEncoderProperty: { encoder, key, value in
                if key == rateKey { changes += 1 }
                if key == rateKey && requiresDrain {
                    var pending: CFTypeRef?
                    let status = withUnsafeMutablePointer(to: &pending) {
                        VTSessionCopyProperty(encoder, key: kVTCompressionPropertyKey_NumberOfPendingFrames,
                                              allocator: nil, valueOut: $0)
                    }
                    guard status == noErr, (pending as? NSNumber)?.intValue == 0 else {
                        XCTFail("Expected zero pending frames during a \(rateKey) update")
                        return kVTPropertyNotSupportedErr
                    }
                }
                return VTSessionSetProperty(encoder, key: key, value: value)
            })
            defer { session.close() }
            try await prepare(session)
            let controller = try XCTUnwrap(session.vtEncoder?.callbackBox.tailVision)
            var drains = 0
            controller.completeFrames = { encoder, timestamp in
                drains += 1
                return VTCompressionSessionCompleteFrames(encoder, untilPresentationTimeStamp: timestamp)
            }
            changes = 0
            for index in 1...24 {
                session.enqueueTargetBitrate(index.isMultiple(of: 2) ? 300_000 : 4_000_000)
                XCTAssertTrue(session.pushVideoFrame(image, timestampNs: Int64(index) * 33_333_333, forceKeyFrame: true))
            }
            XCTAssertGreaterThan(changes, 1)
            XCTAssertEqual(drains, requiresDrain ? changes + 1 : 0, "\(rateKey)")
            XCTAssertTrue(session.usesTailVision)
        }
    }

    @MainActor
    func testRejectedQualityUpdateReplacesEncoder() async throws {
        var acceptQuality = true
        let session = try TailRTCSession(useSystemAudioCapture: false, probeCapabilities: { _ in .dynamicQuality },
                                          writeEncoderProperty: { encoder, key, value in
            if key == kVTCompressionPropertyKey_Quality && !acceptQuality { return kVTPropertyNotSupportedErr }
            return VTSessionSetProperty(encoder, key: key, value: value)
        })
        defer { session.close() }
        try await prepare(session)
        XCTAssertTrue(session.usesTailVision)
        acceptQuality = false
        var buffer: CVPixelBuffer?
        let attrs = [kCVPixelBufferIOSurfacePropertiesKey: [:]] as CFDictionary
        XCTAssertEqual(CVPixelBufferCreate(nil, 640, 480, kCVPixelFormatType_420YpCbCr8BiPlanarVideoRange,
                                           attrs, &buffer), kCVReturnSuccess)
        let image = try XCTUnwrap(buffer)
        session.enqueueTargetBitrate(300_000)
        for index in 1...30 where session.usesTailVision {
            XCTAssertTrue(session.pushVideoFrame(image, timestampNs: Int64(index) * 33_333_333, forceKeyFrame: true))
        }
        try assertPassthrough(session)
        let snapshot = await session.snapshot()
        XCTAssertEqual(snapshot.encoderFallbackReason, "TailVision property update failed")
    }

    @MainActor
    private func assertPassthrough(_ session: TailRTCSession) throws {
        let encoder = try XCTUnwrap(session.vtEncoder?.session)
        func property(_ key: CFString) throws -> NSNumber {
            var value: CFTypeRef?
            XCTAssertEqual(VTSessionCopyProperty(encoder, key: key, allocator: nil, valueOut: &value), noErr)
            return try XCTUnwrap(value as? NSNumber)
        }
        XCTAssertTrue(try property(kVTCompressionPropertyKey_RealTime).boolValue)
        XCTAssertGreaterThan(try property(kVTCompressionPropertyKey_AverageBitRate).intValue, 0)
        XCTAssertNil(session.refinement())
        XCTAssertEqual(session.stateLock.withLock { $0.maxBitrateCapBps }, 20_000_000)
    }

    func testDefaultWaitTimesOutBeforeWorkerUnblocks() {
        let runs = OSAllocatedUnfairLock(initialState: 0)
        let started = DispatchSemaphore(value: 0)
        let finished = DispatchSemaphore(value: 0)
        let gate = BroadcastGate()
        defer {
            gate.open()
            _ = finished.wait(timeout: .now() + .seconds(2))
        }
        let probe = VideoToolboxCapabilities.Probe(name: "test.default-wait", timeout: .milliseconds(40)) {
            runs.withLock { $0 += 1 }
            started.signal()
            gate.wait()
            defer { finished.signal() }
            return true
        }
        let result = OSAllocatedUnfairLock<VideoToolboxCapabilities.Result?>(initialState: nil)
        let done = DispatchGroup()
        done.enter()
        DispatchQueue.global(qos: .userInitiated).async {
            let value = probe.value()
            result.withLock { $0 = value }
            done.leave()
        }
        guard started.wait(timeout: .now() + .seconds(2)) == .success else {
            XCTFail("Probe worker did not start")
            return
        }
        guard done.wait(timeout: .now() + .seconds(2)) == .success else {
            XCTFail("Default wait did not time out while worker was blocked")
            return
        }
        XCTAssertEqual(result.withLock { $0 }, .stalled)
        XCTAssertEqual(runs.withLock { $0 }, 1)
    }
}
