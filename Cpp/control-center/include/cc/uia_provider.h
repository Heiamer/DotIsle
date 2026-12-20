#pragma once

#ifdef _WIN32

#ifndef WIN32_LEAN_AND_MEAN
#define WIN32_LEAN_AND_MEAN
#endif
#ifndef NOMINMAX
#define NOMINMAX
#endif
#include <windows.h>

#include "cc/uia_tree.h"

#include <functional>
#include <memory>
#include <string>

namespace dotisle::cc {

struct ControlCenterUiaCallbacks {
    std::function<bool(const std::string& id)> onInvoke;
    std::function<bool(const std::string& id)> onToggle;
    std::function<bool(const std::string& id, double value)> onSetRangeValue;
    std::function<bool(const std::string& id)> onSetFocus;
};

class ControlCenterUiaHost {
public:
    ControlCenterUiaHost();
    ~ControlCenterUiaHost();

    ControlCenterUiaHost(const ControlCenterUiaHost&) = delete;
    ControlCenterUiaHost& operator=(const ControlCenterUiaHost&) = delete;

    void attach(HWND hwnd);
    void setCallbacks(ControlCenterUiaCallbacks callbacks);
    [[nodiscard]] bool hasActiveClient() const noexcept;
    [[nodiscard]] static bool isRootObjectRequest(LPARAM lParam) noexcept;
    void syncSnapshot(const UiaTreeSnapshot& snapshot, float dpi);
    bool handleGetObject(HWND hwnd, WPARAM wParam, LPARAM lParam, LRESULT& outResult);
    void disconnect();

private:
    struct Impl;
    std::unique_ptr<Impl> impl_;
};

} // namespace dotisle::cc

#endif // _WIN32
