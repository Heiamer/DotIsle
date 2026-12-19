#include "cc/icons.h"

#include <array>

namespace dotisle::cc {

namespace {

VectorCmd M(float x, float y, bool filled = false, float sw = 1.85f) {
    return {VectorCmdType::MoveTo, x, y, 0, 0, 0, 0, filled, sw};
}
VectorCmd L(float x, float y, bool filled = false, float sw = 1.85f) {
    return {VectorCmdType::LineTo, x, y, 0, 0, 0, 0, filled, sw};
}
VectorCmd C(float cx1, float cy1, float cx2, float cy2, float x, float y, bool filled = false, float sw = 1.85f) {
    return {VectorCmdType::CubicTo, cx1, cy1, cx2, cy2, x, y, filled, sw};
}
VectorCmd Z(bool filled = false, float sw = 1.85f) {
    return {VectorCmdType::Close, 0, 0, 0, 0, 0, 0, filled, sw};
}
VectorCmd Circ(float cx, float cy, float r, bool filled = false, float sw = 1.85f) {
    return {VectorCmdType::Circle, cx, cy, r, 0, 0, 0, filled, sw};
}
VectorCmd RRect(float x, float y, float w, float h, float r, bool filled = false, float sw = 1.85f) {
    return {VectorCmdType::RoundedRect, x, y, w, h, r, 0, filled, sw};
}

IconDefinition buildIcon(IconId id) {
    IconDefinition def{};
    switch (id) {
    case IconId::BrandMark:
        // Sleek Dynamic Island capsule + luminous acoustic dot
        def.commands = {
            RRect(3.0f, 7.5f, 18.0f, 9.0f, 4.5f, false, 2.1f),
            Circ(8.2f, 12.0f, 2.0f, true, 0.0f),
            M(12.8f, 10.2f, false, 1.9f),
            L(12.8f, 13.8f, false, 1.9f),
            M(15.6f, 9.2f, false, 1.9f),
            L(15.6f, 14.8f, false, 1.9f),
            M(18.2f, 10.8f, false, 1.9f),
            L(18.2f, 13.2f, false, 1.9f),
        };
        break;

    case IconId::Overview:
        // Refined Bento dashboard 4-card icon
        def.commands = {
            RRect(3.5f, 3.5f, 7.5f, 9.0f, 2.4f, false, 1.8f),
            RRect(13.0f, 3.5f, 7.5f, 6.0f, 2.4f, false, 1.8f),
            RRect(3.5f, 14.5f, 7.5f, 6.0f, 2.4f, false, 1.8f),
            RRect(13.0f, 11.5f, 7.5f, 9.0f, 2.4f, false, 1.8f),
        };
        break;

    case IconId::Island:
        // Dynamic Island pill with subtle status dot & waveform bar
        def.commands = {
            RRect(2.5f, 7.5f, 19.0f, 9.0f, 4.5f, false, 1.85f),
            Circ(7.6f, 12.0f, 1.7f, true, 0.0f),
            M(12.0f, 12.0f, false, 1.85f),
            L(17.5f, 12.0f, false, 1.85f),
        };
        break;

    case IconId::Widgets:
        // 2x2 squircle widget tiles with top-right accent dot
        def.commands = {
            RRect(3.5f, 3.5f, 7.5f, 7.5f, 2.4f, false, 1.8f),
            RRect(13.0f, 13.0f, 7.5f, 7.5f, 2.4f, false, 1.8f),
            RRect(3.5f, 13.0f, 7.5f, 7.5f, 2.4f, false, 1.8f),
            Circ(16.75f, 7.25f, 3.5f, false, 1.8f),
        };
        break;

    case IconId::Palette:
        // Concentric color/material layers
        def.commands = {
            Circ(12.0f, 12.0f, 8.5f, false, 1.8f), Circ(9.0f, 9.5f, 1.3f, true, 0.0f),
            Circ(14.5f, 9.0f, 1.3f, true, 0.0f),   Circ(15.5f, 14.0f, 1.3f, true, 0.0f),
            Circ(9.5f, 15.0f, 1.8f, false, 1.6f),
        };
        break;

    case IconId::Integrations:
        // Connected nodes / bridge
        def.commands = {
            Circ(6.5f, 12.0f, 2.8f, false, 1.8f),  Circ(17.5f, 6.5f, 2.6f, false, 1.8f),
            Circ(17.5f, 17.5f, 2.6f, false, 1.8f), M(9.1f, 10.7f, false, 1.8f),
            L(15.1f, 7.7f, false, 1.8f),           M(9.1f, 13.3f, false, 1.8f),
            L(15.1f, 16.3f, false, 1.8f),
        };
        break;

    case IconId::System:
        // Sliders / System controls
        def.commands = {
            M(4.0f, 7.0f, false, 1.8f),  L(20.0f, 7.0f, false, 1.8f),  Circ(9.0f, 7.0f, 2.2f, true, 0.0f),
            M(4.0f, 12.0f, false, 1.8f), L(20.0f, 12.0f, false, 1.8f), Circ(15.5f, 12.0f, 2.2f, true, 0.0f),
            M(4.0f, 17.0f, false, 1.8f), L(20.0f, 17.0f, false, 1.8f), Circ(10.5f, 17.0f, 2.2f, true, 0.0f),
        };
        break;

    case IconId::Eye:
        def.commands = {
            M(2.5f, 12.0f, false, 1.85f),
            C(5.2f, 6.8f, 8.6f, 5.2f, 12.0f, 5.2f, false, 1.85f),
            C(15.4f, 5.2f, 18.8f, 6.8f, 21.5f, 12.0f, false, 1.85f),
            C(18.8f, 17.2f, 15.4f, 18.8f, 12.0f, 18.8f, false, 1.85f),
            C(8.6f, 18.8f, 5.2f, 17.2f, 2.5f, 12.0f, false, 1.85f),
            Z(false, 1.85f),
            Circ(12.0f, 12.0f, 2.8f, false, 1.85f),
        };
        break;

    case IconId::Pin:
        // Minimal geometric pin / always on top
        def.commands = {
            RRect(4.5f, 4.0f, 15.0f, 11.0f, 3.0f, false, 1.8f),
            M(12.0f, 15.0f, false, 1.85f),
            L(12.0f, 20.5f, false, 1.85f),
            M(8.5f, 20.5f, false, 1.85f),
            L(15.5f, 20.5f, false, 1.85f),
            M(8.5f, 8.8f, false, 1.8f),
            L(15.5f, 8.8f, false, 1.8f),
        };
        break;

    case IconId::Fullscreen:
        // Four corner brackets
        def.commands = {
            M(4.0f, 9.0f, false, 1.85f),   L(4.0f, 4.5f, false, 1.85f),   L(8.5f, 4.5f, false, 1.85f),
            M(15.5f, 4.5f, false, 1.85f),  L(20.0f, 4.5f, false, 1.85f),  L(20.0f, 9.0f, false, 1.85f),
            M(20.0f, 15.0f, false, 1.85f), L(20.0f, 19.5f, false, 1.85f), L(15.5f, 19.5f, false, 1.85f),
            M(8.5f, 19.5f, false, 1.85f),  L(4.0f, 19.5f, false, 1.85f),  L(4.0f, 15.0f, false, 1.85f),
        };
        break;

    case IconId::Sparkles:
        // Four-point star motion sparkle
        def.commands = {
            M(12.0f, 3.0f, false, 1.8f),
            C(12.5f, 8.5f, 15.5f, 11.5f, 21.0f, 12.0f, false, 1.8f),
            C(15.5f, 12.5f, 12.5f, 15.5f, 12.0f, 21.0f, false, 1.8f),
            C(11.5f, 15.5f, 8.5f, 12.5f, 3.0f, 12.0f, false, 1.8f),
            C(8.5f, 11.5f, 11.5f, 8.5f, 12.0f, 3.0f, false, 1.8f),
            Z(false, 1.8f),
        };
        break;

    case IconId::Opacity:
        // Clean optical droplet
        def.commands = {
            M(12.0f, 3.5f, false, 1.85f),
            C(12.0f, 3.5f, 18.0f, 10.2f, 18.0f, 14.4f, false, 1.85f),
            C(18.0f, 17.9f, 15.3f, 20.5f, 12.0f, 20.5f, false, 1.85f),
            C(8.7f, 20.5f, 6.0f, 17.9f, 6.0f, 14.4f, false, 1.85f),
            C(6.0f, 10.2f, 12.0f, 3.5f, 12.0f, 3.5f, false, 1.85f),
            Z(false, 1.85f),
        };
        break;

    case IconId::Width:
        // Horizontal expand arrows
        def.commands = {
            M(4.0f, 12.0f, false, 1.85f),  L(20.0f, 12.0f, false, 1.85f), M(7.5f, 8.5f, false, 1.85f),
            L(4.0f, 12.0f, false, 1.85f),  L(7.5f, 15.5f, false, 1.85f),  M(16.5f, 8.5f, false, 1.85f),
            L(20.0f, 12.0f, false, 1.85f), L(16.5f, 15.5f, false, 1.85f),
        };
        break;

    case IconId::Radius:
        // Smooth corner arc icon
        def.commands = {
            M(5.0f, 19.0f, false, 1.9f),
            L(5.0f, 12.5f, false, 1.9f),
            C(5.0f, 7.8f, 7.8f, 5.0f, 12.5f, 5.0f, false, 1.9f),
            L(19.0f, 5.0f, false, 1.9f),
            Circ(14.5f, 14.5f, 2.2f, false, 1.6f),
        };
        break;

    case IconId::FontSize:
        // Crisp geometric 'A' + height guide
        def.commands = {
            M(4.5f, 18.5f, false, 1.85f), L(9.8f, 5.5f, false, 1.85f),  L(15.0f, 18.5f, false, 1.85f),
            M(6.6f, 14.2f, false, 1.8f),  L(13.0f, 14.2f, false, 1.8f), M(18.5f, 7.0f, false, 1.8f),
            L(18.5f, 17.5f, false, 1.8f), M(16.5f, 9.0f, false, 1.65f), L(18.5f, 7.0f, false, 1.65f),
            L(20.5f, 9.0f, false, 1.65f),
        };
        break;

    case IconId::Dock:
        // Display frame with top dock bar
        def.commands = {
            RRect(3.5f, 4.5f, 17.0f, 15.0f, 3.0f, false, 1.8f),
            RRect(8.0f, 7.5f, 8.0f, 2.8f, 1.4f, true, 0.0f),
        };
        break;

    case IconId::Expand:
        // Diagonal expand arrows
        def.commands = {
            M(14.0f, 5.0f, false, 1.85f),  L(19.0f, 5.0f, false, 1.85f),  L(19.0f, 10.0f, false, 1.85f),
            M(19.0f, 5.0f, false, 1.85f),  L(13.0f, 11.0f, false, 1.85f), M(10.0f, 19.0f, false, 1.85f),
            L(5.0f, 19.0f, false, 1.85f),  L(5.0f, 14.0f, false, 1.85f),  M(5.0f, 19.0f, false, 1.85f),
            L(11.0f, 13.0f, false, 1.85f),
        };
        break;

    case IconId::Sun:
        def.commands = {
            Circ(12.0f, 12.0f, 4.0f, false, 1.85f),
            M(12.0f, 3.0f, false, 1.8f),
            L(12.0f, 5.2f, false, 1.8f),
            M(12.0f, 18.8f, false, 1.8f),
            L(12.0f, 21.0f, false, 1.8f),
            M(3.0f, 12.0f, false, 1.8f),
            L(5.2f, 12.0f, false, 1.8f),
            M(18.8f, 12.0f, false, 1.8f),
            L(21.0f, 12.0f, false, 1.8f),
            M(5.6f, 5.6f, false, 1.8f),
            L(7.2f, 7.2f, false, 1.8f),
            M(16.8f, 16.8f, false, 1.8f),
            L(18.4f, 18.4f, false, 1.8f),
            M(18.4f, 5.6f, false, 1.8f),
            L(16.8f, 7.2f, false, 1.8f),
            M(7.2f, 16.8f, false, 1.8f),
            L(5.6f, 18.4f, false, 1.8f),
        };
        break;

    case IconId::Moon:
        def.commands = {
            M(19.5f, 14.2f, false, 1.85f),
            C(18.3f, 17.5f, 15.1f, 19.8f, 11.4f, 19.8f, false, 1.85f),
            C(6.8f, 19.8f, 3.2f, 16.1f, 3.2f, 11.5f, false, 1.85f),
            C(3.2f, 7.6f, 5.8f, 4.4f, 9.5f, 3.5f, false, 1.85f),
            C(8.7f, 5.1f, 8.4f, 7.0f, 8.9f, 8.9f, false, 1.85f),
            C(9.8f, 12.4f, 13.0f, 14.9f, 16.7f, 14.7f, false, 1.85f),
            C(17.7f, 14.6f, 18.6f, 14.5f, 19.5f, 14.2f, false, 1.85f),
            Z(false, 1.85f),
        };
        break;

    case IconId::Music:
        def.commands = {
            M(9.5f, 17.5f, false, 1.85f),  L(9.5f, 6.2f, false, 1.85f),          L(18.5f, 4.5f, false, 1.85f),
            L(18.5f, 15.8f, false, 1.85f), Circ(7.2f, 17.5f, 2.3f, false, 1.8f), Circ(16.2f, 15.8f, 2.3f, false, 1.8f),
        };
        break;

    case IconId::Check:
        def.commands = {
            M(5.0f, 12.5f, false, 2.1f),
            L(9.8f, 17.2f, false, 2.1f),
            L(19.0f, 7.2f, false, 2.1f),
        };
        break;

    case IconId::ChevronRight:
        def.commands = {
            M(9.0f, 6.0f, false, 1.9f),
            L(15.0f, 12.0f, false, 1.9f),
            L(9.0f, 18.0f, false, 1.9f),
        };
        break;

    case IconId::Clock:
        def.commands = {
            Circ(12.0f, 12.0f, 8.5f, false, 1.85f),
            M(12.0f, 7.2f, false, 1.85f),
            L(12.0f, 12.0f, false, 1.85f),
            L(15.4f, 14.0f, false, 1.85f),
        };
        break;

    case IconId::Calendar:
        def.commands = {
            RRect(3.5f, 5.0f, 17.0f, 15.5f, 3.0f, false, 1.85f),
            M(3.5f, 9.8f, false, 1.75f),
            L(20.5f, 9.8f, false, 1.75f),
            M(8.0f, 3.2f, false, 1.85f),
            L(8.0f, 6.4f, false, 1.85f),
            M(16.0f, 3.2f, false, 1.85f),
            L(16.0f, 6.4f, false, 1.85f),
            Circ(8.5f, 14.2f, 1.2f, true, 0.0f),
            Circ(12.0f, 14.2f, 1.2f, true, 0.0f),
            Circ(15.5f, 14.2f, 1.2f, true, 0.0f),
        };
        break;

    case IconId::Cpu:
        def.commands = {
            RRect(6.5f, 6.5f, 11.0f, 11.0f, 2.4f, false, 1.85f),
            RRect(9.8f, 9.8f, 4.4f, 4.4f, 1.0f, true, 0.0f),
            M(9.5f, 3.5f, false, 1.75f),
            L(9.5f, 6.5f, false, 1.75f),
            M(14.5f, 3.5f, false, 1.75f),
            L(14.5f, 6.5f, false, 1.75f),
            M(9.5f, 17.5f, false, 1.75f),
            L(9.5f, 20.5f, false, 1.75f),
            M(14.5f, 17.5f, false, 1.75f),
            L(14.5f, 20.5f, false, 1.75f),
            M(3.5f, 9.5f, false, 1.75f),
            L(6.5f, 9.5f, false, 1.75f),
            M(3.5f, 14.5f, false, 1.75f),
            L(6.5f, 14.5f, false, 1.75f),
            M(17.5f, 9.5f, false, 1.75f),
            L(20.5f, 9.5f, false, 1.75f),
            M(17.5f, 14.5f, false, 1.75f),
            L(20.5f, 14.5f, false, 1.75f),
        };
        break;

    case IconId::CloudSun:
        def.commands = {
            Circ(15.8f, 8.2f, 3.2f, false, 1.75f),
            M(7.0f, 18.5f, false, 1.85f),
            L(16.8f, 18.5f, false, 1.85f),
            C(19.2f, 18.5f, 20.5f, 16.9f, 20.5f, 15.0f, false, 1.85f),
            C(20.5f, 13.0f, 19.0f, 11.6f, 17.0f, 11.6f, false, 1.85f),
            C(16.4f, 9.5f, 14.4f, 8.2f, 12.1f, 8.2f, false, 1.85f),
            C(9.4f, 8.2f, 7.3f, 10.2f, 7.1f, 12.7f, false, 1.85f),
            C(5.1f, 13.0f, 3.8f, 14.4f, 3.8f, 16.0f, false, 1.85f),
            C(3.8f, 17.6f, 5.2f, 18.5f, 7.0f, 18.5f, false, 1.85f),
            Z(false, 1.85f),
        };
        break;

    case IconId::Plus:
        def.commands = {
            M(12.0f, 5.0f, false, 2.0f),
            L(12.0f, 19.0f, false, 2.0f),
            M(5.0f, 12.0f, false, 2.0f),
            L(19.0f, 12.0f, false, 2.0f),
        };
        break;

    case IconId::Trash:
        def.commands = {
            M(4.5f, 6.8f, false, 1.8f),    L(19.5f, 6.8f, false, 1.8f),   M(9.2f, 6.8f, false, 1.8f),
            L(9.8f, 4.4f, false, 1.8f),    L(14.2f, 4.4f, false, 1.8f),   L(14.8f, 6.8f, false, 1.8f),
            M(6.8f, 6.8f, false, 1.8f),    L(7.7f, 19.2f, false, 1.8f),   L(16.3f, 19.2f, false, 1.8f),
            L(17.2f, 6.8f, false, 1.8f),   M(10.2f, 10.5f, false, 1.65f), L(10.2f, 15.8f, false, 1.65f),
            M(13.8f, 10.5f, false, 1.65f), L(13.8f, 15.8f, false, 1.65f),
        };
        break;

    case IconId::Refresh:
        def.commands = {
            M(19.2f, 11.5f, false, 1.85f),
            C(19.0f, 7.5f, 15.8f, 4.5f, 11.8f, 4.5f, false, 1.85f),
            C(7.7f, 4.5f, 4.5f, 7.8f, 4.5f, 12.0f, false, 1.85f),
            C(4.5f, 16.2f, 7.7f, 19.5f, 11.8f, 19.5f, false, 1.85f),
            C(14.7f, 19.5f, 17.2f, 17.9f, 18.4f, 15.5f, false, 1.85f),
            M(16.2f, 11.5f, false, 1.85f),
            L(19.3f, 11.8f, false, 1.85f),
            L(19.6f, 8.6f, false, 1.85f),
        };
        break;

    case IconId::Monitor:
        def.commands = {
            RRect(3.2f, 4.5f, 17.6f, 12.0f, 2.6f, false, 1.85f),
            M(9.0f, 19.8f, false, 1.85f),
            L(15.0f, 19.8f, false, 1.85f),
            M(12.0f, 16.5f, false, 1.85f),
            L(12.0f, 19.8f, false, 1.85f),
        };
        break;

    case IconId::Lock:
        def.commands = {
            RRect(5.2f, 10.8f, 13.6f, 9.6f, 2.8f, false, 1.85f),
            M(8.2f, 10.8f, false, 1.85f),
            L(8.2f, 7.8f, false, 1.85f),
            C(8.2f, 5.4f, 9.9f, 3.8f, 12.0f, 3.8f, false, 1.85f),
            C(14.1f, 3.8f, 15.8f, 5.4f, 15.8f, 7.8f, false, 1.85f),
            L(15.8f, 10.8f, false, 1.85f),
            Circ(12.0f, 15.4f, 1.3f, true, 0.0f),
        };
        break;

    case IconId::EyeOff:
        def.commands = {
            M(3.0f, 12.0f, false, 1.85f),
            C(5.8f, 7.2f, 9.0f, 5.6f, 12.0f, 5.6f, false, 1.85f),
            C(15.0f, 5.6f, 18.2f, 7.2f, 21.0f, 12.0f, false, 1.85f),
            C(18.2f, 16.8f, 15.0f, 18.4f, 12.0f, 18.4f, false, 1.85f),
            C(9.0f, 18.4f, 5.8f, 16.8f, 3.0f, 12.0f, false, 1.85f),
            Z(false, 1.85f),
            M(4.2f, 4.2f, false, 1.9f),
            L(19.8f, 19.8f, false, 1.9f),
        };
        break;

    case IconId::Droplet:
        // Pure geometric Monet droplet / chroma drop
        def.commands = {
            M(12.0f, 3.2f, false, 1.85f),
            C(12.0f, 3.2f, 5.6f, 10.6f, 5.6f, 14.6f, false, 1.85f),
            C(5.6f, 18.2f, 8.4f, 20.8f, 12.0f, 20.8f, false, 1.85f),
            C(15.6f, 20.8f, 18.4f, 18.2f, 18.4f, 14.6f, false, 1.85f),
            C(18.4f, 10.6f, 12.0f, 3.2f, 12.0f, 3.2f, false, 1.85f),
            Z(false, 1.85f),
            Circ(10.0f, 15.0f, 1.3f, true, 0.0f),
        };
        break;

    case IconId::Layers:
        // Translucent stacked optical glass planes
        def.commands = {
            M(12.0f, 4.0f, false, 1.8f),
            L(20.0f, 8.4f, false, 1.8f),
            L(12.0f, 12.8f, false, 1.8f),
            L(4.0f, 8.4f, false, 1.8f),
            Z(false, 1.8f),
            M(4.5f, 12.8f, false, 1.8f),
            L(12.0f, 16.9f, false, 1.8f),
            L(19.5f, 12.8f, false, 1.8f),
            M(4.5f, 16.6f, false, 1.8f),
            L(12.0f, 20.4f, false, 1.8f),
            L(19.5f, 16.6f, false, 1.8f),
        };
        break;

    case IconId::TypeFont:
        // Refined serif-free geometric 'T' + baseline bar
        def.commands = {
            M(5.0f, 6.0f, false, 1.9f),   L(19.0f, 6.0f, false, 1.9f), M(12.0f, 6.0f, false, 1.9f),
            L(12.0f, 18.8f, false, 1.9f), M(8.5f, 18.8f, false, 1.9f), L(15.5f, 18.8f, false, 1.9f),
        };
        break;

    case IconId::Contrast:
        // Half-filled contrast ring
        def.commands = {
            Circ(12.0f, 12.0f, 8.2f, false, 1.85f),
            M(12.0f, 4.0f, true, 0.0f),
            C(16.4f, 4.0f, 20.0f, 7.6f, 20.0f, 12.0f, true, 0.0f),
            C(20.0f, 16.4f, 16.4f, 20.0f, 12.0f, 20.0f, true, 0.0f),
            Z(true, 0.0f),
        };
        break;

    case IconId::Bell:
        // Minimal geometric notification bell
        def.commands = {
            M(6.2f, 15.8f, false, 1.85f),
            L(6.2f, 10.6f, false, 1.85f),
            C(6.2f, 7.1f, 8.8f, 4.6f, 12.0f, 4.6f, false, 1.85f),
            C(15.2f, 4.6f, 17.8f, 7.1f, 17.8f, 10.6f, false, 1.85f),
            L(17.8f, 15.8f, false, 1.85f),
            L(19.6f, 17.6f, false, 1.85f),
            L(4.4f, 17.6f, false, 1.85f),
            Z(false, 1.85f),
            M(9.8f, 19.6f, false, 1.85f),
            C(10.4f, 20.5f, 13.6f, 20.5f, 14.2f, 19.6f, false, 1.85f),
        };
        break;

    case IconId::BellOff:
        // Muted bell with diagonal slash (Do Not Disturb)
        def.commands = {
            M(6.5f, 15.8f, false, 1.8f),
            L(6.5f, 10.6f, false, 1.8f),
            C(6.5f, 7.2f, 8.9f, 4.8f, 12.0f, 4.8f, false, 1.8f),
            C(15.1f, 4.8f, 17.5f, 7.2f, 17.5f, 10.6f, false, 1.8f),
            L(17.5f, 14.0f, false, 1.8f),
            M(4.6f, 17.6f, false, 1.8f),
            L(16.6f, 17.6f, false, 1.8f),
            M(4.0f, 4.2f, false, 1.9f),
            L(20.0f, 20.2f, false, 1.9f),
        };
        break;

    case IconId::Mail:
        // Crisp rounded envelope
        def.commands = {
            RRect(3.2f, 5.4f, 17.6f, 13.2f, 2.8f, false, 1.85f),
            M(4.2f, 7.0f, false, 1.8f),
            L(12.0f, 12.8f, false, 1.8f),
            L(19.8f, 7.0f, false, 1.8f),
        };
        break;

    case IconId::Shield:
        // Geometric privacy / encryption shield
        def.commands = {
            M(12.0f, 3.4f, false, 1.85f),
            L(19.0f, 6.2f, false, 1.85f),
            L(19.0f, 11.8f, false, 1.85f),
            C(19.0f, 16.0f, 16.0f, 19.2f, 12.0f, 20.8f, false, 1.85f),
            C(8.0f, 19.2f, 5.0f, 16.0f, 5.0f, 11.8f, false, 1.85f),
            L(5.0f, 6.2f, false, 1.85f),
            Z(false, 1.85f),
            M(9.2f, 12.1f, false, 1.8f),
            L(11.2f, 14.0f, false, 1.8f),
            L(15.2f, 9.8f, false, 1.8f),
        };
        break;

    case IconId::Inbox:
        // Geometric mailbox tray with center dip
        def.commands = {
            RRect(3.4f, 4.2f, 17.2f, 15.6f, 3.0f, false, 1.85f),
            M(3.6f, 13.2f, false, 1.8f),
            L(8.6f, 13.2f, false, 1.8f),
            L(10.0f, 15.4f, false, 1.8f),
            L(14.0f, 15.4f, false, 1.8f),
            L(15.4f, 13.2f, false, 1.8f),
            L(20.4f, 13.2f, false, 1.8f),
        };
        break;

    case IconId::SparkGauge:
        // Semi-circular quota gauge with needle + center dot
        def.commands = {
            M(4.2f, 16.8f, false, 1.85f),
            C(3.4f, 11.2f, 7.0f, 6.0f, 12.0f, 6.0f, false, 1.85f),
            C(17.0f, 6.0f, 20.6f, 11.2f, 19.8f, 16.8f, false, 1.85f),
            M(12.0f, 15.2f, false, 1.9f),
            L(15.8f, 10.6f, false, 1.9f),
            Circ(12.0f, 15.6f, 1.9f, true, 0.0f),
        };
        break;

    case IconId::Keyboard:
        // Rounded geometric keyboard frame + keycap grid + spacebar
        def.commands = {
            RRect(3.0f, 5.5f, 18.0f, 13.0f, 3.0f, false, 1.85f),
            Circ(7.2f, 9.6f, 0.9f, true, 0.0f),
            Circ(10.4f, 9.6f, 0.9f, true, 0.0f),
            Circ(13.6f, 9.6f, 0.9f, true, 0.0f),
            Circ(16.8f, 9.6f, 0.9f, true, 0.0f),
            Circ(7.2f, 12.6f, 0.9f, true, 0.0f),
            Circ(10.4f, 12.6f, 0.9f, true, 0.0f),
            Circ(13.6f, 12.6f, 0.9f, true, 0.0f),
            Circ(16.8f, 12.6f, 0.9f, true, 0.0f),
            M(8.0f, 15.6f, false, 1.85f),
            L(16.0f, 15.6f, false, 1.85f),
        };
        break;

    case IconId::Download:
        // Downward OTA arrow + clean tray
        def.commands = {
            M(12.0f, 4.2f, false, 1.9f),   L(12.0f, 14.6f, false, 1.9f),
            M(7.8f, 10.8f, false, 1.9f),   L(12.0f, 15.0f, false, 1.9f),
            L(16.2f, 10.8f, false, 1.9f),  M(4.5f, 16.5f, false, 1.85f),
            L(4.5f, 18.6f, false, 1.85f),  C(4.5f, 19.4f, 5.1f, 20.0f, 5.9f, 20.0f, false, 1.85f),
            L(18.1f, 20.0f, false, 1.85f), C(18.9f, 20.0f, 19.5f, 19.4f, 19.5f, 18.6f, false, 1.85f),
            L(19.5f, 16.5f, false, 1.85f),
        };
        break;

    case IconId::FolderOpen:
        // Minimal geometric folder outline with top tab
        def.commands = {
            M(3.5f, 7.2f, false, 1.85f),
            C(3.5f, 6.0f, 4.4f, 5.2f, 5.6f, 5.2f, false, 1.85f),
            L(9.4f, 5.2f, false, 1.85f),
            L(11.4f, 7.4f, false, 1.85f),
            L(18.4f, 7.4f, false, 1.85f),
            C(19.6f, 7.4f, 20.5f, 8.3f, 20.5f, 9.5f, false, 1.85f),
            L(20.5f, 17.0f, false, 1.85f),
            C(20.5f, 18.2f, 19.6f, 19.0f, 18.4f, 19.0f, false, 1.85f),
            L(5.6f, 19.0f, false, 1.85f),
            C(4.4f, 19.0f, 3.5f, 18.2f, 3.5f, 17.0f, false, 1.85f),
            Z(false, 1.85f),
        };
        break;

    case IconId::RotateCcw:
        // Counter-clockwise reset arrow arc
        def.commands = {
            M(4.8f, 11.5f, false, 1.85f),
            C(5.0f, 7.5f, 8.2f, 4.5f, 12.2f, 4.5f, false, 1.85f),
            C(16.3f, 4.5f, 19.5f, 7.8f, 19.5f, 12.0f, false, 1.85f),
            C(19.5f, 16.2f, 16.3f, 19.5f, 12.2f, 19.5f, false, 1.85f),
            C(9.3f, 19.5f, 6.8f, 17.9f, 5.6f, 15.5f, false, 1.85f),
            M(7.8f, 11.5f, false, 1.85f),
            L(4.7f, 11.8f, false, 1.85f),
            L(4.4f, 8.6f, false, 1.85f),
        };
        break;

    case IconId::Info:
        // Geometric info circle
        def.commands = {
            Circ(12.0f, 12.0f, 8.5f, false, 1.85f),
            Circ(12.0f, 8.4f, 1.0f, true, 0.0f),
            M(12.0f, 11.4f, false, 1.9f),
            L(12.0f, 16.4f, false, 1.9f),
        };
        break;

    case IconId::Terminal:
        // Rounded diagnostics console window with >_ prompt
        def.commands = {
            RRect(3.2f, 4.6f, 17.6f, 14.8f, 3.0f, false, 1.85f),
            M(7.2f, 9.4f, false, 1.85f),
            L(10.4f, 12.2f, false, 1.85f),
            L(7.2f, 15.0f, false, 1.85f),
            M(12.4f, 15.0f, false, 1.85f),
            L(16.8f, 15.0f, false, 1.85f),
        };
        break;

    case IconId::Search:
        // Clean magnifying glass
        def.commands = {
            Circ(11.0f, 11.0f, 6.4f, false, 1.85f),
            M(15.8f, 15.8f, false, 1.95f),
            L(20.0f, 20.0f, false, 1.95f),
        };
        break;

    case IconId::ChevronDown:
        // Rounded M3E dropdown chevron for Split Button secondary trigger
        def.commands = {
            M(6.5f, 9.5f, false, 2.0f),
            L(12.0f, 15.0f, false, 2.0f),
            L(17.5f, 9.5f, false, 2.0f),
        };
        break;

    case IconId::Heart:
        // Rounded M3E heart for health reminders
        def.commands = {
            M(12.0f, 19.6f, false, 1.85f),
            C(6.8f, 15.8f, 4.0f, 12.6f, 4.0f, 8.8f, false, 1.85f),
            C(4.0f, 6.2f, 6.0f, 4.5f, 8.3f, 4.5f, false, 1.85f),
            C(9.9f, 4.5f, 11.2f, 5.4f, 12.0f, 6.8f, false, 1.85f),
            C(12.8f, 5.4f, 14.1f, 4.5f, 15.7f, 4.5f, false, 1.85f),
            C(18.0f, 4.5f, 20.0f, 6.2f, 20.0f, 8.8f, false, 1.85f),
            C(20.0f, 12.6f, 17.2f, 15.8f, 12.0f, 19.6f, false, 1.85f),
            Z(false, 1.85f),
        };
        break;

    case IconId::Play:
        // Play triangle
        def.commands = {
            M(7.5f, 5.5f, true, 1.8f),
            L(18.5f, 12.0f, true, 1.8f),
            L(7.5f, 18.5f, true, 1.8f),
            Z(true, 1.8f),
        };
        break;

    case IconId::Pause:
        // Pause bars
        def.commands = {
            RRect(6.5f, 5.5f, 3.6f, 13.0f, 1.4f, true, 0.0f),
            RRect(13.9f, 5.5f, 3.6f, 13.0f, 1.4f, true, 0.0f),
        };
        break;

    case IconId::SkipBack:
        // Previous track
        def.commands = {
            M(6.0f, 6.0f, false, 2.0f), L(6.0f, 18.0f, false, 2.0f), M(18.0f, 6.2f, true, 1.8f),
            L(9.5f, 12.0f, true, 1.8f), L(18.0f, 17.8f, true, 1.8f), Z(true, 1.8f),
        };
        break;

    case IconId::SkipForward:
        // Next track
        def.commands = {
            M(18.0f, 6.0f, false, 2.0f), L(18.0f, 18.0f, false, 2.0f), M(6.0f, 6.2f, true, 1.8f),
            L(14.5f, 12.0f, true, 1.8f), L(6.0f, 17.8f, true, 1.8f),   Z(true, 1.8f),
        };
        break;
    }
    return def;
}

} // namespace

const IconDefinition& getIcon(IconId id) {
    static const std::array<IconDefinition, 55> kIcons = {
        buildIcon(IconId::BrandMark),    buildIcon(IconId::Overview),    buildIcon(IconId::Island),
        buildIcon(IconId::Widgets),      buildIcon(IconId::Palette),     buildIcon(IconId::Integrations),
        buildIcon(IconId::System),       buildIcon(IconId::Eye),         buildIcon(IconId::Pin),
        buildIcon(IconId::Fullscreen),   buildIcon(IconId::Sparkles),    buildIcon(IconId::Opacity),
        buildIcon(IconId::Width),        buildIcon(IconId::Radius),      buildIcon(IconId::FontSize),
        buildIcon(IconId::Dock),         buildIcon(IconId::Expand),      buildIcon(IconId::Sun),
        buildIcon(IconId::Moon),         buildIcon(IconId::Music),       buildIcon(IconId::Check),
        buildIcon(IconId::ChevronRight), buildIcon(IconId::Clock),       buildIcon(IconId::Calendar),
        buildIcon(IconId::Cpu),          buildIcon(IconId::CloudSun),    buildIcon(IconId::Plus),
        buildIcon(IconId::Trash),        buildIcon(IconId::Refresh),     buildIcon(IconId::Monitor),
        buildIcon(IconId::Lock),         buildIcon(IconId::EyeOff),      buildIcon(IconId::Droplet),
        buildIcon(IconId::Layers),       buildIcon(IconId::TypeFont),    buildIcon(IconId::Contrast),
        buildIcon(IconId::Bell),         buildIcon(IconId::BellOff),     buildIcon(IconId::Mail),
        buildIcon(IconId::Shield),       buildIcon(IconId::Inbox),       buildIcon(IconId::SparkGauge),
        buildIcon(IconId::Keyboard),     buildIcon(IconId::Download),    buildIcon(IconId::FolderOpen),
        buildIcon(IconId::RotateCcw),    buildIcon(IconId::Info),        buildIcon(IconId::Terminal),
        buildIcon(IconId::Search),       buildIcon(IconId::ChevronDown), buildIcon(IconId::Heart),
        buildIcon(IconId::Play),         buildIcon(IconId::Pause),       buildIcon(IconId::SkipBack),
        buildIcon(IconId::SkipForward),
    };
    return kIcons[static_cast<std::size_t>(id)];
}

} // namespace dotisle::cc
