<div align="center">

<picture>
  <source media="(prefers-color-scheme: dark)" srcset="docs/brand/dotisle-wordmark-light.svg">
  <img src="docs/brand/dotisle-wordmark.svg" width="320" alt="DotIsle">
</picture>

# DotIsle

**Music, focus, live hardware telemetry, and daily reminders — resting lightly as an island on your Windows desktop.**

*Windows 10 / 11 · x64 · Pure C++23 Native Core & Native Control Center · Zero WebView*

<p>
  <a href="https://github.com/Heiamer/DotIsle/releases/latest"><img src="https://img.shields.io/github/v/release/Heiamer/DotIsle?style=flat-square&color=111827&label=Release" alt="Latest Release"></a>
  <a href="https://github.com/Heiamer/DotIsle/releases/latest"><img src="https://img.shields.io/badge/Platform-Windows%2010%20%2F%2011%20x64-0ea5e9?style=flat-square" alt="Platform"></a>
  <a href="LICENSE"><img src="https://img.shields.io/github/license/Heiamer/DotIsle?style=flat-square&color=64748b" alt="MIT License"></a>
</p>

<p>
  <a href="https://github.com/Heiamer/DotIsle/releases/latest"><strong>⬇️ Download Latest Release</strong></a> &nbsp;·&nbsp;
  <a href="CHANGELOG.md">Changelog</a> &nbsp;·&nbsp;
  <a href="https://github.com/Heiamer/DotIsle/issues">Issues</a> &nbsp;·&nbsp;
  <a href="docs/PLUGIN-DEVELOPMENT_EN.md">Plugin Development Guide</a>
</p>

<p>
  <a href="README.md">简体中文</a> &nbsp;|&nbsp; <strong>English</strong>
</p>

</div>

> [!IMPORTANT]
> **💖 Enjoying DotIsle? A Star is the best support!**
> DotIsle is **100% free, open-source, ad-free, and built independently** (with V5.5.7 freshly rewritten in pure native C++23). If DotIsle makes your Windows desktop cleaner and smarter every day, feel free to star the repo and share it with friends!

---

## ✨ What's New in V5.5.7 (Pure C++23 Native Rewrite)

**DotIsle** is a lightweight native desktop island and widget companion for Windows 10 / 11. Starting with **V5.5.7**, the island core, physics engine, media/lyrics pipeline, desktop widget bridge, and standalone updater have been **completely rewritten in pure C++23**:

- **⚡ Pure C++23 Native Core & Ultra-Low Footprint**: Built directly on Win32 + DirectComposition + Direct2D + DirectWrite + custom HLSL shaders with zero WebView, zero Electron, and zero extra runtime dependencies. Automatic idle pacing (`EventDriven` at rest) and DXGI GPU memory trimming keep background usage minimal.
- **🌊 8-Axis Analytical Spring Physics & Squircle Geometry**: Interruptible $C^1$-continuous spring morphing across every transition — right-click to tuck into a top blue strip or mini capsule, left-click the strip to expand directly into a full card, or swipe horizontally to switch active cards. Expanded cards and popups feature G2-continuous squircles and smoked-crystal optical surfaces.
- **📊 Modular Persistent Status Strip**: Turn idle standby into a customizable dual-row status strip with 20×20 colored progress rings and tabular numerals — freely toggle and reorder **Clock & Date, CPU (usage + GHz), GPU (usage + VRAM), Memory (usage + GiB), Live Network Speed, On-Demand Disk I/O, Host Battery, Live Bluetooth Device Battery, One-Click Mic Mute, Multi-Ring AI Quota, Todos, and Pin-to-Stay-Opaque**. Includes automatic dimming when a window is maximized on the same monitor, plus a redesigned dual-ring telemetry satellite icon.
- **🧩 42 Redesigned Grid Desktop Widgets**: Rebuilt on a strict half-cell grid (`2×2 / 4×2 / 4×4`) with pure Obsidian Dark and Minimal Light matte surfaces, a custom crisp font-rendering patch, and privacy-safe gallery previews.
- **🔄 Native Win32 Updater & Native Control Center**: Brand-new C++23 `DotIsle.Updater.exe` supporting **GitHub / GitCode** channels with SHA-256 verification and automatic rollback, paired with the pure C++23 native Control Center (`DotIsle.Center.Native.exe`).

---

## 🧩 Core Features

| Module | Highlights |
| :--- | :--- |
| **🎵 Music & Live Lyrics** | Album artwork, synced original & translated lyrics, real playback source app icon, smooth marquee scrolling, word-level highlight, cover-based Monet tinting, local LRC & multi-source lyrics, comet-glow seek bar, and audio output switching. |
| **📊 Persistent Status Strip** | Customizable dual-row telemetry strip with on-demand sampling: CPU usage & frequency, GPU usage & VRAM, RAM usage & GiB, upload/download speed, on-demand disk R/W, host battery (auto-hidden on desktops), live connected Bluetooth batteries, one-click microphone mute, AI quota rings, and pin button. |
| **⏱️ Focus & Timers** | Built-in Pomodoro, countdown, stopwatch, and multi-stage routines with concurrent tracking across the island and satellite. |
| **✅ Todos & Daily Reminders** | Quick create, complete, snooze, and schedule todos from the island or control center, plus optional hydration and posture reminders. |
| **🔔 Devices & System Notifications** | Unified compact capsules for wireless device connections, low-battery alerts, one-click OTP copy, volume/mic/touchpad OSD, and desktop notifications — with strict live Bluetooth connectivity checks to eliminate stale offline devices. |
| **🖼️ 42 Desktop Widgets** | Unified `2×2 / 4×2 / 4×4` grid widgets covering clocks, world clock, calendars, countdowns, year progress, Pomodoro, habit tracker, hydration goal, slim audio/brightness sliders, white noise, clipboard, quick shortcuts, AI quota, network speed, CPU/GPU/RAM/disk monitors, wireless batteries, and uptime. |
| **🎛️ Unified Control Center** | Overview dashboard combining music, screen time, todos, focus timer, calendar, and device status; includes appearance/material tuning, layout editor, persistent strip manager, fullscreen auto-hide, interactive onboarding tutorial, and update manager. |

