import CTailRTC
import Darwin
import Foundation
import Security
import XCTest
@testable import TailRemote

func decodeSingleWireFrame(
    _ frame: Data
) -> (opcode: UInt8, session: String, display: UInt32, payload: Data)? {
    var rx = tr_priv_ipc_rx_t()
    tr_priv_ipc_rx_init(&rx)
    let maxLen = Int(TR_PRIV_IPC_MAX_FRAME_LEN)
    var body = [UInt8](repeating: 0, count: maxLen)
    var consumed = 0
    var msg = tr_priv_ipc_msg_t()
    let status = frame.withUnsafeBytes { raw -> tr_priv_ipc_rx_status_t in
        guard let base = raw.baseAddress?.assumingMemoryBound(to: UInt8.self) else {
            return TR_PRIV_IPC_RX_ERR_PARAM
        }
        return body.withUnsafeMutableBufferPointer { bodyPtr in
            tr_priv_ipc_rx_next(
                &rx,
                bodyPtr.baseAddress,
                UInt32(maxLen),
                base,
                raw.count,
                &consumed,
                &msg
            )
        }
    }
    guard status == TR_PRIV_IPC_RX_FRAME,
          consumed == frame.count,
          tr_priv_ipc_rx_at_clean_eof(&rx) else {
        return nil
    }
    let sStart = Int(msg.session_off)
    let sEnd = sStart + Int(msg.session_len)
    guard let session = String(bytes: body[sStart ..< sEnd], encoding: .utf8) else {
        return nil
    }
    let pStart = Int(msg.payload_off)
    let pEnd = pStart + Int(msg.payload_len)
    return (msg.opcode, session, msg.display_id, Data(body[pStart ..< pEnd]))
}

final class PrivilegedInputDaemonTests: XCTestCase {
    func testIsAuthorizedPeerUID() {
        XCTAssertTrue(PrivilegedInputDaemon.isAuthorizedPeerUID(501, consoleUID: 501, hasConsoleUser: true))
        XCTAssertFalse(PrivilegedInputDaemon.isAuthorizedPeerUID(502, consoleUID: 501, hasConsoleUser: true))
        XCTAssertTrue(PrivilegedInputDaemon.isAuthorizedPeerUID(0, consoleUID: 501, hasConsoleUser: true))
        XCTAssertTrue(PrivilegedInputDaemon.isAuthorizedPeerUID(0, consoleUID: 0, hasConsoleUser: false))
        XCTAssertFalse(PrivilegedInputDaemon.isAuthorizedPeerUID(501, consoleUID: 0, hasConsoleUser: false))
        XCTAssertFalse(PrivilegedInputDaemon.isAuthorizedPeerUID(501, consoleUID: 501, hasConsoleUser: false))
    }

    private static func makeKeyDown(_ code: String, mods: UInt8 = 0) -> Data {
        let bytes = Array(code.utf8)
        return Data([0x05, mods, 0x00, UInt8(bytes.count)] + bytes)
    }

    private static func makeText(_ text: String) -> Data {
        let bytes = Array(text.utf8)
        var data = Data([0x07])
        var lenLE = UInt16(bytes.count).littleEndian
        withUnsafeBytes(of: &lenLE) { data.append(contentsOf: $0) }
        data.append(contentsOf: bytes)
        return data
    }

    func testBuildForwardAndReleaseFramesRoundTripBinaryPayload() throws {
        let payload = Self.makeKeyDown("KeyA", mods: 2)
        let frame = try XCTUnwrap(PrivilegedInputClient.buildForwardFrame(
            sessionID: "session-1",
            display: 42,
            data: payload
        ))
        let decoded = try XCTUnwrap(decodeSingleWireFrame(frame))
        XCTAssertEqual(decoded.opcode, UInt8(TR_PRIV_IPC_OP_FORWARD))
        XCTAssertEqual(decoded.session, "session-1")
        XCTAssertEqual(decoded.display, 42)
        XCTAssertEqual(decoded.payload, payload)

        let releaseFrame = try XCTUnwrap(PrivilegedInputClient.buildReleaseFrame(sessionID: "session-1"))
        let decodedRel = try XCTUnwrap(decodeSingleWireFrame(releaseFrame))
        XCTAssertEqual(decodedRel.opcode, UInt8(TR_PRIV_IPC_OP_RELEASE))
        XCTAssertEqual(decodedRel.session, "session-1")
        XCTAssertEqual(decodedRel.display, 0)
        XCTAssertTrue(decodedRel.payload.isEmpty)
    }

