#pragma once
#include "activity.h"
#include "surface_layout.h"
#include <algorithm>
#include <array>
#include <cmath>
#include <memory>
#include <string>

namespace island {
struct Artwork {
    static constexpr unsigned side = 192;
    std::array<unsigned char,side*side*4> pixels;
};

enum class RepeatMode : uint8_t { none = 0, track = 1, list = 2 };

/// 灵动岛音乐展开卡三种展示模式（循环切换：并列 -> 纯歌词 -> 纯播放器）
enum class MusicCardMode : uint8_t {
    Split = 0,      ///< 并列模式（560×192：左播放器 + 右歌词）
    LyricsOnly = 1, ///< 纯歌词模式（464×192：默认仅大视野居中歌词；鼠标悬停浮现歌名与三大金刚播放键）
    PlayerOnly = 2, ///< 纯播放器模式（356×184：紧凑经典封面 + 进度条 + 五键控制带）
};

constexpr MusicCardMode nextMusicCardMode(MusicCardMode mode) noexcept {
    switch (mode) {
    case MusicCardMode::Split: return MusicCardMode::LyricsOnly;
    case MusicCardMode::LyricsOnly: return MusicCardMode::PlayerOnly;
    case MusicCardMode::PlayerOnly:
    default: return MusicCardMode::Split;
    }
}

constexpr MusicCardMode parseMusicCardMode(std::wstring_view raw) noexcept {
    if (raw == L"LyricsOnly" || raw == L"lyricsOnly" || raw == L"Lyrics") return MusicCardMode::LyricsOnly;
    if (raw == L"PlayerOnly" || raw == L"playerOnly" || raw == L"Player") return MusicCardMode::PlayerOnly;
    return MusicCardMode::Split;
}

constexpr const wchar_t* musicCardModeKey(MusicCardMode mode) noexcept {
    switch (mode) {
    case MusicCardMode::LyricsOnly: return L"LyricsOnly";
    case MusicCardMode::PlayerOnly: return L"PlayerOnly";
    case MusicCardMode::Split:
    default: return L"Split";
    }
}

struct Playback {
    std::wstring key, source, title, artist, line, translation, nextLine, backend;
    std::wstring prevLine, prevTranslation, nextTranslation;
    unsigned wordStart = 0, wordEnd = 0;
    double wordFraction = 0, wordDuration = 0;
    std::shared_ptr<const Artwork> artwork;
    double position = 0, duration = 0, coverVersion = 0, rate = 1;
    unsigned sessionCount = 0, sessionIndex = 0;
    bool playing = false, canSeek = false, ready = false, failed = false;
    bool gsmtcAvailable = true, fallbackActive = false;
    RepeatMode repeatMode = RepeatMode::none;
    bool canChangeRepeat = false, shuffleActive = false, canChangeShuffle = false;
    bool operator==(const Playback&) const = default;

    // 允许保留已暂停的曲目时，也要排除只剩应用标识的空会话。
    bool canPresentMusic(bool hidePaused) const noexcept {
        return !key.empty() && (playing || (!hidePaused && (!title.empty() || !line.empty())));
    }

    std::wstring_view secondaryLyric(bool showTranslation, bool showNext) const {
        if (line.empty()) return {};
        if (showTranslation && !translation.empty() && translation != line) return translation;
        if (showNext && nextLine != line) return nextLine;
        return {};
    }
};

enum class Control {
    none, surface, like, previous, play, next, audio, seek,
    primary, auxiliary, cycle, translation, settings, sessionSwitch,
    close, todoNew, todoManage, residentFocus, residentTodo, residentCenter,
    extensionFirst, extensionSecond, extensionThird, extensionFourth,
    extensionFifth, extensionSixth, extensionSeventh, extensionEighth,
    repeatMode, shuffle, musicModeSwitch
};
inline constexpr unsigned kMaxExtensionButtons = 8;
inline constexpr std::pair<unsigned,Control> panelButtons[]{
    {35,Control::previous},{36,Control::play},{37,Control::next},{38,Control::translation},{39,Control::settings},{41,Control::like},{48,Control::audio}};

inline Control panelHit(const PanelGeometry& panel,float xpos,float ypos) {
    for (auto [id,control] : panelButtons) if (panel.boxes[id].contains(xpos,ypos)) return control;
    if (panel.boxes[6].contains(xpos,ypos)) return Control::seek;
    return Control::surface;
}

inline Box extensionButtonBox(float w, float h, unsigned index, unsigned count) {
    if (count == 0 || index >= count || w < 72.f || h < 76.f) return {};
    const auto track = surface_layout::action(w,count,index);
    return {track.start, h-48.f, track.length, 34.f};
}

inline Control extensionButtonControl(unsigned index) {
    switch (index) {
    case 0: return Control::extensionFirst;
    case 1: return Control::extensionSecond;
    case 2: return Control::extensionThird;
    case 3: return Control::extensionFourth;
    case 4: return Control::extensionFifth;
    case 5: return Control::extensionSixth;
    case 6: return Control::extensionSeventh;
    case 7: return Control::extensionEighth;
    default: return Control::none;
    }
}

inline int extensionButtonIndex(Control control) {
    switch (control) {
    case Control::extensionFirst: return 0;
    case Control::extensionSecond: return 1;
    case Control::extensionThird: return 2;
    case Control::extensionFourth: return 3;
    case Control::extensionFifth: return 4;
    case Control::extensionSixth: return 5;
    case Control::extensionSeventh: return 6;
    case Control::extensionEighth: return 7;
    default: return -1;
    }
}

inline bool isExtensionButtonControl(Control control) noexcept {
    return extensionButtonIndex(control) >= 0;
}

inline std::wstring pluginActionKey(const Activity& card, Control control) {
    const int index = extensionButtonIndex(control);
    if (index < 0 || static_cast<size_t>(index) >= card.buttons.size() || !card.buttons[static_cast<size_t>(index)].enabled) return {};
    if (card.id.starts_with(L"plugin:")) return card.id.substr(7)+L"/"+card.buttons[static_cast<size_t>(index)].id;
    if (card.id.starts_with(L"api:")) return card.id.substr(4)+L"/"+std::to_wstring(index);
    if (card.id.starts_with(L"ai_session:")) return card.id.substr(11)+L"/"+card.buttons[static_cast<size_t>(index)].id;
    if (card.id.starts_with(L"shelf:") || card.id.starts_with(L"clipboard:") || card.id.starts_with(L"inbox:") || card.id.starts_with(L"usb:"))
        return card.id+L"/"+card.buttons[static_cast<size_t>(index)].id;
    return {};
}

struct ActivityLayout {
    static constexpr float width = 404.f, height = 168.f;
    static constexpr float quotaWidth = 560.f, quotaHeight = 160.f;
    static constexpr float widthFor(Card card) { return card == Card::quota ? quotaWidth : width; }
    static constexpr float heightFor(Card card) { return card == Card::quota ? quotaHeight : height; }
    static float fitScale(float w, float h, Card card = Card::clock) {
        return surface_layout::fit(w,h,widthFor(card),heightFor(card));
    }

