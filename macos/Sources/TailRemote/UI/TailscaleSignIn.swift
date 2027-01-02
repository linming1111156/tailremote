import AppKit

extension AppDelegate {
    @objc func connectAgain() {
        guard !signingInToTailscale else { return }
        signingInToTailscale = true
        Task { [self] in
            await signInToTailscale()
            signingInToTailscale = false
            await connectTailnet()
        }
    }

    private func signInToTailscale() async {
        var opened = false
        do {
            let cli = try await Task.detached { try TSAccess.cachedExecutable() }.value
            let process = Process()
            process.executableURL = URL(fileURLWithPath: cli)
            process.arguments = ["up", "--timeout=2m"]
            process.standardInput = FileHandle.nullDevice
            var env = ProcessInfo.processInfo.environment
            env["TERM"] = "dumb"
            process.environment = env
            let output = Pipe()
            process.standardOutput = output
            process.standardError = output
            try process.run()
            for try await line in output.fileHandleForReading.bytes.lines {
                if !opened, let start = line.range(of: "https://")?.lowerBound,
                   let url = URL(string: String(line[start...].prefix { !$0.isWhitespace })) {
                    opened = NSWorkspace.shared.open(url)
                }
            }
            await Task.detached { process.waitUntilExit() }.value
            if process.terminationStatus == 0 { return }
        } catch {
            NSLog("Tailscale sign-in: %@", error.localizedDescription)
        }
        guard !opened else { return }
        for path in ["/Applications/Tailscale.app", "/Applications/Tailscale.localized/Tailscale.app"] {
            if FileManager.default.fileExists(atPath: path) {
                _ = try? await NSWorkspace.shared.openApplication(at: URL(fileURLWithPath: path), configuration: .init())
                return
            }
        }
    }
}
