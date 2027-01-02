#include "RtcMedia.h"
#include "video_budget.h"
#include "../media/MediaClock.h"
#include "../media/CapturePolicy.h"
#include "../media/DesktopSync.h"
#include "../media/SceneRateBudget.h"
#include "media_clock.h"
#include <roapi.h>
#include <algorithm>
#include <chrono>
#include <thread>
#include <vector>

namespace tv {

VideoPipeline::VideoPipeline(Display display,
                             std::shared_ptr<StreamStats> stats,
                             VideoCodec codec,
                             H264Profile h264Profile,
                             CaptureFitPolicy fitPolicy,
                             int initialBitrate,
                             PacketCallback onPacket,
                             std::function<void(RECT, bool)> onBoundsChanged,
                             std::function<void()> onFatalStop,
                             std::function<void(bool)> onCursorEmbedded,
                             std::function<void(const char*)> onCursorShape,
                             bool hdr, std::function<void(PixelSize)> onSize,
                             std::function<void(uint32_t, uint64_t, RECT)> onFrameCursor)
    : targetBitrate_(std::max(300000, initialBitrate)) {
    worker_ = std::jthread([this, display, stats = std::move(stats), codec, h264Profile, fitPolicy, hdr,
                            onPacket = std::move(onPacket), onSize = std::move(onSize),
                            onBoundsChanged = std::move(onBoundsChanged),
                            onFatalStop = std::move(onFatalStop),
                            onCursorEmbedded = std::move(onCursorEmbedded),
                            onCursorShape = std::move(onCursorShape),
                            onFrameCursor = std::move(onFrameCursor)](std::stop_token stop) {
        Display currentDisplay = display;
        bool hdrFallback = false;
        int consecutiveErrors = 0;
        int consecutiveDesktopSwitches = 0;
        bool lastCursorEmbedded = false;
        const char* lastCursorShape = "default";
        constexpr int kMaxConsecutiveErrors = 15;
        const auto epoch = std::chrono::steady_clock::now();
        // Capture timestamps use QPC; recorder timestamps use steady_clock.
        // Measure their offset once rather than adding the pipeline start time.
        const int64_t captureClockToHostNs = std::chrono::duration_cast<std::chrono::nanoseconds>(
            epoch.time_since_epoch()).count() - static_cast<int64_t>(mediaNowNs());
        bool respawnedForDesktop = false;
        uint64_t lastVideoPtsUs = 0;

        auto targetSizeFor = [&](const Display& d, int fps) -> PixelSize {
            const int nativeW = std::max(2, static_cast<int>(std::max<LONG>(0, d.bounds.right - d.bounds.left)));
            const int nativeH = std::max(2, static_cast<int>(std::max<LONG>(0, d.bounds.bottom - d.bounds.top)));
            const uint64_t cap = stats->maxSize.load(std::memory_order_acquire);
            return fittedPixelSize(nativeW, nativeH, fps, fitPolicy.limits, int(cap >> 32), int(uint32_t(cap)));
        };

        auto refreshDisplay = [&]() -> bool {
            if (currentDisplay.window) return true;
            for (const auto& d : displays()) {
                if (d.id == currentDisplay.id) {
                    const bool boundsChanged =
                        d.bounds.left != currentDisplay.bounds.left || d.bounds.top != currentDisplay.bounds.top ||
                        d.bounds.right != currentDisplay.bounds.right || d.bounds.bottom != currentDisplay.bounds.bottom;
                    currentDisplay = d;
                    if (boundsChanged && onBoundsChanged) onBoundsChanged(d.bounds, false);
                    return true;
                }
            }
            return false;
        };

        struct ExitNotifier {
            VideoPipeline* self;
            ~ExitNotifier() {
                {
                    std::lock_guard lk(self->switchMutex_);
                    self->workerExited_ = true;
                }
                self->switchCv_.notify_all();
            }
        } exitNotifier{this};

        enum class ThreadExit { Stop, DesktopSwitch, AttachBusy, Fatal };

        auto waitForStop = [&](int ms) {
            std::unique_lock lk(switchMutex_);
            switchCv_.wait_for(lk, std::chrono::milliseconds(ms), [&] {
                return stop.stop_requested();
            });
        };

        auto runCaptureSession = [&](HDESK& assignedDesk, bool refreshOnStart) -> ThreadExit {
            DesktopSyncState sync = syncThreadInputDesktopDetailed(&assignedDesk);
            for (int attempt = 0;
                 attempt < 3 && !sync.attachedToInput &&
                 shouldRetryFreshThreadDesktopAttach(sync.lastError) && !stop.stop_requested();
                 ++attempt) {
                waitForStop(25);
                if (stop.stop_requested()) break;
                sync = syncThreadInputDesktopDetailed(&assignedDesk);
            }
            if (stop.stop_requested()) return ThreadExit::Stop;
            if (!sync.attachedToInput && sync.lastError == ERROR_BUSY) {
                std::lock_guard lock(stats->mutex);
                stats->error = formatHr(HRESULT_FROM_WIN32(ERROR_BUSY), "Switch to secure desktop");
                return ThreadExit::AttachBusy;
            }

            SetThreadExecutionState(ES_CONTINUOUS | ES_DISPLAY_REQUIRED | ES_SYSTEM_REQUIRED);
            SetThreadPriority(GetCurrentThread(), THREAD_PRIORITY_ABOVE_NORMAL);
            struct SessionCleanup {
                HRESULT roInit;
                ~SessionCleanup() {
                    if (SUCCEEDED(roInit)) RoUninitialize();
                    SetThreadExecutionState(ES_CONTINUOUS);
                }
            } sessionCleanup{RoInitialize(RO_INIT_MULTITHREADED)};

            if (refreshOnStart) {
                bool hasPending = false;
                {
                    std::lock_guard lk(switchMutex_);
                    hasPending = pendingDisplay_.has_value();
                }
                if (!hasPending && onBoundsChanged) onBoundsChanged(currentDisplay.bounds, false);
                if (!hasPending) refreshDisplay();
            }

            SoftwareBridgeRecoveryState bridgeRecovery{};
            auto captureRateSampleStart = std::chrono::steady_clock::now();
            int captureUpdatesInSample = 0;
            auto applyBridgeRecoveryPolicy = [&](Desktop& d) {
                const uint64_t nowMs = GetTickCount64();
                if (bridgeRecovery.probedPid != 0 && d.isSoftwareCapture()) {
                    recordSoftwareBridgeRecoveryFailure(bridgeRecovery, nowMs);
                }
                const uint32_t suppressedPid = softwareBridgeSuppressedPid(bridgeRecovery, nowMs);
                d.setSoftwareBridgeRecoveryPolicy(
                    softwareBridgeProbeIntervalMs(bridgeRecovery),
                    suppressedPid,
                    suppressedPid != 0u ? bridgeRecovery.suppressedUntilMs : 0u);
            };
            auto attachEncoderCallback = [&](Encoder& enc, std::atomic_uint64_t& packetCount, int width, int height, int fps) {
                enc.setPacketCallback([stats, &onPacket, &packetCount, captureClockToHostNs, width, height, fps](const EncodedPacket& p) {
                    packetCount.fetch_add(1, std::memory_order_relaxed);
                    const int64_t hostNs = captureClockToHostNs + tr_media_video_ticks_to_ns(p.pts);
                    EncodedPacket frame = p;
                    frame.width = width;
                    frame.height = height;
                    frame.fps = fps;
                    if (onPacket) onPacket(frame, static_cast<uint32_t>(p.pts), hostNs);
                    stats->encodedBytes.fetch_add(p.size, std::memory_order_relaxed);
                    std::lock_guard lock(stats->mutex);
                    stats->frames++;
                    stats->seconds += p.encodeSeconds;
                });
            };

            while (!stop.stop_requested()) {
                bool recreateRequested = false;
                bool switchRequested = false;
            std::optional<Display> pendingSwitch;
            uint64_t pendingSeq = 0;
            {
                std::lock_guard lk(switchMutex_);
                if (pendingDisplay_) {
                    pendingSwitch = std::move(pendingDisplay_);
                    pendingDisplay_.reset();
                    pendingSeq = switchSeq_;
                }
            }

            std::string iterErr;
            bool iterFailed = false;
            {
                std::atomic_uint64_t encoderPackets{0};
                HardwareEncoderWatchdog encoderWatchdog{};
                std::unique_ptr<Desktop> desktop;
                std::unique_ptr<Encoder> encoder;
                std::string implementation;
                std::vector<std::string> failed;
                int openedFps = 0;
                int appliedBitrate = 0;
                bool encoderForCpuInput = false;
                SceneRateBudget sceneBudget;

                if (pendingSwitch) {
                    const int initFps = std::max(1, stats->captureFps.load(std::memory_order_relaxed));
                    const int initRate = std::max(300000, targetBitrate_.load(std::memory_order_relaxed));
                    const auto targetSize = targetSizeFor(*pendingSwitch, initFps);
                    const bool wantHdr = hdr && !hdrFallback && codec == VideoCodec::H265 && pendingSwitch->hdr;
                    std::string switchErr;
                    desktop = Desktop::create(*pendingSwitch, &switchErr, targetSize.width, targetSize.height, wantHdr);
                    if (desktop) {
                        encoder = desktop->texture()
                            ? selectEncoder(desktop->texture(), pendingSwitch->vendor, codec,
                                            initFps, initRate, implementation, failed, &switchErr, h264Profile, desktop->isHdrOutput())
                            : selectNv12Encoder(desktop->width(), desktop->height(), codec,
                                                initFps, initRate, implementation, failed, &switchErr, h264Profile);
                        if (!encoder && desktop->isHdrOutput()) {
                            hdrFallback = true;
                            failed.clear();
                            desktop = Desktop::create(*pendingSwitch, &switchErr, targetSize.width, targetSize.height, false);
                            if (desktop) {
                                encoder = desktop->texture()
                                    ? selectEncoder(desktop->texture(), pendingSwitch->vendor, codec,
                                                    initFps, initRate, implementation, failed, &switchErr, h264Profile, false)
                                    : selectNv12Encoder(desktop->width(), desktop->height(), codec,
                                                        initFps, initRate, implementation, failed, &switchErr, h264Profile);
                            }
                        }
                    }
                    if (!desktop || !encoder) {
                        if (!desktop && checkThreadInputDesktop().mismatch) {
                            {
                                std::lock_guard lk(switchMutex_);
                                if (!pendingDisplay_ && switchSeq_ == pendingSeq && cancelledSeq_ < pendingSeq) {
                                    pendingDisplay_ = std::move(*pendingSwitch);
                                }
                            }
                            return ThreadExit::DesktopSwitch;
                        }
                        {
                            std::lock_guard lock(stats->mutex);
                            stats->error = switchErr.empty() ? "Failed to open target display" : switchErr;
                        }
                        {
                            std::lock_guard lk(switchMutex_);
                            completedSeq_ = pendingSeq;
                            switchOk_ = false;
                        }
                        switchCv_.notify_all();
                        continue;
                    }
                    openedFps = initFps;
                    appliedBitrate = initRate;
                    encoderForCpuInput = (desktop->texture() == nullptr);
                    encoderPackets.store(0, std::memory_order_release);
                    encoderWatchdog.reset(isHardwareEncoderImplementation(implementation));
                    attachEncoderCallback(*encoder, encoderPackets, desktop->width(), desktop->height(), initFps);
                    bool cancelled = false;
                    bool displayChanged = false;
                    {
                        std::lock_guard lk(switchMutex_);
                        if (cancelledSeq_ >= pendingSeq) {
                            cancelled = true;
                        } else {
                            applyingSeq_ = pendingSeq;
                            displayChanged = (currentDisplay.id != pendingSwitch->id);
                            currentDisplay = std::move(*pendingSwitch);
                            consecutiveErrors = 0;
                            stats->forceKeyFrame.store(true, std::memory_order_release);
                        }
                    }
                    if (cancelled) {
                        encoder.reset();
                        encoderPackets.store(0, std::memory_order_release);
                        encoderWatchdog.reset(false);
                        desktop.reset();
                        continue;
                    }
                    if (onSize) onSize({desktop->width(), desktop->height()});
                    {
                        std::lock_guard lock(stats->mutex);
                        stats->backend = implementation;
                        stats->width = desktop->width();
                        stats->height = desktop->height();
                        stats->hdr = desktop->isHdrOutput();
                        stats->targetBitrate = appliedBitrate;
                        stats->error.clear();
                    }
                    if (onBoundsChanged) onBoundsChanged(currentDisplay.bounds, displayChanged);
                    resetSoftwareBridgeRecovery(bridgeRecovery);
                    {
                        std::lock_guard lk(switchMutex_);
                        applyingSeq_ = 0;
                        completedSeq_ = pendingSeq;
                        switchOk_ = true;
                    }
                    switchCv_.notify_all();
                } else {
                    const int initFps = std::max(1, stats->captureFps.load(std::memory_order_relaxed));
                    const auto targetSize = targetSizeFor(currentDisplay, initFps);
                    const bool wantHdr = hdr && !hdrFallback && codec == VideoCodec::H265 && currentDisplay.hdr;
                    desktop = Desktop::create(currentDisplay, &iterErr, targetSize.width, targetSize.height, wantHdr);
                    if (!desktop) {
                        iterFailed = true;
                    } else {
                        applyBridgeRecoveryPolicy(*desktop);
                    }
                }

                if (!iterFailed) {
                    const char* lastCaptureMode = desktop->captureMode();
                    {
                        std::lock_guard lock(stats->mutex);
                        stats->capture = lastCaptureMode;
                        stats->colorConvert = desktop->colorConvertMode();
                        stats->hdr = desktop->isHdrOutput();
                    }

                    bool valid = false;
                    uint64_t lastContentUs = 0;
                    int settleRemaining = 0;
                    int lastPacedFps = 0;
                    auto lastSent = std::chrono::steady_clock::time_point{};
                    auto lastKeyRequest = std::chrono::steady_clock::time_point{};
                    auto next = std::chrono::steady_clock::now();
                    auto stillInterval = [&]() -> std::chrono::milliseconds {
                        static constexpr int kSettleIntervalsMs[6] = {35, 50, 70, 95, 120, 150};
                        if (settleRemaining > 0) {
                            const int idx = std::clamp(6 - settleRemaining, 0, 5);
                            return std::chrono::milliseconds(kSettleIntervalsMs[idx]);
                        }
                        return std::chrono::milliseconds(250);
                    };

                    while (!stop.stop_requested()) {
                        {
                            std::lock_guard lk(switchMutex_);
                            if (pendingDisplay_) {
                                switchRequested = true;
                                break;
                            }
                        }
                        const int requestedFps = std::max(1, stats->captureFps.load(std::memory_order_relaxed));
                        const auto desiredSize = targetSizeFor(currentDisplay, requestedFps);
                        const bool resize = desiredSize.width != desktop->width() || desiredSize.height != desktop->height();
                        const bool rateChange = requestedFps > openedFps || requestedFps * 2 < openedFps;
                        const bool local = encoder && (resize || rateChange) && !encoderForCpuInput &&
                                           !desktop->isHdrOutput() && implementation == "hevc_mf";
                        const bool reuse = local && encoderPackets.load(std::memory_order_relaxed) != 0;
                        const bool firstPending = local && !reuse && encoderWatchdog.hasFirstSubmit;
                        const int fps = firstPending ? std::min(openedFps, requestedFps) : requestedFps;
                        if (resize && !firstPending) {
                            encoder.reset();
                            encoderPackets.store(0, std::memory_order_release);
                            encoderWatchdog.reset(false);
                            failed.clear();
                            if (!desktop->resizeOutput(desiredSize.width, desiredSize.height, &iterErr)) {
                                iterFailed = true;
                                break;
                            }
                            valid = desktop->hasCapturedFrame();
                            next = std::chrono::steady_clock::now();
                            stats->forceKeyFrame.store(true, std::memory_order_release);
                        }
                        const auto beforeCapture = std::chrono::steady_clock::now();
                        // Frame-count GOPs stretch out during still scenes. Request an
                        // HEVC keyframe on wall time as well, for seekable recordings.
                        const bool periodicKey = codec == VideoCodec::H265 &&
                            (lastKeyRequest == std::chrono::steady_clock::time_point{} ||
                             beforeCapture - lastKeyRequest >= std::chrono::minutes(3));
                        const bool kfPending = periodicKey || stats->forceKeyFrame.load(std::memory_order_relaxed);
                        const auto frameInterval = std::chrono::microseconds(1000000 / fps);
                        const int displayHz = currentDisplay.refreshRate > 0 ? currentDisplay.refreshRate : 60;
                        const bool nativeRate = (fps >= displayHz - 1);
                        unsigned waitMs = 100;
                        if (valid) {
                            const auto sinceLast = beforeCapture - lastSent;
                            const auto still = stillInterval();
                            if (kfPending || sinceLast >= still) {
                                waitMs = 0;
                            } else {
                                const auto stillRemMs = std::chrono::duration_cast<std::chrono::milliseconds>(still - sinceLast).count();
                                const auto capMs = std::clamp<long long>(frameInterval.count() / 1000, 1, 16);
                                waitMs = static_cast<unsigned>(std::clamp<long long>(stillRemMs, 1, capMs));
                            }
                        }
                        auto res = desktop->captureFrame(waitMs, stats->showCursor.load(std::memory_order_relaxed), &iterErr);
                        const auto now = std::chrono::steady_clock::now();
                        if (bridgeRecovery.probedPid != 0 && desktop->isSoftwareCapture()) {
                            applyBridgeRecoveryPolicy(*desktop);
                        }
                        const char* captureMode = desktop->captureMode();
                        if (captureMode != lastCaptureMode) {
                            lastCaptureMode = captureMode;
                            std::lock_guard lock(stats->mutex);
                            stats->capture = captureMode;
                            stats->colorConvert = desktop->colorConvertMode();
                        }
                        const bool embedded = desktop->cursorEmbedded();
                        if (embedded != lastCursorEmbedded) {
                            lastCursorEmbedded = embedded;
                            if (onCursorEmbedded) onCursorEmbedded(embedded);
                        }
                        const char* shape = desktop->cursorShape();
                        if (shape != lastCursorShape) {
                            lastCursorShape = shape;
                            if (onCursorShape) onCursorShape(shape);
                        }
                        if (res == CaptureResult::DesktopSwitch) {
                            return ThreadExit::DesktopSwitch;
                        }
                        if (res == CaptureResult::Error) {
                            iterFailed = true;
                            break;
                        }
                        if (res == CaptureResult::Recreate) {
                            if (const uint32_t pid = desktop->probedBridgePid(); pid != 0) {
                                beginSoftwareBridgeRecovery(bridgeRecovery, pid);
                            } else {
                                resetSoftwareBridgeRecovery(bridgeRecovery);
                            }
                            recreateRequested = true;
                            break;
                        }
                        const bool changed = (res == CaptureResult::Frame);
                        const int transportRate = std::max(300000, targetBitrate_.load(std::memory_order_relaxed));
                        const int sceneRate = sceneBudget.update(now, changed, fps, transportRate,
                            stats->encodedBytes.load(std::memory_order_relaxed));
                        stats->encodedBitrate.store(sceneBudget.measuredBitrate(), std::memory_order_relaxed);
                        if (changed) ++captureUpdatesInSample;
                        const auto captureRateSampleNow = std::chrono::steady_clock::now();
                        const auto captureRateSampleElapsed = captureRateSampleNow - captureRateSampleStart;
                        if (captureRateSampleElapsed >= std::chrono::seconds(1)) {
                            const double elapsedSeconds = std::chrono::duration<double>(captureRateSampleElapsed).count();
                            stats->captureUpdateFps.store(captureUpdatesInSample / elapsedSeconds, std::memory_order_relaxed);
                            captureUpdatesInSample = 0;
                            captureRateSampleStart = captureRateSampleNow;
                        }
                        if (changed) {
                            if (!desktop->isSoftwareCapture()) {
                                resetSoftwareBridgeRecovery(bridgeRecovery);
                            }
                            consecutiveErrors = 0;
                            consecutiveDesktopSwitches = 0;
                            settleRemaining = 6;
                        }
                        valid |= changed;

                        bool encoded = false;
                        // Resend a still frame on a fast post-motion settle burst, then every 250 ms.
                        if (valid && (changed || kfPending || now - lastSent >= stillInterval())) {
                            int rate = sceneRate;
                            bool key = stats->forceKeyFrame.exchange(false, std::memory_order_acq_rel) || periodicKey;
                            // The encoder's media type and GOP are configured with openedFps.
                            // Reopen on every cadence change, including 120 -> 60, so
                            // timestamps, rate control and keyframe intervals agree.
                            if (encoder && (fps != openedFps || (rateChange && !firstPending) ||
                                            encoderForCpuInput != desktop->isSoftwareCapture())) {
                                encoder.reset();
                                encoderPackets.store(0, std::memory_order_release);
                                encoderWatchdog.reset(false);
                                failed.clear();
                            }
                            if (!encoder && onSize) onSize({desktop->width(), desktop->height()});
                            key = key || stats->forceKeyFrame.exchange(false, std::memory_order_acq_rel);
                            if (changed) {
                                rate = tr_video_frame_rate(&lastContentUs, desktop->captureTimeNs() / 1000,
                                    fps, rate, stats->motionLimit.load(std::memory_order_relaxed), key || !encoder);
                            }
                            std::string encErr;
                            bool encOk = true;
                            if (!encoder) {
                                encoder = desktop->texture()
                                    ? selectEncoder(desktop->texture(), currentDisplay.vendor, codec,
                                                    fps, rate, implementation, failed, &encErr, h264Profile, desktop->isHdrOutput(),
                                                    reuse)
                                    : selectNv12Encoder(desktop->width(), desktop->height(), codec,
                                                        fps, rate, implementation, failed, &encErr, h264Profile);
                                if (!encoder && desktop->isHdrOutput()) {
                                    hdrFallback = true;
                                    recreateRequested = true;
                                    break;
                                }
                                if (!encoder) {
                                    encOk = false;
                                } else {
                                    openedFps = fps;
                                    appliedBitrate = rate;
                                    encoderForCpuInput = (desktop->texture() == nullptr);
                                    encoderPackets.store(0, std::memory_order_release);
                                    encoderWatchdog.reset(isHardwareEncoderImplementation(implementation));
                                    attachEncoderCallback(*encoder, encoderPackets, desktop->width(), desktop->height(), fps);
                                    key = true;
                                    std::lock_guard lock(stats->mutex);
                                    stats->backend = implementation;
                                    stats->width = desktop->width();
                                    stats->height = desktop->height();
                                    stats->hdr = desktop->isHdrOutput();
                                    stats->targetBitrate = rate;
                                    stats->error.clear();
                                    stats->errorCode.clear();
                                }
                            } else if (appliedBitrate != rate &&
                                       (appliedBitrate > transportRate ||
                                        std::abs(static_cast<double>(appliedBitrate) - rate) >= std::max(10000.0, rate * 0.02))) {
                                encoder->setBitrate(rate);
                                appliedBitrate = rate;
                                std::lock_guard lock(stats->mutex);
                                stats->targetBitrate = rate;
                            }

                            if (encOk) {
                                const uint64_t captureNs = changed ? desktop->captureTimeNs() : mediaNowNs();
                                const uint64_t ptsUs = tr_media_video_pts_us(&lastVideoPtsUs, captureNs / 1000ULL);
                                // Keep the full timestamp through the encoder. Only
                                // the wire RTP timestamp wraps at 32 bits.
                                const int64_t pts90k = static_cast<int64_t>(tr_media_video_pts_90k(ptsUs));
                                const uint32_t rtpTs90k = static_cast<uint32_t>(pts90k);
                                // Window capture can have a different crop from GetWindowRect.
                                // Only report normalized desktop coordinates for monitor capture.
                                if (onFrameCursor) onFrameCursor(rtpTs90k, captureNs,
                                    currentDisplay.window ? RECT{} : currentDisplay.bounds);
                                const bool isStaticSettle = !changed && !key;
                                encOk = desktop->texture()
                                    ? encoder->encode(desktop->texture(), pts90k, key, &encErr, isStaticSettle)
                                    : encoder->encodeNv12(desktop->nv12Data(), pts90k, key, &encErr, isStaticSettle);
                                if (encOk) {
                                    const int64_t nowMs = std::chrono::duration_cast<std::chrono::milliseconds>(now - epoch).count();
                                    if (encoderWatchdog.recordSubmitAndCheckStalled(
                                            nowMs, encoderPackets.load(std::memory_order_acquire))) {
                                        encOk = false;
                                        encErr = "Hardware encoder produced no output (" + implementation + ")";
                                    }
                                }
                            }

                            if (encOk) {
                                if (key) lastKeyRequest = now;
                                lastSent = now;
                                if (!changed && settleRemaining > 0) --settleRemaining;
                                encoded = true;
                                if (consecutiveErrors > 0) {
                                    consecutiveErrors = 0;
                                    std::lock_guard lock(stats->mutex);
                                    stats->error.clear();
                                    stats->errorCode.clear();
                                }
                            } else {
                                {
                                    std::lock_guard lock(stats->mutex);
                                    stats->error = encErr;
                                    stats->errorCode.clear();
                                }
                                if (encoder) {
                                    invalidateEncoderCache(implementation);
                                    failed.push_back(implementation);
                                    encoder.reset();
                                    encoderPackets.store(0, std::memory_order_release);
                                    encoderWatchdog.reset(false);
                                    stats->forceKeyFrame.store(true, std::memory_order_release);
                                } else {
                                    iterErr = encErr;
                                    iterFailed = true;
                                    break;
                                }
                            }
                        }

                        if (encoded) {
                            const auto afterEncode = std::chrono::steady_clock::now();
                            if (nativeRate && changed) {
                                const auto guardInterval = (frameInterval * 3) / 4;
                                next = std::max(now + guardInterval, afterEncode);
                            } else {
                                const bool resync = (lastPacedFps != fps) ||
                                    (afterEncode - next > frameInterval * 2) ||
                                    (next - afterEncode > frameInterval * 2);
                                const auto targetNext = resync
                                    ? (now + frameInterval)
                                    : (next + frameInterval);
                                next = std::max(targetNext, afterEncode);
                            }
                            lastPacedFps = fps;
                            if (next > afterEncode) {
                                std::unique_lock lk(switchMutex_);
                                switchCv_.wait_until(lk, next, [&] {
                                    return stop.stop_requested() || pendingDisplay_.has_value();
                                });
                                if (pendingDisplay_) {
                                    switchRequested = true;
                                    break;
                                }
                            }
                        } else if (std::chrono::steady_clock::now() - beforeCapture < std::chrono::milliseconds(1)) {
                            next = std::chrono::steady_clock::now() + std::min(frameInterval, std::chrono::microseconds(16000));
                            std::unique_lock lk(switchMutex_);
                            switchCv_.wait_until(lk, next, [&] {
                                return stop.stop_requested() || pendingDisplay_.has_value();
                            });
                            if (pendingDisplay_) {
                                switchRequested = true;
                                break;
                            }
                        }
                    }
                }
            }
                if (iterFailed) {
                    if (checkThreadInputDesktop().mismatch) return ThreadExit::DesktopSwitch;
                    ++consecutiveErrors;
                    const char* errCode = resolveCaptureErrorCode(isCurrentProcessSessionLocked());
                    std::lock_guard lock(stats->mutex);
                    stats->error = iterErr.empty() ? "Windows capture failed" : iterErr;
                    stats->errorCode = errCode;
                }
                if (stop.stop_requested()) return ThreadExit::Stop;
                if (switchRequested) {
                    consecutiveErrors = 0;
                    continue;
                }
                if (recreateRequested) {
                    consecutiveErrors = 0;
                    refreshDisplay();
                    continue;
                }
                if (consecutiveErrors >= kMaxConsecutiveErrors) return ThreadExit::Fatal;
                bool hasPending = false;
                {
                    std::unique_lock lk(switchMutex_);
                    switchCv_.wait_for(lk, std::chrono::milliseconds(150), [&] {
                        return stop.stop_requested() || pendingDisplay_.has_value();
                    });
                    hasPending = pendingDisplay_.has_value();
                }
                if (!hasPending) refreshDisplay();
            }
            return ThreadExit::Stop;
        };

        while (!stop.stop_requested()) {
            HDESK assignedDesk = nullptr;
            ThreadExit exitReason = ThreadExit::Stop;
            std::thread captureThread([&] {
                exitReason = runCaptureSession(assignedDesk, respawnedForDesktop);
            });
            captureThread.join();
            if (assignedDesk) CloseDesktop(assignedDesk);
            respawnedForDesktop = false;

            if (stop.stop_requested()) break;
            int backoffMs = 0;
            if (exitReason == ThreadExit::DesktopSwitch) {
                respawnedForDesktop = true;
                stats->forceKeyFrame.store(true, std::memory_order_release);
                backoffMs = desktopRespawnBackoffMs(++consecutiveDesktopSwitches);
                if (consecutiveDesktopSwitches > 5) ++consecutiveErrors;
            } else if (exitReason == ThreadExit::AttachBusy) {
                ++consecutiveErrors;
                backoffMs = 150;
            }
            if (exitReason == ThreadExit::Fatal || consecutiveErrors >= kMaxConsecutiveErrors) {
                if (onFatalStop) onFatalStop();
                break;
            }
            if (backoffMs > 0) waitForStop(backoffMs);
        }
    });
}

void VideoPipeline::requestStop() {
    worker_.request_stop();
    std::lock_guard lk(switchMutex_);
    switchCv_.notify_all();
}

VideoPipeline::~VideoPipeline() {
    if (worker_.joinable()) {
        requestStop();
        worker_.join();
    }
}

void VideoPipeline::setTargetBitrate(int bps) {
    targetBitrate_.store(std::max(300000, bps), std::memory_order_relaxed);
}

bool VideoPipeline::switchDisplay(Display nextDisplay) {
    std::unique_lock lk(switchMutex_);
    if (workerExited_) return false;
    const uint64_t mySeq = ++switchSeq_;
    pendingDisplay_ = std::move(nextDisplay);
    switchCv_.notify_all();
    const bool done = switchCv_.wait_for(lk, std::chrono::seconds(5), [&] {
        return workerExited_ || completedSeq_ >= mySeq;
    });
    if (!done) {
        if (applyingSeq_ == mySeq) {
            switchCv_.wait(lk, [&] {
                return workerExited_ || completedSeq_ >= mySeq;
            });
        } else {
            cancelledSeq_ = std::max(cancelledSeq_, mySeq);
            if (switchSeq_ == mySeq) pendingDisplay_.reset();
            return false;
        }
    }
    if (workerExited_) return false;
    return completedSeq_ == mySeq && switchOk_;
}

} // namespace tv
