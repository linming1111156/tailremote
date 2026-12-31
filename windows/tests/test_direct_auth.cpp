#include "TestHttp.h"
#include "HostInternal.h"
#include "SettingsStore.h"
#include <wincrypt.h>
#include <winhttp.h>
#include <algorithm>
#include <cstdio>
#include <thread>

using namespace tv;
using namespace tv::host_detail;

#define CHECK(x) do { if (!(x)) { std::fprintf(stderr, "FAIL %d: %s\n", __LINE__, #x); return 1; } } while (0)

namespace {
struct Listener {
    http::Server server;
    int port = server.bind_to_any_port("127.0.0.1");
    std::string host = "127.0.0.1:" + std::to_string(port);
    std::thread worker;
    void start() { worker = std::thread([&] { server.listen_after_bind(); }); }
    ~Listener() {
        server.stop();
        if (worker.joinable()) worker.join();
    }
    HttpReply send(const std::string& path, const std::string& body, const std::string& cookie = {},
                   const std::string& method = "POST") {
        return rawRequest(port, method, path, host, {{"Origin", "http://" + host}, {"Cookie", cookie}}, body);
    }
};

int checkCertificate(const Listener& lan, const std::string& expected) {
    auto session = WinHttpOpen(L"TLS contract", WINHTTP_ACCESS_TYPE_NO_PROXY, nullptr, nullptr, 0);
    CHECK(session);
    DWORD protocols = WINHTTP_FLAG_SECURE_PROTOCOL_TLS1_2;
    CHECK(WinHttpSetOption(session, WINHTTP_OPTION_SECURE_PROTOCOLS, &protocols, sizeof(protocols)));
    auto connection = WinHttpConnect(session, L"127.0.0.1", INTERNET_PORT(lan.port), 0);
    CHECK(connection);
    auto request = WinHttpOpenRequest(connection, L"GET", L"/api/auth-info", nullptr, nullptr, nullptr, WINHTTP_FLAG_SECURE);
    CHECK(request);
    DWORD flags = SECURITY_FLAG_IGNORE_UNKNOWN_CA | SECURITY_FLAG_IGNORE_CERT_CN_INVALID;
    CHECK(WinHttpSetOption(request, WINHTTP_OPTION_SECURITY_FLAGS, &flags, sizeof(flags)));
    CHECK(WinHttpSendRequest(request, nullptr, 0, nullptr, 0, 0, 0));
    CHECK(WinHttpReceiveResponse(request, nullptr));
    PCCERT_CONTEXT cert = nullptr;
    DWORD length = sizeof(cert);
    CHECK(WinHttpQueryOption(request, WINHTTP_OPTION_SERVER_CERT_CONTEXT, &cert, &length));
    BYTE bytes[32];
    length = sizeof(bytes);
    CHECK(CryptHashPublicKeyInfo(0, CALG_SHA_256, 0, X509_ASN_ENCODING,
                                 &cert->pCertInfo->SubjectPublicKeyInfo, bytes, &length));
    char key[45];
    length = sizeof(key);
    CHECK(CryptBinaryToStringA(bytes, sizeof(bytes), CRYPT_STRING_BASE64 | CRYPT_STRING_NOCRLF, key, &length));
    std::string pin(key, 43);
    std::replace(pin.begin(), pin.end(), '+', '-');
    std::replace(pin.begin(), pin.end(), '/', '_');
    CHECK(pin == expected);
    CertFreeCertificateContext(cert);
    WinHttpCloseHandle(request);
    WinHttpCloseHandle(connection);
    WinHttpCloseHandle(session);
    return 0;
}

std::string offer() {
    auto doc = MutJsonDoc::object();
    doc.root().set("displayID", "screen").set("fps", 30).set("clientId", "viewer").set("sdp",
        "v=0\r\no=- 123456789 2 IN IP4 127.0.0.1\r\ns=-\r\nt=0 0\r\na=group:BUNDLE 0\r\n"
        "m=video 9 UDP/TLS/RTP/SAVPF 104\r\nc=IN IP4 0.0.0.0\r\n"
        "a=ice-ufrag:remufrag\r\na=ice-pwd:remotepassword1234567890\r\n"
        "a=fingerprint:sha-256 11:22:33:44:55:66:77:88:99:AA:BB:CC:DD:EE:FF:00:11:22:33:44:55:66:77:88:99:AA:BB:CC:DD:EE:FF:00\r\n"
        "a=setup:actpass\r\na=mid:0\r\na=recvonly\r\na=rtcp-mux\r\na=rtpmap:104 H264/90000\r\n"
        "a=fmtp:104 level-asymmetry-allowed=1;packetization-mode=1;profile-level-id=640032\r\n");
    return doc.dump();
}
}

