# 点屿发布包 E2E

在 Windows 交互式桌面上，从仓库根目录运行。

~~~powershell
python -I e2e/run.py --release publish/local-20261206
python -I e2e/run.py --list
python -I e2e/run.py --filter notifications --filter lyrics
~~~


Python 需 3.12 或更新版本，并已安装支持 Windows 窗口捕获的 Pillow 11.2 或更新版本。7z 完整性检查调用 Windows 自带且支持 7z 的 tar.exe。离屏 Go、Rust GPU、单屏几何夹具和合成 SMTC 发布器使用仓库现有工具链和已缓存依赖，构建时禁用依赖下载。首次冷构建耗时会增加。Rust 环境按 [构建说明](../docs/BUILDING.md) 配置，可通过 DOTISLE_CC、DOTISLE_DLLTOOL、DOTISLE_AR、DOTISLE_RUST_TOOLCHAIN 和 DOTISLE_TARGET_DIR 指向现有工具及缓存。Go 可通过 DOTISLE_GO_BIN 指向 Go 工具目录。

测试串行运行。Ctrl+K 和拖拽用例会使用鼠标、键盘和窗口焦点，运行时请保留活动的解锁桌面。连接第二块屏幕时会实测跨屏移动。单屏环境走仓库原有的负坐标和混合 DPI 几何夹具，并独立验证失联 ID 的主屏回退。报告会记录实际走过的路径。

每次运行在 outputs/e2e 下生成独立时间戳目录，包含 results.json、summary.md 和逐用例证据。支持重复传入 --filter，按用例名或模块名做大小写不敏感的子串匹配。--list 只列用例。单项断言失败后继续下一项，整轮返回 1。参数错误返回 2。

测试复制或解压发行文件到逐用例临时目录。宿主通过独立数据目录和唯一命名管道启动，子进程在运行前加入当前用例的 Windows Job。正常退出走发布程序自身的退出命令，异常清理由 Job 回收该用例的进程树。测试不会切换显示器拓扑或修改系统启动项。详细覆盖与证据边界见 [E2E 测试报告](../E2E-TESTS.md)。
