# 第三方组件与许可

本文件对应 **点屿 DotIsle 6.0.0**（纯 C++23 原生内核 + Skia/Yoga 布局渲染引擎 + Go/MyGo 硬件加速控制中心）随附及引用的第三方组件。项目自有源码采用 MIT 许可，见根目录 [LICENSE](LICENSE)，Copyright (c) 2026 Heiamer；以下依赖分别遵循其各自原始许可。

> 注：点屿自 v5.5.7 起已全面切换为纯 C++23 + Go/MyGo 原生架构，不再包含或分发旧版 Rust / Cargo / Vello / wgpu / GPUI / `e_sqlite3.dll` 依赖，相关历史许可证已同步清理。

---

## 1. Skia 与 Yoga（灵动岛与桌面小组件核心绘制与布局引擎）

- **Skia m151**：灵动岛与桌面小组件采用 Skia m151 静态库绘制，预编译来源为 `https://github.com/aseprite/skia/releases/tag/m151-a90155cff0`。采用 BSD 3-Clause 许可，全文见 `licenses/Skia-BSD.txt`；随之静态链接的 libpng 与 zlib 分别遵循 libpng 与 zlib 许可。
- **Yoga**：弹性声明式布局引擎位于 `Cpp/island-core/third_party/yoga`，采用 MIT 许可，Copyright (c) Facebook, Inc. and its affiliates，全文见 `licenses/Yoga-MIT.txt`。

## 2. Go 原生硬件渲染控制中心

控制中心（`Go/settings-center`）采用 Go 1.27 与以下直接及间接开源依赖（锁定版本见 `Go/settings-center/go.mod`，完整许可全文均保存在 `licenses/Go/`）：

- `github.com/egoist/mygo` v1.0.0-beta.16 — `licenses/Go/github.com-egoist-mygo.txt`
- **ELY-Open-Source/CrychicUI**（MIT，`https://github.com/ELY-Open-Source/CrychicUI`，Copyright (c) 2026 CrychicUI contributors）：控制中心部分组件视觉规范、微交互与动效曲线参考并采用 CrychicUI 设计体系，完整许可全文见 `licenses/CrychicUI-MIT.txt`
- `github.com/ebitengine/purego` v0.11.1 — `licenses/Go/github.com-ebitengine-purego.txt`
- `github.com/go-text/typesetting` v0.3.5 — `licenses/Go/github.com-go-text-typesetting.txt`
- `github.com/emersion/go-imap/v2` v2.0.0-beta.8（MIT）— `licenses/Go/emersion-go-imap-MIT.txt`
- `github.com/emersion/go-message` v0.18.2（MIT）— `licenses/Go/emersion-go-message-MIT.txt`
- `github.com/emersion/go-sasl` v0.0.0-20241020182733-b788ff22d5a6（MIT）— `licenses/Go/emersion-go-sasl-MIT.txt`
- `go.yaml.in/yaml/v3` v3.0.5 — `licenses/Go/go.yaml.in-yaml-v3.txt`
- `github.com/cloudflare/circl` v1.6.2（BSD-3-Clause）— `licenses/Go/github.com-cloudflare-circl.txt`
- `golang.org/x/crypto` v0.57.0（BSD-3-Clause）— `licenses/Go/golang.org-x-crypto.txt`
- `golang.org/x/image` v0.46.0 — `licenses/Go/golang.org-x-image.txt`
- `golang.org/x/net` v0.59.0 — `licenses/Go/golang.org-x-net.txt`
- `golang.org/x/sys` v0.50.0 — `licenses/Go/golang.org-x-sys.txt`
- `golang.org/x/text` v0.43.0 — `licenses/Go/golang.org-x-text.txt`

## 3. 在线歌词与 QQ 逐字歌词解码器

- **H0308/taskbar-lyrics-displayer**（Apache-2.0，提交 `3fae9287dfb0636fc19a0df2587a1a59a54cf9bb`）：在线歌词获取顺序、匹配与搜索词变体、歌词解析、翻译/音译附着及 SMTC 自动会话选择策略参考并原生移植至 C++23 / Go 实现。许可全文与修改声明见 `licenses/Lyrics-Apache-2.0.txt` 与 `licenses/Lyrics-Upstream-NOTICE.txt`。
- **SuJiKiNen/LyricDecoder**（MIT，提交 `36fc1eaf31f8ef14a23de6f9f1427ce04178a900`）：采用 `QQMusicDES/des.c` 与 `des.h`，Copyright (c) 2019 SuJiKiNen（保留原文件头 Brad Conte、wangqr 声明），修正两个左移表达式为无符号类型以避免有符号溢出。源码位于 `Cpp/island-core/third_party/qq-lyric-codec`，完整许可见 `licenses/qq-lyric-codec-MIT.txt`。

## 4. BrimDeck 额度采集、媒体会话与上岛交互参考（Apache-2.0）

来源：`https://github.com/MoFeng2223/BrimDeck`（Apache-2.0，基线提交 `d3215210e2f337c93784e862bea9830754030819` 及后续公开版本）。

- AI 额度多来源解析模型、本机记录读取与浏览器/会话媒体防抖逻辑已使用 C++23 / Go 原生重构于 `Cpp/island-core/src/ai_quota*.cpp`、`Cpp/island-core/src/media.cpp` 与 `Go/settings-center/ui/quota_*.go`；
- 点屿 6.0 新增的 AI Agent 会话状态胶囊展示、岛上审批交互以及新邮件正文摘要上岛均借鉴其公开交互设计并独立用 C++23/Go 实现；
- 不分发 BrimDeck 二进制文件或 .NET 运行时，已加入 Windows DPAPI 凭据加密绑定与严格 HTTPS / SSRF 防护。许可全文与变更声明见 `licenses/BrimDeck-Apache-2.0.txt` 与 `licenses/BrimDeck-NOTICE.txt`。

