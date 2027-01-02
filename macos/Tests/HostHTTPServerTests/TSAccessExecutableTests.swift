import Foundation
import XCTest
@testable import TailRemote

final class TSAccessExecutableTests: XCTestCase {
    private var tempDir: URL!

    override func setUpWithError() throws {
        tempDir = FileManager.default.temporaryDirectory
            .appendingPathComponent("TSAccessExecutableTests-\(UUID().uuidString)", isDirectory: true)
        try FileManager.default.createDirectory(at: tempDir, withIntermediateDirectories: true)
    }

    override func tearDownWithError() throws {
        TSAccess.invalidateCachedExecutable()
        if let tempDir {
            try? FileManager.default.removeItem(at: tempDir)
        }
    }

    func testDefaultCandidatePathsIncludesLocalizedAppStoreBundleInOrder() {
        XCTAssertEqual(TSAccess.defaultCandidatePaths, [
            "/Applications/Tailscale.app/Contents/MacOS/Tailscale",
            "/Applications/Tailscale.localized/Tailscale.app/Contents/MacOS/Tailscale",
            "/opt/homebrew/bin/tailscale",
            "/usr/local/bin/tailscale"
        ])
    }

    func testDisconnectedLocalizedAppResolvesWithoutLaunching() throws {
        let app = try createFakeAppBundle(named: "Applications/Tailscale.localized/Tailscale.app")
        try PropertyListSerialization.data(
            fromPropertyList: ["CFBundleIdentifier": "test.tailremote.disconnected"], format: .xml, options: 0
        ).write(to: app.infoPlist)
        let log = tempDir.appendingPathComponent("calls.log")
        try Data("#!/bin/sh\necho \"$*\" >> \"\(log.path)\"\n".utf8).write(to: app.exe)
        let candidates = TSAccess.defaultCandidatePaths.map { tempDir.path + $0 }

        for _ in 0..<2 {
            let cli = try TSAccess.cachedExecutable(candidates: candidates)
            XCTAssertEqual(cli, app.exe.path)
            XCTAssertThrowsError(try TSAccess.configure(cli: cli)) { error in
                XCTAssertEqual(error as? TSAccess.AccessError, .disconnected)
            }
        }
        XCTAssertFalse(FileManager.default.fileExists(atPath: log.path))
    }

    func testLocalBinLauncherAndIndependentCLIUseTheirOwnConnectionState() throws {
        let app = try createFakeAppBundle()
        let log = tempDir.appendingPathComponent("calls.log")
        try Data("#!/bin/sh\necho app >> \"\(log.path)\"\n".utf8).write(to: app.exe)
        let cli = tempDir.appendingPathComponent("usr/local/bin/tailscale")
        try FileManager.default.createDirectory(at: cli.deletingLastPathComponent(), withIntermediateDirectories: true)
        try Data("#!/bin/sh\n\(app.exe.path) \"$@\"\n".utf8).write(to: cli)
        try FileManager.default.setAttributes([.posixPermissions: 0o755], ofItemAtPath: cli.path)
        let resolved = try TSAccess.cachedExecutable(candidates: [cli.path])
        XCTAssertThrowsError(try TSAccess.configure(cli: resolved)) { error in
            XCTAssertEqual(error as? TSAccess.AccessError, .disconnected)
        }
        XCTAssertFalse(FileManager.default.fileExists(atPath: log.path))

        try Data("#!/bin/sh\necho \"$*\" >> \"\(log.path)\"\necho '{\"BackendState\":\"Starting\"}'\n".utf8).write(to: cli)
        XCTAssertThrowsError(try TSAccess.configure(cli: TSAccess.cachedExecutable(candidates: [cli.path]))) { error in
            XCTAssertEqual(error as? TSAccess.AccessError, .reconnecting)
        }
        XCTAssertEqual(try String(contentsOf: log, encoding: .utf8), "status --json\n")
    }