    static Control hit(const Activity& card, float w, float h, float x, float y) {
        for (unsigned index = 0; index < card.buttons.size(); ++index) {
            if (extensionButtonBox(w,h,index,static_cast<unsigned>(card.buttons.size())).contains(x,y))
                return card.buttons[index].enabled ? extensionButtonControl(index) : Control::none;
        }
        return hit(card.card,w,h,x,y,!card.primary.empty());
    }
    static Box closeBox(float w) { return {w - 42.f, 14.f, 28.f, 28.f}; }
    static Box shelfClearBox(float w) { return {w - 98.f, 16.f, 48.f, 24.f}; }

    // Agent 待审批收起胶囊右侧内嵌「允许 / 拒绝」按钮（渲染器与指针命中 100% 共享坐标）
    static bool isCompactAiApproval(const Activity& card) {
        return card.card == Card::extension &&
               card.id.starts_with(L"ai_session:") &&
               card.buttons.size() >= 2 &&
               card.buttons[0].id == L"approve" && card.buttons[0].enabled &&
               card.buttons[1].id == L"reject" && card.buttons[1].enabled;
    }
    static std::pair<Box, Box> compactSessionApprovalBoxes(float w, float h) {
        constexpr float btnW = 54.f, btnH = 26.f, gap = 6.f, rightPad = 9.f;
        const float y = (h - btnH) * 0.5f;
        const float rejectX = w - rightPad - btnW;
        const float allowX = rejectX - gap - btnW;
        return {Box{allowX, y, btnW, btnH}, Box{rejectX, y, btnW, btnH}};
    }
    static Box todoNewBox(float w) { return {w - 78.f, 14.f, 28.f, 28.f}; }
    static Box todoManageBox(float w) { return {w - 114.f, 14.f, 28.f, 28.f}; }
    static constexpr unsigned todoVisibleRows = 3;
    static Box todoRowBox(float w, unsigned row) { return {14.f, 48.f + static_cast<float>(row) * 35.f, w - 28.f, 35.f}; }
    static int todoRowAt(float w, float x, float y) {
        for (unsigned row = 0; row < todoVisibleRows; ++row) {
            if (todoRowBox(w, row).contains(x, y)) return static_cast<int>(row);
        }
        return -1;
    }

    // 文件中转站横向卡片布局（渲染器与鼠标命中/删除/拖出 100% 共享坐标）
    struct ShelfGrid {
        static constexpr float left = 18.f, top = 46.f, cardW = 84.f, cardH = 92.f, gap = 8.f;
        static constexpr float step = cardW + gap;
        static float viewportW(float w) { return std::max(84.f, w - 36.f); }
        static float maxScroll(float w, size_t count) {
            if (count == 0) return 0.f;
            float total = static_cast<float>(count) * step - gap;
            return std::max(0.f, total - viewportW(w));
        }
        static Box cardBox(size_t index, float scrollX) {
            return {left + static_cast<float>(index) * step - scrollX, top + 2.f, cardW, cardH};
        }
        static Box deleteBox(const Box& card) {
            return {card.left + card.width - 19.f, card.top + 3.f, 16.f, 16.f};
        }
        /// 24x24 DIP 最小无障碍命中热区（居中外扩，不改变 16x16 视觉图标尺寸）
        static Box deleteHitBox(const Box& card) {
            const Box visual = deleteBox(card);
            constexpr float kMin = 24.f;
            const float cx = visual.left + visual.width * 0.5f;
            const float cy = visual.top + visual.height * 0.5f;
            const float w = std::max(visual.width, kMin);
            const float h = std::max(visual.height, kMin);
            return {cx - w * 0.5f, cy - h * 0.5f, w, h};
        }
    };

    // 计时器：左下三枚圆形按钮，右侧留给大号数字
    static std::array<std::pair<Control, Box>, 3> timerButtons(float h) {
        constexpr float side = 54.f, step = side + surface_layout::actionGap;
        const float y = h - surface_layout::actionInset - side;
        const auto circle = [=](unsigned i) { return Box{surface_layout::actionInset + static_cast<float>(i) * step, y, side, side}; };
        return {{{Control::primary, circle(0)}, {Control::auxiliary, circle(1)}, {Control::settings, circle(2)}}};
    }

    static std::array<Box, 2> quotaHeaderButtons(float w) {
        return {{{w - 196.f, 14.f, 64.f, 26.f}, {w - 126.f, 14.f, 76.f, 26.f}}};
    }

    static std::array<Box, 2> quotaButtons(float w, float h) {
        const auto left = surface_layout::action(w,2,0);
        const auto right = surface_layout::action(w,2,1);
        return {{{left.start,h-48.f,left.length,34.f}, {right.start,h-48.f,right.length,34.f}}};
    }

    static std::array<std::pair<Control, Box>, 3> residentButtons(float w, float h) {
        auto button = [=](unsigned i) {
            auto track = surface_layout::action(w,3,i);
            return Box{track.start,h-48.f,track.length,34.f};
        };
        return {{{Control::residentFocus,button(0)}, {Control::residentTodo,button(1)},
                 {Control::residentCenter,button(2)}}};
    }

