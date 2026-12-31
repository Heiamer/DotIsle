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

void testTypographyProgressAndSettingsMerge() {
    const std::string specJson = R"json({
      "schemaVersion": 1,
      "id": "batch8-rich-card",
      "name": "Batch 8 声明式富排版",
      "settings": [
        {"key": "goal", "label": "目标", "type": "number", "default": 8, "min": 1, "max": 20},
        {"key": "showSub", "label": "副标题", "type": "boolean", "default": true},
        {"key": "titleText", "label": "标题", "type": "string", "default": "默认"}
      ],
      "initialState": {"done": 4, "ratio": 0.65},
      "layouts": {
        "2x2": {
          "type": "column",
          "children": [
            {"type": "text", "text": "{{settings.titleText}}", "maxLines": 9, "textAlign": "center"},
            {"type": "text", "text": "right", "maxLines": 0, "textAlign": "right"},
            {"type": "progressBar", "value": "{{state.done}}", "max": "{{settings.goal}}"}
          ]
        }
      }
    })json";

    const auto parsed = parseAndValidateSpec(specJson);
    CHECK(parsed.ok);
    const auto& root = parsed.spec.layouts.at("2x2");
    CHECK(root.children.size() == 3u);
    CHECK(root.children[0].maxLines == 4);
    CHECK(root.children[0].textAlign == "center");
    CHECK(root.children[1].maxLines == 1);
    CHECK(root.children[1].textAlign == "right");

    EvalContext ctx{};
    ctx.state = parsed.spec.initialState;
    for (const auto& sd : parsed.spec.settings) {
        ctx.settings[sd.key] = sd.defaultValue;
    }

    // 有效分母：4 / 8 = 0.5
    const float fValid = resolveProgressFraction("{{state.done}}", "{{settings.goal}}", ctx);
    CHECK(fValid > 0.49f && fValid < 0.51f);

    // 无效/零分母：诚实返回 0.0
    ctx.settings["goal"] = 0.0;
    CHECK(resolveProgressFraction("{{state.done}}", "{{settings.goal}}", ctx) == 0.0f);
    CHECK(resolveProgressFraction("{{state.done}}", "{{settings.missing}}", ctx) == 0.0f);

    // 未提供 maxExpr：直接夹紧 [0, 1]
    const float fDirect = resolveProgressFraction("{{state.ratio}}", "", ctx);
    CHECK(fDirect > 0.64f && fDirect < 0.66f);

    // mergeSettingsJson：白名单过滤 + 数值范围夹紧 + 非法类型忽略
    const bool merged = mergeSettingsJson(
        R"json({"goal": 99, "showSub": false, "titleText": "自定义", "injected": "evil"})json",
        parsed.spec.settings,
        ctx.settings);
    CHECK(merged);
    CHECK(std::get<double>(ctx.settings["goal"]) == 20.0);
    CHECK(std::get<bool>(ctx.settings["showSub"]) == false);
    CHECK(std::get<std::string>(ctx.settings["titleText"]) == "自定义");
    CHECK(ctx.settings.find("injected") == ctx.settings.end());

    // 非法类型不应覆盖合法值
    const bool wrongType = mergeSettingsJson(R"json({"goal": "not-a-number"})json", parsed.spec.settings, ctx.settings);
    CHECK(!wrongType);
    CHECK(std::get<double>(ctx.settings["goal"]) == 20.0);
}

} // namespace

int main() {
    testValidSpecEvaluationAndActions();
    testSandboxSecurityRejectsDangerousSpecs();
    testStateJsonRoundtrip();
    testTypographyProgressAndSettingsMerge();
    if (gFailures != 0) {
        std::fprintf(stderr, "declarative_widget_core_test FAILED (%d)\n", gFailures);
        return 1;
    }
    std::printf("declarative_widget_core_test PASS\n");
    return 0;
}

