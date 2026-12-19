#pragma once
#include <windows.h>
#include "system_hud.h"
#include <atomic>
#include <functional>
#include <mutex>

namespace island::hud {

// Event-driven Windows Core Audio master volume controller using IAudioEndpointVolumeCallback
// and IMMNotificationClient (automatically follows default output device changes).
class Win32VolumeController final : public IVolumeBackend {
public:
    using ChangeCallback = std::function<void(int level, bool muted, bool fromSelf)>;

    Win32VolumeController() = default;
    ~Win32VolumeController() override;
    Win32VolumeController(const Win32VolumeController&) = delete;
    Win32VolumeController& operator=(const Win32VolumeController&) = delete;

    // Starts listening for Core Audio volume/mute/device events. Safe to call even if no audio device exists.
    bool start(ChangeCallback onChange);
    void stop();

    VolumeReading read() override;
    bool setLevel(int level) override;
    bool setMuted(bool muted) override;

private:
    struct Impl;
    Impl* impl_ = nullptr;
};

// Windows screen brightness controller:
// 1. Laptop internal display via WMI (ROOT\WMI: WmiMonitorBrightness / WmiMonitorBrightnessMethods)
// 2. External monitor fallback via DDC/CI (Dxva2: GetMonitorBrightness / SetMonitorBrightness)
// 3. Safe degradation (supported=false, backend=None) on unsupported displays/VMs without errors.
class Win32BrightnessController final : public IBrightnessBackend {
public:
    Win32BrightnessController() = default;
    ~Win32BrightnessController() override;
    Win32BrightnessController(const Win32BrightnessController&) = delete;
    Win32BrightnessController& operator=(const Win32BrightnessController&) = delete;

    void setTargetWindow(HWND hwnd) noexcept;
    void invalidateProbe();

    BrightnessReading read() override;
    bool setLevel(int level) override;

private:
    struct Impl;
    Impl* impl_ = nullptr;
};

} // namespace island::hud
