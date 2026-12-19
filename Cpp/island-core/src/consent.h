#pragma once
#include "store.h"

namespace island {

inline constexpr int kConsentResourceId = 102;
inline constexpr int kConsentDialogId = 103;
inline constexpr int kConsentEditId = 104;
inline constexpr int kConsentStatusId = 105;

inline constexpr const wchar_t* kConsentScrollHint = L"请向下滚动阅读至底部";
inline constexpr const wchar_t* kConsentReadyHint = L"✓ 已阅读至底部，可以继续";

Text normalizeConsentLineEndings(View input);
INT_PTR showConsentDialog(HMODULE module, const Text& text, HWND owner = nullptr);
bool consent(const Path& data);

} // namespace island
