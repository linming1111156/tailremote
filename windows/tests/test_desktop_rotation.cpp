#include "../host/media/CapturePolicy.h"
#include "../host/media/Desktop.h"

#include <d3d11.h>
#include <wrl/client.h>

#include <algorithm>
#include <cmath>
#include <cstdint>
#include <cstdio>
#include <cstdlib>
#include <string>
#include <vector>

using Microsoft::WRL::ComPtr;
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

namespace tv {
struct DesktopTestAccess {
    static std::unique_ptr<Desktop> createForShaderTest(int boundsW, int boundsH, int outW, int outH) {
        std::unique_ptr<Desktop> d(new Desktop());
        d->bounds_ = {0, 0, boundsW, boundsH};
        d->width_ = outW;
        d->height_ = outH;
        const D3D_DRIVER_TYPE drivers[] = {D3D_DRIVER_TYPE_HARDWARE, D3D_DRIVER_TYPE_WARP};
        HRESULT hr = E_FAIL;
        for (auto drv : drivers) {
            hr = D3D11CreateDevice(nullptr, drv, nullptr, D3D11_CREATE_DEVICE_BGRA_SUPPORT,
                                   nullptr, 0, D3D11_SDK_VERSION, &d->device_, nullptr, &d->context_);
            if (SUCCEEDED(hr)) break;
        }
        if (FAILED(hr)) return nullptr;
        D3D11_TEXTURE2D_DESC td{};
        td.Width = static_cast<UINT>(outW);
        td.Height = static_cast<UINT>(outH);
        td.MipLevels = td.ArraySize = td.SampleDesc.Count = 1;
        td.Format = DXGI_FORMAT_NV12;
        td.BindFlags = D3D11_BIND_RENDER_TARGET | D3D11_BIND_SHADER_RESOURCE;
        if (FAILED(d->device_->CreateTexture2D(&td, nullptr, &d->surface_))) return nullptr;
        if (!d->initNv12Shader()) return nullptr;
        return d;
    }

    static bool convert(Desktop& d, ID3D11Texture2D* tex, DXGI_MODE_ROTATION rot, std::string* err) {
        return d.convert(tex, err, rot);
    }

    static ID3D11Texture2D* tonemap(Desktop& d, ID3D11Texture2D* tex, DXGI_MODE_ROTATION rot) {
        D3D11_TEXTURE2D_DESC desc{};
        tex->GetDesc(&desc);
        return d.tonemapToBgra(tex, desc, rot);
    }

    static bool canRotate(const Desktop& d) { return d.canRotateDxgi(); }
    static ID3D11DeviceContext* context(const Desktop& d) { return d.context_.Get(); }
};
} // namespace tv

