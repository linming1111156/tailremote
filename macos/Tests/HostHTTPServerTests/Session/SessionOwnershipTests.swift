import CoreGraphics
import Foundation
import CoreVideo
import WebKit
import XCTest
@testable import TailRemote

final class SessionOwnershipTests: XCTestCase {
    private let grant = DirectAuthorization()
    static let sampleSDP = [
        "v=0",
        "o=- 123456789 2 IN IP4 127.0.0.1",
        "s=-",
        "t=0 0",
        "a=group:BUNDLE 0 1",
        "m=video 9 UDP/TLS/RTP/SAVPF 102",
        "c=IN IP4 0.0.0.0",
        "a=rtcp:9 IN IP4 0.0.0.0",
        "a=candidate:1 1 udp 2122260223 127.0.0.1 54321 typ host generation 0",
        "a=ice-ufrag:remufrag",
        "a=ice-pwd:remotepassword1234567890",
        "a=fingerprint:sha-256 11:22:33:44:55:66:77:88:99:AA:BB:CC:DD:EE:FF:00:11:22:33:44:55:66:77:88:99:AA:BB:CC:DD:EE:FF:00",
        "a=setup:actpass",
        "a=mid:0",
        "a=recvonly",
        "a=rtcp-mux",
        "a=rtpmap:102 H264/90000",
        "a=fmtp:102 level-asymmetry-allowed=1;packetization-mode=1;profile-level-id=42e01f",
        "m=application 9 UDP/DTLS/SCTP webrtc-datachannel",
        "c=IN IP4 0.0.0.0",
        "a=mid:1",
        "a=sctp-port:5000",
        ""
    ].joined(separator: "\r\n")

    private func parseJSON(_ data: Data) throws -> [String: Any] {
        let obj = try JSONSerialization.jsonObject(with: data)
        return try XCTUnwrap(obj as? [String: Any])
    }

    @MainActor
    private func createSession(
        host: HostController,
        displayID: String,
        clientIP: String,
        clientID: String? = "device-a-11111111",
        authorization: DirectAuthorization?
    ) async throws -> String {
        var payload: [String: Any] = [
            "sdp": Self.sampleSDP,
            "displayID": displayID,
            "fps": 60,
            "audio": false,
            "showCursor": false
        ]
        if let clientID { payload["clientId"] = clientID }
        let body = try JSONSerialization.data(withJSONObject: payload)
        let resp = await host.handle(HostRequest(
            method: "POST", path: "/api/offer", body: body,
            local: false, direct: authorization != nil, authorization: authorization,
            clientIP: clientIP, hostHeader: authorization == nil ? "mac.ts.net:7443" : "192.168.1.10:7444"
        ))
        XCTAssertEqual(resp.status, 200)
        return try XCTUnwrap(try parseJSON(resp.body)["sessionID"] as? String)
    }

