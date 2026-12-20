#pragma once

#include <algorithm>
#include <cstddef>
#include <cstdint>
#include <string>
#include <string_view>

namespace island {

inline constexpr bool isHighSurrogate(wchar_t ch) noexcept {
    const uint32_t u = static_cast<uint32_t>(ch);
    return u >= 0xD800u && u <= 0xDBFFu;
}

inline constexpr bool isLowSurrogate(wchar_t ch) noexcept {
    const uint32_t u = static_cast<uint32_t>(ch);
    return u >= 0xDC00u && u <= 0xDFFFu;
}

inline void clampWithoutSplittingSurrogate(std::wstring& text, size_t maxUnits) {
    if (text.size() <= maxUnits) return;
    size_t cut = maxUnits;
    if (cut > 0 && cut < text.size() && isHighSurrogate(text[cut - 1]) && isLowSurrogate(text[cut])) {
        --cut;
    }
    text.resize(cut);
}

inline std::wstring sanitizeSingleLineText(std::wstring_view raw) {
    std::wstring out;
    out.reserve(raw.size());
    for (wchar_t ch : raw) {
        if (ch == L'\r' || ch == L'\n' || ch == L'\0') continue;
        out.push_back(ch);
    }
    return out;
}

// Pure C++ UTF-16-safe single-line text input state shared by Clipboard Search and Quick Reminder.
// Free of Win32 HWND dependencies so all editing, surrogate-pair, and IME transitions are unit-testable.
struct SingleLineInputState {
    std::wstring inputText;
    std::wstring compositionText;
    size_t caret = 0;
    bool selectAll = false;
    size_t maxUnits = 512u;

    void reset() {
        inputText.clear();
        compositionText.clear();
        caret = 0;
        selectAll = false;
    }

    bool hasComposition() const noexcept { return !compositionText.empty(); }

    void clearComposition() { compositionText.clear(); }

    void setComposition(std::wstring_view comp) { compositionText = sanitizeSingleLineText(comp); }

    size_t prevBoundary(size_t pos) const noexcept {
        pos = std::min(pos, inputText.size());
        if (pos == 0) return 0;
        if (pos >= 2 && isLowSurrogate(inputText[pos - 1]) && isHighSurrogate(inputText[pos - 2])) {
            return pos - 2;
        }
        return pos - 1;
    }

    size_t nextBoundary(size_t pos) const noexcept {
        pos = std::min(pos, inputText.size());
        if (pos >= inputText.size()) return inputText.size();
        if (pos + 1 < inputText.size() && isHighSurrogate(inputText[pos]) && isLowSurrogate(inputText[pos + 1])) {
            return pos + 2;
        }
        return pos + 1;
    }

    bool setInputText(std::wstring_view text) {
        std::wstring cleaned = sanitizeSingleLineText(text);
        clampWithoutSplittingSurrogate(cleaned, maxUnits);
        const bool changed = (cleaned != inputText) || !compositionText.empty() || selectAll || caret != cleaned.size();
        inputText = std::move(cleaned);
        caret = inputText.size();
        selectAll = false;
        compositionText.clear();
        return changed;
    }

    bool deleteSelection() {
        if (!selectAll) return false;
        inputText.clear();
        caret = 0;
        selectAll = false;
        return true;
    }

    bool selectAllText() noexcept {
        if (inputText.empty()) {
            selectAll = false;
            caret = 0;
            return false;
        }
        const bool changed = !selectAll || caret != inputText.size();
        selectAll = true;
        caret = inputText.size();
        return changed;
    }

    bool insertText(std::wstring_view text) {
        if (text.empty()) return false;
        std::wstring cleaned = sanitizeSingleLineText(text);
        if (cleaned.empty()) return false;
        const bool hadSelection = deleteSelection();
        const size_t room = (inputText.size() < maxUnits) ? (maxUnits - inputText.size()) : 0u;
        clampWithoutSplittingSurrogate(cleaned, room);
        if (cleaned.empty()) return hadSelection;
        caret = std::min(caret, inputText.size());
        inputText.insert(caret, cleaned);
        caret += cleaned.size();
        return true;
    }

    bool commitComposition(std::wstring_view committed) {
        const bool hadComp = !compositionText.empty();
        compositionText.clear();
        if (!committed.empty()) {
            return insertText(committed) || hadComp;
        }
        return hadComp;
    }

    bool backspace() {
        if (deleteSelection()) return true;
        caret = std::min(caret, inputText.size());
        if (caret == 0) return false;
        const size_t prev = prevBoundary(caret);
        inputText.erase(prev, caret - prev);
        caret = prev;
        return true;
    }

    bool deleteForward() {
        if (deleteSelection()) return true;
        caret = std::min(caret, inputText.size());
        if (caret >= inputText.size()) return false;
        const size_t next = nextBoundary(caret);
        inputText.erase(caret, next - caret);
        return true;
    }

