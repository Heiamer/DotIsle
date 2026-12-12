#pragma once
#include <windows.h>
#include <optional>
#include <string>

namespace island {
struct SystemState {
    std::optional<bool> microphone, touchpad;
    std::wstring inputDevice;
    ULONGLONG next = 0;
    std::wstring poll(bool enabled);
};
struct Volume {
    int level = -1;
    bool muted = false;
    void apply(int delta = 0, bool toggle = false);
};
}
