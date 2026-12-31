import AppKit
import XCTest
@testable import TailRemote

final class CursorShapeTests: XCTestCase {
    @MainActor
    func testAllKnownSystemCursorsHaveDistinctDeterministicFingerprintsAndExpectedCSSNames() {
        _ = NSApplication.shared

        var cases: [(label: String, cursor: NSCursor, expectedCSS: String, requireDistinct: Bool)] = [
            ("arrow", .arrow, "default", true),
            ("iBeam", .iBeam, "text", true),
            ("iBeamCursorForVerticalLayout", .iBeamCursorForVerticalLayout, "text", true),
            ("pointingHand", .pointingHand, "pointer", true),
            ("openHand", .openHand, "grab", true),
            ("closedHand", .closedHand, "grabbing", true),
            ("crosshair", .crosshair, "crosshair", true),
            ("operationNotAllowed", .operationNotAllowed, "not-allowed", true),
            ("contextualMenu", .contextualMenu, "context-menu", false),
            ("dragCopy", .dragCopy, "copy", false),
            ("dragLink", .dragLink, "alias", false),
        ]
        if #available(macOS 15.0, *) {
            cases.append(("zoomIn", .zoomIn, "zoom-in", false))
            cases.append(("zoomOut", .zoomOut, "zoom-out", false))
            cases.append(("columnResize(all)", .columnResize(directions: .all), "col-resize", true))
            cases.append(("columnResize(left)", .columnResize(directions: .left), "col-resize", true))
            cases.append(("columnResize(right)", .columnResize(directions: .right), "col-resize", true))
            cases.append(("rowResize(all)", .rowResize(directions: .all), "row-resize", true))
            cases.append(("rowResize(up)", .rowResize(directions: .up), "row-resize", true))
            cases.append(("rowResize(down)", .rowResize(directions: .down), "row-resize", true))
            let framePositions: [(String, NSCursor.FrameResizePosition, String)] = [
                ("left", .left, "ew-resize"),
                ("right", .right, "ew-resize"),
                ("top", .top, "ns-resize"),
                ("bottom", .bottom, "ns-resize"),
                ("topLeft", .topLeft, "nwse-resize"),
                ("bottomRight", .bottomRight, "nwse-resize"),
                ("topRight", .topRight, "nesw-resize"),
                ("bottomLeft", .bottomLeft, "nesw-resize"),
            ]
            let frameDirections: [(String, NSCursor.FrameResizeDirection.Set)] = [
                ("all", .all),
                ("inward", .inward),
                ("outward", .outward),
            ]
            for (posName, position, cssName) in framePositions {
                for (dirName, directions) in frameDirections {
                    cases.append((
                        "frameResize(\(posName),\(dirName))",
                        .frameResize(position: position, directions: directions),
                        cssName,
                        false
                    ))
                }
            }
        } else {
            cases.append(contentsOf: [
                ("resizeLeftRight", .resizeLeftRight, "ew-resize", true),
                ("resizeLeft", .resizeLeft, "ew-resize", true),
                ("resizeRight", .resizeRight, "ew-resize", true),
                ("resizeUpDown", .resizeUpDown, "ns-resize", true),
                ("resizeUp", .resizeUp, "ns-resize", true),
                ("resizeDown", .resizeDown, "ns-resize", true),
            ])
        }

        var fingerprintToCSS: [UInt64: String] = [:]
        for item in cases {
            let first = MediaEngine.cursorFingerprint(item.cursor)
            let second = MediaEngine.cursorFingerprint(item.cursor)
            XCTAssertNotNil(first, "Expected non-nil fingerprint for \(item.label)")
            XCTAssertEqual(first, second, "Expected deterministic fingerprint for \(item.label)")
            if let fp = first {
                if let existingCSS = fingerprintToCSS[fp] {
                    XCTAssertFalse(item.requireDistinct, "Expected distinct fingerprint for \(item.label)")
                    XCTAssertEqual(existingCSS, item.expectedCSS, "Fingerprint collision with conflicting CSS for \(item.label)")
                } else {
                    fingerprintToCSS[fp] = item.expectedCSS
                }
            }
            XCTAssertEqual(MediaEngine.cursorFrames[item.expectedCSS], BinaryControlFrame.encodeCursorShape(item.expectedCSS))
            XCTAssertEqual(MediaEngine.cursorShape(for: item.cursor), item.expectedCSS, "Unexpected CSS shape for \(item.label)")
        }
    }
}
