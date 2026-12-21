#pragma once
#include <windows.h>
#include <string>
#include <vector>

namespace island {
struct Display {
    HMONITOR handle{};
    RECT area{};
    std::wstring device,id,label;
    bool primary = false;
    UINT dpi = 96;
};
std::vector<Display> displays();
void invalidateDisplaysCache() noexcept;
const Display* resolveDisplay(const std::vector<Display>& list,const std::wstring& id);
RECT placement(const RECT& area,UINT dpi,bool floating,double center,double fraction,double gap);
}