    @MainActor
    func testConnectedQualityStatus() async throws {
        let host = HostController()
        host.directConfig = DirectNetworkConfig(enabled: true, port: 7444, token: "A3K9M7")
        let display = try XCTUnwrap(host.displays.list().first?["id"] as? String)
        let peer = WKWebView()
        let offer = try await peer.callAsyncJavaScript("""
            window.pc = new RTCPeerConnection();
            pc.addTransceiver('video', {direction:'recvonly'});
            pc.createDataChannel('control');
            await pc.setLocalDescription(await pc.createOffer());
            return pc.localDescription.sdp;
            """, in: nil, contentWorld: .page)
        let result = try await host.media.answer(sdp: XCTUnwrap(offer as? String),
            displayID: XCTUnwrap(host.displays.resolve(display)), fps: 30, codec: "H264", audio: false,
            hostIPs: ["127.0.0.1"], viewer: nil, direct: true, allowLAN: true, switchDirection: false)
        let id = result.sessionID
        defer { host.media.close(sessionID: id) }
        let capture = try XCTUnwrap(host.media.capture(sessionID: id))
        func statusRow() async throws -> [String: Any] {
            let response = await host.handle(HostRequest(
                method: "GET", path: "/api/status", body: Data(), local: true, direct: false,
                clientIP: "127.0.0.1", hostHeader: "127.0.0.1:17581"
            ))
            XCTAssertEqual(response.status, 200)
            let status = try parseJSON(response.body)
            let sessions = try XCTUnwrap(status["sessions"] as? [[String: Any]])
            return try XCTUnwrap(sessions.first { $0["id"] as? String == id })
        }
        _ = try await peer.callAsyncJavaScript("await pc.setRemoteDescription({type:'answer',sdp});",
                                               arguments: ["sdp": result.sdp], in: nil, contentWorld: .page)
        var buffer: CVPixelBuffer?
        XCTAssertEqual(CVPixelBufferCreate(nil, 640, 480, kCVPixelFormatType_420YpCbCr8BiPlanarVideoRange,
                                           [kCVPixelBufferIOSurfacePropertiesKey: [:]] as CFDictionary, &buffer), kCVReturnSuccess)
        let frame = try XCTUnwrap(buffer)
        for _ in 0..<100 where capture.stream == nil {
            try await Task.sleep(for: .milliseconds(50))
        }
        capture.removeOutput(from: try XCTUnwrap(capture.stream))
        for _ in 0..<100 {
            capture.pushCapturedFrame(frame, timestampNs: Int64(DispatchTime.now().uptimeNanoseconds), forceKeyFrame: true)
            try await Task.sleep(for: .milliseconds(50))
            if (try await statusRow()["framesEncoded"] as? Int ?? 0) > 0 { break }
        }
        let row = try await statusRow()
        XCTAssertEqual(row["displayId"] as? String, display)
        XCTAssertEqual(row["codec"] as? String, "H264")
        XCTAssertGreaterThan(try XCTUnwrap(row["codecProfile"] as? Int), 0)
        XCTAssertGreaterThan(try XCTUnwrap(row["codecLevel"] as? Int), 0)
        XCTAssertEqual(row["tailVisionMode"] as? String, "passthrough")
        XCTAssertGreaterThan(try XCTUnwrap(row["targetBitrateBps"] as? Int), 0)
        let before = try XCTUnwrap(row["settleRefinements"] as? Int)
        capture.pushCapturedFrame(frame, timestampNs: Int64(DispatchTime.now().uptimeNanoseconds))
        var after = before
        for _ in 0..<100 {
            try await Task.sleep(for: .milliseconds(50))
            let updated = try await statusRow()
            after = try XCTUnwrap(updated["settleRefinements"] as? Int)
            if after > before { break }
        }
        XCTAssertGreaterThan(after, before)
    }

    @MainActor
    func testViewerTakeoverAcrossDirectGrants() async throws {
        try await checkTakeover(grant, DirectAuthorization())
    }

    @MainActor
    func testViewerTakeoverAcrossTailnetPeers() async throws {
        try await checkTakeover(nil, nil)
    }

    @MainActor
    private func checkTakeover(_ a: DirectAuthorization?, _ b: DirectAuthorization?) async throws {
        let host = HostController()
        let ipA = a == nil ? "100.64.0.2" : "203.0.113.5"
        let ipB = b == nil ? "100.64.0.3" : "203.0.113.5"
        if a == nil {
            let peers = try [ipA, ipB].map { ip in
                try XCTUnwrap(TSAccess.Node(dictionary: ["ID": ip, "DNSName": "viewer.ts.net.",
                    "OS": "iOS", "Online": true, "TailscaleIPs": [ip]]))
            }
            host.access = TSAccess(url: URL(string: "https://mac.ts.net:7443")!, addresses: ["100.64.0.1"], peers: peers)
        } else {
            host.directConfig = DirectNetworkConfig(enabled: true, port: 7444, token: "A3K9M7")
        }
        let display = try XCTUnwrap(host.displays.list().first?["id"] as? String)
        func sessions() async throws -> [String] {
            let response = await host.handle(HostRequest(
                method: "GET", path: "/api/status", body: Data(), local: true, direct: false,
                clientIP: "127.0.0.1", hostHeader: "127.0.0.1:17581"
            ))
            let rows = try XCTUnwrap(try parseJSON(response.body)["sessions"] as? [[String: Any]])
            return try rows.map { try XCTUnwrap($0["id"] as? String) }
        }
        let first = try await createSession(host: host, displayID: display, clientIP: ipA, clientID: "viewer-a", authorization: a)
        defer { host.media.close(sessionID: first) }
        let initial = try await sessions()
        XCTAssertEqual(initial, [first])
        let second = try await createSession(host: host, displayID: display, clientIP: ipB, clientID: "viewer-b", authorization: b)
        defer { host.media.close(sessionID: second) }
        let active = try await sessions()
        XCTAssertEqual(active, [second])
        for (method, suffix) in [("GET", "/stats"), ("DELETE", "")] {
            let response = await host.handle(HostRequest(
                method: method, path: "/api/sessions/\(second)\(suffix)", body: Data(),
                local: false, direct: a != nil, authorization: a, clientIP: ipA,
                hostHeader: a == nil ? "mac.ts.net:7443" : "192.168.1.10:7444"
            ))
            XCTAssertEqual(response.status, 403)
        }
        let window = try await createSession(host: host, displayID: display, clientIP: ipB, clientID: "viewer-b", authorization: b)
        defer { host.media.close(sessionID: window) }
        let windows = try await sessions()
        XCTAssertEqual(windows.sorted(), [second, window].sorted())
    }

