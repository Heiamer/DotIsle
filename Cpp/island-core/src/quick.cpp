#include "quick.h"
#include "store.h"

namespace island {
Shortcut Shortcut::parse(View text) {
    Shortcut result;
    if (text.empty()) return result;
    constexpr auto invalid = L"请输入修饰键加字母、数字或 F1–F24，例如 Ctrl+Alt+R";
    require(text.size() <= 64, invalid);
    Text letter;
    for (;;) {
        auto separator = text.find(L'+');
        auto part = clean(Text(text.substr(0, separator)), 64);
        require(!part.empty(), invalid);
        for (auto& unit : part)
            if (unit >= L'a' && unit <= L'z') unit -= 32;
        if (part == L"CTRL" || part == L"CONTROL")
            result.modifiers |= MOD_CONTROL;
        else if (part == L"ALT")
            result.modifiers |= MOD_ALT;
        else if (part == L"SHIFT")
            result.modifiers |= MOD_SHIFT;
        else if (part == L"WIN" || part == L"WINDOWS" || part == L"SUPER" || part == L"META")
            result.modifiers |= MOD_WIN;
        else {
            require(!result.key, invalid);
            if (part.size() == 1 && ((part[0] >= L'A' && part[0] <= L'Z') || (part[0] >= L'0' && part[0] <= L'9'))) {
                result.key = part.front();
                letter = part;
            } else {
                require(part.starts_with(L'F') && part.find_first_not_of(L"0123456789", 1) == Text::npos, invalid);
                auto number = std::wcstoul(part.c_str() + 1, nullptr, 10);
                require(number >= 1 && number <= 24, invalid);
                result.key = VK_F1 + number - 1;
                letter = L"F" + std::to_wstring(number);
            }
        }
        if (separator == View::npos) break;
        text.remove_prefix(separator + 1);
    }
    require(result.modifiers && result.key, invalid);
    if (result.modifiers & MOD_CONTROL) result.label += L"Ctrl+";
    if (result.modifiers & MOD_ALT) result.label += L"Alt+";
    if (result.modifiers & MOD_SHIFT) result.label += L"Shift+";
    if (result.modifiers & MOD_WIN) result.label += L"Win+";
    result.label += letter;
    return result;
}

QuickBinding::~QuickBinding() {
    for (auto& entry : slots) {
        if (entry.registered) {
            UnregisterHotKey(nullptr, entry.registered);
            entry.registered = 0;
        }
    }
}

void QuickBinding::change(HotkeySlot slot, Shortcut next) {
    auto index = static_cast<size_t>(slot);
    if (index >= slots.size()) return;
    auto& entry = slots[index];
    if (entry.shortcut.label == next.label) return;
    if (next.key) {
        for (size_t i = 0; i < slots.size(); ++i) {
            if (i != index && slots[i].registered && slots[i].shortcut.label == next.label) {
                throw L"该快捷键已被其他功能占用，请更换组合";
            }
        }
    }
    int base = 80 + static_cast<int>(index) * 2;
    int nextId = next.key ? (entry.registered == base ? base + 1 : base) : 0;
    if (nextId)
        require(RegisterHotKey(nullptr, nextId, next.modifiers | MOD_NOREPEAT, next.key) != FALSE,
                L"全局快捷键已占用或不可用");
    if (entry.registered) UnregisterHotKey(nullptr, entry.registered);
    entry.registered = nextId;
    entry.shortcut = std::move(next);
}

unsigned QuickBinding::poll() {
    MSG message{};
    unsigned hits = 0;
    while (PeekMessageW(&message, HWND(-1), WM_HOTKEY, WM_HOTKEY, PM_REMOVE)) {
        UINT mods = static_cast<UINT>(LOWORD(message.lParam)) & ~static_cast<UINT>(MOD_NOREPEAT);
        UINT vk = static_cast<UINT>(HIWORD(message.lParam));
        for (size_t i = 0; i < slots.size(); ++i) {
            const auto& entry = slots[i];
            if (entry.registered && message.wParam == static_cast<WPARAM>(entry.registered) &&
                vk == entry.shortcut.key && mods == entry.shortcut.modifiers) {
                hits |= (1u << static_cast<unsigned>(i));
            }
        }
    }
    return hits;
}

bool QuickBinding::pressed() {
    return (poll() & bit(HotkeySlot::quickReminder)) != 0;
}

bool QuickBinding::active(HotkeySlot slot) const {
    auto index = static_cast<size_t>(slot);
    return index < slots.size() && slots[index].registered != 0;
}

int QuickBinding::id(HotkeySlot slot) const {
    auto index = static_cast<size_t>(slot);
    return index < slots.size() ? slots[index].registered : 0;
}

HWND QuickDialog::open(bool show) {
    if (!dialog) {
        HMODULE module{};
        if (!GetModuleHandleExW(GET_MODULE_HANDLE_EX_FLAG_FROM_ADDRESS | GET_MODULE_HANDLE_EX_FLAG_UNCHANGED_REFCOUNT,
                                reinterpret_cast<LPCWSTR>(&procedure), &module))
            return nullptr;
        dialog = CreateDialogParamW(module, MAKEINTRESOURCEW(110), nullptr, procedure, reinterpret_cast<LPARAM>(this));
    }
    if (dialog && show) {
        ShowWindow(dialog, SW_SHOWNORMAL);
        SetForegroundWindow(dialog);
        SetFocus(GetDlgItem(dialog, 111));
    }
    return dialog;
}

void QuickDialog::close() {
    if (dialog) DestroyWindow(dialog);
}

void QuickDialog::submit() {
    if (!IsWindowEnabled(GetDlgItem(dialog, IDOK))) return;
    wchar_t input[513]{};
    GetDlgItemTextW(dialog, 111, input, ARRAYSIZE(input));
    if (!settings.send(token.empty() ? L"quickParse" : L"quickSave", token.empty() ? input : token, ++request)) {
        SetDlgItemTextW(dialog, 112, L"当前忙，请稍后重试");
        return;
    }
    EnableWindow(GetDlgItem(dialog, IDOK), FALSE);
    EnableWindow(GetDlgItem(dialog, 111), FALSE);
}

void QuickDialog::receive() {
    auto reply = settings.quickReply.exchange(nullptr);
    if (!reply || !dialog || reply->request != request) return;
    if (reply->saved) {
        close();
        return;
    }
    token = reply->token;
    SetDlgItemTextW(dialog, 112, reply->message.c_str());
    SetDlgItemTextW(dialog, IDOK, token.empty() ? L"解析时间" : L"确认创建");
    EnableWindow(GetDlgItem(dialog, 111), TRUE);
    EnableWindow(GetDlgItem(dialog, IDOK), TRUE);
    if (IsWindowVisible(dialog)) SetFocus(GetDlgItem(dialog, token.empty() ? 111 : IDOK));
}

INT_PTR CALLBACK QuickDialog::procedure(HWND hwnd, UINT message, WPARAM key, LPARAM param) {
    if (message == WM_INITDIALOG) {
        SetWindowLongPtrW(hwnd, DWLP_USER, param);
        SendDlgItemMessageW(hwnd, 111, EM_SETLIMITTEXT, 512, 0);
        return TRUE;
    }
    auto self = reinterpret_cast<QuickDialog*>(GetWindowLongPtrW(hwnd, DWLP_USER));
    if (!self) return FALSE;
    if (message == WM_NCDESTROY) {
        self->dialog = nullptr;
        self->token.clear();
        ++self->request;
    } else if (message == WM_CLOSE || (message == WM_COMMAND && LOWORD(key) == IDCANCEL)) {
        self->close();
        return TRUE;
    } else if (message == WM_COMMAND && LOWORD(key) == 111 && HIWORD(key) == EN_CHANGE) {
        self->token.clear();
        SetDlgItemTextW(hwnd, 112, L"");
        SetDlgItemTextW(hwnd, IDOK, L"解析时间");
    } else if (message == WM_COMMAND && LOWORD(key) == IDOK) {
        try {
            self->submit();
        } catch (...) {
            SetDlgItemTextW(hwnd, 112, L"提醒提交失败");
        }
        return TRUE;
    }
    return FALSE;
}
} // namespace island
