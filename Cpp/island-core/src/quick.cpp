#include "quick.h"
#include "store.h"

namespace island {
Shortcut Shortcut::parse(View text) {
    Shortcut result;
    if (text.empty()) return result;
    constexpr auto invalid = L"请输入修饰键加字母、数字或 F1–F24，例如 Ctrl+Alt+R";
    require(text.size()<=64,invalid);
    Text letter;
    for (;;) {
        auto separator = text.find(L'+');
        auto part = clean(Text(text.substr(0,separator)),64);
        require(!part.empty(),invalid);
        for (auto& unit : part) if (unit>=L'a' && unit<=L'z') unit -= 32;
        if (part==L"CTRL" || part==L"CONTROL") result.modifiers |= MOD_CONTROL;
        else if (part==L"ALT") result.modifiers |= MOD_ALT;
        else if (part==L"SHIFT") result.modifiers |= MOD_SHIFT;
        else if (part==L"WIN" || part==L"WINDOWS" || part==L"SUPER" || part==L"META") result.modifiers |= MOD_WIN;
        else {
            require(!result.key,invalid);
            if (part.size()==1 && ((part[0]>=L'A' && part[0]<=L'Z') || (part[0]>=L'0' && part[0]<=L'9'))) {
                result.key = part.front();
                letter = part;
            } else {
                require(part.starts_with(L'F') && part.find_first_not_of(L"0123456789",1)==Text::npos,invalid);
                auto number = std::wcstoul(part.c_str()+1,nullptr,10);
                require(number>=1 && number<=24,invalid);
                result.key = VK_F1+number-1;
                letter = L"F"+std::to_wstring(number);
            }
        }
        if (separator==View::npos) break;
        text.remove_prefix(separator+1);
    }
    require(result.modifiers && result.key,invalid);
    if (result.modifiers&MOD_CONTROL) result.label+=L"Ctrl+";
    if (result.modifiers&MOD_ALT) result.label+=L"Alt+";
    if (result.modifiers&MOD_SHIFT) result.label+=L"Shift+";
    if (result.modifiers&MOD_WIN) result.label+=L"Win+";
    result.label+=letter;
    return result;
}

QuickBinding::~QuickBinding() {
    if (registered) UnregisterHotKey(nullptr,registered);
}

void QuickBinding::change(Shortcut next) {
    if (shortcut.label==next.label) return;
    int id = next.key ? (registered==80 ? 81 : 80) : 0;
    if (id) require(RegisterHotKey(nullptr,id,next.modifiers|MOD_NOREPEAT,next.key)!=FALSE,L"全局快捷键已占用或不可用");
    if (registered) UnregisterHotKey(nullptr,registered);
    registered = id;
    shortcut = std::move(next);
}

bool QuickBinding::pressed() {
    MSG message{};
    bool hit = false;
    while (PeekMessageW(&message,HWND(-1),WM_HOTKEY,WM_HOTKEY,PM_REMOVE)) {
        if (registered && message.wParam==static_cast<WPARAM>(registered) && HIWORD(message.lParam)==shortcut.key &&
            (static_cast<UINT>(LOWORD(message.lParam))&~static_cast<UINT>(MOD_NOREPEAT))==shortcut.modifiers) hit = true;
    }
    return hit;
}

HWND QuickDialog::open(bool show) {
    if (!popup.hwnd()) {
        modern_ui::InputPopupConfig cfg;
        cfg.windowTitle = L"点屿 · 一句话提醒";
        cfg.promptText = L"例如：20分钟后喝水，或明天9:00交稿";
        cfg.cancelLabel = L"取消";
        cfg.primaryLabel = state.primaryButtonLabel();
        cfg.editControlId = 111;
        cfg.statusControlId = 112;
        cfg.maxLength = 512;
        cfg.widthDip = 440.f;
        cfg.heightDip = 204.f;
        cfg.useCursorAnchor = false;
        cfg.topmost = true;
        cfg.onSubmit = [this] {
            try {
                submit();
            } catch (...) {
                state.onSendFailed(L"提醒提交失败");
                popup.setBusy(false);
                popup.setStatusText(state.statusMessage);
            }
        };
        cfg.onTextChanged = [this] {
            state.onTextChanged();
            popup.setStatusText(L"");
            popup.setPrimaryLabel(state.primaryButtonLabel());
        };
        cfg.onDestroyed = [this] {
            state.reset();
        };
        popup.create(std::move(cfg), show);
    } else if (show) {
        popup.show();
    }
    return popup.hwnd();
}

void QuickDialog::close() {
    popup.close();
}

void QuickDialog::submit() {
    if (!popup.hwnd() || !state.canSubmit()) return;
    const std::wstring input = popup.text();
    const std::wstring cmd = state.commandName();
    const std::wstring payload = state.token.empty() ? input : state.token;
    const unsigned reqId = state.beginSubmit();
    if (!settings.send(cmd, payload, reqId)) {
        state.onSendFailed(L"当前忙，请稍后重试");
        popup.setBusy(false);
        popup.setStatusText(state.statusMessage);
        return;
    }
    popup.setBusy(true);
}

void QuickDialog::receive() {
    auto reply = settings.quickReply.exchange(nullptr);
    if (!reply || !popup.hwnd()) return;
    if (reply->request != state.requestId) return;
    if (state.onReply(reply->request, reply->saved, reply->token, reply->message)) {
        close();
        return;
    }
    popup.setStatusText(state.statusMessage);
    popup.setPrimaryLabel(state.primaryButtonLabel());
    popup.setBusy(false);
    popup.focusPrimaryOrInput(state.token.empty());
}
}
