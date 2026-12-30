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

void testNumericExpressionDepthAndLengthGuards() {
    auto buildNestedAdd = [](std::size_t depth) {
        std::string expr;
        expr.reserve(depth * 7u + 1u);
        for (std::size_t i = 0; i < depth; ++i) {
            expr += "add(1,";
        }
        expr += "1";
        expr.append(depth, ')');
        return expr;
    };

    auto makeRingSpec = [](const std::string& field, const std::string& expr) {
        return std::string(R"({"schemaVersion":1,"id":"expr-guard","name":"表达式守卫","layout":{"type":"ring",")") +
               field + R"(":")" + expr + R"("}})";
    };

    EvalContext ctx{};
    ctx.state["cups"] = 3.0;
    ctx.settings["goal"] = 8.0;

    // 正常 1-4 层及带 {{ ... }} 与空白包裹表达式应正常通过并正确求值
    const std::string wrappedExpr = "  {{ ratio(state.cups, settings.goal) }}  ";
    CHECK(parseAndValidateSpec(makeRingSpec("value", wrappedExpr)).ok);
    CHECK(std::abs(resolveNumericValue(wrappedExpr, ctx, -1.0) - 0.375) < 1e-4);

    // 16 层合法嵌套边界应通过 parseAndValidateSpec 且正确求值（16 个 +1 再加 1 = 17）
    const std::string depth16 = buildNestedAdd(16u);
    const auto res16 = parseAndValidateSpec(makeRingSpec("value", depth16));
    CHECK(res16.ok);
    CHECK(std::abs(resolveNumericValue(depth16, ctx, -99.0) - 17.0) < 1e-6);

    // 17 层嵌套边界必须被 parseAndValidateSpec 拒绝（EXPR_TOO_COMPLEX），且求值安全返回 fallback
    const std::string depth17 = buildNestedAdd(17u);
    const auto res17 = parseAndValidateSpec(makeRingSpec("value", depth17));
    CHECK(!res17.ok);
    CHECK(!res17.errors.empty() && res17.errors[0].code == "EXPR_TOO_COMPLEX");
    CHECK(std::abs(resolveNumericValue(depth17, ctx, 0.42) - 0.42) < 1e-6);

    // max 字段同样受深度与长度保护
    const auto resMax17 = parseAndValidateSpec(makeRingSpec("max", depth17));
    CHECK(!resMax17.ok);
    CHECK(!resMax17.errors.empty() && resMax17.errors[0].code == "EXPR_TOO_COMPLEX");

    // 超过 256 字节的表达式必须被拒绝并返回 fallback
    const std::string overLong = "add(" + std::string(260u, '1') + ",1)";
    const auto resLong = parseAndValidateSpec(makeRingSpec("value", overLong));
    CHECK(!resLong.ok);
    CHECK(!resLong.errors.empty() && resLong.errors[0].code == "EXPR_TOO_COMPLEX");
    CHECK(std::abs(resolveNumericValue(overLong, ctx, 0.25) - 0.25) < 1e-6);

    // 8,500 层嵌套 add(1,...) 栈溢出载荷（约 59.7 KiB < 64 KiB）必须被解析拒绝且运行期求值不崩溃
    const std::string depth8500 = buildNestedAdd(8500u);
    const auto res8500 = parseAndValidateSpec(makeRingSpec("value", depth8500));
    CHECK(!res8500.ok);
    CHECK(!res8500.errors.empty() && res8500.errors[0].code == "EXPR_TOO_COMPLEX");
    CHECK(std::abs(resolveNumericValue(depth8500, ctx, 0.125) - 0.125) < 1e-6);
}

} // namespace

int main() {
    testValidSpecEvaluationAndActions();
    testSandboxSecurityRejectsDangerousSpecs();
    testStateJsonRoundtrip();
    testNumericExpressionDepthAndLengthGuards();
    if (gFailures != 0) {
        std::fprintf(stderr, "declarative_widget_core_test FAILED (%d)\n", gFailures);
        return 1;
    }
    std::printf("declarative_widget_core_test PASS\n");
    return 0;
}

