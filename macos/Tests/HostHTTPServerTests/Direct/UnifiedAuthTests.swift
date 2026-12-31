import CryptoKit
import Foundation
import Security
import XCTest
import os
@testable import TailRemote

private final class TLSProbe: NSObject, URLSessionTaskDelegate, @unchecked Sendable {
    let spki = OSAllocatedUnfairLock(initialState: "")
    func urlSession(_ session: URLSession, didReceive challenge: URLAuthenticationChallenge,
                    completionHandler: @escaping (URLSession.AuthChallengeDisposition, URLCredential?) -> Void) {
        guard let trust = challenge.protectionSpace.serverTrust,
              let key = SecTrustCopyKey(trust),
              let x963 = SecKeyCopyExternalRepresentation(key, nil) as Data?,
              let pub = try? P256.Signing.PublicKey(x963Representation: x963) else {
            completionHandler(.cancelAuthenticationChallenge, nil)
            return
        }
        let hash = Data(SHA256.hash(data: pub.derRepresentation)).base64EncodedString()
        spki.withLock { $0 = hash.replacingOccurrences(of: "/", with: "_").replacingOccurrences(of: "+", with: "-")
            .replacingOccurrences(of: "=", with: "") }
        completionHandler(.useCredential, URLCredential(trust: trust))
    }

    func urlSession(_ session: URLSession, task: URLSessionTask, didFinishCollecting metrics: URLSessionTaskMetrics) {
        for transaction in metrics.transactionMetrics where transaction.request.url?.scheme == "https" {
            XCTAssertEqual(transaction.negotiatedTLSProtocolVersion, .TLSv12)
            XCTAssertEqual(transaction.negotiatedTLSCipherSuite?.rawValue, 0xc02b)
        }
    }
}

final class UnifiedAuthTests: XCTestCase {
    let root = FileManager.default.temporaryDirectory.appendingPathComponent("Direct-\(UUID())")
    var settings: URL { root.appendingPathComponent("settings.json") }
    var server: HostHTTPServer!
    var host: HostController!
    var port: UInt16 = 0
    var localPort: UInt16 = 0
    private let probe = TLSProbe()
    private lazy var session: URLSession = {
        let config = URLSessionConfiguration.ephemeral
        config.httpShouldSetCookies = false
        config.httpCookieStorage = nil
        config.tlsMinimumSupportedProtocolVersion = .TLSv12
        config.tlsMaximumSupportedProtocolVersion = .TLSv12
        config.timeoutIntervalForRequest = 5
        return URLSession(configuration: config, delegate: probe, delegateQueue: nil)
    }()
    var denyList = DirectDenyList()
    let available = OSAllocatedUnfairLock(initialState: true)
    let choice = OSAllocatedUnfairLock<PairChoice?>(initialState: nil)
    let peer = OSAllocatedUnfairLock<PairPeer?>(initialState: nil)
    let client = ["name": "Studio iPad", "platform": "iPadOS"]

    func start(prompt: PairPrompt? = nil, preferredPort: UInt16 = 0,
               beforeHandle: @escaping @Sendable (HostRequest) async -> Void = { _ in }) async throws {
        let approval = prompt ?? PairPrompt(available: { [available] in available.withLock { $0 } },
                                           show: { [choice, peer] request in
            peer.withLock { $0 = request }
            while !Task.isCancelled {
                if let result = choice.withLock({ $0 }) { return result }
                try? await Task.sleep(for: .milliseconds(5))
            }
            return .unavailable
        })
        let config = DirectNetworkConfig(enabled: true, port: preferredPort, token: "A3K9M7")
        let controller = await MainActor.run {
            let host = HostController(directDenyList: denyList)
            host.directConfig = config
            host.access = TSAccess(url: URL(string: "https://mac.ts.net:7443")!, addresses: ["100.64.0.10"],
                                   peers: [TSAccess.Node(dictionary: ["ID": "viewer", "DNSName": "ipad.ts.net.",
                                            "OS": "iOS", "Online": true, "TailscaleIPs": ["100.64.0.11"]])!])
            return host
        }
        host = controller
        let instance = HostHTTPServer(webRoot: root.appendingPathComponent("web"), port: 0,
                                      handler: { request in
                                          await beforeHandle(request)
                                          return await controller.handle(request)
                                      },
                                      createUpload: { _, _, _, _, _, _ in throw CocoaError(.fileWriteUnknown) },
                                      downloadLookup: { _ in nil }, tailscaleProxyVerifier: { _, _, _ in true },
                                      settings: settings, prompt: approval, denied: denyList,
                                      onDeny: { controller.media.endDirectViewers(from: $0) },
                                      onRevoke: { controller.media.revoke($0) })
        server = instance
        _ = Task { try await instance.run() }
        try await instance.waitUntilListening()
        localPort = await instance.listeningPort!
        try await instance.configureDirect(config)
        port = await instance.directBoundPort
        await instance.setRemoteURL(URL(string: "https://mac.ts.net:7443"))
    }

