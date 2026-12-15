#pragma once
#include "store.h"
#include <set>

namespace island {
struct PluginView {
    std::vector<PluginBlock> blocks;
    bool operator==(const PluginView&) const = default;
};
struct PluginInfo {
    std::wstring id, name, version, description, path;
    bool enabled = true;
    std::wstring error;
    PluginView island, overview, desktop;
    bool operator==(const PluginInfo&) const = default;
};

class Plugins {
public:
    void load(const Path& directory);
    void install(const Object& value, const Object& response);
    void enable(const Object& value, const Object& response);
    void remove(const Object& value, const Object& response);
    bool poll(ULONGLONG now);
    Array list() const;
    const std::vector<PluginInfo>& entries() const { return plugins; }
    const PluginInfo* find(View id) const;
    const std::wstring& lastError() const { return pluginError; }
private:
    struct Stored {
        std::wstring id, path;
        bool enabled = true;
    };
    Path directory, store;
    std::vector<Stored> stored;
    std::vector<PluginInfo> plugins;
    std::wstring pluginError;
    ULONGLONG lastRefresh = 0;
    void saveStore() const;
    bool reloadAll();
    static PluginInfo parsePlugin(const std::wstring& expectedId, const std::wstring& path, bool enabled);
    static Array blocksArray(const PluginView& view);
};
}
