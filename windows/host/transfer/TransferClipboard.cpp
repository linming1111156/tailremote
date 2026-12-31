#include "Transfer.h"
#include "TransferInternal.h"
#include "media/DesktopSync.h"
#include "I18n.h"
#include "WinFs.h"
#include <objbase.h>
#include <shellapi.h>
#include <shlobj.h>
#include <wincodec.h>
#include <wrl/client.h>
#include <algorithm>
#include <cctype>
#include <cstdio>
#include <cstring>
#include <cwchar>
#include <cwctype>

namespace tv {
using namespace transfer_detail;

namespace {
using Microsoft::WRL::ComPtr;

struct ScopedHGlobal {
    HGLOBAL h = nullptr;
    ScopedHGlobal() = default;
    explicit ScopedHGlobal(HGLOBAL handle) : h(handle) {}
    ~ScopedHGlobal() { if (h) GlobalFree(h); }
    ScopedHGlobal(const ScopedHGlobal&) = delete;
    ScopedHGlobal& operator=(const ScopedHGlobal&) = delete;
    ScopedHGlobal(ScopedHGlobal&& o) noexcept : h(o.h) { o.h = nullptr; }
    ScopedHGlobal& operator=(ScopedHGlobal&& o) noexcept {
        if (this != &o) { if (h) GlobalFree(h); h = o.h; o.h = nullptr; }
        return *this;
    }
    explicit operator bool() const { return h != nullptr; }
    HGLOBAL release() { HGLOBAL out = h; h = nullptr; return out; }
};

struct ClipboardOwner {
    HWND hwnd = nullptr;
    ClipboardOwner() {
        hwnd = CreateWindowExW(0, L"STATIC", L"", 0, 0, 0, 0, 0, HWND_MESSAGE, nullptr, nullptr, nullptr);
    }
    ~ClipboardOwner() {
        if (hwnd) DestroyWindow(hwnd);
    }
    ClipboardOwner(const ClipboardOwner&) = delete;
    ClipboardOwner& operator=(const ClipboardOwner&) = delete;
};

struct ScopedClipboardLock {
    std::unique_lock<std::mutex> opLock;
    bool open = false;
    ScopedClipboardLock() = default;
    ScopedClipboardLock(std::unique_lock<std::mutex> lock, bool isOpen)
        : opLock(std::move(lock)), open(isOpen) {}
    ~ScopedClipboardLock() {
        if (open) CloseClipboard();
    }
    ScopedClipboardLock(const ScopedClipboardLock&) = delete;
    ScopedClipboardLock& operator=(const ScopedClipboardLock&) = delete;
    ScopedClipboardLock(ScopedClipboardLock&& o) noexcept
        : opLock(std::move(o.opLock)), open(o.open) {
        o.open = false;
    }
    explicit operator bool() const { return open; }
    void reset() {
        if (open) {
            CloseClipboard();
            open = false;
        }
        if (opLock.owns_lock()) opLock.unlock();
    }
};

ScopedClipboardLock acquireClipboard(std::mutex& clipboardMutex, HWND owner = nullptr, int maxAttempts = 6) {
    for (int i = 0; i < maxAttempts; ++i) {
        std::unique_lock<std::mutex> lock(clipboardMutex);
        if (OpenClipboard(owner)) {
            return ScopedClipboardLock(std::move(lock), true);
        }
        lock.unlock();
        if (i + 1 < maxAttempts) Sleep(10);
    }
    return {};
}

std::string formatCfHtml(const std::string& html) {
    constexpr std::string_view kPrefix = "<!--StartFragment-->";
    constexpr std::string_view kSuffix = "<!--EndFragment-->";
    char header[160];
    int headerLen = std::snprintf(
        header, sizeof(header),
        "Version:0.9\r\nStartHTML:%010zu\r\nEndHTML:%010zu\r\nStartFragment:%010zu\r\nEndFragment:%010zu\r\n",
        size_t{0}, size_t{0}, size_t{0}, size_t{0});
    if (headerLen <= 0) return {};
    const size_t startHtml = static_cast<size_t>(headerLen);
    const size_t startFragment = startHtml + kPrefix.size();
    const size_t endFragment = startFragment + html.size();
    const size_t endHtml = endFragment + kSuffix.size();
    std::snprintf(
        header, sizeof(header),
        "Version:0.9\r\nStartHTML:%010zu\r\nEndHTML:%010zu\r\nStartFragment:%010zu\r\nEndFragment:%010zu\r\n",
        startHtml, endHtml, startFragment, endFragment);
    std::string out;
    out.reserve(endHtml);
    out.append(header, startHtml);
    out.append(kPrefix);
    out.append(html);
    out.append(kSuffix);
    return out;
}

struct DecodedClipboardImage {
    ScopedHGlobal dibv5;
    ScopedHGlobal png;
    UINT pngFormat = 0;
};

constexpr size_t kMaxEncodedClipboardImageBytes = 32u * 1024u * 1024u;
constexpr uint64_t kMaxDecodedClipboardImageBytes = 64u * 1024u * 1024u;

bool isImageExtension(const std::wstring& path) {
    auto ext = fs::extension(path);
    for (auto& ch : ext) ch = static_cast<wchar_t>(std::towlower(ch));
    return ext == L".png" || ext == L".jpg" || ext == L".jpeg" || ext == L".webp" || ext == L".gif" || ext == L".bmp";
}

std::vector<BYTE> readBoundedFileBytes(const std::wstring& path, size_t maxBytes) {
    HANDLE h = CreateFileW(path.c_str(), GENERIC_READ, FILE_SHARE_READ, nullptr, OPEN_EXISTING,
                           FILE_ATTRIBUTE_NORMAL | FILE_FLAG_OPEN_REPARSE_POINT, nullptr);
    if (h == INVALID_HANDLE_VALUE) return {};
    struct HandleGuard { HANDLE h; ~HandleGuard() { CloseHandle(h); } } guard{h};
    BY_HANDLE_FILE_INFORMATION info{};
    if (!GetFileInformationByHandle(h, &info) ||
        (info.dwFileAttributes & (FILE_ATTRIBUTE_DIRECTORY | FILE_ATTRIBUTE_REPARSE_POINT)) != 0)
        return {};
    LARGE_INTEGER fileSize{};
    if (!GetFileSizeEx(h, &fileSize) || fileSize.QuadPart <= 0 || static_cast<uint64_t>(fileSize.QuadPart) > maxBytes)
        return {};
    const size_t size = static_cast<size_t>(fileSize.QuadPart);
    std::vector<BYTE> buf(size);
    size_t offset = 0;
    while (offset < size) {
        DWORD chunk = static_cast<DWORD>(std::min<size_t>(size - offset, 1u << 20));
        DWORD got = 0;
        if (!ReadFile(h, buf.data() + offset, chunk, &got, nullptr) || got == 0) return {};
        offset += got;
    }
    return buf;
}

DecodedClipboardImage prepareClipboardImage(const std::wstring& path) {
    DecodedClipboardImage out;
    static std::mutex imageDecodeMutex;
    std::lock_guard decodeLock(imageDecodeMutex);

    // Single bounded file open/read used for both WIC decode and optional PNG clipboard publication.
    auto encoded = readBoundedFileBytes(path, kMaxEncodedClipboardImageBytes);
    if (encoded.empty()) return out;

    HRESULT coHr = CoInitializeEx(nullptr, COINIT_MULTITHREADED);
    const bool uninit = (coHr == S_OK || coHr == S_FALSE);
    struct CoGuard { bool active; ~CoGuard() { if (active) CoUninitialize(); } } coGuard{uninit};
    if (FAILED(coHr) && coHr != RPC_E_CHANGED_MODE) return out;

    ComPtr<IWICImagingFactory> factory;
    if (FAILED(CoCreateInstance(CLSID_WICImagingFactory, nullptr, CLSCTX_INPROC_SERVER, IID_PPV_ARGS(&factory))))
        return out;
    ComPtr<IWICStream> wicStream;
    if (FAILED(factory->CreateStream(&wicStream))) return out;
    if (FAILED(wicStream->InitializeFromMemory(encoded.data(), static_cast<DWORD>(encoded.size()))))
        return out;
    ComPtr<IWICBitmapDecoder> decoder;
    if (FAILED(factory->CreateDecoderFromStream(wicStream.Get(), nullptr, WICDecodeMetadataCacheOnDemand, &decoder)))
        return out;
    GUID containerFormat{};
    const bool isPngContainer = SUCCEEDED(decoder->GetContainerFormat(&containerFormat)) &&
                                InlineIsEqualGUID(containerFormat, GUID_ContainerFormatPng);

    ComPtr<IWICBitmapFrameDecode> frame;
    if (FAILED(decoder->GetFrame(0, &frame))) return out;
    UINT w = 0, h = 0;
    if (FAILED(frame->GetSize(&w, &h)) || w == 0 || h == 0 || w > 16384 || h > 16384) return out;
    const uint64_t pixelBytes = static_cast<uint64_t>(w) * static_cast<uint64_t>(h) * 4u;
    if (pixelBytes > kMaxDecodedClipboardImageBytes) return out;

    ComPtr<IWICFormatConverter> converter;
    if (FAILED(factory->CreateFormatConverter(&converter))) return out;
    if (FAILED(converter->Initialize(frame.Get(), GUID_WICPixelFormat32bppBGRA, WICBitmapDitherTypeNone, nullptr, 0.0, WICBitmapPaletteTypeCustom)))
        return out;

    ComPtr<IWICBitmapFlipRotator> flipper;
    if (FAILED(factory->CreateBitmapFlipRotator(&flipper))) return out;
    if (FAILED(flipper->Initialize(converter.Get(), WICBitmapTransformFlipVertical))) return out;

    const size_t totalBytes = sizeof(BITMAPV5HEADER) + static_cast<size_t>(pixelBytes);
    ScopedHGlobal mem(GlobalAlloc(GMEM_MOVEABLE | GMEM_ZEROINIT, totalBytes));
    if (!mem) return out;
    auto* hdr = static_cast<BITMAPV5HEADER*>(GlobalLock(mem.h));
    if (!hdr) return out;
    hdr->bV5Size = sizeof(BITMAPV5HEADER);
    hdr->bV5Width = static_cast<LONG>(w);
    hdr->bV5Height = static_cast<LONG>(h); // positive = bottom-up DIBV5
    hdr->bV5Planes = 1;
    hdr->bV5BitCount = 32;
    hdr->bV5Compression = BI_BITFIELDS;
    hdr->bV5SizeImage = static_cast<DWORD>(pixelBytes);
    hdr->bV5RedMask   = 0x00FF0000u;
    hdr->bV5GreenMask = 0x0000FF00u;
    hdr->bV5BlueMask  = 0x000000FFu;
    hdr->bV5AlphaMask = 0xFF000000u;
    hdr->bV5CSType    = LCS_sRGB;
    hdr->bV5Intent    = LCS_GM_IMAGES;
    auto* dst = reinterpret_cast<BYTE*>(hdr + 1);
    const HRESULT copyHr = flipper->CopyPixels(nullptr, w * 4u, static_cast<UINT>(pixelBytes), dst);
    GlobalUnlock(mem.h);
    if (FAILED(copyHr)) return out;

    out.dibv5 = std::move(mem);
    if (isPngContainer) {
        out.pngFormat = RegisterClipboardFormatW(L"PNG");
        if (out.pngFormat != 0) {
            ScopedHGlobal pngMem(GlobalAlloc(GMEM_MOVEABLE, encoded.size()));
            if (pngMem) {
                if (void* ptr = GlobalLock(pngMem.h)) {
                    std::memcpy(ptr, encoded.data(), encoded.size());
                    GlobalUnlock(pngMem.h);
                    out.png = std::move(pngMem);
                }
            }
        }
    }
    return out;
}

void appendLE16(std::vector<uint8_t>& out, uint16_t v) {
    out.push_back(static_cast<uint8_t>(v & 0xFFu));
    out.push_back(static_cast<uint8_t>((v >> 8) & 0xFFu));
}

void appendLE32(std::vector<uint8_t>& out, uint32_t v) {
    out.push_back(static_cast<uint8_t>(v & 0xFFu));
    out.push_back(static_cast<uint8_t>((v >> 8) & 0xFFu));
    out.push_back(static_cast<uint8_t>((v >> 16) & 0xFFu));
    out.push_back(static_cast<uint8_t>((v >> 24) & 0xFFu));
}

void appendLE64(std::vector<uint8_t>& out, uint64_t v) {
    appendLE32(out, static_cast<uint32_t>(v & 0xFFFFFFFFu));
    appendLE32(out, static_cast<uint32_t>(v >> 32));
}

std::vector<uint8_t> makeClipboardRichFrame() {
    return {0x15u};
}

std::vector<uint8_t> makeClipboardTextFrame(std::string_view text) {
    std::vector<uint8_t> frame;
    if (text.size() <= Transfer::kMaxInlineClipboardBytes) {
        frame.reserve(6u + text.size());
        frame.push_back(0x12u);
        frame.push_back(0u);
        appendLE32(frame, static_cast<uint32_t>(text.size()));
        frame.insert(frame.end(), text.data(), text.data() + text.size());
    } else {
        frame.reserve(6u);
        frame.push_back(0x12u);
        frame.push_back(1u);
        appendLE32(frame, 0u);
    }
    return frame;
}

} // namespace

void Transfer::syncSequence() {
    std::lock_guard lock(mutex_);
    lastSeq_ = GetClipboardSequenceNumber();
}

std::string Transfer::clipboardText() const {
    auto clip = acquireClipboard(clipboardMutex_);
    if (!clip) return {};
    if (isConcealedClipboard()) return {};
    if (IsClipboardFormatAvailable(CF_UNICODETEXT)) {
        std::string text;
        const auto status = readBoundedClipboardText(GetClipboardData(CF_UNICODETEXT), text);
        if (status == ClipboardTextStatus::Ok) {
            return text;
        }
        if (status == ClipboardTextStatus::TooLarge) {
            return {};
        }
    }

    const DWORD seq = GetClipboardSequenceNumber();
    const auto inspected = inspectOpenClipboard();
    clip.reset();

    if (inspected.kind != ClipboardInspectionKind::Empty &&
        inspected.kind != ClipboardInspectionKind::OpaqueFormats) {
        return {};
    }

    bool isSys = false;
    if (!fixtureDirectory_.empty() || !isLocalSystemProcess(isSys) || !isSys) {
        return {};
    }
    if (!isSafeClipboardProbeDesktop()) {
        return {};
    }
    auto probe = readUserSessionClipboard();
    if (!isSafeClipboardProbeDesktop() || GetClipboardSequenceNumber() != seq) {
        return {};
    }
    if (probe.kind == UserClipboardProbeKind::Text) {
        return probe.text;
    }
    return {};
}

bool Transfer::setClipboardText(const std::string& text, std::string* err) {
    auto fail = [&](const char* msg) { if (err) *err = msg; return false; };
    if (text.size() > kMaxClipboardTextBytes)
        return fail("Clipboard text exceeds 2 MB limit.");
    auto wide = i18n::toWide(text);
    const size_t bytes = (wide.size() + 1) * sizeof(wchar_t);
    ScopedHGlobal mem(GlobalAlloc(GMEM_MOVEABLE, bytes));
    if (!mem) return fail("Clipboard memory allocation failed.");
    if (void* ptr = GlobalLock(mem.h)) {
        std::memcpy(ptr, wide.c_str(), bytes);
        GlobalUnlock(mem.h);
    } else {
        return fail("Clipboard memory lock failed.");
    }
    ClipboardOwner owner;
    if (!owner.hwnd) return fail("Windows clipboard is busy.");
    auto clip = acquireClipboard(clipboardMutex_, owner.hwnd);
    if (!clip) return fail("Windows clipboard is busy.");
    if (!EmptyClipboard() || !SetClipboardData(CF_UNICODETEXT, mem.h)) {
        return fail("Failed to write clipboard text.");
    }
    mem.release();
    {
        std::lock_guard lock(mutex_);
        lastSeq_ = GetClipboardSequenceNumber();
    }
    return true;
}

bool Transfer::setClipboardHtml(const std::string& html, const std::string& text, std::string* err) {
    auto fail = [&](const char* msg) { if (err) *err = msg; return false; };
    if (html.size() > kMaxClipboardTextBytes || text.size() > kMaxClipboardTextBytes ||
        html.size() + text.size() > kMaxClipboardTextBytes) {
        return fail("Clipboard content exceeds 2 MB limit.");
    }
    if (html.empty()) {
        return setClipboardText(text, err);
    }
    const UINT htmlFmt = RegisterClipboardFormatW(L"HTML Format");
    if (htmlFmt == 0) return fail("Failed to register HTML clipboard format.");

    const std::string cfHtml = formatCfHtml(html);
    ScopedHGlobal htmlMem(GlobalAlloc(GMEM_MOVEABLE, cfHtml.size() + 1));
    if (!htmlMem) return fail("Clipboard memory allocation failed.");
    if (void* ptr = GlobalLock(htmlMem.h)) {
        std::memcpy(ptr, cfHtml.c_str(), cfHtml.size() + 1);
        GlobalUnlock(htmlMem.h);
    } else {
        return fail("Clipboard memory lock failed.");
    }

    ScopedHGlobal textMem;
    if (!text.empty()) {
        auto wide = i18n::toWide(text);
        const size_t bytes = (wide.size() + 1) * sizeof(wchar_t);
        textMem = ScopedHGlobal(GlobalAlloc(GMEM_MOVEABLE, bytes));
        if (!textMem) return fail("Clipboard memory allocation failed.");
        if (void* ptr = GlobalLock(textMem.h)) {
            std::memcpy(ptr, wide.c_str(), bytes);
            GlobalUnlock(textMem.h);
        } else {
            return fail("Clipboard memory lock failed.");
        }
    }

    ClipboardOwner owner;
    if (!owner.hwnd) return fail("Windows clipboard is busy.");
    auto clip = acquireClipboard(clipboardMutex_, owner.hwnd);
    if (!clip) {
        return fail("Windows clipboard is busy.");
    }
    if (!EmptyClipboard()) {
        return fail("Failed to empty clipboard.");
    }
    if (!SetClipboardData(htmlFmt, htmlMem.h)) {
        std::lock_guard lock(mutex_);
        lastSeq_ = GetClipboardSequenceNumber();
        return fail("Failed to write clipboard HTML.");
    }
    htmlMem.release();
    if (textMem) {
        if (SetClipboardData(CF_UNICODETEXT, textMem.h)) {
            textMem.release();
        }
    }
    {
        std::lock_guard lock(mutex_);
        lastSeq_ = GetClipboardSequenceNumber();
    }
    return true;
}

bool Transfer::setClipboardFiles(const std::vector<std::string>& filenames, std::string* err) {
    auto fail = [&](const char* msg) { if (err) *err = msg; return false; };
    std::wstring dir;
    if (fixtureDirectory_.empty()) {
        if (!clipboardTempDir(dir, err)) return false;
    } else {
        dir = fixtureDirectory_;
    }
    std::vector<std::wstring> paths;
    paths.reserve(filenames.size());
    size_t totalChars = 1; // trailing double-null terminator
    DecodedClipboardImage decodedImg;
    {
        SessionUserImpersonation impersonate(/*requireInService=*/fixtureDirectory_.empty());
        if (!impersonate.ok) {
            if (err) *err = impersonate.error.empty() ? "Active user session unavailable for clipboard file access." : impersonate.error;
            return false;
        }
        if (isReparsePoint(dir)) return fail("Invalid clipboard directory.");
        for (const auto& raw : filenames) {
            auto segs = transfer_path::parseSafeRelativePath(raw, /*percentDecode=*/false);
            if (!segs) continue;
            std::wstring cur = dir;
            bool valid = true;
            for (size_t i = 0; i < segs->size(); ++i) {
                cur = fs::join(cur, i18n::toWide((*segs)[i]));
                DWORD attrs = GetFileAttributesW(cur.c_str());
                if (attrs == INVALID_FILE_ATTRIBUTES || (attrs & FILE_ATTRIBUTE_REPARSE_POINT) != 0) {
                    valid = false;
                    break;
                }
                if (i + 1 < segs->size()) {
                    if ((attrs & FILE_ATTRIBUTE_DIRECTORY) == 0) {
                        valid = false;
                        break;
                    }
                } else {
                    const bool isDir = (attrs & FILE_ATTRIBUTE_DIRECTORY) != 0;
                    const bool isReg = (attrs & (FILE_ATTRIBUTE_DIRECTORY | FILE_ATTRIBUTE_DEVICE)) == 0;
                    if (!isDir && !isReg) {
                        valid = false;
                        break;
                    }
                }
            }
            if (!valid) continue;
            totalChars += cur.size() + 1;
            paths.push_back(std::move(cur));
        }
        if (paths.empty()) return fail("No valid clipboard files.");

        // For a single image, also prepare PNG and CF_DIBV5 clipboard formats under user impersonation.
        if (paths.size() == 1 && fs::isRegularFile(paths[0]) && isImageExtension(paths[0])) {
            decodedImg = prepareClipboardImage(paths[0]);
        }
    }

    const size_t bytes = sizeof(DROPFILES) + totalChars * sizeof(wchar_t);
    ScopedHGlobal dropMem(GlobalAlloc(GMEM_MOVEABLE | GMEM_ZEROINIT, bytes));
    if (!dropMem) return fail("Clipboard memory allocation failed.");
    if (auto* df = static_cast<DROPFILES*>(GlobalLock(dropMem.h))) {
        df->pFiles = sizeof(DROPFILES);
        df->fWide = TRUE;
        auto* dst = reinterpret_cast<wchar_t*>(reinterpret_cast<char*>(df) + sizeof(DROPFILES));
        for (const auto& p : paths) {
            std::memcpy(dst, p.c_str(), (p.size() + 1) * sizeof(wchar_t));
            dst += p.size() + 1;
        }
        *dst = L'\0';
        GlobalUnlock(dropMem.h);
    } else {
        return fail("Clipboard memory lock failed.");
    }

    const UINT dropEffectFmt = RegisterClipboardFormatW(CFSTR_PREFERREDDROPEFFECT);
    ScopedHGlobal dropEffectMem;
    if (dropEffectFmt != 0) {
        dropEffectMem = ScopedHGlobal(GlobalAlloc(GMEM_MOVEABLE, sizeof(DWORD)));
        if (dropEffectMem) {
            if (auto* effect = static_cast<DWORD*>(GlobalLock(dropEffectMem.h))) {
                *effect = DROPEFFECT_COPY;
                GlobalUnlock(dropEffectMem.h);
            } else {
                dropEffectMem = ScopedHGlobal{};
            }
        }
    }

    if (fixtureDirectory_.empty()) syncThreadInputDesktop();
    ClipboardOwner owner;
    if (!owner.hwnd) return fail("Windows clipboard is busy.");
    auto clip = acquireClipboard(clipboardMutex_, owner.hwnd);
    if (!clip) {
        return fail("Windows clipboard is busy.");
    }
    if (!EmptyClipboard()) {
        return fail("Failed to empty clipboard.");
    }
    // Publish PNG and CF_DIBV5 before CF_HDROP and CFSTR_PREFERREDDROPEFFECT.
    if (decodedImg.png && decodedImg.pngFormat != 0) {
        if (SetClipboardData(decodedImg.pngFormat, decodedImg.png.h)) decodedImg.png.release();
    }
    if (decodedImg.dibv5) {
        if (SetClipboardData(CF_DIBV5, decodedImg.dibv5.h)) decodedImg.dibv5.release();
    }
    if (!SetClipboardData(CF_HDROP, dropMem.h)) {
        std::lock_guard lock(mutex_);
        lastSeq_ = GetClipboardSequenceNumber();
        return fail("Failed to write clipboard files.");
    }
    dropMem.release();
    if (dropEffectFmt != 0 && dropEffectMem) {
        if (SetClipboardData(dropEffectFmt, dropEffectMem.h)) dropEffectMem.release();
    }
    {
        std::lock_guard lock(mutex_);
        lastSeq_ = GetClipboardSequenceNumber();
    }
    return true;
}

std::optional<std::vector<uint8_t>> Transfer::registerClipboardFiles(const std::vector<std::wstring>& paths) {
    constexpr size_t kMaxClipboardExportFiles = 16;
    constexpr size_t kMaxDownloadEntries = 64;
    struct ExportedFile {
        std::wstring path;
        std::string name;
        std::string token;
        uint64_t size = 0;
    };
    std::vector<ExportedFile> exported;
    exported.reserve(std::min<size_t>(paths.size(), kMaxClipboardExportFiles));
    {
        SessionUserImpersonation impersonate(/*requireInService=*/fixtureDirectory_.empty());
        if (!impersonate.ok) return std::nullopt;
        for (const auto& path : paths) {
            if (exported.size() >= kMaxClipboardExportFiles) break;
            uint64_t sz = 0;
            if (fs::isRegularFile(path) && fs::fileSize(path, sz) && sz > 0) {
                exported.push_back(ExportedFile{
                    path,
                    i18n::toUtf8(fs::filename(path)),
                    randomToken(),
                    sz,
                });
            }
        }
    }
    if (exported.empty()) return std::nullopt;
    {
        std::lock_guard lock(mutex_);
        for (const auto& item : exported) {
            while (downloads_.size() >= kMaxDownloadEntries) {
                downloads_.erase(downloads_.begin());
            }
            downloads_.emplace_back(item.token, DownloadEntry{item.path, item.name});
        }
    }
    const size_t count = std::min<size_t>(exported.size(), 32u);
    std::vector<uint8_t> frame;
    frame.reserve(3u + count * 64u);
    frame.push_back(0x13u);
    appendLE16(frame, static_cast<uint16_t>(count));
    for (size_t i = 0; i < count; ++i) {
        const auto& item = exported[i];
        const size_t tokenLen = std::min<size_t>(item.token.size(), 0xFFFFu);
        const size_t nameLen = std::min<size_t>(item.name.size(), 0xFFFFu);
        appendLE64(frame, item.size);
        appendLE16(frame, static_cast<uint16_t>(tokenLen));
        frame.insert(frame.end(), item.token.data(), item.token.data() + tokenLen);
        appendLE16(frame, static_cast<uint16_t>(nameLen));
        frame.insert(frame.end(), item.name.data(), item.name.data() + nameLen);
    }
    return frame;
}

std::optional<std::vector<uint8_t>> Transfer::pollClipboard() {
    {
        std::lock_guard lock(mutex_);
        if (GetClipboardSequenceNumber() == lastSeq_) return std::nullopt;
    }

    auto clip = acquireClipboard(clipboardMutex_);
    if (!clip) return std::nullopt;
    DWORD seq = 0;
    {
        std::lock_guard lock(mutex_);
        seq = GetClipboardSequenceNumber();
        if (seq == lastSeq_) return std::nullopt;
        lastSeq_ = seq;
    }

    const auto inspected = inspectOpenClipboard();
    clip.reset();

    switch (inspected.kind) {
        case ClipboardInspectionKind::Concealed:
            return std::nullopt;
        case ClipboardInspectionKind::Files:
            if (auto evt = registerClipboardFiles(inspected.paths)) return evt;
            return makeClipboardRichFrame();
        case ClipboardInspectionKind::Rich:
            return makeClipboardRichFrame();
        case ClipboardInspectionKind::Text:
            if (inspected.text.size() <= kMaxClipboardTextBytes) {
                return makeClipboardTextFrame(inspected.text);
            }
            return makeClipboardRichFrame();
        case ClipboardInspectionKind::Empty:
        case ClipboardInspectionKind::OpaqueFormats:
            break;
    }

    bool isSys = false;
    if (fixtureDirectory_.empty() && isLocalSystemProcess(isSys) && isSys &&
        isSafeClipboardProbeDesktop()) {
        auto probe = readUserSessionClipboard();
        if (!isSafeClipboardProbeDesktop() || GetClipboardSequenceNumber() != seq) {
            return std::nullopt;
        }
        switch (probe.kind) {
            case UserClipboardProbeKind::Files:
                if (auto evt = registerClipboardFiles(probe.paths)) return evt;
                return makeClipboardRichFrame();
            case UserClipboardProbeKind::Text:
                if (probe.text.size() <= kMaxClipboardTextBytes) {
                    return makeClipboardTextFrame(probe.text);
                }
                return makeClipboardRichFrame();
            case UserClipboardProbeKind::Rich:
                return makeClipboardRichFrame();
            case UserClipboardProbeKind::None:
                return std::nullopt;
        }
    }

    if (inspected.kind == ClipboardInspectionKind::OpaqueFormats) {
        return makeClipboardRichFrame();
    }

    return std::nullopt;
}

} // namespace tv
