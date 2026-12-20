#pragma once
#include "host.h"
#include "i18n.h"
#include <objbase.h>
#include <winrt/Windows.Data.Json.h>
#include <winrt/Windows.Foundation.Collections.h>
#include <filesystem>
#include <chrono>
#include <format>
#include <algorithm>
#include <cmath>
#include <cstdint>

namespace island {
using namespace winrt::Windows::Data::Json;
using Object = JsonObject;
using Array = JsonArray;
using Text = std::wstring;
using View = std::wstring_view;
using Path = std::filesystem::path;
inline auto str(View text) {
    return JsonValue::CreateStringValue(text);
}
inline auto num(double value) {
    return JsonValue::CreateNumberValue(value);
}
inline auto flag(bool value) {
    return JsonValue::CreateBooleanValue(value);
}
inline auto nil() {
    return JsonValue::CreateNullValue();
}
inline Text field(const Object& obj, View key, View fallback = L"") {
    auto value = obj.TryLookup(key);
    return value && value.ValueType() == JsonValueType::String ? Text(value.GetString()) : Text(fallback);
}
inline Object workflowOf(const Object& timer) {
    auto value = timer.TryLookup(L"workflow");
    return value && value.ValueType() == JsonValueType::Object ? value.GetObject() : Object{nullptr};
}
inline void require(bool condition, const wchar_t* message) {
    if (!condition) throw message;
}
inline void requireTr(bool condition, std::string_view key, std::wstring_view fallback) {
    if (!condition) throw i18n::trError(key, fallback);
}
inline unsigned integer(const Object& obj, View key, unsigned fallback, unsigned low, unsigned high) {
    if (!obj.HasKey(key)) return fallback;
    double value = obj.GetNamedNumber(key, -1.);
    require(value >= low && value <= high && std::floor(value) == value, L"数值超出有效范围");
    return static_cast<unsigned>(value);
}
inline Text clean(Text text, size_t limit, bool multiline = false) {
    text.erase(0, text.find_first_not_of(L" \t\r\n"));
    text.erase(text.find_last_not_of(L" \t\r\n") + 1);
    size_t count = 0;
    for (auto unit : text) {
        require(!iswcntrl(unit) || (multiline && unit == L'\n'), L"包含无效字符");
        if (unit < 0xdc00 || unit > 0xdfff) ++count;
    }
    require(count <= limit, L"内容过长");
    return text;
}
inline bool validId(View id) {
    return id.size() <= 80 &&
           id.find_first_not_of(L"0123456789abcdefghijklmnopqrstuvwxyzABCDEFGHIJKLMNOPQRSTUVWXYZ-") == View::npos;
}
inline Text uniqueId(View prefix) {
    GUID guid{};
    winrt::check_hresult(CoCreateGuid(&guid));
    wchar_t buffer[40]{};
    StringFromGUID2(guid, buffer, 40);
    return Text(prefix) + Text(buffer + 1, 36);
}
inline unsigned locate(const Array& items, View id) {
    for (unsigned index = 0; index < items.Size(); ++index)
        if (items.GetObjectAt(index).GetNamedString(L"id") == id) return index;
    return items.Size();
}
struct Document {
    Path path;
    Text error;
    Array items;
    void load(const Path& file, unsigned capacity, void (*validate)(const Object&));
    void commit(const Array& next);
};
void saveJson(const Path& path, const IJsonValue& value);
Object defaultLayout();
PanelGeometry layoutGeometry(const Object& layout, float font);
Array layoutElements(const PanelGeometry& panel);
winrt::hstring readJson(const Path& path);
using CivilMinute = std::chrono::duration<int64_t, std::ratio<60>>;
std::chrono::sys_time<CivilMinute> parseDate(View date, View clock);
struct Focus {
    Document timers, templates;
    void load(const Path& path);
    bool advance(double milliseconds, std::vector<Activity>* transitions = nullptr);
    double focused(double milliseconds) const;
    Array list() const;
    void present(const Object& timer, Activity& card) const;
    void operate(View command, const Object& value, const Object& response);
    void changeTemplate(View command, const Object& value, const Object& response);
    uint64_t revision() const { return revision_; }
    uint64_t listRebuilds() const { return listRebuilds_; }
    void invalidate() {
        ++revision_;
        cachedList_ = nullptr;
        cachedLocaleGen_ = UINT64_MAX;
    }

private:
    uint64_t revision_ = 0;
    mutable Array cachedList_{nullptr};
    mutable uint64_t cachedRevision_ = UINT64_MAX;
    mutable uint64_t cachedLocaleGen_ = UINT64_MAX;
    mutable uint64_t listRebuilds_ = 0;
};
struct Tasks {
    struct Draft {
        Text token;
        Object fields;
        ULONGLONG expiry;
    };
    std::deque<Draft> drafts;
    std::deque<std::pair<Text, Text>> commits;
    void quick(View command, const Object& value, const Object& response);
    Document todos;
    Text today, now;
    void load(const Path& path);
    bool refresh();
    Array list() const;
    bool present(Activity& card, View preferred = {}) const;
    void operate(View command, const Object& value, const Object& response);
    Text poll();
    uint64_t revision() const { return revision_; }
    uint64_t listRebuilds() const { return listRebuilds_; }
    void invalidate() {
        ++revision_;
        cachedList_ = nullptr;
    }

private:
    uint64_t revision_ = 0;
    mutable Array cachedList_{nullptr};
    mutable uint64_t cachedRevision_ = UINT64_MAX;
    mutable Text cachedToday_;
    mutable uint64_t listRebuilds_ = 0;
};
} // namespace island
