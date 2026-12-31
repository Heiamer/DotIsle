#pragma once

// 纯 C++23 声明式原生小组件协议引擎（Schema v1）：
// 零第三方依赖递归 JSON 解析、能力沙箱校验、模板/表达式求值与本地交互状态机（跨平台，零 Win32 依赖）。

#include <algorithm>
#include <array>
#include <cctype>
#include <cmath>
#include <cstdint>
#include <cstdio>
#include <cstdlib>
#include <map>
#include <optional>
#include <string>
#include <string_view>
#include <unordered_map>
#include <variant>
#include <vector>

namespace island::declarative_widget {

inline constexpr int kSchemaVersion = 1;
inline constexpr std::size_t kMaxJsonBytes = 64u * 1024u;
inline constexpr std::size_t kMaxNodeDepth = 12u;
inline constexpr std::size_t kMaxNodeCount = 128u;
inline constexpr std::size_t kMaxAllowedHosts = 8u;

/// 声明式组件运行期轻量值类型。
using ScalarValue = std::variant<std::monostate, bool, double, std::string>;

struct SettingDef {
    std::string key;
    std::string label;
    std::string type; // "number" | "string" | "color" | "boolean"
    ScalarValue defaultValue;
    double minVal = 0.0;
    double maxVal = 0.0;
    bool hasRange = false;
};

struct ActionDef {
    std::string id;
    std::string op; // "increment" | "decrement" | "set" | "toggle" | "reset" | "resetDaily"
    std::string stateKey;
    double step = 1.0;
    double minVal = -1e9;
    double maxVal = 1e9;
    bool hasMin = false;
    bool hasMax = false;
    ScalarValue setValue;
};

struct PermissionSpec {
    std::vector<std::string> allowedHosts;
    bool allowSystemMetrics = false;
    bool allowOpenUrl = false;
};

struct DeclarativeNode {
    std::string type; // column | row | box | spacer | divider | text | icon | ring | progressBar | sparkline | heatmap | button | badge
    std::string key;
    std::string text;
    std::string label;
    std::string icon;
    std::string color;
    std::string bg;
    std::string action;
    std::string align;
    std::string justify;
    std::string transition; // "spring" | "none"
    std::string valueExpr;  // 数值表达式或模板（供 ring / progressBar）
    std::string maxExpr;    // 分母表达式或模板
    float width = -1.f;
    float height = -1.f;
    float grow = 0.f;
    float pad = -1.f;
    float gap = -1.f;
    float radius = -1.f;
    float fontSize = 13.f;
    int fontWeight = 500;
    float thickness = 8.f;
    std::vector<float> series;
    std::vector<DeclarativeNode> children;
};

struct DeclarativeWidgetSpec {
    int schemaVersion = 0;
    std::string id;
    std::string name;
    std::string description;
    std::string author;
    std::string version;
    std::vector<std::string> supportedSizes;
    PermissionSpec permissions;
    std::vector<SettingDef> settings;
    std::map<std::string, ScalarValue> initialState;
    std::map<std::string, ActionDef> actions;
    std::map<std::string, DeclarativeNode> layouts; // "2x2" | "4x2" | "4x4" | "default"
};

struct ValidationDiagnostic {
    std::string code;
    std::string path;
    std::string messageZh;
};

struct ParseResult {
    bool ok = false;
    DeclarativeWidgetSpec spec;
    std::vector<ValidationDiagnostic> errors;
};

/// 供模板求值使用的上下文快照（全部源自真实宿主读数）。
struct EvalContext {
    std::map<std::string, ScalarValue> state;
    std::map<std::string, ScalarValue> settings;
    std::string dateKey; // YYYY-MM-DD
    std::string hourText;
    std::string minuteText;
    float cpuPct = -1.f;
    float memPct = -1.f;
    float gpuPct = -1.f;
    int batteryPct = -1;
};

namespace detail {

struct JVal;
using JArr = std::vector<JVal>;
using JObj = std::map<std::string, JVal>;

struct JVal {
    std::variant<std::nullptr_t, bool, double, std::string, JArr, JObj> v = nullptr;

    [[nodiscard]] bool isObj() const noexcept { return std::holds_alternative<JObj>(v); }
    [[nodiscard]] bool isArr() const noexcept { return std::holds_alternative<JArr>(v); }
    [[nodiscard]] bool isStr() const noexcept { return std::holds_alternative<std::string>(v); }
    [[nodiscard]] bool isNum() const noexcept { return std::holds_alternative<double>(v); }
    [[nodiscard]] bool isBool() const noexcept { return std::holds_alternative<bool>(v); }

    [[nodiscard]] const JObj* asObj() const noexcept { return std::get_if<JObj>(&v); }
    [[nodiscard]] const JArr* asArr() const noexcept { return std::get_if<JArr>(&v); }
    [[nodiscard]] const std::string* asStr() const noexcept { return std::get_if<std::string>(&v); }
    [[nodiscard]] const double* asNum() const noexcept { return std::get_if<double>(&v); }
    [[nodiscard]] const bool* asBool() const noexcept { return std::get_if<bool>(&v); }
};

class MiniJsonParser {
public:
    explicit MiniJsonParser(std::string_view src) noexcept : s_(src) {}

    bool parse(JVal& out, std::string& err) {
        skipWs();
        if (!parseValue(out, 0, err)) return false;
        skipWs();
        if (pos_ != s_.size()) {
            err = "JSON 尾部存在多余字符";
            return false;
        }
        return true;
    }

private:
    static constexpr int kMaxParseDepth = 32;
    std::string_view s_;
    std::size_t pos_ = 0;

    void skipWs() noexcept {
        while (pos_ < s_.size() && (s_[pos_] == ' ' || s_[pos_] == '\t' || s_[pos_] == '\r' || s_[pos_] == '\n')) {
            ++pos_;
        }
    }

