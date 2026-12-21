"""[Category B · 已退役历史脚本] 原 `--resident-preview` 像素输出校验脚本已彻底失效并退役。

失效原因：
- 统一 C++ 架构中已移除 `--resident-preview` 命令行参数（仓库 `Cpp/` 与 `Go/` 零引用），
  且脚本依赖 Pillow 读取该废弃参数生成的 108 张离线 PNG。

现行自动化门禁替代覆盖（每 PR `full-e2e-gate` 与 `cpp-build-test`）：
- `tests/verify_resident.py` (`legacy-verify-resident`)
- `Cpp/island-core` CTest `persistent_test`
"""

from __future__ import annotations

if __name__ == "__main__":
    raise SystemExit(
        "tests/verify_resident_pixels.py 已退役（Category B）：请使用 full-e2e-gate 中的 "
        "legacy-verify-resident 与 C++ persistent_test。"
    )
