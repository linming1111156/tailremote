#include "../installer/TarUnpack.h"
#include "ProtectedFs.h"

#include <cstdio>
#include <cstring>
#include <fstream>
#include <string>
#include <vector>

static int g_checks = 0;

#define CHECK(cond)                                                                      \
    do {                                                                                 \
        ++g_checks;                                                                      \
        if (!(cond)) {                                                                   \
            std::fprintf(stderr, "FAIL %s:%d: %s\n", __FILE__, __LINE__, #cond);         \
            return 1;                                                                    \
        }                                                                                \
    } while (0)

struct ScopedTempDir {
    std::wstring path;
    ~ScopedTempDir() {
        if (!path.empty()) {
            tv::fs::removeAll(path);
        }
    }
};

static void appendTarEntry(std::vector<uint8_t>& tar, const char* name, char typeflag,
                           const void* payload, size_t payloadLen) {
    const size_t hdrOff = tar.size();
    tar.resize(hdrOff + 512u, 0u);
    uint8_t* hdr = tar.data() + hdrOff;
    std::memcpy(hdr, name, std::strlen(name));
    std::snprintf(reinterpret_cast<char*>(hdr + 124), 12, "%011llo",
                  static_cast<unsigned long long>(payloadLen));
    hdr[156] = static_cast<uint8_t>(typeflag);
    std::memcpy(hdr + 257, "ustar", 5);
    hdr[263] = '0';
    hdr[264] = '0';

    if (payloadLen > 0) {
        const size_t padded = (payloadLen + 511u) & ~size_t(511u);
        const size_t dataOff = tar.size();
        tar.resize(dataOff + padded, 0u);
        std::memcpy(tar.data() + dataOff, payload, payloadLen);
    }
}

static std::vector<uint8_t> makeValidTar(const char* name, const std::string& content) {
    std::vector<uint8_t> tar;
    appendTarEntry(tar, name, '0', content.data(), content.size());
    tar.resize(tar.size() + 1024u, 0u);
    return tar;
}

static bool readAllText(const std::wstring& path, std::string& out) {
    std::ifstream in(path, std::ios::binary);
    if (!in.good()) return false;
    out.assign((std::istreambuf_iterator<char>(in)), std::istreambuf_iterator<char>());
    return true;
}

int main() {
    ScopedTempDir stage{tv::fs::createProtectedStagingDir(L"TailRemoteTarTest", false)};
    CHECK(!stage.path.empty());

    const std::string payload = "hello tar unpack\n";
    const auto validTar = makeValidTar("sub/hello.txt", payload);

    // Sanity: valid archive extracts cleanly.
    {
        const std::wstring dir = tv::fs::join(stage.path, L"valid");
        CHECK(CreateDirectoryW(dir.c_str(), nullptr) != FALSE);
        DWORD winErr = 99;
        CHECK(TrTarExtractStrict(validTar.data(), validTar.size(), dir.c_str(), &winErr) == 1);
        CHECK(winErr == 0);

        std::string got;
        CHECK(readAllText(tv::fs::join(tv::fs::join(dir, L"sub"), L"hello.txt"), got));
        CHECK(got == payload);
    }

    // Truncated before a full 512-byte header block.
    {
        const std::wstring dir = tv::fs::join(stage.path, L"trunc_hdr");
        CHECK(CreateDirectoryW(dir.c_str(), nullptr) != FALSE);
        DWORD winErr = 99;
        CHECK(TrTarExtractStrict(validTar.data(), 511u, dir.c_str(), &winErr) == 0);
        CHECK(winErr == 0);
    }

    // Truncated inside entry payload / padding block.
    {
        const std::wstring dir = tv::fs::join(stage.path, L"trunc_data");
        CHECK(CreateDirectoryW(dir.c_str(), nullptr) != FALSE);
        DWORD winErr = 99;
        CHECK(TrTarExtractStrict(validTar.data(), 512u + payload.size() - 1u, dir.c_str(), &winErr) == 0);
        CHECK(winErr == 0);
        winErr = 99;
        CHECK(TrTarExtractStrict(validTar.data(), 512u + 511u, dir.c_str(), &winErr) == 0);
        CHECK(winErr == 0);
    }

    // Truncated trailing bytes after a complete entry without a zero terminator block.
    {
        const std::wstring dir = tv::fs::join(stage.path, L"trunc_tail");
        CHECK(CreateDirectoryW(dir.c_str(), nullptr) != FALSE);
        DWORD winErr = 99;
        CHECK(TrTarExtractStrict(validTar.data(), 1024u + 100u, dir.c_str(), &winErr) == 0);
        CHECK(winErr == 0);

        std::string got;
        CHECK(readAllText(tv::fs::join(tv::fs::join(dir, L"sub"), L"hello.txt"), got));
        CHECK(got == payload);
    }

    // Truncated after a GNU long-name ('L') metadata block with no following file entry.
    {
        std::vector<uint8_t> dangling;
        const char longName[] = "sub/dangling.txt";
        appendTarEntry(dangling, "././@LongLink", 'L', longName, sizeof(longName));
        const std::wstring dir = tv::fs::join(stage.path, L"trunc_longlink");
        CHECK(CreateDirectoryW(dir.c_str(), nullptr) != FALSE);
        DWORD winErr = 99;
        CHECK(TrTarExtractStrict(dangling.data(), dangling.size(), dir.c_str(), &winErr) == 0);
        CHECK(winErr == 0);
    }

    const std::wstring stagePath = stage.path;
    stage.path.clear();
    CHECK(tv::fs::removeAll(stagePath));
    std::printf("PASS: test_tar_unpack (%d checks)\n", g_checks);
    return 0;
}
