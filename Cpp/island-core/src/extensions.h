#pragma once
#include "store.h"
#include <map>

namespace island {
// All mutations and reloads live on the native model thread.
class Extensions {
public:
    void load(const Path& directory);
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

private:
    struct Plugin {
        Text id, name, version, description, error;
        Path path;
        bool enabled = true;
        Object views;
        bool read();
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
    void rebuildPlugins();
    void rebuildDisplays(ULONGLONG now);
};
} // namespace island
