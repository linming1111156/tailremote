#include "I18n.h"
#include "TailHTTP.h"
#include "WinFs.h"
#include "transfer/Transfer.h"
#include "transfer/TransferInternal.h"
#include <algorithm>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <cwchar>
#include <string>
#include <vector>

namespace {

int gFailures = 0;

void check(bool cond, const char* expr, int line) {
    if (!cond) {
        std::fprintf(stderr, "FAIL line %d: %s\n", line, expr);
        ++gFailures;
    }
}

#define CHECK(expr) check((expr), #expr, __LINE__)

std::wstring makeTempDir(const wchar_t* tag) {
    std::wstring base = tv::fs::join(
        tv::fs::tempDirectory(),
        std::wstring(L"tr-dl-test-") + tag + L"-" + std::to_wstring(GetCurrentProcessId()) + L"-" +
            std::to_wstring(GetTickCount64()));
    tv::fs::createDirectories(base);
    DWORD longLen = GetLongPathNameW(base.c_str(), nullptr, 0);
    if (longLen > 1) {
        std::wstring expanded(longLen, L'\0');
        DWORD copied = GetLongPathNameW(base.c_str(), expanded.data(), longLen);
        if (copied > 0 && copied < longLen) {
            expanded.resize(copied);
            return expanded;
        }
    }
    return base;
}

bool writeAllFile(const std::wstring& path, const std::string& content) {
    HANDLE h = CreateFileW(path.c_str(), GENERIC_WRITE, 0, nullptr, CREATE_ALWAYS, FILE_ATTRIBUTE_NORMAL, nullptr);
    if (h == INVALID_HANDLE_VALUE) return false;
    DWORD written = 0;
    BOOL ok = WriteFile(h, content.data(), static_cast<DWORD>(content.size()), &written, nullptr);
    CloseHandle(h);
    return ok && written == content.size();
}

void testOpenDownloadValidAndResponseStream() {
    std::wstring dir = makeTempDir(L"valid");
    std::wstring filePath = tv::fs::join(dir, L"文件 café.png");
    const std::string payload = "tailremote-download-payload-0123456789";
    CHECK(writeAllFile(filePath, payload));

    tv::Transfer transfer(dir);
    CHECK(!transfer.openDownload("").has_value());
    CHECK(!transfer.openDownload("nonexistent").has_value());

    auto opened = transfer.openDownload("known");
    CHECK(opened.has_value());
    if (opened) {
        CHECK(opened->handle != INVALID_HANDLE_VALUE);
        CHECK(opened->name == "文件 café.png");
        CHECK(opened->size == payload.size());

        tv::http::Response res;
        CHECK(res.file(opened->handle, "application/octet-stream"));
        CHECK(res.fileSize == payload.size());
        CHECK(res.provider != nullptr);
        std::string streamed;
        if (res.provider) {
            CHECK(res.provider([&](const char* data, size_t len) {
                streamed.append(data, len);
                return true;
            }));
        }
        CHECK(streamed == payload);
    }

    tv::fs::removeAll(dir);
}

void testOpenDownloadRejectsMissingDirAndSymlink() {
    std::wstring dir = makeTempDir(L"reject");
    std::wstring target = tv::fs::join(dir, L"文件 café.png");

    tv::Transfer transfer(dir);
    // Missing file
    CHECK(!transfer.openDownload("known").has_value());

    // Directory at registered path
    CHECK(CreateDirectoryW(target.c_str(), nullptr) != FALSE);
    CHECK(!transfer.openDownload("known").has_value());
    CHECK(RemoveDirectoryW(target.c_str()) != FALSE);

    // Symlink at registered path (when unprivileged symlink creation is allowed)
    std::wstring realFile = tv::fs::join(dir, L"real.txt");
    CHECK(writeAllFile(realFile, "secret"));
    if (CreateSymbolicLinkW(target.c_str(), realFile.c_str(), SYMBOLIC_LINK_FLAG_ALLOW_UNPRIVILEGED_CREATE)) {
        CHECK(!transfer.openDownload("known").has_value());
        DeleteFileW(target.c_str());
    }

    // Invalid handles to TailHTTP::Response::file
    tv::http::Response res;
    CHECK(!res.file(INVALID_HANDLE_VALUE, "application/octet-stream"));
    CHECK(!res.file(static_cast<HANDLE>(nullptr), "application/octet-stream"));

    tv::fs::removeAll(dir);
}

void testUploadFilenameStripsBidiControlsAndPreservesUnicode() {
    std::wstring dir = makeTempDir(L"bidi");
    tv::Transfer transfer(dir);

    auto closeUpload = [](tv::Transfer::UploadFile& up) {
        if (up.handle != INVALID_HANDLE_VALUE) {
            CloseHandle(up.handle);
            up.handle = INVALID_HANDLE_VALUE;
        }
    };

    {
        tv::Transfer::UploadFile up{};
        std::string err;
        int status = 0;
        CHECK(transfer.createUploadFile("invoice_\xE2\x80\xAEgpj.exe", "downloads", up, &err, "", "", &status));
        CHECK(up.relativePath == "invoice_gpj.exe");
        closeUpload(up);
    }

    {
        tv::Transfer::UploadFile up{};
        std::string err;
        int status = 0;
        const std::string allBidi =
            "a\xD8\x9C\xE2\x80\x8E\xE2\x80\x8F"
            "\xE2\x80\xAA\xE2\x80\xAB\xE2\x80\xAC\xE2\x80\xAD\xE2\x80\xAE"
            "\xE2\x81\xA6\xE2\x81\xA7\xE2\x81\xA8\xE2\x81\xA9"
            "b.txt";
        CHECK(transfer.createUploadFile(allBidi, "downloads", up, &err, "", "", &status));
        CHECK(up.relativePath == "ab.txt");
        closeUpload(up);
    }

    {
        tv::Transfer::UploadFile up{};
        std::string err;
        int status = 0;
        CHECK(transfer.createUploadFile("测试_ملف.txt", "downloads", up, &err, "", "", &status));
        CHECK(up.relativePath == "测试_ملف.txt");
        closeUpload(up);
    }

    {
        tv::Transfer::UploadFile up{};
        std::string err;
        int status = 0;
        CHECK(transfer.createUploadFile("ignored.txt", "downloads", up, &err, "sub/invoice_\xE2\x80\xAEgpj.exe", "", &status));
        CHECK(up.relativePath == "sub/invoice_gpj.exe");
        closeUpload(up);
    }

    {
        tv::Transfer::UploadFile up{};
        std::string err;
        int status = 0;
        CHECK(!transfer.createUploadFile("ignored.txt", "downloads", up, &err, "sub/.\xE2\x80\xAE.", "", &status));
        CHECK(status == 400);
        closeUpload(up);
    }

    tv::fs::removeAll(dir);
}

bool createDirectoryJunction(const std::wstring& linkPath, const std::wstring& targetPath) {
    std::wstring cmd = L"cmd.exe /c mklink /J \"" + linkPath + L"\" \"" + targetPath + L"\" >nul 2>&1";
    STARTUPINFOW si{};
    si.cb = sizeof(si);
    PROCESS_INFORMATION pi{};
    if (!CreateProcessW(nullptr, cmd.data(), nullptr, nullptr, FALSE, CREATE_NO_WINDOW, nullptr, nullptr, &si, &pi)) {
        return false;
    }
    WaitForSingleObject(pi.hProcess, 5000);
    DWORD code = 1;
    GetExitCodeProcess(pi.hProcess, &code);
    CloseHandle(pi.hThread);
    CloseHandle(pi.hProcess);
    return code == 0 && tv::fs::isReparsePoint(linkPath);
}

void testExtendedPathPrefixAndNormalizeCanonicalDirectory() {
    using tv::fs::isValidUncPath;
    using tv::fs::stripExtendedPathPrefix;
    using tv::transfer_detail::normalizeCanonicalDirectoryPath;

    CHECK(isValidUncPath(L"\\\\server\\share"));
    CHECK(isValidUncPath(L"\\\\server\\share\\"));
    CHECK(isValidUncPath(L"\\\\127.0.0.1\\C$\\Temp"));
    CHECK(!isValidUncPath(L"\\\\server"));
    CHECK(!isValidUncPath(L"\\\\server\\"));
    CHECK(!isValidUncPath(L"\\\\.\\C:\\dir"));
    CHECK(!isValidUncPath(L"\\\\?\\C:\\dir"));
    CHECK(!isValidUncPath(L"\\\\server/share"));
    CHECK(!isValidUncPath(L"\\\\server\\share/sub"));

    struct ValidCase {
        const wchar_t* input;
        const wchar_t* expected;
    };
    const ValidCase validCases[] = {
        {L"\\\\?\\C:\\Users\\alice\\Docs", L"C:\\Users\\alice\\Docs"},
        {L"\\\\?\\C:\\Users\\alice\\Docs\\", L"C:\\Users\\alice\\Docs"},
        {L"\\\\?\\C:\\", L"C:\\"},
        {L"\\\\?\\UNC\\server\\share\\Docs", L"\\\\server\\share\\Docs"},
        {L"\\\\?\\UNC\\server\\share\\Docs\\", L"\\\\server\\share\\Docs"},
        {L"\\\\?\\UNC\\server\\share", L"\\\\server\\share"},
        {L"\\\\?\\UNC\\server\\share\\", L"\\\\server\\share\\"},
        {L"\\\\?\\unc\\Server\\Share\\Sub", L"\\\\Server\\Share\\Sub"},
        {L"\\\\?\\UNC\\127.0.0.1\\C$\\Temp", L"\\\\127.0.0.1\\C$\\Temp"},
    };
    for (const auto& tc : validCases) {
        CHECK(stripExtendedPathPrefix(tc.input) == tc.expected);
        std::wstring out;
        CHECK(normalizeCanonicalDirectoryPath(tc.input, out));
        CHECK(out == tc.expected);
    }

    // stripExtendedPathPrefix preserves non-drive/non-UNC extended volume paths for canonicalPath
    // while normalizeCanonicalDirectoryPath rejects them fail-closed.
    const std::wstring volPath = L"\\\\?\\Volume{00000000-0000-0000-0000-000000000000}\\dir";
    CHECK(stripExtendedPathPrefix(volPath) == volPath);
    CHECK(stripExtendedPathPrefix(L"\\\\?\\").empty());
    CHECK(stripExtendedPathPrefix(L"\\\\?\\UNC").empty());
    CHECK(stripExtendedPathPrefix(L"\\\\?\\UNC\\").empty());
    CHECK(stripExtendedPathPrefix(L"\\\\?\\UNC\\server").empty());

    const wchar_t* invalidCases[] = {
        L"",
        L"\\\\?\\",
        L"\\\\?\\UNC",
        L"\\\\?\\UNC\\",
        L"\\\\?\\UNC\\server",
        L"\\\\?\\UNC\\server\\",
        L"\\\\?\\UNC\\\\share",
        L"\\\\?\\UNC\\.\\share",
        L"\\\\?\\UNC\\..\\share",
        L"\\\\?\\UNC\\server\\.",
        L"\\\\?\\UNC\\server\\..",
        L"\\\\?\\UNC\\server\\share\\..\\escape",
        L"\\\\?\\C:\\foo\\..\\bar",
        L"\\\\?\\UNC\\server/share",
        L"\\\\?\\UNC\\server\\share/sub",
        L"\\\\?\\C:\\Users/alice",
        L"\\\\?\\C:\\Users\\alice/",
        L"C:\\Users/alice",
        L"\\\\server\\share/sub",
        L"\\\\server\\share\\sub/",
        L"\\\\?\\C:",
        L"\\\\?\\Volume{00000000-0000-0000-0000-000000000000}\\dir",
        L"\\\\?\\GLOBALROOT\\Device\\HarddiskVolume1\\dir",
        L"UNC\\server\\share\\dir",
        L"\\\\.\\C:\\dir",
    };
    for (const wchar_t* bad : invalidCases) {
        std::wstring out = L"sentinel";
        CHECK(!normalizeCanonicalDirectoryPath(bad, out));
        CHECK(out == L"sentinel");
    }
}

void testFolderDestinationUploadContract() {
    std::wstring root = makeTempDir(L"folder-contract");
    std::wstring targetDir = tv::fs::join(root, L"target");
    CHECK(tv::fs::createDirectories(targetDir));
    const std::string utf8Target = tv::i18n::toUtf8(targetDir);

    tv::Transfer transfer;

    // Unprobed local directory must be rejected with 403.
    {
        tv::Transfer::UploadFile up{};
        std::string err;
        int status = 0;
        CHECK(!transfer.createUploadFile("unprobed.txt", "folder", up, &err, "", "", &status, utf8Target));
        CHECK(status == 403);
    }

    // Raw UNC path input must be rejected fail-closed with 400 before probing or SMB access.
    {
        CHECK(!transfer.registerProbedFolder("\\\\127.0.0.1\\C$\\Temp"));
        tv::Transfer::UploadFile up{};
        std::string err;
        int status = 0;
        CHECK(!transfer.createUploadFile("unc.txt", "folder", up, &err, "", "", &status, "\\\\127.0.0.1\\C$\\Temp"));
        CHECK(status == 400);
    }

    // Probed local directory accepts file and directory uploads and manages leases.
    CHECK(transfer.registerProbedFolder(utf8Target));
    {
        tv::Transfer::UploadFile up{};
        std::string err;
        int status = 0;
        CHECK(transfer.createUploadFile("hello.txt", "folder", up, &err, "", "", &status, utf8Target));
        CHECK(up.handle != INVALID_HANDLE_VALUE);
        CHECK(!up.folderLeaseKey.empty());
        CHECK(tv::fs::isPathWithinRoot(up.path, targetDir));
        if (up.handle != INVALID_HANDLE_VALUE) CloseHandle(up.handle);
        transfer.releaseProbedFolderLease(up.folderLeaseKey);
    }
    {
        tv::Transfer::UploadFile up{};
        std::string err;
        int status = 0;
        CHECK(transfer.createUploadDirectory("nested", "folder", up, &err, "sub/nested", "", &status, utf8Target));
        CHECK(up.folderLeaseKey.empty());
        CHECK(tv::fs::isDirectory(up.path));
        CHECK(tv::fs::isPathWithinRoot(up.path, targetDir));
    }

    // Directory junction (reparse point) must be rejected by both probe registration and upload.
    std::wstring junctionDir = tv::fs::join(root, L"junction");
    if (createDirectoryJunction(junctionDir, targetDir)) {
        const std::string utf8Junction = tv::i18n::toUtf8(junctionDir);
        CHECK(!transfer.registerProbedFolder(utf8Junction));
        tv::Transfer::UploadFile up{};
        std::string err;
        int status = 0;
        CHECK(!transfer.createUploadFile("escape.txt", "folder", up, &err, "", "", &status, utf8Junction));
        CHECK(status == 400);
        RemoveDirectoryW(junctionDir.c_str());
    }

    tv::fs::removeAll(root);
}

void testDecodeBoundedUtf16ToUtf8Contracts() {
    using tv::transfer_detail::ClipboardTextStatus;
    using tv::transfer_detail::decodeBoundedUtf16ToUtf8;

    std::string out;
    const wchar_t validText[] = L"  hello\t世界 café 😀\r\nC:\\Users\\a.txt  ";
    CHECK(decodeBoundedUtf16ToUtf8(validText, std::wcslen(validText) + 1, 1024, out) == ClipboardTextStatus::Ok);
    CHECK(out == "  hello\t\xE4\xB8\x96\xE7\x95\x8C caf\xC3\xA9 \xF0\x9F\x98\x80\r\nC:\\Users\\a.txt  ");

    // Unterminated buffer (no NUL within maxWchars) must be rejected without returning a prefix.
    const wchar_t unterminated[4] = {L'a', L'b', L'c', L'd'};
    out = "sentinel";
    CHECK(decodeBoundedUtf16ToUtf8(unterminated, 4, 64, out) == ClipboardTextStatus::Empty);
    CHECK(out.empty());

    // Unpaired UTF-16 surrogates must be rejected strictly.
    const wchar_t badHighSurrogate[] = {static_cast<wchar_t>(0xD800), L'a', L'\0'};
    CHECK(decodeBoundedUtf16ToUtf8(badHighSurrogate, 3, 64, out) == ClipboardTextStatus::Empty);
    CHECK(out.empty());
    const wchar_t badLowSurrogate[] = {L'a', static_cast<wchar_t>(0xDC00), L'\0'};
    CHECK(decodeBoundedUtf16ToUtf8(badLowSurrogate, 3, 64, out) == ClipboardTextStatus::Empty);
    CHECK(out.empty());

    // Exact UTF-8 boundary vs 1-byte overflow (multi-byte character).
    const wchar_t exactMultiByte[] = L"世界"; // 6 UTF-8 bytes
    CHECK(decodeBoundedUtf16ToUtf8(exactMultiByte, 3, 6, out) == ClipboardTextStatus::Ok);
    CHECK(out.size() == 6);
    CHECK(decodeBoundedUtf16ToUtf8(exactMultiByte, 3, 5, out) == ClipboardTextStatus::TooLarge);
    CHECK(out.empty());
}

void testUserClipboardProbeContracts() {
    using namespace tv::transfer_detail;

    // Exact text roundtrip with CRLF, tabs, whitespace, multilingual, emoji, and path-like text.
    const std::string richPlain =
        "  \tLine 1\r\nLine 2 \xE4\xB8\xAD\xE6\x96\x87 caf\xC3\xA9 \xF0\x9F\x9A\x80\nC:\\Users\\alice\\doc.txt\r\n ";
    std::string encoded;
    CHECK(encodeClipboardTextProbePayload(richPlain, encoded));
    UserClipboardProbeResult res;
    CHECK(parseUserClipboardProbeOutput(3, encoded, false, res));
    CHECK(res.kind == UserClipboardProbeKind::Text);
    CHECK(res.text == richPlain);

    // Boundary sizes: 65535, 65536, 65537, 262145, 2097152 succeed; 2097153 rejected.
    const size_t validSizes[] = {65535u, 65536u, 65537u, 262145u, tv::Transfer::kMaxClipboardTextBytes};
    for (size_t sz : validSizes) {
        std::string text(sz, 'x');
        text.back() = 'z';
        std::string payload;
        CHECK(encodeClipboardTextProbePayload(text, payload));
        CHECK(payload.size() == 4u + sz);
        UserClipboardProbeResult parsed;
        CHECK(parseUserClipboardProbeOutput(3, payload, false, parsed));
        CHECK(parsed.kind == UserClipboardProbeKind::Text);
        CHECK(parsed.text.size() == sz);
        CHECK(parsed.text.back() == 'z');
    }
    {
        std::string tooBig(tv::Transfer::kMaxClipboardTextBytes + 1u, 'a');
        std::string payload;
        CHECK(!encodeClipboardTextProbePayload(tooBig, payload));
        // Even if manually framed with declared len > max, parser must reject.
        std::string manual(4u + tooBig.size(), 'a');
        const uint32_t len = static_cast<uint32_t>(tooBig.size());
        manual[0] = static_cast<char>(len & 0xFFu);
        manual[1] = static_cast<char>((len >> 8) & 0xFFu);
        manual[2] = static_cast<char>((len >> 16) & 0xFFu);
        manual[3] = static_cast<char>((len >> 24) & 0xFFu);
        UserClipboardProbeResult parsed;
        CHECK(!parseUserClipboardProbeOutput(3, manual, false, parsed));
    }

    // Malformed framing, truncated UTF-8, embedded NUL, trailing bytes, overflow, unknown exit codes.
    {
        UserClipboardProbeResult parsed;
        CHECK(!parseUserClipboardProbeOutput(3, std::string_view("\x01\x00", 2), false, parsed));
        CHECK(!parseUserClipboardProbeOutput(3, std::string_view("\x00\x00\x00\x00", 4), false, parsed));
        CHECK(!parseUserClipboardProbeOutput(3, std::string_view("\x05\x00\x00\x00" "abc", 7), false, parsed));
        CHECK(!parseUserClipboardProbeOutput(3, std::string_view("\x03\x00\x00\x00" "abcd", 8), false, parsed));
        CHECK(!parseUserClipboardProbeOutput(3, std::string_view("\x03\x00\x00\x00" "a\x00" "b", 7), false, parsed));
        CHECK(!parseUserClipboardProbeOutput(3, std::string_view("\x02\x00\x00\x00\xE2\x82", 6), false, parsed));
        CHECK(!parseUserClipboardProbeOutput(3, std::string_view("\x03\x00\x00\x00\xED\xA0\x80", 7), false, parsed));
        CHECK(!parseUserClipboardProbeOutput(3, encoded, true, parsed));
        CHECK(!parseUserClipboardProbeOutput(1, "", false, parsed));
        CHECK(!parseUserClipboardProbeOutput(2, "extra", false, parsed));
        CHECK(parseUserClipboardProbeOutput(2, "", false, parsed));
        CHECK(parsed.kind == UserClipboardProbeKind::Rich);
        CHECK(!parseUserClipboardProbeOutput(4, "", false, parsed));
    }

    // File probe contracts: valid, partial record rejected, overflow > 256 KiB rejected, > 64 entries rejected.
    {
        std::vector<std::wstring> files = {L"C:\\Users\\a.txt", L"C:\\Users\\文件 café.png"};
        std::string filePayload;
        CHECK(encodeClipboardFilesProbePayload(files, filePayload));
        UserClipboardProbeResult parsed;
        CHECK(parseUserClipboardProbeOutput(0, filePayload, false, parsed));
        CHECK(parsed.kind == UserClipboardProbeKind::Files);
        CHECK(parsed.paths == files);

        // Partial record without trailing newline rejected.
        CHECK(!parseUserClipboardProbeOutput(0, "C:\\Users\\a.txt", false, parsed));
        // Control char in path rejected.
        CHECK(!parseUserClipboardProbeOutput(0, "C:\\Users\\a\x01.txt\n", false, parsed));
        // > 256 KiB file payload rejected.
        std::string hugeFiles(kMaxFileProbePayloadBytes + 1u, 'a');
        hugeFiles.back() = '\n';
        CHECK(!parseUserClipboardProbeOutput(0, hugeFiles, false, parsed));
        // > 64 entries rejected.
        std::string tooMany;
        for (int i = 0; i < 65; ++i) tooMany += "C:\\f" + std::to_string(i) + ".txt\n";
        CHECK(!parseUserClipboardProbeOutput(0, tooMany, false, parsed));
    }
}

void testReadBoundedPipeLargePayload() {
    using namespace tv::transfer_detail;

    std::wstring exePath(MAX_PATH, L'\0');
    DWORD n = GetModuleFileNameW(nullptr, exePath.data(), static_cast<DWORD>(exePath.size()));
    CHECK(n > 0 && n < exePath.size());
    exePath.resize(n);

    auto runChild = [&](size_t textBytes, DWORD expectedExit, bool expectOk, bool expectOverflow) {
        SECURITY_ATTRIBUTES sa{sizeof(sa), nullptr, TRUE};
        HANDLE rPipe = nullptr, wPipe = nullptr;
        CHECK(CreatePipe(&rPipe, &wPipe, &sa, 64u * 1024u) != FALSE);
        CHECK(SetHandleInformation(rPipe, HANDLE_FLAG_INHERIT, 0) != FALSE);

        std::wstring cmd = L"\"" + exePath + L"\" --emit-probe-text " + std::to_wstring(textBytes);
        STARTUPINFOW si{};
        si.cb = sizeof(si);
        si.dwFlags = STARTF_USESTDHANDLES;
        si.hStdOutput = wPipe;
        PROCESS_INFORMATION pi{};
        const BOOL launched = CreateProcessW(
            exePath.c_str(), cmd.data(), nullptr, nullptr, TRUE, CREATE_NO_WINDOW, nullptr, nullptr, &si, &pi);
        CloseHandle(wPipe);
        CHECK(launched != FALSE);
        if (!launched) {
            CloseHandle(rPipe);
            return;
        }

        std::string payload;
        bool overflowed = false;
        DWORD exitCode = 1;
        const bool ok = readBoundedPipeWithDeadline(
            rPipe, pi.hProcess, kClipboardProbeTimeoutMs, 4u + tv::Transfer::kMaxClipboardTextBytes,
            payload, overflowed, exitCode);
        CloseHandle(rPipe);
        CloseHandle(pi.hThread);
        CloseHandle(pi.hProcess);

        CHECK(ok == expectOk);
        CHECK(overflowed == expectOverflow);
        if (expectOk) {
            CHECK(exitCode == expectedExit);
            UserClipboardProbeResult parsed;
            CHECK(parseUserClipboardProbeOutput(exitCode, payload, overflowed, parsed));
            CHECK(parsed.kind == UserClipboardProbeKind::Text);
            CHECK(parsed.text.size() == textBytes);
            CHECK(parsed.text.front() == 'A' && parsed.text.back() == 'Z');
        }
    };

    runChild(262145u, 3u, true, false);
    runChild(tv::Transfer::kMaxClipboardTextBytes, 3u, true, false);
    runChild(tv::Transfer::kMaxClipboardTextBytes + 1u, 3u, false, true);
}

} // namespace

