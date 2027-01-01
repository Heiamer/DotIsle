<div align="center">

<picture>
  <source media="(prefers-color-scheme: dark)" srcset="docs/brand/dotisle-wordmark-light.svg">
  <img src="docs/brand/dotisle-wordmark.svg" width="320" alt="点屿 · DotIsle">
</picture>

# 点屿 · DotIsle

**不止于灵动岛，更是一套为 Windows 桌面重铸秩序的纯原生光影伴侣与效率中枢。**

*Windows 10 / 11 · x64 · 纯 C++23 原生内核 + Skia/Yoga 渲染引擎 + Go/MyGo D3D11 CrychicUI 控制中心 · 零 WebView*

<p>
  <a href="https://awesomemygo.dev/apps/dotisle"><img src="https://awesomemygo.dev/badge.svg" alt="Listed on Awesome MyGo"></a>
  <a href="https://github.com/Heiamer/DotIsle/releases/latest"><img src="https://img.shields.io/github/v/release/Heiamer/DotIsle?style=flat-square&color=111827&label=Release" alt="Latest Release"></a>
  <a href="https://github.com/Heiamer/DotIsle/releases/latest"><img src="https://img.shields.io/badge/Platform-Windows%2010%20%2F%2011%20x64-0ea5e9?style=flat-square" alt="Platform"></a>
  <a href="LICENSE"><img src="https://img.shields.io/github/license/Heiamer/DotIsle?style=flat-square&color=64748b" alt="MIT License"></a>
</p>

<p>
  <a href="https://github.com/Heiamer/DotIsle/releases/latest"><strong>⬇️ 下载最新正式版</strong></a> &nbsp;·&nbsp;
  <a href="#-支持与赞助"><strong>💖 赞助支持</strong></a> &nbsp;·&nbsp;
  <a href="release-notes/DotIsle-6.0.3-Notes.md">6.0.3 更新说明</a> &nbsp;·&nbsp;
  <a href="CHANGELOG.md">更新日志</a> &nbsp;·&nbsp;
  <a href="https://github.com/Heiamer/DotIsle/issues">反馈问题</a> &nbsp;·&nbsp;
  <a href="docs/PLUGIN-DEVELOPMENT.md">插件开发指南</a>
</p>

<p>
  <strong>简体中文</strong> &nbsp;|&nbsp; <a href="README_EN.md">English</a>
</p>

</div>

