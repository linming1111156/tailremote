<div align="center">

<br />

<img src="../assets/logo.png" width="88" height="88" alt="TailRemote" />

# TailRemote

**El escritorio remoto más rápido. Host nativo de 0,5 MB (macOS · Windows · Linux) por Tailscale y LAN.**

**[Apps nativas: iPad, Android, Escritorio y Steam Deck (vía Steam) · Unirse a TestFlight →](https://tailremote.com/es/apps)**

**[Sitio web](https://tailremote.com/es)** &nbsp;·&nbsp; **[Docs](https://tailremote.com/es/docs)** &nbsp;·&nbsp; **[N.º 1 Benchmark](https://tailremote.com/blog/fastest-remote-desktop-benchmark)** &nbsp;·&nbsp; **[Benchmark Mac](https://tailremote.com/blog/best-remote-desktop-for-mac-benchmark)** &nbsp;·&nbsp; **[Apoyar](https://buymeacoffee.com/lewisorton)**

<sub>
<a href="../../README.md">English</a> ·
<a href="README.zh-CN.md">简体中文</a> ·
<a href="README.zh-TW.md">繁體中文</a> ·
<a href="README.ja.md">日本語</a> ·
<a href="README.ko.md">한국어</a> ·
<a href="README.de.md">Deutsch</a> ·
<a href="README.fr.md">Français</a> ·
<b>Español</b> ·
<a href="README.pt.md">Português</a>
</sub>

<br /><br />

<picture>
  <source media="(prefers-color-scheme: dark)" srcset="../assets/hero-dark.svg" />
  <source media="(prefers-color-scheme: light)" srcset="../assets/hero-light.svg" />
  <img src="../assets/hero-dark.svg" width="900" alt="TailRemote: host nativo de menos de 0,5 MB para macOS, Windows y Linux (Wayland) transmitiendo HEVC por hardware a 120fps por WebRTC P2P a cualquier navegador" />
</picture>

</div>

<br />

> Todos los navegadores modernos ya decodifican HEVC por hardware sobre WebRTC. Tus dispositivos ya comparten un túnel cifrado de WireGuard. Sin embargo, el software de escritorio remoto sigue pidiendo clientes Electron de 100 MB, cuentas en la nube y servidores de retransmisión de terceros.
>
> **TailRemote es el host nativo de 0,5 MB que faltaba.** Instálalo en macOS, Windows o Linux (Wayland), abre un enlace o escanea un código QR en cualquier ordenador, iPad o móvil, y tendrás tu pantalla al instante - hasta 120fps, punto a punto.

<br />

## Inicio rápido

Pídele a tu agente que lo instale:

```text
Lee https://tailremote.com/SKILL.md e instala TailRemote en este equipo
```

O, si prefieres el método tradicional:

| Plataforma | Requisitos | Descarga directa |
| :--- | :--- | :--- |
| **macOS** | macOS 13.0+ (Apple Silicon) | [TailRemote-arm64.dmg](https://github.com/LewisOrton/tailremote/releases/latest/download/TailRemote-arm64.dmg) (0,58 MB) · [Réplica R2](https://dl.tailremote.com/releases/latest/TailRemote-arm64.dmg) |
| **Windows** | Windows 10 / 11 (x64) | [TailRemote-windows-x64-setup.exe](https://github.com/LewisOrton/tailremote/releases/latest/download/TailRemote-windows-x64-setup.exe) (0,57 MB) · [Portable .zip](https://github.com/LewisOrton/tailremote/releases/latest/download/TailRemote-windows-x64.zip) · [Réplica R2](https://dl.tailremote.com/releases/latest/TailRemote-windows-x64-setup.exe) |
| **Linux** | Wayland · Arch (x86_64) · Ubuntu / Debian (amd64 / arm64) | [Arch `.pkg.tar.zst` & Ubuntu/Debian `.deb`](https://github.com/LewisOrton/tailremote/releases/latest) (~0,36 MB) · [Matriz de soporte](../../linux/README.md) |

1. **Instala el host** en el equipo que quieres controlar - en macOS, arrastra **TailRemote.app** a `/Applications` y concede permisos de **Grabación de pantalla** y **Accesibilidad**; en Windows, ejecuta el instalador de archivo único (ver [windows/README.md](../../windows/README.md)); en Linux (Wayland), instala el paquete `.pkg.tar.zst` o `.deb` y activa `tailremote-host.service` (consulta [linux/README.md](../../linux/README.md) para ver la matriz de soporte completa).
2. **Activa HTTPS Certificates** en tu [Consola de Tailscale](https://login.tailscale.com/admin/dns) - o cambia TailRemote al modo **LAN / VPN** para redes locales, Headscale, NetBird, ZeroTier o WireGuard propio.
3. **Conéctate** abriendo `https://<your-machine>.ts.net:7443` en cualquier navegador o escaneando el código QR en TailRemote - sin instalar visor de TailRemote (en modo Tailscale, el dispositivo debe estar en tu tailnet; en modo LAN / VPN, abre el enlace directamente).

> **Grants de Tailscale / firewalls restrictivos:** la interfaz web usa `tcp:7443`, mientras que el flujo WebRTC usa UDP efímero punto a punto (`udp:*`). Permite ambos desde el visor hacia el host para que ICE no se quede en `checking`.

<br />

## Comparativa

<div align="center">
<picture>
  <source media="(prefers-color-scheme: dark)" srcset="../assets/compare-dark.svg" />
  <source media="(prefers-color-scheme: light)" srcset="../assets/compare-light.svg" />
  <img src="../assets/compare-dark.svg" width="800" alt="Comparación de funciones de TailRemote con TeamViewer, RustDesk, Parsec y Moonlight + Sunshine" />
</picture>
</div>

<details>
<summary>Ver la tabla comparativa completa</summary>

| | **TailRemote** | TeamViewer | RustDesk | Parsec | Moonlight + Sunshine |
| :--- | :---: | :---: | :---: | :---: | :---: |
| **Visor web (sin aplicación)** | **Cualquier navegador** | De pago / cuenta | Pro / vista previa | Chromium (hosts Windows) | No |
| **Tamaño del host** | **~0.5 MB** (macOS / Win / Linux) | 65–200 MB | 26–89 MB | 50–120 MB instalado (descargador de 3–5 MB) | 10–43 MB (Sunshine) |
| **Sin cuenta / sin barrera de pago** | **Sí** (AGPL-3.0, P2P) | De pago / ventanas emergentes | **Sí** (Alojamiento propio) | Cuenta / Warp de pago | **Sí** |
| **HEVC por hardware a 120fps** | **Sí** | No (60fps máx.) | **Sí** | **Sí** | **Sí** |
| **Pantalla virtual + ajuste** | **Sí** (macOS / Win / Linux) | De pago / limitado | Solo Windows | Windows (extras de pago) | VDD externo |
| **Desbloqueo remoto (bloqueo / UAC)** | **Sí** | **Sí** | **Sí** | **Sí** | **Sí** |
| **Compatible con agentes** | **Sí** (CLI + `SKILL.md`) | No | No | No | No |
| **Host Linux** | **Sí** (Wayland · [matriz](../../linux/README.md)) | **Sí** | **Sí** | Solo cliente | **Sí** |
| **Streaming HDR10** | **Sí** (Windows) | No | No | No | **Sí** |
| **Soporte puntual (sin VPN)** | No | **Sí** | **Sí** | Cuenta | No |
| **Croma 4:4:4** | No (4:2:0) | No | **Sí** | De pago (Warp) | **Sí** |
| **Mando** | No | No | No | **Sí** | **Sí** |

</details>

<br />

## Bajo el capó

<div align="center">
<picture>
  <source media="(prefers-color-scheme: dark)" srcset="../assets/architecture-dark.svg" />
  <source media="(prefers-color-scheme: light)" srcset="../assets/architecture-light.svg" />
  <img src="../assets/architecture-dark.svg" width="900" alt="Arquitectura de TailRemote desde los hosts nativos hasta los clientes web y nativos" />
</picture>
</div>

<br />

<details>
<summary>Ver la arquitectura de TailRemote en texto</summary>

| Host nativo | Lenguaje, interfaz, captura, códecs, pantallas y red |
| --- | --- |
| macOS | Swift · AppKit · ScreenCaptureKit · VideoToolbox · AudioToolbox · CGVirtualDisplay · `Network.framework` |
| Windows | C++ · Win32/Direct2D · DXGI/WGC · WMF/NVENC/AMF/QSV · WASAPI · `TailOpus` · VDD firmado · Winsock2 |
| Linux | C11 · Wayland Hub + bandeja del sistema SNI · Wayland/PipeWire/Portal · VA-API/NVENC · `TailOpus` · POSIX sockets |

**Canal multimedia en bucle cerrado**

Fotogramas sin procesar → `TailVision` ↔ Codificador por hardware (HEVC / H.264 / Main10 HDR) ↔ `TailRTC`

- **`TailVision`** analiza la actividad en pantalla y ajusta continuamente la calidad al ancho de banda disponible y a la carga de la GPU, aprendiendo del tamaño codificado y del error visual de cada fotograma.
- **[`TailRTC`](../../tailrtc/README.md)** es una pila WebRTC en C11 puro con ICE/STUN, DTLS 1.2, SRTP, control de congestión TWCC/GCC, DataChannels SCTP binarios (`0x01..0x16`) y Audio RED.
- **`TailHTTP`** sirve la interfaz web integrada y la señalización sobre HTTP/1.1 sin dependencias externas. En modo directo, inspecciona el primer byte en el puerto `7444` para atender TLS y HTTP en el mismo puerto, autoriza conexiones mediante aprobación en un toque en el host o un código de 6 caracteres, emite cookies de sesión aleatorias y permite revocar dispositivos de confianza en cualquier momento.
- **P2P sin relés** transporta el vídeo y el audio directamente por UDP. Con Tailscale, las sesiones pasan por WireGuard y cambian automáticamente el tráfico multimedia a la ruta LAN directa cuando está disponible; el modo directo funciona sobre tu LAN o VPN.
- **Interfaz web integrada** sin instalación ni avisos de certificado en el navegador, con decodificación WebRTC por hardware, cursor local a 120 fps, gestos táctiles y transferencia de archivos al arrastrar y soltar.
- **Clientes nativos con TLS fijado** para iOS/iPadOS, Android, escritorio y Steam Deck.

</details>

<br />

- **Motor WebRTC en C11 puro (`TailRTC`) y motor de calidad de imagen `TailVision`** - Sustituye el pesado `libwebrtc` de Google por una pila compacta en C11 puro ([`tailrtc/`](../../tailrtc/README.md)) con vídeo HEVC/H.264 por hardware (`VideoToolbox`, NVENC, AMF, QuickSync, VA-API), audio Opus (`AudioToolbox` de Apple en macOS, `TailOpus` integrado en Windows y Linux), control de congestión y canales de datos, reduciendo el `.dmg` firmado de macOS a **`0,58 MB`**. Por encima del codificador de GPU, `TailVision` regula la calidad en bucle cerrado en C11 puro para mantener el texto nítido y el desplazamiento fluido con menos ancho de banda, incluso en redes inestables. [Cómo funciona TailVision](https://lewiso.com/writing/tailvision-for-human-eyes)
- **Hosts nativos sin frameworks** - Escritos directamente sobre APIs nativas del sistema: AppKit puro y `Network.framework` en macOS, Win32/Direct2D puro y Winsock2 en Windows (instalador de `0,57 MB`), y en Linux un Wayland Hub en C11 puro con bandeja del sistema SNI, audio PipeWire, captura y entrada vía Wayland/Portal, portapapeles por Desktop Portal, activación automática de pantalla con bloqueo de suspensión y Wake-on-LAN ([linux/README.md](../../linux/README.md)). Sin Electron, Qt, WebView, FFmpeg ni DLLs externas.
- **Aprobación en un toque en red directa y TLS/HTTP en el puerto `7444`** - `TailHTTP` sirve TLS y HTTP en el mismo puerto `7444` sin dependencias externas, ofreciendo aprobación fluida con un toque en el host en paralelo con un código de 6 caracteres, cookies de sesión aleatorias y revocación instantánea de dispositivos. El navegador se conecta sin avisos de certificado, los clientes nativos fijan el certificado TLS y las sesiones en Tailnet cambian automáticamente a la LAN directa cuando ambos equipos comparten red local.
- **Diseñado para escritorio y táctil** - Se abre como ventana de escritorio sin bordes en macOS y Windows, o como Wayland Hub nativo en Linux, con barra superior arrastrable y cursor local a 120 fps; en móviles y tablets añade controles táctiles flotantes con pulsación larga para clic derecho y arrastre con una mano, modificadores adaptados al SO (`⌘ ⌃ ⌥ ⇧` / `Ctrl Win Alt`), modos de transmisión **`Maxxing`** / **`Ahorro de datos`** y transferencia de archivos por arrastrar y soltar (**Descargas**, **Escritorio**, **Portapapeles**).
- **Pantallas virtuales y desbloqueo remoto** - Crea pantallas virtuales HiDPI nativas en Macs sin monitor, instala en 1 clic un controlador de pantalla virtual (VDD) firmado en Windows, admite pantallas virtuales nativas en Linux (Hyprland, Sway, GNOME y KDE Plasma 6) e incluye un servicio local opcional en segundo plano para desbloquear la pantalla de bloqueo (Ctrl+Alt+Del), responder avisos UAC y controlar aplicaciones con privilegios como el Administrador de tareas.
- **Preparado para casos límite reales** - Portapapeles bidireccional y transferencia de archivos por arrastrar y soltar en streaming directo P2P sin servidores intermedios, mapeo preciso en entornos multimonitor con DPI mixto, soporte completo de IME CJK y atajos entre sistemas, respaldo automático por software H.264 en equipos antiguos o sin GPU, y control de congestión TWCC con reconexión automática en redes Wi-Fi o móviles con pérdida de paquetes.

<br />

## CLI y agentes de IA

macOS, Windows y Linux incluyen una CLI `tailremote` con salida en texto plano para personas y agentes de IA (ver [SKILL.md](../../SKILL.md)):

```sh
tailremote start                                           # Inicia el host en segundo plano y muestra la URL (Linux: tailremote up)
tailremote status                                          # URL, pantallas, permisos, sesiones y nodos en línea
tailremote wake <peer|mac>                                 # Despierta un equipo en suspensión por LAN o relay Tailnet (macOS / Windows)
tailremote display add --width 1920 --height 1080 --hidpi  # Crea una pantalla virtual 2x HiDPI (macOS)
tailremote stop                                            # Detiene el host (Linux: systemctl --user stop tailremote-host.service)
```

<details>
<summary><b>Compilar desde el código fuente y desarrollo</b></summary>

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

Consulta **[docs/DEVELOPMENT.md](../DEVELOPMENT.md)** para notarización de Apple (`macos/release.sh`), benchmarks y pruebas E2E.

</details>

<br />

## Filosofía

TailRemote es un proyecto **open-source con criterio propio** (no abierto a contribuciones externas) mantenido bajo un enfoque clean-room, por lo que no se necesitan ni se aceptan Pull Requests externos ni parches o propuestas de implementación de código (los PR externos se cierran automáticamente). Lo que realmente ayuda es abrir un [Issue](https://github.com/LewisOrton/tailremote/issues) con informes de errores claros y pasos para reproducirlos, casos de prueba, diagnósticos reales (incluido `tailremote status`) o sugerencias de funciones y diseño.

<br />

## Apoyar

Si TailRemote reemplazó una suscripción de escritorio remoto de pago o te ahorró problemas, puedes apoyar su desarrollo:

[![Buy Me a Coffee](https://img.shields.io/badge/Buy%20Me%20a%20Coffee-Support%20TailRemote-FFDD00?style=for-the-badge&logo=buy-me-a-coffee&logoColor=000000)](https://buymeacoffee.com/lewisorton)

---

<div align="center">

<sub>
Licenciado bajo <a href="../../LICENSE">AGPL-3.0</a> · <a href="../../SECURITY.md">Seguridad</a> · <a href="../../THIRD_PARTY_LICENSES.md">Licencias de terceros</a> · No afiliado a Tailscale Inc.<br />
Creado por <a href="https://lewiso.com/about">Lewis Orton</a> · <a href="https://buymeacoffee.com/lewisorton">Apoyar</a>
</sub>

</div>
