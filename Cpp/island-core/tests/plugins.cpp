#include "model.h"
#include "plugins.h"
#include "store.h"
#include <cstdio>
#include <cstdlib>
#include <filesystem>
#include <fstream>
#include <stdexcept>
#include <string>

using namespace island;

static void expect(bool condition, const char* message) {
    if (!condition) throw std::runtime_error(message);
}

static void printWideError(const wchar_t* message) {
    auto length = WideCharToMultiByte(CP_UTF8, 0, message, -1, nullptr, 0, nullptr, nullptr);
    if (length <= 0) {
        std::fprintf(stderr, "native error\n");
        return;
    }
    std::string utf8(static_cast<size_t>(length), '\0');
    WideCharToMultiByte(CP_UTF8, 0, message, -1, utf8.data(), length, nullptr, nullptr);
    std::fprintf(stderr, "%s\n", utf8.c_str());
}

template<class F>
static void expectThrows(F&& action, const char* message) {
    try {
        action();
    } catch (const wchar_t*) {
        return;
    } catch (const std::exception&) {
        return;
    }
    throw std::runtime_error(message);
}

static Path tempRoot(const wchar_t* name) {
    wchar_t base[MAX_PATH]{};
    GetTempPathW(ARRAYSIZE(base), base);
    auto root = Path(base) / (std::wstring(L"dotisle-plugin-test-") + name + L"-" +
        std::to_wstring(GetCurrentProcessId()) + L"-" + std::to_wstring(GetTickCount64()));
    std::error_code ec;
    std::filesystem::remove_all(root, ec);
    std::filesystem::create_directories(root, ec);
    return root;
}

static void writeBytes(const Path& path, const std::string& bytes) {
    std::error_code ec;
    if (path.has_parent_path()) std::filesystem::create_directories(path.parent_path(), ec);
    std::ofstream stream(path, std::ios::binary | std::ios::trunc);
    if (!stream) throw std::runtime_error("cannot write test file");
    stream.write(bytes.data(), static_cast<std::streamsize>(bytes.size()));
}

static std::string manifestJson(const std::string& id, const std::string& views) {
    return "{\"apiVersion\":1,\"id\":\"" + id + "\",\"name\":\"Demo\",\"version\":\"1.0.0\","
           "\"description\":\"Test plugin\",\"views\":" + views + "}";
}

static Path makePlugin(const Path& root, const std::string& folder, const std::string& manifest,
                       const std::string& state = "") {
    auto dir = root / folder;
    writeBytes(dir / L"manifest.json", manifest);
    if (!state.empty()) writeBytes(dir / L"state.json", state);
    return dir;
}

static Object installPlugin(Plugins& plugins, const Path& dir) {
    Object value, response;
    value.SetNamedValue(L"path", str(dir.wstring()));
    plugins.install(value, response);
    return response;
}

static std::string blocks(const std::string& one, size_t count) {
    std::string list = "[";
    for (size_t index = 0; index < count; ++index) {
        if (index) list += ",";
        list += one;
    }
    return list + "]";
}

