#pragma once

#include "cc/json.h"
#include "cc/layout.h"
#include "cc/state.h"

#include <functional>
#include <string>
#include <string_view>

namespace dotisle::cc {

enum class KeyCode {
    Up,
    Down,
    Left,
    Right,
    Tab,
    Enter,
    Space,
    PageUp,
    PageDown,
    Escape,
};

struct ControllerCallbacks {
    std::function<void(std::string_view key, const JsonValue& value)> onSettingChanged;
    std::function<void(std::string_view command)> onActionCommand;
    std::function<void(std::string_view command, const JsonValue& payload)> onWidgetCommand;
    std::function<void(std::string_view command, const JsonValue& payload)> onExtensionCommand;
    std::function<void(std::string_view command, const JsonValue& payload)> onSystemCommand;
};

class Controller {
public:
    explicit Controller(ControlCenterState& state, ControllerCallbacks callbacks = {});

    [[nodiscard]] LayoutTree layout() const;

    bool onPointerMove(float x, float y);
    bool onPointerDown(float x, float y);
    bool onPointerUp(float x, float y);
    bool onWheel(float deltaY);
    bool onKeyDown(KeyCode key);
    bool onHotkeyCaptured(std::string_view rawCombo);

    void setViewport(float width, float height);

private:
    ControlCenterState& state_;
    ControllerCallbacks callbacks_;

    [[nodiscard]] const LayoutItem* hitTest(const LayoutTree& tree, float x, float y) const;
    bool updateSliderFromX(const LayoutItem& slider, float x);
    bool activateItem(const LayoutItem& item, float clickX);
    void emitSetting(std::string_view key, const JsonValue& value);
    void emitAction(std::string_view command);
    void emitWidgetCommand(std::string_view command, const JsonValue& payload);
    void emitExtensionCommand(std::string_view command, const JsonValue& payload);
    void emitSystemCommand(std::string_view command, const JsonValue& payload);
    void clampScroll(const LayoutTree& tree);
};

} // namespace dotisle::cc
