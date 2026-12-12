#pragma once
#include <string>
#include <array>
#include <optional>

namespace island {
enum class Card { music, timer, todo, clock, notice };
enum class DeviceKind { none, headphones, speaker, gamepad, mouse, keyboard, phone, volume, usb };
struct Motion {
    std::optional<std::array<double,4>> curve;
    double duration = 480, collapse = 440, stiffness = 380, damping = 28, mass = 0.8;
    bool operator==(const Motion&) const = default;
};
struct ProgressStyle {
    std::wstring bar = L"Normal", thumb = L"Pill";
    bool enabled = false, spin = false, glow = true;
    bool operator==(const ProgressStyle&) const = default;
};
struct ProgressPreview {
    ProgressStyle style;
    unsigned width = 360, ink = 0x28486a, rail = 0xc5ceda;
    bool animate = true;
};
struct Box {
    float left = 0, top = 0, width = 0, height = 0;
    bool operator==(const Box&) const = default;
    bool contains(float xpos,float ypos) const {
        return xpos>=left && xpos<left+width && ypos>=top && ypos<top+height;
    }
};
struct PanelGeometry {
    std::array<Box,49> boxes{};
    unsigned alignment = 0;
    bool preset = false;
    bool operator==(const PanelGeometry&) const = default;
};
struct Activity {
    std::optional<PanelGeometry> panel;
    Motion motion;
    ProgressStyle style;
    std::wstring transport = L"Layered";
    std::wstring display;
    bool floating = false, swipe = true;
    double topFraction = 0.015;
    Card card = Card::music;
    DeviceKind device = DeviceKind::none;
    std::wstring id, title, detail, value, secondary, primary, auxiliary;
    bool satelliteEnabled = true;
    unsigned secondarySecond = 0;
    double revision = 0;
    unsigned delivery = 0;
    float progress = 0;
    bool running = false, enabled = true, animation = true, hoverExpand = false, hideFullscreen = true;
    bool hidePaused = true, keepVisible = false, topmost = true, mini = false;
    bool translation = true, wordHighlight = true, compactTranslation = true, clickAnywhere = true;
    bool autoCompact = true;
    float compactWidth = 260, maxCompact = 420;
    unsigned lyricColor = 0xddf6ff;
    float fontSize = 14;
    float opacity = 1, center = 0.5f, radius = 30, gap = 3;
    bool hasSatellite() const { return satelliteEnabled && !mini && !secondary.empty(); }
    bool operator==(const Activity&) const = default;
};
}
