# DotIsle 统一验证门禁与解析器 Fuzz 测试说明

本文档说明 DotIsle 的本地 / CI 统一验证门禁（`tests/qa_unified_gate.py`）、不可信输入解析器单元/Fuzz 测试以及实机三态 E2E / Soak / 跨进程 IPC 联调的用法与阈值契约。

## 1. 一键统一验证门禁

入口脚本：`tests/qa_unified_gate.py`

支持四个可组合阶段（`--stages`）：

| 阶段 | 作用 | 运行平台 |
|---|---|---|
| `unit` | Python 单元测试 + Go `-race` 单元测试 + Go 短时 Fuzz 烟测 + 可选 CMake CTest | Linux / Windows |
| `e2e` | 调用 `tests/qa_process_e2e.py` 运行 `clean_install` / `upgrade` / `corrupted` 三态实机验证 | Windows（非 Windows 显式 FAIL） |
| `soak` | 多轮重复 IPC 压测，采样 `LyricIsland.exe` 句柄数与 WorkingSet 内存增长并校验阈值 | Windows（非 Windows 显式 FAIL） |
| `cross_ipc` | 验证 `LyricIsland.exe` 与独立 Go 进程（`pipeprobe` / `settings-center`）通过隔离命名管道的双向状态同步 | Windows（非 Windows 显式 FAIL） |

### 常用命令

```bash
# 跨平台纯单元测试 + Go 短时 Fuzz 烟测
python3 tests/qa_unified_gate.py --stages unit

# Windows 实机全量门禁（单测 + 三态 E2E + Soak + 跨进程 IPC）
python tests/qa_unified_gate.py \
  --stages unit e2e soak cross_ipc \
  --runtime dist/DotIsle-5.6.4 \
  --build-dir Cpp/island-core/build \
  --soak-rounds 5 \
  --max-handle-delta 64 \
  --max-memory-mb-delta 32.0 \
  --report artifacts/unified-gate-report.json
```

## 2. 不可信输入解析器单测与 Fuzz 覆盖

### C++ (`Cpp/island-core`)

- 新增独立测试目标 `untrusted_parsers_fuzz_test`（已在 `Cpp/island-core/CMakeLists.txt` 注册为 CTest 并随 `lyrics_test` 依赖自动构建运行），覆盖：
  - **Zlib / KRC / QRC 解压解密**：空/截断缓冲、非法头、超限解压（防 Zip-Bomb `maxOutputBytes`）、非法 Huffman 码表、固定种子确定性 Fuzz；
  - **TTML / LRC / QRC / KRC / YRC 歌词解析**：畸形标签、超长行、错位时间戳、空输入、混合字节；
  - **ICS 日历解析**：畸形 `DTSTART`/`RRULE`、折行、极端时区与非法字节；
  - **AI Quota 响应解析**（`ai_quota_parse.h`）：Codex / DeepSeek / OpenRouter / Kimi / NewAPI / Sub2API 严格 JSON 边界与时间戳边界；
  - **Updater 清单解析**（`updater_manifest_parse.h`）：SHA-256 严格 64 位十六进制、UTF-8 BOM、`*filename`、路径穿越拒绝、SemVer 与 URL 白名单校验；
  - **严格 JSON / UTF-8 边界**：嵌套深度、非有限数值、截断 UTF-8、控制字符。

### Go (`Go/settings-center`)

- 跨平台解耦：`lyrics/taskbar_match.go` 的 Win32 调用已拆分为 `taskbar_match_windows.go`（`//go:build windows`）与 `taskbar_match_other.go`（`//go:build !windows`），使 Linux 上可直接执行 `go test -race` 与原生 `-fuzz`。
- 新增原生 `Fuzz*` 目标与边界测试：
  - `lyrics/fuzz_test.go`：`FuzzTbLyricsfile`、`FuzzParseJSON`、`FuzzTbScoreAndVariants`、`TestWorkerServeProtocolBoundaries`
  - `mailbox/fuzz_test.go`：`FuzzPreviewAndPlainHTML`、`FuzzValidateAccount`、`TestPreviewAndPlainHTMLMaliciousCases`
  - `prefs/fuzz_test.go`：`FuzzParseJSONStrictAndBackupValidation`、`TestNormalizeIslandSettingsInvalidDisplayFields`
  - `localapi/fuzz_test.go`：`FuzzLocalAPICommandPayload`
  - `cmd/mygo-patch/main_test.go`、`cmd/pipeprobe/main_test.go`

## 3. E2E / Soak 稳定性与零偷懒原则

- `tests/qa_process_e2e.py` 的 `ManagedIslandProcess` 已确保：
  - 当 `exit` 指令返回失败或启动超时时，立即回收子进程并记录失败，绝不泄漏孤儿进程；
  - 启动后台有界排水线程持续读取子进程 `stdout`/`stderr`，避免大量输出写满 OS 管道缓冲区导致死锁；
  - `upgrade` 场景完整校验显示配置越界迁移（`HiddenDisplay`、`TaskbarDockAlign`、`IslandOpacity`、`TopFraction`、`CenterX`）。
- 所有实机阶段（`e2e` / `soak` / `cross_ipc`）在非 Windows 平台或缺少二进制产物时显式返回 `FAIL`，绝不 soft-pass。