    func testBuildFrameRejectsJSONAndMalformedBinary() {
        XCTAssertNil(PrivilegedInputClient.buildForwardFrame(
            sessionID: "s1",
            display: 1,
            data: Data(#"{"type":"key","action":"down","code":"KeyA"}"#.utf8)
        ))
        XCTAssertNil(PrivilegedInputClient.buildForwardFrame(
            sessionID: "s1",
            display: 1,
            data: Data("{\"type\":\"key\"}\n{\"session\":\"victim\",\"action\":\"release\"}".utf8)
        ))
        XCTAssertNil(PrivilegedInputClient.buildForwardFrame(
            sessionID: "s1",
            display: 1,
            data: Data([0x05, 0x00, 0x00, 0x04, 0x4B])
        ))
        XCTAssertNil(PrivilegedInputClient.buildForwardFrame(
            sessionID: "s1",
            display: 1,
            data: Data()
        ))
    }

    func testBuildForwardFrameHandlesNewlinesInSessionIDAndForwardsBinaryText() throws {
        let payload = Self.makeText("line1\nline2\rline3")
        let frame = try XCTUnwrap(PrivilegedInputClient.buildForwardFrame(
            sessionID: "s1\"\n{\"action\":\"release\"}",
            display: 7,
            data: payload
        ))
        let decoded = try XCTUnwrap(decodeSingleWireFrame(frame))
        XCTAssertEqual(decoded.opcode, UInt8(TR_PRIV_IPC_OP_FORWARD))
        XCTAssertEqual(decoded.session, "s1\"\n{\"action\":\"release\"}")
        XCTAssertEqual(decoded.display, 7)
        XCTAssertEqual(decoded.payload, payload)
    }

    func testProcessClientStreamRejectsDispatchReleasesHeldAndClosesAfterConsoleUserSwitch() throws {
        var fds: [Int32] = [-1, -1]
        XCTAssertEqual(socketpair(AF_UNIX, SOCK_STREAM, 0, &fds), 0)
        let serverFD = fds[0]
        let clientFD = fds[1]
        defer { Darwin.close(clientFD) }

        let stateLock = NSLock()
        var activeConsoleUID: uid_t = 501
        var dispatchedPayloads: [Data] = []
        var releaseAllCount = 0

        let firstDispatched = expectation(description: "first frame dispatched")
        let streamClosed = expectation(description: "client stream closed after user switch")

        DispatchQueue.global(qos: .userInitiated).async {
            PrivilegedInputDaemon.processClientStream(
                fd: serverFD,
                peerUID: 501,
                isAuthorized: { peerUID in
                    let currentConsoleUID = stateLock.withLock { activeConsoleUID }
                    return PrivilegedInputDaemon.isAuthorizedPeerUID(
                        peerUID,
                        consoleUID: currentConsoleUID,
                        hasConsoleUser: true
                    )
                },
                onRelease: { _ in },
                onDispatch: { _, _, payload in
                    stateLock.withLock {
                        dispatchedPayloads.append(payload)
                    }
                    firstDispatched.fulfill()
                },
                onReleaseAll: {
                    stateLock.withLock {
                        releaseAllCount += 1
                    }
                }
            )
            streamClosed.fulfill()
        }

        let firstFrame = try XCTUnwrap(PrivilegedInputClient.buildForwardFrame(
            sessionID: "s1",
            display: 1,
            data: Self.makeKeyDown("KeyA")
        ))
        let firstBytes = Array(firstFrame)
        XCTAssertEqual(Darwin.write(clientFD, firstBytes, firstBytes.count), firstBytes.count)
        wait(for: [firstDispatched], timeout: 2.0)

        stateLock.withLock {
            activeConsoleUID = 502
        }

        let secondFrame = try XCTUnwrap(PrivilegedInputClient.buildForwardFrame(
            sessionID: "s1",
            display: 1,
            data: Self.makeKeyDown("KeyB")
        ))
        let secondBytes = Array(secondFrame)
        XCTAssertEqual(Darwin.write(clientFD, secondBytes, secondBytes.count), secondBytes.count)
        wait(for: [streamClosed], timeout: 2.0)

        let (dispatchedCount, releases) = stateLock.withLock { (dispatchedPayloads.count, releaseAllCount) }
        XCTAssertEqual(dispatchedCount, 1)
        XCTAssertEqual(releases, 1)

        var eofByte: UInt8 = 0
        XCTAssertEqual(Darwin.read(clientFD, &eofByte, 1), 0)
    }

    func testIdleClientRevokedReleasesHeldAndDisconnectsWithoutNewBytes() throws {
        var fds: [Int32] = [-1, -1]
        XCTAssertEqual(socketpair(AF_UNIX, SOCK_STREAM, 0, &fds), 0)
        let serverFD = fds[0]
        let clientFD = fds[1]
        defer { Darwin.close(clientFD) }

        let registry = PrivilegedInputDaemon.ActiveClientRegistry()
        let stateLock = NSLock()
        var activeConsoleUID: uid_t = 501
        var dispatchedCount = 0
        var releaseAllCount = 0

        let firstDispatched = expectation(description: "initial key-down dispatched")
        let streamClosed = expectation(description: "idle client disconnected on revocation")

        DispatchQueue.global(qos: .userInitiated).async {
            PrivilegedInputDaemon.processClientStream(
                fd: serverFD,
                peerUID: 501,
                registry: registry,
                isAuthorized: { peerUID in
                    let currentConsoleUID = stateLock.withLock { activeConsoleUID }
                    return PrivilegedInputDaemon.isAuthorizedPeerUID(
                        peerUID,
                        consoleUID: currentConsoleUID,
                        hasConsoleUser: true
                    )
                },
                onRelease: { _ in },
                onDispatch: { _, _, _ in
                    stateLock.withLock {
                        dispatchedCount += 1
                    }
                    firstDispatched.fulfill()
                },
                onReleaseAll: {
                    stateLock.withLock {
                        releaseAllCount += 1
                    }
                }
            )
            streamClosed.fulfill()
        }

        let keyDownFrame = try XCTUnwrap(PrivilegedInputClient.buildForwardFrame(
            sessionID: "s1",
            display: 1,
            data: Self.makeKeyDown("ShiftLeft")
        ))
        let bytes = Array(keyDownFrame)
        XCTAssertEqual(Darwin.write(clientFD, bytes, bytes.count), bytes.count)
        wait(for: [firstDispatched], timeout: 2.0)

        stateLock.withLock {
            activeConsoleUID = 502
        }
        let revoked = registry.revokeUnauthorized { peerUID in
            PrivilegedInputDaemon.isAuthorizedPeerUID(peerUID, consoleUID: 502, hasConsoleUser: true)
        }
        XCTAssertEqual(revoked, [serverFD])

        wait(for: [streamClosed], timeout: 2.0)

        let (dispatched, releases) = stateLock.withLock { (dispatchedCount, releaseAllCount) }
        XCTAssertEqual(dispatched, 1)
        XCTAssertEqual(releases, 1)

        var eofByte: UInt8 = 0
        XCTAssertEqual(Darwin.read(clientFD, &eofByte, 1), 0)
    }

    func testIsBinaryReplacedDetectsAtomicReplaceUnchangedMissingAndSignatureGate() throws {
        let fm = FileManager.default
        let tempRoot = fm.temporaryDirectory.appendingPathComponent("tr-daemon-id-\(UUID().uuidString)")
        let contentsDir = tempRoot.appendingPathComponent("TailRemote.app/Contents")
        let macosDir = contentsDir.appendingPathComponent("MacOS")
        let execURL = macosDir.appendingPathComponent("TailRemote")
        let plistURL = contentsDir.appendingPathComponent("Info.plist")
        try fm.createDirectory(at: macosDir, withIntermediateDirectories: true)
        defer { try? fm.removeItem(at: tempRoot) }

        try Data("v1".utf8).write(to: execURL)
        let writePlist: (String) throws -> Void = { version in
            let data = try PropertyListSerialization.data(
                fromPropertyList: ["CFBundleShortVersionString": version],
                format: .xml,
                options: 0
            )
            try data.write(to: plistURL, options: .atomic)
        }
        try writePlist("2.4.0")

        let startup = try XCTUnwrap(PrivilegedInputDaemon.BinaryIdentity.capture(atPath: execURL.path))
        XCTAssertEqual(startup.bundleVersion, "2.4.0")

        var verifyCalls = 0
        XCTAssertFalse(PrivilegedInputDaemon.isBinaryReplaced(
            startup: startup,
            executablePath: execURL.path,
            verifySignature: { _ in
                verifyCalls += 1
                return true
            }
        ))
        XCTAssertEqual(verifyCalls, 0)

        let stagedURL = macosDir.appendingPathComponent("TailRemote.new")
        try Data("v2".utf8).write(to: stagedURL)
        XCTAssertEqual(rename(stagedURL.path, execURL.path), 0)

        XCTAssertTrue(PrivilegedInputDaemon.isBinaryReplaced(
            startup: startup,
            executablePath: execURL.path,
            verifySignature: { _ in true }
        ))
        XCTAssertFalse(PrivilegedInputDaemon.isBinaryReplaced(
            startup: startup,
            executablePath: execURL.path,
            verifySignature: { _ in false }
        ))

        let postReplace = try XCTUnwrap(PrivilegedInputDaemon.BinaryIdentity.capture(atPath: execURL.path))
        try writePlist("2.4.1")
        XCTAssertTrue(PrivilegedInputDaemon.isBinaryReplaced(
            startup: postReplace,
            executablePath: execURL.path,
            verifySignature: { _ in true }
        ))

        try fm.removeItem(at: execURL)
        XCTAssertFalse(PrivilegedInputDaemon.isBinaryReplaced(
            startup: startup,
            executablePath: execURL.path,
            verifySignature: { _ in true }
        ))
        XCTAssertNil(PrivilegedInputDaemon.BinaryIdentity.capture(atPath: ""))
    }

    private func bindUnixServer(at path: String) -> Int32 {
        unlink(path)
        let fd = Darwin.socket(AF_UNIX, SOCK_STREAM, 0)
        guard fd >= 0 else { return -1 }
        var addr = sockaddr_un()
        addr.sun_family = sa_family_t(AF_UNIX)
        let maxLen = MemoryLayout.size(ofValue: addr.sun_path)
        _ = withUnsafeMutablePointer(to: &addr.sun_path.0) { ptr in
            path.withCString { cstr in
                strncpy(ptr, cstr, maxLen - 1)
            }
        }
        let bound = withUnsafePointer(to: &addr) {
            $0.withMemoryRebound(to: sockaddr.self, capacity: 1) {
                Darwin.bind(fd, $0, socklen_t(MemoryLayout<sockaddr_un>.size))
            }
        }
        guard bound == 0, Darwin.listen(fd, 4) == 0 else {
            Darwin.close(fd)
            return -1
        }
        return fd
    }

    private func readOneForwardPayload(from fd: Int32) -> Data? {
        var rx = tr_priv_ipc_rx_t()
        tr_priv_ipc_rx_init(&rx)
        let maxLen = Int(TR_PRIV_IPC_MAX_FRAME_LEN)
        var body = [UInt8](repeating: 0, count: maxLen)
        var chunk = [UInt8](repeating: 0, count: 1024)
        while true {
            let n = Darwin.read(fd, &chunk, chunk.count)
            if n <= 0 { return nil }
            var off = 0
            while off < n {
                var consumed = 0
                var msg = tr_priv_ipc_msg_t()
                let st = chunk.withUnsafeBufferPointer { cPtr in
                    body.withUnsafeMutableBufferPointer { bPtr in
                        tr_priv_ipc_rx_next(
                            &rx,
                            bPtr.baseAddress,
                            UInt32(maxLen),
                            cPtr.baseAddress!.advanced(by: off),
                            n - off,
                            &consumed,
                            &msg
                        )
                    }
                }
                off += consumed
                if st == TR_PRIV_IPC_RX_FRAME {
                    guard msg.opcode == UInt8(TR_PRIV_IPC_OP_FORWARD) else { return nil }
                    let pOff = Int(msg.payload_off)
                    return Data(body[pOff ..< pOff + Int(msg.payload_len)])
                }
                if st != TR_PRIV_IPC_RX_NEED_MORE { return nil }
            }
        }
    }

    func testPrivilegedInputClientReconnectsAfterDaemonRespawn() throws {
        let sockPath = "/tmp/tr-daemon-\(UInt32.random(in: 10000...99999)).sock"
        defer { unlink(sockPath) }

        let server1 = bindUnixServer(at: sockPath)
        XCTAssertGreaterThanOrEqual(server1, 0)

        let client = PrivilegedInputClient(socketPath: sockPath)
        let payload1 = Self.makeKeyDown("KeyA")
        let firstReceived = expectation(description: "first server received event")
        var accepted1: Int32 = -1
        DispatchQueue.global(qos: .userInitiated).async {
            accepted1 = Darwin.accept(server1, nil, nil)
            if accepted1 >= 0, self.readOneForwardPayload(from: accepted1) == payload1 {
                firstReceived.fulfill()
            }
        }

        XCTAssertTrue(client.forward(sessionID: "s1", display: 1, data: payload1))
        wait(for: [firstReceived], timeout: 2.0)

        Darwin.close(accepted1)
        Darwin.close(server1)
        unlink(sockPath)

        let droppedPayload = Self.makeKeyDown("KeyB")
        XCTAssertFalse(client.forward(sessionID: "s1", display: 1, data: droppedPayload))

        let server2 = bindUnixServer(at: sockPath)
        XCTAssertGreaterThanOrEqual(server2, 0)
        defer { Darwin.close(server2) }

        let payload3 = Self.makeKeyDown("KeyC")
        let secondReceived = expectation(description: "respawned server received event")
        var accepted2: Int32 = -1
        DispatchQueue.global(qos: .userInitiated).async {
            accepted2 = Darwin.accept(server2, nil, nil)
            if accepted2 >= 0, self.readOneForwardPayload(from: accepted2) == payload3 {
                secondReceived.fulfill()
            }
        }

        XCTAssertTrue(client.forward(sessionID: "s1", display: 1, data: payload3))
        wait(for: [secondReceived], timeout: 2.0)

        Darwin.close(accepted2)
        let keyD = Self.makeKeyDown("KeyD")
        let thirdReceived = expectation(description: "immediate reconnect retry received event")
        DispatchQueue.global(qos: .userInitiated).async {
            let accepted3 = Darwin.accept(server2, nil, nil)
            defer { if accepted3 >= 0 { Darwin.close(accepted3) } }
            if accepted3 >= 0, self.readOneForwardPayload(from: accepted3) == keyD {
                thirdReceived.fulfill()
            }
        }

        XCTAssertTrue(client.forward(sessionID: "s1", display: 1, data: keyD))
        wait(for: [thirdReceived], timeout: 2.0)
    }

    func testVerifyOnDiskCodeSignatureUsesPreCapturedRequirementAfterOriginalRemoved() throws {
        let fm = FileManager.default
        let tempDir = fm.temporaryDirectory.appendingPathComponent("tr-sig-\(UUID().uuidString)")
        try fm.createDirectory(at: tempDir, withIntermediateDirectories: true)
        defer { try? fm.removeItem(at: tempDir) }

        let origURL = tempDir.appendingPathComponent("orig")
        let replacementURL = tempDir.appendingPathComponent("replacement")
        let wrongIDURL = tempDir.appendingPathComponent("wrong-id")
        let sourceBin = URL(fileURLWithPath: "/usr/bin/true")
        try fm.copyItem(at: sourceBin, to: origURL)
        try fm.copyItem(at: sourceBin, to: replacementURL)
        try fm.copyItem(at: sourceBin, to: wrongIDURL)

        let sign: (URL, String) throws -> Void = { url, identifier in
            let proc = Process()
            proc.executableURL = URL(fileURLWithPath: "/usr/bin/codesign")
            proc.arguments = ["--force", "--sign", "-", "--identifier", identifier, url.path]
            try proc.run()
            proc.waitUntilExit()
            XCTAssertEqual(proc.terminationStatus, 0)
        }
        try sign(origURL, "com.reddawn.tailremote.test.refresh")
        try sign(replacementURL, "com.reddawn.tailremote.test.refresh")
        try sign(wrongIDURL, "com.reddawn.tailremote.test.other")

        var preCapturedReq: SecRequirement?
        let status = SecRequirementCreateWithString(
            #"identifier "com.reddawn.tailremote.test.refresh""# as CFString,
            [],
            &preCapturedReq
        )
        XCTAssertEqual(status, errSecSuccess)
        let requirement = try XCTUnwrap(preCapturedReq)

        // Remove original binary before verifying replacement with the pre-captured requirement.
        try fm.removeItem(at: origURL)

        XCTAssertTrue(PrivilegedInputDaemon.verifyOnDiskCodeSignature(
            atPath: replacementURL.path,
            requirement: requirement
        ))
        XCTAssertFalse(PrivilegedInputDaemon.verifyOnDiskCodeSignature(
            atPath: wrongIDURL.path,
            requirement: requirement
        ))
        XCTAssertFalse(PrivilegedInputDaemon.verifyOnDiskCodeSignature(
            atPath: replacementURL.path,
            requirement: nil
        ))
    }

    func testRefreshShutdownDrainsActiveClientReleaseAllBeforeExit() throws {
        let sockPath = "/tmp/tr-drain-\(UInt32.random(in: 10000...99999)).sock"
        let serverFD = bindUnixServer(at: sockPath)
        XCTAssertGreaterThanOrEqual(serverFD, 0)
        defer { unlink(sockPath) }

        var fds: [Int32] = [-1, -1]
        XCTAssertEqual(socketpair(AF_UNIX, SOCK_STREAM, 0, &fds), 0)
        let workerFD = fds[0]
        let peerFD = fds[1]
        defer { Darwin.close(peerFD) }

        let registry = PrivilegedInputDaemon.ActiveClientRegistry()
        let clientGroup = DispatchGroup()
        let orderLock = NSLock()
        var events: [String] = []

        let keyDownDispatched = expectation(description: "key-down dispatched")
        let shutdownCompleted = expectation(description: "refresh shutdown completed")

        clientGroup.enter()
        DispatchQueue.global(qos: .userInitiated).async {
            defer { clientGroup.leave() }
            PrivilegedInputDaemon.processClientStream(
                fd: workerFD,
                peerUID: 501,
                registry: registry,
                isAuthorized: { _ in true },
                onRelease: { _ in },
                onDispatch: { _, _, _ in
                    keyDownDispatched.fulfill()
                },
                onReleaseAll: {
                    usleep(120_000)
                    DispatchQueue.main.sync {
                        usleep(30_000)
                        orderLock.withLock { events.append("releaseAll") }
                    }
                }
            )
        }

        let keyDownFrame = try XCTUnwrap(PrivilegedInputClient.buildForwardFrame(
            sessionID: "s1",
            display: 1,
            data: Self.makeKeyDown("ShiftLeft")
        ))
        let bytes = Array(keyDownFrame)
        XCTAssertEqual(Darwin.write(peerFD, bytes, bytes.count), bytes.count)
        wait(for: [keyDownDispatched], timeout: 2.0)

        DispatchQueue.global(qos: .userInitiated).async {
            PrivilegedInputDaemon.performRefreshShutdown(
                serverFD: serverFD,
                incomingFD: -1,
                socketPath: sockPath,
                registry: registry,
                clientGroup: clientGroup,
                onExit: {
                    orderLock.withLock { events.append("exit") }
                    shutdownCompleted.fulfill()
                }
            )
        }

        wait(for: [shutdownCompleted], timeout: 3.0)
        let recorded = orderLock.withLock { events }
        XCTAssertEqual(recorded, ["releaseAll", "exit"])
        XCTAssertFalse(FileManager.default.fileExists(atPath: sockPath))
    }

    func testLargeBinaryTextFrameAcceptedOverDaemonSocket() throws {
        var fds: [Int32] = [-1, -1]
        XCTAssertEqual(Darwin.socketpair(AF_UNIX, SOCK_STREAM, 0, &fds), 0)
        let serverFD = fds[0]
        let clientFD = fds[1]
        defer { Darwin.close(clientFD) }

        let largeText = String(repeating: "a", count: 50_000)
        let textBytes = Array(largeText.utf8)
        var frame = Data(capacity: 3 + textBytes.count)
        frame.append(0x07)
        var leLen = UInt16(textBytes.count).littleEndian
        withUnsafeBytes(of: &leLen) { frame.append(contentsOf: $0) }
        frame.append(contentsOf: textBytes)

        let wire = try XCTUnwrap(PrivilegedInputClient.buildForwardFrame(sessionID: "s-large", display: 1, data: frame))
        XCTAssertGreaterThan(wire.count, 50_000)

        let dispatched = expectation(description: "large binary text frame dispatched")
        var receivedData: Data?
        DispatchQueue.global(qos: .userInitiated).async {
            PrivilegedInputDaemon.processClientStream(
                fd: serverFD,
                peerUID: getuid(),
                isAuthorized: { _ in true },
                onRelease: { _ in },
                onDispatch: { _, _, data in
                    receivedData = data
                    dispatched.fulfill()
                },
                onReleaseAll: {}
            )
        }

        let wireBytes = Array(wire)
        var offset = 0
        while offset < wireBytes.count {
            let n = wireBytes.withUnsafeBytes { raw in
                Darwin.write(clientFD, raw.baseAddress!.advanced(by: offset), wireBytes.count - offset)
            }
            XCTAssertGreaterThan(n, 0)
            offset += n
        }
        Darwin.shutdown(clientFD, SHUT_WR)

        wait(for: [dispatched], timeout: 3.0)
        XCTAssertEqual(receivedData, frame)
    }
}