    @MainActor
    func testRemotePeerCannotAccessOrDeleteAnotherPeersSession() async throws {
        let host = HostController()
        let token = "A3K9M7"
        host.directConfig = DirectNetworkConfig(enabled: true, port: 7444, token: token)
        defer { host.media.endDirectViewers() }

        guard let displayID = host.displays.list().first?["id"] as? String else {
            throw XCTSkip("No display available for offer test")
        }

        let peerA = "203.0.113.5"
        let peerB = "203.0.113.9"
        let sessionID = try await createSession(host: host, displayID: displayID, clientIP: peerA, authorization: grant)
        XCTAssertEqual(host.media.sessionCount, 1)

        let peerBStats = await host.handle(HostRequest(
            method: "GET", path: "/api/sessions/\(sessionID)/stats", body: Data(),
            local: false, direct: true, authorization: DirectAuthorization(),
            clientIP: peerB, hostHeader: "192.168.1.10:7444"
        ))
        XCTAssertEqual(peerBStats.status, 403)

        let peerBStream = await host.handle(HostRequest(
            method: "POST", path: "/api/sessions/\(sessionID)/stream", body: Data("{\"maxBitrateMbps\":8,\"updateBitrate\":true}".utf8),
            local: false, direct: true, authorization: DirectAuthorization(),
            clientIP: peerB, hostHeader: "192.168.1.10:7444"
        ))
        XCTAssertEqual(peerBStream.status, 403)

        let peerBDisplay = await host.handle(HostRequest(
            method: "POST", path: "/api/sessions/\(sessionID)/display", body: Data("{\"displayId\":\"\(displayID)\"}".utf8),
            local: false, direct: true, authorization: DirectAuthorization(),
            clientIP: peerB, hostHeader: "192.168.1.10:7444"
        ))
        XCTAssertEqual(peerBDisplay.status, 403)

        let peerBAudio = await host.handle(HostRequest(
            method: "POST", path: "/api/sessions/\(sessionID)/audio", body: Data("{\"sdp\":\"v=0\"}".utf8),
            local: false, direct: true, authorization: DirectAuthorization(),
            clientIP: peerB, hostHeader: "192.168.1.10:7444"
        ))
        XCTAssertEqual(peerBAudio.status, 403)

        let peerBDelete = await host.handle(HostRequest(
            method: "DELETE", path: "/api/sessions/\(sessionID)", body: Data(),
            local: false, direct: true, authorization: DirectAuthorization(),
            clientIP: peerB, hostHeader: "192.168.1.10:7444"
        ))
        XCTAssertEqual(peerBDelete.status, 403)

        let nilCallerDelete = await host.handle(HostRequest(
            method: "DELETE", path: "/api/sessions/\(sessionID)", body: Data(),
            local: false, direct: true, authorization: DirectAuthorization(),
            clientIP: nil, hostHeader: "192.168.1.10:7444"
        ))
        XCTAssertEqual(nilCallerDelete.status, 403)

        let crossTransportStats = await host.handle(HostRequest(
            method: "GET", path: "/api/sessions/\(sessionID)/stats", body: Data(),
            local: false, direct: false,
            clientIP: peerA, hostHeader: "mac.ts.net:7443"
        ))
        XCTAssertEqual(crossTransportStats.status, 403)

        XCTAssertEqual(host.media.sessionCount, 1)

        let peerAStats = await host.handle(HostRequest(
            method: "GET", path: "/api/sessions/\(sessionID)/stats", body: Data(),
            local: false, direct: true, authorization: grant,
            clientIP: peerA, hostHeader: "192.168.1.10:7444"
        ))
        XCTAssertEqual(peerAStats.status, 200)

        let peerAMappedStream = await host.handle(HostRequest(
            method: "POST", path: "/api/sessions/\(sessionID)/stream", body: Data("{\"maxBitrateMbps\":8,\"updateBitrate\":true}".utf8),
            local: false, direct: true, authorization: grant,
            clientIP: "::ffff:\(peerA)", hostHeader: "192.168.1.10:7444"
        ))
        XCTAssertEqual(peerAMappedStream.status, 200)

        let peerADelete = await host.handle(HostRequest(
            method: "DELETE", path: "/api/sessions/\(sessionID)", body: Data(),
            local: false, direct: true, authorization: grant,
            clientIP: peerA, hostHeader: "192.168.1.10:7444"
        ))
        XCTAssertEqual(peerADelete.status, 200)
        XCTAssertEqual(host.media.sessionCount, 0)

        let missingStats = await host.handle(HostRequest(
            method: "GET", path: "/api/sessions/\(sessionID)/stats", body: Data(),
            local: false, direct: true, authorization: grant,
            clientIP: peerB, hostHeader: "192.168.1.10:7444"
        ))
        XCTAssertEqual(missingStats.status, 404)
    }

