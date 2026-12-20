<div align="center">

<picture>
  <source media="(prefers-color-scheme: dark)" srcset="docs/brand/dotisle-wordmark-light.svg">
  <img src="docs/brand/dotisle-wordmark.svg" width="320" alt="点屿 · DotIsle">
</picture>

# 点屿 · DotIsle

**把音乐、专注、硬件遥测与日常提醒，轻放在桌面上的一座小岛。**

*Windows 10 / 11 · x64 · 纯 C++23 原生内核 + Go/MyGo 硬件控制中心 · 零 WebView*

<p>
  <a href="https://awesomemygo.dev/apps/dotisle"><img src="https://awesomemygo.dev/badge.svg" alt="Listed on Awesome MyGo"></a>
  <a href="https://github.com/Heiamer/DotIsle/releases/latest"><img src="https://img.shields.io/github/v/release/Heiamer/DotIsle?style=flat-square&color=111827&label=Release" alt="Latest Release"></a>
  <a href="https://github.com/Heiamer/DotIsle/releases/latest"><img src="https://img.shields.io/badge/Platform-Windows%2010%20%2F%2011%20x64-0ea5e9?style=flat-square" alt="Platform"></a>
  <a href="LICENSE"><img src="https://img.shields.io/github/license/Heiamer/DotIsle?style=flat-square&color=64748b" alt="MIT License"></a>
  <a href="https://afdian.com/a/Dotisle"><img src="https://img.shields.io/badge/%E7%88%B1%E5%8F%91%E7%94%B5-%E8%B5%9E%E5%8A%A9%E6%94%AF%E6%8C%81-946ce6?style=flat-square&logo=githubsponsors&logoColor=white" alt="爱发电赞助支持"></a>
</p>

<p>
  <a href="https://github.com/Heiamer/DotIsle/releases/latest"><strong>⬇️ 下载最新正式版</strong></a> &nbsp;·&nbsp;
  <a href="https://afdian.com/a/Dotisle"><strong>💖 爱发电赞助支持</strong></a> &nbsp;·&nbsp;
  <a href="CHANGELOG.md">更新日志</a> &nbsp;·&nbsp;
  <a href="https://github.com/Heiamer/DotIsle/issues">反馈问题</a> &nbsp;·&nbsp;
  <a href="docs/PLUGIN-DEVELOPMENT.md">插件开发指南</a>
</p>

<p>
  <strong>简体中文</strong> &nbsp;|&nbsp; <a href="README_EN.md">English</a>
</p>

</div>

