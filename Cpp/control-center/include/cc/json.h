#pragma once

#include <cmath>
#include <cstddef>
#include <cstdint>
#include <optional>
#include <string>
#include <string_view>
#include <utility>
#include <variant>
#include <vector>

namespace dotisle::cc {

class JsonValue;

// Ordered object representation preserving insertion order and unknown keys verbatim.
using JsonArray = std::vector<JsonValue>;
using JsonObject = std::vector<std::pair<std::string, JsonValue>>;

class JsonValue {
public:
    using Storage = std::variant<std::nullptr_t, bool, double, std::string, JsonArray, JsonObject>;

    JsonValue() : data_(nullptr) {}
    JsonValue(std::nullptr_t) : data_(nullptr) {}
    JsonValue(bool value) : data_(value) {}
    JsonValue(int value) : data_(static_cast<double>(value)) {}
    JsonValue(double value) : data_(value) {}
    JsonValue(const char* value) : data_(std::string(value ? value : "")) {}
    JsonValue(std::string value) : data_(std::move(value)) {}
    JsonValue(JsonArray value) : data_(std::move(value)) {}
    JsonValue(JsonObject value) : data_(std::move(value)) {}

    [[nodiscard]] bool isNull() const noexcept { return std::holds_alternative<std::nullptr_t>(data_); }
    [[nodiscard]] bool isBool() const noexcept { return std::holds_alternative<bool>(data_); }
    [[nodiscard]] bool isNumber() const noexcept { return std::holds_alternative<double>(data_); }
    [[nodiscard]] bool isString() const noexcept { return std::holds_alternative<std::string>(data_); }
    [[nodiscard]] bool isArray() const noexcept { return std::holds_alternative<JsonArray>(data_); }
    [[nodiscard]] bool isObject() const noexcept { return std::holds_alternative<JsonObject>(data_); }

    [[nodiscard]] bool asBool(bool fallback = false) const noexcept {
        return isBool() ? std::get<bool>(data_) : fallback;
    }
    [[nodiscard]] double asNumber(double fallback = 0.0) const noexcept {
        return isNumber() ? std::get<double>(data_) : fallback;
    }
    [[nodiscard]] const std::string& asString() const {
        static const std::string kEmpty;
        return isString() ? std::get<std::string>(data_) : kEmpty;
    }
    [[nodiscard]] const JsonArray& asArray() const {
        static const JsonArray kEmpty;
        return isArray() ? std::get<JsonArray>(data_) : kEmpty;
    }
    [[nodiscard]] JsonArray& asArrayMut() {
        if (!isArray()) data_ = JsonArray{};
        return std::get<JsonArray>(data_);
    }
    [[nodiscard]] const JsonObject& asObject() const {
        static const JsonObject kEmpty;
        return isObject() ? std::get<JsonObject>(data_) : kEmpty;
    }
    [[nodiscard]] JsonObject& asObjectMut() {
        if (!isObject()) data_ = JsonObject{};
        return std::get<JsonObject>(data_);
    }

    [[nodiscard]] const JsonValue* find(std::string_view key) const noexcept {
        if (!isObject()) return nullptr;
        for (const auto& [k, v] : std::get<JsonObject>(data_)) {
            if (k == key) return &v;
        }
        return nullptr;
    }

    [[nodiscard]] JsonValue* findMut(std::string_view key) noexcept {
        if (!isObject()) return nullptr;
        for (auto& [k, v] : std::get<JsonObject>(data_)) {
            if (k == key) return &v;
        }
        return nullptr;
    }

    void set(std::string_view key, JsonValue value) {
        auto& obj = asObjectMut();
        for (auto& [k, v] : obj) {
            if (k == key) {
                v = std::move(value);
                return;
            }
        }
        obj.emplace_back(std::string(key), std::move(value));
    }

    static JsonValue object() { return JsonValue(JsonObject{}); }
    static JsonValue array() { return JsonValue(JsonArray{}); }

private:
    Storage data_;
};

inline constexpr std::size_t kMaxJsonDepth = 64;

[[nodiscard]] std::optional<JsonValue> parseJson(std::string_view input);
[[nodiscard]] std::string stringifyJson(const JsonValue& value, bool pretty = false, int indent = 0);

[[nodiscard]] inline bool readBool(const JsonValue& obj, std::string_view key, bool fallback) {
    if (const auto* v = obj.find(key); v && v->isBool()) return v->asBool();
    return fallback;
}

[[nodiscard]] inline int readInt(const JsonValue& obj, std::string_view key, int fallback) {
    if (const auto* v = obj.find(key); v && v->isNumber()) {
        return static_cast<int>(std::lround(v->asNumber()));
    }
    return fallback;
}

[[nodiscard]] inline std::int64_t readInt64(const JsonValue& obj, std::string_view key, std::int64_t fallback) {
    if (const auto* v = obj.find(key); v && v->isNumber()) {
        return static_cast<std::int64_t>(std::llround(v->asNumber()));
    }
    return fallback;
}

[[nodiscard]] inline std::string readNonEmptyStr(const JsonValue& obj, std::string_view key,
                                                 std::string fallback = {}) {
    if (const auto* v = obj.find(key); v && v->isString() && !v->asString().empty()) {
        return v->asString();
    }
    return fallback;
}

[[nodiscard]] inline std::string readStrAllowEmpty(const JsonValue& obj, std::string_view key,
                                                   std::string fallback = {}) {
    if (const auto* v = obj.find(key); v && v->isString()) {
        return v->asString();
    }
    return fallback;
}

} // namespace dotisle::cc
