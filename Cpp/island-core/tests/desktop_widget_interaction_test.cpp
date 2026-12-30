#include "desktop_widget_glass_core.h"
#include "desktop_widget_interaction_core.h"

#include <cmath>
#include <cstdio>
#include <cstdlib>
#include <string>
#include <vector>

namespace {

int gFailures = 0;

void check(bool cond, const char* expr, int line) {
    if (!cond) {
        std::fprintf(stderr, "[FAIL] line %d: %s\n", line, expr);
        ++gFailures;
    }
}

#define CHECK(expr) check((expr), #expr, __LINE__)

using namespace island::desktop_widget;
using namespace island::desktop_glass;

void testSliderParsingAndDrag() {
    const auto vVol = parseSliderHitTag("slider:volume:v", 14.f, 14.f, 60.f, 120.f);
    CHECK(vVol.has_value());
    CHECK(vVol->kind == SliderKind::Volume);
    CHECK(vVol->orientation == SliderOrientation::Vertical);
    // 竖向滑块顶部为 100%，底部为 0%，中点为 50%
    CHECK(sliderFractionToPercent(computeSliderFraction(*vVol, 40.f, 14.f)) == 100);
    CHECK(sliderFractionToPercent(computeSliderFraction(*vVol, 40.f, 134.f)) == 0);
    CHECK(sliderFractionToPercent(computeSliderFraction(*vVol, 40.f, 74.f)) == 50);

    const auto hMusic = parseSliderHitTag("slider:music:h", 20.f, 100.f, 200.f, 16.f);
    CHECK(hMusic.has_value());
    CHECK(hMusic->kind == SliderKind::MusicProgress);
    CHECK(sliderFractionToPercent(computeSliderFraction(*hMusic, 120.f, 108.f)) == 50);

    CHECK(!parseSliderHitTag("action:13", 0.f, 0.f, 40.f, 40.f).has_value());

    SliderDragThrottle throttle;
    CHECK(throttle.shouldEmit(40, 1000, false));
    CHECK(!throttle.shouldEmit(41, 1010, false)); // 33ms 节流内跳过
    CHECK(throttle.shouldEmit(42, 1040, false));
    CHECK(!throttle.shouldEmit(42, 1100, false)); // 同值去重
    CHECK(throttle.shouldEmit(42, 1105, true));   // 松手强制提交
}

void testWidgetDropClassificationSecurity() {
    // 1) 相框/拍立得接受图片与目录，拦截脚本与 UNC
    const auto photoOk = classifyWidgetDrop(
        "polaroidMemories",
        {"\\\\evil-server\\share\\a.png", "C:\\Scripts\\run.ps1", "D:\\Photos\\trip.jpg"},
        {false, false, false});
    CHECK(photoOk.action == WidgetDropAction::SetPhotoSource);
    CHECK(photoOk.acceptedPaths.size() == 1u);
    CHECK(photoOk.acceptedPaths[0] == "D:\\Photos\\trip.jpg");

    // 2) 应用文件夹接受 .exe / .lnk / 目录，坚决拦截 .bat / .ps1 / .vbs
    const auto apps = classifyWidgetDrop(
        "appFolder",
        {"C:\\Tools\\hack.bat", "C:\\Program Files\\App\\demo.exe", "C:\\Users\\Me\\Desktop\\Link.lnk"},
        {false, false, false});
    CHECK(apps.action == WidgetDropAction::AppendAppItems);
    CHECK(apps.acceptedPaths.size() == 2u);

    // 3) 文件暂存台接受安全文件，拦截危险脚本
    const auto drop = classifyWidgetDrop(
        "dropzone",
        {"C:\\Docs\\notes.pdf", "C:\\Bad\\drop.vbs"},
        {false, false});
    CHECK(drop.action == WidgetDropAction::AddToFileShelf);
    CHECK(drop.acceptedPaths.size() == 1u);
    CHECK(drop.acceptedPaths[0] == "C:\\Docs\\notes.pdf");

    // 4) 不支持拖放的组件拒绝
    const auto rejected = classifyWidgetDrop("clock", {"C:\\Docs\\notes.pdf"}, {false});
    CHECK(rejected.action == WidgetDropAction::Rejected);
}

void testStackDotsAndSpring() {
    const auto dots = computeStackIndicatorDots(164.f, 164.f, 4, 2);
    CHECK(dots.size() == 4u);
    CHECK(!dots[0].active && !dots[1].active && dots[2].active && !dots[3].active);
    CHECK(dots[2].radius > dots[0].radius);
    CHECK(computeStackIndicatorDots(164.f, 164.f, 1, 0).empty());

    SpringScalar s{0.f, 0.f};
    bool moving = true;
    for (int i = 0; i < 200 && moving; ++i) {
        moving = s.step(1.0f, 1.0f / 60.0f);
    }
    CHECK(std::abs(s.value - 1.0f) < 0.01f);
}

void testGlassCursorSpecularAndTextureComplexity() {
    // 构造高频棋盘格复杂壁纸 vs 纯色壁纸，验证纹理复杂度检测与悬停追光响应
    BgraImage solid{96, 96, std::vector<std::uint8_t>(96u * 96u * 4u, 255u)};
    BgraImage busy{96, 96, std::vector<std::uint8_t>(96u * 96u * 4u, 255u)};
    for (std::uint32_t y = 0; y < 96; ++y) {
        for (std::uint32_t x = 0; x < 96; ++x) {
            const std::size_t idx = (static_cast<std::size_t>(y) * 96u + x) * 4u;
            solid.pixels[idx + 0] = 60;
            solid.pixels[idx + 1] = 70;
            solid.pixels[idx + 2] = 80;
            const std::uint8_t v = (((x / 2u) + (y / 2u)) & 1u) ? 235u : 25u;
            busy.pixels[idx + 0] = v;
            busy.pixels[idx + 1] = v;
            busy.pixels[idx + 2] = v;
        }
    }

    GlassParams gp{};
    gp.blur = 0.25f;
    gp.tintStrength = 0.20f;
    const auto palSolid = extractMonetPalette(solid);
    const auto palBusy = extractMonetPalette(busy);

    const auto resSolid = synthesizeGlassBackdrop(solid, WidgetMaterialKind::LiquidGlass, gp, palSolid, 24.f, 1.f, 1.f, true);
    const auto resBusy = synthesizeGlassBackdrop(busy, WidgetMaterialKind::LiquidGlass, gp, palBusy, 24.f, 1.f, 1.f, true);
    CHECK(resBusy.textureComplexity > 0.30f);
    CHECK(resSolid.textureComplexity < 0.05f);

    // 悬停追光在光标附近产生可观测亮部增益
    CursorHighlight ch{true, 0.25f, 0.25f, 1.0f};
    const auto resNoHover = synthesizeGlassBackdrop(solid, WidgetMaterialKind::LiquidGlass, gp, palSolid, 24.f, 1.f, 1.f, true);
    const auto resHover = synthesizeGlassBackdrop(solid, WidgetMaterialKind::LiquidGlass, gp, palSolid, 24.f, 1.f, 1.f, true, ch);
    const std::size_t probeIdx = (24u * 96u + 24u) * 4u;
    const int lumaBefore = resNoHover.image.pixels[probeIdx + 2] + resNoHover.image.pixels[probeIdx + 1] + resNoHover.image.pixels[probeIdx + 0];
    const int lumaAfter = resHover.image.pixels[probeIdx + 2] + resHover.image.pixels[probeIdx + 1] + resHover.image.pixels[probeIdx + 0];
    CHECK(lumaAfter > lumaBefore);
}

void testWidgetActionContractAndMusicSeek() {
    // 1) 强类型动作枚举编解码与双向一致
    CHECK(makeActionHitTag(WidgetActionId::None).empty());
    CHECK(makeActionHitTag(WidgetActionId::HydrationRecord) == "action:3");
    CHECK(makeActionHitTag(WidgetActionId::HabitIncrement) == "action:4");
    CHECK(makeActionHitTag(WidgetActionId::ToggleWhiteNoise) == "action:10");
    CHECK(makeActionHitTag(WidgetActionId::OpenSystemSettings) == "action:15");
    CHECK(makeActionHitTag(WidgetActionId::OpenBluetoothSettings) == "action:17");
    CHECK(makeActionHitTag(WidgetActionId::MediaToggle) == "action:19");
    CHECK(makeActionHitTag(WidgetActionId::OpenClipboard) == "action:21");
    CHECK(makeActionHitTag(WidgetActionId::LaunchPrimaryTarget) == "action:24");
    CHECK(makeActionHitTag(WidgetActionId::FocusReset) == "action:25");

    CHECK(parseActionHitTag("action:3") == 3);
    CHECK(parseActionHitTag("action:10") == 10);
    CHECK(parseActionHitTag("action:25") == 25);

    // 2) 非法动作标签严格拦截
    CHECK(!parseActionHitTag("").has_value());
    CHECK(!parseActionHitTag("action:").has_value());
    CHECK(!parseActionHitTag("action:0").has_value());
    CHECK(!parseActionHitTag("action:-3").has_value());
    CHECK(!parseActionHitTag("action:abc").has_value());
    CHECK(!parseActionHitTag("action:99").has_value());
    CHECK(!parseActionHitTag("action:109").has_value());
    CHECK(!parseActionHitTag("slider:music:h").has_value());

    // 3) 应用文件夹槽位索引边界（0..8 -> 100..108，越界回落 Configure）
    CHECK(makeAppFolderActionHitTag(0) == "action:100");
    CHECK(makeAppFolderActionHitTag(8) == "action:108");
    CHECK(makeAppFolderActionHitTag(9) == "action:1");
    CHECK(parseActionHitTag("action:100") == 100);
    CHECK(parseActionHitTag("action:108") == 108);
    CHECK(appFolderIndexFromActionCode(100) == 0u);
    CHECK(appFolderIndexFromActionCode(108) == 8u);
    CHECK(!appFolderIndexFromActionCode(99).has_value());
    CHECK(!appFolderIndexFromActionCode(109).has_value());

    // 4) 音乐进度条秒数换算与诚实门控
    const auto okMid = computeMusicSeekSeconds(0.5f, 240.0, true, true);
    CHECK(okMid.has_value() && std::abs(*okMid - 120.0) < 1e-6);
    const auto okClampHigh = computeMusicSeekSeconds(1.4f, 180.0, true, true);
    CHECK(okClampHigh.has_value() && std::abs(*okClampHigh - 180.0) < 1e-6);
    const auto okClampLow = computeMusicSeekSeconds(-0.2f, 180.0, true, true);
    CHECK(okClampLow.has_value() && std::abs(*okClampLow - 0.0) < 1e-6);

    // 无媒体、不支持 seek、零/负时长、NaN 均拒绝伪造跳转
    CHECK(!computeMusicSeekSeconds(0.5f, 240.0, false, true).has_value());
    CHECK(!computeMusicSeekSeconds(0.5f, 240.0, true, false).has_value());
    CHECK(!computeMusicSeekSeconds(0.5f, 0.0, true, true).has_value());
    CHECK(!computeMusicSeekSeconds(0.5f, -10.0, true, true).has_value());
    CHECK(!computeMusicSeekSeconds(std::nanf(""), 240.0, true, true).has_value());
    CHECK(!computeMusicSeekSeconds(0.5f, std::nan(""), true, true).has_value());
}

} // namespace

int main() {
    testSliderParsingAndDrag();
    testWidgetDropClassificationSecurity();
    testStackDotsAndSpring();
    testGlassCursorSpecularAndTextureComplexity();
    testWidgetActionContractAndMusicSeek();
    if (gFailures != 0) {
        std::fprintf(stderr, "desktop_widget_interaction_test FAILED (%d)\n", gFailures);
        return 1;
    }
    std::printf("desktop_widget_interaction_test PASS\n");
    return 0;
}
