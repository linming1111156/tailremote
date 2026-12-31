#include "../host/media/WgcTrayBridge.h"

#include <cstdio>
#include <cstdlib>
#include <cwchar>

using namespace tv;

static int g_checks = 0;

#define CHECK(cond)                                                                      \
    do {                                                                                 \
        ++g_checks;                                                                      \
        if (!(cond)) {                                                                   \
            std::fprintf(stderr, "FAIL %s:%d: %s\n", __FILE__, __LINE__, #cond);         \
            std::exit(1);                                                                \
        }                                                                                \
    } while (0)

static WgcBridgeStartRequest makeValidRequest(DWORD requireBorderless = 1) {
    WgcBridgeStartRequest req{};
    req.width = 1920;
    req.height = 1080;
    req.cursor = 1;
    req.hdr = 0;
    req.requireBorderless = requireBorderless;
    std::wcsncpy(req.display, L"\\\\.\\DISPLAY1", CCHDEVICENAME - 1);
    return req;
}

static void testBridgeProtocolFramingAndValidation() {
    static_assert(sizeof(WgcBridgeStartRequest) == 96);
    static_assert(sizeof(WgcBridgeReply) == 20);

    WgcBridgeStartRequest defaults{};
    CHECK(defaults.version == kWgcBridgeProtocol);
    CHECK(defaults.version == 0x34434757u);
    CHECK(defaults.requireBorderless == 1u);

    const auto borderless = makeValidRequest(1);
    CHECK(isValidWgcBridgeStartRequest(borderless));

    const auto bordered = makeValidRequest(0);
    CHECK(isValidWgcBridgeStartRequest(bordered));

    auto hdrMax = makeValidRequest(0);
    hdrMax.width = D3D11_REQ_TEXTURE2D_U_OR_V_DIMENSION;
    hdrMax.height = D3D11_REQ_TEXTURE2D_U_OR_V_DIMENSION;
    hdrMax.cursor = 0;
    hdrMax.hdr = 1;
    CHECK(isValidWgcBridgeStartRequest(hdrMax));

    auto staleProtocol = makeValidRequest(1);
    staleProtocol.version = 0x33434757u;
    CHECK(!isValidWgcBridgeStartRequest(staleProtocol));

    auto focusReq = makeValidRequest(1);
    focusReq.version = kWgcBridgeFocusProtocol;
    CHECK(!isValidWgcBridgeStartRequest(focusReq));

    auto zeroWidth = makeValidRequest(1);
    zeroWidth.width = 0;
    CHECK(!isValidWgcBridgeStartRequest(zeroWidth));

    auto zeroHeight = makeValidRequest(1);
    zeroHeight.height = 0;
    CHECK(!isValidWgcBridgeStartRequest(zeroHeight));

    auto tooWide = makeValidRequest(1);
    tooWide.width = D3D11_REQ_TEXTURE2D_U_OR_V_DIMENSION + 1;
    CHECK(!isValidWgcBridgeStartRequest(tooWide));

    auto badCursor = makeValidRequest(1);
    badCursor.cursor = 2;
    CHECK(!isValidWgcBridgeStartRequest(badCursor));

    auto badHdr = makeValidRequest(1);
    badHdr.hdr = 2;
    CHECK(!isValidWgcBridgeStartRequest(badHdr));

    auto badBorderless = makeValidRequest(2);
    CHECK(!isValidWgcBridgeStartRequest(badBorderless));

    auto unterminated = makeValidRequest(1);
    for (size_t i = 0; i < CCHDEVICENAME; ++i) {
        unterminated.display[i] = L'A';
    }
    CHECK(!isValidWgcBridgeStartRequest(unterminated));
}

int main() {
    testBridgeProtocolFramingAndValidation();
    std::printf("test_wgc_bridge: %d checks passed\n", g_checks);
    return 0;
}
