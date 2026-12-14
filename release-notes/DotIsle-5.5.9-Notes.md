# 点屿 DotIsle v5.5.9 正式发布

本次 **v5.5.9** 为重要稳定性热修版本，彻底修复了桌面组件宿主在 Windows 11 25H2 等环境下频繁重启闪烁（`dotisle_desktop_run` 发生 `0xC0000005`）的问题（GitHub Issue #26）。

### 一、彻底修复桌面组件宿主无限重启闪烁（Issue #26）
- **修复 WinRT 激活工厂卸载引发的 `0xC0000005` 崩溃**：为 `dotisle_desktop_run`、`dotisle_desktop_layout` 与预览渲染统一引入 `CoScopeGuard`（`RoInitialize(RO_INIT_SINGLETHREADED)` + 析构前 `winrt::clear_factory_cache()`），确保 STA 消息泵不再提前卸载 `Windows.Data.Json.dll` 导致激活工厂缓存悬空，同时保证全部 COM / WinRT 对象严格在 `RoUninitialize()` 之前释放。
- **修复 `dotisle_desktop_snapshot` C ABI 返回值契约**：将 `dotisle_desktop_snapshot` 与 `dotisle_desktop_push` 返回类型由 `void` 修正为 `int32_t`（成功返回 `0`、失败返回 `-1`），彻底消除第二帧快照触发 `SetEvent` 遗留 `RAX=1` 被控制中心误判为同步失败并强制停止宿主的隐患。
- **加固跨线程唤醒锁与诊断日志**：新增 `g_wakeMutex` 保护 `g_wakeEvent` 的跨线程唤醒与关闭；控制中心拉起宿主子进程时自动将 stderr 诊断日志落盘至 `%TEMP%\dotisle-desktop-host.log`，便于日后秒级定位问题。
- **新增端到端回归测试护航**：新增多组件多帧同步与多轮启停自动化测试（`TestIssue26DesktopRunMultiSnapshotAndCleanShutdown`），纳入 CI 长期门禁保护。
