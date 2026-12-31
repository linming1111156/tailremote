<div align="center">

<br />

<img src="../assets/logo.png" width="88" height="88" alt="TailRemote" />

# TailRemote

**最速のリモートデスクトップ。0.5 MB ネイティブホスト（macOS · Windows · Linux）、Tailscale・LAN 対応。**

**[ネイティブアプリ：iPad・Android・デスクトップ & Steam Deck（Steam 経由） · TestFlight 参加 →](https://tailremote.com/ja/apps)**

**[公式サイト](https://tailremote.com/ja)** &nbsp;·&nbsp; **[ドキュメント](https://tailremote.com/ja/docs)** &nbsp;·&nbsp; **[ベンチマーク1位](https://tailremote.com/blog/fastest-remote-desktop-benchmark)** &nbsp;·&nbsp; **[Mac ベンチマーク](https://tailremote.com/blog/best-remote-desktop-for-mac-benchmark)** &nbsp;·&nbsp; **[サポート](https://buymeacoffee.com/lewisorton)**

<sub>
<a href="../../README.md">English</a> ·
<a href="README.zh-CN.md">简体中文</a> ·
<a href="README.zh-TW.md">繁體中文</a> ·
<b>日本語</b> ·
<a href="README.ko.md">한국어</a> ·
<a href="README.de.md">Deutsch</a> ·
<a href="README.fr.md">Français</a> ·
<a href="README.es.md">Español</a> ·
<a href="README.pt.md">Português</a>
</sub>

<br /><br />

<picture>
  <source media="(prefers-color-scheme: dark)" srcset="../assets/hero-dark.svg" />
  <source media="(prefers-color-scheme: light)" srcset="../assets/hero-light.svg" />
  <img src="../assets/hero-dark.svg" width="900" alt="TailRemote: 0.5 MB 未満の macOS・Windows・Linux (Wayland) ネイティブホストから最大 120fps ハードウェア HEVC を P2P WebRTC で任意のブラウザへ配信" />
</picture>

</div>

<br />

> 最新のブラウザはすでに WebRTC 上でハードウェア HEVC デコードに対応し、端末間には暗号化された WireGuard トンネルがあります。それでも従来のリモートデスクトップは、100 MB の Electron クライアントやクラウドアカウント、第三者リレーを要求します。
>
> **TailRemote は、そこに欠けていた 0.5 MB のネイティブホストです。** macOS、Windows、または Linux (Wayland) に導入し、PC・iPad・スマートフォンのブラウザでリンクを開くか QR コードを読み取るだけで、最大 120fps の P2P 接続ですぐに画面が表示されます。

<br />

## クイックスタート

AI エージェントにインストールを任せる：

```text
https://tailremote.com/SKILL.md を読んで、このマシンに TailRemote をインストールしてください
```

従来の手順で手動インストールする場合：

| プラットフォーム | 要件 | 直接ダウンロード |
| :--- | :--- | :--- |
| **macOS** | macOS 13.0+ (Apple Silicon) | [TailRemote-arm64.dmg](https://github.com/LewisOrton/tailremote/releases/latest/download/TailRemote-arm64.dmg) (0.59 MB) · [R2 ミラー](https://dl.tailremote.com/releases/latest/TailRemote-arm64.dmg) |
| **Windows** | Windows 10 / 11 (x64) | [TailRemote-windows-x64-setup.exe](https://github.com/LewisOrton/tailremote/releases/latest/download/TailRemote-windows-x64-setup.exe) (0.56 MB) · [ポータブル .zip](https://github.com/LewisOrton/tailremote/releases/latest/download/TailRemote-windows-x64.zip) · [R2 ミラー](https://dl.tailremote.com/releases/latest/TailRemote-windows-x64-setup.exe) |
| **Linux** | Wayland · Arch (x86_64) · Ubuntu / Debian (amd64 / arm64) | [Arch `.pkg.tar.zst` & Ubuntu/Debian `.deb`](https://github.com/LewisOrton/tailremote/releases/latest) (~0.36 MB) · [対応マトリクス](../../linux/README.md) |

1. **ホストを導入** - macOS では **TailRemote.app** を `/Applications` にドラッグして**画面収録**と**アクセシビリティ**を許可します。Windows では単一ファイルインストーラを実行します（詳細は [windows/README.md](../../windows/README.md)）。Linux (Wayland) では `.pkg.tar.zst` または `.deb` パッケージをインストールして `tailremote-host.service` を有効化します（対応マトリクス全文は [linux/README.md](../../linux/README.md) を参照）。
2. **HTTPS 証明書を有効化** - [Tailscale 管理コンソール](https://login.tailscale.com/admin/dns) で HTTPS 証明書を有効にするか、TailRemote を **LAN / VPN** モードへ切り替えます（ローカル LAN、Headscale、NetBird、ZeroTier、カスタム WireGuard 対応）。
3. **接続** - 任意のブラウザで `https://<your-machine>.ts.net:7443` を開くか、TailRemote ウィンドウの QR コードを読み取ります。TailRemote ビューアアプリは不要です（Tailscale モードでは閲覧端末が tailnet に接続済みである必要があり、LAN / VPN モードではそのまま開けます）。

> **厳格な Tailscale ACL / ファイアウォール環境:** Web UI は `tcp:7443` を、WebRTC メディアは動的な P2P UDP（`udp:*`）を使用します。ICE が `checking` で止まらないよう、ビューアからホストへの両方の通信を許可してください。

<br />

## 比較

<div align="center">
<picture>
  <source media="(prefers-color-scheme: dark)" srcset="../assets/compare-dark.svg" />
  <source media="(prefers-color-scheme: light)" srcset="../assets/compare-light.svg" />
  <img src="../assets/compare-dark.svg" width="800" alt="TailRemote と TeamViewer、RustDesk、Parsec、Moonlight + Sunshine の機能比較" />
</picture>
</div>

<details>
<summary>完全なテキスト比較表を表示</summary>

| | **TailRemote** | TeamViewer | RustDesk | Parsec | Moonlight + Sunshine |
| :--- | :---: | :---: | :---: | :---: | :---: |
| **ブラウザー操作（アプリ不要）** | **すべてのブラウザー** | 有料 / アカウント | Pro / プレビュー | Chromium（Windows ホスト） | 非対応 |
| **ホストサイズ** | **~0.5 MB** (macOS / Win / Linux) | 65–200 MB | 26–89 MB | インストール後 50–120 MB（ダウンローダー 3–5 MB） | 10–43 MB (Sunshine) |
| **アカウント不要 / 課金制限なし** | **対応** (AGPL-3.0, P2P) | 有料 / ポップアップ | **対応** (セルフホスト) | アカウント / Warp は有料 | **対応** |
| **120fps ハードウェア HEVC** | **対応** | 非対応 (最大 60fps) | **対応** | **対応** | **対応** |
| **仮想ディスプレイ + 解像度の一致** | **対応** (macOS / Win / Linux) | 有料 / 制限あり | Windows のみ | Windows（追加機能は有料） | 外部 VDD |
| **リモート解除（ロック / UAC）** | **対応** | **対応** | **対応** | **対応** | **対応** |
| **エージェント対応** | **対応** (CLI + `SKILL.md`) | 非対応 | 非対応 | 非対応 | 非対応 |
| **Linux ホスト** | **対応** (Wayland · [対応表](../../linux/README.md)) | **対応** | **対応** | クライアントのみ | **対応** |
| **HDR10 ストリーミング** | **対応** (Windows) | 非対応 | 非対応 | 非対応 | **対応** |
| **臨時リモートサポート（VPN 不要）** | 非対応 | **対応** | **対応** | アカウント | 非対応 |
| **4:4:4 クロマ** | 非対応 (4:2:0) | 非対応 | **対応** | 有料（Warp） | **対応** |
| **ゲームパッド** | 非対応 | 非対応 | 非対応 | **対応** | **対応** |

</details>

<br />

## 技術アーキテクチャ

<div align="center">
<picture>
  <source media="(prefers-color-scheme: dark)" srcset="../assets/architecture-dark.svg" />
  <source media="(prefers-color-scheme: light)" srcset="../assets/architecture-light.svg" />
  <img src="../assets/architecture-dark.svg" width="900" alt="ネイティブホストから Web・ネイティブクライアントまでの TailRemote の構成" />
</picture>
</div>

<br />

<details>
<summary>TailRemote の構成をテキストで表示</summary>

| ネイティブホスト | 言語、UI、キャプチャ、コーデック、ディスプレイ、通信 |
| --- | --- |
| macOS | Swift · AppKit · ScreenCaptureKit · VideoToolbox · AudioToolbox · CGVirtualDisplay · `Network.framework` |
| Windows | C++ · Win32/Direct2D · DXGI/WGC · WMF/NVENC/AMF/QSV · WASAPI · `TailOpus` · 署名済み VDD · Winsock2 |
| Linux | C11 · Wayland Hub + SNI システムトレイ · Wayland/PipeWire/Portal · VA-API/NVENC · `TailOpus` · POSIX sockets |

**閉ループのメディアパイプライン**

未圧縮フレーム → `TailVision` ↔ ハードウェアエンコーダー (HEVC / H.264 / Main10 HDR) ↔ `TailRTC`

- **`TailVision`** は画面の動きを捉え、各フレームの圧縮サイズと視覚誤差から継続的に学習しながら、利用可能な帯域幅と GPU 負荷に合わせて画質を最適化します。
- **[`TailRTC`](../../tailrtc/README.md)** は純粋な C11 で実装された WebRTC スタックで、ICE/STUN、DTLS 1.2、SRTP、TWCC/GCC 輻輳制御、バイナリ SCTP DataChannel（`0x01..0x16`）、Audio RED を備えています。
- **`TailHTTP`** は外部依存なしで組み込み Web UI とシグナリングを HTTP/1.1 で提供します。直接接続モードではポート `7444` の先頭バイトから TLS と HTTP を自動判別し、ホスト側のワンタップ承認または 6 桁のアクセスコードによる認証、ランダムなセッション Cookie の発行、信頼済み端末の即時取り消しに対応します。
- **中継なしの P2P** によりメディアは UDP で直接転送されます。Tailscale 経由では WireGuard 上で動作し、同一 LAN 内で直接到達できる場合は自動で LAN 経路へ昇格します。直接接続モードでは LAN または VPN を使用します。
- **組み込み Web UI** はインストール不要でブラウザの証明書警告も出ず、WebRTC ハードウェアデコード、120 fps ローカルカーソル、タッチジェスチャー、ドラッグ＆ドロップ転送に対応します。
- **TLS ピニング対応のネイティブクライアント** として iOS/iPadOS、Android、デスクトップ、Steam Deck をカバーします。

</details>

<br />

- **純粋な C11 製 WebRTC エンジン（`TailRTC`）＆ `TailVision` 画質エンジン** - 巨大な Google `libwebrtc` を軽量な C11 スタック（[`tailrtc/`](../../tailrtc/README.md)）で置き換え、ハードウェア HEVC/H.264（`VideoToolbox`、NVENC、AMF、QuickSync、VA-API）、Opus 音声（macOS は Apple `AudioToolbox`、Windows・Linux は内蔵 `TailOpus`）、輻輳制御、データチャネルをサポートし、署名済み macOS `.dmg` を **`0.57 MB`** に抑えます。さらに GPU エンコーダーの上位で純粋な C11 製の閉ループ画質制御エンジン `TailVision` が動作し、不安定な回線でも少ない帯域で文字を鮮明に、スクロールを滑らかに保ちます。 [TailVision の仕組み](https://lewiso.com/writing/tailvision-for-human-eyes)
- **フレームワーク非依存のネイティブホスト** - OS のネイティブ API だけで直接実装しています。macOS は純粋な AppKit と `Network.framework`、Windows は純粋な Win32/Direct2D と Winsock2（`0.56 MB` インストーラ）、Linux は純粋な C11 製 Wayland Hub と SNI システムトレイ、PipeWire 音声、Wayland/Portal キャプチャ＆入力、Desktop Portal 経由のクリップボード、自動ディスプレイ復帰＆スリープ抑止、Wake-on-LAN を備えます（[linux/README.md](../../linux/README.md)）。Electron・Qt・WebView・FFmpeg・同梱ランタイム DLL は一切不要です。
- **直接接続のワンタップ承認＆単一ポート `7444` の TLS/HTTP** - `TailHTTP` が外部依存ゼロでポート `7444` 上の TLS と HTTP を同時提供し、ホスト側でのワンタップ承認と 6 桁のアクセスコードを並行利用でき、ランダムなセッション Cookie と端末の即時取り消しにも対応します。ブラウザには証明書警告が出ず、ネイティブクライアントは TLS ピニングを強制し、Tailnet 接続時に同一ローカルネットワーク上にいる場合は自動で直接 LAN 経路へ切り替わります。
- **デスクトップとタッチの両方に最適化** - macOS・Windows ではフレームレスな独立アプリウィンドウ、Linux ではネイティブ Wayland Hub UI として起動し、ドラッグ移動できるトップバーと 120 fps ローカルカーソルを備えます。スマートフォン・タブレットでは長押し右クリックや片手ホールド＆スライドドラッグ対応のフローティングタッチ操作、OS 連動修飾キー（`⌘ ⌃ ⌥ ⇧` / `Ctrl Win Alt`）、**`Maxxing`** / **`Data Saver`** ストリームモード、ドラッグ＆ドロップ転送（**ダウンロード**、**デスクトップ**、**クリップボード**）を提供します。
- **仮想ディスプレイとリモートロック解除** - ヘッドレス Mac でネイティブ HiDPI 仮想ディスプレイを生成し、Windows では署名済み仮想ディスプレイドライバ（VDD）を 1 クリックで導入、Linux ではネイティブ仮想ディスプレイ（Hyprland、Sway、GNOME、KDE Plasma 6）に対応します。さらにオプションのローカル常駐ヘルパーにより、ロック画面（Ctrl+Alt+Del）の解除、UAC プロンプトへの応答、タスクマネージャーなどの管理者権限アプリの遠隔操作にも対応します。
- **実運用のエッジケースに対応** - クラウド中継なしの P2P 双方向クリップボードおよびストリーミングドラッグ＆ドロップ転送、混在 DPI・マルチモニター座標マッピング、日本語・中国語・韓国語 IME とクロス OS キーマップ対応、旧型・GPU なし環境での自動ソフトウェア H.264 フォールバック、パケットロスの多い Wi-Fi / モバイル回線での TWCC 輻輳制御と自動再接続を備えます。

<br />

## CLI と AI Agent 自動化

macOS・Windows・Linux のすべてで、人間にも AI エージェントにも読みやすいプレーンテキスト出力の `tailremote` CLI を同梱しています（詳細は [SKILL.md](../../SKILL.md)）：

```sh
tailremote start                                           # ホストをサイレント起動して URL を表示 (Linux: tailremote up)
tailremote status                                          # URL・ディスプレイ・権限・セッション・ピア一覧を表示
tailremote wake <peer|mac>                                 # LAN または Tailnet リレー経由でスリープ中のピアを起動 (macOS / Windows)
tailremote display add --width 1920 --height 1080 --hidpi  # 2x HiDPI 仮想ディスプレイを作成 (macOS)
tailremote stop                                            # ホストを停止 (Linux: systemctl --user stop tailremote-host.service)
```

<details>
<summary><b>ソースからのビルドと開発</b></summary>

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

Apple 公証（`macos/release.sh`）、ベンチマーク、E2E テスト手順は **[docs/DEVELOPMENT.md](../DEVELOPMENT.md)** を参照してください。

</details>

<br />

## 設計思想

TailRemote は明確な設計方針のもとクリーンルーム方式で開発している**オープンソース（外部コントリビューション非対応）プロジェクト**のため、外部からの Pull Request やコードパッチ・実装案は受け付けていません（外部 PR は自動でクローズされます）。再現手順付きの明確なバグ報告、テストケース、`tailremote status` を含む実環境での診断情報、機能や設計の方向性に関する提案を [Issue](https://github.com/LewisOrton/tailremote/issues) でお寄せいただけると大きな助けになります。

<br />

## サポート

TailRemote が有料リモートデスクトップの代わりになったり日々の作業に役立ったら、今後の開発を応援していただけると嬉しいです：

[![Buy Me a Coffee](https://img.shields.io/badge/Buy%20Me%20a%20Coffee-Support%20TailRemote-FFDD00?style=for-the-badge&logo=buy-me-a-coffee&logoColor=000000)](https://buymeacoffee.com/lewisorton)

---

<div align="center">

<sub>
<a href="../../LICENSE">AGPL-3.0</a> ライセンス · <a href="../../SECURITY.md">セキュリティ</a> · <a href="../../THIRD_PARTY_LICENSES.md">サードパーティライセンス</a> · Tailscale Inc. とは提携していません<br />
Built by <a href="https://lewiso.com/about">Lewis Orton</a> · <a href="https://buymeacoffee.com/lewisorton">サポート</a>
</sub>

</div>
