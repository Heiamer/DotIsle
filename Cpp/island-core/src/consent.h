#pragma once
#include "store.h"

namespace island {

inline constexpr int kConsentResourceId = 102;
inline constexpr int kConsentDialogId = 103;
inline constexpr int kConsentEditId = 104;
inline constexpr int kConsentStatusId = 105;
inline constexpr int kConsentSummaryId = 106;

inline constexpr const wchar_t* kConsentSummaryText =
    L"摘要：点屿免费开源，设置与记录仅保存在本机；天气、歌词与更新按需联网。下方可随时滚动查阅完整条款。";
inline constexpr const wchar_t* kConsentStatusHint = L"可滚动查阅完整条款，同意后仅本机记录一次";

Text normalizeConsentLineEndings(View input);
INT_PTR showConsentDialog(HMODULE module, const Text& text, HWND owner = nullptr);
bool consent(const Path& data);

} // namespace island
