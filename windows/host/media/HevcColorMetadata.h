#pragma once

#include <algorithm>
#include <cstddef>
#include <cstdint>
#include <optional>
#include <span>
#include <utility>
#include <vector>

namespace tv::color_metadata {

// SPS syntax is read as individual bits so a replacement can preserve all
// unrelated fields, including extensions following the VUI.
class SpsReader {
public:
    explicit SpsReader(const std::vector<uint8_t>& bits) : bits_(bits) {}
    size_t position() const { return position_; }
    bool ok() const { return ok_; }
    void skip(size_t n) {
        if (n > bits_.size() - position_) { ok_ = false; return; }
        position_ += n;
    }
    uint32_t read(unsigned n) {
        const size_t begin = position_;
        skip(n);
        if (!ok_ || n > 32) { ok_ = false; return 0; }
        uint32_t value = 0;
        for (size_t i = begin; i < position_; ++i) value = (value << 1) | bits_[i];
        return value;
    }
    uint32_t flag() { return read(1); }
    uint32_t ue() {
        unsigned zeros = 0;
        while (ok_ && !flag()) {
            if (++zeros > 30) { ok_ = false; return 0; }
        }
        const uint32_t suffix = read(zeros);
        return ((uint32_t{1} << zeros) - 1) + suffix;
    }
    void codes(unsigned count) { while (count-- && ok_) ue(); }
private:
    const std::vector<uint8_t>& bits_;
    size_t position_ = 0;
    bool ok_ = true;
};

inline bool skipProfile(SpsReader& r, unsigned sublayers) {
    r.skip(96); // general profile, constraints and level
    bool profile[7]{}, level[7]{};
    for (unsigned i = 0; i < sublayers; ++i) {
        profile[i] = r.flag() != 0;
        level[i] = r.flag() != 0;
    }
    if (sublayers) r.skip(2 * (8 - sublayers));
    for (unsigned i = 0; i < sublayers; ++i) {
        if (profile[i]) r.skip(88);
        if (level[i]) r.skip(8);
    }
    return r.ok();
}

inline bool skipScalingMatrices(SpsReader& r) {
    for (unsigned size = 0; size < 4; ++size) {
        for (unsigned matrix = 0; matrix < 6; matrix += size == 3 ? 3 : 1) {
            if (!r.flag()) {
                r.ue();
            } else {
                if (size > 1) r.ue(); // signed Exp-Golomb uses the same bit length
                r.codes(std::min(64u, 1u << (4 + 2 * size)));
            }
        }
    }
    return r.ok();
}

inline bool skipReferenceSets(SpsReader& r) {
    const unsigned sets = r.ue();
    if (sets > 64) return false;
    unsigned previousCount = 0;
    for (unsigned i = 0; i < sets; ++i) {
        unsigned count = 0;
        if (i != 0 && r.flag()) {
            r.flag(); r.ue();
            for (unsigned j = 0; j <= previousCount; ++j) {
                const bool used = r.flag() != 0;
                const bool included = used || r.flag() != 0;
                count += included ? 1u : 0u;
            }
        } else {
            const unsigned negative = r.ue(), positive = r.ue();
            if (negative > 16 || positive > 16) return false;
            count = negative + positive;
            for (unsigned j = 0; j < count; ++j) { r.ue(); r.flag(); }
        }
        if (count > 16 || !r.ok()) return false;
        previousCount = count;
    }
    return r.ok();
}

struct SignalRange {
    size_t begin, end;
    bool addVui;
    unsigned videoFormat;
};

inline std::optional<SignalRange> locateSignal(const std::vector<uint8_t>& bits) {
    SpsReader r(bits);
    r.skip(4);
    const unsigned sublayers = r.read(3);
    r.flag();
    if (sublayers > 6 || !skipProfile(r, sublayers) || r.ue() > 15) return {};
    const unsigned chroma = r.ue();
    if (chroma > 3) return {};
    if (chroma == 3) r.flag();
    const unsigned width = r.ue(), height = r.ue();
    if (!width || !height) return {};
    if (r.flag()) r.codes(4);
    if (r.ue() > 8 || r.ue() > 8) return {};
    const unsigned pocBits = r.ue() + 4;
    if (pocBits > 16) return {};
    const unsigned orderingCount = r.flag() ? sublayers + 1 : 1;
    r.codes(3 * orderingCount);
    r.codes(6);
    if (r.flag() && r.flag() && !skipScalingMatrices(r)) return {};
    r.skip(2); // AMP and SAO
    if (r.flag()) { r.skip(8); r.codes(2); r.flag(); }
    if (!skipReferenceSets(r)) return {};
    if (r.flag()) {
        const unsigned count = r.ue();
        if (count > 32) return {};
        r.skip(size_t(count) * (pocBits + 1));
    }
    r.skip(2); // temporal MVP and smoothing
    const size_t vuiFlag = r.position();
    if (!r.flag()) {
        if (!r.ok()) return {};
        return SignalRange{vuiFlag, r.position(), true, 5};
    }
    if (r.flag() && r.read(8) == 255) r.skip(32);
    if (r.flag()) r.flag(); // overscan
    const size_t begin = r.position();
    unsigned format = 5;
    if (r.flag()) {
        format = r.read(3);
        r.flag();
        if (r.flag()) r.skip(24);
    }
    if (!r.ok()) return {};
    return SignalRange{begin, r.position(), false, format <= 5 ? format : 5};
}

inline void put(std::vector<uint8_t>& bits, uint32_t value, unsigned count) {
    while (count) { --count; bits.push_back(uint8_t((value >> count) & 1)); }
}

inline bool rewriteSps(std::span<const uint8_t> ebsp, bool hdr, unsigned sdrTransfer, std::vector<uint8_t>& result) {
    if (ebsp.empty() || ebsp.size() > 65536) return false;
    std::vector<uint8_t> bits;
    unsigned zeros = 0;
    for (size_t i = 0; i < ebsp.size(); ++i) {
        const uint8_t byte = ebsp[i];
        if (zeros == 2 && byte == 3) {
            if (i + 1 >= ebsp.size() || ebsp[i + 1] > 3) return false;
            zeros = 0;
            continue;
        }
        for (int bit = 7; bit >= 0; --bit) bits.push_back((byte >> bit) & 1);
        zeros = byte == 0 ? zeros + 1 : 0;
    }
    const auto range = locateSignal(bits);
    if (!range) return false;
    std::vector<uint8_t> updated(bits.begin(), bits.begin() + range->begin);
    if (range->addVui) { put(updated, 1, 1); put(updated, 0, 2); }
    put(updated, 1, 1); // video signal present
    put(updated, range->videoFormat, 3);
    put(updated, 0, 1); // limited range
    put(updated, 1, 1); // colour description present
    put(updated, hdr ? 9 : 1, 8);  // primaries
    put(updated, hdr ? 16 : sdrTransfer, 8); // transfer
    put(updated, hdr ? 9 : 1, 8);  // matrix
    if (range->addVui) put(updated, 0, 7); // remaining optional VUI fields
    updated.insert(updated.end(), bits.begin() + range->end, bits.end());
    if (updated == bits) return false;
    // SPS ends in rbsp_stop_one_bit followed by alignment zeroes.
    while (!updated.empty() && updated.back() == 0) updated.pop_back();
    while (updated.size() % 8) updated.push_back(0);
    zeros = 0;
    for (size_t i = 0; i < updated.size(); i += 8) {
        uint8_t byte = 0;
        for (unsigned j = 0; j < 8; ++j) byte = uint8_t((byte << 1) | updated[i + j]);
        if (zeros == 2 && byte <= 3) { result.push_back(3); zeros = 0; }
        result.push_back(byte);
        zeros = byte == 0 ? zeros + 1 : 0;
    }
    return true;
}

// Empty means the original access unit should be used unchanged.
inline std::vector<uint8_t> withColor(std::span<const uint8_t> packet, bool hdr, unsigned sdrTransfer = 1) {
    auto nextStart = [&](size_t from) -> std::pair<size_t, size_t> {
        for (size_t i = from; i + 2 < packet.size(); ++i) {
            if (packet[i] || packet[i + 1]) continue;
            if (packet[i + 2] == 1) return {i, 3};
            if (i + 3 < packet.size() && !packet[i + 2] && packet[i + 3] == 1) return {i, 4};
        }
        return {packet.size(), 0};
    };
    std::vector<uint8_t> output;
    size_t copied = 0;
    auto start = nextStart(0);
    while (start.second) {
        const size_t header = start.first + start.second;
        const auto next = nextStart(header);
        size_t end = next.first;
        if (header + 2 < end && packet[header] == 0x42 && packet[header + 1] == 1) {
            const size_t payload = header + 2;
            while (end > payload && packet[end - 1] == 0) --end;
            std::vector<uint8_t> rewritten;
            if (rewriteSps(packet.subspan(payload, end - payload), hdr, sdrTransfer, rewritten)) {
                output.insert(output.end(), packet.begin() + copied, packet.begin() + payload);
                output.insert(output.end(), rewritten.begin(), rewritten.end());
                copied = end;
            }
        }
        start = next;
    }
    if (copied) output.insert(output.end(), packet.begin() + copied, packet.end());
    return output;
}

} // namespace tv::color_metadata