    override func tearDown() async throws {
        session.invalidateAndCancel()
        await server?.stop()
        try? FileManager.default.removeItem(at: root)
    }

    func call(_ path: String, _ json: [String: Any]? = nil, tls: Bool = false, cookie: String? = nil,
              delete: Bool = false, tailnet: Bool = false, local: Bool = false) async throws -> WireResponse {
        let base = (tls ? "https" : "http") + "://127.0.0.1:\(tailnet || local ? localPort : port)"
        var req = URLRequest(url: URL(string: base + "/api/" + path)!)
        req.httpMethod = delete ? "DELETE" : json == nil ? "GET" : "POST"
        req.setValue(tailnet ? "https://mac.ts.net:7443" : base, forHTTPHeaderField: "Origin")
        req.setValue(cookie, forHTTPHeaderField: "Cookie")
        if tailnet {
            req.setValue("mac.ts.net:7443", forHTTPHeaderField: "Host")
            req.setValue("100.64.0.11", forHTTPHeaderField: "X-Forwarded-For")
        }
        if local { req.setValue(server.localKey, forHTTPHeaderField: LocalKeyStore.headerName) }
        if let json {
            req.httpBody = try JSONSerialization.data(withJSONObject: json)
            req.setValue("application/json", forHTTPHeaderField: "Content-Type")
        }
        let (data, resp) = try await session.data(for: req)
        let http = resp as! HTTPURLResponse
        var headers = [String: String]()
        headers["set-cookie"] = http.value(forHTTPHeaderField: "Set-Cookie")
        return WireResponse(status: http.statusCode, headers: headers, body: data)
    }

    func pair(_ decision: PairChoice, tls: Bool = false) async throws -> WireResponse {
        let result = try await call("pair-request", client, tls: tls)
        XCTAssertEqual(result.status, 202)
        let handle = try XCTUnwrap(result.json["request"] as? String)
        XCTAssertEqual(handle.count, 64)
        XCTAssertTrue(handle.allSatisfy(\.isHexDigit))
        XCTAssertEqual(result.json["expiresIn"] as? Int, 60)
        let pending = try await call("pair-result", ["request": handle], tls: tls)
        XCTAssertEqual(pending.status, 202)
        XCTAssertEqual(pending.json["status"] as? String, "pending")
        let fast = try await call("pair-result", ["request": handle], tls: tls)
        XCTAssertEqual(fast.status, 429)
        choice.withLock { $0 = decision }
        try await Task.sleep(for: .milliseconds(550))
        let approved = try await call("pair-result", ["request": handle], tls: tls)
        let replay = try await call("pair-result", ["request": handle], tls: tls)
        XCTAssertEqual(replay.status, decision == .deny ? 403 : 410)
        return approved
    }

    func testEarlyTLSCloseWithPartialNextRecordKeepsListenerAvailable() async throws {
        try await start()
        let clientHello = try XCTUnwrap(Data(base64Encoded:
            "FgMBAJIBAACOAwNrNS/sj5HfQdwI24gcQsmxH1gF+Rk2EvbHT/nnmyX2kgAALAD/wCzAK8AkwCPACsAJwAjAMMAvwCjA" +
            "J8AUwBPAEgCdAJwAPQA8ADUALwAKAQAAOQAKAAgABgAXABgAGQALAAIBAAANABIAEAQBAgEFAQYBBAMCAwUDBgMABQAFAQAAAAAAEgAAABcAAA=="))
        let closeNotify = Data([21, 3, 3, 0, 2, 1, 0])
        let connection = try TCPClient(port: port)
        try connection.write(clientHello + closeNotify + Data([22]))
        try connection.finishSending()
        let reply = try connection.readUntilClosed()
        XCTAssertEqual(reply.first, 22)
        XCTAssertNil(reply.range(of: Data("HTTP/1.1".utf8)))
        let subsequent = try await call("auth-info", tls: true)
        XCTAssertEqual(subsequent.status, 200)
    }

