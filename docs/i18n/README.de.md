<div align="center">

<br />

<img src="../assets/logo.png" width="88" height="88" alt="TailRemote" />

# TailRemote

**Der schnellste Remote-Desktop. Nativer 0,5-MB-Host (macOS · Windows · Linux) über Tailscale & LAN.**

**[Native Apps: iPad, Android, Desktop & Steam Deck (über Steam) · TestFlight beitreten →](https://tailremote.com/de/apps)**

**[Website](https://tailremote.com/de)** &nbsp;·&nbsp; **[Docs](https://tailremote.com/de/docs)** &nbsp;·&nbsp; **[#1 Benchmark](https://tailremote.com/blog/fastest-remote-desktop-benchmark)** &nbsp;·&nbsp; **[Mac-Benchmark](https://tailremote.com/blog/best-remote-desktop-for-mac-benchmark)** &nbsp;·&nbsp; **[Unterstützen](https://buymeacoffee.com/lewisorton)**

<sub>
<a href="../../README.md">English</a> ·
<a href="README.zh-CN.md">简体中文</a> ·
<a href="README.zh-TW.md">繁體中文</a> ·
<a href="README.ja.md">日本語</a> ·
<a href="README.ko.md">한국어</a> ·
<b>Deutsch</b> ·
<a href="README.fr.md">Français</a> ·
<a href="README.es.md">Español</a> ·
<a href="README.pt.md">Português</a>
</sub>

<br /><br />

<picture>
  <source media="(prefers-color-scheme: dark)" srcset="../assets/hero-dark.svg" />
  <source media="(prefers-color-scheme: light)" srcset="../assets/hero-light.svg" />
  <img src="../assets/hero-dark.svg" width="900" alt="TailRemote: nativer Host unter 0,5 MB für macOS, Windows und Linux (Wayland), streamt 120fps Hardware-HEVC per P2P WebRTC in jeden Browser" />
</picture>

</div>

<br />

> Jeder moderne Browser dekodiert bereits Hardware-HEVC über WebRTC. Deine Geräte teilen sich bereits einen verschlüsselten WireGuard-Tunnel. Dennoch verlangen Remote-Desktop-Tools immer noch 100 MB große Electron-Clients, Cloud-Konten und Drittanbieter-Relays.
>
> **TailRemote ist der fehlende native 0,5-MB-Host.** Installiere ihn auf macOS, Windows oder Linux (Wayland), öffne einen Link oder scanne den QR-Code auf einem Computer, iPad oder Smartphone, und dein Bildschirm ist sofort da - mit bis zu 120fps, Peer-to-Peer.

<br />

## Schnellstart

Lass es von deinem KI-Agenten installieren:

```text
Lies https://tailremote.com/SKILL.md und installiere TailRemote auf diesem Rechner
```

Oder auf dem traditionellen Weg:

| Plattform | Voraussetzungen | Direkter Download |
| :--- | :--- | :--- |
| **macOS** | macOS 13.0+ (Apple Silicon) | [TailRemote-arm64.dmg](https://github.com/LewisOrton/tailremote/releases/latest/download/TailRemote-arm64.dmg) (0,59 MB) · [R2-Mirror](https://dl.tailremote.com/releases/latest/TailRemote-arm64.dmg) |
| **Windows** | Windows 10 / 11 (x64) | [TailRemote-windows-x64-setup.exe](https://github.com/LewisOrton/tailremote/releases/latest/download/TailRemote-windows-x64-setup.exe) (0,56 MB) · [Portable .zip](https://github.com/LewisOrton/tailremote/releases/latest/download/TailRemote-windows-x64.zip) · [R2-Mirror](https://dl.tailremote.com/releases/latest/TailRemote-windows-x64-setup.exe) |
| **Linux** | Wayland · Arch (x86_64) · Ubuntu / Debian (amd64 / arm64) | [Arch `.pkg.tar.zst` & Ubuntu/Debian `.deb`](https://github.com/LewisOrton/tailremote/releases/latest) (~0,36 MB) · [Support-Matrix](../../linux/README.md) |

1. **Host installieren** - unter macOS **TailRemote.app** in `/Applications` ziehen und **Bildschirmaufnahme** sowie **Bedienungshilfen** erlauben; unter Windows das Installationsprogramm ausführen (siehe [windows/README.md](../../windows/README.md)); unter Linux (Wayland) das `.pkg.tar.zst`- oder `.deb`-Paket installieren und `tailremote-host.service` aktivieren (vollständige Support-Matrix in [linux/README.md](../../linux/README.md)).
2. **HTTPS-Zertifikate** („HTTPS Certificates“) in deiner [Tailscale Admin Console](https://login.tailscale.com/admin/dns) aktivieren - oder TailRemote in den **LAN / VPN**-Modus für lokale Netze, Headscale, NetBird, ZeroTier oder eigenes WireGuard schalten.
3. **Verbinden:** Öffne `https://<your-machine>.ts.net:7443` im Browser oder scanne den QR-Code in TailRemote - ohne TailRemote-Viewer-App (im Tailscale-Modus muss das Gerät im Tailnet sein; im LAN-/VPN-Modus direkt öffnen).

> **Restriktive Tailscale-Grants / Firewalls:** Die Web-UI nutzt `tcp:7443`, während WebRTC-Medien dynamisches Peer-to-Peer-UDP (`udp:*`) verwenden. Erlaube beides vom Viewer zum Host, damit ICE nicht bei `checking` hängen bleibt.

<br />

## Vergleich

<div align="center">
<picture>
  <source media="(prefers-color-scheme: dark)" srcset="../assets/compare-dark.svg" />
  <source media="(prefers-color-scheme: light)" srcset="../assets/compare-light.svg" />
  <img src="../assets/compare-dark.svg" width="800" alt="Funktionsvergleich von TailRemote mit TeamViewer, RustDesk, Parsec und Moonlight + Sunshine" />
</picture>
</div>

<details>
<summary>Vollständige Vergleichstabelle anzeigen</summary>

| | **TailRemote** | TeamViewer | RustDesk | Parsec | Moonlight + Sunshine |
| :--- | :---: | :---: | :---: | :---: | :---: |
| **Browser-Viewer (keine Viewer-App)** | **Jeder Browser** | Kostenpflichtig / Konto | Pro / Vorschau | Chromium (Windows-Hosts) | Nein |
| **Host-Größe** | **~0.5 MB** (macOS / Win / Linux) | 65–200 MB | 26–89 MB | 50–120 MB installiert (3–5 MB Downloader) | 10–43 MB (Sunshine) |
| **Kein Konto / keine Paywall** | **Ja** (AGPL-3.0, P2P) | Kostenpflichtig / Popups | **Ja** (Self-Host) | Konto / Warp kostenpflichtig | **Ja** |
| **120fps Hardware-HEVC** | **Ja** | Nein (max. 60fps) | **Ja** | **Ja** | **Ja** |
| **Virtueller Bildschirm + Anpassung** | **Ja** (macOS / Win / Linux) | Kostenpflichtig / begrenzt | Nur Windows | Windows (Extras kostenpflichtig) | Externes VDD |
| **Fernentsperrung (Sperre / UAC)** | **Ja** | **Ja** | **Ja** | **Ja** | **Ja** |
| **Agent-freundlich** | **Ja** (CLI + `SKILL.md`) | Nein | Nein | Nein | Nein |
| **Linux-Host** | **Ja** (Wayland · [Matrix](../../linux/README.md)) | **Ja** | **Ja** | Nur Client | **Ja** |
| **HDR10-Streaming** | **Ja** (Windows) | Nein | Nein | Nein | **Ja** |
| **Spontaner Support (ohne VPN)** | Nein | **Ja** | **Ja** | Konto | Nein |
| **4:4:4-Chroma** | Nein (4:2:0) | Nein | **Ja** | Kostenpflichtig (Warp) | **Ja** |
| **Gamepad** | Nein | Nein | Nein | **Ja** | **Ja** |

</details>

<br />

## Unter der Haube

<div align="center">
<picture>
  <source media="(prefers-color-scheme: dark)" srcset="../assets/architecture-dark.svg" />
  <source media="(prefers-color-scheme: light)" srcset="../assets/architecture-light.svg" />
  <img src="../assets/architecture-dark.svg" width="900" alt="TailRemote-Architektur von den nativen Hosts bis zu den Web- und nativen Clients" />
</picture>
</div>

<br />

<details>
<summary>TailRemote-Architektur als Text anzeigen</summary>

| Nativer Host | Sprache, Oberfläche, Aufnahme, Codecs, Anzeigen und Netzwerk |
| --- | --- |
| macOS | Swift · AppKit · ScreenCaptureKit · VideoToolbox · AudioToolbox · CGVirtualDisplay · `Network.framework` |
| Windows | C++ · Win32/Direct2D · DXGI/WGC · WMF/NVENC/AMF/QSV · WASAPI · `TailOpus` · Signierter VDD · Winsock2 |
| Linux | C11 · Wayland Hub + SNI-Systemtray · Wayland/PipeWire/Portal · VA-API/NVENC · `TailOpus` · POSIX sockets |

**Medienpipeline mit geschlossenem Regelkreis**

Rohbilder → `TailVision` ↔ Hardware-Encoder (HEVC / H.264 / Main10 HDR) ↔ `TailRTC`

- **`TailVision`** erkennt Bildänderungen und passt die Qualität laufend an Bandbreite und GPU-Last an, indem es aus der codierten Größe und dem visuellen Fehler jedes Frames lernt.
- **[`TailRTC`](../../tailrtc/README.md)** ist ein WebRTC-Stack in reinem C11 mit ICE/STUN, DTLS 1.2, SRTP, TWCC/GCC-Staukontrolle, binären SCTP-Datenkanälen (`0x01..0x16`) und Audio RED.
- **`TailHTTP`** liefert die integrierte Weboberfläche und Signalisierung ohne externe Abhängigkeiten über HTTP/1.1 aus. Im Direktmodus erkennt es am ersten Byte auf Port `7444`, ob TLS oder HTTP gesprochen wird, autorisiert Clients per Ein-Tipp-Freigabe am Host oder mit einem 6-stelligen Zugangscode, nutzt zufällige Sitzungs-Cookies und erlaubt das sofortige Widerrufen vertrauenswürdiger Geräte.
- **P2P ohne Relay** überträgt Medien direkt per UDP. Über Tailscale laufen Sitzungen durch WireGuard und wechseln für Medien automatisch auf den direkten LAN-Pfad, sobald dieser verfügbar ist; der Direktmodus nutzt LAN oder VPN.
- **Integrierte Weboberfläche** funktioniert ohne Installation und ohne Zertifikatswarnungen im Browser, mit WebRTC-Hardwaredecodierung, 120-fps-Lokalcursor, Touchgesten und Drag-and-Drop-Dateiübertragung.
- **Native Clients mit TLS-Pinning** für iOS/iPadOS, Android, Desktop und Steam Deck.

</details>

<br />

- **Eigene C11-WebRTC-Engine (`TailRTC`) & `TailVision`-Bildqualitätsengine** - Ersetzt Googles mehrere MB großes `libwebrtc` durch einen winzigen C11-Stack ([`tailrtc/`](../../tailrtc/README.md)) mit Hardware-HEVC/H.264-Video (`VideoToolbox`, NVENC, AMF, QuickSync, VA-API), Opus-Audio (Apple `AudioToolbox` auf macOS, integriertes `TailOpus` auf Windows & Linux), Überlastkontrolle und Datenkanälen und schrumpft die signierte macOS `.dmg` auf **`0,57 MB`**. Oberhalb des GPU-Encoders regelt `TailVision` die Bildqualität in einem geschlossenen C11-Regelkreis, damit Text scharf und Scrollen flüssig bleibt, selbst bei knapper Bandbreite und instabilen Verbindungen. [So funktioniert TailVision](https://lewiso.com/writing/tailvision-for-human-eyes)
- **Native Hosts ohne Frameworks** - Direkt gegen native OS-APIs geschrieben: reines AppKit und `Network.framework` auf macOS, reines Win32/Direct2D und Winsock2 auf Windows (`0,56 MB` Installer) sowie ein reiner C11-Wayland-Hub mit SNI-Systemtray, PipeWire-Audio, Wayland-/Portal-Capture & -Eingabe, Portal-Zwischenablage, automatischem Display-Aufwecken mit Ruhezustandssperre und Wake-on-LAN unter Linux ([linux/README.md](../../linux/README.md)). Kein Electron, kein Qt, kein WebView, kein FFmpeg und keine gebündelten Runtime-DLLs.
- **Ein-Tipp-Freigabe im Direktnetzwerk & Port `7444` für TLS/HTTP** - `TailHTTP` bedient TLS und HTTP gemeinsam auf Port `7444` ohne externe Abhängigkeiten und kombiniert nahtlose Ein-Tipp-Bestätigung am Host parallel mit einem 6-stelligen Code, zufälligen Sitzungs-Cookies und sofortigem Geräte-Widerruf. Browser verbinden sich ohne Zertifikatswarnungen, native Clients nutzen TLS-Pinning, und Tailnet-Sitzungen wechseln im lokalen Netzwerk automatisch auf den direkten LAN-Medienpfad.
- **Für Desktop und Touch gebaut** - Öffnet auf macOS und Windows als rahmenloses Desktop-Fenster bzw. unter Linux als nativer Wayland-Hub, mit verschiebbarer oberer Leiste und lokalem 120-fps-Cursor; auf Smartphones und Tablets kommen schwebende Touch-Steuerung mit Langdruck-Rechtsklick und einhändigem Halten-und-Ziehen, OS-abhängige Modifikatortasten (`⌘ ⌃ ⌥ ⇧` / `Ctrl Win Alt`), die Stream-Modi **`Maxxing`** / **`Datensparmodus`** sowie Drag-and-Drop-Dateiübertragung (**Downloads**, **Desktop**, **Zwischenablage**) hinzu.
- **Virtuelle Bildschirme & Fernentsperrung** - Erstellt native HiDPI-Bildschirme auf Headless-Macs, installiert per 1 Klick einen signierten virtuellen Bildschirmtreiber (VDD) unter Windows, unterstützt native virtuelle Bildschirme unter Linux (Hyprland, Sway, GNOME und KDE Plasma 6) und bringt einen optionalen lokalen Hintergrunddienst mit, um Sperrbildschirm (Ctrl+Alt+Del), UAC-Abfragen und Programme mit Administratorrechten wie den Task-Manager aus der Ferne zu steuern.
- **Für reale Grenzfälle gebaut** - Bidirektionale Zwischenablage und Streaming-Drag-and-Drop-Dateiübertragung direkt per P2P ohne Cloud-Relay, präzise Koordinatenabbildung bei gemischtem DPI und Multi-Monitor-Setups, vollständige CJK-IME- und plattformübergreifende Tastenbelegung, automatischer Software-H.264-Fallback auf älteren oder GPU-losen Hosts sowie TWCC-Staukontrolle mit automatischer Wiederverbindung bei verlustbehaftetem WLAN oder Mobilfunk.

<br />

## CLI & KI-Agenten

macOS, Windows und Linux liefern eine `tailremote`-CLI mit klarer Klartext-Ausgabe für Menschen und KI-Agenten mit (Details in [SKILL.md](../../SKILL.md)):

```sh
tailremote start                                           # Host lautlos starten & URL ausgeben (Linux: tailremote up)
tailremote status                                          # URL, Displays, Berechtigungen, Sitzungen & Peers
tailremote wake <peer|mac>                                 # Schlafenden Peer per LAN oder Tailnet-Relay wecken (macOS / Windows)
tailremote display add --width 1920 --height 1080 --hidpi  # 2x HiDPI virtuelles Display anlegen (macOS)
tailremote stop                                            # Host stoppen (Linux: systemctl --user stop tailremote-host.service)
```

<details>
<summary><b>Aus dem Quellcode bauen &amp; Entwicklung</b></summary>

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

Anleitungen für Apple-Notarisierung (`macos/release.sh`), Benchmarks und E2E-Tests findest du in **[docs/DEVELOPMENT.md](../DEVELOPMENT.md)**.

</details>

<br />

## Philosophie

TailRemote ist ein **meinungsstarkes Open-Source-Projekt** (ohne externe Code-Beiträge), das im Clean-Room-Ansatz gepflegt wird; externe Pull Requests sowie vorgeschlagene Code-Patches oder Implementierungen werden weder benötigt noch angenommen (externe PRs werden automatisch geschlossen). Wirklich hilfreich ist ein [Issue](https://github.com/LewisOrton/tailremote/issues) mit klaren Fehlerberichten samt Reproduktionsschritten, Testfällen, Diagnosedaten aus der Praxis (einschließlich `tailremote status`) oder Feature- und Design-Ideen.

<br />

## Unterstützen

Wenn TailRemote dir ein kostenpflichtiges Remote-Desktop-Abo erspart hat, unterstütze gerne die Weiterentwicklung:

[![Buy Me a Coffee](https://img.shields.io/badge/Buy%20Me%20a%20Coffee-Support%20TailRemote-FFDD00?style=for-the-badge&logo=buy-me-a-coffee&logoColor=000000)](https://buymeacoffee.com/lewisorton)

---

<div align="center">

<sub>
Lizenziert unter <a href="../../LICENSE">AGPL-3.0</a> · <a href="../../SECURITY.md">Sicherheit</a> · <a href="../../THIRD_PARTY_LICENSES.md">Drittanbieter-Lizenzen</a> · Keine Verbindung zu Tailscale Inc.<br />
Entwickelt von <a href="https://lewiso.com/about">Lewis Orton</a> · <a href="https://buymeacoffee.com/lewisorton">Unterstützen</a>
</sub>

</div>