    func testCachedExecutableReusesResolvedPathAndInvalidatesOnFailure() throws {
        let probeLog = tempDir.appendingPathComponent("probes.log")
        let failFlag = tempDir.appendingPathComponent("fail-first")
        let first = tempDir.appendingPathComponent("tailscale-first")
        let second = tempDir.appendingPathComponent("tailscale-second")

        let firstScript = """
        #!/bin/sh
        if [ "$1" = "--version" ]; then
            echo "first" >> "\(probeLog.path)"
            if [ -f "\(failFlag.path)" ]; then
                exit 1
            fi
            echo "1.106.4"
            exit 0
        fi
        if [ -f "\(failFlag.path)" ]; then
            exit 1
        fi
        exit 0
        """
        let secondScript = """
        #!/bin/sh
        if [ "$1" = "--version" ]; then
            echo "second" >> "\(probeLog.path)"
            echo "1.106.4"
            exit 0
        fi
        exit 0
        """
        try Data(firstScript.utf8).write(to: first)
        try Data(secondScript.utf8).write(to: second)
        try FileManager.default.setAttributes([.posixPermissions: 0o755], ofItemAtPath: first.path)
        try FileManager.default.setAttributes([.posixPermissions: 0o755], ofItemAtPath: second.path)

        let candidates = [first.path, second.path]
        TSAccess.invalidateCachedExecutable()

        let resolved1 = try TSAccess.cachedExecutable(candidates: candidates)
        let resolved2 = try TSAccess.cachedExecutable(candidates: candidates)
        XCTAssertEqual(resolved1, first.path)
        XCTAssertEqual(resolved2, first.path)
        let probesBeforeFailure = try String(contentsOf: probeLog, encoding: .utf8)
            .split(separator: "\n")
        XCTAssertEqual(probesBeforeFailure.count, 1)

        try Data("1".utf8).write(to: failFlag)
        XCTAssertThrowsError(try TSAccess.configure(cli: first.path))

        let resolvedAfterFailure = try TSAccess.cachedExecutable(candidates: candidates)
        XCTAssertEqual(resolvedAfterFailure, second.path)
    }

    func testResolveExecutableRejectsGroupAndWorldWritableBinariesAndDirs() throws {
        let script = "#!/bin/sh\necho 1.106.4\n"

        let groupWritable = tempDir.appendingPathComponent("tailscale-gw")
        try Data(script.utf8).write(to: groupWritable)
        try FileManager.default.setAttributes([.posixPermissions: 0o775], ofItemAtPath: groupWritable.path)
        XCTAssertFalse(TSAccess.isTrustedExecutable(at: groupWritable.path))

        let worldWritable = tempDir.appendingPathComponent("tailscale-ww")
        try Data(script.utf8).write(to: worldWritable)
        try FileManager.default.setAttributes([.posixPermissions: 0o777], ofItemAtPath: worldWritable.path)
        XCTAssertFalse(TSAccess.isTrustedExecutable(at: worldWritable.path))

        let badDir = tempDir.appendingPathComponent("world-writable-dir", isDirectory: true)
        try FileManager.default.createDirectory(at: badDir, withIntermediateDirectories: true)
        let inBadDir = badDir.appendingPathComponent("tailscale")
        try Data(script.utf8).write(to: inBadDir)
        try FileManager.default.setAttributes([.posixPermissions: 0o755], ofItemAtPath: inBadDir.path)
        try FileManager.default.setAttributes([.posixPermissions: 0o777], ofItemAtPath: badDir.path)
        XCTAssertFalse(TSAccess.isTrustedExecutable(at: inBadDir.path))

        let good = tempDir.appendingPathComponent("tailscale-ok")
        try Data(script.utf8).write(to: good)
        try FileManager.default.setAttributes([.posixPermissions: 0o755], ofItemAtPath: good.path)

        let resolved = try TSAccess.resolveExecutable(candidates: [groupWritable.path, worldWritable.path, inBadDir.path, good.path])
        XCTAssertEqual(resolved, good.path)
    }

    private func createFakeAppBundle(named name: String = "Tailscale.app") throws -> (exe: URL, infoPlist: URL, codeResources: URL) {
        let contents = tempDir.appendingPathComponent("\(name)/Contents", isDirectory: true)
        let macOS = contents.appendingPathComponent("MacOS", isDirectory: true)
        let codeSig = contents.appendingPathComponent("_CodeSignature", isDirectory: true)
        try FileManager.default.createDirectory(at: macOS, withIntermediateDirectories: true)
        try FileManager.default.createDirectory(at: codeSig, withIntermediateDirectories: true)

        let exe = macOS.appendingPathComponent("Tailscale")
        let infoPlist = contents.appendingPathComponent("Info.plist")
        let codeResources = codeSig.appendingPathComponent("CodeResources")

        try Data("#!/bin/sh\necho 1.106.4\n".utf8).write(to: exe)
        try FileManager.default.setAttributes([.posixPermissions: 0o755], ofItemAtPath: exe.path)
        try Data("<plist/>".utf8).write(to: infoPlist)
        try Data("<plist/>".utf8).write(to: codeResources)
        return (exe, infoPlist, codeResources)
    }

