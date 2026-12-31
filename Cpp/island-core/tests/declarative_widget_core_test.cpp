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

void testNumericOverflowAndRangeValidation() {
    // 1. 巨型 width / height / fontWeight / schemaVersion / series 必须在 UBSan 下零 UB 并被安全拒绝
    const auto hugeWidth = parseAndValidateSpec(R"({
        "schemaVersion": 1,
        "id": "huge-width",
        "name": "超界宽度",
        "layout": {"type": "box", "width": 1e100, "height": -1e100}
    })");
    CHECK(!hugeWidth.ok);
    bool hasRangeErr = false;
    for (const auto& err : hugeWidth.errors) {
        if (err.code == "NUMERIC_OUT_OF_RANGE") hasRangeErr = true;
    }
    CHECK(hasRangeErr);

    const auto hugeSeries = parseAndValidateSpec(R"({
        "schemaVersion": 1,
        "id": "huge-series",
        "name": "超界折线",
        "layout": {"type": "sparkline", "series": [1e100, -1e100, 2.5]}
    })");
    CHECK(!hugeSeries.ok);

    const auto hugeWeight = parseAndValidateSpec(R"({
        "schemaVersion": 1,
        "id": "huge-weight",
        "name": "超界字重",
        "layout": {"type": "text", "text": "hello", "fontWeight": 1e30}
    })");
    CHECK(hugeWeight.ok);
    const auto* hwLay = selectLayoutForSize(hugeWeight.spec, "small");
    CHECK(hwLay != nullptr && hwLay->fontWeight == 800);

    const auto negWeight = parseAndValidateSpec(R"({
        "schemaVersion": 1,
        "id": "neg-weight",
        "name": "负超界字重",
        "layout": {"type": "text", "text": "hello", "fontWeight": -1e30}
    })");
    CHECK(negWeight.ok);
    const auto* nwLay = selectLayoutForSize(negWeight.spec, "small");
    CHECK(nwLay != nullptr && nwLay->fontWeight == 300);

    const auto hugeSchema = parseAndValidateSpec(R"({
        "schemaVersion": 1e30,
        "id": "huge-schema",
        "name": "超界版本",
        "layout": {"type": "text", "text": "hello"}
    })");
    CHECK(!hugeSchema.ok);
}

} // namespace

int main() {
    testValidSpecEvaluationAndActions();
    testSandboxSecurityRejectsDangerousSpecs();
    testStateJsonRoundtrip();
    testNumericOverflowAndRangeValidation();
    if (gFailures != 0) {
        std::fprintf(stderr, "declarative_widget_core_test FAILED (%d)\n", gFailures);
        return 1;
    }
    std::printf("declarative_widget_core_test PASS\n");
    return 0;
}

