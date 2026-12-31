#include "../host/media/HevcColorMetadata.h"

#include <cstdio>
#include <cstdlib>

#define CHECK(x) do { if (!(x)) { std::fprintf(stderr, "FAIL line %d: %s\n", __LINE__, #x); std::exit(1); } } while (0)

// SPS from a generated 320x180 x265 test pattern.
static const std::vector<uint8_t> sps = {
    0x00,0x00,0x00,0x01,0x42,0x01,0x01,0x01,0x60,0x00,0x00,0x03,0x00,0x90,
    0x00,0x00,0x03,0x00,0x00,0x03,0x00,0x3c,0xa0,0x0a,0x08,0x0b,0x9f,0x79,
    0x65,0x66,0x92,0x4c,0xaf,0x01,0x68,0x08,0x00,0x00,0x03,0x00,0x08,0x00,
    0x00,0x03,0x00,0xf0,0x40
};

static void checkSignal(const std::vector<uint8_t>& nal, unsigned primaries, unsigned transfer, unsigned matrix) {
    std::vector<uint8_t> bits;
    unsigned zeros = 0;
    for (size_t i = 6; i < nal.size(); ++i) {
        const auto byte = nal[i];
        if (zeros == 2 && byte == 3) { zeros = 0; continue; }
        for (int b = 7; b >= 0; --b) bits.push_back((byte >> b) & 1);
        zeros = byte == 0 ? zeros + 1 : 0;
    }
    const auto range = tv::color_metadata::locateSignal(bits);
    CHECK(range && !range->addVui);
    size_t p = range->begin;
    auto read = [&](unsigned n) {
        unsigned value = 0;
        while (n--) { CHECK(p < bits.size()); value = value * 2 + bits[p++]; }
        return value;
    };
    CHECK(read(1) == 1);
    read(3);
    CHECK(read(1) == 0);
    CHECK(read(1) == 1);
    CHECK(read(8) == primaries);
    CHECK(read(8) == transfer);
    CHECK(read(8) == matrix);
}

int main() {
    for (const auto mode : {0, 1, 2}) {
        const bool hdr = mode == 2;
        const unsigned transfer = mode == 1 ? 13 : 1;
        const auto patched = tv::color_metadata::withColor(sps, hdr, transfer);
        CHECK(!patched.empty());
        checkSignal(patched, hdr ? 9 : 1, hdr ? 16 : transfer, hdr ? 9 : 1);
        CHECK(tv::color_metadata::withColor(patched, hdr, transfer).empty());
    }
    const std::vector<uint8_t> malformed{0, 0, 1, 0x42, 1, 0};
    CHECK(tv::color_metadata::withColor(malformed, false).empty());
    return 0;
}