    func testTrustedExecutableCachesSignatureAndInvalidatesOnChangeOrDowngrade() throws {
        let bundle = try createFakeAppBundle()
        var validations = 0
        var shouldAccept = true
        let check: () -> Bool = {
            TSAccess.isTrustedExecutable(
                at: bundle.exe.path,
                requiresAppSignature: { _ in true },
                signatureValidator: { _ in
                    validations += 1
                    return shouldAccept
                }
            )
        }

        // First call validates; subsequent calls hit cache.
        XCTAssertTrue(check())
        XCTAssertTrue(check())
        XCTAssertTrue(check())
        XCTAssertEqual(validations, 1)

        // Modifying Info.plist invalidates cached signature.
        try Data("<plist><dict/></plist>".utf8).write(to: bundle.infoPlist)
        XCTAssertTrue(check())
        XCTAssertEqual(validations, 2)

        // Modifying _CodeSignature/CodeResources invalidates cached signature.
        try Data("<plist><dict/></plist>".utf8).write(to: bundle.codeResources)
        XCTAssertTrue(check())
        XCTAssertEqual(validations, 3)

        // Atomic replacement of executable invalidates cached signature and respects rejection.
        let replacement = bundle.exe.deletingLastPathComponent().appendingPathComponent("Tailscale.new")
        try Data("#!/bin/sh\necho 2.0.0\n".utf8).write(to: replacement)
        try FileManager.default.setAttributes([.posixPermissions: 0o755], ofItemAtPath: replacement.path)
        _ = try FileManager.default.replaceItemAt(bundle.exe, withItemAt: replacement)
        shouldAccept = false
        XCTAssertFalse(check())
        XCTAssertEqual(validations, 4)

        // Negative result is never cached.
        XCTAssertFalse(check())
        XCTAssertEqual(validations, 5)

        // Re-accept and verify cache repopulates.
        shouldAccept = true
        XCTAssertTrue(check())
        XCTAssertTrue(check())
        XCTAssertEqual(validations, 6)

        // Permission downgrade fails immediately without trusting cache.
        try FileManager.default.setAttributes([.posixPermissions: 0o775], ofItemAtPath: bundle.exe.path)
        XCTAssertFalse(check())
        XCTAssertEqual(validations, 6)

        // Restoring permissions changes ctime/mode -> revalidates.
        try FileManager.default.setAttributes([.posixPermissions: 0o755], ofItemAtPath: bundle.exe.path)
        XCTAssertTrue(check())
        XCTAssertEqual(validations, 7)

        // Explicit invalidation forces revalidation.
        TSAccess.invalidateCachedExecutable(bundle.exe.path)
        XCTAssertTrue(check())
        XCTAssertEqual(validations, 8)
    }

    func testTrustedExecutableInvalidatesOnSymlinkSwap() throws {
        let bundleA = try createFakeAppBundle(named: "TailscaleA.app")
        let bundleB = try createFakeAppBundle(named: "TailscaleB.app")
        let link = tempDir.appendingPathComponent("tailscale-link")
        try FileManager.default.createSymbolicLink(at: link, withDestinationURL: bundleA.exe)

        var validatedPaths: [String] = []
        let check: () -> Bool = {
            TSAccess.isTrustedExecutable(
                at: link.path,
                requiresAppSignature: { _ in true },
                signatureValidator: { resolved in
                    validatedPaths.append(resolved)
                    return true
                }
            )
        }

        XCTAssertTrue(check())
        XCTAssertTrue(check())
        XCTAssertEqual(validatedPaths.count, 1)

        try FileManager.default.removeItem(at: link)
        try FileManager.default.createSymbolicLink(at: link, withDestinationURL: bundleB.exe)

        XCTAssertTrue(check())
        XCTAssertEqual(validatedPaths.count, 2)
        XCTAssertNotEqual(validatedPaths[0], validatedPaths[1])
    }

    func testRealSignatureValidatorRejectsUnsignedBinary() throws {
        let bundle = try createFakeAppBundle(named: "UnsignedTailscale.app")
        XCTAssertFalse(
            TSAccess.isTrustedExecutable(
                at: bundle.exe.path,
                requiresAppSignature: { _ in true }
            )
        )
    }