static void checkValidation() {
    auto root = tempRoot(L"validation");
    auto data = root / L"data";
    auto pluginsRoot = root / L"plugins";
    const std::string text = R"({"kind":"text","text":"Hello"})";
    const std::string metric = R"({"kind":"metric","text":"42","label":"Count"})";

    {
        Plugins plugins;
        plugins.load(data);
        auto dir = makePlugin(pluginsRoot, "too-big-manifest",
            manifestJson("too.big", "{\"island\":" + blocks(text, 1) + "}") + std::string(70000, ' '));
        expectThrows([&] { installPlugin(plugins, dir); }, "oversized manifest accepted");
        expect(plugins.entries().empty(), "oversized manifest was stored");
    }
    {
        Plugins plugins;
        plugins.load(data);
        auto dir = makePlugin(pluginsRoot, "too-many-blocks",
            manifestJson("too.many", "{\"island\":" + blocks(text, 9) + "}"));
        expectThrows([&] { installPlugin(plugins, dir); }, "nine blocks accepted");
    }
    {
        Plugins plugins;
        plugins.load(data);
        auto dir = makePlugin(pluginsRoot, "too-tall",
            manifestJson("too.tall", "{\"island\":" + blocks(text, 6) + "}"));
        auto manifest = manifestJson("too.tall", "{\"island\":[" + blocks(text, 6).substr(1, blocks(text, 6).size() - 2) + "," +
            blocks(metric, 2).substr(1, blocks(metric, 2).size() - 2) + "]}");
        writeBytes(dir / L"manifest.json", manifest);
        expectThrows([&] { installPlugin(plugins, dir); }, "280 DIP view accepted");
    }
    {
        Plugins plugins;
        plugins.load(data);
        auto dir = makePlugin(pluginsRoot, "height-boundary",
            manifestJson("height.ok", "{\"island\":" + blocks(text, 7).substr(0, blocks(text, 7).size() - 1) + "," + metric + "]}"));
        installPlugin(plugins, dir);
        expect(plugins.entries().size() == 1 && plugins.entries()[0].error.empty(), "252 DIP eight-block view rejected");
    }
    {
        Plugins plugins;
        plugins.load(data);
        auto dir = makePlugin(pluginsRoot, "long-text",
            manifestJson("long.text", "{\"island\":" + blocks(R"({"kind":"text","text":")" + std::string(161, 'a') + R"("})", 1) + "}"));
        expectThrows([&] { installPlugin(plugins, dir); }, "161 character text accepted");
    }
    {
        Plugins plugins;
        plugins.load(data);
        auto dir = makePlugin(pluginsRoot, "long-label",
            manifestJson("long.label", "{\"island\":" + blocks(R"({"kind":"metric","text":"1","label":")" + std::string(41, 'a') + R"("})", 1) + "}"));
        expectThrows([&] { installPlugin(plugins, dir); }, "41 character label accepted");
    }
    {
        Plugins plugins;
        plugins.load(data);
        auto dir = makePlugin(pluginsRoot, "bad-bind",
            manifestJson("bad.bind", "{\"island\":" + blocks(R"({"kind":"text","bind":"weather[0]"})", 1) + "}"));
        expectThrows([&] { installPlugin(plugins, dir); }, "expression bind accepted");
    }
    {
        Plugins plugins;
        plugins.load(data);
        auto dir = makePlugin(pluginsRoot, "bad-version",
            R"({"apiVersion":2,"id":"bad.version","name":"Demo","version":"1","views":{"island":[{"kind":"text","text":"Hi"}]}})");
        expectThrows([&] { installPlugin(plugins, dir); }, "apiVersion 2 accepted");
    }
    {
        Plugins plugins;
        plugins.load(data);
        auto dir = makePlugin(pluginsRoot, "unknown-surface",
            manifestJson("unknown.surface", R"({"island":[{"kind":"text","text":"Hi"}],"bogus":[{"kind":"text","text":"Hi"}]})"));
        expectThrows([&] { installPlugin(plugins, dir); }, "unknown surface accepted");
    }
    {
        Plugins plugins;
        plugins.load(data);
        auto dir = makePlugin(pluginsRoot, "empty-views", manifestJson("empty.views", "{}"));
        expectThrows([&] { installPlugin(plugins, dir); }, "empty views accepted");
    }
    {
        Plugins plugins;
        plugins.load(data);
        auto dir = makePlugin(pluginsRoot, "bad-id",
            manifestJson(".bad", "{\"island\":[{\"kind\":\"text\",\"text\":\"Hi\"}]}"));
        expectThrows([&] { installPlugin(plugins, dir); }, "invalid plugin id accepted");
    }
    {
        Plugins plugins;
        plugins.load(data);
        auto dir = makePlugin(pluginsRoot, "too-big-state",
            manifestJson("too.big.state", "{\"island\":[{\"kind\":\"text\",\"text\":\"Hi\"}]}"),
            "{\"padding\":\"" + std::string(140000, 'x') + "\"}");
        expectThrows([&] { installPlugin(plugins, dir); }, "oversized state accepted");
    }
    {
        Plugins plugins;
        plugins.load(data);
        auto dir = makePlugin(pluginsRoot, "array-state",
            manifestJson("array.state", "{\"island\":[{\"kind\":\"text\",\"text\":\"Hi\"}]}"), "[]");
        expectThrows([&] { installPlugin(plugins, dir); }, "array state accepted");
    }
    {
        Plugins plugins;
        plugins.load(data);
        auto dir = makePlugin(pluginsRoot, "missing-manifest", "");
        std::filesystem::remove(dir / L"manifest.json");
        expectThrows([&] { installPlugin(plugins, dir); }, "missing manifest accepted");
    }
    {
        Plugins plugins;
        plugins.load(data);
        auto dir = makePlugin(pluginsRoot, "duplicate",
            manifestJson("duplicate.id", "{\"island\":[{\"kind\":\"text\",\"text\":\"Hi\"}]}"));
        installPlugin(plugins, dir);
        auto count = plugins.entries().size();
        expectThrows([&] { installPlugin(plugins, dir); }, "duplicate plugin id accepted");
        expect(plugins.entries().size() == count, "duplicate install changed stored plugins");
    }
    {
        Plugins plugins;
        plugins.load(data);
        Object value, response;
        value.SetNamedValue(L"path", str(L"relative\\plugin"));
        expectThrows([&] { plugins.install(value, response); }, "relative plugin path accepted");
    }
    std::error_code ec;
    std::filesystem::remove_all(root, ec);
}

