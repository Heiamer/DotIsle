#pragma once
#include "host.h"

namespace island {
struct Shortcut {
    UINT modifiers{}, key{};
    std::wstring label;
    static Shortcut parse(std::wstring_view text);
};

class QuickBinding {
    int baseId = 80;
    int registered = 0;
    Shortcut shortcut;
public:
    explicit QuickBinding(int idBase = 80) : baseId(idBase) {}
    QuickBinding(const QuickBinding&) = delete;
    QuickBinding& operator=(const QuickBinding&) = delete;
    ~QuickBinding();
    void change(Shortcut next);
    bool match(const MSG& message) const;
    bool pressed();
    bool active() const { return registered!=0; }
    const std::wstring& label() const { return shortcut.label; }
};

class QuickDialog {
    Settings& settings;
    HWND dialog{};
    std::wstring token;
    unsigned request = 0;
    static INT_PTR CALLBACK procedure(HWND hwnd,UINT message,WPARAM key,LPARAM param);
    void submit();
public:
    explicit QuickDialog(Settings& owner) : settings(owner) {}
    ~QuickDialog() { close(); }
    HWND open(bool show = true);
    void close();
    void receive();
    bool translate(MSG& message) { return dialog && IsDialogMessageW(dialog,&message); }
};
}