---

## 🚀 Quick Start

Download the latest build from [**GitHub Releases**](https://github.com/Heiamer/DotIsle/releases/latest) (GitCode mirror is also available for fast downloads in China).

### Release Packages

| File | Description |
| :--- | :--- |
| `DotIsle-<version>-Setup.exe` | **Installer**: Standard Windows installer with Start Menu shortcuts and clean upgrade support. |
| `DotIsle-<version>-Portable.7z` | **Portable / Primary OTA**: Extract completely to a writable folder using 7-Zip and run `LyricIsland.exe`. |
| `LyricIsland-<version>-Portable.zip` | **Compat Portable**: Standard ZIP archive compatible with Windows Explorer and legacy updaters. |
| `DotIsle-<version>-Source.zip` | **Source Archive**: Complete source snapshot matching the release tag. |
| `DotIsle-<version>-SHA256.txt` | **Checksums**: SHA-256 verification manifest for all release files. |

Verify the SLSA build provenance of any downloaded release asset using the GitHub CLI:

```powershell
gh attestation verify <file> --repo Heiamer/DotIsle
```

> [!NOTE]
> No external C++, Go, Python, or .NET runtime is required. The clean runtime consists of 6 native binaries: `LyricIsland.exe`, `DotIsle.Center.Native.exe` (pure C++23 native control center), `LyricIsland.Center.exe` (headless `--lyrics-worker` + lightweight forwarding shim to `DotIsle.Center.Native.exe`), `DotIsle.Updater.exe`, `dotisle_core.dll`, and `dotisle_desktop.dll`.

---

## 🏗️ Architecture & Building from Source

- **Island Core, Rendering & Desktop Widget Bridge**: `C++23` · Win32 · DirectComposition · Direct2D · DirectWrite · HLSL (`Cpp/island-core`)
- **Native OTA Updater**: `C++23` · Win32 · Direct2D (`DotIsle.Updater.exe`)
- **Native Control Center**: `C++23` · Win32 · Direct2D / DirectWrite (`Cpp/control-center`)
- **Online Lyrics Worker & Forwarding Shim**: Headless `Go` `--lyrics-worker` + lightweight `DotIsle.Center.Native.exe` shim (`Go/settings-center`)

```powershell
# 1. Build C++23 core, desktop bridge, updater and run 4/4 CTest suite
cmake -S Cpp/island-core -B Cpp/island-core/build-native -A x64
cmake --build Cpp/island-core/build-native --config Release --target LyricIsland DotIsle.Updater dotisle_core dotisle_desktop lyrics_test activity_test persistent_test
ctest --test-dir Cpp/island-core/build-native -C Release --output-on-failure

# 2. Build Go headless lyrics worker & forwarding shim
cmd /c "cd /d Go\settings-center && build.cmd"

# 3. Assemble runtime and run C++ 3.0 E2E acceptance gate
cmake --install Cpp/island-core/build-native --config Release --prefix publish/DotIsle-5.5.7
Copy-Item Go/settings-center/LyricIsland.Center.exe publish/DotIsle-5.5.7/LyricIsland.Center.exe -Force
python build/e2e_cpp_release.py --repo . --version 5.5.7 --runtime publish/DotIsle-5.5.7 --report validation/e2e-report.json
```

- **Automated Three-Mirror CI**: [.github/workflows/windows-cpp-release.yml](.github/workflows/windows-cpp-release.yml) builds, tests, runs full E2E checks, and publishes to **GitHub, GitCode, and Gitee**.

---

## 💖 Sponsor & Support

- **⭐ Star this repo** on GitHub if DotIsle brightens your desktop.
- **☕ Tip / Sponsor**: Scan either QR code below via **WeChat Appreciation** or **Alipay** to support ongoing development.

> 💬 **Please include your ID in the transfer note so we can add your ID to the sponsor list.**

| WeChat Appreciation | Alipay |
| :---: | :---: |
| <img src="docs/sponsor/wechat.jpg" alt="WeChat Appreciation QR" width="240" /> | <img src="docs/sponsor/alipay.jpg" alt="Alipay QR" width="240" /> |

### 🏆 Sponsors

Thank you to our sponsors for supporting DotIsle's continued development!

| Sponsor |
| :--- |
| 💖 爱发电用户_cd84b |

---

## ⚖️ License & Feedback

- Licensed under the [MIT License](LICENSE). Third-party notices and font licenses are available in [THIRD-PARTY-NOTICES.md](THIRD-PARTY-NOTICES.md), [FONT-NOTICE.md](FONT-NOTICE.md), and [licenses/](licenses/).
- Report bugs or suggest features via [GitHub Issues](https://github.com/Heiamer/DotIsle/issues).
