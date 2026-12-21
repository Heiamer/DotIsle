#pragma once
#include "accessible_palette.h"
#include "store.h"
#include <cstdint>
#include <vector>

namespace island {

inline constexpr int kConsentResourceId = 102;
inline constexpr int kConsentDialogId = 103;
inline constexpr int kConsentEditId = 104;
inline constexpr int kConsentStatusId = 105;
inline constexpr int kConsentSummaryId = 106;

inline constexpr const wchar_t* kConsentWindowClassName = L"DotIsle.ConsentDialog.D2D";

inline constexpr const wchar_t* kConsentSummaryText =
    L"摘要：点屿免费开源，设置与记录仅保存在本机；天气、歌词与更新按需联网。下方可随时滚动查阅完整条款。";
inline constexpr const wchar_t* kConsentStatusHint = L"可滚动查阅完整条款，同意后仅本机记录一次";

enum class ConsentControlId : uint8_t {
    none = 0,
    document,
    decline,
    agree,
};

struct ConsentRenderConfig {
    Text title;
    Text summary;
    Text body;
    Text statusHint;
    Text declineLabel;
    Text agreeLabel;
    float dpiScale = 1.f;
    float textScale = 1.f;
    float clientW = 588.f;
    float clientH = 512.f;
    float scrollY = 0.f;
    bool light = true;
    accessible::HighContrastPalette hc{};
    ConsentControlId focused = ConsentControlId::document;
    ConsentControlId hovered = ConsentControlId::none;
    ConsentControlId pressed = ConsentControlId::none;
    bool focusVisible = true;
};

struct ConsentRenderBuffer {
    UINT width = 0;
    UINT height = 0;
    std::vector<uint8_t> pixels; // 32bpp PBGRA
    float maxScrollY = 0.f;
};

Text normalizeConsentLineEndings(View input);
ConsentRenderBuffer renderConsentSurfaceForTest(const ConsentRenderConfig& cfg);
INT_PTR showConsentDialog(HMODULE module, const Text& text, HWND owner = nullptr);
bool consent(const Path& data);

} // namespace island