    static Control hit(Card card, float w, float h, float xpos, float ypos, bool interactive) {
        if (closeBox(w).contains(xpos, ypos)) return Control::close;
        if (card == Card::timer) {
            if (interactive) {
                for (const auto& [ctrl, box] : timerButtons(h)) {
                    if (box.contains(xpos, ypos)) return ctrl;
                }
            }
            return Control::surface;
        }
        if (card == Card::todo) {
            if (todoNewBox(w).contains(xpos, ypos)) return Control::todoNew;
            if (todoManageBox(w).contains(xpos, ypos)) return Control::todoManage;
            return Control::surface;
        }
        if (card == Card::clock) {
            for (const auto& [ctrl, box] : residentButtons(w, h)) {
                if (box.contains(xpos, ypos)) return ctrl;
            }
            return Control::surface;
        }
        if (card == Card::quota || card == Card::calendar) {
            if (closeBox(w).contains(xpos, ypos)) return Control::close;
            auto btns = (card == Card::quota) ? quotaHeaderButtons(w) : quotaButtons(w, h);
            if (btns[0].contains(xpos, ypos)) return Control::primary;
            if (btns[1].contains(xpos, ypos)) return Control::auxiliary;
            return Control::surface;
        }
        return Control::surface;
    }
};

struct Button {
    Control control;
    float center, size;
};

// 设计坐标等比居中映射到当前壳体。绘制和指针反算共用同一帧的缩放与偏移。
struct CardFit {
    float scale = 1.f, left = 0.f, top = 0.f;

    static CardFit centered(float w, float h, float designW, float designH, float zoom = 1.f) noexcept {
        const float s = surface_layout::fit(w, h, designW, designH) * zoom;
        return {s, (w - designW * s) * 0.5f, (h - designH * s) * 0.5f};
    }

