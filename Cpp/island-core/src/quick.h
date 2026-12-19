#pragma once
#include "host.h"
#include <array>

namespace island {
struct Shortcut {
    UINT modifiers{}, key{};
    std::wstring label;
    static Shortcut parse(std::wstring_view text);
};

enum class HotkeySlot : size_t {
    quickReminder = 0,
    islandExpand = 1,
    islandToggleVisible = 2,
    islandCycle = 3,
    clipboard = 4,
    count = 5,
};

class QuickBinding {
    struct Entry {
        int registered = 0;
        Shortcut shortcut;
    };
    std::array<Entry, static_cast<size_t>(HotkeySlot::count)> slots{};

public:
    static constexpr unsigned bit(HotkeySlot slot) { return 1u << static_cast<unsigned>(slot); }
    QuickBinding() = default;
    QuickBinding(const QuickBinding&) = delete;
    QuickBinding& operator=(const QuickBinding&) = delete;
    ~QuickBinding();
    void change(HotkeySlot slot, Shortcut next);
    void change(Shortcut next) { change(HotkeySlot::quickReminder, std::move(next)); }
    unsigned poll();
    bool pressed();
    bool active(HotkeySlot slot = HotkeySlot::quickReminder) const;
    int id(HotkeySlot slot = HotkeySlot::quickReminder) const;
};

class QuickDialog {
    Settings& settings;
    HWND dialog{};
    std::wstring token;
    unsigned request = 0;
    static INT_PTR CALLBACK procedure(HWND hwnd, UINT message, WPARAM key, LPARAM param);
    void submit();

public:
    explicit QuickDialog(Settings& owner) : settings(owner) {}
    ~QuickDialog() { close(); }
    HWND open(bool show = true);
    void close();
    void receive();
    bool translate(MSG& message) { return dialog && IsDialogMessageW(dialog, &message); }
};
} // namespace island
