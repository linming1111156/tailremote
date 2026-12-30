#pragma once

#include <cstddef>
#include <cstdint>
#include <fstream>
#include <mutex>
#include <string>
#include <thread>
#include <windows.h>

namespace tv {

// Saves the host-side encoded video and the input packets that reached the host.
// All timestamps use the process steady clock; offsets are relative to startHostNs().
class EpisodeRecorder {
public:
    EpisodeRecorder();
    ~EpisodeRecorder();
    EpisodeRecorder(const EpisodeRecorder&) = delete;
    EpisodeRecorder& operator=(const EpisodeRecorder&) = delete;

    bool valid() const { return valid_; }
    int64_t startHostNs() const { return startHostNs_; }
    void setCodec(bool hevc);
    void setVideoFormat(int width, int height, int fps);
    void appendVideoPacket(int64_t hostNs, uint32_t rtpTs90k, const uint8_t* data, size_t size, bool key);
    void appendCursorSample(uint32_t rtpTs90k, uint64_t captureQpcNs, RECT bounds);
    void appendInputPacket(const uint8_t* data, size_t size);

private:
    int64_t relativeNs(int64_t hostNs) const;
    void monitorVideo(std::stop_token stop);
    void flushDataLocked();
    void writeDiagnosticLocked(const char* level, const char* event, const char* message);
    void writeManifest(int64_t endHostNs);

    mutable std::mutex mutex_;
    bool valid_ = false;
    bool hevc_ = false;
    bool videoStarted_ = false;
    int width_ = 0;
    int height_ = 0;
    int fps_ = 0;
    int64_t startHostNs_ = 0;
    int64_t videoTimestampOffsetNs_ = 0;
    bool videoTimestampCalibrated_ = false;
    uint64_t videoOffset_ = 0;
    int64_t lastFlushedSegment_ = -1;
    uint32_t lastPointerSeq_ = 0;
    bool hasPointerSeq_ = false;
    uint64_t videoPacketsSeen_ = 0;
    uint64_t videoKeyframesSeen_ = 0;
    uint64_t videoPacketsBeforeKeyframe_ = 0;
    uint64_t videoTimestampsBeforeStart_ = 0;
    uint64_t inputPacketsWritten_ = 0;
    uint64_t cursorSamplesWritten_ = 0;
    int64_t lastVideoPacketArrivalNs_ = 0;
    int64_t lastVideoStallReportNs_ = 0;
    bool noVideoPacketsReported_ = false;
    bool noKeyframeReported_ = false;
    std::wstring episodeDir_;
    std::ofstream video_;
    std::ofstream frames_;
    std::ofstream events_;
    std::ofstream cursorSamples_;
    std::ofstream diagnostics_;
    std::jthread monitorThread_;
};

bool recordRemoteSessionsEnabled();

} // namespace tv
