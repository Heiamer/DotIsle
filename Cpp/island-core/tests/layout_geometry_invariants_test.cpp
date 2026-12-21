#include "a11y_policy.h"
#include "activity.h"
#include "activity_pills.h"
#include "apple_hig.h"
#include "floating_menu.h"
#include "i18n.h"
#include "music.h"
#include "overlay_geometry.h"
#include "persistent.h"
#include "quick_bar_model.h"
#include "surface_layout.h"
#include "widget_popover.h"

#include <algorithm>
#include <array>
#include <cmath>
#include <cstdint>
#include <filesystem>
#include <iostream>
#include <string>
#include <string_view>
#include <vector>

namespace {

int gFailures = 0;

void check(bool cond, const std::string& msg, int line) {
    if (!cond) {
        std::cerr << "[FAIL] line " << line << ": " << msg << "\n";
        ++gFailures;
    }
}

#define CHECK_MSG(expr, msg) check((expr), (msg), __LINE__)

struct NamedBox {
    std::string name;
    island::Box box{};
};

bool isFiniteBox(const island::Box& b) noexcept {
    return std::isfinite(b.left) && std::isfinite(b.top) && std::isfinite(b.width) && std::isfinite(b.height);
}

bool isPositiveBox(const island::Box& b) noexcept {
    return isFiniteBox(b) && b.width > 0.f && b.height > 0.f;
}

bool isInsideContainer(const island::Box& b, float containerW, float containerH, float tol = 0.01f) noexcept {
    return isPositiveBox(b) && b.left >= -tol && b.top >= -tol && (b.left + b.width) <= (containerW + tol) &&
           (b.top + b.height) <= (containerH + tol);
}

float overlapArea(const island::Box& a, const island::Box& b) noexcept {
    if (!isPositiveBox(a) || !isPositiveBox(b)) return 0.f;
    const float x0 = std::max(a.left, b.left);
    const float y0 = std::max(a.top, b.top);
    const float x1 = std::min(a.left + a.width, b.left + b.width);
    const float y1 = std::min(a.top + a.height, b.top + b.height);
    if (x1 <= x0 || y1 <= y0) return 0.f;
    return (x1 - x0) * (y1 - y0);
}

island::Box fromOverlayRect(const island::overlay::RectF& r) noexcept {
    return {r.left, r.top, r.width(), r.height()};
}

island::Box fromPersistentRect(const island::persistent::RectF& r) noexcept {
    return {r.left, r.top, r.width(), r.height()};
}

void verifyContainerAndNoOverlap(const std::string& ctx, float containerW, float containerH,
                                 const std::vector<NamedBox>& items, bool requireStrictBounds = true) {
    for (const auto& item : items) {
        CHECK_MSG(isPositiveBox(item.box), ctx + " [" + item.name + "] must have finite positive size");
        if (requireStrictBounds) {
            CHECK_MSG(isInsideContainer(item.box, containerW, containerH),
                      ctx + " [" + item.name + "] overflows container bounds");
        }
    }
    for (size_t i = 0; i < items.size(); ++i) {
        for (size_t j = i + 1; j < items.size(); ++j) {
            const float area = overlapArea(items[i].box, items[j].box);
            CHECK_MSG(area <= 0.01f, ctx + " overlap between [" + items[i].name + "] and [" + items[j].name +
                                         "] area=" + std::to_string(area));
        }
    }
}

void verifyHorizontalPositiveGaps(const std::string& ctx, const std::vector<NamedBox>& orderedLeftToRight) {
    for (size_t i = 1; i < orderedLeftToRight.size(); ++i) {
        const float prevRight = orderedLeftToRight[i - 1].box.left + orderedLeftToRight[i - 1].box.width;
        const float gap = orderedLeftToRight[i].box.left - prevRight;
        CHECK_MSG(std::isfinite(gap) && gap > 0.f, ctx + " non-positive horizontal gap (" + std::to_string(gap) +
                                                       ") between [" + orderedLeftToRight[i - 1].name + "] and [" +
                                                       orderedLeftToRight[i].name + "]");
    }
}

void verifyMinHitTarget(const std::string& ctx, const std::string& name, const island::Box& box,
                        float minDip = island::kMinHitTargetDip) {
    CHECK_MSG(isPositiveBox(box) && box.width >= minDip - 0.01f && box.height >= minDip - 0.01f,
              ctx + " [" + name + "] hit target " + std::to_string(box.width) + "x" + std::to_string(box.height) +
                  " < " + std::to_string(minDip) + " DIP");
}

std::filesystem::path findRepoRoot() {
#ifdef DOTISLE_REPO_ROOT
    {
        std::filesystem::path configured(DOTISLE_REPO_ROOT);
        if (std::filesystem::is_regular_file(configured / "Assets" / "Locales" / "zh-CN.json")) {
            return configured;
        }
    }
#endif
    auto cur = std::filesystem::current_path();
    for (int i = 0; i < 6; ++i) {
        if (std::filesystem::is_regular_file(cur / "Assets" / "Locales" / "zh-CN.json")) return cur;
        if (!cur.has_parent_path() || cur == cur.parent_path()) break;
        cur = cur.parent_path();
    }
    return {};
}

// 1. Compact pill & persistent strip invariants across 100% / 150% / 200% DPI.
void testCompactPillAndPersistentStripInvariants() {
    using namespace island::persistent;
    constexpr std::array<unsigned, 3> kDpis{96u, 144u, 192u};
    constexpr std::array<float, 5> kCompactWidths{140.f, 172.f, 180.f, 250.f, 320.f};

    for (unsigned dpi : kDpis) {
        const float scale = island::overlay::dpiToScale(dpi);
        const std::string dpiTag = "dpi=" + std::to_string(dpi);
        const float stroke = island::apple_hig::innerStrokeWidthForScale(scale);
        CHECK_MSG(std::isfinite(stroke) && stroke >= 0.5f && stroke <= 1.0f, dpiTag + " innerStrokeWidth");

        for (float totalW : kCompactWidths) {
            const auto slots = island::apple_hig::computeCompactSlots(totalW, 64.f);
            const island::Box lead{slots.leadingX, 8.f, slots.leadingW, island::apple_hig::kCompactHeightDip - 16.f};
            std::vector<NamedBox> boxes{{"leading", lead}};
            if (slots.showTrailing) {
                const island::Box trail{slots.trailingX, 8.f, slots.trailingW,
                                        island::apple_hig::kCompactHeightDip - 16.f};
                boxes.push_back({"trailing", trail});
                verifyHorizontalPositiveGaps(dpiTag + " compact(w=" + std::to_string(totalW) + ")", boxes);
            }
            verifyContainerAndNoOverlap(dpiTag + " compact(w=" + std::to_string(totalW) + ")", totalW,
                                        island::apple_hig::kCompactHeightDip, boxes);
            const long pxW = island::overlay::dipToPxCeil(totalW, scale);
            const long pxH = island::overlay::dipToPxCeil(island::apple_hig::kCompactHeightDip, scale);
            CHECK_MSG(pxW > 0 && pxH > 0, dpiTag + " compact pixel dimensions positive");
        }

        // Persistent inline strip (Stacked & Inline) and PillGrouped bar across short/long media copy.
        for (auto style : {StripStyle::Stacked, StripStyle::Inline}) {
            auto cfg = Config::defaults();
            cfg.mode = Mode::AlwaysOn;
            cfg.layoutStyle = LayoutStyle::InlineStrip;
            cfg.stripStyle = style;
            cfg.stripMaxTiles = 6;
            for (auto& w : cfg.widgets)
                w.enabled = true;

            for (float monW : {1024.f, 1920.f}) {
                const auto strip = buildStripTiles(cfg, monW, 1.0f);
                CHECK_MSG(std::isfinite(strip.totalWidthDip) && strip.totalWidthDip > 0.f,
                          dpiTag + " strip totalWidthDip positive");
                std::vector<NamedBox> tiles;
                for (size_t i = 0; i < strip.tiles.size(); ++i) {
                    const auto& tile = strip.tiles[i];
                    tiles.push_back({"tile_" + std::to_string(i), {tile.x, 4.f, tile.width, 34.f}});
                }
                verifyContainerAndNoOverlap(dpiTag + " inlineStrip(mon=" + std::to_string(monW) + ")",
                                            strip.totalWidthDip, 42.f, tiles);
                verifyHorizontalPositiveGaps(dpiTag + " inlineStrip", tiles);
            }
        }

        // PillGrouped persistent strip with short & long bilingual media strings.
        for (const wchar_t* media : {L"Play", L"周杰伦 - 晴天 (Live 2026 超长副标题测试)",
                                     L"Symphony No. 9 in D Minor Op. 125 — Extended Philharmonic Edition"}) {
            auto cfg = Config::defaults();
            cfg.mode = Mode::AlwaysOn;
            cfg.stripStyle = StripStyle::PillGrouped;
            PillBarMetrics metrics{};
            metrics.hasMediaTitle = true;
            metrics.mediaText = media;
            metrics.hasWeather = true;
            const auto bar = buildPillBarLayout(cfg, metrics, 1920.f, 1.0f);
            CHECK_MSG(std::isfinite(bar.totalWidthDip) && bar.totalWidthDip > 0.f && bar.totalHeightDip == 42.f,
                      dpiTag + " pillBar dimensions valid");

            std::vector<NamedBox> groups;
            for (size_t i = 0; i < bar.groups.size(); ++i) {
                groups.push_back({"group_" + std::to_string(i), fromPersistentRect(bar.groups[i].rect)});
            }
            verifyContainerAndNoOverlap(dpiTag + " pillBarGroups", bar.totalWidthDip, bar.totalHeightDip, groups);
            verifyHorizontalPositiveGaps(dpiTag + " pillBarGroups", groups);

            std::vector<NamedBox> zones;
            for (const auto& hz : bar.hitZones) {
                const auto box = fromPersistentRect(hz.rect);
                zones.push_back({"zone_" + std::to_string(zones.size()), box});
                verifyMinHitTarget(dpiTag + " pillBarHitZone", "zone", box);
            }
            verifyContainerAndNoOverlap(dpiTag + " pillBarHitZones", bar.totalWidthDip, bar.totalHeightDip, zones);
        }

        // Compact pager, dual live-activity, and edge-peek frame plan hit targets.
        {
            auto cfg = Config::defaults();
            cfg.mode = Mode::AlwaysOn;
            cfg.layoutStyle = LayoutStyle::CompactPager;
            RuntimeInputs in{};
            in.liveActivities.push_back(
                LiveActivity{L"m1", L"music", L"Song", L"Artist", 20, true, true, true, 0, 0.4f});
            in.liveActivities.push_back(
                LiveActivity{L"t1", L"timer", L"Focus", L"24:59", 30, true, true, false, 0, 0.5f});
            const auto fp = resolveIslandFrameState(1000, in, cfg);
            CHECK_MSG(std::isfinite(fp.targetWidthDip) && fp.targetWidthDip >= island::persistent::kMinHitTargetDip &&
                          fp.targetHeightDip >= island::persistent::kMinHitTargetDip,
                      dpiTag + " framePlan dual target dims >= 24 DIP");

            for (auto anchor : {EdgeAnchor::Top, EdgeAnchor::Left, EdgeAnchor::Right}) {
                auto edgeCfg = Config::defaults();
                edgeCfg.mode = Mode::EdgePeek;
                edgeCfg.edgePeekAnchor = anchor;
                RuntimeInputs idleIn{};
                const auto edgeFp = resolveIslandFrameState(1000, idleIn, edgeCfg);
                CHECK_MSG(edgeFp.hitWidthDip >= island::persistent::kMinHitTargetDip &&
                              edgeFp.hitHeightDip >= island::persistent::kMinHitTargetDip,
                          dpiTag + " edgePeek hit dims >= 24 DIP");
            }
        }
    }
}

// 2. Expanded Music Card invariants across 100% / 150% / 200% DPI.
void testExpandedMusicCardInvariants() {
    constexpr std::array<unsigned, 3> kDpis{96u, 144u, 192u};
    const float w = island::ActivityLayout::width;
    const float h = island::ActivityLayout::height;

    for (unsigned dpi : kDpis) {
        const float scale = island::overlay::dpiToScale(dpi);
        const std::string ctx = "music_expanded(dpi=" + std::to_string(dpi) + ")";
        const island::MusicLayout ml(w, scale);

        CHECK_MSG(std::isfinite(ml.railWidth) && ml.railWidth > 100.f, ctx + " railWidth valid");
        const island::Box seekRail{island::MusicLayout::railLeft, island::MusicLayout::railY - 12.f, ml.railWidth,
                                   24.f};
        const island::Box sessionHit = island::MusicLayout::sessionHitBox(w);
        verifyMinHitTarget(ctx, "sessionSwitch", sessionHit);
        verifyMinHitTarget(ctx, "seekRail", seekRail);

        std::vector<NamedBox> transport;
        std::vector<NamedBox> allInteractive{{"sessionSwitch", sessionHit}, {"seekRail", seekRail}};
        for (size_t i = 0; i < ml.buttons.size(); ++i) {
            const auto& b = ml.buttons[i];
            const island::Box box{b.center - b.size * 0.5f, island::MusicLayout::row - b.size * 0.5f, b.size, b.size};
            const std::string name = "btn_" + std::to_string(i);
            verifyMinHitTarget(ctx, name, box);
            transport.push_back({name, box});
            allInteractive.push_back({name, box});
            CHECK_MSG(ml.hit(b.center, island::MusicLayout::row) == b.control, ctx + " hit round-trip " + name);
        }
        verifyHorizontalPositiveGaps(ctx + " transportRow", transport);
        verifyContainerAndNoOverlap(ctx, w, h, allInteractive);
    }
}

// 3. All Expanded Activity Cards (todo, inbox, clipboard, shelf, calendar/extension, aiSession, im, timer, quota, clock)
//    across zh-CN & en-US locales and 100% / 150% / 200% DPI.
void testExpandedActivityCardsInvariants(const std::filesystem::path& repoRoot) {
    constexpr std::array<unsigned, 3> kDpis{96u, 144u, 192u};
    const float w = island::ActivityLayout::width;

    for (const char* locale : {"zh-CN", "en-US"}) {
        island::i18n::setSystemLocaleOverrideForTest(locale);
        island::i18n::init(repoRoot, locale);

        const auto pillsRunning = island::currentActivityPillMetrics(false);
        const auto pillsPaused = island::currentActivityPillMetrics(true);

        for (unsigned dpi : kDpis) {
            const float scale = island::overlay::dpiToScale(dpi);
            const std::string baseTag = std::string(locale) + "@dpi" + std::to_string(dpi);
            const island::Box closeVis = island::ActivityLayout::closeBox(w);

            // 3a. Todo card
            {
                island::Activity card{};
                card.card = island::Card::todo;
                card.todoRows.resize(3);
                const float h = island::ActivityLayout::expandedHeight(card);
                const auto closeHit = island::ActivityLayout::closeHitBox(w, pillsRunning);
                const auto todoNewHit = island::ActivityLayout::todoNewHitBox(w, pillsRunning);
                const auto todoFooterHit = island::ActivityLayout::todoFooterHitBox(w, h, pillsRunning);
                const auto viewport = island::ActivityLayout::todoViewport(w, h);
                const island::Box titleSlot{18.f, 12.f, std::max(0.f, todoNewHit.left - 24.f), 22.f};

                verifyMinHitTarget(baseTag + " todo", "closeHit", closeHit);
                verifyMinHitTarget(baseTag + " todo", "todoNewHit", todoNewHit);
                verifyMinHitTarget(baseTag + " todo", "todoFooterHit", todoFooterHit);
                verifyContainerAndNoOverlap(baseTag + " todo", w, h,
                                            {{"title", titleSlot},
                                             {"todoNew", todoNewHit},
                                             {"close", closeHit},
                                             {"viewport", viewport},
                                             {"footer", todoFooterHit}});
                CHECK_MSG(island::overlay::dipToPxCeil(w, scale) > 0 && island::overlay::dipToPxCeil(h, scale) > 0,
                          baseTag + " todo pixel size");
            }

            // 3b. Inbox / Notifications card
            {
                island::Activity card{};
                card.card = island::Card::inbox;
                card.inboxRows.resize(3);
                const float h = island::ActivityLayout::expandedHeight(card);
                const auto closeHit = island::ActivityLayout::closeHitBox(w, pillsRunning);
                const auto markAll = island::ActivityLayout::inboxMarkAllBox(w, pillsRunning);
                const auto markAllHit = island::ActivityLayout::inboxMarkAllHitBox(w, pillsRunning);
                const auto footer = island::ActivityLayout::inboxFooterBox(w, h, pillsRunning);
                const auto footerHit = island::ActivityLayout::inboxFooterHitBox(w, h, pillsRunning);
                const island::Box titleSlot{18.f, 12.f, std::max(0.f, markAll.left - 24.f), 22.f};
                verifyMinHitTarget(baseTag + " inbox", "markAllHit", markAllHit);
                verifyMinHitTarget(baseTag + " inbox", "footerHit", footerHit);
                std::vector<NamedBox> boxes{
                    {"title", titleSlot}, {"markAll", markAll}, {"close", closeVis}, {"footer", footer}};
                std::vector<NamedBox> hitBoxes{
                    {"markAllHit", markAllHit}, {"closeHit", closeHit}, {"footerHit", footerHit}};
                for (int r = 0; r < 3; ++r) {
                    const auto dismiss = island::ActivityLayout::inboxRowDismissBox(w, r);
                    const auto dismissHit = island::ActivityLayout::inboxRowDismissHitBox(w, r);
                    verifyMinHitTarget(baseTag + " inbox", "rowDismissHit_" + std::to_string(r), dismissHit);
                    const island::Box rowText{18.f, 40.f + static_cast<float>(r) * 32.f + 4.f,
                                              std::max(0.f, dismiss.left - 24.f), 24.f};
                    boxes.push_back({"rowText_" + std::to_string(r), rowText});
                    boxes.push_back({"rowDismiss_" + std::to_string(r), dismiss});
                    hitBoxes.push_back({"rowDismissHit_" + std::to_string(r), dismissHit});
                }
                verifyHorizontalPositiveGaps(baseTag + " inboxHeader",
                                             {{"title", titleSlot}, {"markAll", markAll}, {"close", closeVis}});
                verifyContainerAndNoOverlap(baseTag + " inbox", w, h, boxes);
                verifyContainerAndNoOverlap(baseTag + " inboxHits", w, h, hitBoxes);
            }

            // 3c. Clipboard card (running & paused)
            for (bool paused : {false, true}) {
                const auto& pm = paused ? pillsPaused : pillsRunning;
                island::Activity card{};
                card.card = island::Card::clipboard;
                card.clipboardRows.resize(3);
                const float h = island::ActivityLayout::expandedHeight(card);
                const auto closeHit = island::ActivityLayout::closeHitBox(w, pm);
                const auto pauseBox = island::ActivityLayout::clipboardPauseBox(w, pm);
                const auto pauseHit = island::ActivityLayout::clipboardPauseHitBox(w, pm);
                const auto clearBox = island::ActivityLayout::clipboardClearBox(w, pm);
                const auto clearHit = island::ActivityLayout::clipboardClearHitBox(w, pm);
                const auto searchBox = island::ActivityLayout::clipboardSearchBox(w);
                verifyMinHitTarget(baseTag + " clipboard", "pauseHit", pauseHit);
                verifyMinHitTarget(baseTag + " clipboard", "clearHit", clearHit);
                const island::Box titleSlot{18.f, 12.f, std::max(0.f, pauseBox.left - 24.f), 22.f};
                std::vector<NamedBox> boxes{{"title", titleSlot},
                                            {"pause", pauseBox},
                                            {"clear", clearBox},
                                            {"close", closeVis},
                                            {"search", searchBox}};
                std::vector<NamedBox> hitBoxes{
                    {"pauseHit", pauseHit}, {"clearHit", clearHit}, {"closeHit", closeHit}, {"search", searchBox}};
                for (int r = 0; r < island::ActivityLayout::clipboardVisibleRows; ++r) {
                    const auto pin = island::ActivityLayout::clipboardPinBox(w, r);
                    const auto del = island::ActivityLayout::clipboardDeleteBox(w, r);
                    const auto pinHit = island::ActivityLayout::clipboardPinHitBox(w, r);
                    const auto delHit = island::ActivityLayout::clipboardDeleteHitBox(w, r);
                    verifyMinHitTarget(baseTag + " clipboard", "pinHit_" + std::to_string(r), pinHit);
                    verifyMinHitTarget(baseTag + " clipboard", "delHit_" + std::to_string(r), delHit);
                    const island::Box rowText{18.f,
                                              island::ActivityLayout::clipboardListTop +
                                                  static_cast<float>(r) * island::ActivityLayout::clipboardRowHeight +
                                                  4.f,
                                              std::max(0.f, pin.left - 24.f), 22.f};
                    verifyHorizontalPositiveGaps(baseTag + " clipboardRow" + std::to_string(r),
                                                 {{"text", rowText}, {"pin", pin}, {"del", del}});
                    boxes.push_back({"rowText_" + std::to_string(r), rowText});
                    boxes.push_back({"pin_" + std::to_string(r), pin});
                    boxes.push_back({"del_" + std::to_string(r), del});
                    hitBoxes.push_back({"pinHit_" + std::to_string(r), pinHit});
                    hitBoxes.push_back({"delHit_" + std::to_string(r), delHit});
                }
                verifyHorizontalPositiveGaps(
                    baseTag + " clipboardHeader",
                    {{"title", titleSlot}, {"pause", pauseBox}, {"clear", clearBox}, {"close", closeVis}});
                verifyContainerAndNoOverlap(baseTag + " clipboard(paused=" + std::to_string(paused) + ")", w, h, boxes);
                verifyContainerAndNoOverlap(baseTag + " clipboardHits(paused=" + std::to_string(paused) + ")", w, h,
                                            hitBoxes);
            }

            // 3d. Shelf card (1..4 chips)
            for (unsigned chipCount = 1; chipCount <= 4; ++chipCount) {
                island::Activity card{};
                card.card = island::Card::shelf;
                card.shelfRows.resize(chipCount);
                const float h = island::ActivityLayout::expandedHeight(card);
                const auto btns = island::ActivityLayout::shelfButtons(w, h);
                std::vector<NamedBox> boxes{
                    {"close", closeVis}, {"dragAll", btns[0].second}, {"clear", btns[1].second}};
                verifyMinHitTarget(baseTag + " shelf", "dragAll", btns[0].second);
                verifyMinHitTarget(baseTag + " shelf", "clear", btns[1].second);
                verifyHorizontalPositiveGaps(baseTag + " shelfButtons",
                                             {{"dragAll", btns[0].second}, {"clear", btns[1].second}});
                std::vector<NamedBox> removeHitBoxes;
                for (unsigned i = 0; i < chipCount; ++i) {
                    const auto chip = island::ActivityLayout::shelfChipBox(w, h, i, chipCount);
                    const auto rem = island::ActivityLayout::shelfChipRemoveBox(chip);
                    const auto remHit = island::ActivityLayout::shelfChipRemoveHitBox(chip);
                    verifyMinHitTarget(baseTag + " shelf", "chipRemoveHit_" + std::to_string(i), remHit);
                    CHECK_MSG(isPositiveBox(rem) && rem.left >= chip.left &&
                                  rem.left + rem.width <= chip.left + chip.width && rem.top >= chip.top &&
                                  rem.top + rem.height <= chip.top + chip.height,
                              baseTag + " shelf chip remove button inside chip");
                    CHECK_MSG(isPositiveBox(remHit) && remHit.left >= chip.left &&
                                  remHit.left + remHit.width <= chip.left + chip.width && remHit.top >= chip.top &&
                                  remHit.top + remHit.height <= chip.top + chip.height,
                              baseTag + " shelf chip inflated remove hit box inside chip");
                    boxes.push_back({"chip_" + std::to_string(i), chip});
                    removeHitBoxes.push_back({"remHit_" + std::to_string(i), remHit});
                }
                verifyContainerAndNoOverlap(baseTag + " shelf(n=" + std::to_string(chipCount) + ")", w, h, boxes);
                verifyContainerAndNoOverlap(baseTag + " shelfRemoveHits(n=" + std::to_string(chipCount) + ")", w, h,
                                            removeHitBoxes);
            }

            // 3e. Calendar reminder / Extension card (1..3 buttons)
            for (unsigned btnCount = 1; btnCount <= 3; ++btnCount) {
                island::Activity card{};
                card.card = island::Card::extension;
                card.id = L"calendar:reminder";
                card.detail = L"Team Standup · Room 402";
                for (unsigned i = 0; i < btnCount; ++i) {
                    card.buttons.push_back({L"btn_" + std::to_wstring(i), L"Action", true});
                }
                const float h = island::ActivityLayout::expandedHeight(card);
                std::vector<NamedBox> btns;
                std::vector<NamedBox> boxes{{"close", closeVis}};
                for (unsigned i = 0; i < btnCount; ++i) {
                    const auto b = island::extensionButtonBox(w, h, i, btnCount);
                    verifyMinHitTarget(baseTag + " calendar", "extBtn_" + std::to_string(i), b);
                    btns.push_back({"extBtn_" + std::to_string(i), b});
                    boxes.push_back({"extBtn_" + std::to_string(i), b});
                }
                verifyHorizontalPositiveGaps(baseTag + " calendarBtns(n=" + std::to_string(btnCount) + ")", btns);
                verifyContainerAndNoOverlap(baseTag + " calendar(n=" + std::to_string(btnCount) + ")", w, h, boxes);
            }

            // 3f. AI Session card (approval & standard rows)
            for (bool awaitingApproval : {true, false}) {
                island::Activity card{};
                card.card = island::Card::aiSession;
                card.aiSessionRows.resize(3);
                const float h = island::ActivityLayout::expandedHeight(card);
                const auto footerBtns = island::ActivityLayout::coreTwoButtons(w, h);
                verifyMinHitTarget(baseTag + " aiSession", "footer0", footerBtns[0]);
                verifyMinHitTarget(baseTag + " aiSession", "footer1", footerBtns[1]);
                std::vector<NamedBox> boxes{
                    {"close", closeVis}, {"footer0", footerBtns[0]}, {"footer1", footerBtns[1]}};
                std::vector<NamedBox> hitBoxes{{"closeHit", island::ActivityLayout::closeHitBox(w, pillsRunning)},
                                               {"footer0", footerBtns[0]},
                                               {"footer1", footerBtns[1]}};
                for (int r = 0; r < 2; ++r) {
                    const auto g =
                        island::ActivityLayout::aiSessionRowGeometry(w, r, awaitingApproval, true, pillsRunning);
                    const island::Box textSlot{g.rowBox.left + 20.f, g.rowBox.top + 4.f, g.textMaxWidth, 20.f};
                    std::vector<NamedBox> rowItems{{"text", textSlot}};
                    if (g.approveBox.width > 0.f) {
                        rowItems.push_back({"approve", g.approveBox});
                        verifyMinHitTarget(baseTag + " aiSession", "r" + std::to_string(r) + "_approveHit",
                                           g.approveHitBox);
                        hitBoxes.push_back({"r" + std::to_string(r) + "_approveHit", g.approveHitBox});
                        CHECK_MSG(g.hitTest(g.approveHitBox.left + 0.5f, g.approveHitBox.top + 0.5f) ==
                                      island::ActivityLayout::AiSessionRowAction::approve,
                                  baseTag + " aiSession approveHitBox edge hit");
                    }
                    if (g.rejectBox.width > 0.f) {
                        rowItems.push_back({"reject", g.rejectBox});
                        verifyMinHitTarget(baseTag + " aiSession", "r" + std::to_string(r) + "_rejectHit",
                                           g.rejectHitBox);
                        hitBoxes.push_back({"r" + std::to_string(r) + "_rejectHit", g.rejectHitBox});
                        CHECK_MSG(g.hitTest(g.rejectHitBox.left + 0.5f, g.rejectHitBox.top + 0.5f) ==
                                      island::ActivityLayout::AiSessionRowAction::reject,
                                  baseTag + " aiSession rejectHitBox edge hit");
                    }
                    if (g.focusBox.width > 0.f) {
                        rowItems.push_back({"focus", g.focusBox});
                        verifyMinHitTarget(baseTag + " aiSession", "r" + std::to_string(r) + "_focusHit",
                                           g.focusHitBox);
                        hitBoxes.push_back({"r" + std::to_string(r) + "_focusHit", g.focusHitBox});
                        CHECK_MSG(g.hitTest(g.focusHitBox.left + 0.5f, g.focusHitBox.top + 0.5f) ==
                                      island::ActivityLayout::AiSessionRowAction::focus,
                                  baseTag + " aiSession focusHitBox edge hit");
                    }
                    if (g.dismissBox.width > 0.f) {
                        rowItems.push_back({"dismiss", g.dismissBox});
                        verifyMinHitTarget(baseTag + " aiSession", "r" + std::to_string(r) + "_dismissHit",
                                           g.dismissHitBox);
                        hitBoxes.push_back({"r" + std::to_string(r) + "_dismissHit", g.dismissHitBox});
                        CHECK_MSG(g.hitTest(g.dismissHitBox.left + 0.5f, g.dismissHitBox.top + 0.5f) ==
                                      island::ActivityLayout::AiSessionRowAction::dismiss,
                                  baseTag + " aiSession dismissHitBox edge hit");
                    }
                    verifyHorizontalPositiveGaps(baseTag + " aiRow" + std::to_string(r), rowItems);
                    for (const auto& item : rowItems) {
                        boxes.push_back({"r" + std::to_string(r) + "_" + item.name, item.box});
                    }
                }
                verifyContainerAndNoOverlap(baseTag + " aiSession(appr=" + std::to_string(awaitingApproval) + ")", w, h,
                                            boxes);
                verifyContainerAndNoOverlap(baseTag + " aiSessionHits(appr=" + std::to_string(awaitingApproval) + ")",
                                            w, h, hitBoxes);
            }

            // 3g. IM card
            {
                island::Activity card{};
                card.card = island::Card::im;
                card.imRows.resize(3);
                const float h = island::ActivityLayout::expandedHeight(card);
                const auto footerBtns = island::ActivityLayout::coreTwoButtons(w, h);
                std::vector<NamedBox> boxes{
                    {"close", closeVis}, {"footer0", footerBtns[0]}, {"footer1", footerBtns[1]}};
                std::vector<NamedBox> hitBoxes{{"closeHit", island::ActivityLayout::closeHitBox(w, pillsRunning)},
                                               {"footer0", footerBtns[0]},
                                               {"footer1", footerBtns[1]}};
                for (int r = 0; r < 2; ++r) {
                    const auto g = island::ActivityLayout::imRowGeometry(w, r, true, pillsRunning);
                    verifyMinHitTarget(baseTag + " im", "r" + std::to_string(r) + "_focusHit", g.focusHitBox);
                    verifyMinHitTarget(baseTag + " im", "r" + std::to_string(r) + "_readHit", g.readHitBox);
                    CHECK_MSG(g.hitTest(g.focusHitBox.left + 0.5f, g.focusHitBox.top + 0.5f) ==
                                  island::ActivityLayout::ImRowAction::focus,
                              baseTag + " im focusHitBox edge hit");
                    CHECK_MSG(g.hitTest(g.readHitBox.left + 0.5f, g.readHitBox.top + 0.5f) ==
                                  island::ActivityLayout::ImRowAction::markRead,
                              baseTag + " im readHitBox edge hit");
                    const island::Box textSlot{g.rowBox.left + 20.f, g.rowBox.top + 4.f, g.textMaxWidth, 20.f};
                    verifyHorizontalPositiveGaps(baseTag + " imRow" + std::to_string(r),
                                                 {{"text", textSlot}, {"focus", g.focusBox}, {"read", g.readBox}});
                    boxes.push_back({"r" + std::to_string(r) + "_text", textSlot});
                    boxes.push_back({"r" + std::to_string(r) + "_focus", g.focusBox});
                    boxes.push_back({"r" + std::to_string(r) + "_read", g.readBox});
                    hitBoxes.push_back({"r" + std::to_string(r) + "_focusHit", g.focusHitBox});
                    hitBoxes.push_back({"r" + std::to_string(r) + "_readHit", g.readHitBox});
                }
                verifyContainerAndNoOverlap(baseTag + " im", w, h, boxes);
                verifyContainerAndNoOverlap(baseTag + " imHits", w, h, hitBoxes);
            }

            // 3h. Timer, Quota, and Clock cards
            {
                island::Activity timerCard{};
                timerCard.card = island::Card::timer;
                const float th = island::ActivityLayout::expandedHeight(timerCard);
                const auto tBtns = island::ActivityLayout::timerButtons(w, th);
                std::vector<NamedBox> tList;
                for (size_t i = 0; i < tBtns.size(); ++i) {
                    verifyMinHitTarget(baseTag + " timer", "btn_" + std::to_string(i), tBtns[i].second);
                    tList.push_back({"btn_" + std::to_string(i), tBtns[i].second});
                }
                verifyHorizontalPositiveGaps(baseTag + " timerBtns", tList);
                tList.push_back({"close", closeVis});
                verifyContainerAndNoOverlap(baseTag + " timer", w, th, tList);

                island::Activity quotaCard{};
                quotaCard.card = island::Card::quota;
                quotaCard.quotaRows.resize(3);
                const float qh = island::ActivityLayout::expandedHeight(quotaCard);
                const auto qBtns = island::ActivityLayout::quotaButtons(w, qh);
                verifyMinHitTarget(baseTag + " quota", "q0", qBtns[0]);
                verifyMinHitTarget(baseTag + " quota", "q1", qBtns[1]);
                verifyHorizontalPositiveGaps(baseTag + " quotaBtns", {{"q0", qBtns[0]}, {"q1", qBtns[1]}});
                verifyContainerAndNoOverlap(baseTag + " quota", w, qh,
                                            {{"close", closeVis}, {"q0", qBtns[0]}, {"q1", qBtns[1]}});

                island::Activity clockCard{};
                clockCard.card = island::Card::clock;
                const float ch = island::ActivityLayout::expandedHeight(clockCard);
                const auto cBtns = island::ActivityLayout::residentButtons(w, ch);
                std::vector<NamedBox> cList;
                for (size_t i = 0; i < cBtns.size(); ++i) {
                    verifyMinHitTarget(baseTag + " clock", "c_" + std::to_string(i), cBtns[i].second);
                    cList.push_back({"c_" + std::to_string(i), cBtns[i].second});
                }
                verifyHorizontalPositiveGaps(baseTag + " clockBtns", cList);
                cList.push_back({"close", closeVis});
                verifyContainerAndNoOverlap(baseTag + " clock", w, ch, cList);
            }
        }
    }
    island::i18n::setSystemLocaleOverrideForTest("");
}

// 4. Overlays (QuickBar, FloatingMenu, WidgetPopover) across locales & DPIs.
void testOverlayLayoutsInvariants(const std::filesystem::path& repoRoot) {
    constexpr std::array<unsigned, 3> kDpis{96u, 144u, 192u};

    for (const char* locale : {"zh-CN", "en-US"}) {
        island::i18n::setSystemLocaleOverrideForTest(locale);
        island::i18n::init(repoRoot, locale);

        // QuickBar (compact & with status)
        for (bool hasStatus : {false, true}) {
            const auto qb = island::quick_bar::QuickBarLayout::build(hasStatus);
            const std::string ctx = std::string("quickBar(") + locale + ",status=" + std::to_string(hasStatus) + ")";
            std::vector<NamedBox> boxes{
                {"header", fromOverlayRect(qb.headerRect)},    {"close", fromOverlayRect(qb.closeBtnRect)},
                {"input", fromOverlayRect(qb.inputRect)},      {"hint", fromOverlayRect(qb.hintRect)},
                {"cancel", fromOverlayRect(qb.cancelBtnRect)}, {"submit", fromOverlayRect(qb.submitBtnRect)},
            };
            if (hasStatus) {
                boxes.push_back({"status", fromOverlayRect(qb.statusRect)});
            }
            verifyMinHitTarget(ctx, "closeHit", fromOverlayRect(qb.closeBtnHitRect()));
            verifyMinHitTarget(ctx, "input", fromOverlayRect(qb.inputRect));
            verifyMinHitTarget(ctx, "cancel", fromOverlayRect(qb.cancelBtnRect));
            verifyMinHitTarget(ctx, "submit", fromOverlayRect(qb.submitBtnRect));
            CHECK_MSG(std::fabs(qb.closeBtnRect.width() - 22.f) < 0.01f &&
                          std::fabs(qb.closeBtnRect.height() - 22.f) < 0.01f,
                      ctx + " closeBtnRect visual footprint stays 22x22 DIP");
            CHECK_MSG(qb.hitTest(qb.closeBtnRect.left - 0.5f, qb.closeBtnRect.top - 0.5f) ==
                          island::quick_bar::HitTarget::CloseButton,
                      ctx + " hitTest accepts off-center click inside inflated 24x24 closeBtnHitRect");
            verifyHorizontalPositiveGaps(ctx + " header", {{"header", fromOverlayRect(qb.headerRect)},
                                                           {"close", fromOverlayRect(qb.closeBtnRect)}});
            verifyHorizontalPositiveGaps(ctx + " headerHits", {{"header", fromOverlayRect(qb.headerRect)},
                                                               {"closeHit", fromOverlayRect(qb.closeBtnHitRect())}});
            verifyHorizontalPositiveGaps(ctx + " footer", {{"hint", fromOverlayRect(qb.hintRect)},
                                                           {"cancel", fromOverlayRect(qb.cancelBtnRect)},
                                                           {"submit", fromOverlayRect(qb.submitBtnRect)}});
            verifyContainerAndNoOverlap(ctx, qb.widthDip, qb.heightDip, boxes);
            verifyContainerAndNoOverlap(ctx + " closeHit", qb.widthDip, qb.heightDip,
                                        {{"header", fromOverlayRect(qb.headerRect)},
                                         {"closeHit", fromOverlayRect(qb.closeBtnHitRect())},
                                         {"input", fromOverlayRect(qb.inputRect)}});
        }

        // Floating menus (shelf, tray, island action)
        const auto caps = island::single_pointer::resolveIslandMenuCapabilities(true, true, true, false, false, true);
        const std::array<std::pair<std::string, std::vector<island::floating_menu::FloatingMenuItem>>, 3> menus{{
            {"shelfMenu", island::floating_menu::buildShelfMenuItems(true, false, false, false)},
            {"trayMenu", island::floating_menu::buildTrayMenuItems(true, true, true, false)},
            {"islandMenu", island::floating_menu::buildIslandActionMenuItems(false, false, false, false, caps)},
        }};
        for (const auto& [name, items] : menus) {
            const auto lo = island::floating_menu::FloatingMenuLayout::build(items);
            const std::string ctx = name + "(" + locale + ")";
            std::vector<NamedBox> rows;
            for (size_t i = 0; i < lo.rows.size(); ++i) {
                const auto box = fromOverlayRect(lo.rows[i].rect);
                if (!lo.rows[i].separator) {
                    verifyMinHitTarget(ctx, "row_" + std::to_string(i), box);
                }
                rows.push_back({"row_" + std::to_string(i), box});
            }
            verifyContainerAndNoOverlap(ctx, lo.widthDip, lo.heightDip, rows);

            // Verify DPI-scaled work-area clamping on primary & negative-origin secondary monitors.
            for (unsigned dpi : kDpis) {
                const float scale = island::overlay::dpiToScale(dpi);
                const long pxW = island::overlay::dipToPxCeil(lo.widthDip, scale);
                const long pxH = island::overlay::dipToPxCeil(lo.heightDip, scale);
                for (const island::overlay::WorkAreaI work :
                     {island::overlay::WorkAreaI{0, 0, 1920, 1080}, island::overlay::WorkAreaI{-1920, 0, 0, 1080}}) {
                    const auto origin =
                        island::floating_menu::clampToWorkArea({work.right - 10, work.bottom - 10}, pxW, pxH, work, 6);
                    CHECK_MSG(origin.x >= work.left && origin.x + pxW <= work.right && origin.y >= work.top &&
                                  origin.y + pxH <= work.bottom,
                              ctx + " clampToWorkArea dpi=" + std::to_string(dpi));
                }
            }
        }

        // Widget popover layout (expanded quick edit + size/theme pills + move grid) for CouiLight & CouiDark
        for (const auto couiTheme :
             {island::accessible::WidgetTheme::CouiLight, island::accessible::WidgetTheme::CouiDark}) {
            island::widget_popover::PopoverLayoutInput in{};
            in.supportsLarge = true;
            in.size = L"medium";
            in.theme = couiTheme;
            in.scale = 1.25f;
            in.opacity = 0.85f;
            in.quickEditExpanded = true;
            in.quickEditHasHintOrError = true;
            in.maxHeightDip = 520.f;
            for (int i = 0; i < 6; ++i) {
                in.actions.push_back({100 + i, L"act_" + std::to_wstring(i), L"Action " + std::to_wstring(i), false,
                                      false, false, false});
            }
            const auto lo = island::widget_popover::PopoverLayout::build(in);
            const std::string ctx = std::string("widgetPopover(") + locale + ")";
            CHECK_MSG(std::fabs(island::widget_popover::popoverOuterRadius(couiTheme) - 24.f) < 1e-4f,
                      ctx + " COUI popover outer radius must be 24dp");
            const auto tk =
                island::accessible::widgetTokens(couiTheme, 1.0f, island::accessible::HighContrastPalette{});
            const uint32_t expectedBg =
                (couiTheme == island::accessible::WidgetTheme::CouiLight) ? 0xffffffu : 0x1e1e1eu;
            CHECK_MSG(island::widget_popover::popoverSurfaceBg(tk) == expectedBg,
                      ctx + " COUI popover floating surface must match suqi8/coui");
            std::vector<NamedBox> items{
                {"close", fromOverlayRect(lo.closeBtnRect)},
                {"qeInput", fromOverlayRect(lo.quickEditInputRect)},
                {"qeSave", fromOverlayRect(lo.quickEditSaveRect)},
                {"qeCancel", fromOverlayRect(lo.quickEditCancelRect)},
            };
            for (size_t i = 0; i < lo.sizePills.size(); ++i) {
                const auto b = fromOverlayRect(lo.sizePills[i].rect);
                verifyMinHitTarget(ctx, "sizePill_" + std::to_string(i), b);
                items.push_back({"sizePill_" + std::to_string(i), b});
            }
            for (size_t i = 0; i < lo.themePills.size(); ++i) {
                const auto b = fromOverlayRect(lo.themePills[i].rect);
                verifyMinHitTarget(ctx, "themePill_" + std::to_string(i), b);
                items.push_back({"themePill_" + std::to_string(i), b});
            }
            for (size_t i = 0; i < lo.moveButtons.size(); ++i) {
                items.push_back({"moveBtn_" + std::to_string(i), fromOverlayRect(lo.moveButtons[i].rect)});
            }
            verifyContainerAndNoOverlap(ctx, lo.widthDip, lo.heightDip, items);
        }
    }
    island::i18n::setSystemLocaleOverrideForTest("");
}

} // namespace

int main() {
    const auto root = findRepoRoot();
    CHECK_MSG(!root.empty(), "Repository root with Assets/Locales/zh-CN.json must be discoverable");
    if (!root.empty()) {
        testCompactPillAndPersistentStripInvariants();
        testExpandedMusicCardInvariants();
        testExpandedActivityCardsInvariants(root);
        testOverlayLayoutsInvariants(root);
    }
    if (gFailures > 0) {
        std::cerr << "[FAIL] layout_geometry_invariants_test: " << gFailures << " failure(s)\n";
        return 1;
    }
    std::cout << "[PASS] layout_geometry_invariants_test\n";
    return 0;
}
