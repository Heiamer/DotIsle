#include "declarative_widget_core.h"

#include <cmath>
#include <cstdio>
#include <string>

namespace {

int gFailures = 0;

void check(bool cond, const char* expr, int line) {
    if (!cond) {
        std::fprintf(stderr, "[FAIL] line %d: %s\n", line, expr);
        ++gFailures;
    }
}

#define CHECK(expr) check((expr), #expr, __LINE__)

using namespace island::declarative_widget;

void testValidSpecEvaluationAndActions() {
    const std::string specJson = R"json({
        "schemaVersion": 1,
        "id": "water-counter",
        "name": "每日喝水打卡",
        "description": "点一下记一杯水",
        "author": "DotIsle",
        "version": "1.0.0",
        "supportedSizes": ["2x2", "4x2"],
        "permissions": {
            "allowedHosts": ["api.github.com"],
            "allowSystemMetrics": true,
            "allowOpenUrl": false
        },
        "settings": [
            {"key": "goal", "label": "每日目标杯数", "type": "number", "default": 8, "min": 1, "max": 20}
        ],
        "initialState": {"cups": 3},
        "actions": {
            "add": {"op": "increment", "key": "cups", "step": 1, "min": 0, "max": 20},
            "resetToday": {"op": "resetDaily", "key": "cups"}
        },
        "layouts": {
            "2x2": {
                "type": "column",
                "pad": 16,
                "gap": 10,
                "children": [
                    {"type": "ring", "value": "ratio(state.cups, settings.goal)", "label": "{{state.cups}}/{{settings.goal}}", "color": "blue", "transition": "spring"},
                    {"type": "button", "text": "喝一杯", "action": "add", "color": "blue"}
                ]
            },
            "4x2": {
                "type": "row",
                "pad": 16,
                "gap": 14,
                "children": [
                    {"type": "ring", "value": "ratio(state.cups, settings.goal)", "label": "{{state.cups}}/{{settings.goal}}", "color": "blue"},
                    {
                        "type": "column",
                        "grow": 1,
                        "gap": 6,
                        "children": [
                            {"type": "text", "text": "今天喝水", "fontSize": 15, "fontWeight": 700},
                            {"type": "text", "text": "CPU {{metrics.cpu}}% · {{time.HH}}:{{time.MM}}", "fontSize": 12},
                            {"type": "button", "text": "喝一杯", "action": "add", "color": "blue"}
                        ]
                    }
                ]
            }
        }
    })json";

    const auto parsed = parseAndValidateSpec(specJson);
    CHECK(parsed.ok);
    CHECK(parsed.errors.empty());
    CHECK(parsed.spec.id == "water-counter");
    CHECK(parsed.spec.permissions.allowedHosts.size() == 1u);
    CHECK(parsed.spec.permissions.allowedHosts[0] == "api.github.com");

    const auto* laySmall = selectLayoutForSize(parsed.spec, "small");
    CHECK(laySmall != nullptr && laySmall->type == "column");
    const auto* layMed = selectLayoutForSize(parsed.spec, "medium");
    CHECK(layMed != nullptr && layMed->type == "row");

    EvalContext ctx{};
    ctx.state = parsed.spec.initialState;
    ctx.settings["goal"] = 8.0;
    ctx.cpuPct = 42.f;
    ctx.hourText = "09";
    ctx.minuteText = "30";
    ctx.dateKey = "2026-12-29";

    CHECK(resolveTemplateText("{{state.cups}}/{{settings.goal}}", ctx) == "3/8");
    CHECK(resolveTemplateText("CPU {{metrics.cpu}}% · {{time.HH}}:{{time.MM}}", ctx) == "CPU 42% · 09:30");
    CHECK(resolveTemplateText("未知 {{state.missing}}", ctx) == "未知 --");
    CHECK(std::abs(resolveNumericValue("ratio(state.cups, settings.goal)", ctx) - 0.375) < 1e-4);

    // 交互状态变更与跨天归零
    CHECK(applyDeclarativeAction(parsed.spec, "add", ctx.state, "2026-12-29"));
    CHECK(resolveTemplateText("{{state.cups}}", ctx) == "4");
    CHECK(applyDeclarativeAction(parsed.spec, "resetToday", ctx.state, "2026-12-29"));
    CHECK(resolveTemplateText("{{state.cups}}", ctx) == "0");
    // 同一天重复触发 resetDaily 不再清零
    CHECK(applyDeclarativeAction(parsed.spec, "add", ctx.state, "2026-12-29"));
    CHECK(!applyDeclarativeAction(parsed.spec, "resetToday", ctx.state, "2026-12-29"));
    CHECK(resolveTemplateText("{{state.cups}}", ctx) == "1");
    // 跨天后自动归零
    CHECK(applyDeclarativeAction(parsed.spec, "resetToday", ctx.state, "2026-12-30"));
    CHECK(resolveTemplateText("{{state.cups}}", ctx) == "0");
}