int main(int argc, char** argv) {
    if (argc == 3 && std::strcmp(argv[1], "--emit-probe-text") == 0) {
        const size_t sz = static_cast<size_t>(std::strtoull(argv[2], nullptr, 10));
        std::string buf(4u + sz, 'B');
        if (sz > 0) {
            buf[4] = 'A';
            buf[4 + sz - 1] = 'Z';
        }
        const uint32_t len = static_cast<uint32_t>(sz);
        buf[0] = static_cast<char>(len & 0xFFu);
        buf[1] = static_cast<char>((len >> 8) & 0xFFu);
        buf[2] = static_cast<char>((len >> 16) & 0xFFu);
        buf[3] = static_cast<char>((len >> 24) & 0xFFu);
        HANDLE out = GetStdHandle(STD_OUTPUT_HANDLE);
        size_t offset = 0;
        while (offset < buf.size()) {
            const DWORD chunk = static_cast<DWORD>(std::min<size_t>(buf.size() - offset, 64u * 1024u));
            DWORD written = 0;
            if (!WriteFile(out, buf.data() + offset, chunk, &written, nullptr) || written == 0) return 1;
            offset += written;
        }
        return 3;
    }

    testOpenDownloadValidAndResponseStream();
    testOpenDownloadRejectsMissingDirAndSymlink();
    testUploadFilenameStripsBidiControlsAndPreservesUnicode();
    testExtendedPathPrefixAndNormalizeCanonicalDirectory();
    testFolderDestinationUploadContract();
    testDecodeBoundedUtf16ToUtf8Contracts();
    testUserClipboardProbeContracts();
    testReadBoundedPipeLargePayload();
    if (gFailures > 0) {
        std::fprintf(stderr, "%d test(s) failed.\n", gFailures);
        return 1;
    }
    std::printf("All TransferDownload tests passed.\n");
    return 0;
}
