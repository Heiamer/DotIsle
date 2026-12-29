#pragma once
#include "host.h"
#include "modern_input_popup.h"

namespace island {
struct Shortcut {
    UINT modifiers{}, key{};
    std::wstring label;
    static Shortcut parse(std::wstring_view text);
};

class QuickBinding {
    int registered = 0;
    Shortcut shortcut;
public:
    QuickBinding() = default;
    QuickBinding(const QuickBinding&) = delete;
    QuickBinding& operator=(const QuickBinding&) = delete;
    ~QuickBinding();
    void change(Shortcut next);
    bool pressed();
    bool active() const { return registered!=0; }
};

class QuickDialog {
    Settings& settings;
    modern_ui::ModernInputPopup popup;
    modern_ui::QuickReminderState state;
    void submit();
public:
    explicit QuickDialog(Settings& owner) : settings(owner) {}
    ~QuickDialog() { close(); }
    HWND open(bool show = true);
    void close();
    void receive();
    bool translate(MSG& message) { return popup.translateMessage(message); }
};
}