    @MainActor
    func testSameDeviceMultiWindowAndLocalManagementRemainAllowed() async throws {
        let host = HostController()
        let token = "A3K9M7"
        host.directConfig = DirectNetworkConfig(enabled: true, port: 7444, token: token)
        defer { host.media.endDirectViewers() }

        guard let displayID = host.displays.list().first?["id"] as? String else {
            throw XCTSkip("No display available for offer test")
        }

        let peerA = "203.0.113.5"
        let firstID = try await createSession(host: host, displayID: displayID, clientIP: peerA, authorization: grant)
        let secondID = try await createSession(host: host, displayID: displayID, clientIP: "::ffff:\(peerA)", authorization: grant)
        XCTAssertEqual(host.media.sessionCount, 2)

        let secondStatsFromIPv4 = await host.handle(HostRequest(
            method: "GET", path: "/api/sessions/\(secondID)/stats", body: Data(),
            local: false, direct: true, authorization: grant,
            clientIP: peerA, hostHeader: "192.168.1.10:7444"
        ))
        XCTAssertEqual(secondStatsFromIPv4.status, 200)

        let localStats = await host.handle(HostRequest(
            method: "GET", path: "/api/sessions/\(firstID)/stats", body: Data(),
            local: true, direct: false,
            clientIP: "127.0.0.1", hostHeader: "127.0.0.1:17581"
        ))
        XCTAssertEqual(localStats.status, 200)

        let localStream = await host.handle(HostRequest(
            method: "POST", path: "/api/sessions/\(firstID)/stream", body: Data("{\"maxBitrateMbps\":8,\"updateBitrate\":true}".utf8),
            local: true, direct: false,
            clientIP: "127.0.0.1", hostHeader: "127.0.0.1:17581"
        ))
        XCTAssertEqual(localStream.status, 200)

        let localDeleteFirst = await host.handle(HostRequest(
            method: "DELETE", path: "/api/sessions/\(firstID)", body: Data(),
            local: true, direct: false,
            clientIP: "127.0.0.1", hostHeader: "127.0.0.1:17581"
        ))
        XCTAssertEqual(localDeleteFirst.status, 200)
        XCTAssertEqual(host.media.sessionCount, 1)

        let localDeleteSecond = await host.handle(HostRequest(
            method: "DELETE", path: "/api/sessions/\(secondID)", body: Data(),
            local: true, direct: false,
            clientIP: nil, hostHeader: "127.0.0.1:17581"
        ))
        XCTAssertEqual(localDeleteSecond.status, 200)
        XCTAssertEqual(host.media.sessionCount, 0)
    }
}
