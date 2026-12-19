#pragma once
#include <cstdint>
#include <map>
#include <optional>
#include <string>
#include <string_view>
#include <variant>
#include <vector>

namespace dotisle::center::json {

struct Value;
using Object = std::map<std::string, Value, std::less<>>;
using Array = std::vector<Value>;

struct Value {
    using Storage = std::variant<std::nullptr_t, bool, double, std::string, Array, Object>;
    Storage data = nullptr;

    Value() = default;
    Value(std::nullptr_t) : data(nullptr) {}
    Value(bool b) : data(b) {}
    Value(int n) : data(static_cast<double>(n)) {}
    Value(double n) : data(n) {}
    Value(const char* s) : data(std::string(s ? s : "")) {}
    Value(std::string s) : data(std::move(s)) {}
    Value(std::string_view s) : data(std::string(s)) {}
    Value(Array a) : data(std::move(a)) {}
    Value(Object o) : data(std::move(o)) {}

    [[nodiscard]] bool isNull() const noexcept { return std::holds_alternative<std::nullptr_t>(data); }
    [[nodiscard]] bool isBool() const noexcept { return std::holds_alternative<bool>(data); }
    [[nodiscard]] bool isNumber() const noexcept { return std::holds_alternative<double>(data); }
    [[nodiscard]] bool isString() const noexcept { return std::holds_alternative<std::string>(data); }
    [[nodiscard]] bool isArray() const noexcept { return std::holds_alternative<Array>(data); }
    [[nodiscard]] bool isObject() const noexcept { return std::holds_alternative<Object>(data); }

    [[nodiscard]] bool asBool(bool fallback = false) const noexcept {
        return isBool() ? std::get<bool>(data) : fallback;
    }
    [[nodiscard]] double asNumber(double fallback = 0.0) const noexcept {
        return isNumber() ? std::get<double>(data) : fallback;
    }
    [[nodiscard]] const std::string& asString() const {
        static const std::string kEmpty;
        return isString() ? std::get<std::string>(data) : kEmpty;
    }
    [[nodiscard]] const Array& asArray() const {
        static const Array kEmpty;
        return isArray() ? std::get<Array>(data) : kEmpty;
    }
    [[nodiscard]] const Object& asObject() const {
        static const Object kEmpty;
        return isObject() ? std::get<Object>(data) : kEmpty;
    }
    [[nodiscard]] Object& asObjectMut() {
        if (!isObject()) data = Object{};
        return std::get<Object>(data);
    }

    [[nodiscard]] const Value* find(std::string_view key) const noexcept {
        if (!isObject()) return nullptr;
        const auto& obj = std::get<Object>(data);
        auto it = obj.find(key);
        return it == obj.end() ? nullptr : &it->second;
    }
};

[[nodiscard]] std::optional<Value> parse(std::string_view input, std::string* errorOut = nullptr);
[[nodiscard]] std::string stringify(const Value& value, bool pretty = false, int indentStep = 2);

} // namespace dotisle::center::json