    float localX(float x) const noexcept { return scale > 0.f ? (x - left) / scale : -1.f; }
    float localY(float y) const noexcept { return scale > 0.f ? (y - top) / scale : -1.f; }
};

enum class WorkbenchAction {
    none,
    open,
    close,
    pin,
    focus,
    timer,
    complete,
    snooze,
    focusTodo,
    meeting,
    previous,
    play,
    next,
    like,
    seek,
    edit,
    add,
    save,
    homePage,
    musicPage,
    calendarPage,
    focusPage,
    todosPage,
    quotaPage,
    previousTodos,
    nextTodos,
    shuffle,
    volume,
    focusMode,
    restMode,
    duration,
    audioLevel,
    newTodo,
    quotaRefresh,
    quotaSettings,
    quotaSelect
};
enum class WorkbenchPage { home, music, calendar, focus, todos, quota };
enum class WorkbenchLead { automatic, music, calendar, todos };
struct WorkbenchView {
    WorkbenchPage page = WorkbenchPage::home;
    WorkbenchLead lead = WorkbenchLead::automatic;
    bool reversed = false;
    unsigned todoOffset = 0;
    unsigned quotaIndex = 0;
    bool rest = false;
    int focusMinutes = 25, restMinutes = 5;
};
struct WorkbenchTarget {
    WorkbenchAction action = WorkbenchAction::none;
    int row = -1;
    Box box{};
};

// 工作台只在这一处定义几何，绘制、原生输入框与宿主命中共用面板 DIP 坐标。
struct WorkbenchLayout {
    static constexpr float width = 560.f, bodyHeight = 156.f, height = 196.f;
    static constexpr float musicBodyHeight = 192.f, musicHeight = 232.f;
    static constexpr float homeWidth = 804.f, homeBodyHeight = 116.f, homeHeight = 148.f;
    static constexpr float widthFor(WorkbenchPage page) noexcept {
        return page == WorkbenchPage::home ? homeWidth : width;
    }
    static constexpr float displayWidthFor(WorkbenchPage page) noexcept {
        return page == WorkbenchPage::home ? 1160.f : (page == WorkbenchPage::music ? 720.f : 760.f);
    }
    static constexpr float heightFor(WorkbenchPage page) noexcept {
        return page == WorkbenchPage::home ? homeHeight : (page == WorkbenchPage::music ? musicHeight : height);
    }
    static constexpr float bodyHeightFor(WorkbenchPage page) noexcept {
        return page == WorkbenchPage::home ? homeBodyHeight : (page == WorkbenchPage::music ? musicBodyHeight : bodyHeight);
    }
    static constexpr float entryExtent = 34.f;
    static constexpr unsigned visibleRows = 3;
    static constexpr Box pinButton{95.f, 166.f, 28.f, 28.f};
    static constexpr Box closeButton{437.f, 166.f, 28.f, 28.f};
    static constexpr Box message{26.f, 105.f, 324.f, 28.f};
    static constexpr Box focusLabel{48.f, 22.f, 126.f, 18.f};
    static constexpr Box focusValue{28.f, 45.f, 256.f, 50.f};
    static constexpr Box focusTitle{28.f, 97.f, 256.f, 18.f};
    static constexpr Box focusButton{316.f, 100.f, 178.f, 30.f};
    static constexpr Box focusPageFocusMode{316.f, 20.f, 104.f, 22.f};
    static constexpr Box focusPageRestMode{428.f, 20.f, 104.f, 22.f};
    static constexpr Box focusPageDuration{316.f, 52.f, 216.f, 36.f};
    static constexpr Box focusPageMuteButton{502.f, 100.f, 30.f, 30.f};
    static constexpr Box meetingLabel{24.f, 39.f, 120.f, 15.f};
    static constexpr Box meetingTitle{36.f, 60.f, 180.f, 20.f};
    static constexpr Box meetingTime{36.f, 80.f, 180.f, 16.f};
    static constexpr Box meetingButton{222.f, 67.f, 54.f, 24.f};
    static constexpr Box musicTitle{90.f, 24.f, 132.f, 22.f};
    static constexpr Box previousButton{74.f, 111.f, 30.f, 28.f};
    static constexpr Box playButton{123.f, 107.f, 36.f, 36.f};
    static constexpr Box nextButton{178.f, 111.f, 30.f, 28.f};
    static constexpr Box shuffleButton{28.f, 111.f, 28.f, 28.f};
    static constexpr Box volumeButton{224.f, 111.f, 28.f, 28.f};
    static constexpr Box musicArtist{90.f, 46.f, 132.f, 18.f};
    static constexpr Box musicLyric{282.f, 64.f, 254.f, 28.f};
    static constexpr Box focusRail{28.f, 124.f, 256.f, 5.f};
    static constexpr Box quickLabel{48.f, 18.f, 52.f, 24.f};
    static constexpr Box todosLabel{24.f, 16.f, 44.f, 22.f};
    static constexpr Box homeDividerFirst{252.f, 22.f, 1.f, 112.f};
    static constexpr Box homeDividerSecond{386.f, 22.f, 1.f, 112.f};
    static constexpr Box seekTrack{58.f, 84.f, 162.f, 16.f};
    static constexpr Box addButton{362.f, 104.f, 82.f, 30.f};
    static constexpr Box saveButton{452.f, 104.f, 82.f, 30.f};
    static constexpr Box previousTodosButton{398.f, 15.f, 24.f, 24.f};
    static constexpr Box nextTodosButton{426.f, 15.f, 24.f, 24.f};
    static constexpr Box quickButton{458.f, 15.f, 78.f, 24.f};
    static constexpr Box quotaLabel{46.f, 16.f, 62.f, 22.f};
    static constexpr Box quotaRefreshButton{402.f, 15.f, 60.f, 24.f};
    static constexpr Box quotaSettingsButton{468.f, 15.f, 68.f, 24.f};
    static Box quotaProviderTab(unsigned index, unsigned count) noexcept {
        if (count == 0u || index >= count) return {};
        const unsigned capped = std::min(count, 4u);
        const float gap = 5.f;
        const float avail = 278.f;
        const float tabW = std::min(88.f, (avail - gap * static_cast<float>(capped - 1u)) / static_cast<float>(capped));
        return {114.f + static_cast<float>(index) * (tabW + gap), 16.f, tabW, 22.f};
    }
    static constexpr float bodyRadius = 30.f, dockRadius = 13.f;
    static Box body() noexcept { return {0.f, 0.f, width, bodyHeight}; }
    static Box dock(WorkbenchPage page = WorkbenchPage::home) noexcept {
        return {(widthFor(page) - 228.f) * .5f, bodyHeightFor(page) + 6.f, 228.f, 26.f};
    }
    static Box pinFor(WorkbenchPage page) noexcept {
        const auto b = dock(page);
        return {b.left, b.top, 22.f, 26.f};
    }
    static Box closeFor(WorkbenchPage page) noexcept {
        const auto b = dock(page);
        return {b.left + b.width - 22.f, b.top, 22.f, 26.f};
    }
    static Box navigationSlot(unsigned index, WorkbenchPage page, WorkbenchPage previous, float mix) noexcept {
        const auto selected = static_cast<unsigned>(page), old = static_cast<unsigned>(previous);
        const float t = std::isfinite(mix) ? std::clamp(mix, 0.f, 1.f) : 1.f;
        const auto d = dock(page);
        float x = d.left + 22.f;
        for (unsigned i = 0; i < index; ++i)
            x += 27.f + 22.f * ((i == old ? 1.f - t : 0.f) + (i == selected ? t : 0.f));
        return {x, d.top, 27.f + 22.f * ((index == old ? 1.f - t : 0.f) + (index == selected ? t : 0.f)), 26.f};
    }
    static Box navigationSlot(unsigned index, WorkbenchPage page) noexcept {
        return navigationSlot(index, page, page, 1.f);
    }
    static Box navigationSelection(WorkbenchPage page, WorkbenchPage previous, float mix) noexcept {
        const auto a = navigationSlot(static_cast<unsigned>(previous), page, previous, mix);
        const auto b = navigationSlot(static_cast<unsigned>(page), page, previous, mix);
        const float t = std::isfinite(mix) ? std::clamp(mix, 0.f, 1.f) : 1.f;
        return {std::lerp(a.left, b.left, t) + 1.f, dock(page).top + 2.f, std::lerp(a.width, b.width, t) - 2.f,
                22.f};
    }
    static WorkbenchLead lead(const WorkbenchView &view, const Playback *live) noexcept {
        if (view.lead != WorkbenchLead::automatic)
            return view.lead;
        return live&&live->ready&&!live->failed&&!live->key.empty()?WorkbenchLead::music:WorkbenchLead::calendar;
    }
    static Box leadPane() noexcept { return {16.f, 10.f, 162.f, 96.f}; }
    static Box timerPane(const WorkbenchView &) noexcept { return {190.f, 10.f, 160.f, 96.f}; }
    static Box auxiliaryPane(const WorkbenchView &) noexcept { return {625.f, 10.f, 163.f, 96.f}; }
    static Box paneHeader(Box pane) noexcept { return {pane.left, pane.top, pane.width, 22.f}; }
    static Box homeCover() noexcept { return {22.f, 18.f, 54.f, 54.f}; }
    static Box musicCover() noexcept { return {24.f, 20.f, 56.f, 56.f}; }
    static Box homeMusicTitle() noexcept { return {84.f, 18.f, 90.f, 18.f}; }
    static Box homeMusicWave() noexcept { return {150.f, 45.f, 28.f, 10.f}; }
    static Box homeMusicArtist() noexcept { return {84.f, 36.f, 90.f, 14.f}; }
    static Box homeSeek() noexcept { return {52.f, 85.f, 90.f, 12.f}; }
    static Box homeMusicButton(unsigned index) noexcept {
        return {index == 1u ? 84.f : index == 2u ? 114.f : index == 3u ? 144.f : 16.f, 52.f, 26.f, 22.f};
    }
    static Box timerControl(const WorkbenchView &view) noexcept {
        const auto p = timerPane(view);
        return {p.left, p.top + 66.f, 72.f, 24.f};
    }
    static Box homeTodoRow(unsigned row, Box pane) noexcept {
        return {pane.left, pane.top + 22.f + 24.f * static_cast<float>(row), pane.width, 24.f};
    }
    static Box homeTodoComplete(unsigned row, Box pane) noexcept {
        const auto b = homeTodoRow(row, pane);
        return {b.left, b.top, 22.f, b.height};
    }
    static Box homeTodoTitle(unsigned row, Box pane) noexcept {
        const auto b = homeTodoRow(row, pane);
        return {b.left + 28.f, b.top, b.width - 28.f, b.height};
    }
    static Box homeTimerValue(const WorkbenchView &view) noexcept {
        const auto p = timerPane(view);
        return {p.left + 86.f, p.top + 6.f, 74.f, 26.f};
    }
    static Box homeTimerRail(const WorkbenchView &view) noexcept {
        const auto p = timerPane(view);
        return {p.left, p.top + 102.f, p.width, 4.f};
    }
    static Box homeTimerTitle(const WorkbenchView &view) noexcept {
        const auto p = timerPane(view);
        return {p.left, p.top + 26.f, p.width, 18.f};
    }
    static Box homeAuxTitle(Box pane) noexcept { return {pane.left, pane.top + 30.f, pane.width, 40.f}; }
    static Box homeAuxTime(Box pane) noexcept { return {pane.left, pane.top + 74.f, pane.width, 18.f}; }
    static Box homeAuxOpen(Box pane) noexcept { return {pane.left, 80.f, pane.width, 23.f}; }
    static Box calendarWeekday(unsigned index) noexcept {
        return {306.f + 32.5f * static_cast<float>(index), 39.f, 30.f, 13.f};
    }
    static Box homeDateTitle() noexcept { return {22.f, 20.f, 218.f, 26.f}; }
    static Box homeCalendarCell(unsigned index) noexcept {
        return {22.f + 31.f * static_cast<float>(index), 54.f, 28.f, 24.f};
    }
    static Box homeCalendarDay(unsigned index) noexcept {
        auto b = homeCalendarCell(index);
        b.top += 23.f;
        return b;
    }
    static Box homeMeeting() noexcept { return {22.f, 109.f, 218.f, 24.f}; }
    static Box calendarHeading() noexcept { return {308.f, 17.f, 160.f, 20.f}; }
    static Box calendarCell(unsigned index, unsigned totalRows = 6u) noexcept {
        const float step = totalRows <= 5u ? 16.4f : 14.f;
        const float cellH = totalRows <= 5u ? 16.f : 13.8f;
        const float baseY = totalRows <= 5u ? 56.f : 54.f;
        return {306.f + 32.5f * static_cast<float>(index % 7u), baseY + step * static_cast<float>(index / 7u),
                30.f, cellH};
    }

