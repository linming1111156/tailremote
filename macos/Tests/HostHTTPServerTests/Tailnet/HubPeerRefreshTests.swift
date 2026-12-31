import Foundation
import XCTest
@testable import TailRemote

final class HubPeerRefreshTests: XCTestCase {
    @MainActor
    func testDirectTabRefreshesViewingPeerAndPollsWithPeersOrAccess() async throws {
        let server = TailHTTPServer(host: "127.0.0.1", port: 0)
        let task = Task {
            try await server.run { request in
                XCTAssertEqual(request.path, "/api/device")
                return HostResponse(status: 200, type: "application/json",
                                    body: Data(#"{"service":"tailremote","viewing":false}"#.utf8))
            }
        }
        addTeardownBlock {
            await server.stop()
            task.cancel()
            _ = await task.result
        }
        try await server.waitUntilListening()
        let listeningPort = await server.listeningPort
        let port = try XCTUnwrap(listeningPort)
        let url = URL(string: "http://127.0.0.1:\(port)")!
        let savedTab = UserDefaults.standard.object(forKey: "ShareTab")
        defer { UserDefaults.standard.set(savedTab, forKey: "ShareTab") }
        let host = HostController()
        host.directConfig.enabled = true
        host.access = nil
        let updated = expectation(description: "Available peer returns to Connect")
        var syncCalls = 0
        let model = HubViewModel(
            host: host,
            onSyncTailnet: { done in syncCalls += 1; done() },
            onOpenPeer: { _ in },
            onPeersUpdated: { peers in
                if let peer = peers.first, peer.available, !peer.viewing { updated.fulfill() }
            },
            readRecent: { [:] }
        )
        model.directEnabled = true
        model.peers = [DesktopPeer(id: "studio", name: "Studio", available: true, viewing: true, url: url)]
        model.shareTab = .direct
        model.refreshViewingPeers()
        await fulfillment(of: [updated], timeout: 3)
        XCTAssertEqual(model.peers.first?.viewing, false)

        await withCheckedContinuation { cont in
            model.refreshPeers(background: true) { cont.resume() }
        }
        XCTAssertEqual(syncCalls, 1)
        XCTAssertTrue(model.peers.isEmpty)

        host.access = TSAccess(url: URL(string: "https://mac.ts.net:7443")!, addresses: ["100.64.0.10"], peers: [])
        await withCheckedContinuation { cont in
            model.refreshPeers(background: true) { cont.resume() }
        }
        XCTAssertEqual(syncCalls, 2)
    }
}
