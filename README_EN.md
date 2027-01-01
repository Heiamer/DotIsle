<div align="center">

<picture>
  <source media="(prefers-color-scheme: dark)" srcset="docs/brand/dotisle-wordmark-light.svg">
  <img src="docs/brand/dotisle-wordmark.svg" width="320" alt="DotIsle">
</picture>

# DotIsle

**More than a desktop island — a pure-native optical companion and productivity hub built for Windows 10 / 11.**

*Windows 10 / 11 · x64 · Pure C++23 Native Core + Skia/Yoga Engine + Go/MyGo D3D11 CrychicUI Control Center · Zero WebView*

<p>
  <a href="https://awesomemygo.dev/apps/dotisle"><img src="https://awesomemygo.dev/badge.svg" alt="Listed on Awesome MyGo"></a>
  <a href="https://github.com/Heiamer/DotIsle/releases/latest"><img src="https://img.shields.io/github/v/release/Heiamer/DotIsle?style=flat-square&color=111827&label=Release" alt="Latest Release"></a>
  <a href="https://github.com/Heiamer/DotIsle/releases/latest"><img src="https://img.shields.io/badge/Platform-Windows%2010%20%2F%2011%20x64-0ea5e9?style=flat-square" alt="Platform"></a>
  <a href="LICENSE"><img src="https://img.shields.io/github/license/Heiamer/DotIsle?style=flat-square&color=64748b" alt="MIT License"></a>
</p>

<p>
  <a href="https://github.com/Heiamer/DotIsle/releases/latest"><strong>⬇️ Download Latest Release</strong></a> &nbsp;·&nbsp;
  <a href="#-sponsor--support"><strong>💖 Sponsor</strong></a> &nbsp;·&nbsp;
  <a href="release-notes/DotIsle-6.0.3-Notes.md">6.0.3 Release Notes</a> &nbsp;·&nbsp;
  <a href="CHANGELOG.md">Changelog</a> &nbsp;·&nbsp;
  <a href="https://github.com/Heiamer/DotIsle/issues">Issues</a> &nbsp;·&nbsp;
  <a href="docs/PLUGIN-DEVELOPMENT_EN.md">Plugin Development Guide</a>
</p>

<p>
  <a href="README.md">简体中文</a> &nbsp;|&nbsp; <strong>English</strong>
</p>

</div>