int main() {
    HostState state, proxy;
    Listener local, lan;
    CHECK(local.port > 0 && lan.port > 0);
    state.test = true;
    state.local = [&](const Req& r) { return r.get_header_value("Host") == local.host; };
    state.net.selfIps = {"100.64.0.10"};
    state.directCfg.enabled = true;
    state.directCfg.token = "A3K9M7";
    state.available = [] {
        Display d{};
        d.id = "screen";
        d.bounds = {0, 0, 640, 480};
        return std::vector<Display>{d};
    };
    wchar_t temp[MAX_PATH];
    CHECK(GetTempPathW(ARRAYSIZE(temp), temp));
    auto keyPath = std::wstring(temp) + L"tailremote-tls-" + std::to_wstring(GetCurrentProcessId());
    state.directCfg.hostKey = state.auth.tls.load(keyPath);
    CHECK(state.directCfg.hostKey.size() == 43);
    CHECK(DeleteFileW(keyPath.c_str()));
    proxy.local = state.local;
    proxy.net.authority = "host.ts.net:7443";
    proxy.net.peers.emplace_back().ips = {"100.64.0.11"};
    proxy.tailscaleProxyVerifier = [](int, int) { return true; };
    registerTailnetAuth(local.server, proxy);
    registerApprovalRoutes(local.server, state);
    registerSessionRoutes(local.server, false, state);
    registerDirectAuth(lan.server, state);
    registerSessionRoutes(lan.server, true, state);
    local.start();
    lan.start();
    auto info = lan.send("/api/auth-info", {}, {}, "GET");
    CHECK(info.status == 200);
    CHECK(!checkCertificate(lan, JsonDoc::parse(info.body).root().str("hostKey")));
    auto interfaces = listDirectInterfaces();
    if (interfaces.empty()) {
        std::fprintf(stderr, "A LAN interface is required\n");
        return 1;
    }
    const std::string device = R"({"name":"Tablet","platform":"Windows"})";
    CHECK(local.send("/api/pair-prompt", R"({"pid":1})").status == 200);
    auto pending = lan.send("/api/pair-request", device);
    CHECK(pending.status == 202);
    {
        std::lock_guard lock(state.mutex);
        state.auth.pair.expiry = DirectAuth::Clock::now();
    }
    CHECK(lan.send("/api/pair-result", pending.body).status == 410);
    pending = lan.send("/api/pair-request", device);
    CHECK(pending.status == 202);
    auto decision = MutJsonDoc::parseObjectOrEmpty(pending.body);
    decision.root().set("pid", 1).set("decision", "once");
    CHECK(local.send("/api/pair-prompt", decision.dump()).status == 200);
    auto once = sessionCookie(lan.send("/api/pair-result", pending.body));
    CHECK(!once.empty());
    auto other = sessionCookie(lan.send("/api/auth", R"({"method":"code","code":"A3K9M7"})"));
    CHECK(!other.empty() && other != once);

    auto body = offer();
    HttpReply a, b;
    std::thread first([&] { a = lan.send("/api/offer", body, once); });
    b = lan.send("/api/offer", body, once);
    first.join();
    if (a.status == 403) std::swap(a,b);
    if (a.status != 200) std::fprintf(stderr, "offer %d %s\n", a.status, a.body.c_str());
    CHECK(a.status == 200 && b.status == 403);
    auto session = "/api/sessions/" + JsonDoc::parse(a.body).root().str("sessionID");
    CHECK(lan.send("/api/offer", body, once).status == 403);
    CHECK(lan.send(session, {}, other, "DELETE").status == 404);
    CHECK(lan.send(session, {}, once, "DELETE").status == 200);
    CHECK(lan.send("/api/control-state", {}, once, "GET").status == 401);
    CHECK(lan.send("/api/control-state", {}, other, "GET").status == 200);

    auto active = lan.send("/api/offer", body, other);
    CHECK(active.status == 200);
    const auto activeId = JsonDoc::parse(active.body).root().str("sessionID");
    auto secondPeer = [&](const std::string& method, const std::string& path, const std::string& data) {
        return rawRequest(lan.port, method, path, lan.host, {{"Origin", "http://" + lan.host}, {"Cookie", other}},
                          data, "127.0.0.2");
    };
    auto unaffected = secondPeer("POST", "/api/offer", body);
    CHECK(unaffected.status == 200);
    const auto otherId = JsonDoc::parse(unaffected.body).root().str("sessionID");
    CHECK(local.send("/api/pair-prompt", R"({"pid":1})").status == 200);
    pending = lan.send("/api/pair-request", device);
    CHECK(pending.status == 202);
    decision = MutJsonDoc::parseObjectOrEmpty(pending.body);
    decision.root().set("pid", 1).set("decision", "deny");
    CHECK(local.send("/api/pair-prompt", decision.dump()).status == 200);
    CHECK(lan.send("/api/pair-result", pending.body).status == 403);
    CHECK(lan.send("/api/offer", body, other).status == 403);
    CHECK(secondPeer("DELETE", "/api/sessions/" + activeId, {}).status == 404);
    CHECK(secondPeer("DELETE", "/api/sessions/" + otherId, {}).status == 200);
    const auto candidate = " " + interfaces.front().address + " ";
    auto tailnet = [&](const std::string& method, const std::string& path, const std::string& data) {
        return rawRequest(local.port, method, path, proxy.net.authority,
                          {{"Origin", "https://" + proxy.net.authority}, {"X-Forwarded-For", "100.64.0.11"}}, data);
    };
    CHECK(tailnet("POST", "/api/pair-prompt", R"({"pid":1})").status == 403);
    for (bool enabled : {true, false}) {
        {
            std::lock_guard lock(state.mutex);
            state.directCfg.enabled = enabled;
        }
        auto response = tailnet("POST", "/api/offer", body);
        CHECK(response.status == 200);
        auto doc = JsonDoc::parse(response.body);
        auto sdp = doc.root().str("sdp");
        CHECK(sdp.find(" 100.64.0.10 ") != std::string::npos);
        CHECK((sdp.find(candidate) != std::string::npos) == enabled);
        CHECK(tailnet("DELETE", "/api/sessions/" + doc.root().str("sessionID"), {}).status == 200);
    }
    return 0;
}
