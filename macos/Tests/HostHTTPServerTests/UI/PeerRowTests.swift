import AppKit
import XCTest
@testable import TailRemote

private final class PeerWindow: NSWindow {
    var pointer = NSPoint.zero
    override var mouseLocationOutsideOfEventStream: NSPoint { pointer }
    var key = true
    override var isKeyWindow: Bool { key }
}

final class PeerRowTests: XCTestCase {
    @MainActor
    func testConnectAfterNameHover() throws {
        _ = NSApplication.shared
        let window = PeerWindow(contentRect: NSRect(x: 0, y: 0, width: 440, height: 60),
                                styleMask: .borderless, backing: .buffered, defer: false)
        let peer = DesktopPeer(id: "1", name: "Studio", available: true, url: URL(string: "https://studio.local"))
        var connected = false
        let row = PeerRow(peer: peer, incoming: false, isConnecting: false,
                          onConnect: { _ in connected = true }, onWake: { _ in },
                          onCopyURL: { _ in }, onOpenTroubleshooting: {})
        window.contentView = row.view
        row.view.layoutSubtreeIfNeeded()
        func descendants(_ view: NSView) -> [NSView] {
            view.subviews.flatMap { [$0] + descendants($0) }
        }
        let views = descendants(row.view)
        let name = try XCTUnwrap(views.compactMap { $0 as? NSTextField }.first { $0.stringValue == peer.name })
        let button = try XCTUnwrap(name.superview as? HubActionControl)
        let connect = try XCTUnwrap(views.compactMap { $0 as? ModernButton }.first { !$0.isHidden })
        let title = button.convert(button.bounds, to: nil)
        let action = connect.convert(connect.bounds, to: nil)
        XCTAssertFalse(title.intersects(action))

        window.pointer = NSPoint(x: title.midX, y: title.midY)
        button.updateTrackingAreas()
        connect.updateTrackingAreas()
        XCTAssertTrue(button.isHovering)
        XCTAssertFalse(connect.isHovering)
        XCTAssertEqual(name.stringValue, AppLanguage.shared.t("share.copyLink"))

        let exit = try XCTUnwrap(NSEvent.enterExitEvent(
            with: .mouseExited, location: window.pointer, modifierFlags: [], timestamp: 0,
            windowNumber: window.windowNumber, context: nil, eventNumber: 1, trackingNumber: 0, userData: nil
        ))
        button.mouseExited(with: exit)
        XCTAssertEqual(name.stringValue, peer.name)
        button.updateTrackingAreas()
        XCTAssertTrue(button.isHovering)

        window.key = false
        window.resignKey()
        XCTAssertFalse(button.isHovering)
        XCTAssertEqual(name.stringValue, peer.name)

        window.key = true
        window.becomeKey()
        XCTAssertTrue(button.isHovering)
        XCTAssertEqual(name.stringValue, AppLanguage.shared.t("share.copyLink"))

        window.pointer = NSPoint(x: action.midX, y: action.midY)
        connect.updateTrackingAreas()
        XCTAssertTrue(connect.isHovering)
        connect.performPrimaryAction()
        XCTAssertTrue(connected)
        row.update(peer: peer, incoming: false, isConnecting: true, lang: .shared)
        XCTAssertFalse(connect.isHovering)
        button.updateTrackingAreas()
        XCTAssertEqual(name.stringValue, peer.name)
        row.update(peer: peer, incoming: false, isConnecting: false, lang: .shared)
        XCTAssertTrue(connect.isHovering)
    }

    @MainActor
    func testHoverFollowsScrollAndDetachment() {
        _ = NSApplication.shared
        let window = PeerWindow(contentRect: NSRect(x: 0, y: 0, width: 200, height: 100),
                                styleMask: .borderless, backing: .buffered, defer: false)
        let scroll = NSScrollView(frame: window.contentView!.bounds)
        window.contentView = scroll
        let document = NSView(frame: NSRect(x: 0, y: 0, width: 200, height: 400))
        scroll.documentView = document
        let button = HubActionControl(frame: NSRect(x: 20, y: 20, width: 80, height: 30))
        document.addSubview(button)
        scroll.contentView.scroll(to: .zero)
        window.pointer = button.convert(NSPoint(x: 40, y: 15), to: nil)
        button.tracksHover = true
        XCTAssertTrue(button.isHovering)
        scroll.contentView.scroll(to: NSPoint(x: 0, y: 150))
        XCTAssertFalse(button.isHovering)
        scroll.contentView.scroll(to: .zero)
        XCTAssertTrue(button.isHovering)
        button.removeFromSuperview()
        XCTAssertFalse(button.isHovering)
    }
}