static void checkLifecycle() {
    auto root = tempRoot(L"lifecycle");
    auto data = root / L"data";
    auto pluginsRoot = root / L"plugins";
    const std::string manifest = manifestJson("com.example.weather", R"({"island":[
        {"kind":"text","bind":"weather.temperature"},
        {"kind":"text","bind":"flag"},
        {"kind":"text","bind":"weird"},
        {"kind":"text","bind":"missing"},
        {"kind":"text","bind":"absent.deep"},
        {"kind":"progress","label":"Ratio","bind":"ratio"},
        {"kind":"progress","label":"Static","value":0.4},
        {"kind":"progress","label":"RatioText","bind":"ratioText"}
    ],"overview":[{"kind":"text","text":"Overview"}],"desktop":[{"kind":"metric","bind":"counter","label":"Count"}]})");
    const std::string state = R"({"weather":{"temperature":23.5},"flag":true,"weird":"bad\u0007text","ratio":1.5,"ratioText":"0.25","counter":7})";
    auto dir = makePlugin(pluginsRoot, "weather", manifest, state);
    auto otherDir = makePlugin(pluginsRoot, "other",
        manifestJson("other.plugin", R"({"island":[{"kind":"text","text":"Other"}]})"));

    Plugins plugins;
    plugins.load(data);
    auto response = installPlugin(plugins, dir);
    expect(field(response, L"message") == L"插件已安装", "install response message");
    expect(response.GetNamedArray(L"plugins").Size() == 1, "install response plugins");
    auto& entries = plugins.entries();
    expect(entries.size() == 1 && entries[0].id == L"com.example.weather", "installed plugin identity");
    expect(entries[0].name == L"Demo" && entries[0].version == L"1.0.0" && entries[0].description == L"Test plugin", "manifest metadata");
    expect(entries[0].error.empty() && entries[0].enabled, "installed plugin state");
    const auto& island = entries[0].island.blocks;
    expect(island.size() == 8, "eight blocks resolved");
    expect(island[0].text == L"23.5", "number binding format");
    expect(island[1].text == L"true", "boolean binding format");
    expect(island[2].text == L"badtext", "control characters not stripped from state");
    expect(island[3].text == L"—" && island[4].text == L"—", "missing bind fallback");
    expect(island[5].kind == L"progress" && island[5].label == L"Ratio" && island[5].value == 1.0, "progress upper clamp");
    expect(island[6].value == 0.4 && island[6].label == L"Static", "progress manifest fallback");
    expect(island[7].value == 0.25 && island[7].label == L"RatioText", "progress string binding");
    expect(entries[0].overview.blocks.size() == 1 && entries[0].overview.blocks[0].text == L"Overview", "overview blocks");
    expect(entries[0].desktop.blocks.size() == 1 && entries[0].desktop.blocks[0].text == L"7" &&
        entries[0].desktop.blocks[0].label == L"Count", "desktop blocks");

    auto listed = plugins.list();
    expect(listed.Size() == 1, "plugin list size");
    auto item = listed.GetObjectAt(0);
    expect(field(item, L"id") == L"com.example.weather" && field(item, L"error").empty() && item.GetNamedBoolean(L"enabled"), "list fields");
    auto views = item.GetNamedObject(L"views");
    expect(views.GetNamedArray(L"island").Size() == 8 && views.GetNamedArray(L"overview").Size() == 1 &&
        views.GetNamedArray(L"desktop").Size() == 1, "list views");

    Plugins persisted;
    persisted.load(data);
    expect(persisted.entries().size() == 1 && persisted.entries()[0].id == L"com.example.weather", "plugins.json persistence");

    auto now = GetTickCount64();
    writeBytes(dir / L"state.json", R"({"weather":{"temperature":23.5},"flag":true,"weird":"ok","ratio":-2,"ratioText":"0.25","counter":99})");
    expect(plugins.poll(now + 1500), "state refresh not detected");
    expect(plugins.entries()[0].desktop.blocks[0].text == L"99", "state refresh value");
    expect(plugins.entries()[0].island.blocks[5].value == 0.0, "progress lower clamp");
    writeBytes(dir / L"state.json", R"({"weather":{"temperature":23.5},"flag":true,"weird":"ok","ratio":0.5,"ratioText":"0.25","counter":100})");
    expect(!plugins.poll(now + 1700), "refresh faster than once per second");
    expect(plugins.poll(now + 2500), "second refresh missing");
    expect(plugins.entries()[0].island.blocks[5].value == 0.5, "second state refresh");

    installPlugin(plugins, otherDir);
    expect(plugins.entries().size() == 2, "second plugin install");
    writeBytes(dir / L"manifest.json", "{broken");
    expect(plugins.poll(now + 4000), "broken manifest not detected");
    expect(!plugins.entries()[0].error.empty() && plugins.entries()[0].island.blocks.empty(), "broken manifest error state");
    expect(plugins.entries()[1].error.empty() && plugins.entries()[1].island.blocks.size() == 1, "broken plugin affected another plugin");
    auto errored = plugins.list().GetObjectAt(0);
    expect(!field(errored, L"error").empty(), "error exposed in list");
    writeBytes(dir / L"manifest.json", manifest);
    expect(plugins.poll(now + 5000), "manifest recovery not detected");
    expect(plugins.entries()[0].error.empty() && plugins.entries()[0].island.blocks.size() == 8, "manifest did not recover");

    writeBytes(dir / L"state.json", "[]");
    expect(plugins.poll(now + 6000), "broken state not detected");
    expect(!plugins.entries()[0].error.empty(), "broken state error missing");
    writeBytes(dir / L"state.json", state);
    expect(plugins.poll(now + 7000), "state recovery not detected");
    expect(plugins.entries()[0].error.empty() && plugins.entries()[0].island.blocks[0].text == L"23.5", "state did not recover");

    Object enableValue, enableResponse;
    enableValue.SetNamedValue(L"id", str(L"com.example.weather"));
    enableValue.SetNamedValue(L"enabled", flag(false));
    plugins.enable(enableValue, enableResponse);
    expect(!plugins.entries()[0].enabled, "plugin not disabled");
    Plugins disabled;
    disabled.load(data);
    expect(disabled.entries().size() == 2 && !disabled.entries()[0].enabled, "disabled state not persisted");
    enableValue.SetNamedValue(L"enabled", flag(true));
    disabled.enable(enableValue, enableResponse);
    expect(disabled.entries()[0].enabled, "plugin not re-enabled");

    Object missingEnable, missingResponse;
    missingEnable.SetNamedValue(L"id", str(L"com.example.weather"));
    expectThrows([&] { disabled.enable(missingEnable, missingResponse); }, "missing enabled parameter accepted");
    Object unknownEnable;
    unknownEnable.SetNamedValue(L"id", str(L"missing.plugin"));
    unknownEnable.SetNamedValue(L"enabled", flag(false));
    expectThrows([&] { disabled.enable(unknownEnable, missingResponse); }, "unknown plugin enable accepted");

    Object removeValue, removeResponse;
    removeValue.SetNamedValue(L"id", str(L"com.example.weather"));
    disabled.remove(removeValue, removeResponse);
    expect(disabled.entries().size() == 1 && disabled.entries()[0].id == L"other.plugin", "plugin removal");
    expect(std::filesystem::is_directory(dir), "remove deleted the user plugin directory");
    disabled.remove(removeValue, removeResponse);
    expect(disabled.entries().size() == 1, "idempotent removal");
    Plugins afterRemove;
    afterRemove.load(data);
    expect(afterRemove.entries().size() == 1 && afterRemove.entries()[0].id == L"other.plugin", "removal not persisted");

    std::error_code ec;
    std::filesystem::remove_all(root, ec);
}

