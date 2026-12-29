// 跨平台纯 C++23 双语字典完整性、Locale 归一化与动态文本宽度排版单元测试。

#include "consent_i18n.h"
#include "i18n_catalog.h"
#include "i18n_core.h"
#include "i18n_layout_core.h"

#include <cmath>
#include <cstdlib>
#include <iostream>
#include <string>
#include <string_view>

namespace {

int gFailures = 0;

void check(bool cond, const char* expr, int line) {
    if (!cond) {
        std::cerr << "[FAIL] line " << line << ": " << expr << "\n";
        ++gFailures;
    }
}

#define CHECK(expr) check((expr), #expr, __LINE__)

void testLocaleNormalizationAndResolution() {
    using namespace island::i18n;
    CHECK(parseLocale("") == Locale::ZhCN);
    CHECK(parseLocale("zh") == Locale::ZhCN);
    CHECK(parseLocale("zh-CN") == Locale::ZhCN);
    CHECK(parseLocale("zh_cn") == Locale::ZhCN);
    CHECK(parseLocale("invalid-xx") == Locale::ZhCN);
    CHECK(parseLocale("en") == Locale::EnUS);
    CHECK(parseLocale("en-US") == Locale::EnUS);
    CHECK(parseLocale("EN_us") == Locale::EnUS);
    CHECK(parseLocale("en-GB") == Locale::EnUS);
    CHECK(parseLocaleWide(L"en-US") == Locale::EnUS);
    CHECK(parseLocaleWide(L"zh-CN") == Locale::ZhCN);
    CHECK(parseLocaleWide(L"") == Locale::ZhCN);

    CHECK(resolveLocale("en-US", "zh-CN") == Locale::EnUS);
    CHECK(resolveLocale("zh-CN", "en-US") == Locale::ZhCN);
    CHECK(resolveLocale("", "en-US") == Locale::EnUS);
    CHECK(resolveLocale("", "") == Locale::ZhCN);

    // 验证 consent_i18n 与核心 i18n 解析源完全一致
    CHECK(island::consent_i18n::normalizeConsentLocale("en_US") == "en-US");
    CHECK(island::consent_i18n::resolveConsentLocale("", "en-GB") == "en-US");
    CHECK(island::consent_i18n::resolveConsentLocale("zh-CN", "en-US") == "zh-CN");
}

void testCatalogCompletenessAndHotSwitch() {
    using namespace island::i18n;
    CHECK(kTextKeyCount >= 700u);

    for (size_t i = 0; i < kTextKeyCount; ++i) {
        const auto key = static_cast<TextKey>(i);
        const auto zhU8 = textUtf8(Locale::ZhCN, key);
        const auto enU8 = textUtf8(Locale::EnUS, key);
        const auto zhW = textWide(Locale::ZhCN, key);
        const auto enW = textWide(Locale::EnUS, key);
        CHECK(!zhU8.empty());
        CHECK(!enU8.empty());
        CHECK(!zhW.empty());
        CHECK(!enW.empty());
        CHECK(textCStr(Locale::ZhCN, key)[0] != '\0');
        CHECK(textCStr(Locale::EnUS, key)[0] != '\0');
        CHECK(textWCStr(Locale::ZhCN, key)[0] != L'\0');
        CHECK(textWCStr(Locale::EnUS, key)[0] != L'\0');
    }

    // 热切换测试：zh-CN <-> en-US
    setActiveLocale(Locale::ZhCN);
    CHECK(trUtf8(TextKey::CommonTodoTitle) == "待办");
    CHECK(trWide(TextKey::HostTrayExit) == L"退出");

    setActiveLocale(Locale::EnUS);
    CHECK(trUtf8(TextKey::CommonTodoTitle) == "To-Do");
    CHECK(trWide(TextKey::HostTrayExit) == L"Exit");

    // 命名占位符插值测试
    const std::string zhTodo = formatUtf8(
        Locale::ZhCN, TextKey::IslandTodoSummaryFmt, {{"remaining", "3"}, {"done", "5"}});
    const std::string enTodo = formatUtf8(
        Locale::EnUS, TextKey::IslandTodoSummaryFmt, {{"remaining", "3"}, {"done", "5"}});
    CHECK(zhTodo == "剩 3 项，已完成 5");
    CHECK(enTodo == "3 left · 5 done");

    // 运行期动态 std::vformat 测试（验证右值实参兼容）
    const std::wstring enScale = vformatWide(trWide(TextKey::WidgetMenuScaleFmt), 125 + 25);
    CHECK(enScale == L"Scale  150%");

    // 恢复默认语言
    setActiveLocale(Locale::ZhCN);
}

void testDynamicTextLayoutAndEllipsis() {
    using namespace island::i18n_layout;

    // 1. 待办头部：中文短标题（34px）与原 96.f 坐标保持视觉等价
    const auto zhHead = computeInlineTitleDetailSlots(52.f, 260.f, 34.f, 10.f, 28.f, 48.f);
    CHECK(zhHead.titleX == 52.f);
    CHECK(zhHead.titleW == 34.f);
    CHECK(zhHead.detailX == 96.f);
    CHECK(zhHead.detailW == 164.f);
    CHECK(zhHead.detailVisible);

    // 2. 待办头部：英文标题（54px）动态右移 detailX，绝不重叠
    const auto enHead = computeInlineTitleDetailSlots(52.f, 260.f, 54.f, 10.f, 28.f, 48.f);
    CHECK(enHead.titleW == 54.f);
    CHECK(enHead.detailX == 116.f);
    CHECK(enHead.detailX >= enHead.titleX + enHead.titleW + 10.f);
    CHECK(enHead.detailX + enHead.detailW <= 260.f + 0.001f);
    CHECK(enHead.detailVisible);

    // 3. 超长英文标题边界：压缩标题宽度并为副标题保留最小可读宽度
    const auto longHead = computeInlineTitleDetailSlots(52.f, 260.f, 400.f, 10.f, 28.f, 48.f);
    CHECK(longHead.titleW == 150.f);
    CHECK(longHead.detailX == 212.f);
    CHECK(longHead.detailW == 48.f);
    CHECK(longHead.detailVisible);

    // 4. 极窄容器边界：不足以同时放标题和副标题时隐藏副标题，不出现负宽度
    const auto tinyHead = computeInlineTitleDetailSlots(52.f, 100.f, 80.f, 10.f, 28.f, 48.f);
    CHECK(tinyHead.titleW == 48.f);
    CHECK(tinyHead.detailW == 0.f);
    CHECK(!tinyHead.detailVisible);

    // 5. 待办行右侧悬停操作（Snooze / Remind Later）动态宽度测试
    const auto rowShort = computeTrailingActionSlots(16.f, 340.f, 38.f, 12.f, 10.f, 46.f, 48.f, 120.f, 80.f);
    CHECK(rowShort.mainX == 54.f);
    CHECK(rowShort.actionW == 50.f);
    CHECK(rowShort.mainX + rowShort.mainW + 10.f <= rowShort.actionX + 0.001f);
    CHECK(rowShort.actionX + rowShort.actionW <= 344.f + 0.001f);

    const auto rowLong = computeTrailingActionSlots(16.f, 340.f, 38.f, 12.f, 10.f, 180.f, 48.f, 120.f, 80.f);
    CHECK(rowLong.actionW == 120.f);
    CHECK(rowLong.mainW >= 80.f);

    // 6. UTF-8 码点安全省略裁剪（中英文混排不断裂多字节字符）
    auto fakeMeasure = [](std::string_view s) -> float {
        float w = 0.f;
        for (size_t i = 0; i < s.size();) {
            const auto b = static_cast<unsigned char>(s[i]);
            if ((b & 0x80u) == 0u) {
                w += 7.f;
                i += 1u;
            } else if ((b & 0xE0u) == 0xC0u) {
                w += 10.f;
                i += 2u;
            } else if ((b & 0xF0u) == 0xE0u) {
                w += 14.f;
                i += 3u;
            } else {
                w += 14.f;
                i += 4u;
            }
        }
        return w;
    };
    const std::string clippedEn = ellipsizeUtf8("Very long English task reminder title", 90.f, fakeMeasure);
    CHECK(fakeMeasure(clippedEn) <= 90.f);
    CHECK(clippedEn.ends_with("\xE2\x80\xA6"));

    const std::string clippedZh = ellipsizeUtf8("这是一条非常长的中文待办任务标题用于测试截断", 70.f, fakeMeasure);
    CHECK(fakeMeasure(clippedZh) <= 70.f);
    CHECK(clippedZh.ends_with("\xE2\x80\xA6"));
    // 验证最后一个省略号之前没有半截 UTF-8 字节
    const std::string_view prefix(clippedZh.data(), clippedZh.size() - 3u);
    CHECK((prefix.size() % 3u) == 0u);
}

} // namespace

int main() {
    testLocaleNormalizationAndResolution();
    testCatalogCompletenessAndHotSwitch();
    testDynamicTextLayoutAndEllipsis();
    if (gFailures > 0) {
        std::cerr << "i18n_and_layout_test FAILED: " << gFailures << " assertions failed.\n";
        return EXIT_FAILURE;
    }
    std::cout << "i18n_and_layout_test PASSED (keys=" << island::i18n::kTextKeyCount << ").\n";
    return EXIT_SUCCESS;
}
