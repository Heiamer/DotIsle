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

struct Playback {
    std::wstring key, source, title, artist, line, translation, nextLine, backend;
    unsigned wordStart = 0, wordEnd = 0;
    double wordFraction = 0, wordDuration = 0;
    std::shared_ptr<const Artwork> artwork;
    double position = 0, duration = 0, coverVersion = 0, rate = 1;
    unsigned sessionCount = 0, sessionIndex = 0;
    bool playing = false, canSeek = false, ready = false, failed = false;
    bool gsmtcAvailable = true, fallbackActive = false;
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
    extensionFifth, extensionSixth, extensionSeventh, extensionEighth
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
    return {track.start, h-43.f, track.length, 32.f};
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
    if (card.id.starts_with(L"shelf:") || card.id.starts_with(L"clipboard:") || card.id.starts_with(L"inbox:"))
        return card.id+L"/"+card.buttons[static_cast<size_t>(index)].id;
    return {};
}

struct ActivityLayout {
    static constexpr float width = 404.f, height = 168.f;
    static float fitScale(float w, float h) {
        return surface_layout::fit(w,h,width,height);
    }

    static Control hit(const Activity& card, float w, float h, float x, float y) {
        for (unsigned index = 0; index < card.buttons.size(); ++index) {
            if (extensionButtonBox(w,h,index,static_cast<unsigned>(card.buttons.size())).contains(x,y))
                return card.buttons[index].enabled ? extensionButtonControl(index) : Control::none;
        }
        return hit(card.card,w,h,x,y,!card.primary.empty());
    }
    static Box closeBox(float w) { return {w - 40.f, 12.f, 22.f, 22.f}; }
    static Box shelfClearBox(float w) { return {w - 94.f, 12.f, 48.f, 22.f}; }
    static Box todoNewBox(float w) { return {w - 98.f, 12.f, 52.f, 22.f}; }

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
    };
    static Box todoFooterBox(float w, float h) { return {w - 98.f, h - 28.f, 80.f, 20.f}; }
    static Box todoViewport(float w, float h) { return {18.f, 40.f, std::max(80.f, w - 36.f), std::max(64.f, h - 72.f)}; }

    static std::array<std::pair<Control, Box>, 3> timerButtons(float w, float h) {
        constexpr float x0 = surface_layout::cardInset;
        float avail = w - 2 * x0;
        constexpr float gap = surface_layout::actionGap;
        float primaryW = std::max(64.f, std::round((avail - gap * 2.f) * 0.44f));
        float sideW = std::max(44.f, std::floor((avail - primaryW - gap * 2.f) * 0.5f));
        float y = std::max(96.f, h - 16.f - 34.f);
        float thirdX = x0 + primaryW + gap + sideW + gap;
        return {{
            {Control::primary, {x0, y, primaryW, 34.f}},
            {Control::auxiliary, {x0 + primaryW + gap, y, sideW, 34.f}},
            {Control::settings, {thirdX, y, w - x0 - thirdX, 34.f}}
        }};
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
                for (const auto& [ctrl, box] : timerButtons(w, h)) {
                    if (box.contains(xpos, ypos)) return ctrl;
                }
            }
            return Control::surface;
        }
        if (card == Card::todo) {
            if (todoNewBox(w).contains(xpos, ypos)) return Control::todoNew;
            if (todoFooterBox(w, h).contains(xpos, ypos)) return Control::todoManage;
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
    static constexpr float row = 128, railLeft = 63, railY = 84;
    float railWidth;
    std::array<Button,5> buttons;

    MusicLayout(float width, float scale) : railWidth(width-railLeft*2) {
        auto snap = [scale](float value) { return std::nearbyint(value*scale)/scale; };
        float like = snap(45), play = snap(width/2), audio = snap(width-45);
        buttons = {Button{Control::like,like,38}, {Control::previous,snap((like+play)/2),38},
            {Control::play,play,52}, {Control::next,snap((play+audio)/2),38}, {Control::audio,audio,38}};
    }

    static Box sessionBox(float width) { return {width - 122.f, 20.f, 70.f, 20.f}; }

    Control hit(float xpos, float ypos) const {
        if (sessionBox(railWidth + railLeft * 2.f).contains(xpos, ypos)) return Control::sessionSwitch;
        if (std::abs(ypos-railY)<14 && xpos>=railLeft-4 && xpos<railLeft+railWidth+4) return Control::seek;
        for (const auto& button : buttons) {
            if (std::abs(xpos-button.center)<button.size/2 && std::abs(ypos-row)<button.size/2) return button.control;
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
