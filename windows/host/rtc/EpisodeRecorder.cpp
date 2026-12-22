#include "EpisodeRecorder.h"
#include "../SettingsStore.h"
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
    video_.open(dir / L"video.annexb", std::ios::binary | std::ios::trunc);
    frames_.open(dir / L"frames.jsonl", std::ios::binary | std::ios::trunc);
    events_.open(dir / L"events.jsonl", std::ios::binary | std::ios::trunc);
    valid_ = video_.is_open() && frames_.is_open() && events_.is_open();
    if (!valid_) {
        video_.close();
        frames_.close();
        events_.close();
        std::error_code ec;
        std::filesystem::remove_all(dir, ec);
        return;
    }
    frames_ << "{\"type\":\"schema\",\"timestamp_unit\":\"ns_from_episode_start\",\"segment_duration_ms\":3000}\n";
    events_ << "{\"type\":\"schema\",\"timestamp_unit\":\"ns_from_episode_start\",\"segment_duration_ms\":3000}\n";
}

EpisodeRecorder::~EpisodeRecorder() {
    std::lock_guard lock(mutex_);
    if (!valid_) return;
    const int64_t end = steadyNowNs();
    video_.flush();
    frames_.flush();
    events_.flush();
    video_.close();
    frames_.close();
    events_.close();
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

void EpisodeRecorder::appendVideoPacket(int64_t hostNs, const uint8_t* data, size_t size, bool key) {
    if (!data || size == 0) return;
    std::lock_guard lock(mutex_);
    if (!valid_) return;
    if (!videoStarted_) {
        if (!key || hostNs < startHostNs_) return;
        videoStarted_ = true;
    }
    const int64_t t = relativeNs(hostNs);
    video_.write(reinterpret_cast<const char*>(data), static_cast<std::streamsize>(size));
    if (!video_) { valid_ = false; return; }
    frames_ << "{\"t_ns\":" << t << ",\"segment\":" << (t / kSegmentNs)
            << ",\"offset\":" << videoOffset_ << ",\"bytes\":" << size
            << ",\"key\":" << (key ? "true" : "false") << "}\n";
    videoOffset_ += size;
    if (!frames_) valid_ = false;
    const int64_t segment = t / kSegmentNs;
    if (segment > lastFlushedSegment_) {
        video_.flush();
        frames_.flush();
        events_.flush();
        lastFlushedSegment_ = segment;
    }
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
    if (!out) valid_ = false;
    const int64_t segment = t / kSegmentNs;
    if (segment > lastFlushedSegment_) {
        video_.flush();
        frames_.flush();
        events_.flush();
        lastFlushedSegment_ = segment;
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
        << "  \"segment_duration_ms\": 3000,\n"
        << "  \"video\": {\"file\": \"video.annexb\", \"width\": " << width_
        << ", \"height\": " << height_ << ", \"fps\": " << fps_ << ", \"codec\": \""
        << (hevc_ ? "H265" : "H264") << "\", \"format\": \"Annex-B\", \"frames\": \"frames.jsonl\"},\n"
        << "  \"events\": \"events.jsonl\"\n}\n";
}

} // namespace tv
