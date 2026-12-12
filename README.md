<div align="center">

<picture>
  <source media="(prefers-color-scheme: dark)" srcset="docs/brand/dotisle-wordmark-light.svg">
  <img src="docs/brand/dotisle-wordmark.svg" width="320" alt="点屿 · DotIsle">
</picture>

# 点屿 · DotIsle

**把音乐、专注与日常提醒，轻放在桌面上的一座小岛。**

*Windows 10 / 11 · x64 · 原生桌面应用 · 零 WebView*

<p>
  <a href="https://awesomemygo.dev/apps/dotisle"><img src="https://awesomemygo.dev/badge.svg" alt="Listed on Awesome MyGo"></a>
  <a href="https://github.com/Heiamer/DotIsle/releases/latest"><img src="https://img.shields.io/github/v/release/Heiamer/DotIsle?style=flat-square&color=111827&label=Release" alt="Latest Release"></a>
  <a href="https://github.com/Heiamer/DotIsle/releases/latest"><img src="https://img.shields.io/badge/Platform-Windows%2010%20%2F%2011%20x64-0ea5e9?style=flat-square" alt="Platform"></a>
  <a href="LICENSE"><img src="https://img.shields.io/github/license/Heiamer/DotIsle?style=flat-square&color=64748b" alt="MIT License"></a>
</p>

<p>
  <a href="https://github.com/Heiamer/DotIsle/releases/latest"><strong>下载正式版</strong></a> ·
  <a href="release-notes/DotIsle-5.5.6-Notes.md">发行说明</a> ·
  <a href="CHANGELOG.md">更新日志</a> ·
  <a href="https://github.com/Heiamer/DotIsle/issues">反馈问题</a>
</p>

<p>
  <strong>简体中文</strong> &nbsp;|&nbsp; <a href="README_EN.md">English</a>
</p>

</div>

---

## ✨ 概览

**点屿（DotIsle）** 是一款专为 Windows 10 / 11 打造的轻量级原生桌面伴侣。它将桌面顶部胶囊岛体、统一控制中心与可自由摆放的桌面小组件融为一体，把实时歌词、播放控制、专注计时、待办提醒与设备状态收拢在手边，不打断你的主工作流。

- **V5.5 视觉与交互升级**：引入三档尺寸体系（收起胶囊、中号活动卡、大号展开卡）与深色烟熏水晶光学材质，配合平滑弹簧动效与等宽数字排版，保证浅色与深色背景下的清晰可读性。
- **统一原生控制中心**：音乐、日历、用机时长、专注与待办汇聚于同一概览。支持卡片视图与滚动视图，自由增删组件、调整排列与缩放尺寸；左侧毛玻璃导航栏平时自动收起，专注内容本身。
- **按需启用、克制打扰**：各项提醒、光效、动态取色（Beta）与扩展模块均可独立开关，不需要的功能不会占据你的桌面与系统资源。

> 最新发行详情与变更记录，请参阅 [V5.5.6 发行说明](release-notes/DotIsle-5.5.6-Notes.md) 与 [CHANGELOG.md](CHANGELOG.md)。

---

## 🧩 核心功能

| 模块 | 能力说明 |
| :--- | :--- |
| **🎵 音乐与实时歌词** | 展示歌曲封面、实时原文与翻译歌词，支持超长歌词平滑滚动、逐字高亮及本地 LRC 歌词匹配。提供播放/暂停、切歌、追光进度调节、音频输出切换与音量滚轮微调。 |
| **⏱️ 专注与计时** | 内置番茄钟（凝光进度环）、倒计时、秒表与自定义多阶段流程模板，支持暂停、恢复及多项目并发，岛体实时呈现当前计时状态。 |
| **✅ 待办与日常提醒** | 支持新建、编辑、完成与撤销待办事项，设定日期与时间提醒，也可随时记录轻量便签；扩展中还提供喝水提醒与久坐提醒。 |
| **🔔 设备与系统通知** | 将无线设备连接、低电量提示、验证码弹窗（支持一键复制）、天气预报及桌面消息提醒统一收纳至岛体。聊天通知遵循严格隐私边界：需隐私确认的通讯软件提醒默认关闭，阅读提示并确认后仅通过任务栏闪烁提示新消息，不读取正文；支持系统通知的客户端可直接展示通知摘要。 |
| **🖼️ 桌面小组件** | 内置时钟、日历、待办、专注、音乐、天气、便签、无线设备电量、日程倒计时、用机时长与应用文件夹等组件，支持搜索预览与跨显示器自由摆放。 |
| **🎛️ 控制中心与外观** | 提供明暗主题、背景材质、动效偏好与动态取色（Beta，默认关闭，开启后随封面或指定色调呈现低饱和浅彩）等细粒度设置。 |
| **🧱 扩展与插件积木** | 在「扩展管理」中按需启停 AI 额度监测、邮箱验证、健康提醒与小组件系统；也可通过本地插件将自定义文字、数值与进度接入岛体、概览与桌面。 |