    static Box entry(Box capsule, bool vertical) noexcept {
        if (capsule.width <= 0.f || capsule.height <= 0.f)
            return {};
        const float w = std::min(capsule.width, vertical ? capsule.width : entryExtent);
        const float h = std::min(capsule.height, vertical ? entryExtent : capsule.height);
        const float side = std::min({28.f, w - 4.f, h - 4.f});
        if (side <= 0.f)
            return {};
        return {capsule.left + (w - side) * .5f, capsule.top + (h - side) * .5f, side, side};
    }
    static Box editor() noexcept { return {26.f, 56.f, 508.f, 36.f}; }
    static Box editorText() noexcept {
        const auto b = editor();
        return {b.left + 10.f, b.top, b.width - 20.f, b.height};
    }
    static constexpr float editorCaretWidth = 1.2f, editorCaretHeight = 16.f, editorScrollInset = 8.f;
    static Box todoRow(unsigned row) noexcept {
        return {24.f, 45.f + 33.f * static_cast<float>(row), 512.f, 28.f};
    }
    static Box todoComplete(unsigned row) noexcept {
        const auto b = todoRow(row);
        return {b.left + 4.f, b.top + 2.f, 24.f, 24.f};
    }
    static Box todoTitle(unsigned row) noexcept {
        const auto b = todoRow(row);
        return {b.left + 34.f, b.top, 276.f, b.height};
    }
    static Box todoClock(unsigned row) noexcept {
        const auto b = todoRow(row);
        return {b.left + 260.f, b.top, 48.f, b.height};
    }
    static Box todoSnooze(unsigned row) noexcept {
        const auto b = todoRow(row);
        return {b.left + 320.f, b.top + 3.f, 94.f, 22.f};
    }
    static Box todoFocus(unsigned row) noexcept {
        const auto b = todoRow(row);
        return {b.left + 422.f, b.top + 3.f, 84.f, 22.f};
    }
    static CardFit fit(float w, float h) noexcept {
        const float s = surface_layout::fit(w, h, width, height);
        return {s, (w - width * s) * .5f, 0.f};
    }
    static CardFit fit(float w, float h, WorkbenchPage page) noexcept {
        const float dw = widthFor(page), dh = heightFor(page);
        const float s = surface_layout::fit(w, h, dw, dh);
        return {s, (w - dw * s) * .5f, 0.f};
    }
    static Box focusMode() noexcept { return {190.f, 14.f, 42.f, 20.f}; }
    static Box restMode() noexcept { return {237.f, 14.f, 42.f, 20.f}; }
    static Box duration() noexcept { return {190.f, 42.f, 160.f, 30.f}; }
    static Box homeMuteButton() noexcept { return {274.f, 76.f, 24.f, 24.f}; }
    static Box homeFocusPage() noexcept { return {308.f, 76.f, 24.f, 24.f}; }
    static int minuteAt(const WorkbenchView &view, float ratio) noexcept {
        const int current = view.rest ? view.restMinutes : view.focusMinutes, max = view.rest ? 30 : 60;
        const float t = std::isfinite(ratio) ? std::clamp(ratio, 0.f, 1.f) : .5f;
        return std::clamp(current + static_cast<int>(std::lround((t - .5f) * 20.f)), 1, max);
    }
    static Box audioRow(unsigned row) noexcept {
        return {365.f, 14.f + 28.f * static_cast<float>(row), 115.f, 22.f};
    }
    static Box shifted(Box b, float x) noexcept {
        b.left += x;
        return b;
    }
    static float playerShift(const WorkbenchView &view) noexcept {
        return view.lead == WorkbenchLead::calendar ? 609.f : 0.f;
    }
    static float calendarShift(const WorkbenchView &view) noexcept {
        return view.lead == WorkbenchLead::calendar ? -609.f : 0.f;
    }
    static Box audioRow(unsigned row, const WorkbenchView &view) noexcept {
        return shifted(audioRow(row), view.reversed ? 130.f : 0.f);
    }
    static Box cpuBox(const WorkbenchView &view) noexcept {
        return shifted(cpuBox(), view.reversed ? -130.f : 0.f);
    }
    static Box memoryBox(const WorkbenchView &view) noexcept {
        return shifted(memoryBox(), view.reversed ? -130.f : 0.f);
    }
    static Box homeCalendar(const WorkbenchView &view) noexcept {
        return {625.f + calendarShift(view), 10.f, 163.f, 96.f};
    }
    static Box homeMonth(const WorkbenchView& view) noexcept{return {625.f+calendarShift(view),32.f,42.f,26.f};}
    static Box homeWeekday(unsigned index,const WorkbenchView& view) noexcept{return {670.f+calendarShift(view)+17.f*static_cast<float>(index),30.f,16.f,12.f};}
    static Box homeDay(unsigned index,const WorkbenchView& view) noexcept{auto b=homeWeekday(index,view);b.top=44.f;b.height=18.f;return b;}
    static Box homeSchedule(const WorkbenchView& view) noexcept{return {625.f+calendarShift(view),82.f,163.f,23.f};}
    static Box homeCalendarEmpty(const WorkbenchView& view) noexcept{return {698.f+calendarShift(view),64.f,18.f,18.f};}
    static Box homeScheduleDivider(const WorkbenchView& view) noexcept{return {625.f+calendarShift(view),68.f,163.f,1.f};}
    static Box systemIcon(Box card) noexcept{return {card.left+5.f,card.top+8.f,9.f,9.f};}
    static Box systemValue(Box card) noexcept{return {card.left+17.f,card.top+3.f,card.width-20.f,18.f};}
    static Box audioSystemDivider(const WorkbenchView& view) noexcept{return {view.reversed?485.f:488.f,16.f,1.f,83.f};}
    static Box cpuBox() noexcept { return {495.f, 14.f, 53.f, 86.f}; }
    static Box memoryBox() noexcept { return {556.f, 14.f, 53.f, 86.f}; }
    static float stripWidth(const std::vector<persistent::StripTile> &tiles, bool entryVisible) noexcept {
        if (tiles.empty())
            return 0.f;
        return tiles.back().x + tiles.back().width +
               std::max(0.f, tiles.front().x - (entryVisible ? entryExtent : 0.f));
    }