    bool deleteWordBackward() {
        if (deleteSelection()) return true;
        caret = std::min(caret, inputText.size());
        if (caret == 0) return false;

        auto isSpace = [](wchar_t ch) noexcept {
            const uint32_t u = static_cast<uint32_t>(ch);
            return u == 0x20u || u == 0x09u || u == 0x3000u;
        };
        auto isWord = [](wchar_t ch) noexcept {
            const uint32_t u = static_cast<uint32_t>(ch);
            if ((u >= L'0' && u <= L'9') || (u >= L'A' && u <= L'Z') || (u >= L'a' && u <= L'z') || u == L'_') {
                return true;
            }
            if (isHighSurrogate(ch) || isLowSurrogate(ch)) return true;
            if (u >= 0x80u) {
                if ((u >= 0x3000u && u <= 0x303Fu) || (u >= 0xFF01u && u <= 0xFF0Fu) ||
                    (u >= 0xFF1Au && u <= 0xFF20u) || (u >= 0xFF3Bu && u <= 0xFF40u) ||
                    (u >= 0xFF5Bu && u <= 0xFF65u)) {
                    return false;
                }
                return true;
            }
            return false;
        };

        size_t pos = caret;
        while (pos > 0) {
            const size_t prev = prevBoundary(pos);
            if (!isSpace(inputText[prev])) break;
            pos = prev;
        }
        if (pos > 0) {
            const size_t firstPrev = prevBoundary(pos);
            const bool wordRun = isWord(inputText[firstPrev]);
            pos = firstPrev;
            while (pos > 0) {
                const size_t prev = prevBoundary(pos);
                const wchar_t ch = inputText[prev];
                if (isSpace(ch)) break;
                if (isWord(ch) != wordRun) break;
                pos = prev;
            }
        }
        inputText.erase(pos, caret - pos);
        caret = pos;
        return true;
    }

    bool moveCaretLeft() noexcept {
        const bool hadSelection = selectAll;
        selectAll = false;
        const size_t clamped = std::min(caret, inputText.size());
        const size_t prev = prevBoundary(clamped);
        const bool moved = (prev != caret);
        caret = prev;
        return hadSelection || moved;
    }

    bool moveCaretRight() noexcept {
        const bool hadSelection = selectAll;
        selectAll = false;
        const size_t clamped = std::min(caret, inputText.size());
        const size_t next = nextBoundary(clamped);
        const bool moved = (next != caret);
        caret = next;
        return hadSelection || moved;
    }

    bool moveCaretHome() noexcept {
        const bool changed = selectAll || caret != 0;
        selectAll = false;
        caret = 0;
        return changed;
    }

    bool moveCaretEnd() noexcept {
        const bool changed = selectAll || caret != inputText.size();
        selectAll = false;
        caret = inputText.size();
        return changed;
    }

    std::wstring displayInputText() const {
        if (compositionText.empty()) return inputText;
        const size_t pos = std::min(caret, inputText.size());
        std::wstring out;
        out.reserve(inputText.size() + compositionText.size());
        out.append(inputText, 0, pos);
        out.append(compositionText);
        out.append(inputText, pos, std::wstring::npos);
        return out;
    }

    size_t compositionStart() const noexcept { return std::min(caret, inputText.size()); }

    size_t visualCaret() const noexcept { return std::min(caret, inputText.size()) + compositionText.size(); }
};

enum class ClipboardSearchKeyAction {
    Ignore,
    StayOpen,
    ExitSearch,
    ActivateSelected,
    MoveSelectionUp,
    MoveSelectionDown,
    SelectAll,
    Copy,
    Cut,
    Paste,
    Backspace,
    DeleteWordBackward,
    DeleteForward,
    MoveCaretLeft,
    MoveCaretRight,
    MoveCaretHome,
    MoveCaretEnd,
};

inline ClipboardSearchKeyAction resolveClipboardSearchKeyDown(uint32_t vk, bool ctrl, bool imeActive,
                                                              size_t filteredCount) noexcept {
    constexpr uint32_t kVkBack = 0x08u;
    constexpr uint32_t kVkReturn = 0x0Du;
    constexpr uint32_t kVkEscape = 0x1Bu;
    constexpr uint32_t kVkEnd = 0x23u;
    constexpr uint32_t kVkHome = 0x24u;
    constexpr uint32_t kVkLeft = 0x25u;
    constexpr uint32_t kVkUp = 0x26u;
    constexpr uint32_t kVkRight = 0x27u;
    constexpr uint32_t kVkDown = 0x28u;
    constexpr uint32_t kVkDelete = 0x2Eu;

    if (imeActive) {
        return ClipboardSearchKeyAction::Ignore;
    }
    if (vk == kVkEscape) return ClipboardSearchKeyAction::ExitSearch;
    if (vk == kVkReturn) {
        return filteredCount > 0 ? ClipboardSearchKeyAction::ActivateSelected : ClipboardSearchKeyAction::StayOpen;
    }
    if (vk == kVkUp) return ClipboardSearchKeyAction::MoveSelectionUp;
    if (vk == kVkDown) return ClipboardSearchKeyAction::MoveSelectionDown;

    if (ctrl) {
        if (vk == 'A' || vk == 'a') return ClipboardSearchKeyAction::SelectAll;
        if (vk == 'C' || vk == 'c') return ClipboardSearchKeyAction::Copy;
        if (vk == 'X' || vk == 'x') return ClipboardSearchKeyAction::Cut;
        if (vk == 'V' || vk == 'v') return ClipboardSearchKeyAction::Paste;
        if (vk == kVkBack) return ClipboardSearchKeyAction::DeleteWordBackward;
        return ClipboardSearchKeyAction::Ignore;
    }

    if (vk == kVkBack) return ClipboardSearchKeyAction::Backspace;
    if (vk == kVkDelete) return ClipboardSearchKeyAction::DeleteForward;
    if (vk == kVkLeft) return ClipboardSearchKeyAction::MoveCaretLeft;
    if (vk == kVkRight) return ClipboardSearchKeyAction::MoveCaretRight;
    if (vk == kVkHome) return ClipboardSearchKeyAction::MoveCaretHome;
    if (vk == kVkEnd) return ClipboardSearchKeyAction::MoveCaretEnd;
    return ClipboardSearchKeyAction::Ignore;
}

} // namespace island