void testSandboxSecurityRejectsDangerousSpecs() {
    // 1) 禁止 shell / command / exec 字段
    const auto shellAttempt = parseAndValidateSpec(R"({
        "schemaVersion": 1,
        "id": "bad-shell",
        "name": "危险组件",
        "command": "cmd /c calc",
        "layout": {"type": "text", "text": "hi"}
    })");
    CHECK(!shellAttempt.ok);

    // 2) 禁止内网/localhost/IP 白名单域名
    const auto ssrfAttempt = parseAndValidateSpec(R"({
        "schemaVersion": 1,
        "id": "bad-host",
        "name": "SSRF测试",
        "permissions": {"allowedHosts": ["127.0.0.1", "localhost", "*.evil.com"]},
        "layout": {"type": "text", "text": "hi"}
    })");
    CHECK(!ssrfAttempt.ok);
    CHECK(ssrfAttempt.errors.size() >= 3u);

    // 3) 未知原语类型拦截
    const auto badNode = parseAndValidateSpec(R"({
        "schemaVersion": 1,
        "id": "bad-node",
        "name": "非法原语",
        "layout": {"type": "webview", "text": "<script>alert(1)</script>"}
    })");
    CHECK(!badNode.ok);

    // 4) 恶意超深嵌套拦截（防栈溢出）
    std::string deep = R"({"schemaVersion":1,"id":"deep-1","name":"深层测试","layout":)";
    for (int i = 0; i < 16; ++i) deep += R"({"type":"box","children":[)";
    deep += R"({"type":"text","text":"leaf"})";
    for (int i = 0; i < 16; ++i) deep += "]}";
    deep += "}";
    const auto deepRes = parseAndValidateSpec(deep);
    CHECK(!deepRes.ok);
}

void testStateJsonRoundtrip() {
    std::map<std::string, ScalarValue> state;
    state["cups"] = 5.0;
    state["done"] = true;
    state["note"] = std::string("喝水 \"达标\"");

    const std::string encoded = serializeStateJson(state);
    std::map<std::string, ScalarValue> restored;
    restored["cups"] = 0.0;
    CHECK(mergeStateJson(encoded, restored));
    CHECK(std::get<double>(restored["cups"]) == 5.0);
    CHECK(std::get<bool>(restored["done"]) == true);
    CHECK(std::get<std::string>(restored["note"]) == "喝水 \"达标\"");
    CHECK(!mergeStateJson("{bad", restored));
}

