#include "desktop_widget_glass_core.h"
#include "desktop_widget_interaction_core.h"
#include "desktop_widget_scheduler.h"

#include <cmath>
#include <cstdio>
#include <cstdlib>
#include <limits>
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

void testWidgetVolumeCommandContract() {
    // 1) 绝对音量 level（含 0/42/100 及越界钳位）
    {
        WidgetVolumePayloadInput in{};
        in.hasLevel = true;
        in.levelIsNumber = true;
        in.levelVal = 42.0;
        const auto cmd = parseWidgetVolumeCommand(in);
        CHECK(cmd.ok);
        CHECK(cmd.action == WidgetVolumeAction::SetAbsoluteLevel);
        CHECK(cmd.levelPct == 42);
    }
    {
        WidgetVolumePayloadInput in{};
        in.hasLevel = true;
        in.levelIsNumber = true;
        in.levelVal = -15.0;
        const auto cmd = parseWidgetVolumeCommand(in);
        CHECK(cmd.ok);
        CHECK(cmd.action == WidgetVolumeAction::SetAbsoluteLevel);
        CHECK(cmd.levelPct == 0);
    }
    {
        WidgetVolumePayloadInput in{};
        in.hasLevel = true;
        in.levelIsNumber = true;
        in.levelVal = 180.0;
        const auto cmd = parseWidgetVolumeCommand(in);
        CHECK(cmd.ok);
        CHECK(cmd.action == WidgetVolumeAction::SetAbsoluteLevel);
        CHECK(cmd.levelPct == 100);
    }
    // 非法 level（NaN / 非数值）必须报错
    {
        WidgetVolumePayloadInput in{};
        in.hasLevel = true;
        in.levelIsNumber = true;
        in.levelVal = std::numeric_limits<double>::quiet_NaN();
        const auto cmd = parseWidgetVolumeCommand(in);
        CHECK(!cmd.ok);
        CHECK(cmd.errorCode == "INVALID_VOLUME_LEVEL");
    }
    {
        WidgetVolumePayloadInput in{};
        in.hasLevel = true;
        in.levelIsNumber = false;
        const auto cmd = parseWidgetVolumeCommand(in);
        CHECK(!cmd.ok);
        CHECK(cmd.errorCode == "INVALID_VOLUME_LEVEL");
    }

    // 2) brightness 载荷必须显式拒绝（即使同时携带 level）
    {
        WidgetVolumePayloadInput in{};
        in.hasBrightness = true;
        in.hasLevel = true;
        in.levelIsNumber = true;
        in.levelVal = 50.0;
        const auto cmd = parseWidgetVolumeCommand(in);
        CHECK(!cmd.ok);
        CHECK(cmd.errorCode == "UNSUPPORTED_BRIGHTNESS");
    }

    // 3) 相对步进 step 与 mute 兼容
    {
        WidgetVolumePayloadInput in{};
        in.hasStep = true;
        in.stepIsNumber = true;
        in.stepVal = 7.0;
        in.mute = false;
        const auto cmd = parseWidgetVolumeCommand(in);
        CHECK(cmd.ok);
        CHECK(cmd.action == WidgetVolumeAction::AdjustRelative);
        CHECK(cmd.stepDelta == 2);
        CHECK(!cmd.muteToggle);
    }
    {
        WidgetVolumePayloadInput in{};
        in.mute = true;
        const auto cmd = parseWidgetVolumeCommand(in);
        CHECK(cmd.ok);
        CHECK(cmd.action == WidgetVolumeAction::AdjustRelative);
        CHECK(cmd.stepDelta == 0);
        CHECK(cmd.muteToggle);
    }
}

void testGlassClockShowSecondsScheduling() {
    // 默认或 showSeconds == false 时为分钟级
    CHECK(classifyWidgetSweepGranularity(L"glassClock", L"4x2", L"sculpted") == TimeGranularity::Minute);
    CHECK(classifyWidgetSweepGranularity(L"glassClock", L"4x2", L"sculpted", false) == TimeGranularity::Minute);
    // showSeconds == true 时为秒级
    CHECK(classifyWidgetSweepGranularity(L"glassClock", L"4x2", L"sculpted", true) == TimeGranularity::Second);
    CHECK(classifyWidgetSweepGranularity(L"glassClock", L"5x2", L"editorial", true) == TimeGranularity::Second);
    // 时间桶在跨秒时必须推进
    const LocalClockTime t0{2026, 6, 15, 10, 20, 30, 100, 1000};
    const LocalClockTime t1{2026, 6, 15, 10, 20, 31, 100, 2000};
    CHECK(computeTimeBucket(TimeGranularity::Minute, t0) == computeTimeBucket(TimeGranularity::Minute, t1));
    CHECK(computeTimeBucket(TimeGranularity::Second, t0) != computeTimeBucket(TimeGranularity::Second, t1));
}

} // namespace

int main() {
    testSliderParsingAndDrag();
    testWidgetDropClassificationSecurity();
    testStackDotsAndSpring();
    testGlassCursorSpecularAndTextureComplexity();
    testWidgetVolumeCommandContract();
    testGlassClockShowSecondsScheduling();
    if (gFailures != 0) {
        std::fprintf(stderr, "desktop_widget_interaction_test FAILED (%d)\n", gFailures);
        return 1;
    }
    std::printf("desktop_widget_interaction_test PASS\n");
    return 0;
}
