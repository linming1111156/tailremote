#include "EpisodeRecorder.h"
#include "../SettingsStore.h"
#include "../media/MediaClock.h"
#include "WinFs.h"
#include <windows.h>
#include <shlobj.h>
#include <algorithm>
#include <atomic>
#include <bit>
#include <chrono>
#include <cmath>
#include <filesystem>
#include <iomanip>
#include <sstream>
#include <string_view>

namespace tv {
namespace {
constexpr int64_t kSegmentNs = 3'000'000'000LL;
std::atomic<uint64_t> gEpisodeSeq{0};

int64_t steadyNowNs() {
    return std::chrono::duration_cast<std::chrono::nanoseconds>(
        std::chrono::steady_clock::now().time_since_epoch()).count();
}

uint16_t u16le(const uint8_t* p) {
    return static_cast<uint16_t>(p[0] | (uint16_t(p[1]) << 8));
}

uint32_t u32le(const uint8_t* p) {
    return uint32_t(p[0]) | (uint32_t(p[1]) << 8) | (uint32_t(p[2]) << 16) | (uint32_t(p[3]) << 24);
}

float f32le(const uint8_t* p) {
    return std::bit_cast<float>(u32le(p));
}

void jsonString(std::ostream& out, std::string_view value) {
    out << '"';
    for (unsigned char c : value) {
        switch (c) {
        case '"': out << "\\\""; break;
        case '\\': out << "\\\\"; break;
        case '\b': out << "\\b"; break;
        case '\f': out << "\\f"; break;
        case '\n': out << "\\n"; break;
        case '\r': out << "\\r"; break;
        case '\t': out << "\\t"; break;
        default:
            if (c < 0x20) out << "\\u00" << std::hex << std::setw(2) << std::setfill('0') << unsigned(c) << std::dec;
            else out << char(c);
        }
    }
    out << '"';
}

std::wstring recordingsRoot() {
    PWSTR programData = nullptr;
    if (FAILED(SHGetKnownFolderPath(FOLDERID_ProgramData, 0, nullptr, &programData)) || !programData) return {};
    std::wstring root = fs::join(fs::join(programData, L"TailRemote"), L"Recordings");
    CoTaskMemFree(programData);
    return root;
}

bool makeDirectory(const std::wstring& path) {
    if (CreateDirectoryW(path.c_str(), nullptr)) return true;
    if (GetLastError() != ERROR_ALREADY_EXISTS) return false;
    const DWORD attrs = GetFileAttributesW(path.c_str());
    return attrs != INVALID_FILE_ATTRIBUTES && (attrs & FILE_ATTRIBUTE_DIRECTORY) &&
           !(attrs & FILE_ATTRIBUTE_REPARSE_POINT);
}
} // namespace

bool recordRemoteSessionsEnabled() {
    const auto settings = settings::read();
    return settings["recordRemoteSessions"].boolean(false);
}

EpisodeRecorder::EpisodeRecorder() : startHostNs_(steadyNowNs()) {
    const std::wstring root = recordingsRoot();
    if (root.empty() || !makeDirectory(fs::parentPath(root)) || !makeDirectory(root)) return;

    const uint64_t seq = gEpisodeSeq.fetch_add(1, std::memory_order_relaxed);
    FILETIME ft{};
    GetSystemTimeAsFileTime(&ft);
    const uint64_t wallStamp = (uint64_t(ft.dwHighDateTime) << 32) | ft.dwLowDateTime;
    episodeDir_ = fs::join(root, L"episode-" + std::to_wstring(wallStamp) + L"-" +
                                std::to_wstring(GetCurrentProcessId()) + L"-" + std::to_wstring(seq));
    if (!makeDirectory(episodeDir_)) return;

    const auto dir = std::filesystem::path(episodeDir_);
    diagnostics_.open(dir / L"recording-diagnostics.jsonl", std::ios::binary | std::ios::trunc);
    video_.open(dir / L"video.annexb", std::ios::binary | std::ios::trunc);
    frames_.open(dir / L"frames.jsonl", std::ios::binary | std::ios::trunc);
    events_.open(dir / L"events.jsonl", std::ios::binary | std::ios::trunc);
    cursorSamples_.open(dir / L"cursor-samples.jsonl", std::ios::binary | std::ios::trunc);
    valid_ = video_.is_open() && frames_.is_open() && events_.is_open() && cursorSamples_.is_open();
    if (!valid_) {
        writeDiagnosticLocked("error", "episode_file_open_failed", "One or more recording data files could not be opened");
        return;
    }
    frames_ << "{\"type\":\"schema\",\"timestamp_unit\":\"ns_from_episode_start\",\"segment_duration_ms\":3000}\n";
    events_ << "{\"type\":\"schema\",\"timestamp_unit\":\"ns_from_episode_start\",\"segment_duration_ms\":3000}\n";
    cursorSamples_ << "{\"type\":\"schema\",\"source\":\"windows_system_cursor\",\"timestamp_unit\":\"ns_from_episode_start\"}\n";
    writeDiagnosticLocked("info", "episode_started", "Recording files opened");
    monitorThread_ = std::jthread([this](std::stop_token stop) { monitorVideo(stop); });
}

EpisodeRecorder::~EpisodeRecorder() {
    if (monitorThread_.joinable()) {
        monitorThread_.request_stop();
        monitorThread_.join();
    }
    std::lock_guard lock(mutex_);
    const int64_t end = steadyNowNs();
    flushDataLocked();
    writeDiagnosticLocked(valid_ ? "info" : "error", "episode_stopped",
                          videoStarted_ ? "Recording closed" : "Recording closed without a video keyframe");
    diagnostics_.flush();
    video_.close();
    frames_.close();
    events_.close();
    cursorSamples_.close();
    diagnostics_.close();
    writeManifest(end);
}

int64_t EpisodeRecorder::relativeNs(int64_t hostNs) const {
    return std::max<int64_t>(0, hostNs - startHostNs_);
}

void EpisodeRecorder::setCodec(bool hevc) {
    std::lock_guard lock(mutex_);
    hevc_ = hevc;
}

void EpisodeRecorder::setVideoFormat(int width, int height, int fps) {
    std::lock_guard lock(mutex_);
    if (width_ == 0 || height_ == 0) {
        width_ = std::max(0, width);
        height_ = std::max(0, height);
        fps_ = std::max(0, fps);
    }
}

void EpisodeRecorder::appendVideoPacket(int64_t hostNs, uint32_t rtpTs90k, const uint8_t* data, size_t size, bool key,
                                       int width, int height, int fps) {
    if (!data || size == 0) return;
    std::lock_guard lock(mutex_);
    if (!valid_) return;
    ++videoPacketsSeen_;
    if (key) ++videoKeyframesSeen_;
    lastVideoPacketArrivalNs_ = steadyNowNs();
    if (!videoStarted_) {
        if (!key) {
            ++videoPacketsBeforeKeyframe_;
            return;
        }
        // The first accepted encoder packet defines the episode's initial format.
        if (width > 0 && height > 0 && fps > 0) {
            width_ = width;
            height_ = height;
            fps_ = fps;
        }
        // The pipeline converts capture time into the host steady clock before
        // encoding. Do not shift video by encoder latency at episode start.
        videoStarted_ = true;
        writeDiagnosticLocked("info", "video_started_at_keyframe", "First video keyframe accepted on the capture clock");
    }
    const int64_t alignedHostNs = hostNs;
    // An already in-flight keyframe may precede the start command slightly.
    // Keep it at t=0 so the rest of the episode remains decodable.
    if (alignedHostNs < startHostNs_ && videoOffset_ != 0) {
        ++videoTimestampsBeforeStart_;
        if (videoTimestampsBeforeStart_ == 1)
            writeDiagnosticLocked("warning", "video_timestamp_before_episode_start",
                                  "Aligned encoder packet timestamp precedes the episode start clock");
        return;
    }
    const int64_t t = relativeNs(alignedHostNs);
    video_.write(reinterpret_cast<const char*>(data), static_cast<std::streamsize>(size));
    if (!video_) {
        writeDiagnosticLocked("error", "video_write_failed", "Writing video.annexb failed");
        valid_ = false;
        return;
    }
    frames_ << "{\"t_ns\":" << t << ",\"segment\":" << (t / kSegmentNs)
            << ",\"rtp_ts_90khz\":" << rtpTs90k
            << ",\"offset\":" << videoOffset_ << ",\"bytes\":" << size
            << ",\"width\":" << width << ",\"height\":" << height << ",\"fps\":" << fps
            << ",\"key\":" << (key ? "true" : "false") << "}\n";
    videoOffset_ += size;
    if (!frames_) {
        writeDiagnosticLocked("error", "frame_index_write_failed", "Writing frames.jsonl failed");
        valid_ = false;
        return;
    }
    const int64_t segment = t / kSegmentNs;
    if (segment > lastFlushedSegment_) {
        flushDataLocked();
        lastFlushedSegment_ = segment;
    }
}

void EpisodeRecorder::appendCursorSample(uint32_t rtpTs90k, uint64_t captureQpcNs, RECT bounds) {
    std::lock_guard lock(mutex_);
    if (!valid_) return;
    CURSORINFO cursor{sizeof(cursor)};
    const bool available = GetCursorInfo(&cursor) != FALSE;
    const uint64_t sampleQpcNs = mediaNowNs();
    const int64_t sampleHostNs = steadyNowNs();
    const int64_t sampleT = relativeNs(sampleHostNs);
    // Convert the capture clock to the host steady clock using the adjacent readings.
    const int64_t captureHostNs = sampleHostNs + (static_cast<int64_t>(captureQpcNs) - static_cast<int64_t>(sampleQpcNs));
    const bool hasBounds = bounds.right > bounds.left && bounds.bottom > bounds.top;
    const bool inBounds = available && hasBounds && cursor.ptScreenPos.x >= bounds.left && cursor.ptScreenPos.x < bounds.right &&
                          cursor.ptScreenPos.y >= bounds.top && cursor.ptScreenPos.y < bounds.bottom;
    cursorSamples_ << "{\"type\":\"system_cursor\",\"t_ns\":" << sampleT
                   << ",\"rtp_ts_90khz\":" << rtpTs90k << ",\"capture_t_ns\":";
    if (captureHostNs >= startHostNs_) cursorSamples_ << relativeNs(captureHostNs);
    else cursorSamples_ << "null";
    cursorSamples_ << ",\"available\":" << (available ? "true" : "false")
                   << ",\"visible\":" << (available && (cursor.flags & CURSOR_SHOWING) ? "true" : "false")
                   << ",\"in_bounds\":" << (inBounds ? "true" : "false");
    if (available) cursorSamples_ << ",\"screen_x\":" << cursor.ptScreenPos.x << ",\"screen_y\":" << cursor.ptScreenPos.y;
    if (hasBounds) cursorSamples_ << ",\"bounds\":[" << bounds.left << ',' << bounds.top << ',' << bounds.right << ',' << bounds.bottom << ']';
    if (inBounds) {
        cursorSamples_ << ",\"x\":" << double(cursor.ptScreenPos.x - bounds.left) / std::max<LONG>(1, bounds.right - bounds.left - 1)
                       << ",\"y\":" << double(cursor.ptScreenPos.y - bounds.top) / std::max<LONG>(1, bounds.bottom - bounds.top - 1);
    }
    cursorSamples_ << "}\n";
    if (!cursorSamples_) {
        writeDiagnosticLocked("error", "cursor_sample_write_failed", "Writing cursor-samples.jsonl failed");
        valid_ = false;
    } else ++cursorSamplesWritten_;
}

void EpisodeRecorder::appendInputPacket(const uint8_t* data, size_t size) {
    if (!data || size == 0) return;
    const uint8_t op = data[0];
    if (!((op == 0x01 && size == 10) || ((op == 0x02 || op == 0x03) && size == 11) ||
          (op == 0x04 && size == 15) || ((op == 0x05 || op == 0x06) && size >= 5 &&
                                         size == size_t(4 + data[3]) && data[3] > 0) ||
          (op == 0x07 && size >= 4 && u16le(data + 1) > 0 && size == size_t(3 + u16le(data + 1))))) return;
    if (op == 0x04 && (!std::isfinite(f32le(data + 7)) || !std::isfinite(f32le(data + 11)))) return;
    const int64_t t = relativeNs(steadyNowNs());
    std::lock_guard lock(mutex_);
    if (!valid_) return;
    auto& out = events_;
    if (op == 0x01) {
        const uint32_t seq = u32le(data + 6);
        if (seq != 0 && hasPointerSeq_ && static_cast<int32_t>(seq - lastPointerSeq_) <= 0) return;
        if (seq != 0) {
            lastPointerSeq_ = seq;
            hasPointerSeq_ = true;
        }
    } else if (op == 0x02 || op == 0x03) {
        const uint32_t seq = u32le(data + 7);
        if (seq != 0 && (!hasPointerSeq_ || static_cast<int32_t>(seq - lastPointerSeq_) > 0)) {
            lastPointerSeq_ = seq;
            hasPointerSeq_ = true;
        }
    }
    out << "{\"t_ns\":" << t << ",\"segment\":" << (t / kSegmentNs) << ',';
    if (op == 0x01 && size == 10) {
        out << "\"type\":\"pointer_move\",\"modifiers\":" << unsigned(data[1])
            << ",\"x\":" << (double(u16le(data + 2)) / 65535.0)
            << ",\"y\":" << (double(u16le(data + 4)) / 65535.0)
            << ",\"seq\":" << u32le(data + 6);
    } else if ((op == 0x02 || op == 0x03) && size == 11) {
        out << "\"type\":\"pointer_button\",\"action\":\"" << (op == 0x02 ? "down" : "up")
            << "\",\"modifiers\":" << unsigned(data[1]) << ",\"button\":" << unsigned(data[2])
            << ",\"x\":" << (double(u16le(data + 3)) / 65535.0)
            << ",\"y\":" << (double(u16le(data + 5)) / 65535.0)
            << ",\"seq\":" << u32le(data + 7);
    } else if (op == 0x04 && size == 15) {
        const float dx = f32le(data + 7), dy = f32le(data + 11);
        out << "\"type\":\"wheel\",\"modifiers\":" << unsigned(data[1])
            << ",\"pixel\":" << ((data[2] & 1) ? "true" : "false")
            << ",\"has_coordinates\":" << ((data[2] & 2) ? "true" : "false")
            << ",\"x\":" << (double(u16le(data + 3)) / 65535.0)
            << ",\"y\":" << (double(u16le(data + 5)) / 65535.0)
            << ",\"dx\":" << dx << ",\"dy\":" << dy;
    } else if (op == 0x05 || op == 0x06) {
        out << "\"type\":\"key\",\"action\":\"" << (op == 0x05 ? "down" : "up")
            << "\",\"modifiers\":" << unsigned(data[1]) << ",\"repeat\":" << (data[2] ? "true" : "false")
            << ",\"code\":";
        jsonString(out, std::string_view(reinterpret_cast<const char*>(data + 4), data[3]));
    } else if (op == 0x07) {
        out << "\"type\":\"text\",\"text\":";
        jsonString(out, std::string_view(reinterpret_cast<const char*>(data + 3), u16le(data + 1)));
    } else {
        return;
    }
    out << "}\n";
    if (!out) {
        writeDiagnosticLocked("error", "input_event_write_failed", "Writing events.jsonl failed");
        valid_ = false;
        return;
    }
    ++inputPacketsWritten_;
    const int64_t segment = t / kSegmentNs;
    if (segment > lastFlushedSegment_) {
        flushDataLocked();
        lastFlushedSegment_ = segment;
    }
}

void EpisodeRecorder::flushDataLocked() {
    video_.flush();
    if (video_.is_open() && !video_) {
        writeDiagnosticLocked("error", "video_flush_failed", "Flushing video.annexb failed");
        valid_ = false;
    }
    frames_.flush();
    if (frames_.is_open() && !frames_) {
        writeDiagnosticLocked("error", "frame_index_flush_failed", "Flushing frames.jsonl failed");
        valid_ = false;
    }
    events_.flush();
    if (events_.is_open() && !events_) {
        writeDiagnosticLocked("error", "input_event_flush_failed", "Flushing events.jsonl failed");
        valid_ = false;
    }
    cursorSamples_.flush();
    if (cursorSamples_.is_open() && !cursorSamples_) {
        writeDiagnosticLocked("error", "cursor_sample_flush_failed", "Flushing cursor-samples.jsonl failed");
        valid_ = false;
    }
}

void EpisodeRecorder::writeDiagnosticLocked(const char* level, const char* event, const char* message) {
    if (!diagnostics_.is_open()) return;
    diagnostics_ << "{\"t_ns\":" << relativeNs(steadyNowNs()) << ",\"level\":";
    jsonString(diagnostics_, level);
    diagnostics_ << ",\"event\":";
    jsonString(diagnostics_, event);
    diagnostics_ << ",\"message\":";
    jsonString(diagnostics_, message);
    diagnostics_ << ",\"video_packets\":" << videoPacketsSeen_
                 << ",\"keyframes\":" << videoKeyframesSeen_
                 << ",\"packets_before_first_keyframe\":" << videoPacketsBeforeKeyframe_
                 << ",\"timestamps_before_episode_start\":" << videoTimestampsBeforeStart_
                 << ",\"input_events\":" << inputPacketsWritten_ << "}\n";
    diagnostics_.flush();
}

void EpisodeRecorder::monitorVideo(std::stop_token stop) {
    using namespace std::chrono_literals;
    while (!stop.stop_requested()) {
        std::this_thread::sleep_for(1s);
        if (stop.stop_requested()) break;
        std::lock_guard lock(mutex_);
        const int64_t now = steadyNowNs();
        if (!videoStarted_ && now - startHostNs_ >= 5'000'000'000LL) {
            if (videoPacketsSeen_ == 0 && !noVideoPacketsReported_) {
                writeDiagnosticLocked("error", "video_no_packets", "No encoded video packets reached the recorder within 5 seconds");
                noVideoPacketsReported_ = true;
            } else if (videoPacketsSeen_ > 0 && !noKeyframeReported_) {
                writeDiagnosticLocked("error", "video_keyframe_missing", "Video packets arrived, but no keyframe started the episode within 5 seconds");
                noKeyframeReported_ = true;
            }
        }
        if (videoStarted_ && lastVideoPacketArrivalNs_ > 0 && now - lastVideoPacketArrivalNs_ >= 5'000'000'000LL &&
            (lastVideoStallReportNs_ == 0 || now - lastVideoStallReportNs_ >= 30'000'000'000LL)) {
            writeDiagnosticLocked("warning", "video_packet_stall", "No encoded video packet reached the recorder for 5 seconds");
            lastVideoStallReportNs_ = now;
        }
    }
}

void EpisodeRecorder::writeManifest(int64_t endHostNs) {
    if (episodeDir_.empty()) return;
    const auto path = std::filesystem::path(episodeDir_) / L"episode.json";
    std::ofstream out(path, std::ios::binary | std::ios::trunc);
    if (!out) return;
    out << "{\n  \"schema\": \"tailremote-episode-v1\",\n"
        << "  \"clock\": \"steady_clock\",\n"
        << "  \"start_host_ns\": " << startHostNs_ << ",\n"
        << "  \"end_host_ns\": " << endHostNs << ",\n"
        << "  \"duration_ns\": " << std::max<int64_t>(0, endHostNs - startHostNs_) << ",\n"
        << "  \"recorder_valid\": " << (valid_ ? "true" : "false") << ",\n"
        << "  \"video_packets_seen\": " << videoPacketsSeen_ << ",\n"
        << "  \"video_keyframes_seen\": " << videoKeyframesSeen_ << ",\n"
        << "  \"video_packets_before_first_keyframe\": " << videoPacketsBeforeKeyframe_ << ",\n"
        << "  \"video_timestamps_before_episode_start\": " << videoTimestampsBeforeStart_ << ",\n"
        << "  \"input_events_written\": " << inputPacketsWritten_ << ",\n"
        << "  \"cursor_samples_written\": " << cursorSamplesWritten_ << ",\n"
        << "  \"segment_duration_ms\": 3000,\n"
        << "  \"video\": {\"file\": \"video.annexb\", \"width\": " << width_
        << ", \"height\": " << height_ << ", \"fps\": " << fps_ << ", \"codec\": \""
        << (hevc_ ? "H265" : "H264") << "\", \"format\": \"Annex-B\", \"frames\": \"frames.jsonl\", \"format_may_change\": true},\n"
        << "  \"events\": \"events.jsonl\",\n"
        << "  \"cursor_samples\": \"cursor-samples.jsonl\",\n"
        << "  \"diagnostics\": \"recording-diagnostics.jsonl\"\n}\n";
}

} // namespace tv