    func testMetadataSymlinksAndPermissionDowngradesBypassSignatureCache() throws {
        let bundle = try createFakeAppBundle(named: "MetaChecks.app")
        var validations = 0
        let check: () -> Bool = {
            TSAccess.isTrustedExecutable(
                at: bundle.exe.path,
                requiresAppSignature: { _ in true },
                signatureValidator: { _ in
                    validations += 1
                    return true
                }
            )
        }

        // Prime cache with trusted regular metadata files.
        XCTAssertTrue(check())
        XCTAssertTrue(check())
        XCTAssertEqual(validations, 1)

        // Making Info.plist group-writable bypasses cache and does not cache.
        try FileManager.default.setAttributes([.posixPermissions: 0o664], ofItemAtPath: bundle.infoPlist.path)
        XCTAssertTrue(check())
        XCTAssertTrue(check())
        XCTAssertEqual(validations, 3)
        try FileManager.default.setAttributes([.posixPermissions: 0o644], ofItemAtPath: bundle.infoPlist.path)
        XCTAssertTrue(check())
        XCTAssertTrue(check())
        XCTAssertEqual(validations, 4)

        // Replacing Info.plist with a symlink bypasses cache so target changes cannot stay cached.
        let externalPlist = tempDir.appendingPathComponent("external-Info.plist")
        try Data("<plist/>".utf8).write(to: externalPlist)
        try FileManager.default.removeItem(at: bundle.infoPlist)
        try FileManager.default.createSymbolicLink(at: bundle.infoPlist, withDestinationURL: externalPlist)
        XCTAssertTrue(check())
        XCTAssertTrue(check())
        XCTAssertEqual(validations, 6)

        // Restore regular Info.plist and prime cache again.
        try FileManager.default.removeItem(at: bundle.infoPlist)
        try Data("<plist/>".utf8).write(to: bundle.infoPlist)
        XCTAssertTrue(check())
        XCTAssertTrue(check())
        XCTAssertEqual(validations, 7)

        // Replacing _CodeSignature directory with a symlink bypasses cache.
        let codeSigDir = bundle.codeResources.deletingLastPathComponent()
        let externalSigDir = tempDir.appendingPathComponent("external-CodeSig", isDirectory: true)
        try FileManager.default.createDirectory(at: externalSigDir, withIntermediateDirectories: true)
        try Data("<plist/>".utf8).write(to: externalSigDir.appendingPathComponent("CodeResources"))
        try FileManager.default.removeItem(at: codeSigDir)
        try FileManager.default.createSymbolicLink(at: codeSigDir, withDestinationURL: externalSigDir)
        XCTAssertTrue(check())
        XCTAssertTrue(check())
        XCTAssertEqual(validations, 9)
    }

    func testInvalidationDuringInFlightValidationPreventsStaleCachePublish() throws {
        let bundle = try createFakeAppBundle(named: "InFlight.app")
        let enteredValidator = DispatchSemaphore(value: 0)
        let releaseValidator = DispatchSemaphore(value: 0)
        let bgDone = DispatchSemaphore(value: 0)
        var bgResult = false

        DispatchQueue.global(qos: .userInitiated).async {
            bgResult = TSAccess.isTrustedExecutable(
                at: bundle.exe.path,
                requiresAppSignature: { _ in true },
                signatureValidator: { _ in
                    enteredValidator.signal()
                    releaseValidator.wait()
                    return true
                }
            )
            bgDone.signal()
        }

        XCTAssertEqual(enteredValidator.wait(timeout: .now() + 5), .success)
        // Invalidate while validation is paused outside the lock.
        TSAccess.invalidateCachedExecutable(bundle.exe.path)
        releaseValidator.signal()
        XCTAssertEqual(bgDone.wait(timeout: .now() + 5), .success)
        XCTAssertTrue(bgResult)

        // Because invalidation happened mid-validation, the result must not have been cached.
        var followUpValidations = 0
        XCTAssertTrue(
            TSAccess.isTrustedExecutable(
                at: bundle.exe.path,
                requiresAppSignature: { _ in true },
                signatureValidator: { _ in
                    followUpValidations += 1
                    return true
                }
            )
        )
        XCTAssertEqual(followUpValidations, 1)
    }
}
