<div align="center">

<br />

<img src="../assets/logo.png" width="88" height="88" alt="TailRemote" />

# TailRemote

**Le bureau à distance le plus rapide. Hôte natif de 0,5 Mo (macOS · Windows · Linux) via Tailscale et LAN.**

**[Apps natives : iPad, Android, Desktop & Steam Deck (via Steam) · Rejoindre TestFlight →](https://tailremote.com/fr/apps)**

**[Site web](https://tailremote.com/fr)** &nbsp;·&nbsp; **[Docs](https://tailremote.com/fr/docs)** &nbsp;·&nbsp; **[N°1 Benchmark](https://tailremote.com/blog/fastest-remote-desktop-benchmark)** &nbsp;·&nbsp; **[Benchmark Mac](https://tailremote.com/blog/best-remote-desktop-for-mac-benchmark)** &nbsp;·&nbsp; **[Soutenir](https://buymeacoffee.com/lewisorton)**

<sub>
<a href="../../README.md">English</a> ·
<a href="README.zh-CN.md">简体中文</a> ·
<a href="README.zh-TW.md">繁體中文</a> ·
<a href="README.ja.md">日本語</a> ·
<a href="README.ko.md">한국어</a> ·
<a href="README.de.md">Deutsch</a> ·
<b>Français</b> ·
<a href="README.es.md">Español</a> ·
<a href="README.pt.md">Português</a>
</sub>

<br /><br />

<picture>
  <source media="(prefers-color-scheme: dark)" srcset="../assets/hero-dark.svg" />
  <source media="(prefers-color-scheme: light)" srcset="../assets/hero-light.svg" />
  <img src="../assets/hero-dark.svg" width="900" alt="TailRemote : hôte natif de moins de 0,5 Mo pour macOS, Windows et Linux (Wayland) diffusant en HEVC matériel à 120 fps via WebRTC P2P vers tout navigateur" />
</picture>

</div>

<br />

> Chaque navigateur moderne décode déjà le HEVC matériel via WebRTC. Vos appareils partagent déjà un tunnel WireGuard chiffré. Pourtant, les logiciels de bureau à distance exigent encore des clients Electron de 100 Mo, des comptes cloud et des relais tiers.
>
> **TailRemote est l'hôte natif de 0,5 Mo qui manquait.** Installez-le sur macOS, Windows ou Linux (Wayland), ouvrez un lien ou scannez un QR code depuis un ordinateur, un iPad ou un téléphone, et votre écran s'affiche instantanément - jusqu'à 120 fps, en pair-à-pair.

<br />

## Démarrage rapide

Demandez à votre agent de l'installer :

```text
Lis https://tailremote.com/SKILL.md et installe TailRemote sur cette machine
```

Ou, si vous préférez la méthode traditionnelle :

| Plateforme | Prérequis | Téléchargement direct |
| :--- | :--- | :--- |
| **macOS** | macOS 13.0+ (Apple Silicon) | [TailRemote-arm64.dmg](https://github.com/LewisOrton/tailremote/releases/latest/download/TailRemote-arm64.dmg) (0,57 Mo) · [Miroir R2](https://dl.tailremote.com/releases/latest/TailRemote-arm64.dmg) |
| **Windows** | Windows 10 / 11 (x64) | [TailRemote-windows-x64-setup.exe](https://github.com/LewisOrton/tailremote/releases/latest/download/TailRemote-windows-x64-setup.exe) (0,56 Mo) · [Portable .zip](https://github.com/LewisOrton/tailremote/releases/latest/download/TailRemote-windows-x64.zip) · [Miroir R2](https://dl.tailremote.com/releases/latest/TailRemote-windows-x64-setup.exe) |
| **Linux** | Wayland · Arch (x86_64) · Ubuntu / Debian (amd64 / arm64) | [Arch `.pkg.tar.zst` & Ubuntu/Debian `.deb`](https://github.com/LewisOrton/tailremote/releases/latest) (~0,36 Mo) · [Matrice de support](../../linux/README.md) |

1. **Installez l'hôte** sur la machine à contrôler - sur macOS, glissez **TailRemote.app** dans `/Applications` et accordez **Enregistrement de l'écran** et **Accessibilité** ; sur Windows, lancez le programme d'installation autonome (voir [windows/README.md](../../windows/README.md)) ; sur Linux (Wayland), installez le paquet `.pkg.tar.zst` ou `.deb` et activez `tailremote-host.service` (voir [linux/README.md](../../linux/README.md) pour la matrice de support complète).
2. **Activez les certificats HTTPS** (*HTTPS Certificates*) dans votre [console Tailscale](https://login.tailscale.com/admin/dns) - ou basculez TailRemote en mode **LAN / VPN** pour les réseaux locaux, Headscale, NetBird, ZeroTier ou une configuration WireGuard personnalisée.
3. **Connectez-vous** en ouvrant `https://<your-machine>.ts.net:7443` dans n'importe quel navigateur ou en scannant le QR code affiché par TailRemote - sans installer de client TailRemote (en mode Tailscale, l'appareil doit être connecté au tailnet ; en mode LAN / VPN, ouvrez directement).

> **Règles Tailscale / pare-feu restrictifs :** l'interface web utilise `tcp:7443`, tandis que le flux WebRTC utilise l'UDP éphémère pair-à-pair (`udp:*`). Autorisez les deux du client vers l'hôte pour éviter qu'ICE ne reste bloqué sur `checking`.

<br />

## Comparatif

<div align="center">
<picture>
  <source media="(prefers-color-scheme: dark)" srcset="../assets/compare-dark.svg" />
  <source media="(prefers-color-scheme: light)" srcset="../assets/compare-light.svg" />
  <img src="../assets/compare-dark.svg" width="800" alt="Comparaison des fonctionnalités de TailRemote avec TeamViewer, RustDesk, Parsec et Moonlight + Sunshine" />
</picture>
</div>

<details>
<summary>Afficher le tableau comparatif complet</summary>

| | **TailRemote** | TeamViewer | RustDesk | Parsec | Moonlight + Sunshine |
| :--- | :---: | :---: | :---: | :---: | :---: |
| **Visionneuse web (sans application)** | **Tout navigateur** | Payant / compte | Pro / aperçu | Chromium (hôtes Windows) | Non |
| **Taille de l’hôte** | **~0.5 MB** (macOS / Win / Linux) | 65–200 MB | 26–89 MB | 50–120 MB installés (téléchargeur de 3–5 MB) | 10–43 MB (Sunshine) |
| **Sans compte / sans restriction payante** | **Oui** (AGPL-3.0, P2P) | Payant / fenêtres publicitaires | **Oui** (Auto-hébergement) | Compte / Warp payant | **Oui** |
| **HEVC matériel à 120fps** | **Oui** | Non (60fps max.) | **Oui** | **Oui** | **Oui** |
| **Écran virtuel + adaptation** | **Oui** (macOS / Win / Linux) | Payant / limité | Windows uniquement | Windows (options payantes) | VDD externe |
| **Déverrouillage à distance (verrouillage / UAC)** | **Oui** | **Oui** | **Oui** | **Oui** | **Oui** |
| **Adapté aux agents** | **Oui** (CLI + `SKILL.md`) | Non | Non | Non | Non |
| **Hôte Linux** | **Oui** (Wayland · [matrice](../../linux/README.md)) | **Oui** | **Oui** | Client uniquement | **Oui** |
| **Streaming HDR10** | **Oui** (Windows) | Non | Non | Non | **Oui** |
| **Assistance ponctuelle (sans VPN)** | Non | **Oui** | **Oui** | Compte | Non |
| **Chroma 4:4:4** | Non (4:2:0) | Non | **Oui** | Payant (Warp) | **Oui** |
| **Manette** | Non | Non | Non | **Oui** | **Oui** |

</details>

<br />

## Sous le capot

<div align="center">
<picture>
  <source media="(prefers-color-scheme: dark)" srcset="../assets/architecture-dark.svg" />
  <source media="(prefers-color-scheme: light)" srcset="../assets/architecture-light.svg" />
  <img src="../assets/architecture-dark.svg" width="900" alt="Architecture de TailRemote des hôtes natifs aux clients web et natifs" />
</picture>
</div>

<br />

<details>
<summary>Afficher la version texte de l’architecture de TailRemote</summary>

| Hôte natif | Langage, interface, capture, codecs, écrans et réseau |
| --- | --- |
| macOS | Swift · AppKit · ScreenCaptureKit · VideoToolbox · AudioToolbox · CGVirtualDisplay · `Network.framework` |
| Windows | C++ · Win32/Direct2D · DXGI/WGC · WMF/NVENC/AMF/QSV · WASAPI · `TailOpus` · VDD signé · Winsock2 |
| Linux | C11 · Wayland Hub + zone de notification SNI · Wayland/PipeWire/Portal · VA-API/NVENC · `TailOpus` · POSIX sockets |

**Pipeline multimédia en boucle fermée**

Images brutes → `TailVision` ↔ Encodeur matériel (HEVC / H.264 / Main10 HDR) ↔ `TailRTC`

- **`TailVision`** suit l’activité à l’écran et ajuste en continu la qualité selon la bande passante disponible et la charge GPU, en apprenant de la taille encodée et de l’erreur visuelle de chaque image.
- **[`TailRTC`](../../tailrtc/README.md)** est une pile WebRTC en C11 pur prenant en charge ICE/STUN, DTLS 1.2, SRTP, le contrôle de congestion TWCC/GCC, les DataChannels SCTP binaires (`0x01..0x16`) et Audio RED.
- **`TailHTTP`** sert l’interface web embarquée et la signalisation en HTTP/1.1 sans aucune dépendance externe. En mode direct, il inspecte le premier octet sur le port `7444` pour gérer TLS et HTTP sur un seul port, autorise les clients par validation en un geste sur l’hôte ou via un code à 6 caractères, émet des cookies de session aléatoires et permet de révoquer les appareils de confiance à tout moment.
- **P2P sans relais** achemine les médias directement en UDP. Avec Tailscale, les sessions passent par WireGuard et basculent automatiquement les médias sur le réseau local dès qu’un chemin LAN direct existe ; le mode direct fonctionne sur votre LAN ou VPN.
- **Interface web embarquée** sans installation ni alerte de certificat dans le navigateur, avec décodage matériel WebRTC, curseur local à 120 images/s, gestes tactiles et transfert de fichiers par glisser-déposer.
- **Clients natifs avec épinglage TLS** pour iOS/iPadOS, Android, bureau et Steam Deck.

</details>

<br />

- **WebRTC maison en C11 pur (`TailRTC`) et moteur de qualité d’image `TailVision`** - Remplace le lourd `libwebrtc` de Google par une pile compacte en C11 pur ([`tailrtc/`](../../tailrtc/README.md)) gérant la vidéo matérielle HEVC/H.264 (`VideoToolbox`, NVENC, AMF, QuickSync, VA-API), l’audio Opus (`AudioToolbox` Apple sur macOS, `TailOpus` intégré sur Windows et Linux), le contrôle de congestion et les canaux de données, réduisant le `.dmg` macOS signé à **`0,57 Mo`**. En amont de l’encodeur GPU, `TailVision` régule la qualité en boucle fermée en C11 pur pour garder le texte net et le défilement fluide avec moins de bande passante, même sur connexion dégradée. [Fonctionnement de TailVision](https://lewiso.com/writing/tailvision-for-human-eyes)
- **Hôtes natifs sans framework** - Écrits directement sur les API natives du système : AppKit pur et `Network.framework` sur macOS, Win32/Direct2D pur et Winsock2 sur Windows (programme d’installation de `0,56 Mo`), et sous Linux un Wayland Hub en C11 pur avec zone de notification SNI, audio PipeWire, capture et entrée Wayland/Portal, presse-papiers via Desktop Portal, réveil d’écran automatique avec blocage de mise en veille et Wake-on-LAN ([linux/README.md](../../linux/README.md)). Sans Electron, Qt, WebView, FFmpeg ni DLL tierce.
- **Approbation en un geste en réseau direct et TLS/HTTP sur le port `7444`** - `TailHTTP` sert TLS et HTTP sur le même port `7444` sans dépendance externe, en associant validation en un geste sur l’hôte et code à 6 caractères, cookies de session aléatoires et révocation instantanée des appareils. Les navigateurs se connectent sans alerte de certificat, les clients natifs imposent l’épinglage TLS et les sessions Tailnet basculent automatiquement les médias sur le LAN direct lorsque les deux appareils partagent le même réseau local.
- **Pensé pour le bureau et le tactile** - S’ouvre en fenêtre d’application sans bordure sur macOS et Windows, ou via le Wayland Hub natif sous Linux, avec barre supérieure déplaçable et curseur local à 120 images/s ; sur mobile et tablette, ajoute des contrôles tactiles flottants avec appui long pour clic droit et glisser-déposer à une main, des touches modificatrices adaptées à l’OS (`⌘ ⌃ ⌥ ⇧` / `Ctrl Win Alt`), les modes de flux **`Maxxing`** / **`Éco. données`** et le transfert de fichiers par glisser-déposer (**Téléchargements**, **Bureau**, **Presse-papiers**).
- **Écrans virtuels et déverrouillage à distance** - Crée des écrans virtuels HiDPI natifs sur Mac sans écran, installe en 1 clic un pilote d’écran virtuel (VDD) signé sur Windows, gère les écrans virtuels natifs sous Linux (Hyprland, Sway, GNOME et KDE Plasma 6) et inclut un service local optionnel en arrière-plan pour déverrouiller l’écran de verrouillage (Ctrl+Alt+Del), répondre aux invites UAC et contrôler les applications élevées comme le Gestionnaire des tâches.
- **Conçu pour les cas limites réels** - Presse-papiers bidirectionnel et transfert de fichiers en glisser-déposer en streaming direct P2P sans relais cloud, mappage précis multi-écrans à DPI mixte, prise en charge complète des IME CJK et des raccourcis multi-OS, bascule automatique en encodage logiciel H.264 sur hôtes anciens ou sans GPU, et contrôle de congestion TWCC avec reconnexion automatique sur Wi-Fi ou réseau mobile dégradé.

<br />

## CLI et agents IA

macOS, Windows et Linux embarquent une CLI `tailremote` à sortie texte brute pour humains et agents IA (voir [SKILL.md](../../SKILL.md)) :

```sh
tailremote start                                           # Démarrer l'hôte en silence et afficher l'URL (Linux : tailremote up)
tailremote status                                          # URL, écrans, permissions, sessions et pairs en ligne
tailremote wake <peer|mac>                                 # Réveiller un pair en veille via LAN ou relais Tailnet (macOS / Windows)
tailremote display add --width 1920 --height 1080 --hidpi  # Créer un écran virtuel 2x HiDPI (macOS)
tailremote stop                                            # Arrêter l'hôte (Linux : systemctl --user stop tailremote-host.service)
```

<details>
<summary><b>Compiler depuis les sources et développement</b></summary>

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

Consultez **[docs/DEVELOPMENT.md](../DEVELOPMENT.md)** pour la notarisation Apple (`macos/release.sh`), les benchmarks et les tests E2E.

</details>

<br />

## Philosophie

TailRemote est un projet **open source aux choix affirmés** (non ouvert aux contributions externes) maintenu en interne (clean-room) : les Pull Requests externes ainsi que les correctifs ou propositions d'implémentation de code ne sont ni nécessaires ni acceptés (les PR externes sont fermées automatiquement). Ce qui aide vraiment, c'est d'ouvrir une [Issue](https://github.com/LewisOrton/tailremote/issues) avec des rapports de bugs clairs et leurs étapes de reproduction, des cas de test, des diagnostics réels (y compris `tailremote status`) ou des orientations fonctionnelles et de conception.

<br />

## Soutenir

Si TailRemote a remplacé un abonnement payant ou vous a fait gagner du temps, vous pouvez soutenir le développement :

[![Buy Me a Coffee](https://img.shields.io/badge/Buy%20Me%20a%20Coffee-Support%20TailRemote-FFDD00?style=for-the-badge&logo=buy-me-a-coffee&logoColor=000000)](https://buymeacoffee.com/lewisorton)

---

<div align="center">

<sub>
Sous licence <a href="../../LICENSE">AGPL-3.0</a> · <a href="../../SECURITY.md">Sécurité</a> · <a href="../../THIRD_PARTY_LICENSES.md">Licences tierces</a> · Non affilié à Tailscale Inc.<br />
Créé par <a href="https://lewiso.com/about">Lewis Orton</a> · <a href="https://buymeacoffee.com/lewisorton">Soutenir</a>
</sub>

</div>