void testSecurityBoundariesAndDeepExpressions() {
    EvalContext ctx{};
    ctx.state["cups"] = 3.0;
    ctx.settings["goal"] = 8.0;

    // 1) 8,500 层嵌套 add(1,...) 表达式防栈溢出（在 1 MiB 线程栈下必须安全返回有限值）
    std::string deepExpr;
    constexpr int kDeepLevels = 8500;
    deepExpr.reserve(static_cast<std::size_t>(kDeepLevels) * 7u + 4u);
    for (int i = 0; i < kDeepLevels; ++i) deepExpr += "add(1,";
    deepExpr += "1";
    for (int i = 0; i < kDeepLevels; ++i) deepExpr.push_back(')');
    const double deepVal = resolveNumericValue(deepExpr, ctx, -1.0);
    CHECK(std::isfinite(deepVal));

    // 2) 括号感知逗号切分：支持嵌套表达式求值
    CHECK(std::abs(resolveNumericValue("add(min(1,2), 3)", ctx) - 4.0) < 1e-6);
    CHECK(std::abs(resolveNumericValue("max(sub(10, 3), add(2, 4))", ctx) - 7.0) < 1e-6);
    CHECK(std::abs(resolveNumericValue("ratio(add(1, 3), max(4, 8))", ctx) - 0.5) < 1e-6);

    // 3) isSafeAllowedHost 拦截十六进制 IPv4（0x7f.0.0.1）、八进制 IPv4 与空标签域名（foo..bar）
    CHECK(!detail::isSafeAllowedHost("0x7f.0.0.1"));
    CHECK(!detail::isSafeAllowedHost("0x7f.0x0.0x0.0x1"));
    CHECK(!detail::isSafeAllowedHost("0177.0.0.1"));
    CHECK(!detail::isSafeAllowedHost("foo..bar"));
    CHECK(!detail::isSafeAllowedHost("-bad.example.com"));
    CHECK(!detail::isSafeAllowedHost("bad-.example.com"));
    CHECK(detail::isSafeAllowedHost("api.github.com"));

    // 4) MiniJsonParser::parseString 拦截孤立 UTF-16 代理项（\uD800 / \uDC00），放行合法代理对
    const auto loneHigh = parseAndValidateSpec(
        R"({"schemaVersion":1,"id":"surr-hi","name":"孤立高代理\uD800","layout":{"type":"text","text":"x"}})");
    CHECK(!loneHigh.ok);
    const auto loneLow = parseAndValidateSpec(
        R"({"schemaVersion":1,"id":"surr-lo","name":"孤立低代理\uDC00","layout":{"type":"text","text":"x"}})");
    CHECK(!loneLow.ok);
    const auto validPair = parseAndValidateSpec(
        R"({"schemaVersion":1,"id":"surr-ok","name":"合法表情\uD83D\uDE00","layout":{"type":"text","text":"ok"}})");
    CHECK(validPair.ok);

    // 5) parseNode 拒绝 1e308 导致的 float +inf（包括尺寸字段与 series 数组）
    const auto infWidth = parseAndValidateSpec(
        R"({"schemaVersion":1,"id":"inf-w","name":"溢出宽度","layout":{"type":"box","width":1e308}})");
    CHECK(!infWidth.ok);
    const auto infSeries = parseAndValidateSpec(
        R"({"schemaVersion":1,"id":"inf-s","name":"溢出序列","layout":{"type":"sparkline","series":[1,1e308]}})");
    CHECK(!infSeries.ok);

    // 6) 嵌套 layout 节点中的 command / shell 禁用字段必须被递归拦截
    const auto nestedCmd = parseAndValidateSpec(R"({
        "schemaVersion": 1,
        "id": "nested-cmd",
        "name": "嵌套命令注入",
        "layout": {
            "type": "column",
            "children": [
                {"type": "text", "text": "ok", "command": "calc.exe"}
            ]
        }
    })");
    CHECK(!nestedCmd.ok);
    bool sawForbidden = false;
    for (const auto& e : nestedCmd.errors) {
        if (e.code == "SANDBOX_FORBIDDEN_FIELD") sawForbidden = true;
    }
    CHECK(sawForbidden);

    const auto nestedShell = parseAndValidateSpec(R"({
        "schemaVersion": 1,
        "id": "nested-shell",
        "name": "嵌套Shell注入",
        "layouts": {
            "2x2": {
                "type": "box",
                "shell": "powershell -enc AAA"
            }
        }
    })");
    CHECK(!nestedShell.ok);
}

} // namespace

int main() {
    testValidSpecEvaluationAndActions();
    testSandboxSecurityRejectsDangerousSpecs();
    testStateJsonRoundtrip();
    testSecurityBoundariesAndDeepExpressions();
    if (gFailures != 0) {
        std::fprintf(stderr, "declarative_widget_core_test FAILED (%d)\n", gFailures);
        return 1;
    }
    std::printf("declarative_widget_core_test PASS\n");
    return 0;
}

