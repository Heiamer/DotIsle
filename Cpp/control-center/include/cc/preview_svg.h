#pragma once

#include "cc/layout.h"
#include "cc/state.h"
#include "cc/theme.h"

#include <string>

namespace dotisle::cc {

// Renders a pixel-accurate ColorOS 17 SVG directly from the Meta Yoga LayoutTree,
// ColorOS 17 ThemeTokens, shared G2 squircle geometry, and custom vector icons.
[[nodiscard]] std::string renderControlCenterSvg(const ControlCenterState& state, const LayoutTree& tree,
                                                 const ThemeTokens& theme, const std::string& fontDirUri = {});

} // namespace dotisle::cc