    bool parseValue(JVal& out, int depth, std::string& err) {
        if (depth > kMaxParseDepth) {
            err = "JSON 嵌套层数超出安全上限";
            return false;
        }
        skipWs();
        if (pos_ >= s_.size()) {
            err = "JSON 意外结束";
            return false;
        }
        const char ch = s_[pos_];
        if (ch == '{') return parseObj(out, depth + 1, err);
        if (ch == '[') return parseArr(out, depth + 1, err);
        if (ch == '"') {
            std::string str;
            if (!parseString(str, err)) return false;
            out.v = std::move(str);
            return true;
        }
        if (ch == 't' && s_.substr(pos_, 4) == "true") {
            pos_ += 4;
            out.v = true;
            return true;
        }
        if (ch == 'f' && s_.substr(pos_, 5) == "false") {
            pos_ += 5;
            out.v = false;
            return true;
        }
        if (ch == 'n' && s_.substr(pos_, 4) == "null") {
            pos_ += 4;
            out.v = nullptr;
            return true;
        }
        if (ch == '-' || (ch >= '0' && ch <= '9')) {
            return parseNumber(out, err);
        }
        err = "无法识别的 JSON 词法标记";
        return false;
    }

    bool parseString(std::string& out, std::string& err) {
        if (pos_ >= s_.size() || s_[pos_] != '"') {
            err = "期望字符串起始引号";
            return false;
        }
        ++pos_;
        out.clear();
        while (pos_ < s_.size()) {
            const char ch = s_[pos_++];
            if (ch == '"') return true;
            if (static_cast<unsigned char>(ch) < 0x20u) {
                err = "字符串包含非法控制字符";
                return false;
            }
            if (ch == '\\') {
                if (pos_ >= s_.size()) {
                    err = "字符串转义序列不完整";
                    return false;
                }
                const char esc = s_[pos_++];
                switch (esc) {
                case '"': out.push_back('"'); break;
                case '\\': out.push_back('\\'); break;
                case '/': out.push_back('/'); break;
                case 'b': out.push_back('\b'); break;
                case 'f': out.push_back('\f'); break;
                case 'n': out.push_back('\n'); break;
                case 'r': out.push_back('\r'); break;
                case 't': out.push_back('\t'); break;
                case 'u': {
                    if (pos_ + 4 > s_.size()) {
                        err = "Unicode 转义长度不足";
                        return false;
                    }
                    unsigned cp = 0;
                    for (int i = 0; i < 4; ++i) {
                        const char h = s_[pos_++];
                        cp <<= 4;
                        if (h >= '0' && h <= '9') cp |= static_cast<unsigned>(h - '0');
                        else if (h >= 'a' && h <= 'f') cp |= static_cast<unsigned>(h - 'a' + 10);
                        else if (h >= 'A' && h <= 'F') cp |= static_cast<unsigned>(h - 'A' + 10);
                        else {
                            err = "Unicode 转义包含非法十六进制字符";
                            return false;
                        }
                    }
                    if (cp >= 0xDC00u && cp <= 0xDFFFu) {
                        err = "Unicode 转义包含孤立低代理项";
                        return false;
                    }
                    unsigned fullCp = cp;
                    if (cp >= 0xD800u && cp <= 0xDBFFu) {
                        if (pos_ + 6 > s_.size() || s_[pos_] != '\\' || s_[pos_ + 1] != 'u') {
                            err = "Unicode 转义包含孤立高代理项";
                            return false;
                        }
                        pos_ += 2;
                        unsigned low = 0;
                        for (int i = 0; i < 4; ++i) {
                            const char h = s_[pos_++];
                            low <<= 4;
                            if (h >= '0' && h <= '9') low |= static_cast<unsigned>(h - '0');
                            else if (h >= 'a' && h <= 'f') low |= static_cast<unsigned>(h - 'a' + 10);
                            else if (h >= 'A' && h <= 'F') low |= static_cast<unsigned>(h - 'A' + 10);
                            else {
                                err = "Unicode 代理项转义包含非法十六进制字符";
                                return false;
                            }
                        }
                        if (low < 0xDC00u || low > 0xDFFFu) {
                            err = "Unicode 高代理项后未紧跟合法低代理项";
                            return false;
                        }
                        fullCp = 0x10000u + (((cp - 0xD800u) << 10) | (low - 0xDC00u));
                    }
                    if (fullCp < 0x80u) {
                        out.push_back(static_cast<char>(fullCp));
                    } else if (fullCp < 0x800u) {
                        out.push_back(static_cast<char>(0xC0u | (fullCp >> 6)));
                        out.push_back(static_cast<char>(0x80u | (fullCp & 0x3Fu)));
                    } else if (fullCp < 0x10000u) {
                        out.push_back(static_cast<char>(0xE0u | (fullCp >> 12)));
                        out.push_back(static_cast<char>(0x80u | ((fullCp >> 6) & 0x3Fu)));
                        out.push_back(static_cast<char>(0x80u | (fullCp & 0x3Fu)));
                    } else {
                        out.push_back(static_cast<char>(0xF0u | (fullCp >> 18)));
                        out.push_back(static_cast<char>(0x80u | ((fullCp >> 12) & 0x3Fu)));
                        out.push_back(static_cast<char>(0x80u | ((fullCp >> 6) & 0x3Fu)));
                        out.push_back(static_cast<char>(0x80u | (fullCp & 0x3Fu)));
                    }
                    break;
                }
                default:
                    err = "不支持的 JSON 转义字符";
                    return false;
                }
            } else {
                out.push_back(ch);
            }
        }
        err = "字符串缺少闭合引号";
        return false;
    }

