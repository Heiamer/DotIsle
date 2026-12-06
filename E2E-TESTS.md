# 点屿 1.0.0 发布包 E2E

验证对象为本地 [DotIsle 1.0.0 发布包](publish/local-20261206/)。本轮使用修复后的便携包和原有 E2E 断言。

~~~powershell
python -I e2e/run.py --release publish/local-20261206
python -I e2e/run.py --list
python -I e2e/run.py --filter extension --filter core
~~~

Windows、图形环境和离线构建依赖见 [运行说明](e2e/README.md)。报告目录按运行时间命名。在同一目录中，results.json 包含每条用例的模块、验证方式、观察值、耗时和相对证据路径，summary.md 给出逐条结果和失败堆栈。截图和日志随各用例保存。

## 复跑结果

- 完整套件 35 条，35 通过、0 失败，耗时 604.1 秒，退出码 0。[逐用例结果](outputs/e2e/20261206-161627-496645/results.json) · [矩阵和日志索引](outputs/e2e/20261206-161627-496645/summary.md)
- Rust 工作区 47 组，854 通过、0 失败、22 忽略。新增的四条宿主回归全部通过。[Rust 日志](outputs/fix-module-update-exit/rust-test-final.stdout.log)
- Python 17 个打包测试全部通过。Go 控制中心复用原有生产构建。全量 E2E 重新运行控制中心实机与 MyGo 夹具。[Python 日志](outputs/fix-module-update-exit/python-packaging.stderr.log) · [Go 夹具日志](outputs/e2e/20261206-161627-496645/center-brand-dialogs/go-fixtures.log)
- 两种便携归档各 285 个文件，逐一通过 SHA-256 与运行目录一致性校验。检查确认包内无用户数据、密钥和日志。隔离用例目录和进程全部清理。[归档清单](outputs/e2e/20261206-161627-496645/package-integrity/inventory.json) · [清理检查](outputs/fix-module-update-exit/cleanup.json)

## 截图索引

- [控制中心浅色](outputs/e2e/20261206-161627-496645/center-routes-themes/overview-light.png) · [深色](outputs/e2e/20261206-161627-496645/center-routes-themes/overview-dark.png) · [Ctrl+K 搜索](outputs/e2e/20261206-161627-496645/center-search/search-open.png)
- [54 张卡片清单](outputs/e2e/20261206-161627-496645/macos27-solid-materials/macos27-manifest.json) · [实机四格](outputs/e2e/20261206-161627-496645/application-folder-formats/four.png) · [实机九格](outputs/e2e/20261206-161627-496645/application-folder-formats/nine.png)
- [通知入场](outputs/e2e/20261206-161627-496645/notifications-sources-history/preview-entry.png) · [定稿](outputs/e2e/20261206-161627-496645/notifications-sources-history/pipe-preview-settled.png) · [来源缺图与长文截断](outputs/e2e/20261206-161627-496645/notifications-sources-history/toast-3.png) · [OTP 布局](outputs/e2e/20261206-161627-496645/a2-alerts/otp.png)

## 覆盖矩阵

| 功能 | 模块 | 用例 | 结果 |
| --- | --- | --- | --- |
| 便携目录和 ZIP 首启、版本、窗口、关闭 | core、Center、packaging | startup-directory、startup-zip | 通过 |
| ZIP 和 7z SHA-256、逐文件一致、私有文件排除 | packaging | package-integrity | 通过 |
| 本地更新校验、回滚、数据保留 | updater、packaging | updater-offline-rollback | 通过 |
| 15 个模块逐一核对 | core、automation、desktop、devices、focus、glow、history、lyrics、music、notifications、osd、sound、themes、todos、widgets | modules-ready | 通过 |
| 错误 DLL 拒绝、宿主降级和恢复 | core、focus、todos、updater | module-stage-rejects-bad-dll、bad-module-contained | 通过 |
| 控制中心导航、Ctrl+K、浅色和深色、侧栏品牌、编辑弹窗 | Center、themes、notifications、automation、widgets | center-routes-themes、center-search、center-brand-dialogs、packaged-renderers | 通过 |
| 五个扩展开关、禁用入口、重启恢复、额度实际停止取数 | Center、core、desktop、notifications、widgets | extension-quota、extension-mail、extension-hydration、extension-sedentary、extension-widgets、extension-quota-loopback | 通过 |
| 26 种组件注册、54 张双材质卡、176/368 网格、缩放、拖拽、删除和关闭宿主 | desktop、widgets、themes | widget-registration、macos27-solid-materials、widget-desktop-lifecycle、widget-live-drag、packaged-renderers | 通过 |
| 应用文件夹 4/9 格，首字母、exe、LNK 和 PNG/JPEG/BMP/ICO | desktop、widgets、Center | application-folder-formats、application-folder-gpu、center-brand-dialogs | 通过 |
| 主屏定位、失联回退、显示器 ID 持久化和跨屏几何 | core、desktop、widgets | island-display-fallback、secondary-monitor-drag | 实机回退和模拟几何通过 |
| 通知注入、Win32/UWP 来源图标、缺图回退、长文和历史 | notifications、history、Center | notifications-sources-history、center-brand-dialogs | 通过 |
| A2 OTP、设备预览、OSD、微信确认 | notifications、devices、osd、core、Center | a2-alerts、wechat-consent、center-brand-dialogs | 通过 |
| LRC、ID3 内嵌歌词、KRC 翻译、seek、实时播放与原生重绘 | lyrics、music、glow | lyrics-local-dll-seek、lyrics-smtc-rendering | 通过 |
| 计时、待办、快捷提醒、应用规则 | focus、todos、automation | focus-todo-reminder-flow、center-brand-dialogs | 通过 |
| 静音 WAV、自定义和内置音效、无效文件拒绝 | sound、core | sound-local-selection | 通过 |
| 本地插件安装、启停、持久化和移除 | core、widgets、Center | plugin-lifecycle | 通过 |
| 设置和组件落盘、损坏容错和默认值 | core、widgets | settings-restart、settings-corrupt-recovery | 通过 |

