#include "desktop_widget_glass_core.h"
#include "desktop_widget_interaction_core.h"
#include "desktop_widget_scheduler.h"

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

void testDeclarativeAndAiAgentBoardSchedulingAndHash() {
    // 1. declarative 归类为 Minute 粒度，aiAgentBoard 保持事件驱动 None 粒度
    CHECK(classifyWidgetTimeGranularity(L"declarative", L"2x2") == TimeGranularity::Minute);
    CHECK(classifyWidgetTimeGranularity(L"aiAgentBoard", L"2x2") == TimeGranularity::None);

    // 2. 仅有 declarative 组件在桌面时，等待超时必须指向下一个整分边界而非无限阻塞
    const WidgetScheduleEntry declOnly[] = {
        WidgetScheduleEntry{classifyWidgetTimeGranularity(L"declarative", L"2x2"), false, false, 0u},
    };
    LocalClockTime now{};
    now.hour = 14;
    now.minute = 25;
    now.second = 12;
    now.millisecond = 250;
    const std::uint32_t waitMs = computeDesktopWaitTimeoutMs(declOnly, now);
    CHECK(waitMs != kInfiniteWaitMs);
    CHECK(waitMs > 47'000u && waitMs <= 48'500u);

    // 3. ContentHasher 对 aiSessions 与 systemMetrics 变化敏感（确保 shouldRepaintWidget 正确触发重绘）
    auto hashAi = [](std::wstring_view state, std::wstring_view status, std::uint32_t count) {
        ContentHasher h;
        h.mixString(L"aiAgentBoard");
        h.mixU32(count);
        h.mixString(state);
        h.mixString(status);
        return h.finish();
    };
    const std::uint64_t ai1 = hashAi(L"running", L"editing", 1);
    const std::uint64_t ai2 = hashAi(L"approval", L"waiting", 1);
    CHECK(ai1 != ai2);
    CHECK(shouldRepaintWidget(false, true, false, ai2, ai1));
    CHECK(!shouldRepaintWidget(false, true, false, ai1, ai1));

    auto hashDeclMetrics = [](int cpu, int mem, int battery) {
        ContentHasher h;
        h.mixString(L"declarative");
        h.mixU32(static_cast<std::uint32_t>(cpu));
        h.mixU32(static_cast<std::uint32_t>(mem));
        h.mixU32(static_cast<std::uint32_t>(battery));
        return h.finish();
    };
    const std::uint64_t m1 = hashDeclMetrics(12, 48, 85);
    const std::uint64_t m2 = hashDeclMetrics(76, 48, 85);
    CHECK(m1 != m2);
    CHECK(shouldRepaintWidget(false, true, false, m2, m1));
}

} // namespace

int main() {
    testSliderParsingAndDrag();
    testWidgetDropClassificationSecurity();
    testStackDotsAndSpring();
    testGlassCursorSpecularAndTextureComplexity();
    testDeclarativeAndAiAgentBoardSchedulingAndHash();
    if (gFailures != 0) {
        std::fprintf(stderr, "desktop_widget_interaction_test FAILED (%d)\n", gFailures);
        return 1;
    }
    std::printf("desktop_widget_interaction_test PASS\n");
    return 0;
}