    static std::vector<WorkbenchTarget> targets(const WorkbenchSnapshot &snapshot, const Playback *live,
                                                const WorkbenchView &view = {}) {
        auto resolvedView=view;resolvedView.lead=lead(view,live);
        std::vector<WorkbenchTarget> result{{WorkbenchAction::pin, -1, pinFor(view.page)},
                                            {WorkbenchAction::close, -1, closeFor(view.page)}};
        constexpr WorkbenchAction pages[]{WorkbenchAction::homePage,     WorkbenchAction::musicPage,
                                          WorkbenchAction::calendarPage, WorkbenchAction::focusPage,
                                          WorkbenchAction::todosPage,    WorkbenchAction::quotaPage};
        for (unsigned i = 0; i < 6u; ++i)
            result.push_back({pages[i], -1, navigationSlot(i, view.page)});
        const bool home = view.page == WorkbenchPage::home, music = view.page == WorkbenchPage::music;
        const bool hasMusic = live && live->ready && !live->failed && !live->key.empty();
        if (home || view.page == WorkbenchPage::focus) {
            const auto b = home ? timerControl(view) : focusButton;
            if (snapshot.timerId.empty())
                result.push_back({WorkbenchAction::focus, -1, b});
            else if (!snapshot.timerAction.empty())
                result.push_back({WorkbenchAction::timer, -1, b});
            if (!home) {
                if (snapshot.timerId.empty()) {
                    result.push_back({WorkbenchAction::focusMode, -1, focusPageFocusMode});
                    result.push_back({WorkbenchAction::restMode, -1, focusPageRestMode});
                    result.push_back({WorkbenchAction::duration, -1, focusPageDuration});
                }
                result.push_back({WorkbenchAction::volume, -1, focusPageMuteButton});
            }
        }
        if (view.page == WorkbenchPage::calendar && snapshot.canJoin && !snapshot.meetingId.empty())
            result.push_back({WorkbenchAction::meeting, -1, meetingButton});
        if ((home && lead(view, live) == WorkbenchLead::todos) || view.page == WorkbenchPage::todos) {
            const unsigned offset =
                view.page == WorkbenchPage::todos
                    ? std::min<unsigned>(view.todoOffset,
                                         snapshot.todos.size() > visibleRows
                                             ? static_cast<unsigned>(snapshot.todos.size() - visibleRows)
                                             : 0u)
                    : 0u;
            const auto pane = lead(view, live) == WorkbenchLead::todos ? leadPane() : auxiliaryPane(view);
            for (unsigned row = 0; row < visibleRows && row + offset < snapshot.todos.size(); ++row) {
                if (!snapshot.todosEnabled || snapshot.todos[row + offset].id.empty())
                    continue;
                const auto index = static_cast<int>(row + offset);
                result.push_back(
                    {WorkbenchAction::complete, index, home ? homeTodoComplete(row, pane) : todoComplete(row)});
                if (!home) {
                    result.push_back({WorkbenchAction::snooze, index, todoSnooze(row)});
                    result.push_back({WorkbenchAction::focusTodo, index, todoFocus(row)});
                }
            }
            if (!home) {
                if (offset > 0)
                    result.push_back({WorkbenchAction::previousTodos, -1, previousTodosButton});
                if (offset + visibleRows < snapshot.todos.size())
                    result.push_back({WorkbenchAction::nextTodos, -1, nextTodosButton});
                if (snapshot.todosEnabled)
                    result.push_back({WorkbenchAction::newTodo, -1, quickButton});
            }
        }
        if (hasMusic && (music || (home && lead(view, live) != WorkbenchLead::todos))) {
            if (music) {
                // 与复用自非常驻旗舰双栏音乐展开卡（560×192 Split）的热区 1:1 像素对齐
                const auto btnBox = [](float cx, float cy, float sz) noexcept {
                    return Box{cx - sz * .5f, cy - sz * .5f, sz, sz};
                };
                constexpr float leftEdge = 34.f, rightEdge = 246.f, step = (rightEdge - leftEdge) / 4.f, row = 152.f;
                result.push_back({WorkbenchAction::like, -1, btnBox(leftEdge, row, 40.f)});
                result.push_back({WorkbenchAction::previous, -1, btnBox(leftEdge + step, row, 44.f)});
                result.push_back({WorkbenchAction::play, -1, btnBox(leftEdge + step * 2.f, row, 48.f)});
                result.push_back({WorkbenchAction::next, -1, btnBox(leftEdge + step * 3.f, row, 44.f)});
                result.push_back({WorkbenchAction::volume, -1, btnBox(rightEdge, row, 40.f)});
                if (live->canSeek && std::isfinite(live->duration) && live->duration > 0.)
                    result.push_back({WorkbenchAction::seek, -1, {60.f, 99.f, 158.f, 20.f}});
            } else {
                result.push_back({WorkbenchAction::previous, -1, shifted(homeMusicButton(1), playerShift(resolvedView))});
                result.push_back({WorkbenchAction::play, -1, shifted(homeMusicButton(2), playerShift(resolvedView))});
                result.push_back({WorkbenchAction::next, -1, shifted(homeMusicButton(3), playerShift(resolvedView))});
                if (live->canSeek && std::isfinite(live->duration) && live->duration > 0.)
                    result.push_back({WorkbenchAction::seek, -1, shifted(homeSeek(), playerShift(resolvedView))});
            }
        }
        if (view.page == WorkbenchPage::quota) {
            const unsigned count = static_cast<unsigned>(std::min<size_t>(snapshot.quotaRows.size(), 4u));
            if (count > 1u) {
                for (unsigned i = 0; i < count; ++i)
                    result.push_back({WorkbenchAction::quotaSelect, static_cast<int>(i), quotaProviderTab(i, count)});
            }
            result.push_back({WorkbenchAction::quotaRefresh, -1, quotaRefreshButton});
            result.push_back({WorkbenchAction::quotaSettings, -1, quotaSettingsButton});
        }
        if (home) {
            if (snapshot.timerId.empty()) {
                result.push_back({WorkbenchAction::focusMode, -1, focusMode()});
                result.push_back({WorkbenchAction::restMode, -1, restMode()});
                result.push_back({WorkbenchAction::duration, -1, duration()});
            }
            for (unsigned row = 0; row < 3u && row < snapshot.audioRows.size(); ++row)
                if (!snapshot.audioRows[row].id.empty())
                    result.push_back({WorkbenchAction::audioLevel, static_cast<int>(row), audioRow(row, view)});
            if (!hasMusic && lead(view, live) != WorkbenchLead::todos)
                result.push_back(
                    {WorkbenchAction::musicPage, -1, shifted(homeMusicTitle(), playerShift(resolvedView))});
            result.push_back({WorkbenchAction::calendarPage, -1, homeCalendar(resolvedView)});
            result.push_back({WorkbenchAction::volume, -1, homeMuteButton()});
            result.push_back({WorkbenchAction::focusPage, -1, homeFocusPage()});
        }
        return result;
    }
};

struct MusicLayout {
    static constexpr float expandedWidth = 560.f, expandedHeight = 192.f;
    static constexpr float lyricsOnlyWidth = 464.f, lyricsOnlyHeight = 192.f;
    static constexpr float playerOnlyWidth = 356.f, playerOnlyHeight = 184.f;
    static constexpr float compactRow = 128.f, compactRailLeft = 63.f, compactRailY = 84.f;