## 发现的缺陷（已修复）

bad-module-contained 在隔离副本中将专注 DLL 替换为无效 PE。旧包的 prepareUpdateExit 返回 Windows 错误 193。修复后的包检测到相同的加载错误，仍可写入待办，prepareUpdateExit 返回成功且宿主以 0 退出。换回原 DLL 后专注模块恢复到 1.0.0。用例保持原断言。[旧包响应](outputs/e2e/20261206-153640-145393/bad-module-contained/update-exit-with-bad-focus.json) · [新包响应](outputs/e2e/20261206-161627-496645/bad-module-contained/update-exit-with-bad-focus.json) · [恢复记录](outputs/e2e/20261206-161627-496645/bad-module-contained/module-recovery.json) · [修复记录](FIX-MODULE-UPDATE-EXIT.md)

## 隔离和取证

- 宿主从用例目录运行。唯一测试管道、独立 settings.json 和 desktop-widgets.json、临时用户应用数据目录及 Windows Job 隔离每个用例。正常退出断言和 Job 关闭后的进程清理分开检查。测试发出的启动和关闭消息仅指向用例自己的进程。
- 通知采用本地构造的 SQLite 数据库和私有管道预览。歌词采用合成 LRC、ID3 标签、KRC 和本地 SMTC 发布器。额度测试只监听独立的 127.0.0.1 临时端口。产生的合成 DPAPI 文件留在用例临时目录，证据只保留请求计数和布尔值。
- 截图分别采集发布窗口、发布渲染器和源码测试夹具。原生 Go 窗口的截图会检查窗口未被遮挡。GPU 图片校验 PNG 内容、尺寸和材质差异。控制中心弹窗还保存 MyGo 可见文字清单，便于复核长文和控件对齐。
- 源码夹具复用 Allegro 跨屏定位、MyGo 生产视图、现有 Vello GPU 测试和 SMTC 示例。发布 exec 未暴露稳定的可访问性树、54 张卡片同批快照或合成播放器入口，因此补用这些现有入口。独立进程通过发行歌词 DLL 已公开的 C ABI 验证本地解析与前后 seek；不改歌词实现。

## 已知边界

- 本机仅有一块活动屏幕。失联 ID 回退走真实发布程序。负坐标、混合 DPI、拖拽抓取偏移及重连几何由源码夹具模拟；跨屏实拖分支已编写，尚待有副屏的机器运行。本套件不会自动装载 ZakoVDD 或修改显示器拓扑。
- 当前组件交互提供网格编辑、隐藏、移动和缩放，未发现独立的组件位置锁定命令或 UI。因此位置锁定暂无可执行验收。本轮实测缩放通过正式 widgetUpdate 命令和真实 HWND 命中区，鼠标实拖验证移动和落盘。
- 工作集和私有字节是进程级观测值。五个扩展开关验证路由和持久性，组件验证宿主窗口撤下，额度验证停止请求和清空读数，邮箱离屏夹具验证会话取消与数据释放。单个扩展的堆归因、私有内存归零以及实体邮件和两类长时提醒的持续运行仍未验证。
- 模块加载、错误输入、隔离降级及扩展启停均有取证。常驻 DLL 没有统一卸载开关。安装器、外部 OTA 下载及真实外设事件属于额外的现场覆盖。UI 视觉和截图可供像素复审，排版断言以可见区域、已公开几何和可见文字为限。
