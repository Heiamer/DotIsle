#pragma once

#include <string>
#include <utility>

namespace island {

// 进度拖动绑定按下时的曲目与来源，迟到的松开不能写入新会话。
struct WorkbenchSeekSession {
    std::wstring key, source;
    void begin(std::wstring trackKey, std::wstring trackSource) { key = std::move(trackKey); source = std::move(trackSource); }
    bool matches(const std::wstring& trackKey, const std::wstring& trackSource) const noexcept {
        return !key.empty() && key == trackKey && source == trackSource;
    }
    void clear() { key.clear(); source.clear(); }
};

// 草稿和请求代次独立于活动卡；关闭面板保留草稿，关闭常驻释放整段会话。
struct WorkbenchInputSession {
    std::wstring draft, token, message;
    unsigned request = 0;
    bool pending = false;

    bool allowTodos(bool enabled) {
        if (enabled) return true;
        token.clear();
        message = L"待办已关闭";
        return false;
    }

    void change(std::wstring text) {
        if (draft == text) return;
        draft = std::move(text);
        token.clear();
        message.clear();
        ++request;
        pending = false;
    }
    unsigned begin() noexcept { pending = true; return ++request; }
    bool receive(unsigned number, std::wstring previewToken, std::wstring text, bool saved) {
        if (!pending || number != request) return false;
        pending = false;
        token = std::move(previewToken);
        message = std::move(text);
        if (saved) { draft.clear(); token.clear(); }
        return true;
    }
    void clear() {
        draft.clear(); token.clear(); message.clear(); pending = false; ++request;
    }
};

} // namespace island
