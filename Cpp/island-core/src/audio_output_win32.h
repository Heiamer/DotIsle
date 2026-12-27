#pragma once

#include "audio_output_core.h"

#include <functional>
#include <memory>

namespace island::audio_output {

// 返回基于 Windows CoreAudio (IMMDeviceEnumerator) 与 COM IPolicyConfig / IPolicyConfigVista 的真实音频输出分发器。
AudioOutputDispatcher makeWin32AudioOutputDispatcher();

// 基于 Win32 CoreAudio IMMNotificationClient 的音频端点变更监听器：
// 监听系统任务栏/设置中切换默认输出设备（OnDefaultDeviceChanged）以及设备插拔/状态变更，
// 主动触发缓存失效回调，析构前严格执行 UnregisterEndpointNotificationCallback 释放 COM 资源。
class AudioEndpointWatcher {
public:
    using ChangeCallback = std::function<void(AudioEndpointChangeKind)>;

    AudioEndpointWatcher();
    ~AudioEndpointWatcher();
    AudioEndpointWatcher(const AudioEndpointWatcher&) = delete;
    AudioEndpointWatcher& operator=(const AudioEndpointWatcher&) = delete;

    bool start(ChangeCallback onChanged);
    void stop() noexcept;
    [[nodiscard]] bool isRunning() const noexcept;

private:
    struct Impl;
    std::unique_ptr<Impl> impl_;
};

}  // namespace island::audio_output
