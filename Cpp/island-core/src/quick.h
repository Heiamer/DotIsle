#pragma once
#include "host.h"
#include <array>
#include <memory>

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
    struct Impl;
    std::unique_ptr<Impl> impl;

public:
    explicit QuickDialog(Settings& owner);
    QuickDialog(const QuickDialog&) = delete;
    QuickDialog& operator=(const QuickDialog&) = delete;
    ~QuickDialog();

    HWND open(bool show = true, bool darkTheme = true, bool animationEnabled = true, bool reduceMotionEnabled = false,
              bool persistentReducedMotion = false);
    void close(bool restoreFocus = true);
    void receive();
    bool translate(MSG& message) noexcept;

    // Programmatic inspection and control helpers used by automated tests.
    void setInputTextForTest(std::wstring_view text);
    void submitForTest();
    std::wstring statusTextForTest() const;
    std::wstring buttonTextForTest() const;
    bool isOpen() const noexcept;
};
} // namespace island
