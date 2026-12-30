#include "accessibility_core.h"
#include "accessibility_contrast_core.h"

#ifdef _WIN32
#include "accessibility_uia.h"
#include <oleauto.h>
#endif

#include <cmath>
#include <cstdio>
#include <memory>
#include <string>
#include <unordered_set>
#include <vector>

#ifndef _WIN32
namespace island::persistent {
Config Config::defaults() { return {}; }
}  // namespace island::persistent
#endif

namespace {

int g_failures = 0;

#define CHECK(cond)                                                            \
  do {                                                                         \
    if (!(cond)) {                                                             \
      std::fprintf(stderr, "[FAIL] %s:%d: %s\n", __FILE__, __LINE__, #cond);   \
      ++g_failures;                                                            \
    }                                                                          \
  } while (0)

#define CHECK_NEAR(a, b, eps)                                                  \
  do {                                                                         \
    if (std::fabs(static_cast<double>(a) - static_cast<double>(b)) > (eps)) {  \
      std::fprintf(stderr, "[FAIL] %s:%d: |%f - %f| > %f\n", __FILE__,         \
                   __LINE__, static_cast<double>(a), static_cast<double>(b),   \
                   static_cast<double>(eps));                                  \
      ++g_failures;                                                            \
    }                                                                          \
  } while (0)

using namespace island;
using namespace island::accessibility;

IslandAccessibilitySnapshot makeBaseSnapshot(Card cardType = Card::music) {
    IslandAccessibilitySnapshot snap{};
    auto act = std::make_shared<Activity>();
    act->card = cardType;
    act->id = L"music:default";
    act->title = L"夜曲";
    snap.activity = act;

    auto pb = std::make_shared<Playback>();
    pb->key = L"track-1";
    pb->source = L"cloudmusic.exe";
    pb->title = L"夜曲";
    pb->artist = L"周杰伦";
    pb->playing = true;
    pb->canSeek = true;
    pb->duration = 225.0;
    pb->sessionCount = 2;
    snap.live = pb;

    snap.tier = 0;
    snap.visible = true;
    snap.hasMedia = true;
    snap.playing = true;
    snap.likeAllowed = true;
    snap.seekAllowed = true;
    snap.canvasWidthDip = 840.f;
    snap.topOffsetDip = 14.f;
    snap.frameWidthDip = 250.f;
    snap.frameHeightDip = 42.f;
    snap.framePosYDip = 14.f;
    snap.dpiScale = 1.f;
    snap.windowScreenLeft = 540.0;
    snap.windowScreenTop = 0.0;
    return snap;
}

void assertUniqueRuntimeIds(const SemanticTree& tree) {
    std::unordered_set<int32_t> seen;
    CHECK(tree.root.runtimeId == 1);
    seen.insert(tree.root.runtimeId);
    for (const auto& node : tree.nodes) {
        CHECK(node.runtimeId >= 2);
        CHECK(!node.automationId.empty());
        CHECK(!node.name.empty());
        CHECK(seen.insert(node.runtimeId).second);
    }
}

void checkTargets(const std::vector<Box>& boxes, float width, float height) {
    for (std::size_t i = 0; i < boxes.size(); ++i) {
        const Box& a = boxes[i];
        CHECK(a.left >= 14.f && a.top >= 14.f && a.left + a.width <= width - 13.99f && a.top + a.height <= height - 13.99f);
        for (std::size_t j = i + 1; j < boxes.size(); ++j) {
            const Box& b = boxes[j];
            CHECK(a.left + a.width <= b.left || b.left + b.width <= a.left || a.top + a.height <= b.top || b.top + b.height <= a.top);
        }
    }
}

void testIslandTargetsAreSeparateAndInsideMargins() {
    constexpr float w = ActivityLayout::width, h = ActivityLayout::height;
    const auto centerHit = [&](Card card, const Box& box) {
        return ActivityLayout::hit(card, w, h, box.left + box.width * 0.5f, box.top + box.height * 0.5f, true);
    };

    std::vector<Box> timer{ActivityLayout::closeBox(w)};
    for (const auto& [control, box] : ActivityLayout::timerButtons(h)) {
        CHECK(centerHit(Card::timer, box) == control);
        timer.push_back(box);
    }
    checkTargets(timer, w, h);

    std::vector<Box> todo{ActivityLayout::closeBox(w), ActivityLayout::todoNewBox(w), ActivityLayout::todoManageBox(w)};
    CHECK(centerHit(Card::todo, todo[0]) == Control::close);
    CHECK(centerHit(Card::todo, todo[1]) == Control::todoNew);
    CHECK(centerHit(Card::todo, todo[2]) == Control::todoManage);
    for (unsigned row = 0; row < ActivityLayout::todoVisibleRows; ++row) {
        const Box box = ActivityLayout::todoRowBox(w, row);
        CHECK(ActivityLayout::todoRowAt(w, box.left + 17.f, box.top + box.height * 0.5f) == static_cast<int>(row));
        todo.push_back(box);
    }
    CHECK(ActivityLayout::todoRowAt(w, w * 0.5f, 20.f) == -1);
    checkTargets(todo, w, h);

    std::vector<Box> resident{ActivityLayout::closeBox(w)};
    for (const auto& [control, box] : ActivityLayout::residentButtons(w, h)) {
        CHECK(centerHit(Card::clock, box) == control);
        resident.push_back(box);
    }
    checkTargets(resident, w, h);

    // 音乐展开卡三种模式（并列 / 纯歌词 / 纯播放器）：热区与唯一模式切换钮均不重叠且不出界
    for (const auto mode : {MusicCardMode::Split, MusicCardMode::LyricsOnly, MusicCardMode::PlayerOnly}) {
        const float mw = MusicLayout::expandedWidthFor(mode);
        const float mh = MusicLayout::expandedHeightFor(mode);
        const MusicLayout music(mw, 1.f, mode);
        const Box swBox = MusicLayout::modeSwitchBox(mw);
        CHECK(music.hit(swBox.left + swBox.width * 0.5f, swBox.top + swBox.height * 0.5f) == Control::musicModeSwitch);
        std::vector<Box> player{swBox};
        if (music.hasSessionTarget) {
            const Box sessBox = MusicLayout::sessionHitBox(mw, mode);
            CHECK(music.hit(sessBox.left + sessBox.width * 0.5f, sessBox.top + sessBox.height * 0.5f) == Control::sessionSwitch);
            player.push_back(sessBox);
        }
        if (music.hasRail) {
            CHECK(music.hit(music.railLeft + music.railWidth * 0.5f, music.railY) == Control::seek);
        }
        if (music.hasButtons) {
            for (size_t i = 0; i < music.buttonCount && i < music.buttons.size(); ++i) {
                const auto& button = music.buttons[i];
                CHECK(music.hit(button.center, music.row) == button.control);
                player.push_back({button.center - button.size * 0.5f, music.row - button.size * 0.5f, button.size, button.size});
            }
        }
        checkTargets(player, mw, mh);
    }
}

void testEmptyAndHiddenStates() {
    IslandAccessibilitySnapshot emptySnap{};
    emptySnap.visible = false;
    emptySnap.activity = nullptr;
    const auto emptyTree = buildSemanticTree(emptySnap);
    CHECK(emptyTree.root.automationId == L"dotisle.island.root");
    CHECK(emptyTree.root.offscreen);
    CHECK(!emptyTree.root.enabled);
    CHECK(emptyTree.nodes.empty());

    KeyboardNavigationState nav;
    auto out = nav.handleKeyDown(KeyboardKey::Tab, false, false, emptyTree);
    CHECK(out.handled);
    CHECK(!out.activateNode.has_value());
    CHECK(nav.focusedNode(emptyTree) == nullptr);

    // Hidden strip state with 150% DPI
    auto stripSnap = makeBaseSnapshot();
    stripSnap.hiddenStrip = true;
    stripSnap.dpiScale = 1.5f;
    const auto stripTree = buildSemanticTree(stripSnap);
    assertUniqueRuntimeIds(stripTree);
    CHECK(!stripTree.root.offscreen);
    CHECK(stripTree.nodes.size() == 1);
    CHECK(stripTree.nodes[0].automationId == L"dotisle.action.expand");
    CHECK(stripTree.nodes[0].actionKind == NodeActionKind::ExpandIsland);
    CHECK_NEAR(stripTree.root.bounds.width, 72.0 * 1.5, 0.01);
    CHECK_NEAR(stripTree.root.bounds.height, 13.0 * 1.5, 0.01);
}

void testCollapsedAndSatelliteStates() {
    auto snap = makeBaseSnapshot();
    snap.tier = 0;
    snap.dual = false;
    const auto singleTree = buildSemanticTree(snap);
    assertUniqueRuntimeIds(singleTree);
    CHECK(singleTree.root.name.find(L"夜曲 - 周杰伦") != std::wstring::npos);
    CHECK(singleTree.nodes.size() == 1);
    CHECK(singleTree.nodes[0].automationId == L"dotisle.action.expand");
    CHECK_NEAR(singleTree.nodes[0].bounds.left, 540.0 + (840.0 - 250.0) * 0.5, 0.01);
    CHECK_NEAR(singleTree.nodes[0].bounds.top, 14.0, 0.01);
    CHECK_NEAR(singleTree.nodes[0].bounds.width, 250.0, 0.01);
    CHECK_NEAR(singleTree.nodes[0].bounds.height, 42.0, 0.01);

    // Enable dual satellite at 200% DPI
    snap.dual = true;
    snap.dpiScale = 2.0f;
    auto act = std::make_shared<Activity>(*snap.activity);
    act->satelliteLabel = L"番茄钟 12:30";
    snap.activity = act;
    const auto dualTree = buildSemanticTree(snap);
    assertUniqueRuntimeIds(dualTree);
    CHECK(dualTree.nodes.size() == 2);
    CHECK(dualTree.nodes[1].automationId == L"dotisle.action.cycle");
    CHECK(dualTree.nodes[1].control == Control::cycle);
    CHECK(dualTree.nodes[1].name.find(L"番茄钟 12:30") != std::wstring::npos);
    const double expectedSatLeft = 540.0 + ((840.0 + 250.0) * 0.5 + 8.0) * 2.0;
    CHECK_NEAR(dualTree.nodes[1].bounds.left, expectedSatLeft, 0.01);
    CHECK_NEAR(dualTree.nodes[1].bounds.width, 42.0 * 2.0, 0.01);
}

void testExpandedMusicDefaultAndPanelLayouts() {
    auto snap = makeBaseSnapshot();
    snap.tier = 2;
    snap.frameWidthDip = 404.f;
    snap.frameHeightDip = 168.f;
    snap.likeAllowed = false;  // Non-NetEase player disables like button
    const auto tree = buildSemanticTree(snap);
    assertUniqueRuntimeIds(tree);
    // 5 music buttons + seek slider + sessionSwitch + collapse = 8
    CHECK(tree.nodes.size() == 8);
    const auto* seekNode = tree.findByAutomationId(L"dotisle.media.seek");
    CHECK(seekNode != nullptr);
    CHECK(seekNode->controlType == ControlType::Slider);
    CHECK(seekNode->bounds.height >= 24.0);

    // Dual-pane expanded music (560x192) exposes mode switch & seek (settings button replaced by modeSwitch)
    auto dualMusicSnap = snap;
    dualMusicSnap.frameWidthDip = MusicLayout::expandedWidth;
    dualMusicSnap.frameHeightDip = MusicLayout::expandedHeight;
    const auto dualMusicTree = buildSemanticTree(dualMusicSnap);
    assertUniqueRuntimeIds(dualMusicTree);
    CHECK(dualMusicTree.findByAutomationId(L"dotisle.media.modeSwitch") != nullptr);
    CHECK(dualMusicTree.findByAutomationId(L"dotisle.action.settings") == nullptr);
    CHECK(dualMusicTree.findByAutomationId(L"dotisle.media.seek") != nullptr);

    // LyricsOnly mode (464x192) exposes 3 core playback controls + modeSwitch, no seek bar
    auto lyricsOnlySnap = snap;
    auto lyricsAct = std::make_shared<Activity>(*snap.activity);
    lyricsAct->musicCardMode = L"LyricsOnly";
    lyricsOnlySnap.activity = lyricsAct;
    lyricsOnlySnap.frameWidthDip = MusicLayout::lyricsOnlyWidth;
    lyricsOnlySnap.frameHeightDip = MusicLayout::lyricsOnlyHeight;
    const auto lyricsOnlyTree = buildSemanticTree(lyricsOnlySnap);
    assertUniqueRuntimeIds(lyricsOnlyTree);
    CHECK(lyricsOnlyTree.findByAutomationId(L"dotisle.media.previous") != nullptr);
    CHECK(lyricsOnlyTree.findByAutomationId(L"dotisle.media.play") != nullptr);
    CHECK(lyricsOnlyTree.findByAutomationId(L"dotisle.media.next") != nullptr);
    CHECK(lyricsOnlyTree.findByAutomationId(L"dotisle.media.like") == nullptr);
    CHECK(lyricsOnlyTree.findByAutomationId(L"dotisle.media.audio") == nullptr);
    CHECK(lyricsOnlyTree.findByAutomationId(L"dotisle.media.seek") == nullptr);
    CHECK(lyricsOnlyTree.findByAutomationId(L"dotisle.media.modeSwitch") != nullptr);

    const auto* likeNode = tree.findByAutomationId(L"dotisle.media.like");
    CHECK(likeNode != nullptr);
    CHECK(!likeNode->enabled);
    CHECK(!likeNode->isNavigable());

    const auto* playNode = tree.findByAutomationId(L"dotisle.media.play");
    CHECK(playNode != nullptr);
    CHECK(playNode->enabled);
    CHECK(playNode->name == L"暂停播放");

    const auto* sessionNode = tree.findByAutomationId(L"dotisle.media.sessionSwitch");
    CHECK(sessionNode != nullptr);
    CHECK(sessionNode->control == Control::sessionSwitch);

    const auto* collapseNode = tree.findByAutomationId(L"dotisle.action.collapse");
    CHECK(collapseNode != nullptr);
    CHECK(collapseNode->actionKind == NodeActionKind::CollapseIsland);

    // Hit test play button center
    const double px = playNode->bounds.left + playNode->bounds.width * 0.5;
    const double py = playNode->bounds.top + playNode->bounds.height * 0.5;
    const auto* hit = tree.hitTestScreenPoint(px, py);
    CHECK(hit != nullptr && hit->automationId == L"dotisle.media.play");

    // Custom PanelGeometry with translation & settings buttons
    auto customAct = std::make_shared<Activity>(*snap.activity);
    PanelGeometry panel{};
    panel.boxes[35] = {80.f, 110.f, 36.f, 36.f};
    panel.boxes[36] = {130.f, 110.f, 44.f, 44.f};
    panel.boxes[37] = {190.f, 110.f, 36.f, 36.f};
    panel.boxes[38] = {240.f, 110.f, 36.f, 36.f};
    panel.boxes[39] = {290.f, 110.f, 36.f, 36.f};
    customAct->panel = panel;
    customAct->translationButton = true;
    snap.activity = customAct;
    snap.playing = false;
    const auto panelTree = buildSemanticTree(snap);
    assertUniqueRuntimeIds(panelTree);
    CHECK(panelTree.findByAutomationId(L"dotisle.media.translation") != nullptr);
    CHECK(panelTree.findByAutomationId(L"dotisle.action.settings") != nullptr);
    CHECK(panelTree.findByAutomationId(L"dotisle.media.play")->name == L"开始播放");
}

void testExpandedAllCardTypes() {
    // 1. Timer card
    {
        auto snap = makeBaseSnapshot(Card::timer);
        snap.tier = 2;
        snap.frameWidthDip = 404.f;
        snap.frameHeightDip = 168.f;
        auto act = std::make_shared<Activity>(*snap.activity);
        act->title = L"专注番茄";
        act->value = L"24:59";
        act->running = true;
        act->primary = L"pause";
        act->auxiliary = L"reset";
        snap.activity = act;
        const auto tree = buildSemanticTree(snap);
        assertUniqueRuntimeIds(tree);
        CHECK(tree.findByAutomationId(L"dotisle.timer.primary") != nullptr);
        CHECK(tree.findByAutomationId(L"dotisle.timer.primary")->name == L"暂停");
        CHECK(tree.findByAutomationId(L"dotisle.timer.auxiliary") != nullptr);
        CHECK(tree.findByAutomationId(L"dotisle.action.settings") != nullptr);
        CHECK(tree.findByAutomationId(L"dotisle.action.close") != nullptr);
    }

    // 2. Todo card with scroll
    {
        auto snap = makeBaseSnapshot(Card::todo);
        snap.tier = 2;
        snap.frameWidthDip = 404.f;
        snap.frameHeightDip = 168.f;
        snap.todoScroll = 1;
        auto act = std::make_shared<Activity>(*snap.activity);
        act->todoRows = {
            {L"t1", L"写设计文档", L"10:00"},
            {L"t2", L"补齐无障碍单测", L"11:00"},
            {L"t3", L"验证 ASan", L"12:00"},
            {L"t4", L"提交中文 PR", L"13:00"},
        };
        snap.activity = act;
        const auto tree = buildSemanticTree(snap);
        assertUniqueRuntimeIds(tree);
        CHECK(tree.findByAutomationId(L"dotisle.todo.new") != nullptr);
        CHECK(tree.findByAutomationId(L"dotisle.todo.item.0") == nullptr);  // Scrolled past
        CHECK(tree.findByAutomationId(L"dotisle.todo.item.1") != nullptr);
        CHECK(tree.findByAutomationId(L"dotisle.todo.item.3") != nullptr);
        CHECK(tree.findByAutomationId(L"dotisle.todo.item.1")->actionParam == L"t2");
        CHECK(tree.findByAutomationId(L"dotisle.todo.manage") != nullptr);
    }

    // 3. AI Session extension card with disabled button
    {
        auto snap = makeBaseSnapshot(Card::extension);
        snap.tier = 2;
        snap.frameWidthDip = 404.f;
        snap.frameHeightDip = 168.f;
        auto act = std::make_shared<Activity>(*snap.activity);
        act->id = L"ai_session:claude-1";
        act->title = L"Claude Code";
        act->buttons = {
            {L"approve", L"允许执行", true},
            {L"deny", L"拒绝", false},
        };
        snap.activity = act;
        const auto tree = buildSemanticTree(snap);
        assertUniqueRuntimeIds(tree);
        CHECK(tree.findByAutomationId(L"dotisle.extension.aiFocus") != nullptr);
        const auto* btn0 = tree.findByAutomationId(L"dotisle.extension.btn.0");
        const auto* btn1 = tree.findByAutomationId(L"dotisle.extension.btn.1");
        CHECK(btn0 != nullptr && btn0->enabled && btn0->name == L"允许执行");
        CHECK(btn0->actionParam == L"claude-1/approve");
        CHECK(btn1 != nullptr && !btn1->enabled && btn1->name == L"拒绝");
    }

    // 4. Notice card (OTP)
    {
        auto snap = makeBaseSnapshot(Card::notice);
        snap.tier = 0;
        snap.frameWidthDip = 320.f;
        snap.frameHeightDip = 44.f;
        auto act = std::make_shared<Activity>(*snap.activity);
        act->title = L"登录验证码";
        act->value = L"482910";
        act->detail = L"您的验证码为 482910";
        snap.activity = act;
        const auto tree = buildSemanticTree(snap);
        assertUniqueRuntimeIds(tree);
        CHECK(tree.nodes.size() == 2);
        CHECK(tree.nodes[0].automationId == L"dotisle.notice.activate");
        CHECK(tree.nodes[0].name.find(L"482910") != std::wstring::npos);
        CHECK(tree.nodes[1].automationId == L"dotisle.notice.dismiss");
    }

    // 5. Resident clock card
    {
        auto snap = makeBaseSnapshot(Card::clock);
        snap.tier = 2;
        snap.frameWidthDip = 404.f;
        snap.frameHeightDip = 168.f;
        const auto tree = buildSemanticTree(snap);
        assertUniqueRuntimeIds(tree);
        CHECK(tree.findByAutomationId(L"dotisle.resident.focus") != nullptr);
        CHECK(tree.findByAutomationId(L"dotisle.resident.todo") != nullptr);
        CHECK(tree.findByAutomationId(L"dotisle.resident.center") != nullptr);
        CHECK(tree.findByAutomationId(L"dotisle.action.close") != nullptr);
    }

    // 6. File shelf card
    {
        auto snap = makeBaseSnapshot(Card::extension);
        snap.tier = 2;
        snap.frameWidthDip = 404.f;
        snap.frameHeightDip = 168.f;
        auto act = std::make_shared<Activity>(*snap.activity);
        act->id = L"shelf:main";
        act->shelfTiles.push_back({L"f1", L"C:\\a.txt", L"a.txt", L"1 KB", false, false});
        snap.activity = act;
        const auto tree = buildSemanticTree(snap);
        assertUniqueRuntimeIds(tree);
        CHECK(tree.findByAutomationId(L"dotisle.shelf.clear") != nullptr);
    }
}

void testKeyboardNavigationStateMachine() {
    CHECK(keyboardKeyFromWin32Vk(0x09u) == KeyboardKey::Tab);
    CHECK(keyboardKeyFromWin32Vk(0x0Du) == KeyboardKey::Enter);
    CHECK(keyboardKeyFromWin32Vk(0x1Bu) == KeyboardKey::Escape);
    CHECK(keyboardKeyFromWin32Vk(0x20u) == KeyboardKey::Space);
    CHECK(keyboardKeyFromWin32Vk(0x25u) == KeyboardKey::Left);
    CHECK(keyboardKeyFromWin32Vk(0x27u) == KeyboardKey::Right);
    CHECK(keyboardKeyFromWin32Vk(0x41u) == KeyboardKey::Unknown);

    auto snap = makeBaseSnapshot(Card::music);
    snap.tier = 2;
    snap.frameWidthDip = 404.f;
    snap.frameHeightDip = 168.f;
    snap.likeAllowed = false;  // Disabled node should be skipped!
    const auto tree = buildSemanticTree(snap);

    KeyboardNavigationState nav;
    CHECK(!nav.isFocusActive());

    // First Tab enters focus on first navigable node (skipping disabled like -> previous)
    auto r1 = nav.handleKeyDown(KeyboardKey::Tab, false, true, tree);
    CHECK(r1.handled && r1.focusChanged);
    CHECK(nav.isFocusActive());
    CHECK(nav.focusedAutomationId() == L"dotisle.media.previous");

    // Next Tab -> play
    auto r2 = nav.handleKeyDown(KeyboardKey::Tab, false, true, tree);
    CHECK(r2.handled && r2.focusChanged);
    CHECK(nav.focusedAutomationId() == L"dotisle.media.play");

    // Space activates play
    auto rAct = nav.handleKeyDown(KeyboardKey::Space, false, true, tree);
    CHECK(rAct.handled && rAct.activateNode.has_value());
    CHECK(rAct.activateNode->automationId == L"dotisle.media.play");
    CHECK(rAct.activateNode->control == Control::play);

    // Shift+Tab -> previous
    auto rBack = nav.handleKeyDown(KeyboardKey::Tab, true, true, tree);
    CHECK(rBack.handled && rBack.focusChanged);
    CHECK(nav.focusedAutomationId() == L"dotisle.media.previous");

    // Shift+Tab wraps around to last navigable (collapse)
    auto rWrap = nav.handleKeyDown(KeyboardKey::Tab, true, true, tree);
    CHECK(rWrap.handled && rWrap.focusChanged);
    CHECK(nav.focusedAutomationId() == L"dotisle.action.collapse");

    // Right arrow wraps forward to previous
    auto rFwd = nav.handleKeyDown(KeyboardKey::Right, false, true, tree);
    CHECK(rFwd.handled && rFwd.focusChanged);
    CHECK(nav.focusedAutomationId() == L"dotisle.media.previous");

    // End / Home jumps
    auto rEnd = nav.handleKeyDown(KeyboardKey::End, false, true, tree);
    CHECK(rEnd.handled && nav.focusedAutomationId() == L"dotisle.action.collapse");
    auto rHome = nav.handleKeyDown(KeyboardKey::Home, false, true, tree);
    CHECK(rHome.handled && nav.focusedAutomationId() == L"dotisle.media.previous");

    // Enter activates previous
    auto rEnter = nav.handleKeyDown(KeyboardKey::Enter, false, true, tree);
    CHECK(rEnter.handled && rEnter.activateNode.has_value());
    CHECK(rEnter.activateNode->control == Control::previous);

    // Escape in expanded state requests collapse (does not exit focus yet)
    auto rEscExpanded = nav.handleKeyDown(KeyboardKey::Escape, false, true, tree);
    CHECK(rEscExpanded.handled);
    CHECK(rEscExpanded.requestCollapse);
    CHECK(!rEscExpanded.requestExitFocus);
    CHECK(nav.isFocusActive());

    // After collapsing, syncTree moves focus safely to expand button
    snap.tier = 0;
    snap.frameWidthDip = 250.f;
    snap.frameHeightDip = 42.f;
    const auto collapsedTree = buildSemanticTree(snap);
    CHECK(nav.syncTree(collapsedTree));
    CHECK(nav.focusedAutomationId() == L"dotisle.action.expand");

    // Escape in collapsed state exits focus mode
    auto rEscCollapsed = nav.handleKeyDown(KeyboardKey::Escape, false, false, collapsedTree);
    CHECK(rEscCollapsed.handled);
    CHECK(!rEscCollapsed.requestCollapse);
    CHECK(rEscCollapsed.requestExitFocus);
    CHECK(!nav.isFocusActive());
    CHECK(nav.focusedAutomationId().empty());
}

void testQuotaBoundingBoxAndMissingNodes() {
    // 1. Quota card (480x248) bounding box alignment
    auto qSnap = makeBaseSnapshot(Card::quota);
    qSnap.tier = 2;
    qSnap.frameWidthDip = ActivityLayout::quotaWidth;
    qSnap.frameHeightDip = ActivityLayout::quotaHeight;
    const auto qTree = buildSemanticTree(qSnap);
    assertUniqueRuntimeIds(qTree);
    const auto* qClose = qTree.findByAutomationId(L"dotisle.action.close");
    CHECK(qClose != nullptr);
    const Box expectedClose = ActivityLayout::closeBox(ActivityLayout::quotaWidth);
    const double expectedLeft = 540.0 + (840.0 - ActivityLayout::quotaWidth) * 0.5 + expectedClose.left;
    CHECK_NEAR(qClose->bounds.left, expectedLeft, 0.5);
    CHECK_NEAR(qClose->bounds.top, 14.0 + expectedClose.top, 0.5);

    // 2. Compact AI approval buttons
    auto aiSnap = makeBaseSnapshot(Card::extension);
    aiSnap.tier = 0;
    auto aiAct = std::make_shared<Activity>(*aiSnap.activity);
    aiAct->id = L"ai_session:claude-1";
    aiAct->title = L"Claude Code";
    aiAct->value = L"等待审批";
    aiAct->buttons.push_back({L"approve", L"允许", true});
    aiAct->buttons.push_back({L"reject", L"拒绝", true});
    aiSnap.activity = aiAct;
    const auto aiTree = buildSemanticTree(aiSnap);
    assertUniqueRuntimeIds(aiTree);
    CHECK(aiTree.findByAutomationId(L"dotisle.ai.compact.approve") != nullptr);
    CHECK(aiTree.findByAutomationId(L"dotisle.ai.compact.reject") != nullptr);

    // 3. File shelf items & 24x24 delete button
    auto shelfSnap = makeBaseSnapshot(Card::extension);
    shelfSnap.tier = 2;
    shelfSnap.frameWidthDip = ActivityLayout::width;
    shelfSnap.frameHeightDip = ActivityLayout::height;
    auto shelfAct = std::make_shared<Activity>(*shelfSnap.activity);
    shelfAct->id = L"shelf:main";
    shelfAct->shelfTiles.push_back({L"item-1", L"report.pdf", L"C:\\report.pdf", L"1.2 MB", false});
    shelfSnap.activity = shelfAct;
    const auto shelfTree = buildSemanticTree(shelfSnap);
    assertUniqueRuntimeIds(shelfTree);
    const auto* sItem = shelfTree.findByAutomationId(L"dotisle.shelf.item.0");
    const auto* sDel = shelfTree.findByAutomationId(L"dotisle.shelf.delete.0");
    CHECK(sItem != nullptr && sItem->actionKind == NodeActionKind::ShelfOpen);
    CHECK(sDel != nullptr && sDel->actionKind == NodeActionKind::ShelfRemove);
    CHECK(sDel->bounds.width >= 24.0 && sDel->bounds.height >= 24.0);

    // 4. Persistent inline strip tiles
    auto stripSnap = makeBaseSnapshot(Card::clock);
    stripSnap.tier = 0;
    stripSnap.inlineStrip = true;
    stripSnap.frameWidthDip = 260.f;
    stripSnap.frameHeightDip = 34.f;
    persistent::StripTile t1{};
    t1.id = L"clock";
    t1.x = 12.f;
    t1.width = 52.f;
    t1.interactMode = persistent::InteractMode::Expandable;
    persistent::StripTile t2{};
    t2.id = L"cpu";
    t2.x = 76.f;
    t2.width = 48.f;
    t2.interactMode = persistent::InteractMode::Expandable;
    stripSnap.stripTiles = {t1, t2};
    const auto stripTree = buildSemanticTree(stripSnap);
    assertUniqueRuntimeIds(stripTree);
    const auto* st1 = stripTree.findByAutomationId(L"dotisle.strip.tile.clock");
    const auto* st2 = stripTree.findByAutomationId(L"dotisle.strip.tile.cpu");
    CHECK(st1 != nullptr && st1->bounds.width >= 24.0 && st1->bounds.height >= 24.0);
    CHECK(st2 != nullptr && st2->bounds.width >= 24.0 && st2->bounds.height >= 24.0);
}

void testMinimum24DipHitTargets() {
    // 1. ShelfGrid deleteHitBox >= 24x24 DIP while visual deleteBox stays 16x16
    const Box cardBox = ActivityLayout::ShelfGrid::cardBox(0, 0.f);
    const Box visDel = ActivityLayout::ShelfGrid::deleteBox(cardBox);
    const Box hitDel = ActivityLayout::ShelfGrid::deleteHitBox(cardBox);
    CHECK_NEAR(visDel.width, 16.f, 0.01f);
    CHECK_NEAR(visDel.height, 16.f, 0.01f);
    CHECK(hitDel.width >= 24.f && hitDel.height >= 24.f);

    // 2. MusicLayout sessionHitBox >= 24 DIP height at compact width
    const Box sessHit = MusicLayout::sessionHitBox(404.f);
    CHECK(sessHit.width >= 24.f && sessHit.height >= 24.f);

    // 3. enforceMinTargetSize clamps sub-24 targets centered
    const Box tiny = enforceMinTargetSize({100.f, 50.f, 12.f, 14.f});
    CHECK(tiny.width >= 24.f && tiny.height >= 24.f);
    CHECK_NEAR(tiny.left + tiny.width * 0.5f, 106.f, 0.01f);
    CHECK_NEAR(tiny.top + tiny.height * 0.5f, 57.f, 0.01f);
}

void testFocusRingLiveAnnouncementsPauseAndReducedMotion() {
    // Focus ring canvas rect
    auto snap = makeBaseSnapshot(Card::music);
    snap.tier = 2;
    snap.frameWidthDip = 404.f;
    snap.frameHeightDip = 168.f;
    const auto tree = buildSemanticTree(snap);
    const auto* play = tree.findByAutomationId(L"dotisle.media.play");
    const auto fr = computeCanvasFocusRect(snap, play);
    CHECK(fr.visible);
    CHECK(fr.rect.width >= 24.f && fr.rect.height >= 24.f);
    const auto noFr = computeCanvasFocusRect(snap, nullptr);
    CHECK(!noFr.visible);

    // Live announcements & dedup
    auto noticeSnap = makeBaseSnapshot(Card::notice);
    auto nAct = std::make_shared<Activity>(*noticeSnap.activity);
    nAct->title = L"验证码";
    nAct->value = L"482910";
    nAct->detail = L"安全验证";
    noticeSnap.activity = nAct;
    const auto ann1 = computeLiveAnnouncement(noticeSnap);
    CHECK(ann1.shouldAnnounce);
    CHECK(ann1.setting == island::accessibility::LiveSetting::Assertive);
    CHECK(ann1.text.find(L"482910") != std::wstring::npos);
    CHECK(!ann1.dedupKey.empty());

    // AutoDismissPausePolicy pauses on hover/focus
    AutoDismissPausePolicy policy;
    policy.start(1600ULL);
    CHECK(!policy.tick(1000ULL, false, false));
    CHECK(!policy.tick(5000ULL, true, false));   // hovered -> paused
    CHECK(!policy.tick(5000ULL, false, true));   // focused -> paused
    CHECK(!policy.tick(500ULL, false, false));   // 1500ms total < 1600ms
    CHECK(policy.tick(200ULL, false, false));    // 1700ms total >= 1600ms -> dismiss

    // reducedMotion continuous loop pause
    CHECK(shouldAnimateContinuousLoop(true, false));
    CHECK(!shouldAnimateContinuousLoop(true, true));
    CHECK(!shouldAnimateContinuousLoop(false, false));
}

void testSevenNativeSurfacesSemanticTrees() {
    constexpr NativeSurfaceKind kAllSurfaces[7] = {
        NativeSurfaceKind::ConsentDialog,
        NativeSurfaceKind::DesktopWidget,
        NativeSurfaceKind::TaskbarBar,
        NativeSurfaceKind::SideDock,
        NativeSurfaceKind::UpdaterOverlay,
        NativeSurfaceKind::BottomHint,
        NativeSurfaceKind::SecondaryIsland,
    };
    for (const auto kind : kAllSurfaces) {
        NativeSurfaceDescriptor desc{};
        desc.kind = kind;
        desc.visible = true;
        desc.title = L"测试表面";
        desc.summary = L"状态摘要";
        desc.windowBounds = {100.0, 100.0, 320.0, 120.0};
        if (kind == NativeSurfaceKind::ConsentDialog) {
            desc.actions.push_back({L"dotisle.consent.accept", L"同意并继续", L"", NodeActionKind::AcceptConsent, L"", {120, 180, 120, 36}, true});
            desc.actions.push_back({L"dotisle.consent.cancel", L"不同意并退出", L"", NodeActionKind::CancelConsent, L"", {250, 180, 120, 36}, true});
        }
        const auto tree = buildNativeSurfaceTree(desc);
        assertUniqueRuntimeIds(tree);
        CHECK(!tree.root.offscreen);
        CHECK(!tree.root.name.empty());
        if (kind == NativeSurfaceKind::ConsentDialog ||
            kind == NativeSurfaceKind::DesktopWidget ||
            kind == NativeSurfaceKind::TaskbarBar ||
            kind == NativeSurfaceKind::SideDock) {
            CHECK(!tree.nodes.empty());
            KeyboardNavigationState nav;
            const auto tab = nav.handleKeyDown(KeyboardKey::Tab, false, false, tree);
            CHECK(tab.handled && tab.focusChanged);
            CHECK(nav.isFocusActive());
        }
    }
}

void testWcag22All39ColorPairsAndHighContrast() {
    using namespace island::accessibility::contrast;
    CHECK(kAllColorPairs.size() == 39);
    int coreCount = 0;
    int skiaCount = 0;
    int baseCount = 0;
    for (const auto& pair : kAllColorPairs) {
        if (pair.category == PairCategory::CoreFixed) ++coreCount;
        else if (pair.category == PairCategory::SkiaWidgetFixed) ++skiaCount;
        else ++baseCount;
        const double ratio = contrastRatio(pair.fgArgb, pair.bgRgb);
        if (ratio < pair.minRatio) {
            std::fprintf(stderr, "[FAIL] WCAG contrast pair '%.*s' ratio=%.2f < min=%.2f\n",
                         static_cast<int>(pair.id.size()), pair.id.data(), ratio, pair.minRatio);
            ++g_failures;
        }
    }
    CHECK(coreCount == 8);
    CHECK(skiaCount == 15);
    CHECK(baseCount == 16);

    // High contrast palettes (Dark & Light) must exceed 7.0:1 AAA
    const auto darkHc = defaultDarkHighContrastPalette();
    CHECK(darkHc.enabled && darkHc.darkSurface);
    CHECK(contrastRatio(makeArgb(0xFF, darkHc.windowText), darkHc.windowBg) >= 7.0);
    CHECK(contrastRatio(makeArgb(0xFF, darkHc.highlightText), darkHc.highlight) >= 7.0);

    const auto lightHc = defaultLightHighContrastPalette();
    CHECK(lightHc.enabled && !lightHc.darkSurface);
    CHECK(contrastRatio(makeArgb(0xFF, lightHc.windowText), lightHc.windowBg) >= 7.0);
    CHECK(contrastRatio(makeArgb(0xFF, lightHc.highlightText), lightHc.highlight) >= 7.0);

    const auto customHc = makeHighContrastPalette(true, 0xFFFDF5u, 0x101010u, 0x004080u, 0xFFFFFFu, 0xFFFDF5u, 0x101010u, 0x555555u);
    CHECK(customHc.enabled && !customHc.darkSurface);
    CHECK(contrastRatio(makeArgb(0xFF, customHc.windowText), customHc.windowBg) >= 7.0);
}

#ifdef _WIN32
LRESULT CALLBACK testWndProc(HWND hwnd, UINT msg, WPARAM wp, LPARAM lp) {
    auto* uia = reinterpret_cast<IslandUiaHost*>(GetWindowLongPtrW(hwnd, GWLP_USERDATA));
    if (uia) {
        if (msg == WM_GETOBJECT) {
            if (auto res = uia->handleGetObject(wp, lp)) return *res;
        } else if (msg == IslandUiaHost::kDefaultAsyncDispatchMessage) {
            uia->drainPendingActions();
            return 0;
        } else if (msg == WM_NCDESTROY) {
            uia->disconnect();
        }
    }
    return DefWindowProcW(hwnd, msg, wp, lp);
}

void testWin32UiaProviderLifecycleAndCom() {
    WNDCLASSW wc{};
    wc.hInstance = GetModuleHandleW(nullptr);
    wc.lpfnWndProc = testWndProc;
    wc.lpszClassName = L"DotIsle.Test.UiaHost";
    RegisterClassW(&wc);

    HWND hwnd = CreateWindowExW(
        WS_EX_TOOLWINDOW | WS_EX_NOACTIVATE,
        wc.lpszClassName,
        L"DotIsle UIA Test",
        WS_POPUP,
        100, 20, 840, 260,
        nullptr, nullptr, wc.hInstance, nullptr);
    CHECK(hwnd != nullptr);
    if (!hwnd) return;

    std::wstring lastInvokedId;
    std::wstring lastFocusedId;
    auto uia = std::make_unique<IslandUiaHost>(
        hwnd,
        IslandUiaCallbacks{
            [&](const SemanticNode& node) { lastInvokedId = node.automationId; },
            [&](const std::wstring& id) { lastFocusedId = id; },
        });
    SetWindowLongPtrW(hwnd, GWLP_USERDATA, reinterpret_cast<LONG_PTR>(uia.get()));

    auto snap = makeBaseSnapshot(Card::music);
    snap.tier = 2;
    snap.frameWidthDip = 404.f;
    snap.frameHeightDip = 168.f;
    snap.likeAllowed = false;
    uia->syncState(snap, L"dotisle.media.play", false);

    // 1. WM_GETOBJECT returns non-zero for UiaRootObjectId, 0 for unrelated object ID
    const LRESULT uiaRes = SendMessageW(hwnd, WM_GETOBJECT, 0, static_cast<LPARAM>(UiaRootObjectId));
    CHECK(uiaRes != 0);
    const LRESULT nonUiaRes = SendMessageW(hwnd, WM_GETOBJECT, 0, static_cast<LPARAM>(OBJID_CLIENT));
    CHECK(nonUiaRes == 0);

    // 2. Acquire root provider and test QueryInterface / AddRef / Release
    IRawElementProviderSimple* rootSimple = uia->acquireRootProviderForTest();
    CHECK(rootSimple != nullptr);

    void* nullTest = nullptr;
    CHECK(rootSimple->QueryInterface(__uuidof(IUnknown), nullptr) == E_POINTER);
    CHECK(rootSimple->QueryInterface(__uuidof(IInvokeProvider), &nullTest) == E_NOINTERFACE);
    CHECK(nullTest == nullptr);

    IRawElementProviderFragment* rootFrag = nullptr;
    IRawElementProviderFragmentRoot* rootFragRoot = nullptr;
    CHECK(SUCCEEDED(rootSimple->QueryInterface(__uuidof(IRawElementProviderFragment), reinterpret_cast<void**>(&rootFrag))));
    CHECK(SUCCEEDED(rootSimple->QueryInterface(__uuidof(IRawElementProviderFragmentRoot), reinterpret_cast<void**>(&rootFragRoot))));
    CHECK(rootFrag != nullptr && rootFragRoot != nullptr);

    // Root properties
    VARIANT vName{};
    CHECK(SUCCEEDED(rootSimple->GetPropertyValue(UIA_NamePropertyId, &vName)));
    CHECK(vName.vt == VT_BSTR && vName.bstrVal != nullptr);
    CHECK(std::wstring(vName.bstrVal).find(L"夜曲") != std::wstring::npos);
    VariantClear(&vName);

    VARIANT vLive{};
    CHECK(SUCCEEDED(rootSimple->GetPropertyValue(UIA_LiveSettingPropertyId, &vLive)));
    CHECK(vLive.vt == VT_I4);
    VariantClear(&vLive);
    uia->announceLiveRegion(L"测试实时朗读播报");

    VARIANT vType{};
    CHECK(SUCCEEDED(rootSimple->GetPropertyValue(UIA_ControlTypePropertyId, &vType)));
    CHECK(vType.vt == VT_I4 && vType.lVal == UIA_PaneControlTypeId);
    VariantClear(&vType);

    // Navigate children and locate play + disabled like
    IRawElementProviderFragment* firstChild = nullptr;
    CHECK(SUCCEEDED(rootFrag->Navigate(NavigateDirection_FirstChild, &firstChild)));
    CHECK(firstChild != nullptr);

    // First child is disabled like button
    IInvokeProvider* likeInvoke = nullptr;
    CHECK(SUCCEEDED(firstChild->QueryInterface(__uuidof(IInvokeProvider), reinterpret_cast<void**>(&likeInvoke))));
    CHECK(likeInvoke->Invoke() == UIA_E_ELEMENTNOTENABLED);
    likeInvoke->Release();

    // GetFocus returns focused child (play)
    IRawElementProviderFragment* focusedFrag = nullptr;
    CHECK(SUCCEEDED(rootFragRoot->GetFocus(&focusedFrag)));
    CHECK(focusedFrag != nullptr);

    IRawElementProviderSimple* playSimple = nullptr;
    CHECK(SUCCEEDED(focusedFrag->QueryInterface(__uuidof(IRawElementProviderSimple), reinterpret_cast<void**>(&playSimple))));
    VARIANT vAutoId{};
    CHECK(SUCCEEDED(playSimple->GetPropertyValue(UIA_AutomationIdPropertyId, &vAutoId)));
    CHECK(vAutoId.vt == VT_BSTR && std::wstring(vAutoId.bstrVal) == L"dotisle.media.play");
    VariantClear(&vAutoId);

    VARIANT vHasFocus{};
    CHECK(SUCCEEDED(playSimple->GetPropertyValue(UIA_HasKeyboardFocusPropertyId, &vHasFocus)));
    CHECK(vHasFocus.vt == VT_BOOL && vHasFocus.boolVal == VARIANT_TRUE);
    VariantClear(&vHasFocus);

    // RuntimeId format {UiaAppendRuntimeId, positiveId}
    SAFEARRAY* rid = nullptr;
    CHECK(SUCCEEDED(focusedFrag->GetRuntimeId(&rid)));
    CHECK(rid != nullptr);
    LONG lb = 0, ub = -1;
    CHECK(SUCCEEDED(SafeArrayGetLBound(rid, 1, &lb)));
    CHECK(SUCCEEDED(SafeArrayGetUBound(rid, 1, &ub)));
    CHECK(lb == 0 && ub == 1);
    int32_t rid0 = 0, rid1 = 0;
    LONG i0 = 0, i1 = 1;
    CHECK(SUCCEEDED(SafeArrayGetElement(rid, &i0, &rid0)));
    CHECK(SUCCEEDED(SafeArrayGetElement(rid, &i1, &rid1)));
    CHECK(rid0 == UiaAppendRuntimeId && rid1 >= 2);
    SafeArrayDestroy(rid);

    // BoundingRectangle + ElementProviderFromPoint round-trip
    UiaRect playRect{};
    CHECK(SUCCEEDED(focusedFrag->get_BoundingRectangle(&playRect)));
    CHECK(playRect.width > 0.0 && playRect.height > 0.0);
    IRawElementProviderFragment* hitFrag = nullptr;
    CHECK(SUCCEEDED(rootFragRoot->ElementProviderFromPoint(
        playRect.left + playRect.width * 0.5,
        playRect.top + playRect.height * 0.5,
        &hitFrag)));
    CHECK(hitFrag != nullptr);
    hitFrag->Release();

    // Invoke play button via IInvokeProvider
    IInvokeProvider* playInvoke = nullptr;
    CHECK(SUCCEEDED(focusedFrag->QueryInterface(__uuidof(IInvokeProvider), reinterpret_cast<void**>(&playInvoke))));
    CHECK(SUCCEEDED(playInvoke->Invoke()));
    CHECK(lastInvokedId == L"dotisle.media.play");

    // SetFocus on play button
    CHECK(SUCCEEDED(focusedFrag->SetFocus()));
    CHECK(lastFocusedId == L"dotisle.media.play");

    // 3. Disconnect & destroy window while external COM refs are still held!
    SetWindowLongPtrW(hwnd, GWLP_USERDATA, 0);
    uia->disconnect();
    CHECK(uia->isDisconnected());
    uia.reset();
    DestroyWindow(hwnd);
    UnregisterClassW(wc.lpszClassName, wc.hInstance);

    // 4. All lingering external COM calls must safely return UIA_E_ELEMENTNOTAVAILABLE (no UAF/crash)
    VARIANT afterDisconnect{};
    CHECK(rootSimple->GetPropertyValue(UIA_NamePropertyId, &afterDisconnect) == UIA_E_ELEMENTNOTAVAILABLE);
    VariantClear(&afterDisconnect);
    CHECK(playSimple->GetPropertyValue(UIA_NamePropertyId, &afterDisconnect) == UIA_E_ELEMENTNOTAVAILABLE);
    VariantClear(&afterDisconnect);
    CHECK(playInvoke->Invoke() == UIA_E_ELEMENTNOTAVAILABLE);
    UiaRect deadRect{};
    CHECK(focusedFrag->get_BoundingRectangle(&deadRect) == UIA_E_ELEMENTNOTAVAILABLE);
    IRawElementProviderFragment* deadNav = nullptr;
    CHECK(rootFrag->Navigate(NavigateDirection_FirstChild, &deadNav) == UIA_E_ELEMENTNOTAVAILABLE);
    CHECK(deadNav == nullptr);

    // Release all external references cleanly
    playInvoke->Release();
    playSimple->Release();
    focusedFrag->Release();
    firstChild->Release();
    rootFragRoot->Release();
    rootFrag->Release();
    rootSimple->Release();
}
#endif

}  // namespace

int main() {
    testIslandTargetsAreSeparateAndInsideMargins();
    testEmptyAndHiddenStates();
    testCollapsedAndSatelliteStates();
    testExpandedMusicDefaultAndPanelLayouts();
    testExpandedAllCardTypes();
    testKeyboardNavigationStateMachine();
    testQuotaBoundingBoxAndMissingNodes();
    testMinimum24DipHitTargets();
    testFocusRingLiveAnnouncementsPauseAndReducedMotion();
    testSevenNativeSurfacesSemanticTrees();
    testWcag22All39ColorPairsAndHighContrast();
#ifdef _WIN32
    testWin32UiaProviderLifecycleAndCom();
#endif

    if (g_failures > 0) {
        std::fprintf(stderr, "[FAIL] accessibility_core_test: %d assertion(s) failed.\n", g_failures);
        return 1;
    }
    std::printf("[PASS] accessibility_core_test: all assertions passed.\n");
    return 0;
}
