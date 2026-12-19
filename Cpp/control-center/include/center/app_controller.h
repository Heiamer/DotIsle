#pragma once
#include "center/ipc_protocol.h"
#include "center/settings_model.h"
#include "center/theme.h"
#include "center/ui_primitives.h"
#include <cstdint>
#include <filesystem>
#include <functional>
#include <string>

namespace dotisle::center {

enum class NavPage : uint8_t {
    Overview = 0,
    IslandSettings = 1,
    Widgets = 2,
    Appearance = 3,
    Integrations = 4,
    SystemUpdates = 5,
};

[[nodiscard]] NavPage parseNavPage(std::string_view name) noexcept;
[[nodiscard]] std::string_view navPageToString(NavPage page) noexcept;

// Transport callback abstraction so AppController works both with the real Windows
// overlapped Named Pipe client and with deterministic unit-test mocks.
struct CommandSink {
    std::function<void(std::string_view command, const json::Value& value)> sendCommand;
    std::function<void()> requestRefresh;
};

class AppController {
public:
    AppController();

    void setDataDirectory(std::filesystem::path dataDir);
    void setCommandSink(CommandSink sink) { sink_ = std::move(sink); }
    void setSystemDark(bool dark);
    void setThemeMode(ThemeMode mode);
    void toggleDarkLight();

    void navigate(NavPage page);
    [[nodiscard]] NavPage currentPage() const noexcept { return currentPage_; }

    // Apply a fresh IPC snapshot from Cpp/island-core.
    void applySnapshot(const IslandSnapshot& snapshot);

    // Load local settings.json (used at startup and when island-core is offline).
    void loadLocalSettings();

    // Mutate a setting locally, persist offline fallback if needed, and push via IPC.
    void updateSetting(std::string_view key, const json::Value& value);
    void dispatchAction(std::string_view command, const json::Value& value = nullptr);

    // Rebuild the Yoga widget tree and compute layout for viewport (w, h).
    void rebuildAndLayout(float viewportWidth, float viewportHeight);

    [[nodiscard]] const Theme& theme() const noexcept { return theme_; }
    [[nodiscard]] const IslandSnapshot& snapshot() const noexcept { return snapshot_; }
    [[nodiscard]] const IslandSettings& settings() const noexcept { return settings_; }
    [[nodiscard]] UiTree& uiTree() noexcept { return tree_; }
    [[nodiscard]] const UiTree& uiTree() const noexcept { return tree_; }
    [[nodiscard]] bool isDarkActive() const noexcept { return theme_.isDark; }
    [[nodiscard]] const std::string& statusBanner() const noexcept { return statusBanner_; }

private:
    void refreshTheme();
    void buildSidebar(const std::shared_ptr<Widget>& root);
    void buildOverviewPage(const std::shared_ptr<Widget>& content);
    void buildIslandSettingsPage(const std::shared_ptr<Widget>& content);
    void buildPlaceholderPage(
        const std::shared_ptr<Widget>& content,
        std::string_view pageTitle,
        std::string_view pageSubtitle,
        std::string_view phaseLabel,
        std::string_view summary,
        const std::vector<std::string>& roadmapItems);

    std::filesystem::path dataDir_;
    CommandSink sink_;

    NavPage currentPage_ = NavPage::Overview;
    bool systemDark_ = false;
    Theme theme_;
    IslandSnapshot snapshot_;
    IslandSettings settings_;
    json::Object preservedSettings_;
    std::string statusBanner_;

    UiTree tree_;
    float lastViewportW_ = 1040.f;
    float lastViewportH_ = 700.f;
};

} // namespace dotisle::center