    bool parseNumber(JVal& out, std::string& err) {
        const std::size_t start = pos_;
        if (s_[pos_] == '-') ++pos_;
        if (pos_ >= s_.size() || !std::isdigit(static_cast<unsigned char>(s_[pos_]))) {
            err = "数值格式无效";
            return false;
        }
        while (pos_ < s_.size() && std::isdigit(static_cast<unsigned char>(s_[pos_]))) ++pos_;
        if (pos_ < s_.size() && s_[pos_] == '.') {
            ++pos_;
            if (pos_ >= s_.size() || !std::isdigit(static_cast<unsigned char>(s_[pos_]))) {
                err = "小数部分格式无效";
                return false;
            }
            while (pos_ < s_.size() && std::isdigit(static_cast<unsigned char>(s_[pos_]))) ++pos_;
        }
        if (pos_ < s_.size() && (s_[pos_] == 'e' || s_[pos_] == 'E')) {
            ++pos_;
            if (pos_ < s_.size() && (s_[pos_] == '+' || s_[pos_] == '-')) ++pos_;
            if (pos_ >= s_.size() || !std::isdigit(static_cast<unsigned char>(s_[pos_]))) {
                err = "指数部分格式无效";
                return false;
            }
            while (pos_ < s_.size() && std::isdigit(static_cast<unsigned char>(s_[pos_]))) ++pos_;
        }
        const std::string tok(s_.substr(start, pos_ - start));
        char* endPtr = nullptr;
        const double num = std::strtod(tok.c_str(), &endPtr);
        if (!endPtr || *endPtr != '\0' || !std::isfinite(num)) {
            err = "数值溢出或非法";
            return false;
        }
        out.v = num;
        return true;
    }

    bool parseArr(JVal& out, int depth, std::string& err) {
        ++pos_; // '['
        JArr arr;
        skipWs();
        if (pos_ < s_.size() && s_[pos_] == ']') {
            ++pos_;
            out.v = std::move(arr);
            return true;
        }
        while (pos_ < s_.size()) {
            JVal elem;
            if (!parseValue(elem, depth, err)) return false;
            arr.push_back(std::move(elem));
            skipWs();
            if (pos_ >= s_.size()) break;
            if (s_[pos_] == ',') {
                ++pos_;
                continue;
            }
            if (s_[pos_] == ']') {
                ++pos_;
                out.v = std::move(arr);
                return true;
            }
            err = "数组元素缺少逗号或闭合方括号";
            return false;
        }
        err = "数组未闭合";
        return false;
    }

