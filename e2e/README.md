# 点屿发布包 E2E（Category C · 本地手动专项套件）

> **定位说明（Category C — 本地手动专项脚本）**
> 本目录（`e2e/`）以及 `tests/verify_update_matrix.py` 属于**本地交互式 Windows 桌面专项验收脚本**，**不接入 headless `windows-latest` CI 门禁**，原因如下：
> 1. 依赖已解锁的物理/交互式 Windows 桌面（真实 `SetCursorPos`/`mouse_event` 拖拽、`keybd_event` `Ctrl+K` 快捷键、多显示器硬件）；
> 2. 依赖 `Pillow >= 11.2` `ImageGrab` 桌面截屏与本地已打包发布的 ZIP/7z 发布目录（`--release publish/...`）；
> 3. `source_cases.py` 依赖本地 Go 工具链离屏渲染夹具，`tests/verify_update_matrix.py` 依赖本地历史发布包（5.6.0 / 5.6.1）。
>
> **每 PR 自动化门禁替代覆盖（`full-e2e-gate` on `windows-latest`）**：
> - 打包产物与启动冒烟：`tests/qa_post_package_smoke_e2e.py`
> - 三态启动、畸形配置保护、双进程联调、30s Soak 与 3x 稳定性：`tests/qa_full_e2e_gate.py`
> - Windows UIA 多路由 GUI 实机校验：`tests/qa_windows_uia_e2e.py`
> - OTA 更新器负向安全与原地升级/回滚：`tests/qa_ota_upgrade_e2e.py`
> - 历史实机功能与预算回归（Batch 1 + Batch 2 共 17 支 Category A 脚本）：`tests/qa_legacy_e2e_runner.py`

---

## 本地运行方式

在 Windows 交互式桌面上，从仓库根目录运行：

~~~powershell
python -I e2e/run.py --release publish/local-20261206
python -I e2e/run.py --list
python -I e2e/run.py --filter notifications --filter lyrics
~~~

Python 需 3.12 或更新版本，并已安装支持 Windows 窗口捕获的 Pillow 11.2 或更新版本。7z 完整性检查调用 Windows 自带且支持 7z 的 `tar.exe`。离屏 Go 夹具使用仓库现有工具链和已缓存依赖，构建时禁用依赖下载。首次冷构建耗时会增加。构建环境见仓库根 [README.md](../README.md) 的本地构建说明，Go 可通过 `DOTISLE_GO_BIN` 指向 Go 工具目录。

测试串行运行。`Ctrl+K` 和拖拽用例会使用鼠标、键盘和窗口焦点，运行时请保留活动的解锁桌面。连接第二块屏幕时会实测跨屏移动；单屏环境会跳过跨屏拖拽用例，并独立验证失联 ID 的主屏回退。报告会记录实际走过的路径。

每次运行在 `outputs/e2e` 下生成独立时间戳目录，包含 `results.json`、`summary.md` 和逐用例证据。支持重复传入 `--filter`，按用例名或模块名做大小写不敏感的子串匹配。`--list` 只列用例。单项断言失败后继续下一项，整轮返回 1。参数错误返回 2。

测试复制或解压发行文件到逐用例临时目录。宿主通过独立数据目录和唯一命名管道启动（窗口类 `DotIsle.Core.Poc`），子进程在运行前加入当前用例的 Windows Job。正常退出走发布程序自身的退出命令，异常清理由 Job 回收该用例的进程树。测试不会切换显示器拓扑或修改系统启动项。