    func testSamePortSPKIAndPersistentTrust() async throws {
        let preferred = DirectNetworkConfig.defaultPort
        XCTAssertEqual(preferred, 7444)
        let occupied = (try? TCPClient(port: preferred)) != nil
        try await start(preferredPort: occupied ? 0 : preferred)
        let info = try await call("auth-info")
        let secure = try await call("auth-info", tls: true)
        XCTAssertEqual(info.status, 200)
        XCTAssertEqual(secure.status, 200)
        XCTAssertEqual(info.json["methods"] as? [String], ["approval", "code", "credential"])
        let key = try XCTUnwrap(info.json["hostKey"] as? String)
        XCTAssertEqual(key.count, 43)
        XCTAssertEqual(key, probe.spki.withLock { $0 })
        XCTAssertEqual(secure.json["hostKey"] as? String, key)
        let device = try XCTUnwrap(info.json["deviceId"] as? String)
        let trusted = try await pair(.persistent, tls: true)
        XCTAssertEqual(trusted.status, 200)
        XCTAssertEqual(trusted.json["scope"] as? String, "persistent")
        let id = try XCTUnwrap(trusted.json["credentialId"] as? String)
        let secret = try XCTUnwrap(trusted.json["credential"] as? String)
        XCTAssertEqual(secret.count, 64)
        let cookie = try trusted.sessionCookie()
        XCTAssertEqual(trusted.headers["set-cookie"], cookie + "; Path=/; HttpOnly; SameSite=Strict; Secure")
        let plaintext = try await call("device", cookie: cookie)
        XCTAssertEqual(plaintext.status, 401)
        let stored = try String(contentsOf: settings)
        XCTAssertFalse(stored.contains(secret))
        XCTAssertFalse(stored.contains(String(cookie.dropFirst(8))))
        for file in [settings, root.appendingPathComponent("direct-identity.json")] {
            let attrs = try FileManager.default.attributesOfItem(atPath: file.path)
            XCTAssertEqual(attrs[.posixPermissions] as? Int, 0o600)
        }
        await server.stop()
        try await start()
        let restarted = try await call("auth-info")
        XCTAssertEqual(restarted.json["deviceId"] as? String, device)
        XCTAssertEqual(restarted.json["hostKey"] as? String, key)
        let body = ["method": "credential", "id": id, "credential": secret]
        let login = try await call("auth", body, tls: true)
        let newCookie = try login.sessionCookie()
        XCTAssertNotEqual(newCookie, cookie)
        let access = try await call("device", tls: true, cookie: newCookie)
        XCTAssertEqual(access.status, 200)
        let connected = try await call("offer", offer(), tls: true, cookie: newCookie)
        XCTAssertEqual(connected.status, 200)
        let revoke = try await call("direct/credentials/" + id, delete: true, local: true)
        XCTAssertEqual(revoke.status, 200)
        let remaining = await host.media.sessionCount
        XCTAssertEqual(remaining, 0)
        let missing = try await call("direct/credentials/" + id, delete: true, local: true)
        XCTAssertEqual(missing.status, 404)
        let invalid = try await call("auth", body, tls: true)
        XCTAssertEqual(invalid.status, 401)
        let expired = try await call("device", tls: true, cookie: newCookie)
        XCTAssertEqual(expired.status, 401)
    }

    func testHTTPTrustAndCode() async throws {
        try await start()
        let trusted = try await pair(.persistent)
        XCTAssertEqual(Set(trusted.json.keys), ["ok", "scope"])
        XCTAssertEqual(trusted.json["scope"] as? String, "persistent")
        let cookie = try trusted.sessionCookie()
        XCTAssertEqual(trusted.headers["set-cookie"], cookie + "; Path=/; HttpOnly; SameSite=Strict")
        let code = try await call("auth", ["method": "code", "code": "A3K9M7"])
        XCTAssertNotEqual(try code.sessionCookie(), cookie)
        await server.stop()
        try await start()
        let browser = try await call("device", cookie: cookie)
        XCTAssertEqual(browser.status, 200)
    }

    func offer() async throws -> [String: Any] {
        let display = await MainActor.run { host.displays.list().first?["id"] as? String }
        return ["displayID": try XCTUnwrap(display), "fps": 60, "audio": false, "sdp": SessionOwnershipTests.sampleSDP]
    }

    func testOnceConcurrentOffersAndOwnership() async throws {
        try await start()
        let result = try await pair(.once, tls: true)
        XCTAssertEqual(result.json["scope"] as? String, "once")
        XCTAssertNil(result.json["credential"])
        let cookie = try result.sessionCookie()
        let body = try await offer()
        async let first = call("offer", body, tls: true, cookie: cookie)
        async let second = call("offer", body, tls: true, cookie: cookie)
        let offers = try await [first, second]
        XCTAssertEqual(offers.map(\.status).sorted(), [200, 403])
        let id = try XCTUnwrap(offers.compactMap { $0.json["sessionID"] as? String }.first)
        let other = try await call("auth", ["method": "code", "code": "A3K9M7"])
        let otherDelete = try await call("sessions/\(id)", cookie: other.sessionCookie(), delete: true)
        XCTAssertEqual(otherDelete.status, 403)
        let close = try await call("sessions/\(id)", tls: true, cookie: cookie, delete: true)
        XCTAssertEqual(close.status, 200)
        let expired = try await call("device", tls: true, cookie: cookie)
        XCTAssertEqual(expired.status, 401)
    }

