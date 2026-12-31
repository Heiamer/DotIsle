#include "widget_deck_apply_core.h"

#include <cmath>
#include <cstdlib>
#include <iostream>

using namespace island::widget_deck;

namespace {

void expect(bool cond, const char* msg) {
    if (!cond) {
        std::cerr << "[FAIL] " << msg << "\n";
        std::exit(1);
    }
}

void testDeckModeParsing() {
    DeckApplyMode mode = DeckApplyMode::Append;
    expect(parseDeckApplyMode(L"", mode) && mode == DeckApplyMode::Replace, "空模式应默认 Replace");
    expect(parseDeckApplyMode(L"replace", mode) && mode == DeckApplyMode::Replace, "replace 应解析为 Replace");
    expect(parseDeckApplyMode(L"append", mode) && mode == DeckApplyMode::Append, "append 应解析为 Append");
    expect(!parseDeckApplyMode(L"merge", mode), "未知模式应被拒绝");

    // 权威字段 mode 路径
    {
        const auto r = resolveDeckApplyMode(true, true, L"append", false, false, false);
        expect(r.ok && r.mode == DeckApplyMode::Append, "mode=append 应解析为 Append");
    }
    {
        const auto r = resolveDeckApplyMode(true, true, L"replace", false, false, false);
        expect(r.ok && r.mode == DeckApplyMode::Replace, "mode=replace 应解析为 Replace");
    }
    {
        const auto r = resolveDeckApplyMode(true, true, L"merge", false, false, false);
        expect(!r.ok && !r.errorMessage.empty(), "非法 mode 字符串必须报错");
    }
    {
        const auto r = resolveDeckApplyMode(true, false, L"", false, false, false);
        expect(!r.ok && !r.errorMessage.empty(), "非字符串 mode 必须报错");
    }

    // 防呆兼容：mode 缺失或为空时，读取布尔字段 replace，绝不允许 replace=false 静默回落为 Replace
    {
        const auto r = resolveDeckApplyMode(false, false, L"", true, true, false);
        expect(r.ok && r.mode == DeckApplyMode::Append, "mode 缺失且 replace=false 必须解析为 Append");
    }
    {
        const auto r = resolveDeckApplyMode(true, true, L"", true, true, false);
        expect(r.ok && r.mode == DeckApplyMode::Append, "mode 为空且 replace=false 必须解析为 Append");
    }
    {
        const auto r = resolveDeckApplyMode(false, false, L"", true, true, true);
        expect(r.ok && r.mode == DeckApplyMode::Replace, "mode 缺失且 replace=true 应解析为 Replace");
    }
    {
        const auto r = resolveDeckApplyMode(false, false, L"", true, false, false);
        expect(!r.ok && !r.errorMessage.empty(), "非布尔 replace 必须报错");
    }

    // 冲突检测：mode 与 replace 同时显式存在且语义冲突时必须明确报错
    {
        const auto r = resolveDeckApplyMode(true, true, L"append", true, true, true);
        expect(!r.ok && !r.errorMessage.empty(), "mode=append 与 replace=true 冲突必须报错");
    }
    {
        const auto r = resolveDeckApplyMode(true, true, L"replace", true, true, false);
        expect(!r.ok && !r.errorMessage.empty(), "mode=replace 与 replace=false 冲突必须报错");
    }
    {
        const auto r = resolveDeckApplyMode(true, true, L"append", true, false, false);
        expect(!r.ok && !r.errorMessage.empty(), "mode=append 且 replace 非布尔必须报错");
    }

    // 一致组合与默认缺省
    {
        const auto r = resolveDeckApplyMode(true, true, L"append", true, true, false);
        expect(r.ok && r.mode == DeckApplyMode::Append, "mode=append 与 replace=false 一致应允许");
    }
    {
        const auto r = resolveDeckApplyMode(true, true, L"replace", true, true, true);
        expect(r.ok && r.mode == DeckApplyMode::Replace, "mode=replace 与 replace=true 一致应允许");
    }
    {
        const auto r = resolveDeckApplyMode(false, false, L"", false, false, false);
        expect(r.ok && r.mode == DeckApplyMode::Replace, "mode 与 replace 均缺省时默认 Replace");
    }
}

void testDeckBatchQuotaValidation() {
    const auto okReplace = validateDeckApplyBatch(45u, 48u, DeckApplyMode::Replace, false);
    expect(okReplace.ok && okReplace.finalCount == 48u, "Replace 模式下 48 个新组件应允许");

    const auto overReplace = validateDeckApplyBatch(0u, 49u, DeckApplyMode::Replace, false);
    expect(!overReplace.ok && overReplace.finalCount == 49u, "Replace 超过 48 个组件应拒绝");

    const auto okAppend = validateDeckApplyBatch(40u, 8u, DeckApplyMode::Append, false);
    expect(okAppend.ok && okAppend.finalCount == 48u, "Append 40+8=48 应允许");

    const auto overAppend = validateDeckApplyBatch(45u, 4u, DeckApplyMode::Append, false);
    expect(!overAppend.ok && overAppend.finalCount == 49u, "Append 45+4=49 应拒绝");

    const auto invalidFile = validateDeckApplyBatch(2u, 2u, DeckApplyMode::Replace, true);
    expect(!invalidFile.ok && !invalidFile.errorMessage.empty(), "invalidSettings 为 true 时必须拒绝整包落盘");
}

void testGlassValidatorsAndClamps() {
    expect(isValidBackdropMode(L"wallpaper") && isValidBackdropMode(L"live"), "合法 backdropMode 应通过");
    expect(!isValidBackdropMode(L"acrylic"), "非法 backdropMode 应拒绝");

    expect(isValidCornerPreset(L"small") && isValidCornerPreset(L"medium") && isValidCornerPreset(L"large"),
           "合法 cornerPreset 应通过");
    expect(!isValidCornerPreset(L"xlarge"), "非法 cornerPreset 应拒绝");

    expect(isValidWidgetTheme(L"default") && isValidWidgetTheme(L"macos"), "合法 widgetTheme 应通过");
    expect(!isValidWidgetTheme(L"win11"), "非法 widgetTheme 应拒绝");

    expect(std::abs(clampUnit(-0.5) - 0.0) < 1e-9 && std::abs(clampUnit(1.5) - 1.0) < 1e-9, "unit clamp 边界应准确");
    expect(std::abs(clampSaturation(2.8) - 2.0) < 1e-9, "saturation 上限应为 2.0");
    expect(std::abs(clampSpecularAngle(420.0) - 360.0) < 1e-9, "specularAngle 上限应为 360.0");
    expect(std::abs(clampLiveCaptureFps(10.0) - 15.0) < 1e-9 && std::abs(clampLiveCaptureFps(90.0) - 60.0) < 1e-9,
           "liveCaptureFps 应夹紧到 [15, 60]");
    expect(std::abs(clampDesktopMargin(-10.0) - 0.0) < 1e-9 && std::abs(clampDesktopMargin(240.0) - 160.0) < 1e-9,
           "desktopMargin 应夹紧到 [0, 160]");
}

} // namespace

int main() {
    testDeckModeParsing();
    testDeckBatchQuotaValidation();
    testGlassValidatorsAndClamps();
    std::cout << "widget_deck_apply_core_test: ALL PASSED\n";
    return 0;
}
