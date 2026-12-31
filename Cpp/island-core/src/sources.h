#pragma once
#include <cstdint>
#include <string>
#include <vector>

namespace island {
struct MediaPolicy {
    bool enabled = true;
    bool selectedOnly = false, browser = false, onlineLyrics = true;
    uint16_t neteaseCdpPort = 9223;
    std::vector<std::wstring> selected, ignored, folders;
    bool allows(std::wstring_view source,std::wstring_view pinned) const;
    bool operator==(const MediaPolicy&) const = default;
};
void normalizeMetadata(std::wstring_view source,std::wstring& title,std::wstring& artist);
}