    bool parseObj(JVal& out, int depth, std::string& err) {
        ++pos_; // '{'
        JObj obj;
        skipWs();
        if (pos_ < s_.size() && s_[pos_] == '}') {
            ++pos_;
            out.v = std::move(obj);
            return true;
        }
        while (pos_ < s_.size()) {
            skipWs();
            std::string key;
            if (!parseString(key, err)) return false;
            skipWs();
            if (pos_ >= s_.size() || s_[pos_] != ':') {
                err = "对象属性缺少冒号";
                return false;
            }
            ++pos_;
            JVal val;
            if (!parseValue(val, depth, err)) return false;
            obj[std::move(key)] = std::move(val);
            skipWs();
            if (pos_ >= s_.size()) break;
            if (s_[pos_] == ',') {
                ++pos_;
                continue;
            }
            if (s_[pos_] == '}') {
                ++pos_;
                out.v = std::move(obj);
                return true;
            }
            err = "对象缺少逗号或闭合花括号";
            return false;
        }
        err = "对象未闭合";
        return false;
    }
};

inline bool isValidWidgetId(std::string_view id) noexcept {
    if (id.size() < 2 || id.size() > 48) return false;
    const unsigned char c0 = static_cast<unsigned char>(id[0]);
    if (!std::isalnum(c0)) return false;
    for (unsigned char c : id) {
        if (!std::isalnum(c) && c != '-' && c != '_' && c != '.') return false;
    }
    return true;
}

inline std::string toLowerAscii(std::string_view in) {
    std::string out;
    out.reserve(in.size());
    for (unsigned char c : in) out.push_back(static_cast<char>(std::tolower(c)));
    return out;
}

/// 严格域名白名单安全校验：拒绝内网 IP、localhost、通配符、协议头、端口与非法主机名。
inline bool isSafeAllowedHost(std::string_view raw) {
    if (raw.empty() || raw.size() > 128) return false;
    const std::string host = toLowerAscii(raw);
    if (host.find("://") != std::string::npos || host.find('/') != std::string::npos ||
        host.find(':') != std::string::npos || host.find('*') != std::string::npos ||
        host.find(' ') != std::string::npos) {
        return false;
    }
    if (host == "localhost" || host == "ip6-localhost" || host.ends_with(".local") ||
        host.ends_with(".internal") || host.ends_with(".lan")) {
        return false;
    }
    if (host.find('.') == std::string::npos || host.front() == '.' || host.back() == '.') return false;
    // 校验每个 DNS 标签（拒绝空标签如 foo..bar、首尾短横线、非法字符及纯数字/十六进制 IPv4 绕过）
    auto isNumericIpv4Label = [](std::string_view label) -> bool {
        if (label.empty()) return false;
        if (label.size() > 2 && label[0] == '0' && label[1] == 'x') {
            for (std::size_t i = 2; i < label.size(); ++i) {
                if (!std::isxdigit(static_cast<unsigned char>(label[i]))) return false;
            }
            return true;
        }
        for (unsigned char c : label) {
            if (!std::isdigit(c)) return false;
        }
        return true;
    };
    bool allNumericLabels = true;
    std::size_t labelStart = 0;
    while (labelStart <= host.size()) {
        const std::size_t dot = host.find('.', labelStart);
        const std::size_t labelEnd = (dot == std::string::npos) ? host.size() : dot;
        const std::string_view label(host.data() + labelStart, labelEnd - labelStart);
        if (label.empty() || label.size() > 63u || label.front() == '-' || label.back() == '-') {
            return false;
        }
        for (unsigned char c : label) {
            if (!std::isalnum(c) && c != '-') return false;
        }
        if (!isNumericIpv4Label(label)) allNumericLabels = false;
        if (dot == std::string::npos) break;
        labelStart = dot + 1;
    }
    if (allNumericLabels) return false;
    return true;
}

inline bool isKnownNodeType(std::string_view t) noexcept {
    static constexpr std::array<std::string_view, 13> kTypes = {
        "column", "row", "box", "spacer", "divider",
        "text", "icon", "ring", "progressBar", "sparkline",
        "heatmap", "button", "badge",
    };
    return std::find(kTypes.begin(), kTypes.end(), t) != kTypes.end();
}

inline bool isKnownActionOp(std::string_view op) noexcept {
    return op == "increment" || op == "decrement" || op == "set" ||
           op == "toggle" || op == "reset" || op == "resetDaily";
}

inline ScalarValue jvalToScalar(const JVal& jv) {
    if (auto* b = jv.asBool()) return *b;
    if (auto* n = jv.asNum()) return *n;
    if (auto* s = jv.asStr()) return *s;
    return std::monostate{};
}

inline std::string getStr(const JObj& o, const char* k, std::string def = {}) {
    if (auto it = o.find(k); it != o.end()) {
        if (auto* s = it->second.asStr()) return *s;
    }
    return def;
}

inline double getNum(const JObj& o, const char* k, double def = 0.0, bool* found = nullptr) {
    if (auto it = o.find(k); it != o.end()) {
        if (auto* n = it->second.asNum()) {
            if (found) *found = true;
            return *n;
        }
    }
    if (found) *found = false;
    return def;
}

inline bool getBool(const JObj& o, const char* k, bool def = false) {
    if (auto it = o.find(k); it != o.end()) {
        if (auto* b = it->second.asBool()) return *b;
    }
    return def;
}

inline bool parseNode(
    const JVal& jv,
    const std::string& path,
    std::size_t depth,
    std::size_t& totalNodes,
    DeclarativeNode& out,
    std::vector<ValidationDiagnostic>& errs) {
    if (depth > kMaxNodeDepth) {
        errs.push_back({"NODE_DEPTH_EXCEEDED", path, "组件节点嵌套深度超出安全上限（12 层）"});
        return false;
    }
    if (++totalNodes > kMaxNodeCount) {
        errs.push_back({"NODE_COUNT_EXCEEDED", path, "组件节点总数超出安全上限（128 个）"});
        return false;
    }
    const auto* obj = jv.asObj();
    if (!obj) {
        errs.push_back({"NODE_NOT_OBJECT", path, "布局节点必须是 JSON 对象"});
        return false;
    }
    for (const char* forbidden : {"command", "shell", "exec", "powershell", "scriptPath", "dllPath"}) {
        if (obj->contains(forbidden)) {
            errs.push_back({"SANDBOX_FORBIDDEN_FIELD", path + "." + forbidden,
                            std::string("安全沙箱拦截：布局节点禁止包含 ") + forbidden + " 字段"});
            return false;
        }
    }
    out.type = getStr(*obj, "type");
    if (!isKnownNodeType(out.type)) {
        errs.push_back({"UNKNOWN_NODE_TYPE", path + ".type", "不支持的原生声明式组件原语：" + out.type});
        return false;
    }
    out.key = getStr(*obj, "key");
    out.text = getStr(*obj, "text");
    out.label = getStr(*obj, "label");
    out.icon = getStr(*obj, "icon");
    out.color = getStr(*obj, "color");
    out.bg = getStr(*obj, "bg");
    out.action = getStr(*obj, "action");
    out.align = getStr(*obj, "align");
    out.justify = getStr(*obj, "justify");
    out.transition = getStr(*obj, "transition", "none");

    if (auto it = obj->find("value"); it != obj->end()) {
        if (auto* s = it->second.asStr()) out.valueExpr = *s;
        else if (auto* n = it->second.asNum()) out.valueExpr = std::to_string(*n);
    }
    if (auto it = obj->find("max"); it != obj->end()) {
        if (auto* s = it->second.asStr()) out.maxExpr = *s;
        else if (auto* n = it->second.asNum()) out.maxExpr = std::to_string(*n);
    }

    auto readFiniteFloat = [&](const char* key, double def, float& dst) -> bool {
        bool foundNum = false;
        const double raw = getNum(*obj, key, def, &foundNum);
        const float narrowed = static_cast<float>(raw);
        if (!std::isfinite(raw) || !std::isfinite(narrowed)) {
            errs.push_back({"NON_FINITE_NUMBER", path + "." + key, std::string("数值字段超出有限浮点范围：") + key});
            return false;
        }
        dst = narrowed;
        return true;
    };
    float fontSizeVal = 13.f;
    float thicknessVal = 8.f;
    if (!readFiniteFloat("width", -1.0, out.width) ||
        !readFiniteFloat("height", -1.0, out.height) ||
        !readFiniteFloat("grow", 0.0, out.grow) ||
        !readFiniteFloat("pad", -1.0, out.pad) ||
        !readFiniteFloat("gap", -1.0, out.gap) ||
        !readFiniteFloat("radius", -1.0, out.radius) ||
        !readFiniteFloat("fontSize", 13.0, fontSizeVal) ||
        !readFiniteFloat("thickness", 8.0, thicknessVal)) {
        return false;
    }
    bool foundWeight = false;
    const double rawWeight = getNum(*obj, "fontWeight", 500.0, &foundWeight);
    if (!std::isfinite(rawWeight)) {
        errs.push_back({"NON_FINITE_NUMBER", path + ".fontWeight", "数值字段超出有限浮点范围：fontWeight"});
        return false;
    }
    out.fontSize = std::clamp(fontSizeVal, 8.f, 72.f);
    out.fontWeight = std::clamp(static_cast<int>(std::lround(std::clamp(rawWeight, 300.0, 800.0))), 300, 800);
    out.thickness = std::clamp(thicknessVal, 2.f, 24.f);

    if (auto it = obj->find("series"); it != obj->end()) {
        if (const auto* arr = it->second.asArr()) {
            out.series.reserve(std::min<std::size_t>(arr->size(), 64u));
            for (std::size_t i = 0; i < std::min<std::size_t>(arr->size(), 64u); ++i) {
                if (const auto* n = (*arr)[i].asNum()) {
                    const float fv = static_cast<float>(*n);
                    if (!std::isfinite(*n) || !std::isfinite(fv)) {
                        errs.push_back({"NON_FINITE_NUMBER", path + ".series[" + std::to_string(i) + "]",
                                        "series 包含超出有限浮点范围的数值"});
                        return false;
                    }
                    out.series.push_back(fv);
                }
            }
        }
    }

    if (auto it = obj->find("children"); it != obj->end()) {
        const auto* arr = it->second.asArr();
        if (!arr) {
            errs.push_back({"CHILDREN_NOT_ARRAY", path + ".children", "children 必须是数组"});
            return false;
        }
        out.children.reserve(arr->size());
        for (std::size_t i = 0; i < arr->size(); ++i) {
            DeclarativeNode child;
            if (!parseNode((*arr)[i], path + ".children[" + std::to_string(i) + "]", depth + 1, totalNodes, child, errs)) {
                return false;
            }
            out.children.push_back(std::move(child));
        }
    }
    return true;
}

inline std::string scalarToString(const ScalarValue& val) {
    if (const auto* s = std::get_if<std::string>(&val)) return *s;
    if (const auto* b = std::get_if<bool>(&val)) return *b ? "true" : "false";
    if (const auto* d = std::get_if<double>(&val)) {
        const double rounded = std::round(*d);
        if (std::abs(*d - rounded) < 1e-6 && std::abs(rounded) < 1e12) {
            return std::to_string(static_cast<long long>(rounded));
        }
        char buf[32];
        std::snprintf(buf, sizeof(buf), "%.1f", *d);
        return std::string(buf);
    }
    return {};
}

inline std::optional<double> scalarToNumber(const ScalarValue& val) noexcept {
    if (const auto* d = std::get_if<double>(&val)) return *d;
    if (const auto* b = std::get_if<bool>(&val)) return *b ? 1.0 : 0.0;
    if (const auto* s = std::get_if<std::string>(&val)) {
        if (s->empty()) return std::nullopt;
        char* endPtr = nullptr;
        const double v = std::strtod(s->c_str(), &endPtr);
        if (endPtr && *endPtr == '\0' && std::isfinite(v)) return v;
    }
    return std::nullopt;
}

inline std::optional<ScalarValue> lookupBinding(std::string_view key, const EvalContext& ctx) {
    while (!key.empty() && key.front() == ' ') key.remove_prefix(1);
    while (!key.empty() && key.back() == ' ') key.remove_suffix(1);
    if (key.starts_with("state.")) {
        const std::string k(key.substr(6));
        if (auto it = ctx.state.find(k); it != ctx.state.end()) return it->second;
        return std::nullopt;
    }
    if (key.starts_with("settings.")) {
        const std::string k(key.substr(9));
        if (auto it = ctx.settings.find(k); it != ctx.settings.end()) return it->second;
        return std::nullopt;
    }
    if (key == "time.date") return ScalarValue{ctx.dateKey};
    if (key == "time.HH") return ScalarValue{ctx.hourText};
    if (key == "time.MM") return ScalarValue{ctx.minuteText};
    if (key == "metrics.cpu" && ctx.cpuPct >= 0.f) return ScalarValue{static_cast<double>(ctx.cpuPct)};
    if (key == "metrics.mem" && ctx.memPct >= 0.f) return ScalarValue{static_cast<double>(ctx.memPct)};
    if (key == "metrics.gpu" && ctx.gpuPct >= 0.f) return ScalarValue{static_cast<double>(ctx.gpuPct)};
    if (key == "metrics.battery" && ctx.batteryPct >= 0) return ScalarValue{static_cast<double>(ctx.batteryPct)};
    return std::nullopt;
}

} // namespace detail

/// 解析并严格校验声明式原生小组件 JSON（含能力沙箱与结构边界检查）。
[[nodiscard]] inline ParseResult parseAndValidateSpec(std::string_view jsonUtf8) {
    ParseResult res{};
    if (jsonUtf8.empty() || jsonUtf8.size() > kMaxJsonBytes) {
        res.errors.push_back({"SPEC_SIZE_INVALID", "$", "声明式组件描述为空或超过 64 KiB 大小上限"});
        return res;
    }
    detail::JVal rootVal;
    std::string parseErr;
    detail::MiniJsonParser parser(jsonUtf8);
    if (!parser.parse(rootVal, parseErr)) {
        res.errors.push_back({"JSON_SYNTAX_ERROR", "$", "JSON 解析失败：" + parseErr});
        return res;
    }
    const auto* root = rootVal.asObj();
    if (!root) {
        res.errors.push_back({"ROOT_NOT_OBJECT", "$", "根节点必须是 JSON 对象"});
        return res;
    }

    // 显式拒绝任何潜在命令/代码执行字段（零 shell / exec / script 攻击面）
    for (const char* forbidden : {"command", "shell", "exec", "powershell", "scriptPath", "dllPath"}) {
        if (root->contains(forbidden)) {
            res.errors.push_back({"SANDBOX_FORBIDDEN_FIELD", std::string("$.") + forbidden,
                                  std::string("安全沙箱拦截：声明式小组件禁止包含 ") + forbidden + " 字段"});
        }
    }

    bool foundVer = false;
    res.spec.schemaVersion = static_cast<int>(std::lround(detail::getNum(*root, "schemaVersion", 0.0, &foundVer)));
    if (!foundVer || res.spec.schemaVersion != kSchemaVersion) {
        res.errors.push_back({"SCHEMA_VERSION_UNSUPPORTED", "$.schemaVersion", "schemaVersion 必须为 1"});
    }

    res.spec.id = detail::getStr(*root, "id");
    if (!detail::isValidWidgetId(res.spec.id)) {
        res.errors.push_back({"INVALID_WIDGET_ID", "$.id", "组件 ID 须为 2–48 位字母/数字/短横线/下划线"});
    }
    res.spec.name = detail::getStr(*root, "name");
    if (res.spec.name.empty() || res.spec.name.size() > 64) {
        res.errors.push_back({"INVALID_WIDGET_NAME", "$.name", "组件名称不能为空且不超过 64 字节"});
    }
    res.spec.description = detail::getStr(*root, "description");
    res.spec.author = detail::getStr(*root, "author");
    res.spec.version = detail::getStr(*root, "version", "1.0.0");

    if (auto it = root->find("supportedSizes"); it != root->end()) {
        if (const auto* arr = it->second.asArr()) {
            for (const auto& sv : *arr) {
                if (const auto* s = sv.asStr()) {
                    if (*s == "2x2" || *s == "4x2" || *s == "4x4") {
                        res.spec.supportedSizes.push_back(*s);
                    }
                }
            }
        }
    }
    if (res.spec.supportedSizes.empty()) {
        res.spec.supportedSizes = {"2x2", "4x2"};
    }

    // 能力沙箱权限校验
    if (auto it = root->find("permissions"); it != root->end()) {
        if (const auto* po = it->second.asObj()) {
            res.spec.permissions.allowSystemMetrics = detail::getBool(*po, "allowSystemMetrics", false);
            res.spec.permissions.allowOpenUrl = detail::getBool(*po, "allowOpenUrl", false);
            if (auto hit = po->find("allowedHosts"); hit != po->end()) {
                if (const auto* harr = hit->second.asArr()) {
                    if (harr->size() > kMaxAllowedHosts) {
                        res.errors.push_back({"TOO_MANY_HOSTS", "$.permissions.allowedHosts", "白名单域名数量不得超过 8 个"});
                    }
                    for (std::size_t i = 0; i < std::min(harr->size(), kMaxAllowedHosts); ++i) {
                        const auto* hs = (*harr)[i].asStr();
                        if (!hs || !detail::isSafeAllowedHost(*hs)) {
                            res.errors.push_back({"UNSAFE_HOST", "$.permissions.allowedHosts[" + std::to_string(i) + "]",
                                                  "仅允许合法公网域名（禁止 IP、localhost、通配符或内网域）"});
                        } else {
                            res.spec.permissions.allowedHosts.push_back(detail::toLowerAscii(*hs));
                        }
                    }
                }
            }
        }
    }

    // 设置项 Schema
    if (auto it = root->find("settings"); it != root->end()) {
        if (const auto* sarr = it->second.asArr()) {
            for (const auto& item : *sarr) {
                const auto* so = item.asObj();
                if (!so) continue;
                SettingDef sd{};
                sd.key = detail::getStr(*so, "key");
                sd.label = detail::getStr(*so, "label", sd.key);
                sd.type = detail::getStr(*so, "type", "string");
                if (auto dit = so->find("default"); dit != so->end()) {
                    sd.defaultValue = detail::jvalToScalar(dit->second);
                }
                bool hasMin = false, hasMax = false;
                sd.minVal = detail::getNum(*so, "min", 0.0, &hasMin);
                sd.maxVal = detail::getNum(*so, "max", 0.0, &hasMax);
                sd.hasRange = hasMin && hasMax && sd.maxVal >= sd.minVal;
                if (!sd.key.empty()) res.spec.settings.push_back(std::move(sd));
            }
        }
    }

    // 初始状态
    if (auto it = root->find("initialState"); it != root->end()) {
        if (const auto* sto = it->second.asObj()) {
            for (const auto& [k, v] : *sto) {
                res.spec.initialState[k] = detail::jvalToScalar(v);
            }
        }
    }

    // 交互动作表
    if (auto it = root->find("actions"); it != root->end()) {
        if (const auto* ao = it->second.asObj()) {
            for (const auto& [aid, av] : *ao) {
                const auto* defObj = av.asObj();
                if (!defObj) continue;
                ActionDef ad{};
                ad.id = aid;
                ad.op = detail::getStr(*defObj, "op");
                ad.stateKey = detail::getStr(*defObj, "key");
                if (!detail::isKnownActionOp(ad.op) || ad.stateKey.empty()) {
                    res.errors.push_back({"INVALID_ACTION", "$.actions." + aid, "动作 op 不支持或缺少状态字段 key"});
                    continue;
                }
                ad.step = detail::getNum(*defObj, "step", 1.0);
                ad.minVal = detail::getNum(*defObj, "min", -1e9, &ad.hasMin);
                ad.maxVal = detail::getNum(*defObj, "max", 1e9, &ad.hasMax);
                if (auto vit = defObj->find("value"); vit != defObj->end()) {
                    ad.setValue = detail::jvalToScalar(vit->second);
                }
                res.spec.actions[aid] = std::move(ad);
            }
        }
    }

    // 布局树（支持 layouts 多尺寸映射或顶层 layout 单树）
    std::size_t totalNodes = 0;
    if (auto it = root->find("layouts"); it != root->end()) {
        if (const auto* lo = it->second.asObj()) {
            for (const auto& [slot, nodeVal] : *lo) {
                DeclarativeNode node;
                if (detail::parseNode(nodeVal, "$.layouts." + slot, 0, totalNodes, node, res.errors)) {
                    res.spec.layouts[slot] = std::move(node);
                }
            }
        } else {
            res.errors.push_back({"LAYOUTS_NOT_OBJECT", "$.layouts", "layouts 必须是以尺寸槽位为键的对象"});
        }
    } else if (auto it2 = root->find("layout"); it2 != root->end()) {
        DeclarativeNode node;
        if (detail::parseNode(it2->second, "$.layout", 0, totalNodes, node, res.errors)) {
            res.spec.layouts["default"] = std::move(node);
        }
    } else {
        res.errors.push_back({"MISSING_LAYOUT", "$.layouts", "必须提供 layouts 或 layout 布局树"});
    }

    if (res.spec.layouts.empty() && res.errors.empty()) {
        res.errors.push_back({"EMPTY_LAYOUTS", "$.layouts", "未解析到任何有效布局树"});
    }

    res.ok = res.errors.empty();
    return res;
}

/// 按小组件当前物理尺寸挑选最匹配的布局槽位（精确匹配 -> default -> 首个可用布局）。
[[nodiscard]] inline const DeclarativeNode* selectLayoutForSize(
    const DeclarativeWidgetSpec& spec,
    std::string_view sizeKey) noexcept {
    std::string slot(sizeKey);
    if (slot == "small") slot = "2x2";
    else if (slot == "medium") slot = "4x2";
    else if (slot == "large") slot = "4x4";

    if (auto it = spec.layouts.find(slot); it != spec.layouts.end()) return &it->second;
    if (auto it = spec.layouts.find("default"); it != spec.layouts.end()) return &it->second;
    if (auto it = spec.layouts.find("4x2"); it != spec.layouts.end()) return &it->second;
    if (auto it = spec.layouts.find("2x2"); it != spec.layouts.end()) return &it->second;
    if (!spec.layouts.empty()) return &spec.layouts.begin()->second;
    return nullptr;
}

/// 解析含 `{{...}}` 模板插值的文本（未命中绑定回退为 `"--"`，严禁伪造数据）。
[[nodiscard]] inline std::string resolveTemplateText(std::string_view tmpl, const EvalContext& ctx) {
    std::string out;
    out.reserve(tmpl.size() + 16);
    std::size_t i = 0;
    while (i < tmpl.size()) {
        if (i + 1 < tmpl.size() && tmpl[i] == '{' && tmpl[i + 1] == '{') {
            const std::size_t close = tmpl.find("}}", i + 2);
            if (close == std::string_view::npos) {
                out.append(tmpl.substr(i));
                break;
            }
            const std::string_view expr = tmpl.substr(i + 2, close - (i + 2));
            if (auto val = detail::lookupBinding(expr, ctx)) {
                const std::string s = detail::scalarToString(*val);
                out.append(s.empty() ? "--" : s);
            } else {
                out.append("--");
            }
            i = close + 2;
        } else {
            out.push_back(tmpl[i++]);
        }
    }
    return out;
}

namespace detail {

inline constexpr int kMaxExprDepth = 32;

inline std::size_t findTopLevelComma(std::string_view inner) noexcept {
    int parenDepth = 0;
    for (std::size_t i = 0; i < inner.size(); ++i) {
        const char ch = inner[i];
        if (ch == '(') {
            ++parenDepth;
        } else if (ch == ')') {
            if (parenDepth > 0) --parenDepth;
        } else if (ch == ',' && parenDepth == 0) {
            return i;
        }
    }
    return std::string_view::npos;
}

[[nodiscard]] inline double resolveNumericValueImpl(
    std::string_view expr,
    const EvalContext& ctx,
    double fallback,
    int depth) {
    if (depth > kMaxExprDepth) return fallback;
    while (!expr.empty() && expr.front() == ' ') expr.remove_prefix(1);
    while (!expr.empty() && expr.back() == ' ') expr.remove_suffix(1);
    if (expr.empty()) return fallback;

    if (expr.size() >= 4 && expr.starts_with("{{") && expr.ends_with("}}")) {
        expr = expr.substr(2, expr.size() - 4);
        while (!expr.empty() && expr.front() == ' ') expr.remove_prefix(1);
        while (!expr.empty() && expr.back() == ' ') expr.remove_suffix(1);
    }

    auto parseTwoArgs = [&](std::string_view fnPrefix, double& a, double& b) -> bool {
        if (!expr.starts_with(fnPrefix) || expr.back() != ')') return false;
        const std::string_view inner = expr.substr(fnPrefix.size(), expr.size() - fnPrefix.size() - 1);
        const std::size_t comma = findTopLevelComma(inner);
        if (comma == std::string_view::npos) return false;
        a = resolveNumericValueImpl(inner.substr(0, comma), ctx, 0.0, depth + 1);
        b = resolveNumericValueImpl(inner.substr(comma + 1), ctx, 0.0, depth + 1);
        return true;
    };

    double a = 0.0, b = 0.0;
    if (parseTwoArgs("ratio(", a, b)) {
        return b > 1e-6 ? std::clamp(a / b, 0.0, 1.0) : 0.0;
    }
    if (parseTwoArgs("sub(", a, b)) {
        const double v = a - b;
        return std::isfinite(v) ? v : fallback;
    }
    if (parseTwoArgs("add(", a, b)) {
        const double v = a + b;
        return std::isfinite(v) ? v : fallback;
    }
    if (parseTwoArgs("max(", a, b)) return std::max(a, b);
    if (parseTwoArgs("min(", a, b)) return std::min(a, b);

    if (auto val = lookupBinding(expr, ctx)) {
        if (auto n = scalarToNumber(*val)) return std::isfinite(*n) ? *n : fallback;
    }
    const std::string tmp(expr);
    char* endPtr = nullptr;
    const double lit = std::strtod(tmp.c_str(), &endPtr);
    if (endPtr && *endPtr == '\0' && std::isfinite(lit)) return lit;
    return fallback;
}

} // namespace detail

/// 解析单个数值字面量、模板绑定或安全双参表达式（如 `ratio(state.cups, settings.goal)`）。
[[nodiscard]] inline double resolveNumericValue(std::string_view expr, const EvalContext& ctx, double fallback = 0.0) {
    return detail::resolveNumericValueImpl(expr, ctx, fallback, 0);
}

/// 执行声明式组件的本地状态交互动作（带边界夹紧与跨天自动归零支持）。
inline bool applyDeclarativeAction(
    const DeclarativeWidgetSpec& spec,
    std::string_view actionId,
    std::map<std::string, ScalarValue>& state,
    std::string_view todayDateKey = {}) {
    const auto it = spec.actions.find(std::string(actionId));
    if (it == spec.actions.end()) return false;
    const ActionDef& ad = it->second;

    if (ad.op == "resetDaily") {
        if (!todayDateKey.empty()) {
            const auto dayIt = state.find("_day");
            const std::string prevDay = (dayIt != state.end()) ? detail::scalarToString(dayIt->second) : std::string{};
            if (prevDay != todayDateKey) {
                state["_day"] = std::string(todayDateKey);
                state[ad.stateKey] = 0.0;
                return true;
            }
        }
        return false;
    }

    if (ad.op == "increment" || ad.op == "decrement") {
        double cur = 0.0;
        if (auto sit = state.find(ad.stateKey); sit != state.end()) {
            cur = detail::scalarToNumber(sit->second).value_or(0.0);
        } else if (auto initIt = spec.initialState.find(ad.stateKey); initIt != spec.initialState.end()) {
            cur = detail::scalarToNumber(initIt->second).value_or(0.0);
        }
        cur += (ad.op == "increment" ? ad.step : -ad.step);
        if (ad.hasMin) cur = std::max(cur, ad.minVal);
        if (ad.hasMax) cur = std::min(cur, ad.maxVal);
        state[ad.stateKey] = cur;
        return true;
    }
    if (ad.op == "toggle") {
        bool cur = false;
        if (auto sit = state.find(ad.stateKey); sit != state.end()) {
            if (const auto* b = std::get_if<bool>(&sit->second)) cur = *b;
        }
        state[ad.stateKey] = !cur;
        return true;
    }
    if (ad.op == "set") {
        state[ad.stateKey] = ad.setValue;
        return true;
    }
    if (ad.op == "reset") {
        if (auto initIt = spec.initialState.find(ad.stateKey); initIt != spec.initialState.end()) {
            state[ad.stateKey] = initIt->second;
        } else {
            state[ad.stateKey] = 0.0;
        }
        return true;
    }
    return false;
}

/// 将持久化 JSON 字符串合并到声明式组件运行期状态表中（仅接受标量字段）。
inline bool mergeStateJson(std::string_view jsonUtf8, std::map<std::string, ScalarValue>& state) {
    if (jsonUtf8.empty() || jsonUtf8.size() > 16u * 1024u) return false;
    detail::MiniJsonParser parser(jsonUtf8);
    detail::JVal root{};
    std::string err;
    if (!parser.parse(root, err)) return false;
    const auto* obj = root.asObj();
    if (!obj) return false;
    for (const auto& [k, v] : *obj) {
        if (k.empty() || k.size() > 64u) continue;
        state[k] = detail::jvalToScalar(v);
    }
    return true;
}

/// 将声明式组件运行期状态表序列化为紧凑 JSON 对象字符串。
[[nodiscard]] inline std::string serializeStateJson(const std::map<std::string, ScalarValue>& state) {
    auto escapeJson = [](std::string_view s) {
        std::string out;
        out.reserve(s.size() + 4u);
        for (unsigned char c : s) {
            switch (c) {
                case '\"': out += "\\\""; break;
                case '\\': out += "\\\\"; break;
                case '\b': out += "\\b"; break;
                case '\f': out += "\\f"; break;
                case '\n': out += "\\n"; break;
                case '\r': out += "\\r"; break;
                case '\t': out += "\\t"; break;
                default:
                    if (c < 0x20u) {
                        char buf[8];
                        std::snprintf(buf, sizeof(buf), "\\u%04x", static_cast<unsigned>(c));
                        out += buf;
                    } else {
                        out.push_back(static_cast<char>(c));
                    }
                    break;
            }
        }
        return out;
    };

    std::string out = "{";
    bool first = true;
    for (const auto& [k, v] : state) {
        if (!first) out.push_back(',');
        first = false;
        out.push_back('\"');
        out += escapeJson(k);
        out += "\":";
        if (const auto* b = std::get_if<bool>(&v)) {
            out += (*b ? "true" : "false");
        } else if (const auto* d = std::get_if<double>(&v)) {
            if (!std::isfinite(*d)) {
                out += "0";
            } else {
                const double rounded = std::round(*d);
                if (std::abs(*d - rounded) < 1e-6 && std::abs(rounded) < 1e12) {
                    out += std::to_string(static_cast<long long>(rounded));
                } else {
                    char buf[32];
                    std::snprintf(buf, sizeof(buf), "%.4g", *d);
                    out += buf;
                }
            }
        } else if (const auto* s = std::get_if<std::string>(&v)) {
            out.push_back('\"');
            out += escapeJson(*s);
            out.push_back('\"');
        } else {
            out += "null";
        }
    }
    out.push_back('}');
    return out;
}

} // namespace island::declarative_widget