> [!IMPORTANT]
> **💖 喜欢点屿？欢迎在爱发电请作者喝杯咖啡！**
> 点屿坚持 **100% 免费开源、无广告、零弹窗**，由个人开发者在业余时间持续迭代（V5.5.7 刚刚完成了纯 C++23 原生内核重写）。如果点屿每天都陪伴着你的桌面，欢迎前往 [**爱发电 · DotIsle 主页**](https://afdian.com/a/Dotisle) 发电支持，你的每一份鼓励都是持续更新的最大动力！

---

## ✨ V5.5.7 焕新亮点（C++23 原生重构）

**点屿（DotIsle）** 是一款专为 Windows 10 / 11 打造的超轻量原生桌面灵动岛与桌搭伴侣。从 **V5.5.7** 起，岛体渲染、动画物理、媒体歌词与桌面小组件引擎已全面完成 **纯 C++23 原生重写**，彻底摆脱旧运行时负担：

- **⚡ 纯 C++23 原生内核与极致低占用**：基于 Win32 + DirectComposition + Direct2D + DirectWrite + HLSL 自定义着色器构建，零 WebView、零 Electron、零冗余依赖；内置空闲帧率自动降级（静止 `EventDriven` 零空转）与显存主动回收，常驻桌面几乎感受不到资源开销。
- **🌊 8 轴解析式弹簧物理 & 自由曲率视觉**：全链路连续可打断的弹簧形变引擎，无论是右键收起成顶部蓝条 / 迷你胶囊、左键点击蓝条一气呵成展开大卡片，还是胶囊左右滑动切卡，均具备丝滑顺畅的物理回弹；展开卡片与弹窗统一采用 G2 连续自由曲率超椭圆（Squircle）与精调深色烟熏水晶光学材质。
- **📊 全新常驻自由拼接长条（Strip）**：空闲待机不再单调——支持将 **时间日期、CPU（占用 + 频率）、GPU（占用 + 显存）、内存（占用 + 已用容量）、实时网速、按需磁盘读写、本机电量、在线无线外设、麦克风一键静音、多环 AI 额度、待办与置顶图钉** 自由开关与排序拼接为双行精致彩色进度环长条；支持窗口最大化自动降透明、按需采样零空转与右侧双活动卫星岛。
- **🧩 42 款全新网格桌面小组件**：按严格半格几何网格全面重构桌面小组件系统（纯黑曜石 / 纯白极简两档哑光表面，零糊屏），内置核心文字锐化渲染补丁与控制中心预览隐私隔离，涵盖效率日程、音乐桌搭与硬件监控三大类别共 42 款实用组件。
- **🔄 原生 Win32 更新器 & 独立控制中心**：全新 C++23 原生更新器支持 **GitHub / GitCode** 双公开渠道与 SHA-256 原子校验回滚；控制中心基于 Go/MyGo Direct3D 11 硬件渲染，侧边栏底部内置快捷赞助入口与运行状态指示。

---

## 🧩 核心功能

| 模块 | 能力说明 |
| :--- | :--- |
| **🎵 音乐与实时歌词** | 展示歌曲封面、实时原文与翻译歌词、真实播放来源应用图标，支持超长歌词居中滚动、逐字高亮、封面莫奈取色、本地 LRC 与多源歌词匹配，以及追光进度条拖动、切歌与音频输出切换；在缺失 `Windows.Media.Control`（SMTC）的精简版 Windows 镜像上可自动降级至网易云（原生/UIA/可选 CDP `--remote-debugging-port=9223`）、QQ 音乐本地通道及常见桌面播放器窗口标题采集。 |
| **📊 常驻自由拼接长条** | 待机常驻状态支持双行精致彩色进度环自由拼接，覆盖时钟、CPU 频率、GPU 显存、内存容量、实时网速、按需磁盘读写、本机电量（台式机自动隐藏）、真实在线蓝牙外设电量、麦克风占用检测与一键静音、AI 额度环与置顶防降透明图钉。 |
| **⏱️ 专注与计时** | 内置番茄钟、倒计时、秒表与自定义多阶段流程模板，支持暂停、恢复及多项目并发，岛体与卫星岛实时呈现当前计时进度。 |
| **✅ 待办与日常提醒** | 支持在岛体或控制中心快速新建、勾选完成、延后与管理待办事项，设定日期与时间提醒；扩展中提供喝水提醒与久坐提醒。 |
| **🔔 设备与系统通知** | 统一收纳无线设备连接提示、低电量提醒、验证码弹窗（支持一键复制）、音量/麦克风/触控板系统状态胶囊及桌面消息通知；严格校验蓝牙真实在线连接状态，杜绝离线设备误报。 |
| **🖼️ 42 款桌面小组件** | 严格统一的 `2×2 / 4×2 / 4×4` 网格规范，提供时钟、日历、世界时钟、倒计时、番茄钟、习惯打卡、喝水目标、音频/亮度纤细双滑块、AI 额度、实时网速、CPU/GPU/磁盘性能探针、无线电量、白噪音、剪贴板、快捷启动等 42 款组件，支持叠放与跨屏自由摆放。 |
| **🎛️ 统一硬件控制中心** | 概览页聚合音乐、用机时长、今日待办、专注计时、日历与设备状态；提供外观材质、布局编辑器、常驻与待机配置、全屏自动隐藏、新手引导与更新管理。 |

---

## 🚀 快速开始

前往 [**GitHub Releases 最新正式版**](https://github.com/Heiamer/DotIsle/releases/latest) 下载点屿（亦提供 GitCode 国内镜像源加速下载）。

### 发行包说明

| 文件 | 用途 |
| :--- | :--- |
| `DotIsle-<版本>-Setup.exe` | **安装版**：标准安装向导、开始菜单快捷方式、开机自启与卸载入口。 |
| `DotIsle-<版本>-Portable.7z` | **便携版 / 主 OTA 包**：使用 7-Zip 等工具完整解压至有写入权限的目录，双击 `LyricIsland.exe` 即可运行。 |
| `LyricIsland-<版本>-Portable.zip` | **兼容便携包**：面向 Windows 自带解压与旧版本更新器的兼容 ZIP 归档。 |
| `DotIsle-<版本>-Source.zip` | **源码包**：对应发行版本的完整源码与资源归档。 |
| `DotIsle-<版本>-SHA256.txt` | **校验清单**：所有发行文件的 SHA-256 哈希校验值。 |

使用 GitHub CLI 验证任意发行包的 SLSA 构建溯源（Provenance）：

```powershell
gh attestation verify <file> --repo Heiamer/DotIsle
```

### 上手步骤

1. **安装或解压**：运行安装程序，或将便携包完整解压至可写目录（切勿在压缩包内直接双击运行）。
2. **启动应用**：运行 `LyricIsland.exe`，首次启动阅读并同意免责声明后将自动展示新手引导，之后即可通过系统托盘图标随时打开控制中心。
3. **自由定制**：进入 **控制中心 → 灵动岛 → 常驻与待机** 自由勾选并排序你的顶部状态长条；进入 **桌面组件** 挑选喜欢的组件添加到桌面。

> [!NOTE]
> 运行发行包**无需**安装任何额外的 C++ / Go / Python / .NET 运行时。完整运行时包含 6 个核心原生二进制文件：`LyricIsland.exe`、`DotIsle.Center.Native.exe`（默认 C++23 原生控制中心）、`LyricIsland.Center.exe`（Go/MyGo 兼容回退入口，可通过 `--legacy-center` 或 `DOTISLE_LEGACY_CENTER=1` 切换）、`DotIsle.Updater.exe`、`dotisle_core.dll`、`dotisle_desktop.dll`。请保留程序同级目录下的所有 DLL 与 `Assets/` 资源目录。

---

## 🔄 更新与多源镜像

在 **控制中心 → 设置 → 关于与更新** 中可以一键检查更新并切换更新渠道：

- **公开渠道**：支持 **GitHub** 与 **GitCode** 双公开渠道，国内网络也能高速拉取更新；
- **通道选择**：支持 **正式版（Stable）** 与 **测试版（Beta）**；
- **安全机制**：原生 `DotIsle.Updater.exe` 内置 SHA-256 摘要校验、同目录精准停进程、原子替换与失败自动回滚保护。

> [!TIP]
> **从旧版（5.5.6 及以前）手动升级**：请先从系统托盘完全退出旧版本，备份原目录中的 `Data` 文件夹，再将新版文件解压覆盖（或直接全新目录运行后拷入 `Data` 文件夹），切勿让两个版本同时读写同一份数据目录。

---

## 🏗️ 技术架构与源码构建

点屿坚持 **100% 全原生渲染、零 WebView 架构**：

- **灵动岛内核、渲染与桌面小组件桥**：`C++23` · Win32 · DirectComposition · Direct2D · DirectWrite · HLSL (`Cpp/island-core`)
- **原生 OTA 更新器**：`C++23` · Win32 · Direct2D (`DotIsle.Updater.exe`)
- **统一控制中心**：`Go` · MyGo · Direct3D 11 硬件渲染 (`Go/settings-center`)

### 本地构建与 E2E 验收

```powershell
# 1. 编译 C++23 核心库、桌面组件桥、更新器并运行 4/4 CTest 回归测试
cmake -S Cpp/island-core -B Cpp/island-core/build-native -G "Visual Studio 17 2022" -A x64
cmake --build Cpp/island-core/build-native --config Release --target LyricIsland DotIsle.Updater dotisle_core dotisle_desktop lyrics_test activity_test persistent_test
ctest --test-dir Cpp/island-core/build-native -C Release --output-on-failure

# 2. 编译 Go/MyGo 硬件渲染控制中心（必须通过 build.cmd，严禁裸 go build）
cmd /c "cd /d Go\settings-center && build.cmd"

# 3. 组装运行时并执行 C++ 3.0 全链路 E2E 门禁验收
cmake --install Cpp/island-core/build-native --config Release --prefix publish/DotIsle-5.5.7
Copy-Item Go/settings-center/LyricIsland.Center.exe publish/DotIsle-5.5.7/LyricIsland.Center.exe -Force
python build/e2e_cpp_release.py --repo . --version 5.5.7 --runtime publish/DotIsle-5.5.7 --report validation/e2e-report.json
```

- **CI 自动化发布**：仓库内置 [Windows C++ 3.0 三源镜像发布工作流](.github/workflows/windows-cpp-release.yml)，自动完成 C++23 与 Go 构建、CTest & Go 全量测试、E2E 门禁验收，并按惯例同步发布至 **GitHub + GitCode + Gitee** 三源镜像。

---

## 💖 支持与赞助

点屿是一个完全独立维护的开源桌面项目。如果它让你的 Windows 桌面变得更好看、更高效，欢迎通过以下方式支持开发：

- **☕ 爱发电赞助**：[**https://afdian.com/a/Dotisle**](https://afdian.com/a/Dotisle) — 你的支持将直接用于持续功能研发、测试环境与分发维护！
- **⭐ 点亮 Star**：点击页面右上角 **Star**，或分享给同样喜欢桌面美化的朋友。

### 🏆 赞助者名单

感谢以下朋友在爱发电的发电支持，你们的鼓励是点屿持续更新的最大动力！

| 赞助者 |
| :--- |
| 💖 爱发电用户_cd84b |

---

## ⚖️ 免责声明、许可与反馈

- **免责声明**：首次正常启动前须阅读并同意 [免责声明与数据说明](docs/DISCLAIMER.md)。同意状态仅保存在本机，后续启动与升级不会重复打扰。
- **开源许可**：本项目基于 [MIT License](LICENSE) 开源。第三方组件与字体授权声明见 [THIRD-PARTY-NOTICES.md](THIRD-PARTY-NOTICES.md)、[FONT-NOTICE.md](FONT-NOTICE.md) 及 [licenses/](licenses/) 目录。
- **问题反馈**：欢迎在 [GitHub Issues](https://github.com/Heiamer/DotIsle/issues) 提交建议或缺陷报告。反馈时请附上**点屿版本、Windows 版本、复现步骤与截图**，分享日志前请注意清除个人隐私信息。
