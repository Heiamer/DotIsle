<div align="center">

<picture>
  <source media="(prefers-color-scheme: dark)" srcset="docs/brand/dotisle-wordmark-light.svg">
  <img src="docs/brand/dotisle-wordmark.svg" width="320" alt="DotIsle">
</picture>

# DotIsle

**Music, focus, and everyday reminders — resting quietly on your desktop.**

*Windows 10 / 11 · x64 · Native Desktop App · Zero WebView*

<p>
  <a href="https://awesomemygo.dev/apps/dotisle"><img src="https://awesomemygo.dev/badge.svg" alt="Listed on Awesome MyGo"></a>
  <a href="https://github.com/Heiamer/DotIsle/releases/latest"><img src="https://img.shields.io/github/v/release/Heiamer/DotIsle?style=flat-square&color=111827&label=Release" alt="Latest Release"></a>
  <a href="https://github.com/Heiamer/DotIsle/releases/latest"><img src="https://img.shields.io/badge/Platform-Windows%2010%20%2F%2011%20x64-0ea5e9?style=flat-square" alt="Platform"></a>
  <a href="LICENSE"><img src="https://img.shields.io/github/license/Heiamer/DotIsle?style=flat-square&color=64748b" alt="MIT License"></a>
</p>

<p>
  <a href="https://github.com/Heiamer/DotIsle/releases/latest"><strong>Download Latest</strong></a> ·
  <a href="release-notes/DotIsle-5.5.6-Notes.md">Release Notes</a> ·
  <a href="CHANGELOG.md">Changelog</a> ·
  <a href="https://github.com/Heiamer/DotIsle/issues">Report an Issue</a>
</p>

<p>
  <a href="README.md">简体中文</a> &nbsp;|&nbsp; <strong>English</strong>
</p>

</div>

---

## ✨ Overview

**DotIsle** is a lightweight, fully native desktop companion built for Windows 10 and 11. It brings together a top-edge floating island, a unified Control Center, and customizable desktop widgets — keeping live lyrics, playback controls, focus timers, tasks, and device status within effortless reach without breaking your flow.

- **V5.5 Visual & Interaction Redesign**: Features a three-tier sizing system (compact capsule, medium activity card, and large expanded card) with a dark smoked-crystal optical finish, responsive spring physics, and tabular numerals for crisp readability on both light and dark backgrounds.
- **Unified Native Control Center**: Music, calendar, screen time, focus sessions, and to-dos live side by side in one overview. Switch between card and scrollable page layouts, rearrange or resize widgets freely, and enjoy a frosted navigation sidebar that stays tucked away until you need it.
- **Modular & Unobtrusive**: Every alert, lighting effect, dynamic accent theme (Beta), and extension can be toggled independently — nothing runs or clutters your screen unless you want it to.

> For full details on recent updates, see the [V5.5.6 Release Notes](release-notes/DotIsle-5.5.6-Notes.md) and [CHANGELOG.md](CHANGELOG.md).

---

## 🧩 Core Features

| Module | What You Can Do |
| :--- | :--- |
| **🎵 Music & Live Lyrics** | View track info, album artwork, and synced original & translated lyrics with smooth marquee scrolling, word-level highlighting, and local LRC matching. Control playback, seek along an optical progress bar, switch audio output, and fine-tune volume via scroll wheel. |
| **⏱️ Focus & Timers** | Run Pomodoro sessions (with a luminous progress ring), countdown timers, stopwatches, and multi-stage routines. Pause, resume, and run multiple timers while tracking active sessions directly on the island. |
| **✅ To-Dos & Daily Reminders** | Create, edit, complete, and undo tasks with date/time alerts, jot down quick notes, and enable optional hydration and sedentary reminders from Extensions. |
| **🔔 Devices & Notifications** | Surface wireless device connections, low-battery alerts, one-click verification code popups, weather updates, and desktop alerts on the island. Messaging alerts respect strict privacy boundaries: sensitive chat alerts are off by default and require explicit confirmation before showing taskbar-flash alerts without reading message bodies; apps using standard Windows notifications can display summaries directly. |
| **🖼️ Desktop Widgets** | Place and configure clocks, calendars, to-dos, focus timers, music cards, weather, sticky notes, wireless battery monitors, event countdowns, screen time trackers, and app folders — with searchable live previews and multi-monitor positioning. |
| **🎛️ Control Center & Appearance** | Customize light/dark themes, translucent materials, motion preferences (respecting system Reduced Motion), and optional low-saturation Dynamic Accent Coloring (Beta). |
| **🧱 Extensions & Plugin Blocks** | Toggle built-in extensions (AI quota tracking, email verification, wellness reminders, widget system) on demand, or connect your own local data plugins to the island, overview, and desktop. |

---

## 🚀 Getting Started