static void checkLimits() {
    auto root = tempRoot(L"limits");
    auto data = root / L"data";
    auto pluginsRoot = root / L"plugins";
    Plugins plugins;
    plugins.load(data);
    for (int index = 0; index < 32; ++index) {
        auto id = "plugin." + std::to_string(index);
        auto dir = makePlugin(pluginsRoot, id, manifestJson(id, R"({"island":[{"kind":"text","text":"Hi"}]})"));
        installPlugin(plugins, dir);
    }
    expect(plugins.entries().size() == 32, "32 plugins not accepted");
    auto extra = makePlugin(pluginsRoot, "plugin.extra", manifestJson("plugin.extra", R"({"island":[{"kind":"text","text":"Hi"}]})"));
    expectThrows([&] { installPlugin(plugins, extra); }, "33rd plugin accepted");
    Plugins reloaded;
    reloaded.load(data);
    expect(reloaded.entries().size() == 32, "32 plugins not persisted");
    std::error_code ec;
    std::filesystem::remove_all(root, ec);
}

static void checkModel() {
    auto root = tempRoot(L"model");
    auto data = root / L"data";
    auto pluginsRoot = root / L"plugins";
    auto dir = makePlugin(pluginsRoot, "hello", manifestJson("hello", R"({
        "island":[{"kind":"text","text":"Hello Island"}],
        "overview":[{"kind":"metric","bind":"value","label":"Count"}],
        "desktop":[{"kind":"progress","label":"Progress","bind":"progress"}]
    })"), R"({"value":42,"progress":0.5})");
    _wputenv_s(L"DOTISLE_TEST_STORE", L"1");
    Settings server;
    server.name = L"LyricIsland.Settings.test.cpp.plugins";
    server.data = data.wstring();
    server.inputReady.value = CreateEventW(nullptr, FALSE, FALSE, nullptr);
    server.wake.value = CreateEventW(nullptr, FALSE, FALSE, nullptr);
    auto host = CreateWindowExW(0, L"STATIC", L"", 0, 0, 0, 0, 0, HWND_MESSAGE, nullptr, GetModuleHandleW(nullptr), nullptr);
    expect(host != nullptr, "plugin test host window");
    Model model(server, host);
    Object response;
    Object installValue;
    installValue.SetNamedValue(L"path", str(dir.wstring()));
    model.dispatch(L"pluginInstall", installValue, response);
    Object state;
    model.snapshot(state);
    expect(state.GetNamedArray(L"plugins").Size() == 1, "model snapshot plugins");
    auto components = state.GetNamedArray(L"components");
    bool hasPlugin = false;
    for (auto component : components) if (component.GetString() == L"plugin:hello") hasPlugin = true;
    expect(hasPlugin, "plugin component missing from island modules");

    model.dispatch(L"islandSelect", str(L"plugin:hello"), response);
    auto activity = server.activity.load();
    expect(activity && activity->card == Card::plugin && activity->id == L"hello" &&
        activity->title == L"Demo" && activity->pluginBlocks.size() == 1 &&
        activity->pluginBlocks[0].text == L"Hello Island", "plugin island activity");
    expect(activity->value == L"Hello Island", "plugin island compact value");

    model.dispatch(L"expand", Object{}, response);
    expect(server.tier.load() == 2 && response.GetNamedBoolean(L"expanded"), "expand command");
    model.dispatch(L"collapse", Object{}, response);
    expect(server.tier.load() == 0 && !response.GetNamedBoolean(L"expanded"), "collapse command");

    Object overviewValue;
    overviewValue.SetNamedValue(L"kind", str(L"note"));
    Object noteConfig;
    noteConfig.SetNamedValue(L"text", str(L"note text"));
    overviewValue.SetNamedValue(L"config", noteConfig);
    model.dispatch(L"overviewWidgetSet", overviewValue, response);
    model.snapshot(state);
    auto overview = state.GetNamedArray(L"overviewWidgets");
    expect(overview.Size() == 1 && field(overview.GetObjectAt(0), L"kind") == L"note" &&
        field(overview.GetObjectAt(0).GetNamedObject(L"config"), L"text") == L"note text", "overview widget save");
    Object removeValue;
    removeValue.SetNamedValue(L"kind", str(L"note"));
    model.dispatch(L"overviewWidgetRemove", removeValue, response);
    model.snapshot(state);
    expect(state.GetNamedArray(L"overviewWidgets").Size() == 0, "overview widget removal");

    Object launcherValue;
    launcherValue.SetNamedValue(L"kind", str(L"launcher"));
    Object launcherConfig;
    launcherConfig.SetNamedValue(L"title", str(L"Docs"));
    launcherConfig.SetNamedValue(L"target", str(L"https://example.com"));
    launcherValue.SetNamedValue(L"config", launcherConfig);
    model.dispatch(L"overviewWidgetSet", launcherValue, response);
    Object launchValue;
    launchValue.SetNamedValue(L"id", str(L"overview-launcher"));
    model.dispatch(L"widgetLaunch", launchValue, response);
    expect(response.GetNamedBoolean(L"skippedForTest"), "overview launcher widget launch");
    Object removeLauncher;
    removeLauncher.SetNamedValue(L"kind", str(L"launcher"));
    model.dispatch(L"overviewWidgetRemove", removeLauncher, response);
    model.snapshot(state);
    expect(state.GetNamedArray(L"overviewWidgets").Size() == 0, "launcher removal");

    Object widgetValue;
    widgetValue.SetNamedValue(L"kind", str(L"plugin"));
    widgetValue.SetNamedValue(L"size", str(L"large"));
    Object widgetConfig;
    widgetConfig.SetNamedValue(L"pluginId", str(L"hello"));
    widgetConfig.SetNamedValue(L"title", str(L"Hello Widget"));
    widgetValue.SetNamedValue(L"config", widgetConfig);
    model.dispatch(L"widgetAdd", widgetValue, response);
    expect(!field(response, L"id").empty(), "plugin desktop widget add");
    model.snapshot(state);
    expect(state.GetNamedArray(L"desktopWidgets").Size() == 1, "plugin desktop widget snapshot");

    Object disableValue;
    disableValue.SetNamedValue(L"key", str(L"WidgetSystemEnabled"));
    disableValue.SetNamedValue(L"value", flag(false));
    model.dispatch(L"update", disableValue, response);
    model.snapshot(state);
    expect(state.GetNamedArray(L"desktopWidgets").Size() == 0, "desktop widgets exposed while extension disabled");
    expectThrows([&] { model.dispatch(L"widgetAdd", widgetValue, response); }, "widget add accepted while extension disabled");
    disableValue.SetNamedValue(L"value", flag(true));
    model.dispatch(L"update", disableValue, response);
    model.snapshot(state);
    expect(state.GetNamedArray(L"desktopWidgets").Size() == 1, "desktop widgets not restored");

    Object templateValue;
    templateValue.SetNamedValue(L"name", str(L"Test Flow"));
    auto stages = Array::Parse(LR"([{"name":"Focus","seconds":60},{"name":"Rest","seconds":120}])");
    templateValue.SetNamedValue(L"stages", stages);
    model.dispatch(L"workflowTemplateSave", templateValue, response);
    auto templateId = field(response, L"id");
    expect(!templateId.empty(), "workflow template save");
    Object deleteTemplateValue;
    deleteTemplateValue.SetNamedValue(L"id", str(templateId));
    model.dispatch(L"workflowTemplateDelete", deleteTemplateValue, response);
    model.snapshot(state);
    expect(state.GetNamedArray(L"templates").Size() == 0, "workflow template delete by object");
    model.dispatch(L"workflowTemplateSave", templateValue, response);
    templateId = field(response, L"id");
    model.dispatch(L"workflowTemplateDelete", str(templateId), response);
    model.snapshot(state);
    expect(state.GetNamedArray(L"templates").Size() == 0, "workflow template delete by string");

    DestroyWindow(host);
    _wputenv_s(L"DOTISLE_TEST_STORE", L"");
    std::error_code ec;
    std::filesystem::remove_all(root, ec);
}

