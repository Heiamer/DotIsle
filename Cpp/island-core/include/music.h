#pragma once
#include "activity.h"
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
    std::wstring key, source, title, artist, line, translation, nextLine;
    unsigned wordStart = 0, wordEnd = 0;
    double wordFraction = 0, wordDuration = 0;
    std::shared_ptr<const Artwork> artwork;
    double position = 0, duration = 0, coverVersion = 0, rate = 1;
    bool playing = false, canSeek = false, ready = false, failed = false;
    bool operator==(const Playback&) const = default;
};

enum class Control { none, surface, like, previous, play, next, audio, seek, primary, auxiliary, cycle, translation, settings };
inline constexpr std::pair<unsigned,Control> panelButtons[]{
    {35,Control::previous},{36,Control::play},{37,Control::next},{38,Control::translation},{39,Control::settings},{41,Control::like},{48,Control::audio}};

inline Control panelHit(const PanelGeometry& panel,float xpos,float ypos) {
    for (auto [id,control] : panelButtons) if (panel.boxes[id].contains(xpos,ypos)) return control;
    if (panel.boxes[6].contains(xpos,ypos)) return Control::seek;
    return Control::surface;
}

struct ActivityLayout {
    static constexpr float row = 127, primary = 283, auxiliary = 121, width = 146;
    static Control hit(float xpos,float ypos,bool interactive) {
        if (interactive && std::abs(ypos-row)<=21) {
            if (std::abs(xpos-primary)<=width/2) return Control::primary;
            if (std::abs(xpos-auxiliary)<=width/2) return Control::auxiliary;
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

    Control hit(float xpos, float ypos) const {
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