## 5. DesktopToast 与 Windows 通知监听

- **PepsiColaya/desktop-toast**（MIT，提交 `467b66ab6a31aa6db26e86b97f638512eb4e5604`，Copyright (c) 2026 DesktopToast contributors）：Windows `UserNotificationListener` 读取、Toast 文本提取、启动基线与短期去重设计移植至 C++23 原生模块 `Cpp/island-core/src/notifications.cpp`，完整许可见 `licenses/DesktopToast-MIT.txt`。
- 通知数据库读取仅按需动态加载 Windows 系统自带的 `winsqlite3.dll` 并以只读方式打开，不随包捆绑第三方 SQLite 二进制。

## 6. AndroidX Material 3 Motion（弹簧物理参数）

弹簧物理阻尼与刚度参数采用 AndroidX Material 3 的 `ExpressiveMotionTokens` / `StandardMotionTokens`（v0_14_0），Copyright 2024 The Android Open Source Project，Apache License 2.0。求解器为点屿原生 C++23 实现，许可全文见 `licenses/AndroidX-Motion/Apache-2.0.txt`。

## 7. QuotaView Windows 快捷问答（历史 MIT 版本）

来源：`Duoasa/QuotaView` `v0.8.3-win.13`（提交 `7c163500afb7a75ce6fe48e54664abe83d038870`，MIT 许可）。仅参考该历史 MIT 版本的会话跟随与结构化问答协议，未引入其资源、运行时或后续 GPL-3.0-only 分支代码。完整许可见 `licenses/QuotaView-Windows-MIT.txt`。

## 8. 智能邮箱（IMAP 收信与原生 TLS SMTP 发信）

- IMAP 收信与邮件体解析基于 MIT 许可的 `emersion/go-imap/v2`、`emersion/go-message`、`emersion/go-sasl`（见第 2 节 `licenses/Go/`）与 `golang.org/x/net`；
- 6.0 升级的发信与一键回复功能完全基于 Go 标准库 `net/smtp` + `crypto/tls` 原生实现，零额外外部依赖；
- 邮箱配置向导与新邮件上岛摘要交互参考公开社区实践并完全独立实现，不包含、不链接任何 GPL 第三方源码。

## 9. 随包字体与开源图标

### 随包字体（`Assets/Fonts/`）
- **Google Sans Flex**（SIL OFL 1.1，Copyright 2025 Google LLC）— `licenses/GoogleSansFlex-OFL.txt`
- **Noto Sans SC / Noto Sans JP / Noto Serif SC**（SIL OFL 1.1，Copyright 2014–2021 Adobe / Google）— `licenses/NotoSansSC-OFL.txt`、`licenses/NotoSansJP-OFL.txt`、`licenses/NotoSerifSC-OFL.txt`
- **Source Serif 4**（SIL OFL 1.1）— `licenses/SourceSerif4-OFL.txt`
- **Space Grotesk / Space Mono / Doto**（SIL OFL 1.1，Google Fonts）— `licenses/spacegrotesk-OFL.txt`、`licenses/spacemono-OFL.txt`、`licenses/doto-OFL.txt`
- **Fusion Pixel 12px Proportional zh-Hans**（SIL OFL 1.1，`https://github.com/TakWolf/fusion-pixel-font`）— `licenses/FusionPixel/OFL.txt`
- 字体使用细则见 `FONT-NOTICE.md`。

### 图标库
- **Material Symbols Rounded**（Apache-2.0，Google，`https://github.com/google/material-design-icons`）— `licenses/MaterialSymbols-Apache-2.0.txt`
- **Lobe Icons**（MIT，`@lobehub/icons-static-png` 2.13.0，Copyright (c) 2023 LobeHub）— `licenses/LobeIcons-MIT.txt`
- 播放主题运输控制图标（`Assets/TransportIcons/`）使用 Material Symbols Rounded（Apache-2.0）、Tabler Icons（MIT）、Phosphor Icons（MIT）、Lucide（ISC）、Bootstrap Icons（MIT）、Remix Icon（Apache-2.0）、Feather（MIT）、Heroicons（MIT），逐主题对照见 `Assets/TransportIcons/NOTICE.md`。

## 10. 安装向导与天气公开数据

- **Inno Setup**：Windows 安装程序向导编译工具，许可见 `licenses/Inno-Setup-License.txt`。
- **天气数据署名**（仅在用户配置城市后请求并本地缓存）：
  - [Open-Meteo](https://open-meteo.com/)（CC BY 4.0，非商业用途免费接口）
  - [MET Norway](https://api.met.no/) Locationforecast（CC BY 4.0）
  - [DWD / Bright Sky](https://brightsky.dev/)（DWD 数据 CC BY 4.0，Bright Sky 程序 MIT）
  - [wttr.in](https://github.com/chubin/wttr.in)（程序 Apache-2.0，公共天气服务）
  - [7Timer!](https://www.7timer.info/doc.php?lang=en)（非商业免费气象样本，低优先级后备）
  - [QQ 天气](https://tianqi.qq.com/) 与 [今日头条天气](https://www.toutiao.com/)（公开网页接口，仅保留来源名称，不使用任何第三方应用私钥）
