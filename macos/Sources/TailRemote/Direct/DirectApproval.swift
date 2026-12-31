import AppKit

extension PairPrompt {
    static let system = PairPrompt(available: {
        var count: UInt32 = 0
        guard !CommandLine.arguments.contains("--headless"),
              CGGetActiveDisplayList(0, nil, &count) == .success, count > 0,
              NSRunningApplication.current.activationPolicy != .prohibited,
              let session = CGSessionCopyCurrentDictionary() as? [String: Any],
              session[kCGSessionOnConsoleKey] as? Bool == true,
              session[kCGSessionLoginDoneKey] as? Bool == true,
              session["CGSSessionScreenIsLocked"] as? Bool != true else { return false }
        return true
    }, show: { peer in
        let approval = DirectApproval()
        return await approval.present(peer)
    })
}

@MainActor
private final class DirectApproval: NSObject {
    private let alert = NSAlert()
    private var reply: CheckedContinuation<PairChoice, Never>?

    func present(_ peer: PairPeer) async -> PairChoice {
        guard PairPrompt.system.available(), NSApp != nil, !NSScreen.screens.isEmpty else { return .unavailable }
        alert.icon = NSApp.applicationIconImage
        alert.messageText = AppLanguage.t("pair.title", ["name": peer.name])
        alert.informativeText = AppLanguage.t("pair.body", ["ip": peer.ip])
        let onceButton = alert.addButton(withTitle: AppLanguage.t("pair.once"))
        onceButton.keyEquivalent = "\r"
        alert.addButton(withTitle: AppLanguage.t("pair.trust"))
        let denyButton = alert.addButton(withTitle: AppLanguage.t("pair.deny"))
        denyButton.hasDestructiveAction = true
        denyButton.keyEquivalent = "\u{1b}"
        for button in alert.buttons {
            button.target = self
            button.action = #selector(selectChoice(_:))
        }
        alert.layout()
        let window = alert.window
        window.defaultButtonCell = onceButton.cell as? NSButtonCell
        window.level = .floating
        window.center()
        NSApp.activate(ignoringOtherApps: true)
        window.makeKeyAndOrderFront(nil)
        defer { window.orderOut(nil) }
        let deadline = ContinuousClock.now + .seconds(60)
        let monitor = Task {
            while !Task.isCancelled, window.isVisible, ContinuousClock.now < deadline, PairPrompt.system.available() {
                try? await Task.sleep(for: .milliseconds(500))
            }
            finish(.unavailable)
        }
        defer { monitor.cancel() }
        return await withTaskCancellationHandler {
            await withCheckedContinuation { reply = $0 }
        } onCancel: {
            monitor.cancel()
        }
    }

    private func finish(_ choice: PairChoice) {
        reply?.resume(returning: choice)
        reply = nil
    }

    @objc private func selectChoice(_ sender: NSButton) {
        guard let index = alert.buttons.firstIndex(of: sender) else { return }
        finish(PairPrompt.system.available() ? [PairChoice.once, .persistent, .deny][index] : .unavailable)
    }
}

extension AppDelegate {
    func addTrustedDevices(to menu: NSMenu, server: HostHTTPServer) {
        let devices = DirectCredentials(settings: SettingsStore.defaultURL).devices
        guard !devices.isEmpty else { return }
        let submenu = NSMenu()
        for device in devices {
            guard let id = device["id"], let name = device["name"], let platform = device["platform"] else { continue }
            let item = submenu.addItem(withTitle: "\(name) (\(platform))", action: #selector(revokeTrust(_:)), keyEquivalent: "")
            item.target = self
            item.representedObject = (server, id)
            item.toolTip = device["createdAt"]
        }
        menu.addItem(withTitle: AppLanguage.t("pair.revoke"), action: nil, keyEquivalent: "").submenu = submenu
    }

    @objc private func revokeTrust(_ sender: NSMenuItem) {
        guard let (server, id) = sender.representedObject as? (HostHTTPServer, String) else { return }
        Task {
            do { try await server.revoke(id) }
            catch {
                let alert = NSAlert()
                alert.alertStyle = .warning
                alert.icon = NSApp.applicationIconImage
                alert.messageText = AppLanguage.t("pair.revokeFailed")
                alert.addButton(withTitle: AppLanguage.t("update.ok"))
                NonModalAlert.present(alert, tag: "revoke-trust-error")
            }
        }
    }
}
