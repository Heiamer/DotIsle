#pragma once

#include <cstdint>
#include <filesystem>
#include <optional>
#include <string>
#include <vector>

namespace island::plugin_cards {

inline constexpr int kSupportedSchemaVersion = 1;
inline constexpr std::size_t kMaxManifestBytes = 32 * 1024;
inline constexpr std::size_t kMaxStateBytes = 64 * 1024;
inline constexpr std::size_t kMaxCardsLimit = 16;
inline constexpr std::size_t kMaxLinesPerCard = 4;
inline constexpr std::size_t kMaxIdLength = 64;
inline constexpr std::size_t kMaxNameLength = 48;
inline constexpr std::size_t kMaxVersionLength = 32;
inline constexpr std::size_t kMaxTitleLength = 64;
inline constexpr std::size_t kMaxSubtitleLength = 128;
inline constexpr std::size_t kMaxLineLength = 120;
inline constexpr std::size_t kMaxDirectoryLength = 512;

struct Config {
    bool enabled = true;
    std::string directory;
    int maxCards = 8;
    int refreshIntervalMs = 2000;

    bool operator==(const Config&) const = default;
};

struct Manifest {
    int schemaVersion = 0;
    std::string id;
    std::string name;
    std::string version;
    std::string description;
    std::string dataFile = "state.json";
    std::string cardTitle;
    std::string cardSubtitle;
    std::string accentColor;
    std::string icon;
    int maxLines = 2;

    bool operator==(const Manifest&) const = default;
};

struct Card {
    std::string pluginId;
    std::string pluginName;
    std::string version;
    std::string title;
    std::string subtitle;
    std::string value;
    std::string detail;
    std::vector<std::string> lines;
    std::string accentColor;
    std::string icon;
    std::optional<double> progress;

    bool operator==(const Card&) const = default;
};

struct Diagnostic {
    std::string pluginId;
    std::string code;
    std::string message;

    bool operator==(const Diagnostic&) const = default;
};

struct ScanResult {
    std::vector<Card> cards;
    std::vector<Diagnostic> diagnostics;
    std::size_t discoveredPlugins = 0;
    std::size_t validPlugins = 0;
    std::size_t rejectedPlugins = 0;
};

bool isValidPluginId(const std::string& id);
bool isValidRelativeDataFile(const std::string& filename);
bool isSafeDirectoryPath(const std::string& path);
bool isValidHexColor(const std::string& color);
bool isAllowedIcon(const std::string& icon);
std::filesystem::path utf8ToPath(const std::string& utf8);
std::string pathToUtf8(const std::filesystem::path& path);

Config sanitizeConfig(const Config& raw);

bool parseManifestJson(const std::string& jsonText, const std::string& expectedDirId, Manifest& out, Diagnostic& errorOut);
bool parseStateJson(const std::string& jsonText, const Manifest& manifest, Card& out, Diagnostic& errorOut);

ScanResult scanPluginDirectory(const std::filesystem::path& rootDir, const Config& config);

class Registry {
public:
    void configure(const std::filesystem::path& defaultRoot, const Config& config);
    bool refresh(std::uint64_t nowMs, bool force = false);

    const Config& config() const { return config_; }
    const ScanResult& lastResult() const { return lastResult_; }
    const std::filesystem::path& activeRoot() const { return activeRoot_; }

private:
    std::filesystem::path defaultRoot_;
    std::filesystem::path activeRoot_;
    Config config_;
    ScanResult lastResult_;
    std::uint64_t nextRefreshMs_ = 0;
};

} // namespace island::plugin_cards
