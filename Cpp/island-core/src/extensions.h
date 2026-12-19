#pragma once
#include "store.h"
#include <map>

namespace island {
// All mutations and reloads live on the native model thread.
class Extensions {
public:
    struct FileStamp {
        bool exists = false;
        std::filesystem::file_time_type writeTime{};
        uintmax_t size = 0;
        bool operator==(const FileStamp&) const = default;
    };
    struct PluginTarget {
        Text id;
        Path path;
        FileStamp manifestStamp;
        FileStamp stateStamp;
        bool hasStamp = false;
        bool operator==(const PluginTarget&) const = default;
    };
    struct PluginPollResult {
        Text id;
        Path path;
        Text name, version, description, error;
        Text viewsJson;
        FileStamp manifestStamp;
        FileStamp stateStamp;
    };

    void load(const Path& directory);
    bool expireDisplays(ULONGLONG now);
    bool refresh(ULONGLONG now);
    void change(View command, const Object& value, const Object& response);
    void display(View command, const Object& value, const Object& response);
    void snapshot(const Object& state) const;
    void appendComponents(std::vector<Text>& components) const;
    bool present(View component, Activity& card) const;
    Object action(View pluginId, View surface, View actionId) const;
    void recordAction(View pluginId, View surface, View actionId, const IJsonValue& value);
    Text displayLink(View id) const;
    void chooseDisplay(const Object& value, const Object& response);
    std::vector<PluginTarget> enabledTargets() const;
    bool applyPollResults(const std::vector<PluginPollResult>& results);
    static bool pollPlugin(const PluginTarget& target, FileStamp& manifestStamp, FileStamp& stateStamp, bool& hasStamp,
                           PluginPollResult& out);
    uint64_t readCount() const { return fileReads; }

private:
    struct Plugin {
        Text id, name, version, description, error;
        Path path;
        bool enabled = true;
        Object views;
        FileStamp manifestStamp, stateStamp;
        bool hasStamp = false;
        bool read(bool force = false, uint64_t* counter = nullptr);
    };
    struct Display {
        Text title, detail, icon, link;
        std::vector<Text> options;
        float progress = -1.f;
        bool indeterminate = false;
        ULONGLONG expires = 0;
    };
    Path registry;
    Text registryError;
    std::map<Text, Plugin> plugins;
    std::map<Text, Display> items;
    Array pluginSnapshot, displaySnapshot, actionEvents, displayEvents;
    unsigned actionSequence = 0, displaySequence = 0;
    ULONGLONG nextRead = 0;
    uint64_t fileReads = 0;
    void rebuildPlugins();
    void rebuildDisplays(ULONGLONG now);
};
} // namespace island
