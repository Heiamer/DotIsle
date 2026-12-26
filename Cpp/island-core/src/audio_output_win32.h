#pragma once

#include "audio_output_core.h"

namespace island::audio_output {

// 返回基于 Windows CoreAudio (IMMDeviceEnumerator) 与 COM IPolicyConfig / IPolicyConfigVista 的真实音频输出分发器。
AudioOutputDispatcher makeWin32AudioOutputDispatcher();

}  // namespace island::audio_output