    static constexpr float expandedWidthFor(MusicCardMode m) noexcept {
        switch (m) {
        case MusicCardMode::LyricsOnly: return lyricsOnlyWidth;
        case MusicCardMode::PlayerOnly: return playerOnlyWidth;
        case MusicCardMode::Split:
        default: return expandedWidth;
        }
    }
    static constexpr float expandedHeightFor(MusicCardMode m) noexcept {
        switch (m) {
        case MusicCardMode::LyricsOnly: return lyricsOnlyHeight;
        case MusicCardMode::PlayerOnly: return playerOnlyHeight;
        case MusicCardMode::Split:
        default: return expandedHeight;
        }
    }

    static float transitionProgress(float mix) noexcept {
        const float t = std::clamp(mix, 0.f, 1.f);
        return t * t * (3.f - 2.f * t);
    }

    static CardFit fit(float w, float h, MusicCardMode mode, float mix, bool outgoing = false) noexcept {
        const float t = transitionProgress(mix);
        const float zoom = outgoing ? std::lerp(1.f, 0.94f, t) : std::lerp(0.95f, 1.f, t);
        return CardFit::centered(w, h, expandedWidthFor(mode), expandedHeightFor(mode), zoom);
    }

    static CardFit lyricsControlFit(float w, float hoverMix) noexcept {
        const float zoom = std::lerp(0.95f, 1.f, transitionProgress(hoverMix));
        return {zoom, w * (1.f - zoom) * 0.5f, lyricsOnlyHeight * (1.f - zoom) * 0.5f};
    }

    MusicCardMode mode = MusicCardMode::Split;
    bool dualPane = false;
    bool hasModeBar = false;
    bool hasButtons = true;
    bool hasRail = true;
    bool hasSessionTarget = true;
    bool hasLyrics = false;
    size_t buttonCount = 5;
    float cardWidth = 404.f;
    float splitX = 272.f;
    float row = compactRow;
    float railLeft = compactRailLeft;
    float railY = compactRailY;
    float railWidth = 278.f;
    std::array<Button,5> buttons{};

    MusicLayout(float width, float scale, MusicCardMode m = MusicCardMode::Split) : mode(m), cardWidth(width) {
        auto snap = [scale](float value) { return std::nearbyint(value*scale)/scale; };
        if (m == MusicCardMode::LyricsOnly) {
            dualPane = false;
            hasModeBar = true;
            hasButtons = true;
            hasRail = false;
            hasSessionTarget = false;
            hasLyrics = true;
            buttonCount = 3;
            splitX = width;
            railLeft = 0.f;
            railWidth = 0.f;
            railY = 0.f;
            row = 122.f;
            const float mid = width * 0.5f;
            buttons = {
                Button{Control::previous, snap(mid - 82.f), 46.f},
                Button{Control::play, snap(mid), 58.f},
                Button{Control::next, snap(mid + 82.f), 46.f},
                Button{Control::none, 0.f, 0.f},
                Button{Control::none, 0.f, 0.f},
            };
        } else if (m == MusicCardMode::PlayerOnly) {
            dualPane = false;
            hasModeBar = true;
            hasButtons = true;
            hasRail = true;
            hasSessionTarget = true;
            hasLyrics = false;
            buttonCount = 5;
            splitX = width;
            railLeft = 58.f;
            railWidth = std::max(80.f, width - railLeft * 2.f);
            railY = 105.f;
            row = 144.f;
            const float leftEdge = 36.f;
            const float rightEdge = width - 36.f;
            const float step = (rightEdge - leftEdge) / 4.f;
            buttons = {
                Button{Control::like, snap(leftEdge), 40.f},
                Button{Control::previous, snap(leftEdge + step), 44.f},
                Button{Control::play, snap(leftEdge + step * 2.f), 48.f},
                Button{Control::next, snap(leftEdge + step * 3.f), 44.f},
                Button{Control::audio, snap(rightEdge), 40.f},
            };
        } else if (width >= 480.f) {
            dualPane = true;
            hasModeBar = true;
            hasButtons = true;
            hasRail = true;
            hasSessionTarget = true;
            hasLyrics = true;
            buttonCount = 5;
            splitX = snap(width * 0.50f);
            railLeft = 60.f;
            railWidth = std::max(80.f, splitX - railLeft - 62.f);
            railY = 109.f;
            row = 152.f;
            const float leftEdge = 34.f;
            const float rightEdge = splitX - 34.f;
            const float step = (rightEdge - leftEdge) / 4.f;
            buttons = {
                Button{Control::like, snap(leftEdge), 40.f},
                Button{Control::previous, snap(leftEdge + step), 44.f},
                Button{Control::play, snap(leftEdge + step * 2.f), 48.f},
                Button{Control::next, snap(leftEdge + step * 3.f), 44.f},
                Button{Control::audio, snap(rightEdge), 40.f},
            };
        } else {
            dualPane = false;
            hasModeBar = false;
            hasButtons = true;
            hasRail = true;
            hasSessionTarget = true;
            hasLyrics = false;
            buttonCount = 5;
            splitX = width;
            railLeft = compactRailLeft;
            railWidth = std::max(40.f, width - railLeft * 2.f);
            railY = compactRailY;
            row = compactRow;
            float like = snap(45.f), play = snap(width / 2.f), audio = snap(width - 45.f);
            buttons = {
                Button{Control::like, like, 38.f},
                Button{Control::previous, snap((like + play) / 2.f), 38.f},
                Button{Control::play, play, 52.f},
                Button{Control::next, snap((play + audio) / 2.f), 38.f},
                Button{Control::audio, audio, 38.f},
            };
        }
    }

