# Windows host

Install via the single-file `TailRemote-windows-x64-setup.exe` installer (or extract the portable `.zip` and run `TailRemote.exe` in the signed-in desktop session). Install Tailscale, connect it to the tailnet and enable HTTPS (or switch to LAN / VPN mode). The native Win32 panel uses the Windows system libraries. The tray menu opens the panel or quits the host. Use the HTTPS address shown in the panel on another tailnet device.

## Command-line build

Use PowerShell, CMake 3.24+, Visual Studio 2022 C++ Build Tools with the target architecture and a recent Windows 10/11 SDK. The IDE is optional. The build script verifies downloaded SDKs and headers and writes intermediate files under LocalAppData/TailRemoteBuild.

```powershell
.\windows\build.ps1 -Architecture x64
```

No MSYS2, MinGW, or FFmpeg toolchain is required - hardware encoding uses native Windows Media Foundation directly with zero third-party DLLs, and media transport uses the in-tree C TailRTC core.

The host advertises hardware H.265 (HEVC Main Level 5.2) alongside H.264 when a low-latency hardware HEVC encoder is verified at startup, and selects the requested or preferred codec at session startup. It samples encoders available on the capture adapter, tests other adapters when the local choices miss the frame deadline, and falls back to H.264 (with software Media Foundation as last resort) when hardware HEVC is unavailable. The browser can receive WASAPI loopback audio via TailOpus (in-tree RFC 6716 CELT encoder). Encoder availability depends on the GPU driver and installed media components. Windows N editions require the appropriate media components. Desktop Duplication provides the main capture path. The optional monitor/window capture fallback uses Windows Graphics Capture interop available from Windows 10 version 1903. In Display, choose a supported physical resolution or match the viewer's pixel dimensions. Windows keeps the current DPI scaling. Restore returns to the original mode, and closing the last viewer restores temporary changes after a three-second grace period. Virtual displays are supported via 1-click guided installation of the open-source Windows Virtual Display Driver (with Cloudflare R2 mirror and SHA-256 verification).

Remote session recording has two explicit switches: enable **Allow recording** in the Windows panel, then start and stop each task with the record button in the remote viewer toolbar. Each task writes one episode under `%ProgramData%\TailRemote\Recordings`, with the host-encoded Annex-B video in `video.annexb`, frame offsets and timestamps in `frames.jsonl`, keyboard/mouse events in `events.jsonl`, and an `episode.json` manifest. Timestamps share the host monotonic clock; the JSONL `segment` field groups records into 3-second windows. Turning off **Allow recording** stops any active recordings.

The manifest describes the initial video format. Each `frames.jsonl` entry also records the encoder's `width`, `height` and nominal `fps`, which may change during an episode. Use these fields and the keyframe flag when selecting decoding windows.

Video `t_ns` uses the capture clock mapped to the host steady clock, rather than the time the encoder finishes. The RTP timestamp is still 32 bits and wraps; use `t_ns` for ordering across long recordings.

To check an episode, run `python scripts/check-episode.py <episode-directory> --decode` from the repository root. The optional `--decode` step requires ffmpeg. The command reports index and timestamp errors, input transition warnings and recording diagnostics; it exits nonzero on errors.

`cursor-samples.jsonl` samples the Windows system cursor when a frame is submitted to the encoder. `t_ns` is the actual sample time, and `capture_t_ns` is the frame capture time when available, both relative to episode start. Join samples to `frames.jsonl` by `rtp_ts_90khz`; samples may exist for frames the encoder did not output, and the 32-bit timestamp wraps. `screen_x`/`screen_y` are desktop coordinates. For monitor capture, `x`/`y` are normalized when the cursor is inside the monitor bounds. Window capture does not provide normalized coordinates. A game-drawn cursor is part of the video and is not measured by the system cursor API.

`events.jsonl` still records keyboard and mouse messages received from the viewer, timestamped on the host after input dispatch. It does not measure when a game consumes a key. No global keyboard state is sampled.

## Tests

Pass `-UnitTests` (or `-Tests`) when building to compile the Windows CTest unit test suite, then run `ctest` from the build directory:

```powershell
.\windows\build.ps1 -Architecture x64 -UnitTests
ctest --test-dir "$env:LOCALAPPDATA\TailRemoteBuild\build-x64" -C Release --output-on-failure
```

Pass `-HttpTests` to build `tailremote-http-test.exe` for the raw TCP HTTP contract suite in `tests/windows/test_http_contract.py`.

To run the native Win32 panel UI smoke test in an interactive Windows session, run `tests/gui/windows_ui_smoke.ps1`.