    func testDenySurvivesReconfigureAndDoesNotBlockTailnet() async throws {
        let queued = expectation(description: "Direct device request reached the controller queue")
        let gate = AsyncStream<Void>.makeStream()
        try await start { request in
            if request.direct && request.path == "/api/device" {
                queued.fulfill()
                for await _ in gate.stream {}
            }
        }
        let login = try await call("auth", ["method": "code", "code": "A3K9M7"])
        var body = try await offer()
        body["clientId"] = "viewer-a"
        let first = try await call("offer", body, cookie: login.sessionCookie())
        XCTAssertEqual(first.status, 200)
        let other = try await call("auth", ["method": "code", "code": "A3K9M7"])
        let second = try await call("offer", body, cookie: other.sessionCookie())
        XCTAssertEqual(second.status, 200)
        let active = await host.media.sessionCount
        XCTAssertEqual(active, 2)
        async let waiting = call("device", cookie: login.sessionCookie())
        await fulfillment(of: [queued], timeout: 2)
        let denied = try await pair(.deny)
        gate.continuation.finish()
        let dispatched = try await waiting
        XCTAssertEqual(dispatched.status, 403)
        let remaining = await host.media.sessionCount
        XCTAssertEqual(remaining, 0)
        XCTAssertEqual(denied.status, 403)
        XCTAssertEqual(peer.withLock { $0?.ip }, "127.0.0.1")
        let blocked = try await call("device", cookie: login.sessionCookie())
        XCTAssertEqual(blocked.status, 403)
        try await server.configureDirect(DirectNetworkConfig())
        try await server.configureDirect(DirectNetworkConfig(enabled: true, port: port, token: "A4K9M7"))
        let code = try await call("auth", ["method": "code", "code": "A4K9M7"], tls: true)
        XCTAssertEqual(code.status, 403)
        let deniedAgain = try await call("pair-request", client)
        XCTAssertEqual(deniedAgain.status, 403)
        let tail = try await call("device", tailnet: true)
        XCTAssertEqual(tail.status, 200)
        await server.stop()
        try await start()
        let sameProcess = try await call("auth-info")
        XCTAssertEqual(sameProcess.status, 403)
        await server.stop()
        denyList = DirectDenyList()
        try await start()
        let fresh = try await call("auth-info")
        XCTAssertEqual(fresh.status, 200)
    }

    func testUnavailableAndThrottledPrompts() async throws {
        try await start()
        let pending = try await call("pair-request", ["name": "\nStudio\r\u{202e}" + String(repeating: "A", count: 80), "platform": "iOS"])
        let repeatRequest = try await call("pair-request", client)
        XCTAssertEqual(repeatRequest.status, 429)
        let handle = try XCTUnwrap(pending.json["request"] as? String)
        let wrongTransport = try await call("pair-result", ["request": handle], tls: true)
        XCTAssertEqual(wrongTransport.status, 410)
        let displayed = try XCTUnwrap(peer.withLock { $0 })
        XCTAssertEqual(displayed.name, "Studio" + String(repeating: "A", count: 58))
        available.withLock { $0 = false }
        let info = try await call("auth-info")
        XCTAssertEqual(info.json["methods"] as? [String], ["code", "credential"])
        let locked = try await call("pair-request", client)
        XCTAssertEqual(locked.status, 409)
        let result = try await call("pair-result", ["request": handle])
        XCTAssertEqual(result.status, 409)
    }

    func testTailnetOfferIncludesLANOnlyWithDirectEnabled() async throws {
        try await start()
        let lan = try XCTUnwrap(DirectNetwork.interfaces().first?.address)
        let body = try await offer()
        for enabled in [true, false] {
            await MainActor.run { host.directConfig.enabled = enabled }
            let result = try await call("offer", body, tailnet: true)
            let answer = try XCTUnwrap(result.json["sdp"] as? String)
            let candidates = answer.components(separatedBy: "\r\n").filter { $0.hasPrefix("a=candidate:") }
            XCTAssertTrue(candidates.contains { $0.contains(" 100.64.0.10 ") })
            XCTAssertEqual(candidates.contains { $0.contains(" \(lan) ") }, enabled)
            let id = try XCTUnwrap(result.json["sessionID"] as? String)
            let close = try await call("sessions/\(id)", delete: true, tailnet: true)
            XCTAssertEqual(close.status, 200)
        }
        let request = try await call("pair-request", client, tailnet: true)
        XCTAssertEqual(request.status, 404)
    }
}
