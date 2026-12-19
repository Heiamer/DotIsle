#pragma once

#include <cstddef>
#include <cstdint>
#include <string>
#include <string_view>
#include <vector>

namespace dotisle::cc {

enum class PageId;

// Stateful UTF-16 code unit decoder for Win32 WM_CHAR messages.
// Properly pairs high surrogates (0xD800..0xDBFF) with low surrogates (0xDC00..0xDFFF)
// and emits valid UTF-8 bytes without truncating CJK Extension B or emoji characters.
class Utf16SurrogateDecoder {
public:
    // Feeds a single UTF-16 code unit (from WM_CHAR wParam).
    // Returns the decoded UTF-8 string, or empty if waiting for a trailing low surrogate
    // or if an unpaired/control code unit was ignored.
    [[nodiscard]] std::string feedCodeUnit(std::uint16_t codeUnit);

    void reset() noexcept { pendingHigh_ = 0; }
    [[nodiscard]] bool hasPendingHighSurrogate() const noexcept { return pendingHigh_ != 0; }

private:
    std::uint16_t pendingHigh_ = 0;
};

// Appends a single Unicode code point as UTF-8 bytes (ignores invalid surrogate code points).
void appendCodePointUtf8(std::string& out, std::uint32_t cp);

// UTF-8 codepoint boundary navigation helpers.
[[nodiscard]] std::size_t utf8PrevCharStart(std::string_view text, std::size_t bytePos) noexcept;
[[nodiscard]] std::size_t utf8NextCharEnd(std::string_view text, std::size_t bytePos) noexcept;
[[nodiscard]] std::size_t utf8CodePointCount(std::string_view text) noexcept;

// Single-line UTF-8 text input buffer with codepoint-aligned caret and select-all state.
struct TextInputState {
    std::string value;
    std::size_t cursorByte = 0;
    bool selectAll = false;
    std::size_t maxBytes = 256;

    void clampCursor() noexcept;
    bool setText(std::string_view utf8);
    bool insertUtf8(std::string_view utf8);
    bool backspace();
    bool deleteForward();
    bool moveLeft();
    bool moveRight();
    bool moveHome();
    bool moveEnd();
    bool selectAllText();
    bool clear();

    // Returns masked bullet string ("••••") matching the exact UTF-8 codepoint count.
    [[nodiscard]] std::string maskedDisplay() const;
};

struct SettingsSearchResult {
    std::string id;
    PageId page;
    std::string title;
    std::string subtitle;
    std::string pageLabel;
    std::string targetCardId;
};

// Searches the Control Center settings catalog across all 9 pages by Chinese or English
// titles, descriptions, and keywords (case-insensitive substring match).
[[nodiscard]] std::vector<SettingsSearchResult> searchSettingsCatalog(std::string_view query, std::string_view locale,
                                                                      std::size_t maxResults = 8);

} // namespace dotisle::cc
