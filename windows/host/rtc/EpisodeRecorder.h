#pragma once

#include <cstddef>
#include <cstdint>
#include <fstream>
#include <mutex>
#include <string>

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
    void appendVideoPacket(int64_t hostNs, const uint8_t* data, size_t size, bool key);
    void appendInputPacket(const uint8_t* data, size_t size);

private:
    int64_t relativeNs(int64_t hostNs) const;
    void writeManifest(int64_t endHostNs);

    mutable std::mutex mutex_;
    bool valid_ = false;
    bool hevc_ = false;
    bool videoStarted_ = false;
    int width_ = 0;
    int height_ = 0;
    int fps_ = 0;
    int64_t startHostNs_ = 0;
    uint64_t videoOffset_ = 0;
    int64_t lastFlushedSegment_ = -1;
    uint32_t lastPointerSeq_ = 0;
    bool hasPointerSeq_ = false;
    std::wstring episodeDir_;
    std::ofstream video_;
    std::ofstream frames_;
    std::ofstream events_;
};

bool recordRemoteSessionsEnabled();

} // namespace tv
