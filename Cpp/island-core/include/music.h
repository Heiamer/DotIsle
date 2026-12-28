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
    repeatMode, shuffle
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
    static constexpr float quotaWidth = 480.f, quotaHeight = 248.f;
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
            auto btns = quotaButtons(w, h);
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

struct MusicLayout {
    static constexpr float expandedWidth = 560.f, expandedHeight = 192.f;
    static constexpr float compactRow = 128.f, compactRailLeft = 63.f, compactRailY = 84.f;
    bool dualPane = false;
    float cardWidth = 404.f;
    float splitX = 272.f;
    float row = compactRow;
    float railLeft = compactRailLeft;
    float railY = compactRailY;
    float railWidth = 278.f;
    std::array<Button,5> buttons;

    MusicLayout(float width, float scale) : cardWidth(width) {
        auto snap = [scale](float value) { return std::nearbyint(value*scale)/scale; };
        if (width >= 480.f) {
            dualPane = true;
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

    // 宽卡点封面：单会话唤起播放器，多会话切换播放源
    static Box sessionBox(float width) {
        if (width >= 480.f) return coverBox;
        return {width - 122.f, 20.f, 70.f, 20.f};
    }

    /// 满足 WCAG 2.2 最小 24x24 DIP 命中热区的会话切换盒（不改变视觉绘制矩形）
    static Box sessionHitBox(float width) {
        Box b = sessionBox(width);
        if (b.height < 24.f) {
            const float cy = b.top + b.height * 0.5f;
            b.height = 24.f;
            b.top = cy - 12.f;
        }
        return b;
    }

    static Box settingsBox(float width) {
        return {width - 46.f, 20.f, 28.f, 28.f};
    }

    // 歌词区内嵌容器，与外框和左侧控制栏严格保持 16/18dp 对称留白
    static Box lyricBox(float width) {
        const float left = std::round(width * 0.50f) + 16.f;
        return {left, 18.f, width - 18.f - left, expandedHeight - 36.f};
    }

    Control hit(float xpos, float ypos) const {
        if (dualPane && settingsBox(cardWidth).contains(xpos, ypos)) return Control::settings;
        if (sessionHitBox(cardWidth).contains(xpos, ypos)) return Control::sessionSwitch;
        if (std::abs(ypos - railY) < 14.f && xpos >= railLeft - 4.f && xpos < railLeft + railWidth + 4.f) return Control::seek;
        for (const auto& button : buttons) {
            if (std::abs(xpos - button.center) < button.size / 2.f && std::abs(ypos - row) < button.size / 2.f) return button.control;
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
