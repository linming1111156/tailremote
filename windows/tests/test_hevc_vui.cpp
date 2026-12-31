#include "media/hevc/HevcVuiPatcher.h"

#include <algorithm>
#include <cstdio>
#include <cstdlib>
#include <string>

using Packet = std::vector<uint8_t>;

#define CHECK(expr) do { if (!(expr)) { std::fprintf(stderr, "FAIL line %d: %s\n", __LINE__, #expr); std::exit(1); } } while (0)

// x265 Main with HRD and Main 10, limited range, video signal present, no description.
static const Packet main8{
    0x01, 0x01, 0x60, 0x00, 0x00, 0x03, 0x00, 0x90, 0x00, 0x00, 0x03, 0x00,
    0x00, 0x03, 0x00, 0x78, 0xa0, 0x02, 0x80, 0x80, 0x2d, 0x16, 0x59, 0x59,
    0xa4, 0x93, 0x2b, 0xc0, 0x50, 0x02, 0x00, 0x00, 0x03, 0x00, 0x02, 0x00,
    0x00, 0x03, 0x00, 0x78, 0xc0, 0x29, 0x30, 0xfc, 0x00, 0x02, 0x62, 0x5a,
    0x00, 0x01, 0x31, 0x2d, 0x10
};
static const Packet main10{
    0x01, 0x02, 0x20, 0x00, 0x00, 0x03, 0x00, 0x90, 0x00, 0x00, 0x03, 0x00,
    0x00, 0x03, 0x00, 0x78, 0xa0, 0x03, 0xc0, 0x80, 0x10, 0xe4, 0xd9, 0x65,
    0x66, 0x92, 0x4c, 0xaf, 0x01, 0x40, 0x08, 0x00, 0x00, 0x03, 0x00, 0x08,
    0x00, 0x00, 0x03, 0x00, 0xf0, 0x40
};

// Main 10 with a sublayer, scaling lists, explicit and predicted RPS, long-term POC and extended SAR.
static const Packet layered{
    0x03, 0x02, 0x20, 0x00, 0x00, 0x03, 0x00, 0x90, 0x00, 0x00, 0x03, 0x00,
    0x00, 0x03, 0x00, 0x78, 0xc0, 0x00, 0x02, 0x20, 0x00, 0x00, 0x03, 0x00,
    0x90, 0x00, 0x00, 0x03, 0x00, 0x00, 0x03, 0x00, 0x78, 0xa0, 0x03, 0xc0,
    0x80, 0x10, 0xe4, 0xd9, 0x45, 0x66, 0x92, 0x4f, 0xff, 0xff, 0xaa, 0xaa,
    0xaa, 0xaa, 0xaa, 0x9a, 0xf7, 0xa8, 0xaf, 0xff, 0x80, 0x02, 0x00, 0x01,
    0xd0, 0x02, 0x00, 0x00, 0x03, 0x00, 0x02, 0x00, 0x00, 0x03, 0x00, 0x3c,
    0x10
};

static std::string bits(std::span<const uint8_t> bytes) {
    std::string result;
    for (size_t i = 0; i < bytes.size(); ++i) {
        if (i >= 2 && bytes[i - 2] == 0 && bytes[i - 1] == 0) {
            CHECK(bytes[i] >= 3);
            if (bytes[i] == 3) {
                CHECK(i + 1 < bytes.size() && bytes[i + 1] <= 3);
                continue;
            }
        }
        for (int bit = 7; bit >= 0; --bit) result += (bytes[i] >> bit) & 1 ? '1' : '0';
    }
    return result;
}

static void verify(const Packet& sps, size_t flag, bool hdr, bool fourBytes) {
    Packet prefix{0, 0, 0, 1, 0x46, 1, 0x10};
    if (fourBytes) prefix.push_back(0);
    prefix.insert(prefix.end(), {0, 0, 1, 0x42, 1});
    const Packet suffix{0, 0, 0, 1, 0x44, 1, 0xc1, 0x72, 0xb4, 0x62, 0x40, 0, 0, 1, 0x26, 1, 0x80};
    Packet packet = prefix;
    packet.insert(packet.end(), sps.begin(), sps.end());
    packet.insert(packet.end(), suffix.begin(), suffix.end());
    const auto patched = tv::hevc::patchColour(packet, hdr);
    CHECK(patched.size() == packet.size() + 3);
    CHECK(std::equal(prefix.begin(), prefix.end(), patched.begin()));
    CHECK(std::equal(suffix.rbegin(), suffix.rend(), patched.rbegin()));
    const auto before = bits(sps);
    const auto after = bits(std::span(patched).subspan(prefix.size(), sps.size() + 3));
    CHECK(before[flag] == '0' && after[flag] == '1');
    CHECK(after.substr(0, flag) == before.substr(0, flag));
    CHECK(after.substr(flag + 1, 24) == (hdr ? "000010010001000000001001" : "000000010000000100000001"));
    CHECK(after.substr(flag + 25) == before.substr(flag + 1));
    CHECK(tv::hevc::patchColour(patched, !hdr).empty());
    for (size_t n = 0; n < prefix.size() + sps.size(); ++n)
        CHECK(tv::hevc::patchColour(std::span(packet).first(n), hdr).empty());
}

int main() {
    for (bool hdr : {false, true}) {
        verify(main8, 224 - 16, hdr, false);
        verify(main10, 230 - 16, hdr, true);
        verify(layered, 456 - 16, hdr, true);
    }
    Packet input{0, 0, 1, 0x42, 1};
    input.insert(input.end(), main8.begin(), main8.end());
    auto invalid = input;
    invalid[11] = 4; // invalid emulation prevention
    CHECK(tv::hevc::patchColour(invalid, true).empty());
    invalid = input;
    invalid.back() = 0x11; // invalid trailing bits
    CHECK(tv::hevc::patchColour(invalid, false).empty());
    input.insert(input.end(), invalid.begin(), invalid.end());
    CHECK(tv::hevc::patchColour(input, true).empty());
    input[3] = 0x44;
    input.resize(5 + main8.size());
    CHECK(tv::hevc::patchColour(input, true).empty());
    return 0;
}
