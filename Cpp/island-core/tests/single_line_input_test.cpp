// Pure C++23 unit tests for shared UTF-16 SingleLineInputState, QuickBarState delegation,
// and Clipboard Search IME / zero-match Enter keyboard handling.
#include "quick_bar_model.h"
#include "single_line_input.h"

#include <cstdio>
#include <string>

namespace {

int gFailures = 0;

void check(bool cond, const char* expr, int line) {
    if (!cond) {
        std::fprintf(stderr, "[FAIL] line %d: %s\n", line, expr);
        ++gFailures;
    }
}

#define EXPECT(expr) check((expr), #expr, __LINE__)

std::wstring makeEmojiPair() {
    // U+1F600 GRINNING FACE as UTF-16 surrogate pair: D83D DE00
    return std::wstring{static_cast<wchar_t>(0xD83Du), static_cast<wchar_t>(0xDE00u)};
}

std::wstring makeSupplementaryCjkPair() {
    // U+20000 CJK Unified Ideograph Extension B as UTF-16 surrogate pair: D840 DC00
    return std::wstring{static_cast<wchar_t>(0xD840u), static_cast<wchar_t>(0xDC00u)};
}

void testSurrogatePairEditingAndNavigation() {
    island::SingleLineInputState st{};
    st.maxUnits = 96u;
    const std::wstring emoji = makeEmojiPair();
    const std::wstring extB = makeSupplementaryCjkPair();

    EXPECT(st.insertText(L"A" + emoji + L"B" + extB));
    EXPECT(st.inputText.size() == 6u);
    EXPECT(st.caret == 6u);

    // Move left steps over extB (2 units), then B (1), then emoji (2), then A (1)
    EXPECT(st.moveCaretLeft());
    EXPECT(st.caret == 4u);
    EXPECT(st.moveCaretLeft());
    EXPECT(st.caret == 3u);
    EXPECT(st.moveCaretLeft());
    EXPECT(st.caret == 1u);
    EXPECT(st.moveCaretLeft());
    EXPECT(st.caret == 0u);
    EXPECT(!st.moveCaretLeft());

    // Move right steps over A (1), then emoji (2)
    EXPECT(st.moveCaretRight());
    EXPECT(st.caret == 1u);
    EXPECT(st.moveCaretRight());
    EXPECT(st.caret == 3u);

    // Backspace deletes the full emoji surrogate pair without leaving an orphan surrogate
    EXPECT(st.backspace());
    EXPECT(st.inputText == L"AB" + extB);
    EXPECT(st.caret == 1u);

    // Move right over B and deleteForward removes the full extB surrogate pair
    EXPECT(st.moveCaretRight());
    EXPECT(st.caret == 2u);
    EXPECT(st.deleteForward());
    EXPECT(st.inputText == L"AB");
    EXPECT(st.caret == 2u);
}

void testMaxUnitsClampingPreservesSurrogatePairs() {
    island::SingleLineInputState st{};
    st.maxUnits = 4u;
    const std::wstring emoji = makeEmojiPair();

    // "abc" (3 units) + emoji (2 units) = 5 units -> clamped to 3 units (must not keep lone high surrogate)
    EXPECT(st.insertText(L"abc" + emoji));
    EXPECT(st.inputText == L"abc");
    EXPECT(st.caret == 3u);

    // setInputText with CR/LF stripping and surrogate-safe clamping
    EXPECT(st.setInputText(L"x\r\ny" + emoji + L"z"));
    EXPECT(st.inputText == L"xy" + emoji);
    EXPECT(st.inputText.size() == 4u);
    EXPECT(st.caret == 4u);
}

void testCtrlBackspaceAndSelectAllReplacement() {
    island::SingleLineInputState st{};
    st.maxUnits = 96u;
    EXPECT(st.insertText(L"hello   world  foo"));
    EXPECT(st.deleteWordBackward());
    EXPECT(st.inputText == L"hello   world  ");
    EXPECT(st.deleteWordBackward());
    EXPECT(st.inputText == L"hello   ");
    EXPECT(st.deleteWordBackward());
    EXPECT(st.inputText.empty());
    EXPECT(!st.deleteWordBackward());

    // Ctrl+Backspace with punctuation and emoji
    const std::wstring emoji = makeEmojiPair();
    EXPECT(st.insertText(L"abc---" + emoji));
    EXPECT(st.deleteWordBackward());
    EXPECT(st.inputText == L"abc---");
    EXPECT(st.deleteWordBackward());
    EXPECT(st.inputText == L"abc");

    // Ctrl+A selection + replacement
    EXPECT(st.selectAllText());
    EXPECT(st.selectAll && st.caret == 3u);
    EXPECT(st.insertText(L"new\r\nquery"));
    EXPECT(!st.selectAll);
    EXPECT(st.inputText == L"newquery");
    EXPECT(st.caret == 8u);

    // Home / End
    EXPECT(st.moveCaretHome());
    EXPECT(st.caret == 0u);
    EXPECT(st.moveCaretEnd());
    EXPECT(st.caret == 8u);

    // Ctrl+A + Backspace clears all
    EXPECT(st.selectAllText());
    EXPECT(st.backspace());
    EXPECT(st.inputText.empty() && !st.selectAll && st.caret == 0u);
}

void testImeCompositionCommitAndCancel() {
    island::SingleLineInputState st{};
    st.maxUnits = 96u;
    EXPECT(st.insertText(L"ab"));
    EXPECT(st.moveCaretLeft()); // caret at 1 between 'a' and 'b'

    st.setComposition(L"ni'hao");
    EXPECT(st.hasComposition());
    EXPECT(st.compositionStart() == 1u);
    EXPECT(st.displayInputText() == L"ani'haob");
    EXPECT(st.visualCaret() == 7u);

    // Cancel composition preserves underlying text
    st.clearComposition();
    EXPECT(!st.hasComposition());
    EXPECT(st.displayInputText() == L"ab");
    EXPECT(st.caret == 1u);

    // Commit Chinese phrase inserts at caret and clears composition
    st.setComposition(L"zhong'wen");
    EXPECT(st.commitComposition(L"\u4e2d\u6587"));
    EXPECT(!st.hasComposition());
    EXPECT(st.inputText == L"a\u4e2d\u6587b");
    EXPECT(st.caret == 3u);
}

void testClipboardSearchKeyRoutingAndZeroMatchEnterSafety() {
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

    using Action = island::ClipboardSearchKeyAction;

    // Zero-match Enter must keep the search box open (never exit or paste stale item)
    EXPECT(island::resolveClipboardSearchKeyDown(kVkReturn, false, false, 0u) == Action::StayOpen);
    // Non-empty match Enter activates selected row
    EXPECT(island::resolveClipboardSearchKeyDown(kVkReturn, false, false, 3u) == Action::ActivateSelected);

    // While IME composition is active, Return/Escape/Up/Down must be ignored so IME handles them
    EXPECT(island::resolveClipboardSearchKeyDown(kVkReturn, false, true, 3u) == Action::Ignore);
    EXPECT(island::resolveClipboardSearchKeyDown(kVkEscape, false, true, 3u) == Action::Ignore);
    EXPECT(island::resolveClipboardSearchKeyDown(kVkUp, false, true, 3u) == Action::Ignore);
    EXPECT(island::resolveClipboardSearchKeyDown(kVkDown, false, true, 3u) == Action::Ignore);

    // Standard editing shortcuts
    EXPECT(island::resolveClipboardSearchKeyDown('A', true, false, 0u) == Action::SelectAll);
    EXPECT(island::resolveClipboardSearchKeyDown('C', true, false, 0u) == Action::Copy);
    EXPECT(island::resolveClipboardSearchKeyDown('X', true, false, 0u) == Action::Cut);
    EXPECT(island::resolveClipboardSearchKeyDown('V', true, false, 0u) == Action::Paste);
    EXPECT(island::resolveClipboardSearchKeyDown(kVkBack, true, false, 0u) == Action::DeleteWordBackward);
    EXPECT(island::resolveClipboardSearchKeyDown(kVkBack, false, false, 0u) == Action::Backspace);
    EXPECT(island::resolveClipboardSearchKeyDown(kVkDelete, false, false, 0u) == Action::DeleteForward);
    EXPECT(island::resolveClipboardSearchKeyDown(kVkLeft, false, false, 0u) == Action::MoveCaretLeft);
    EXPECT(island::resolveClipboardSearchKeyDown(kVkRight, false, false, 0u) == Action::MoveCaretRight);
    EXPECT(island::resolveClipboardSearchKeyDown(kVkHome, false, false, 0u) == Action::MoveCaretHome);
    EXPECT(island::resolveClipboardSearchKeyDown(kVkEnd, false, false, 0u) == Action::MoveCaretEnd);
    EXPECT(island::resolveClipboardSearchKeyDown(kVkEscape, false, false, 0u) == Action::ExitSearch);
}

void testQuickBarStateDelegation() {
    island::quick_bar::QuickBarState qb{};
    qb.token = L"tok-1";
    qb.insertText(L"remind " + makeEmojiPair());
    EXPECT(qb.token.empty()); // invalidated on edit
    EXPECT(qb.inputText.size() == 9u);

    qb.backspace(); // removes full emoji surrogate pair
    EXPECT(qb.inputText == L"remind ");
    EXPECT(qb.caret == 7u);

    qb.deleteWordBackward();
    EXPECT(qb.inputText.empty());
    EXPECT(qb.caret == 0u);

    // Busy state blocks edits
    qb.insertText(L"keep");
    qb.busy = true;
    qb.backspace();
    qb.deleteWordBackward();
    qb.insertText(L"ignored");
    EXPECT(qb.inputText == L"keep");
}

} // namespace

int main() {
    testSurrogatePairEditingAndNavigation();
    testMaxUnitsClampingPreservesSurrogatePairs();
    testCtrlBackspaceAndSelectAllReplacement();
    testImeCompositionCommitAndCancel();
    testClipboardSearchKeyRoutingAndZeroMatchEnterSafety();
    testQuickBarStateDelegation();
    if (gFailures > 0) {
        std::fprintf(stderr, "%d single_line_input_test assertion(s) failed.\n", gFailures);
        return 1;
    }
    std::printf("ALL_SINGLE_LINE_INPUT_TESTS_PASSED\n");
    return 0;
}