namespace {
struct Rgb { uint8_t r, g, b; };

// 4 distinct asymmetric quadrant colors (Red, Green, Blue, White)
constexpr Rgb kQ00{255, 0, 0};     // Top-Left in raw landscape
constexpr Rgb kQ10{0, 255, 0};     // Top-Right in raw landscape
constexpr Rgb kQ01{0, 0, 255};     // Bottom-Left in raw landscape
constexpr Rgb kQ11{255, 255, 255}; // Bottom-Right in raw landscape

static int expectedLuma(Rgb c) {
    return static_cast<int>(std::lround(16.0 + 219.0 * (0.2126 * c.r + 0.7152 * c.g + 0.0722 * c.b) / 255.0));
}

static ComPtr<ID3D11Texture2D> createQuadrantTexture(ID3D11Device* dev, int w, int h) {
    std::vector<uint8_t> bgra(static_cast<size_t>(w) * h * 4);
    for (int y = 0; y < h; ++y) {
        for (int x = 0; x < w; ++x) {
            const Rgb c = (y < h / 2) ? ((x < w / 2) ? kQ00 : kQ10)
                                      : ((x < w / 2) ? kQ01 : kQ11);
            const size_t i = (static_cast<size_t>(y) * w + x) * 4;
            bgra[i + 0] = c.b;
            bgra[i + 1] = c.g;
            bgra[i + 2] = c.r;
            bgra[i + 3] = 255;
        }
    }
    D3D11_TEXTURE2D_DESC td{};
    td.Width = static_cast<UINT>(w);
    td.Height = static_cast<UINT>(h);
    td.MipLevels = td.ArraySize = td.SampleDesc.Count = 1;
    td.Format = DXGI_FORMAT_B8G8R8A8_UNORM;
    td.Usage = D3D11_USAGE_DEFAULT;
    td.BindFlags = D3D11_BIND_SHADER_RESOURCE;
    D3D11_SUBRESOURCE_DATA init{bgra.data(), static_cast<UINT>(w * 4), 0};
    ComPtr<ID3D11Texture2D> tex;
    CHECK(SUCCEEDED(dev->CreateTexture2D(&td, &init, &tex)));
    return tex;
}

static std::vector<uint8_t> readTexture(ID3D11Device* dev, ID3D11DeviceContext* ctx,
                                        ID3D11Texture2D* tex, int expectedW, int expectedH,
                                        int rowBytes, int rows) {
    D3D11_TEXTURE2D_DESC td{};
    tex->GetDesc(&td);
    CHECK(int(td.Width) == expectedW && int(td.Height) == expectedH);
    td.Usage = D3D11_USAGE_STAGING;
    td.BindFlags = 0;
    td.CPUAccessFlags = D3D11_CPU_ACCESS_READ;
    td.MiscFlags = 0;
    ComPtr<ID3D11Texture2D> staging;
    CHECK(SUCCEEDED(dev->CreateTexture2D(&td, nullptr, &staging)));
    ctx->CopyResource(staging.Get(), tex);
    D3D11_MAPPED_SUBRESOURCE mapped{};
    CHECK(SUCCEEDED(ctx->Map(staging.Get(), 0, D3D11_MAP_READ, 0, &mapped)));
    std::vector<uint8_t> out(static_cast<size_t>(rowBytes) * rows);
    for (int y = 0; y < rows; ++y) {
        const auto* row = static_cast<const uint8_t*>(mapped.pData) + static_cast<size_t>(y) * mapped.RowPitch;
        std::copy_n(row, rowBytes, out.data() + static_cast<size_t>(y) * rowBytes);
    }
    ctx->Unmap(staging.Get(), 0);
    return out;
}

static int expectedCb(Rgb c) {
    return static_cast<int>(std::lround(128.0 + 224.0 * (-0.114572 * c.r - 0.385428 * c.g + 0.5 * c.b) / 255.0));
}

static int expectedCr(Rgb c) {
    return static_cast<int>(std::lround(128.0 + 224.0 * (0.5 * c.r - 0.454153 * c.g - 0.045847 * c.b) / 255.0));
}

static void checkQuadrantNv12(const std::vector<uint8_t>& nv12, int w, int h,
                              Rgb tl, Rgb tr, Rgb bl, Rgb br) {
    const uint8_t* yPlane = nv12.data();
    const uint8_t* uvPlane = nv12.data() + static_cast<size_t>(w) * h;
    auto checkQ = [&](int x, int y, Rgb exp) {
        CHECK(std::abs(int(yPlane[static_cast<size_t>(y) * w + x]) - expectedLuma(exp)) <= 2);
        const size_t uvOff = static_cast<size_t>(y / 2) * w + static_cast<size_t>((x / 2) * 2);
        CHECK(std::abs(int(uvPlane[uvOff + 0]) - expectedCb(exp)) <= 3);
        CHECK(std::abs(int(uvPlane[uvOff + 1]) - expectedCr(exp)) <= 3);
    };
    const int xL = w / 4, xR = (3 * w) / 4;
    const int yT = h / 4, yB = (3 * h) / 4;
    checkQ(xL, yT, tl);
    checkQ(xR, yT, tr);
    checkQ(xL, yB, bl);
    checkQ(xR, yB, br);
}

static void checkQuadrantBgra(const std::vector<uint8_t>& bgra, int w, int h,
                              Rgb tl, Rgb tr, Rgb bl, Rgb br) {
    auto checkPx = [&](int x, int y, Rgb exp) {
        const size_t i = (static_cast<size_t>(y) * w + x) * 4;
        CHECK(std::abs(int(bgra[i + 2]) - int(exp.r)) <= 2);
        CHECK(std::abs(int(bgra[i + 1]) - int(exp.g)) <= 2);
        CHECK(std::abs(int(bgra[i + 0]) - int(exp.b)) <= 2);
    };
    const int xL = w / 4, xR = (3 * w) / 4;
    const int yT = h / 4, yB = (3 * h) / 4;
    checkPx(xL, yT, tl);
    checkPx(xR, yT, tr);
    checkPx(xL, yB, bl);
    checkPx(xR, yB, br);
}

struct RotationCase {
    DXGI_MODE_ROTATION rot;
    Rgb tl, tr, bl, br;
};

// Raw landscape: TL=kQ00(Red), TR=kQ10(Green), BL=kQ01(Blue), BR=kQ11(White)
constexpr RotationCase kCases[] = {
    {DXGI_MODE_ROTATION_IDENTITY,  kQ00, kQ10, kQ01, kQ11},
    {DXGI_MODE_ROTATION_ROTATE90,  kQ01, kQ00, kQ11, kQ10},
    {DXGI_MODE_ROTATION_ROTATE180, kQ11, kQ01, kQ10, kQ00},
    {DXGI_MODE_ROTATION_ROTATE270, kQ10, kQ11, kQ00, kQ01},
};

static void testAllRotationsNativeScaledAndResize() {
    constexpr int kSrcW = 32, kSrcH = 16;
    for (const auto& tc : kCases) {
        const FrameDims ori = dxgiOrientedDims(kSrcW, kSrcH, static_cast<uint32_t>(tc.rot));
        auto d = DesktopTestAccess::createForShaderTest(ori.width, ori.height, ori.width, ori.height);
        CHECK(d != nullptr);
        CHECK(DesktopTestAccess::canRotate(*d));

        auto src = createQuadrantTexture(d->device(), kSrcW, kSrcH);
        std::string err;
        CHECK(DesktopTestAccess::convert(*d, src.Get(), tc.rot, &err));
        auto nv12Native = readTexture(d->device(), DesktopTestAccess::context(*d), d->texture(),
                                      ori.width, ori.height, ori.width, ori.height + ori.height / 2);
        checkQuadrantNv12(nv12Native, ori.width, ori.height, tc.tl, tc.tr, tc.bl, tc.br);

        // tonemapToBgra produces upright BGRA matching oriented dimensions
        ID3D11Texture2D* mapped = DesktopTestAccess::tonemap(*d, src.Get(), tc.rot);
        CHECK(mapped != nullptr);
        auto bgra = readTexture(d->device(), DesktopTestAccess::context(*d), mapped,
                                ori.width, ori.height, ori.width * 4, ori.height);
        checkQuadrantBgra(bgra, ori.width, ori.height, tc.tl, tc.tr, tc.bl, tc.br);

        // resizeOutput re-converts cached unrotated frame with preserved rotation (downscaled 1/2)
        const int halfW = ori.width / 2;
        const int halfH = ori.height / 2;
        CHECK(d->resizeOutput(halfW, halfH, &err));
        auto nv12Scaled = readTexture(d->device(), DesktopTestAccess::context(*d), d->texture(),
                                      halfW, halfH, halfW, halfH + halfH / 2);
        checkQuadrantNv12(nv12Scaled, halfW, halfH, tc.tl, tc.tr, tc.bl, tc.br);
    }
}
} // namespace

int main() {
    testAllRotationsNativeScaledAndResize();
    std::printf("PASS test_desktop_rotation (%d checks)\n", g_checks);
    return 0;
}
