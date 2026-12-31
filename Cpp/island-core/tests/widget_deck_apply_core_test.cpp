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