static void checkHelloExample() {
    auto root = tempRoot(L"hello");
    auto data = root / L"data";
    auto hello = Path(L"" DOTISLE_HELLO_PLUGIN_DIR);
    expect(std::filesystem::exists(hello / L"manifest.json"), "examples/plugins/hello manifest missing");
    _wputenv_s(L"DOTISLE_TEST_STORE", L"1");
    Settings server;
    server.name = L"LyricIsland.Settings.test.cpp.hello";
    server.data = data.wstring();
    server.inputReady.value = CreateEventW(nullptr, FALSE, FALSE, nullptr);
    server.wake.value = CreateEventW(nullptr, FALSE, FALSE, nullptr);
    auto host = CreateWindowExW(0, L"STATIC", L"", 0, 0, 0, 0, 0, HWND_MESSAGE, nullptr, GetModuleHandleW(nullptr), nullptr);
    expect(host != nullptr, "hello test host window");
    Model model(server, host);
    Object response;
    Object installValue;
    installValue.SetNamedValue(L"path", str(hello.wstring()));
    model.dispatch(L"pluginInstall", installValue, response);
    Object state;
    model.snapshot(state);
    auto list = state.GetNamedArray(L"plugins");
    expect(list.Size() == 1, "hello plugin snapshot count");
    auto item = list.GetObjectAt(0);
    expect(field(item, L"id") == L"example.hello" && field(item, L"error").empty() && item.GetNamedBoolean(L"enabled"),
        "hello plugin metadata");
    auto views = item.GetNamedObject(L"views");
    expect(views.GetNamedArray(L"island").Size() == 2 && views.GetNamedArray(L"overview").Size() == 4 &&
        views.GetNamedArray(L"desktop").Size() == 3, "hello plugin resolved views");
    auto components = state.GetNamedArray(L"components");
    bool hasPlugin = false;
    for (auto component : components) if (component.GetString() == L"plugin:example.hello") hasPlugin = true;
    expect(hasPlugin, "hello plugin island component");
    model.dispatch(L"islandSelect", str(L"plugin:example.hello"), response);
    auto activity = server.activity.load();
    expect(activity && activity->card == Card::plugin && activity->pluginId == L"example.hello" &&
        activity->pluginBlocks.size() == 2 && activity->pluginBlocks[0].kind == L"metric" &&
        activity->pluginBlocks[0].text == L"0" && activity->pluginBlocks[1].value == 0.0,
        "hello plugin island activity from state.json");
    Object widgetValue;
    widgetValue.SetNamedValue(L"kind", str(L"plugin"));
    widgetValue.SetNamedValue(L"size", str(L"large"));
    Object widgetConfig;
    widgetConfig.SetNamedValue(L"pluginId", str(L"example.hello"));
    widgetConfig.SetNamedValue(L"title", str(L"Hello Widget"));
    widgetValue.SetNamedValue(L"config", widgetConfig);
    model.dispatch(L"widgetAdd", widgetValue, response);
    expect(!field(response, L"id").empty(), "hello plugin desktop widget");
    DestroyWindow(host);
    _wputenv_s(L"DOTISLE_TEST_STORE", L"");
    std::error_code ec;
    std::filesystem::remove_all(root, ec);
}

int main() {
    winrt::init_apartment();
    try {
        checkValidation();
        checkLifecycle();
        checkLimits();
        checkModel();
        checkHelloExample();
    } catch (const std::exception& error) {
        std::fprintf(stderr, "%s\n", error.what());
        winrt::uninit_apartment();
        return 1;
    } catch (const winrt::hresult_error& error) {
        std::fprintf(stderr, "%s\n", winrt::to_string(error.message()).c_str());
        winrt::uninit_apartment();
        return 1;
    } catch (const wchar_t* error) {
        printWideError(error);
        winrt::uninit_apartment();
        return 1;
    }
    winrt::uninit_apartment();
    return 0;
}