    static constexpr Box coverBox{18.f, 18.f, 68.f, 68.f};
    static constexpr Box sourceBox{70.f, 70.f, 20.f, 20.f}; // 播放来源角标，压在封面右下角

    // 点击封面：单会话唤起播放器，多会话切换播放源
    static Box sessionBox(float width, MusicCardMode m = MusicCardMode::Split) {
        if (m == MusicCardMode::PlayerOnly || width >= 480.f) return coverBox;
        return {width - 122.f, 20.f, 70.f, 20.f};
    }

    /// 满足 WCAG 2.2 最小 24x24 DIP 命中热区的会话切换盒（不改变视觉绘制矩形）
    static Box sessionHitBox(float width, MusicCardMode m = MusicCardMode::Split) {
        Box b = sessionBox(width, m);
        if (b.height < 24.f) {
            const float cy = b.top + b.height * 0.5f;
            b.height = 24.f;
            b.top = cy - 12.f;
        }
        return b;
    }

    /// 右上角唯一操作钮：直接替换原设置按钮，用于循环切换三种音乐卡片模式
    static Box modeSwitchBox(float width) {
        return {width - 46.f, 20.f, 28.f, 28.f};
    }

    // 歌词区内嵌容器，与外框保持对称留白
    static Box lyricBox(float width, MusicCardMode m = MusicCardMode::Split) {
        if (m == MusicCardMode::LyricsOnly) {
            return {24.f, 18.f, std::max(120.f, width - 48.f), lyricsOnlyHeight - 36.f};
        }
        const float left = std::round(width * 0.50f) + 16.f;
        return {left, 18.f, width - 18.f - left, expandedHeight - 36.f};
    }

    Control hit(float xpos, float ypos, float lyricsHoverMix = 1.f) const {
        if (hasModeBar && modeSwitchBox(cardWidth).contains(xpos, ypos)) return Control::musicModeSwitch;
        if (hasSessionTarget && sessionHitBox(cardWidth, mode).contains(xpos, ypos)) return Control::sessionSwitch;
        if (hasRail && std::abs(ypos - railY) < 14.f && xpos >= railLeft - 4.f && xpos < railLeft + railWidth + 4.f) return Control::seek;
        if (mode == MusicCardMode::LyricsOnly && lyricsHoverMix < 1.f) {
            // 悬停时只有播控行从中心放大，右上角切换钮保持原位。
            const auto overlay = lyricsControlFit(cardWidth, lyricsHoverMix);
            xpos = overlay.localX(xpos);
            ypos = overlay.localY(ypos);
        }
        if (hasButtons) {
            for (size_t i = 0; i < buttonCount && i < buttons.size(); ++i) {
                const auto& button = buttons[i];
                if (std::abs(xpos - button.center) < button.size / 2.f && std::abs(ypos - row) < button.size / 2.f) return button.control;
            }
        }
        return Control::surface;
    }
};

struct Spring {
    double position, velocity = 0;
    double target = position, age = 0, origin = position;
    std::optional<std::array<double,4>> trajectory{};
    bool step(double destination, double seconds, bool opening,const Motion& motion) {
        if (target != destination || trajectory!=motion.curve) {
            origin = position;
            trajectory = motion.curve;
            target = destination;
            age = 0;
        }
        if (position == target && velocity == 0) return false;
        age += seconds;
        if (trajectory) {
            auto duration = (opening ? motion.duration : motion.collapse)/1000;
            if (age>=duration) { position = target; velocity = 0; return false; }
            auto [firstX,firstY,secondX,secondY] = *trajectory;
            auto cubic = [](double first,double second,double time) {
                double back = 1-time;
                return time*(3*back*back*first+time*(3*back*second+time));
            };
            double low = 0, high = 1;
            for (int index=0; index<28; ++index) {
                auto mid = (low+high)/2;
                if (cubic(firstX,secondX,mid)<age/duration) low = mid;
                else high = mid;
            }
            auto next = std::lerp(origin,target,cubic(firstY,secondY,(low+high)/2));
            velocity = seconds>0 ? (next-position)/seconds : 0;
            position = next;
            return true;
        }
        const double frequency = std::sqrt(motion.stiffness/motion.mass)*360.0/(opening ? motion.duration : motion.collapse);
        const double ratio = std::max(1.,motion.damping/(2*std::sqrt(motion.stiffness*motion.mass)));
        const double factor = ratio+std::sqrt(ratio*ratio-1);
        if (age >= 12.0*factor/frequency) {
            position = target;
            velocity = 0;
            return false;
        }
        double offset = position-target;
        if (factor>1.00001) {
            double slow = frequency/factor, fast = frequency*factor;
            double first = (velocity+fast*offset)/(fast-slow);
            double second = (offset-first)*std::exp(-fast*seconds);
            first *= std::exp(-slow*seconds);
            position = target+first+second;
            velocity = -slow*first-fast*second;
            return true;
        }
        double linear = velocity+frequency*offset;
        double decay = std::exp(-frequency*seconds);
        position = target+(offset+linear*seconds)*decay;
        velocity = (velocity-frequency*linear*seconds)*decay;
        return true;
    }
};
}
