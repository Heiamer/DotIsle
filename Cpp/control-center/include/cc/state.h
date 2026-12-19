#pragma once

#include "cc/ipc_client.h"
#include "cc/settings_store.h"
#include "cc/theme.h"

#include <string>

namespace dotisle::cc {

enum class PageId {
    Overview = 0,
    IslandCore = 1,
    Widgets = 2,
    Appearance = 3,
    Integrations = 4,
    System = 5,
};

struct ControlCenterState {
    PageId activePage = PageId::Overview;
    ThemeMode themeMode = ThemeMode::Light;
    SettingsStore store{};
    IslandLiveSnapshot live{};

    // Interactive UI state
    std::string hoveredId;
    std::string pressedId;
    std::string focusedId;
    std::string draggingSliderId;
    float scrollOffsetY = 0.0f;
    float maxScrollY = 0.0f;
    float viewportWidth = 1200.0f;
    float viewportHeight = 780.0f;
};

} // namespace dotisle::cc