---

## 🚀 快速开始

前往 [**最新正式版 (Releases)**](https://github.com/Heiamer/DotIsle/releases/latest) 下载点屿。旧版本用户建议升级至 5.2.5 及以上版本；若应用内更新不可用，可直接下载完整包覆盖升级。

### 发行包说明

| 文件 | 用途 |
| :--- | :--- |
| `DotIsle-<版本>-Setup.exe` | **安装版**：提供标准安装向导、开始菜单快捷方式与卸载入口。 |
| `DotIsle-<版本>-Portable.7z` | **便携版**：使用支持 7z 的解压工具完整解压至有写入权限的目录后，运行 `LyricIsland.exe`。 |
| `DotIsle-<版本>-Source.zip` | **源码包**：对应发行版本的完整源码与资源归档。 |
| `DotIsle-<版本>-SHA256.txt` | **校验清单**：所有发行文件的 SHA-256 哈希校验值。 |

### 上手步骤

1. **安装或解压**：运行安装程序，或将便携包完整解压至可写目录（切勿在压缩包内直接双击运行 EXE）。
2. **启动应用**：运行 `LyricIsland.exe`，通过系统托盘图标打开控制中心。
3. **开始使用**：打开播放器播放音乐，或直接在控制中心开启专注计时、记录待办、添加桌面小组件。
4. **个性配置**：进入 **控制中心 → 设置**，按个人习惯调整岛体形态、外观材质、提醒规则与更新通道。

> [!NOTE]
> 运行发行包**无需**安装 Rust、Go、Python 或 .NET 环境。请保留程序同级目录下的 DLL、资源、字体与更新助手，不要单独复制 `LyricIsland.exe`。关闭控制中心窗口后，桌面岛体与小组件会继续运行；完全退出点屿后将停止所有提醒。

<details>
<summary><strong>深入了解：控制中心与桌面组件是如何运行的？</strong></summary>

<br>

运行包采用统一的控制中心进程 `LyricIsland.Center.exe`。桌面小组件通过 C ABI 加载 `dotisle_desktop.dll`，与控制中心运行在同一进程内。当你添加桌面小组件后，关闭控制中心主窗口仅会隐藏窗口并保留桌面组件；在托盘菜单中选择完全退出点屿时，所有组件会随之安全退出。日常使用只需启动 `LyricIsland.exe` 即可。

</details>

---

## 🔄 更新与通道

在 **控制中心 → 设置 → 关于与更新** 中可以检查新版本并自由切换更新通道：

- **正式版（Stable）**：默认通道，推送经过完整验证的稳定发行版本。
- **测试版（Beta）**：抢先体验包含 RC 在内的预发行版本，适合希望尝鲜并反馈问题的用户。

下载与完整性校验完成后，按界面提示即可完成安装。内部模块更新内置摘要校验、原子替换与失败自动回滚机制。

> [!TIP]
> **手动升级与数据迁移**：手动替换程序包前请先完全退出旧版本，并备份原目录中的 `Data` 文件夹。迁移数据时直接将旧版 `Data` 复制到新目录即可，切勿让两个版本同时读写同一份数据目录。

---

## 🛠️ 本地插件开发

点屿提供轻量、安全的**本地数据驱动插件机制**，让你用任意熟悉的语言把自定义信息送上桌面：

1. 在控制中心侧栏进入 **插件**，选择包含 `manifest.json` 的本地文件夹即可挂载。
2. `manifest.json` 决定插件呈现在**岛体**、**概览**还是**桌面组件**，`state.json` 负责提供实时数据。
3. **API v1** 提供四种基础积木：`text`、`metric`、`progress`、`divider`，支持通过字段路径直接绑定 JSON 数据。

- 📖 [插件开发文档](docs/PLUGIN-DEVELOPMENT.md) — 清单格式、字段限制、安装方式与三端渲染说明
- 💡 [Hello 示例插件](examples/plugins/hello) — 完整清单、示例状态与 Python 数据生产者脚本
- ⚙️ [核心模块开发说明](docs/CORE-MODULES.md) — 面向内部原生模块开发的接口规范

> 插件数据生产者由用户自行独立运行，点屿定期读取状态文件并刷新视图，**不会**自动执行插件目录内的脚本或 DLL。

---

## 📋 使用范围与边界说明

| 项目 | 说明 |
| :--- | :--- |
| **音乐控制** | 连接与进度控制能力取决于播放器本身、版本及系统媒体接口。特定播放器的连接与进度适配说明见 [NETEASE-SEEKFIX.md](NETEASE-SEEKFIX.md)。 |
| **消息提醒** | 若聊天客户端仅变更托盘角标而未触发任务栏闪烁或系统通知，可能无法被捕获；受限于客户端版本差异，无法保证所有版本组合均一致响应。 |
| **设备电量** | 依赖 Windows 或外设驱动提供可读的电量接口；无法读取时不会虚构百分比。 |
| **天气与降水** | 需填写城市并联网获取；降水起止时间属于预报信息，受数据源覆盖与刷新周期影响。 |
| **用机时长** | 仅统计点屿运行期间的活跃使用时长，不追溯未运行时的系统历史记录。 |
| **材质与帧率** | 模糊材质与实际渲染流畅度受 Windows 版本、显卡驱动、DPI 缩放与系统合成器影响，不承诺所有硬件均可稳定 120Hz。 |

---

## 🏗️ 技术架构与源码构建

点屿坚持**全原生渲染与零 WebView 架构**：

- **岛体与桌面组件**：Rust · Win32 · Vello Hybrid · wgpu
- **控制中心**：Go · MyGo · Direct3D
- **模块化设计**：歌词、音乐、通知、计时与组件能力均以独立原生模块交付

### 构建与打包

- **推荐方式（CI）**：使用仓库内置的 [Windows Release 工作流](.github/workflows/windows-release.yml)，自动完成版本与许可核验、Rust 与 Go 编译、全量回归及模块更新回滚验收，并输出安装版、便携版、OTA 与源码包。
- **本地构建**：请通过 [tools/li-cargo.ps1](tools/li-cargo.ps1) 构建 Rust 组件，控制中心工具链与依赖版本以 [Go/settings-center/go.mod](Go/settings-center/go.mod) 为准。
- **本地打包**：打包入口为 [build/package_release.py](build/package_release.py)，前置检查脚本见 [build/package_preflight.py](build/package_preflight.py)。

---

## ⚖️ 免责声明、许可与反馈

- **免责声明**：首次正常启动前须阅读并同意 [免责声明与数据说明](docs/DISCLAIMER.md)（滚动至文末后解锁同意按钮）。同意状态仅保存在本机，后续升级不会重复打扰。
- **开源许可**：本项目基于 [MIT License](LICENSE) 开源。第三方组件与字体授权声明见 [THIRD-PARTY-NOTICES.md](THIRD-PARTY-NOTICES.md)、[FONT-NOTICE.md](FONT-NOTICE.md) 及 [licenses/](licenses/) 目录。
- **问题反馈**：欢迎在 [GitHub Issues](https://github.com/Heiamer/DotIsle/issues) 提交建议或缺陷报告。反馈时请附上**点屿版本、Windows 版本、相关播放器或设备型号、复现步骤与截图**，分享日志前请注意清除个人隐私信息。