> [!IMPORTANT]
> **💖 Enjoying DotIsle? Consider supporting the project!**
> DotIsle is **100% free, open-source, ad-free, and built independently**. If DotIsle makes your Windows desktop cleaner and smarter every day, please check the [**Sponsor & Support**](#-sponsor--support) section below. Please include your ID in the donation note so we can add you to the acknowledgments list!

---

## 📸 6.0.2 Live Showcase

> Captured directly from **DotIsle 6.0.2** running its native Skia/Yoga island renderer and CrychicUI D3D11 hardware control center — zero WebView, what you see is what runs on your desktop.

<div align="center">
  <img src="docs/images/v6-island-showcase.png" width="100%" alt="DotIsle 6.0.2 Desktop Island Showcase: Persistent Status Strip, AI Agent Card, System Telemetry, Focus Timer, and Todos">
  <p><sub><b>DotIsle 6.0.2 Island Showcase</b> · Condensed Glow material with slim multicolor rim aura, G2-continuous squircles, modular persistent strip, live AI Agent card, hardware telemetry, focus timer, and todos</sub></p>
</div>

| CrychicUI Overview Dashboard | Five Native Island Materials & Live Preview |
| :---: | :---: |
| <img src="docs/images/v6-center-overview.png" width="100%" alt="DotIsle 6.0.2 Control Center CrychicUI Overview"> | <img src="docs/images/v6-center-island.png" width="100%" alt="DotIsle 6.0.2 Control Center Island Materials and Live Preview"> |
| Unified music player, screen time chart, CPU / RAM stick / power status, focus timer, calendar, and quick toggles | Switch live across **Condensed Glow, Mica, Monet Frosted Glass, Flowing Gradient, and Obsidian Matte** with real-time synchronized preview |

<div align="center">
  <img src="docs/images/v6-center-widgets.png" width="100%" alt="DotIsle 6.0.2 Desktop Widget Gallery with Native Previews">
  <p><sub><b>Desktop Widget Gallery (64-Slot Preview Cache)</b> · 42 Skia hardware-rendered native widgets with 5 optical surfaces, multi-size layouts, and magnetic grid snapping</sub></p>
</div>

---

## ✨ What's New in 6.0.2

**DotIsle 6.0.2** runs on a 100% native stack — **Pure C++23 Core + Skia/Yoga Layout & Render Engine + Go/MyGo Direct3D 11 CrychicUI Control Center** — with zero WebView and zero Electron overhead:

- **💎 Five Native Real-Time Materials & Slim Multicolor Aura**: Choose from **Condensed Glow, Mica, Monet Frosted Glass, Flowing Gradient, and Obsidian Matte** with WYSIWYG live preview in the Control Center. All island states share unified G2-continuous squircle geometry, color-synced dual satellite capsules, and a refined slim multicolor rim glow with flicker-free transitions.
- **🎛️ CrychicUI Hardware Control Center**: Full-site redesign powered by Go/MyGo 1.0 Direct3D 11 covering Overview, Island, Focus & Todos, Desktop Widgets, AI Quota, Shelf & Clipboard, Smart Mail, Notifications & IM, Plugins & API, Feature Hub, and Settings — complete with crisp RAM/power iconography and a 64-slot cached widget gallery for smooth scrolling.
- **🤖 Live AI Agent Island & Dot-Matrix Quota Hub**: Native status awareness and brand-specific icons for **Claude Code, Codex, Antigravity, Cursor, and Gemini** directly on the island — approve or reject agent permission requests right from the expanded card. The redesigned dot-matrix timeline workspace tracks 5-hour and weekly quotas with exact reset countdowns, with Antigravity focused cleanly on the Gemini quota group.
- **🎵 Music, 16 Word-Level Lyric Animations & Multi-Source Fallback**: Synced original and translated lyrics with **16 word-level kinetic animations + 4 independent particle effects** (snowflakes, cherry blossoms, starlight, emoji), cover-based Monet tinting, and automatic fallback from SMTC to desktop media players on stripped Windows builds.
- **🖼️ 42 Magnetic-Grid Desktop Widgets**: Rebuilt on Skia/Yoga with `PER_MONITOR_AWARE_V2` crisp high-DPI rendering, automatic magnetic grid snapping, per-second live clock updates, and 5 matte/glass surfaces.
- **📧 Desktop Smart Mail Workspace & 12 Remastered Pure Sounds**: New emails surface body snippets right on the island with one-click OTP copy, backed by a full inbox/read/delete client with a built-in native TLS SMTP composer. All **12 notification and reminder audio cues** have been remastered for clean, distortion-free clarity.
- **🛡️ Core Stability, Safe Storage & Three-Mirror OTA**: Hardened with multi-instance async named-pipe pooling, multi-monitor fullscreen/DPI guards, lock-free crash dumps, sensitive-token memory zeroing, strict dual-side UTF-8 + atomic config writes, and **GitHub / GitCode / Gitee** three-mirror updates with SHA-256 verification and rollback.

---

## 🧩 Feature Matrix

| Module | Highlights |
| :--- | :--- |
| **🌌 Island & 5 Native Materials** | Real-time **Condensed Glow, Mica, Monet Frosted Glass, Flowing Gradient, and Obsidian Matte** materials; unified G2-continuous squircles, 8-axis interruptible spring physics, color-synced satellite capsules, top / edge-docked / taskbar layouts, slim multicolor rim glow, and fullscreen auto-hide. |
| **🎵 Music & Word-Level Lyrics** | Album artwork, synced original & translated lyrics, **16 word-level animations + 4 particle effects**, Monet cover tinting, local LRC & multi-source matching, seek bar, and audio output switching. Automatically falls back from `Windows.Media.Control` (SMTC) to desktop player channels (including NetEase Cloud Music CDP / read-only memory / window title & UIA, QQ Music local pipe, and 16+ players). |
| **🤖 AI Agent & Quota Workspace** | Live status capsules with dedicated brand icons for **Claude Code, Codex, Antigravity, Cursor, and Gemini**, inline approve/deny actions, and one-click terminal focus; dot-matrix timeline quota hub showing 5h & weekly windows with exact reset countdowns (Antigravity focused on the Gemini group). |
| **📊 Persistent Modular Status Strip** | Freely toggle and reorder **Clock & Date, CPU (usage + GHz), GPU (usage + VRAM), RAM (usage + GiB), Live Network Speed, On-Demand Disk I/O, Host Battery, Live Bluetooth Device Batteries, One-Click Mic Mute, AI Quota Rings, Todos, and Pin**; zero-idle on-demand sampling and auto-dimming under maximized windows. |
| **🖼️ 42 Desktop Widgets** | Skia/Yoga hardware-rendered widgets with `PER_MONITOR_AWARE_V2` high-DPI sharpness, `2×2 / 4×2 / 4×4` magnetic grid snapping, and 64-slot preview caching covering clocks, world clock, calendars, countdowns, year progress, Pomodoro, habit tracker, hydration goal, slim audio/brightness sliders, white noise, clipboard, quick shortcuts, AI quota, network speed, and CPU/GPU/RAM/disk telemetry. |
| **📧 Smart Mail Workspace** | Incoming mail body-snippet notifications on the island with click-through navigation and one-click OTP copy; browse the latest 30 messages with search and 4 filters (All / Unread / OTP / Starred), formatted full-body reader, two-way read/star sync, confirmed server delete, and built-in native TLS SMTP composing with auto-configured IMAP/SMTP presets for major providers (QQ, 163, 126, Yeah, 139, 189, Gmail, Outlook, Sina, Aliyun). |
| **⏱️ Focus, Todos & Pure Audio Cues** | Pomodoro, countdown, stopwatch, and multi-stage custom routines; quick todo management plus hydration and posture reminders; **12 newly remastered pure notification & alert sounds** with quiet default UI clicks and verified live Bluetooth connectivity checks. |
| **🎛️ CrychicUI Control Center** | Go/MyGo 1.0 Direct3D 11 hardware-accelerated workspace featuring customizable overview layout, live island & motion previews, local HTTP API, toggleable plugin/extension sidebar modules, shelf & clipboard history, notification inbox, and offline diagnostic export. |

---

## 🚀 Quick Start

Download the latest release from [**GitHub Releases**](https://github.com/Heiamer/DotIsle/releases/latest) (mirrored simultaneously on **GitCode** and **Gitee**).

### Release Packages

| File | Description |
| :--- | :--- |
| `DotIsle-<version>-Setup.exe` | **Installer**: Standard Windows installer supporting fresh install, in-place upgrade, corrupt-config self-healing, Start Menu shortcuts, and clean zero-residue uninstall. |
| `DotIsle-<version>-Portable.7z` | **Portable / Primary OTA**: Extract completely to a writable folder using 7-Zip and run `LyricIsland.exe`. |
| `LyricIsland-<version>-Portable.zip` | **Compat Portable**: Standard ZIP archive compatible with Windows Explorer and legacy updaters. |
| `DotIsle-<version>-Source.zip` | **Source Archive**: Complete source snapshot matching the release tag. |
| `DotIsle-<version>-SHA256.txt` | **Checksums**: SHA-256 verification manifest for all release files. |

> [!NOTE]
> No external C++, Go, Python, or .NET runtime is required. The clean runtime includes the launcher and control-center executables, plus `dotisle_core.dll`, `dotisle_desktop.dll`, and the 13 service-module DLLs such as `dotisle_focus.dll`. Keep all DLLs and the `Assets/` directory alongside the executables.

---

## 🔄 Three-Mirror OTA & Storage Safety

Manage updates anytime in **Control Center → Settings → About & Updates**:

- **Three Public Mirrors**: Native support for **GitHub, GitCode, and Gitee** mirrors with both **Stable** and **Beta** channels;
- **Atomic Updates & Safe Persistence**: `DotIsle.Updater.exe` verifies SHA-256 digests, cleanly terminates same-directory process trees, performs atomic replacement, and rolls back automatically on failure. Config persistence enforces strict UTF-8 validation, atomic disk writes, backup self-healing, and immediate memory zeroing for sensitive tokens.

---

## 🏗️ Architecture & Building from Source

- **Island Core, Skia/Yoga Engine & Desktop Widget Bridge**: `C++23` · Win32 · DirectComposition · Direct2D · DirectWrite · Skia · Yoga · HLSL (`Cpp/island-core`)
- **Native OTA Updater**: `C++23` · Win32 · Direct2D (`DotIsle.Updater.exe`)
- **Unified Control Center**: `Go` · MyGo 1.0 · CrychicUI · Direct3D 11 (`Go/settings-center`)

```powershell
# 1. Build C++23 core, desktop bridge, updater and run CTest suite
cmake -S Cpp/island-core -B Cpp/island-core/build-native -A x64
cmake --build Cpp/island-core/build-native --config Release --target LyricIsland DotIsle.Updater dotisle_core dotisle_desktop lyrics_test activity_test persistent_test
ctest --test-dir Cpp/island-core/build-native -C Release --output-on-failure

# 2. Build Go/MyGo hardware-only control center (always via build.cmd)
cmd /c "cd /d Go\settings-center && build.cmd"

# 3. Assemble runtime and run 6.0.3 E2E acceptance gate
cmake --install Cpp/island-core/build-native --config Release --prefix publish/DotIsle-6.0.3
Copy-Item Go/settings-center/LyricIsland.Center.exe publish/DotIsle-6.0.3/LyricIsland.Center.exe -Force
python build/e2e_cpp_release.py --repo . --version 6.0.3 --runtime publish/DotIsle-6.0.3 --report validation/e2e-report.json
```

- **Automated Three-Mirror CI**: [.github/workflows/windows-cpp-release.yml](.github/workflows/windows-cpp-release.yml) builds, runs unit & tri-state installer E2E gates, and publishes to **GitHub, GitCode, and Gitee**.

---

## 💖 Sponsor & Support

Please include your ID in the donation note so we can register you on the acknowledgments list — thank you for supporting DotIsle!

| Alipay | WeChat |
| :---: | :---: |
| <img src="docs/sponsor/alipay.jpg" width="220" alt="Alipay QR"> | <img src="docs/sponsor/wechat.jpg" width="220" alt="WeChat QR"> |

### 🙏 Sponsor Acknowledgments

| Supporter ID | Note |
| :--- | :--- |
| **爱发电用户_cd84b** | Thank you for supporting DotIsle |
| **Adrian.** (Bilibili: helisec) | Thank you for supporting DotIsle |
| **爱发电用户_6a8c8** | Thank you for supporting DotIsle |

- **⭐ Star this repo** on GitHub if DotIsle brightens your desktop.

---

## ⚖️ Disclaimer, License & Feedback

- **Disclaimer**: On first launch, users review and accept the local [Disclaimer & Data Notice](docs/DISCLAIMER.md). Consent is stored locally and will not repeat across upgrades.
- **License**: Licensed under the [MIT License](LICENSE). Third-party notices and font licenses are available in [THIRD-PARTY-NOTICES.md](THIRD-PARTY-NOTICES.md), [FONT-NOTICE.md](FONT-NOTICE.md), and [licenses/](licenses/).
- **Feedback**: Report bugs or suggest features via [GitHub Issues](https://github.com/Heiamer/DotIsle/issues). Please include your **DotIsle version, Windows version, reproduction steps, and screenshots**, and scrub personal data before sharing logs.