Download the latest release from [**GitHub Releases**](https://github.com/Heiamer/DotIsle/releases/latest). Users on older builds should upgrade to 5.2.5 or newer; if in-app updates are unavailable, download the full package directly.

### Release Artifacts

| File | Purpose |
| :--- | :--- |
| `DotIsle-<version>-Setup.exe` | **Installer**: Standard setup wizard with Start Menu shortcuts and uninstaller. |
| `DotIsle-<version>-Portable.7z` | **Portable Archive**: Extract completely to a writable folder with a 7z-compatible tool, then launch `LyricIsland.exe`. |
| `DotIsle-<version>-Source.zip` | **Source Archive**: Complete source code and assets for the release. |
| `DotIsle-<version>-SHA256.txt` | **Checksums**: SHA-256 verification hashes for all release files. |

### Quick Start

1. **Install or Extract**: Run the installer, or extract the portable archive completely into a writable directory (do not run the executable directly inside an archive viewer).
2. **Launch**: Start `LyricIsland.exe` and open the Control Center from the system tray icon.
3. **Explore**: Play a song in your media player, start a focus session, add tasks, or pin widgets to your desktop.
4. **Customize**: Open **Control Center → Settings** to tailor the island layout, visual materials, notifications, and update channel.

> [!NOTE]
> Running release builds requires **no** Rust, Go, Python, or .NET runtime. Keep all accompanying DLLs, assets, fonts, and the update helper alongside `LyricIsland.exe`. Closing the Control Center window keeps the island and desktop widgets running; fully exiting DotIsle stops all background reminders.

<details>
<summary><strong>Under the Hood: How do the Control Center and Desktop Widgets run?</strong></summary>

<br>

DotIsle uses a unified Control Center executable (`LyricIsland.Center.exe`). Desktop widgets are loaded via C ABI from `dotisle_desktop.dll` inside the same process. When desktop widgets are active, closing the Control Center window hides the main UI while keeping your widgets alive; exiting DotIsle completely from the system tray cleanly shuts everything down. For everyday use, simply launch `LyricIsland.exe`.

</details>

---

## 🔄 Updates & Release Channels

Check for updates and switch channels in **Control Center → Settings → About & Updates**:

- **Stable**: Default channel for thoroughly verified production releases.
- **Beta**: Preview upcoming features and release candidates if you want to test early and share feedback.

Once downloaded and verified, follow the on-screen prompts to install. Internal module updates feature digest verification, atomic replacement, and automatic rollback on failure.

> [!TIP]
> **Manual Upgrades & Data Migration**: Fully exit the old version before replacing files and back up your `Data` directory. To migrate settings and history, copy the old `Data` folder into the new directory — never let two versions write to the same `Data` folder concurrently.

---

## 🛠️ Local Plugin Development

DotIsle features a lightweight, local **data-driven plugin system** that lets you push custom content to your desktop using any programming language:

1. Open **Plugins** in the Control Center sidebar and select a local folder containing a `manifest.json`.
2. `manifest.json` defines where your plugin appears (**Island**, **Overview**, or **Desktop**), while `state.json` supplies live values.
3. **API v1** provides four composable building blocks — `text`, `metric`, `progress`, and `divider` — with direct JSON field-path binding.

- 📖 [Plugin Development Guide](docs/PLUGIN-DEVELOPMENT.md) — Manifest schema, limits, installation, and rendering targets
- 💡 [Hello Example Plugin](examples/plugins/hello) — Sample manifest, state payload, and Python producer script
- ⚙️ [Core Module Guide](docs/CORE-MODULES.md) — Documentation for native internal modules

> Data producers run independently under your control. DotIsle periodically reads `state.json` to refresh views and **never** automatically executes scripts or DLLs inside plugin folders.

---

## 📋 Scope & Compatibility

| Area | Notes |
| :--- | :--- |
| **Music & Playback** | Media detection and seek controls depend on each player's version and system media interface. See [NETEASE-SEEKFIX.md](NETEASE-SEEKFIX.md) for player-specific progress notes. |
| **Messaging Alerts** | Clients that only update a tray badge without triggering taskbar flashing or Windows notifications may not be detected. Behavior can vary across client versions. |
| **Device Battery** | Requires readable battery reporting from Windows or the device driver; unavailable percentages are never fabricated. |
| **Weather** | Requires a configured city and internet access. Precipitation start/end times are forecasts subject to provider coverage and update intervals. |
| **Screen Time** | Tracks active usage only while DotIsle is running and does not backfill historical Windows usage. |
| **Materials & Performance** | Blur materials and frame pacing depend on Windows version, GPU drivers, DPI scaling, and system composition. Stable 120Hz is not guaranteed on all hardware. |

---

## 🏗️ Architecture & Building from Source

DotIsle is built with a **100% native, zero-WebView** stack:

- **Island & Desktop Widgets**: Rust · Win32 · Vello Hybrid · wgpu
- **Control Center**: Go · MyGo · Direct3D
- **Modular Core**: Lyrics, media, notifications, timers, and widgets run as dedicated native modules

### Building & Packaging

- **Recommended (CI)**: Use the repository's [Windows Release workflow](.github/workflows/windows-release.yml), which verifies versions and licenses, compiles Rust & Go targets, runs full regression and module rollback checks, and packages the installer, portable archive, OTA bundle, and source archive.
- **Local Build**: Use [tools/li-cargo.ps1](tools/li-cargo.ps1) for Rust targets; Control Center toolchain versions and dependencies are defined in [Go/settings-center/go.mod](Go/settings-center/go.mod).
- **Packaging**: Entry point is [build/package_release.py](build/package_release.py), with preflight checks in [build/package_preflight.py](build/package_preflight.py).

---

## ⚖️ Disclaimer, License & Feedback

- **Disclaimer**: Before first launch, please review and accept the [Disclaimer & Data Notice](docs/DISCLAIMER.md) (scroll to the bottom to enable acceptance). Consent is stored locally and will not prompt again across upgrades.
- **License**: Released under the [MIT License](LICENSE). Third-party and font notices are documented in [THIRD-PARTY-NOTICES.md](THIRD-PARTY-NOTICES.md), [FONT-NOTICE.md](FONT-NOTICE.md), and the [licenses/](licenses/) directory.
- **Feedback**: Submit bug reports or feature requests via [GitHub Issues](https://github.com/Heiamer/DotIsle/issues). Please include your **DotIsle version, Windows version, media player or device model, reproduction steps, and screenshots**, and remove any personal information before sharing logs.