> [!IMPORTANT]
> **💖 喜欢点屿？欢迎扫码请作者喝杯咖啡！**
> 点屿坚持 **100% 免费开源、无广告、零弹窗**，由个人开发者在业余时间持续迭代。如果点屿每天都陪伴着你的桌面，欢迎下滑至 [**支持与赞助**](#-支持与赞助) 扫码支持。请您捐赠时备注您的id 以便我们将您登记上感谢名单，谢谢您对点屿的支持！

---

## 📸 6.0.2 实机预览

> 全部画面均由 **DotIsle 6.0.2** 原生 Skia/Yoga 灵动岛引擎与 CrychicUI D3D11 硬件控制中心实机渲染捕获，零 WebView、所见即所得。

<div align="center">
  <img src="docs/images/v6-island-showcase.png" width="100%" alt="点屿 DotIsle 6.0.2 灵动岛常驻自由拼接长条与全形态展开大卡（AI Agent、系统遥测、专注番茄钟、待办清单）">
  <p><sub><b>灵动岛 6.0.2 实机视效</b> · 凝光视效与纤薄多色柔光边缘、G2 连续超椭圆、常驻自由拼接长条、AI Agent 实时上岛、硬件状态环、专注计时与待办卡片</sub></p>
</div>

| CrychicUI 概览工作台 | 灵动岛五档原生材质与实时预览 |
| :---: | :---: |
| <img src="docs/images/v6-center-overview.png" width="100%" alt="点屿 6.0.2 控制中心 CrychicUI 概览页"> | <img src="docs/images/v6-center-island.png" width="100%" alt="点屿 6.0.2 控制中心灵动岛设置页与五档材质实时预览"> |
| 聚合音乐控制、今日用机时长、CPU/内存条/本机电源状态、专注计时、日历与快捷开关 | 一键切换 **凝光视效 / 云母材质 / 莫奈毛玻璃 / 流彩渐变 / 曜黑哑光**，右侧实时预览同步联动 |

<div align="center">
  <img src="docs/images/v6-center-widgets.png" width="100%" alt="点屿 6.0.2 控制中心桌面组件库与原生组件实时预览">
  <p><sub><b>桌面组件库（64 槽流畅预览缓存）</b> · 42 款 Skia 硬件渲染原生小组件，支持五档材质、自由尺寸与磁吸网格排版</sub></p>
</div>

---

## ✨ 6.0.2 核心亮点

**点屿（DotIsle）6.0.2** 构建于 **纯 C++23 原生内核 + Skia/Yoga 布局渲染引擎 + Go/MyGo Direct3D 11 硬件控制中心** 的全原生架构之上，彻底零 WebView、零 Electron：

- **💎 五档原生实时材质与纤薄柔光**：全面提供 **凝光视效、云母材质、莫奈毛玻璃、流彩渐变、曜黑哑光** 五档硬件渲染材质，控制中心实时预览与桌面实机完全一致；全形态统一 G2 连续超椭圆与双活卫星圆岛同色同步，边缘升级为轻盈柔和的纤薄多色柔光，彻底消除展开、拖动与切歌时的画面闪烁。
- **🎛️ CrychicUI 全站硬件控制中心**：基于 Go/MyGo 1.0 Direct3D 11 硬件渲染全面重构概览、灵动岛、专注与待办、桌面组件、AI 额度、暂存与剪贴板、智能邮箱、通知与 IM、插件与 API、功能中心及通用设置；补齐系统内存条与电源等精致图标，桌面组件库采用 64 槽预览缓存调度，大幅提升流畅度。
- **🤖 AI Agent 实时上岛与点阵额度中枢**：原生感知 **Claude Code、Codex、Antigravity、Cursor、Gemini** 等主流 AI 编程 Agent，配备各自品牌专属图标，实时展示思考/执行/等待状态并支持岛上直接审批放行；AI 剩余额度工作台采用清晰的点阵时间轴与精确重置倒计时，Antigravity 额度精准聚焦 Gemini 分组汇总。
- **🎵 沉浸式音乐与 16 种逐字歌词动效**：完整呈现专辑封面、原文与翻译逐字歌词、追光进度条与音频输出切换，支持 **16 种逐字动效 + 4 种独立粒子效果**（雪花、樱花、星芒、Emoji）；支持 SMTC 与桌面播放器多源降级通道，在精简版系统下也能稳定获取曲目、封面与播控。
- **🖼️ 42 款磁吸网格桌面小组件**：全面接入 Skia/Yoga 硬件渲染与 `PER_MONITOR_AWARE_V2` 高分屏锐利显示，提供标准圆角方格阵与松手同源自动吸附排版，支持秒级自动刷新、晶透玻璃 / 莫奈毛玻璃 / 彩色动态卡 / 纯黑曜石 / 纯白极简五档外观与隐私安全预览。
- **📧 智能邮箱桌面工作台 & 纯净重制音效**：新邮件自动抓取正文开头摘要上岛直达，验证码醒目大字一键复制，内置原生 TLS SMTP 发信引擎实现完整收发删工作台；全套 **12 款内置通知与提醒音效** 彻底重制，消除金属共振与杂音，默认听感清澈无打扰。
- **🛡️ 内核级稳定性与原生存档安全**：整合多实例异步命名管道池、多屏全屏与高 DPI 适配、渲染设备异常恢复退避、无锁崩溃转储、敏感令牌内存清零、双端 UTF-8 严格校验与原子写盘；原生 OTA 更新器支持 **GitHub / GitCode / Gitee** 三源镜像与 SHA-256 原子校验回滚。

---

## 🧩 完整功能矩阵

| 模块 | 能力说明 |
| :--- | :--- |
| **🌌 灵动岛与五档材质** | **凝光视效、云母材质、莫奈毛玻璃、流彩渐变、曜黑哑光** 五档原生实时渲染材质；全形态 G2 连续超椭圆、8 轴可打断弹簧物理形变、双活卫星圆岛同色同步、顶部/侧边吸附/任务栏多形态适配、纤薄多色柔光边缘与全屏应用自动隐藏。 |
| **🎵 音乐与逐字歌词** | 专辑封面、原文与翻译逐字高亮、**16 种逐字动效 + 4 种粒子效果**、封面莫奈取色、本地 LRC 与多源歌词匹配、追光进度条拖动与音频输出切换。缺失 `Windows.Media.Control`（SMTC）时自动切换桌面播放器多源降级通道（覆盖网易云 CDP / 只读内存 / 窗口标题与 UIA、QQ 音乐本地管道及 16+ 常见播放器），网易云通过 `--remote-debugging-port=9223`（可配置 `NeteaseCdpPort`）可补全 `songId`、曲目元数据、受信任 `music.126.net` 封面与播控，未监听时自动无感回退。 |
| **🤖 AI Agent 与额度工作台** | 实时感知 **Claude Code、Codex、Antigravity、Cursor、Gemini** 等 AI Agent 会话状态并展示专属品牌图标，支持岛上「允许 / 拒绝」权限审批与一键聚焦终端；点阵时间轴工作台展示 5 小时与每周多周期额度及重置倒计时，Antigravity 专注 Gemini 分组统计。 |
| **📊 常驻自由拼接长条** | 空闲待机可自由勾选并排序拼接 **时间日期、CPU（占用 + 频率）、GPU（占用 + 显存）、内存（占用 + 容量）、实时网速、按需磁盘读写、本机电量、真实在线蓝牙外设电量、麦克风静音、AI 额度环、待办与置顶图钉**；按需采样零空转，窗口最大化自动降透明。 |
| **🖼️ 42 款桌面小组件** | Skia/Yoga 硬件渲染 + `PER_MONITOR_AWARE_V2` 高分屏锐利显示，支持 `2×2 / 4×2 / 4×4` 磁吸网格自动对齐与 64 槽流畅预览缓存；覆盖时钟、世界时钟、日历、倒计时、年进度、番茄钟、习惯打卡、喝水目标、音量/亮度双滑块、白噪音、剪贴板、快捷启动、AI 额度、网速及 CPU/GPU/磁盘性能探针。 |
| **📧 智能邮箱工作台** | 新邮件正文摘要实时上岛，点击直达工作台；验证码邮件大字高亮与一键复制；支持最近 30 封邮件浏览、发件人/主题搜索与四维筛选（全部/未读/验证码/星标），保留段落排版阅读、双向同步已读与星标、带二次确认真删除，内置原生 TLS SMTP 发信引擎并自动推导 QQ、163、126、Yeah、139、189、Gmail、Outlook、新浪、阿里云等主流邮箱参数。 |
| **⏱️ 专注、待办与纯净提醒** | 内置番茄钟、倒计时、秒表与多阶段自定义流程模板，支持岛上与控制中心快捷管理待办、喝水与久坐提醒；**12 款全新纯净无失真内置音效**，常规按钮点击默认静音克制，无线外设真连接校验杜绝离线误报。 |
| **🎛️ CrychicUI 硬件控制中心** | Go/MyGo Direct3D 11 硬件渲染全站界面，集成概览布局编辑、灵动岛实时预览、交互动效预演、本地 HTTP API、插件扩展动态挂载、暂存与剪贴板历史、通知收纳与离线诊断导出。 |

---

## 🚀 快速开始

前往 [**GitHub Releases 最新正式版**](https://github.com/Heiamer/DotIsle/releases/latest) 下载点屿（同步发布至 **GitCode** 与 **Gitee** 国内镜像源）。

### 发行包说明

| 文件 | 用途 |
| :--- | :--- |
| `DotIsle-<版本>-Setup.exe` | **安装版**：标准安装向导，支持全新安装、覆盖升级与损坏配置自愈，含开始菜单快捷方式、开机自启与无残留卸载。 |
| `DotIsle-<版本>-Portable.7z` | **便携版 / 主 OTA 包**：使用 7-Zip 等工具完整解压至有写入权限的目录，双击 `LyricIsland.exe` 即可运行。 |
| `LyricIsland-<版本>-Portable.zip` | **兼容便携包**：面向 Windows 自带解压与旧版本更新器的兼容 ZIP 归档。 |
| `DotIsle-<版本>-Source.zip` | **源码包**：对应发行版本的完整源码与资源归档。 |
| `DotIsle-<版本>-SHA256.txt` | **校验清单**：所有发行文件的 SHA-256 哈希校验值。 |

### 上手步骤

1. **安装或解压**：运行安装程序，或将便携包完整解压至可写目录（切勿在压缩包内直接双击运行）。
2. **启动应用**：运行 `LyricIsland.exe`，首次启动阅读并同意免责声明后即可通过系统托盘图标随时打开 CrychicUI 控制中心。
3. **个性化配置**：在 **控制中心 → 灵动岛** 中切换五档原生材质、编排上岛模块与常驻长条；在 **桌面组件** 中自由挑选并摆放 42 款原生小组件；在 **AI 额度 / 智能邮箱** 中一键接入你的工作流。

> [!NOTE]
> 运行发行包**无需**安装任何额外的 C++ / Go / Python / .NET 运行时。完整运行时包含启动器与控制中心可执行文件，以及 `dotisle_core.dll`、`dotisle_desktop.dll` 和 13 个服务模块 DLL（如 `dotisle_focus.dll`）。请保留程序同级目录下的所有 DLL 与 `Assets/` 资源目录。

---

## 🔄 三源镜像更新与存档安全

在 **控制中心 → 通用设置 → 关于与更新** 中可以一键检查更新并切换镜像渠道：

- **三源镜像通道**：完整支持 **GitHub / GitCode / Gitee** 三源镜像发布与并行回验，国内外网络均可高速拉取；支持 **正式版（Stable）** 与 **测试版（Beta）** 通道；
- **原生存档与更新安全**：原生 `DotIsle.Updater.exe` 内置 SHA-256 摘要校验、同目录进程树精准停止、原子替换与失败自动回滚；配置存储全链路采用双端 UTF-8 严格校验、原子写盘与损坏备份自愈，敏感凭据内存使用后即时清零。

> [!TIP]
> **跨大版本手动升级**：请先从系统托盘完全退出旧版本，备份原目录中的 `Data` 文件夹，再将新版解压覆盖（或在全新目录运行后拷入 `Data` 文件夹），切勿让两个版本同时读写同一份数据目录。

---

## 🏗️ 技术架构与源码构建

点屿坚持 **100% 全原生渲染、零 WebView 架构**：

- **灵动岛内核、Skia/Yoga 渲染引擎与桌面小组件桥**：`C++23` · Win32 · DirectComposition · Direct2D · DirectWrite · Skia · Yoga · HLSL (`Cpp/island-core`)
- **原生 OTA 更新器**：`C++23` · Win32 · Direct2D (`DotIsle.Updater.exe`)
- **统一控制中心**：`Go` · MyGo 1.0 · CrychicUI · Direct3D 11 硬件渲染 (`Go/settings-center`)

### 本地构建与 E2E 验收

```powershell
# 1. 编译 C++23 核心库、桌面组件桥、更新器并运行 CTest 回归测试
cmake -S Cpp/island-core -B Cpp/island-core/build-native -G "Visual Studio 17 2022" -A x64
cmake --build Cpp/island-core/build-native --config Release --target LyricIsland DotIsle.Updater dotisle_core dotisle_desktop lyrics_test activity_test persistent_test
ctest --test-dir Cpp/island-core/build-native -C Release --output-on-failure

# 2. 编译 Go/MyGo 硬件渲染控制中心（必须通过 build.cmd，严禁裸 go build）
cmd /c "cd /d Go\settings-center && build.cmd"

# 3. 组装运行时并执行 6.0.3 全链路 E2E 门禁验收
cmake --install Cpp/island-core/build-native --config Release --prefix publish/DotIsle-6.0.3
Copy-Item Go/settings-center/LyricIsland.Center.exe publish/DotIsle-6.0.3/LyricIsland.Center.exe -Force
python build/e2e_cpp_release.py --repo . --version 6.0.3 --runtime publish/DotIsle-6.0.3 --report validation/e2e-report.json
```

- **CI 自动化发布**：仓库内置 [Windows C++ 3.0 三源镜像发布工作流](.github/workflows/windows-cpp-release.yml)，自动完成 C++23 与 Go 构建、全量测试、三态安装器与 E2E 门禁验收，并同步发布至 **GitHub + GitCode + Gitee** 三源镜像。

---

## 💖 支持与赞助

点屿是一个完全独立维护的开源桌面项目。如果它让你的 Windows 桌面变得更好看、更高效，欢迎扫码支持持续研发与维护：

> **请您捐赠时备注您的id 以便我们将您登记上感谢名单，谢谢您对点屿的支持**

| 支付宝 | 微信赞赏 |
| :---: | :---: |
| <img src="docs/sponsor/alipay.jpg" width="220" alt="支付宝收款码"> | <img src="docs/sponsor/wechat.jpg" width="220" alt="微信赞赏码"> |

### 🙏 赞助答谢名单

感谢每一位支持点屿的朋友（按登记顺序排列，捐赠时备注您的 ID 即可同步收录）：

| 支持者 ID | 寄语 / 备注 |
| :--- | :--- |
| **爱发电用户_cd84b** | 感谢对点屿的支持与鼓励 |
| **Adrian.**（B站 helisec） | 感谢对点屿的支持与鼓励 |
| **爱发电用户_6a8c8** | 感谢对点屿的支持与鼓励 |

- **⭐ 点亮 Star**：点击页面右上角 **Star**，或分享给同样喜欢桌面美化的朋友。

---

## ⚖️ 免责声明、许可与反馈

- **免责声明**：首次正常启动前须阅读并同意 [免责声明与数据说明](docs/DISCLAIMER.md)。同意状态仅保存在本机，后续启动与升级不会重复打扰。
- **开源许可**：本项目基于 [MIT License](LICENSE) 开源。第三方组件与字体授权声明见 [THIRD-PARTY-NOTICES.md](THIRD-PARTY-NOTICES.md)、[FONT-NOTICE.md](FONT-NOTICE.md) 及 [licenses/](licenses/) 目录。
- **问题反馈**：欢迎在 [GitHub Issues](https://github.com/Heiamer/DotIsle/issues) 提交建议或缺陷报告。反馈时请附上**点屿版本、Windows 版本、复现步骤与截图**，分享日志前请注意清除个人隐私信息。
