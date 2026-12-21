#include "displays.h"
#include "renderer.h"
#include <shellscalingapi.h>
#include <algorithm>
#include <format>
#include <mutex>

namespace island {
namespace {
std::mutex gDisplayCacheMutex;
std::vector<Display> gDisplayCache;
bool gDisplayCacheValid = false;
}

void invalidateDisplaysCache() noexcept {
    std::lock_guard lock(gDisplayCacheMutex);
    gDisplayCacheValid = false;
}

static BOOL CALLBACK enumerate(HMONITOR monitor,HDC,LPRECT,LPARAM payload) {
    MONITORINFOEXW info{};
    info.cbSize = sizeof(info);
    if (!GetMonitorInfoW(monitor,&info) || !info.szDevice[0]) return TRUE;
    auto area = info.rcWork;
    if (area.right<=area.left || area.bottom<=area.top) return TRUE;
    Display item;
    item.handle = monitor;
    item.area = area;
    item.device = info.szDevice;
    item.primary = (info.dwFlags&MONITORINFOF_PRIMARY)!=0;
    auto bounds = info.rcMonitor;
    auto width = bounds.right-bounds.left, height = bounds.bottom-bounds.top;
    auto index = item.device.rfind(L"DISPLAY");
    item.label = std::format(L"显示器 {}{} ({}×{})",index==std::wstring::npos ? item.device : item.device.substr(index+7),
        item.primary ? L" · 主屏" : L"",width,height);
    UINT horizontal{}, vertical{};
    if (SUCCEEDED(GetDpiForMonitor(monitor,MDT_EFFECTIVE_DPI,&horizontal,&vertical)) && horizontal) item.dpi = horizontal;
    DISPLAY_DEVICEW adapter{};
    adapter.cb = sizeof(adapter);
    for (DWORD number=0; EnumDisplayDevicesW(info.szDevice,number,&adapter,EDD_GET_DEVICE_INTERFACE_NAME); ++number) {
        if ((adapter.StateFlags&DISPLAY_DEVICE_ACTIVE) && adapter.DeviceID[0]) { item.id = adapter.DeviceID; break; }
    }
    if (item.id.empty()) item.id = std::format(L"{}@{},{}:{}x{}",item.device,bounds.left,bounds.top,width,height);
    reinterpret_cast<std::vector<Display>*>(payload)->push_back(std::move(item));
    return TRUE;
}

std::vector<Display> displays() {
    {
        std::lock_guard lock(gDisplayCacheMutex);
        if (gDisplayCacheValid) return gDisplayCache;
    }
    std::vector<Display> result;
    EnumDisplayMonitors(nullptr,nullptr,enumerate,reinterpret_cast<LPARAM>(&result));
    std::ranges::sort(result,[](const auto& left,const auto& right){
        return left.primary==right.primary ? left.device<right.device : left.primary;
    });
    if (!result.empty()) {
        std::lock_guard lock(gDisplayCacheMutex);
        gDisplayCache = result;
        gDisplayCacheValid = true;
    }
    return result;
}

const Display* resolveDisplay(const std::vector<Display>& list,const std::wstring& id) {
    for (const auto& screen : list) if (!_wcsicmp(screen.id.c_str(),id.c_str()) || !_wcsicmp(screen.device.c_str(),id.c_str())) return &screen;
    return list.empty() ? nullptr : &list.front();
}

RECT placement(const RECT& area,UINT dpi,bool floating,double center,double fraction,double gap) {
    double scale = dpi/96.;
    long width = std::lround(canvasWidth*scale), height = std::lround(canvasHeight*scale);
    auto left = std::clamp(area.left+std::lround((area.right-area.left)*(floating ? center : 0.5)-width/2.),
        area.left,std::max(area.left,area.right-width));
    auto upper = area.top+std::lround((gap-top)*scale);
    if (floating) upper = std::clamp(area.top+std::lround((area.bottom-area.top-40*scale)*fraction-24*scale),
        area.top,std::max(area.top,area.bottom-height));
    return {left,upper,left+width,upper+height};
}
}
