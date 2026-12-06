# 修复坏专注 DLL 阻塞更新退出

点屿 1.0.0 本地便携包已原地刷新。专注模块 DLL 无法加载时，宿主记录错误并继续执行更新退出。[发布目录](publish/local-20261206/) · [E2E 报告](E2E-TESTS.md)

## 根因与修复

- 原先的 `prepareUpdateExit` 先写宿主配置，再调用 `timers::Store::persist`。专注模块初始化时，`LoadLibraryExW` 拒绝无效 PE，`Session` 保留 Windows 错误 193。随后 `Session::invoke` 调用 `focus.store.persist` 时返回加载错误。宿主在发出关闭消息之前就返回失败，更新器无法接管。[旧包复现](outputs/e2e/20261206-160143-607727/bad-module-contained/update-exit-with-bad-focus.json) · [恢复记录](outputs/e2e/20261206-160143-607727/bad-module-contained/module-recovery.json)
- 模块 ABI 客户端区分 DLL 加载失败、ABI 已捕获的模块 panic 和协议错误。更新退出遇到前两类错误会写入 `UPDATE_ERROR`，跳过本次专注会话保存，然后继续关闭控制中心和宿主。配置写入失败、专注数据写入失败、协议错误仍会返回失败。[模块调用](Rust/crates/dotisle-module-api/src/lib.rs) · [专注会话保存](Rust/crates/lyric-native/src/timers.rs) · [退出请求](Rust/crates/lyric-native/src/main.rs)

| 场景 | 旧包 | 修复后 |
| --- | --- | --- |
| 专注 DLL 是无效 PE | 更新退出返回 Windows 错误 193 | 记录错误 193，保留已有会话文件，更新退出返回成功，宿主退出码为 0 |
| 专注 DLL 健康 | 普通退出与更新退出均保存会话 | 两条路径均保存最新会话 |
| 请求版本无效或写盘失败 | 更新退出返回失败 | 仍返回原错误 |

## 回归结果

- Rust 工作区 47 组，854 通过、0 失败、22 忽略。四条新用例覆盖坏 DLL 的真实加载错误及降级日志、健康 DLL 的最新会话保存、宿主配置写入失败、无效请求版本、专注会话写盘失败。坏 DLL 用例使用独立进程和私有 DLL 目录，专注模块用无效 PE 替换。[回归源码](Rust/crates/lyric-native/src/update_exit_tests.rs) · [Rust 测试日志](outputs/fix-module-update-exit/rust-test-final.stdout.log)
- 发布包 E2E 35/35，0 失败，耗时 604.1 秒。原有坏 DLL 断言全部通过，待办可写入且原版 DLL 可恢复。归档中的 285 个文件在 ZIP、7z 和运行目录间逐一匹配，包内无用户数据、密钥和日志。[全量结果](outputs/e2e/20261206-161627-496645/results.json) · [更新退出响应](outputs/e2e/20261206-161627-496645/bad-module-contained/update-exit-with-bad-focus.json) · [恢复证据](outputs/e2e/20261206-161627-496645/bad-module-contained/module-recovery.json) · [归档清单](outputs/e2e/20261206-161627-496645/package-integrity/inventory.json) · [清理检查](outputs/fix-module-update-exit/cleanup.json)
- Python 打包测试 17/17。Go 控制中心沿用上一版生产构建，SHA-256 与刷新前一致。[Python 测试日志](outputs/fix-module-update-exit/python-packaging.stderr.log)

## 发布包和隔离冒烟

- 按 `MERGE-BUILD.md` 配置 GNU 编译器、dlltool、llvm-ar 和 target 路径，执行 `tools/li-cargo.ps1 build --release --workspace --bins --lib --locked --offline`。依赖从空 target 冷构建。用现有便携打包脚本生成暂存包，通过归档校验和坏 DLL 专项后替换 `publish/local-20261206`。15 个模块 DLL 与本轮构建的文件哈希一致。[构建日志](outputs/fix-module-update-exit/rust-build-final.stderr.log) · [模块哈希](outputs/fix-module-update-exit/compiled-module-hashes.json) · [暂存包验证](outputs/e2e/20261206-161534-003046/summary.md) · [发布说明](publish/local-20261206/RELEASE-1.0.0.md)
- 用发布目录的隔离副本启动。宿主版本和包版本均为 1.0.0，15 个模块全部就绪。普通退出返回 0，专注计时从创建时写盘的 0 ms 更新到退出时的 271 ms。测试进程和隔离用户数据已清理。[冒烟报告](outputs/fix-module-update-exit/smoke/report.json) · [运行截图](outputs/fix-module-update-exit/smoke/island.png)

| 产物 | SHA-256 |
| --- | --- |
| [ZIP](publish/local-20261206/LyricIsland-1.0.0-Portable.zip) | `f8ef524403e8c9008f4294b657b05e4774e92a8b6061c7ecae3a387b163dc61e` |
| [7z](publish/local-20261206/DotIsle-1.0.0-Portable.7z) | `c3aa68290ca3e601995a1330e8c13782587464b21a48dbac6fe8128d14b9abc7` |
| [SHA-256 清单](publish/local-20261206/DotIsle-1.0.0-SHA256.txt) | `9b38dad5336dff2aab21b4ebd9d5e5ac36e53fbb893f3da0f7136ce464a01c13` |

刷新前的本地发布包已移出发布目录，留作回滚备份。[刷新前的包](outputs/fix-module-update-exit/before-refresh-release/)
