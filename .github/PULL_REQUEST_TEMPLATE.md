## 变更摘要

<!-- 请用中文简明描述本次 PR 的核心目标、改动背景与关键实现，勿留空或填写 TODO/TBD。 -->

## 变更文件与模块

<!-- 请列出本次 PR 实际修改的文件路径或模块目录（需与 git diff 严格一致，防止局部提交误合入）。 -->
- `tools/`：
- `tests/`：

## 测试报告

### 1. 测试环境与执行命令

- **运行环境**：（例如：Windows 11 / `windows-latest` / Linux 沙箱、Python 3.12、Go 1.27.3、MSVC C++23）
- **执行命令**：
```bash
# 填写实际执行的测试与检查命令
```

### 2. 覆盖矩阵

| 测试维度 | 覆盖范围 | 执行状态 | 备注 |
| --- | --- | --- | --- |
| 静态检查 / Lint | 语法、风格、YAML 校验 | PASS | |
| 单元测试 | 正向与负向用例 | PASS | |
| 实机 / 进程级 E2E | clean / upgrade / corrupted 三态 | PASS | |

### 3. 逐项用例结果与通过/失败统计

- **统计汇总**：总计 X 项，通过 X 项，失败 0 项，跳过 0 项。
- **逐项明细**：
  - [PASS] 用例 1：说明
  - [PASS] 用例 2：说明

### 4. 边界与异常状态验证

- **全新安装（clean install）**：
- **旧配置升级（upgrade）**：
- **损坏配置（corrupted `settings.json`）**：验证原文件逐字节保留且非法写入被拒绝。
- **负向拦截验证**：

### 5. CI 与实机验证状态

<!-- 请在 PR 触发 GitHub Actions 后替换为真实运行链接，例如：https://github.com/Heiamer/DotIsle/actions/runs/12345678901 -->
- **GitHub Actions CI**：https://github.com/Heiamer/DotIsle/actions/runs/<run_id>（本仓库严禁自动合并，需人工审查通过后合并）。

## 门禁自检清单

- [ ] PR 标题与正文均为中文，且包含完整、真实的测试报告（无空洞占位符或伪造结果）。
- [ ] PR 中列出的变更文件与模块和实际 `git diff` 完全一致（无遗漏提交或越界改动）。
- [ ] 未触碰受保护着色器 `Cpp/island-core/shaders/crystal.hlsl` 及其他红线路径。
- [ ] 未引入禁止功能（Brightness HUD、Per-App Volume Mixer、隐私隐藏、摄像头/麦克风占用检测等）。
- [ ] 未引入已删除架构的过时引用，且严格遵守零偷懒、零伪降级、零自动合并原则。
- [ ] 新增/修改的 `.py`、`.md`、`.yml` 文件均采用 LF 换行符与 UTF-8 编码。
