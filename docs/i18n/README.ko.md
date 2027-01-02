<div align="center">

<br />

<img src="../assets/logo.png" width="88" height="88" alt="TailRemote" />

# TailRemote

**가장 빠른 원격 데스크톱. Tailscale·LAN 기반 0.5 MB 네이티브 호스트 (macOS · Windows · Linux).**

**[네이티브 앱: iPad · Android · 데스크톱 & Steam Deck(Steam) · TestFlight 신청 →](https://tailremote.com/ko/apps)**

**[웹사이트](https://tailremote.com/ko)** &nbsp;·&nbsp; **[문서](https://tailremote.com/ko/docs)** &nbsp;·&nbsp; **[벤치마크 1위](https://tailremote.com/blog/fastest-remote-desktop-benchmark)** &nbsp;·&nbsp; **[Mac 벤치마크](https://tailremote.com/blog/best-remote-desktop-for-mac-benchmark)** &nbsp;·&nbsp; **[후원](https://buymeacoffee.com/lewisorton)**

<sub>
<a href="../../README.md">English</a> ·
<a href="README.zh-CN.md">简体中文</a> ·
<a href="README.zh-TW.md">繁體中文</a> ·
<a href="README.ja.md">日本語</a> ·
<b>한국어</b> ·
<a href="README.de.md">Deutsch</a> ·
<a href="README.fr.md">Français</a> ·
<a href="README.es.md">Español</a> ·
<a href="README.pt.md">Português</a>
</sub>

<br /><br />

<picture>
  <source media="(prefers-color-scheme: dark)" srcset="../assets/hero-dark.svg" />
  <source media="(prefers-color-scheme: light)" srcset="../assets/hero-light.svg" />
  <img src="../assets/hero-dark.svg" width="900" alt="TailRemote: 0.5 MB 미만 macOS·Windows·Linux (Wayland) 네이티브 호스트에서 최대 120fps 하드웨어 HEVC를 P2P WebRTC로 모든 브라우저에 스트리밍" />
</picture>

</div>

<br />

> 최신 브라우저는 이미 WebRTC 위에서 하드웨어 HEVC 디코딩을 지원하고, 기기 간에는 암호화된 WireGuard 터널이 있습니다. 그럼에도 원격 데스크톱 소프트웨어는 여전히 100 MB짜리 Electron 클라이언트, 클라우드 계정, 제3자 릴레이를 요구합니다.
>
> **TailRemote는 그 빈자리를 채우는 0.5 MB 네이티브 호스트입니다.** macOS, Windows 또는 Linux (Wayland)에 설치하고 PC, iPad, 스마트폰 브라우저에서 링크를 열거나 QR 코드를 스캔하면 최대 120fps P2P로 바로 연결됩니다.

<br />

## 빠른 시작

AI 에이전트에게 설치를 맡겨 보세요:

```text
https://tailremote.com/SKILL.md 를 읽고 이 컴퓨터에 TailRemote를 설치해 주세요
```

또는 기존 방식대로 직접 설치하려면:

| 플랫폼 | 요구 사항 | 직접 다운로드 |
| :--- | :--- | :--- |
| **macOS** | macOS 13.0+ (Apple Silicon) | [TailRemote-arm64.dmg](https://github.com/LewisOrton/tailremote/releases/latest/download/TailRemote-arm64.dmg) (0.58 MB) · [R2 미러](https://dl.tailremote.com/releases/latest/TailRemote-arm64.dmg) |
| **Windows** | Windows 10 / 11 (x64) | [TailRemote-windows-x64-setup.exe](https://github.com/LewisOrton/tailremote/releases/latest/download/TailRemote-windows-x64-setup.exe) (0.57 MB) · [포터블 .zip](https://github.com/LewisOrton/tailremote/releases/latest/download/TailRemote-windows-x64.zip) · [R2 미러](https://dl.tailremote.com/releases/latest/TailRemote-windows-x64-setup.exe) |
| **Linux** | Wayland · Arch (x86_64) · Ubuntu / Debian (amd64 / arm64) | [Arch `.pkg.tar.zst` & Ubuntu/Debian `.deb`](https://github.com/LewisOrton/tailremote/releases/latest) (~0.36 MB) · [지원 매트릭스](../../linux/README.md) |

1. **호스트 설치** - macOS는 **TailRemote.app**을 `/Applications`로 옮긴 뒤 **화면 기록** 및 **손쉬운 사용** 권한을 허용하고, Windows는 단일 설치 파일을 실행합니다([windows/README.md](../../windows/README.md) 참고). Linux (Wayland)에서는 `.pkg.tar.zst` 또는 `.deb` 패키지를 설치한 뒤 `tailremote-host.service`를 활성화합니다(전체 지원 매트릭스는 [linux/README.md](../../linux/README.md) 참고).
2. **HTTPS 인증서 활성화** - [Tailscale 관리 콘솔](https://login.tailscale.com/admin/dns)에서 HTTPS 인증서를 켜거나, 로컬 LAN·Headscale·NetBird·ZeroTier·자체 WireGuard 환경에서는 **LAN / VPN** 모드로 전환하세요.
3. **연결** - 아무 브라우저에서 `https://<your-machine>.ts.net:7443`을 열거나 TailRemote 창의 QR 코드를 스캔하세요. TailRemote 뷰어 앱은 필요 없습니다(Tailscale 모드에서는 기기가 tailnet에 연결되어 있어야 하며 LAN / VPN 모드에서는 바로 열 수 있습니다).

> **엄격한 Tailscale 권한 / 방화벽 환경:** 웹 UI는 `tcp:7443`을, WebRTC 미디어는 임시 P2P UDP(`udp:*`)를 사용합니다. ICE가 `checking`에서 멈추지 않도록 뷰어에서 호스트로의 두 통신을 모두 허용하세요.

<br />

## 비교

<div align="center">
<picture>
  <source media="(prefers-color-scheme: dark)" srcset="../assets/compare-dark.svg" />
  <source media="(prefers-color-scheme: light)" srcset="../assets/compare-light.svg" />
  <img src="../assets/compare-dark.svg" width="800" alt="TailRemote와 TeamViewer, RustDesk, Parsec, Moonlight + Sunshine의 기능 비교" />
</picture>
</div>

<details>
<summary>전체 텍스트 비교표 보기</summary>

| | **TailRemote** | TeamViewer | RustDesk | Parsec | Moonlight + Sunshine |
| :--- | :---: | :---: | :---: | :---: | :---: |
| **브라우저 뷰어（앱 설치 불필요）** | **모든 브라우저** | 유료 / 계정 | Pro / 미리 보기 | Chromium（Windows 호스트） | 미지원 |
| **호스트 크기** | **~0.5 MB** (macOS / Win / Linux) | 65–200 MB | 26–89 MB | 설치 후 50–120 MB（다운로더 3–5 MB） | 10–43 MB (Sunshine) |
| **계정 불필요 / 유료 제한 없음** | **지원** (AGPL-3.0, P2P) | 유료 / 팝업 | **지원** (자체 호스팅) | 계정 / Warp 유료 | **지원** |
| **120fps 하드웨어 HEVC** | **지원** | 미지원 (최대 60fps) | **지원** | **지원** | **지원** |
| **가상 디스플레이 + 해상도 맞춤** | **지원** (macOS / Win / Linux) | 유료 / 제한적 | Windows만 | Windows（추가 기능 유료） | 외부 VDD |
| **원격 잠금 해제（잠금 / UAC）** | **지원** | **지원** | **지원** | **지원** | **지원** |
| **에이전트 친화적** | **지원** (CLI + `SKILL.md`) | 미지원 | 미지원 | 미지원 | 미지원 |
| **Linux 호스트** | **지원** (Wayland · [지원 표](../../linux/README.md)) | **지원** | **지원** | 클라이언트만 | **지원** |
| **HDR10 스트리밍** | **지원** (Windows) | 미지원 | 미지원 | 미지원 | **지원** |
| **임시 원격 지원（VPN 불필요）** | 미지원 | **지원** | **지원** | 계정 | 미지원 |
| **4:4:4 크로마** | 미지원 (4:2:0) | 미지원 | **지원** | 유료（Warp） | **지원** |
| **게임패드** | 미지원 | 미지원 | 미지원 | **지원** | **지원** |

</details>

<br />

## 아키텍처 및 내부 구조

<div align="center">
<picture>
  <source media="(prefers-color-scheme: dark)" srcset="../assets/architecture-dark.svg" />
  <source media="(prefers-color-scheme: light)" srcset="../assets/architecture-light.svg" />
  <img src="../assets/architecture-dark.svg" width="900" alt="네이티브 호스트에서 웹 및 네이티브 클라이언트까지의 TailRemote 구조" />
</picture>
</div>

<br />

<details>
<summary>TailRemote 구조를 텍스트로 보기</summary>

| 네이티브 호스트 | 언어, UI, 캡처, 코덱, 디스플레이 및 네트워크 |
| --- | --- |
| macOS | Swift · AppKit · ScreenCaptureKit · VideoToolbox · AudioToolbox · CGVirtualDisplay · `Network.framework` |
| Windows | C++ · Win32/Direct2D · DXGI/WGC · WMF/NVENC/AMF/QSV · WASAPI · `TailOpus` · 서명된 VDD · Winsock2 |
| Linux | C11 · Wayland Hub + SNI 시스템 트레이 · Wayland/PipeWire/Portal · VA-API/NVENC · `TailOpus` · POSIX sockets |

**폐루프 미디어 파이프라인**

원본 프레임 → `TailVision` ↔ 하드웨어 인코더 (HEVC / H.264 / Main10 HDR) ↔ `TailRTC`

- **`TailVision`** 은 화면 움직임을 추적하며 각 프레임의 인코딩 크기와 시각적 오차에서 계속 학습해 가용 대역폭과 GPU 부하에 맞춰 화질을 최적화합니다.
- **[`TailRTC`](../../tailrtc/README.md)** 는 ICE/STUN, DTLS 1.2, SRTP, TWCC/GCC 혼잡 제어, 바이너리 SCTP DataChannel(`0x01..0x16`), Audio RED를 갖춘 순수 C11 WebRTC 스택입니다.
- **`TailHTTP`** 는 외부 의존성 없이 HTTP/1.1로 내장 웹 UI와 시그널링을 제공합니다. 직접 연결 모드에서는 포트 `7444`의 첫 바이트를 판별해 단일 포트에서 TLS와 HTTP를 함께 처리하며, 호스트의 원탭 승인 또는 6자리 접속 코드 인증, 무작위 세션 쿠키 발급, 신뢰 기기 즉시 취소를 지원합니다.
- **무중계 P2P** 는 UDP로 미디어를 직접 전송합니다. Tailscale에서는 WireGuard를 통해 연결되며 같은 로컬 네트워크에 있을 때 미디어 경로를 직접 LAN으로 자동 전환합니다. 직접 연결 모드는 LAN이나 VPN을 사용합니다.
- **내장 웹 UI** 는 별도 설치와 브라우저 인증서 경고 없이 동작하며 WebRTC 하드웨어 디코딩, 120 fps 로컬 커서, 터치 제스처, 파일 끌어다 놓기를 지원합니다.
- **TLS 피닝 네이티브 클라이언트** 는 iOS/iPadOS, Android, 데스크톱, Steam Deck을 지원합니다.

</details>

<br />

- **자체 순수 C11 WebRTC(`TailRTC`) 및 `TailVision` 화질 엔진** - 거대한 Google `libwebrtc`를 초경량 순수 C11 스택([`tailrtc/`](../../tailrtc/README.md))으로 대체해 하드웨어 HEVC/H.264(`VideoToolbox`, NVENC, AMF, QuickSync, VA-API), Opus 오디오(macOS는 Apple `AudioToolbox`, Windows·Linux는 내장 `TailOpus`), 혼잡 제어, 데이터 채널을 지원하며 서명된 macOS `.dmg`를 <strong><code>0.58 MB</code></strong>로 줄였습니다. GPU 인코더 위에서 동작하는 순수 C11 폐루프 화질 엔진 `TailVision`은 불안정한 네트워크에서도 더 적은 대역폭으로 글자를 선명하게, 스크롤을 부드럽게 유지합니다. [TailVision의 작동 원리](https://lewiso.com/writing/tailvision-for-human-eyes)
- **제로 프레임워크 네이티브 호스트** - OS 네이티브 API로 직접 구현했습니다. macOS는 순수 AppKit과 `Network.framework`, Windows는 순수 Win32/Direct2D와 Winsock2(`0.57 MB` 설치 파일), Linux는 순수 C11 Wayland Hub와 SNI 시스템 트레이, PipeWire 오디오, Wayland/Portal 캡처 및 입력, Desktop Portal 클립보드, 자동 디스플레이 깨우기 및 절전 방지, Wake-on-LAN을 지원합니다([linux/README.md](../../linux/README.md)). Electron, Qt, WebView, FFmpeg, 번들 런타임 DLL이 전혀 없습니다.
- **직접 연결 원탭 승인 및 단일 포트 `7444` TLS/HTTP** - `TailHTTP`는 외부 의존성 없이 포트 `7444` 하나에서 TLS와 HTTP를 모두 처리하며, 호스트에서 한 번 눌러 승인하는 방식과 6자리 접속 코드를 병행 제공하고 무작위 세션 쿠키와 즉시 기기 취소를 지원합니다. 브라우저는 인증서 경고 없이 접속하고, 네이티브 클라이언트는 TLS 피닝을 적용하며, Tailnet 세션은 같은 LAN에 있을 때 미디어를 직접 LAN 경로로 자동 업그레이드합니다.
- **데스크톱과 터치 모두에 최적화** - macOS·Windows에서는 프레임 없는 독립 앱 창으로, Linux에서는 네이티브 Wayland Hub UI로 열리며 드래그 가능한 상단 바와 120 fps 로컬 커서를 제공합니다. 모바일·태블릿에서는 길게 눌러 우클릭과 한 손 드래그를 지원하는 플로팅 터치 컨트롤, OS 맞춤 보조키(`⌘ ⌃ ⌥ ⇧` / `Ctrl Win Alt`), **`Maxxing`** / **`Data Saver`** 스트림 모드, 드래그 앤 드롭 파일 전송(**다운로드**, **바탕 화면**, **클립보드**)을 제공합니다.
- **가상 디스플레이 및 원격 잠금 해제** - 헤드리스 Mac에서 네이티브 HiDPI 가상 디스플레이를 생성하고, Windows에서는 서명된 가상 디스플레이 드라이버(VDD)를 원클릭으로 설치하며, Linux에서는 네이티브 가상 디스플레이(Hyprland, Sway, GNOME, KDE Plasma 6)를 지원합니다. 또한 선택형 로컬 백그라운드 헬퍼를 통해 잠금 화면(Ctrl+Alt+Del) 해제, UAC 프롬프트 응답, 작업 관리자 같은 관리자 권한 앱 제어를 원격으로 처리할 수 있습니다.
- **실전 엣지 케이스 대응** - 클라우드 중계 없는 P2P 양방향 클립보드 및 스트리밍 드래그 앤 드롭 파일 전송, 혼합 DPI·다중 모니터 정밀 좌표 매핑, 한·중·일 IME 및 크로스 OS 키맵/보조키 지원, 구형·GPU 없는 호스트용 자동 소프트웨어 H.264 폴백, 손실이 큰 Wi-Fi 및 셀룰러 환경에서의 TWCC 혼잡 제어와 자동 재연결을 지원합니다.

<br />

## CLI 및 AI 에이전트 자동화

macOS, Windows, Linux 모두 사람과 AI 에이전트가 바로 읽을 수 있는 일반 텍스트 출력의 `tailremote` CLI를 제공합니다(자세한 내용은 [SKILL.md](../../SKILL.md)):

```sh
tailremote start                                           # 호스트를 조용히 시작하고 URL 출력 (Linux: tailremote up)
tailremote status                                          # URL, 디스플레이, 권한, 세션 및 온라인 피어 조회
tailremote wake <peer|mac>                                 # LAN 또는 Tailnet 릴레이로 절전 중인 피어 깨우기 (macOS / Windows)
tailremote display add --width 1920 --height 1080 --hidpi  # 2x HiDPI 가상 디스플레이 생성 (macOS)
tailremote stop                                            # 호스트 중지 (Linux: systemctl --user stop tailremote-host.service)
```

<details>
<summary><b>소스에서 빌드 및 개발</b></summary>

<br />

```sh
# macOS (Swift 5.10+ / Xcode Command Line Tools + CMake)
./tailrtc/scripts/build_mbedtls_min.sh
./macos/install.sh
open ~/Applications/TailRemote.app

# Windows (CMake 3.24+ / Visual Studio 2022 Build Tools)
.\windows\build.ps1 -Architecture x64

# Linux (CMake + Ninja + Wayland + PipeWire + OpenSSL)
cmake -S linux -B linux/build -G Ninja -DCMAKE_BUILD_TYPE=Release
cmake --build linux/build
```

Apple 공증(`macos/release.sh`), 벤치마크, E2E 테스트 방법은 [**docs/DEVELOPMENT.md**](../DEVELOPMENT.md)를 참고하세요.

</details>

<br />

## 철학

TailRemote는 클린룸 방식으로 유지되는 **오픈소스 프로젝트**이지만 외부 코드 기여(Open Contribution)는 받지 않습니다. 외부 Pull Request나 코드 패치·구현 제안은 받지 않으며(외부 PR은 자동으로 닫힙니다), 재현 단계가 포함된 명확한 버그 리포트, 테스트 케이스, `tailremote status`를 포함한 실제 환경 진단 정보, 기능 및 설계 방향 제안을 [Issue](https://github.com/LewisOrton/tailremote/issues)로 남겨 주시면 큰 도움이 됩니다.

<br />

## 후원하기

TailRemote가 유료 원격 데스크톱 구독을 대체하거나 도움이 되었다면 앞으로의 개발을 응원해 주세요:

[![Buy Me a Coffee](https://img.shields.io/badge/Buy%20Me%20a%20Coffee-Support%20TailRemote-FFDD00?style=for-the-badge&logo=buy-me-a-coffee&logoColor=000000)](https://buymeacoffee.com/lewisorton)

---

<div align="center">

<sub>
<a href="../../LICENSE">AGPL-3.0</a> 라이선스 · <a href="../../SECURITY.md">보안</a> · <a href="../../THIRD_PARTY_LICENSES.md">서드파티 라이선스</a> · Tailscale Inc.와 제휴 관계가 아닙니다<br />
Built by <a href="https://lewiso.com/about">Lewis Orton</a> · <a href="https://buymeacoffee.com/lewisorton">후원하기</a>
</sub>

</div>
