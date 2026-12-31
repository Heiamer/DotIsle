#include "declarative_widget_core.h"

#include <cmath>
#include <cstdio>
#include <filesystem>
#include <fstream>
#include <sstream>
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

void testSharedContractVectorsAndRuntimeHelpers() {
    namespace fs = std::filesystem;
    const fs::path vecPath = fs::path(__FILE__).parent_path() / ".." / ".." / ".." / "tests" / "declarative_widget_contract_vectors.json";
    std::ifstream in(vecPath, std::ios::binary);
    CHECK(in.good());
    if (in.good()) {
        std::ostringstream ss;
        ss << in.rdbuf();
        const std::string raw = ss.str();
        detail::JVal root;
        std::string err;
        detail::MiniJsonParser parser(raw);
        CHECK(parser.parse(root, err));
        const auto* rootObj = root.asObj();
        CHECK(rootObj != nullptr);
        if (rootObj) {
            const auto it = rootObj->find("vectors");
            CHECK(it != rootObj->end() && it->second.isArr());
            if (it != rootObj->end() && it->second.isArr()) {
                const auto& arr = *it->second.asArr();
                CHECK(arr.size() >= 15u);
                for (const auto& item : arr) {
                    const auto* vo = item.asObj();
                    CHECK(vo != nullptr);
                    if (!vo) continue;
                    const std::string name = detail::getStr(*vo, "name");
                    const bool expectOk = detail::getBool(*vo, "expectOk", false);
                    const bool prependBom = detail::getBool(*vo, "prependBom", false);
                    std::string specJson = detail::getStr(*vo, "specJson");
                    if (prependBom) specJson = std::string("\xEF\xBB\xBF") + specJson;
                    const auto res = parseAndValidateSpec(specJson);
                    if (res.ok != expectOk) {
                        std::fprintf(stderr, "vector '%s' mismatch: expectOk=%d got=%d\n",
                                     name.c_str(), expectOk ? 1 : 0, res.ok ? 1 : 0);
                        ++gFailures;
                    }
                }
            }
        }
    }

    // Test mergeInstanceSettings (defaults + override + range clamping) and applyDailyResetIfNeeded
    const std::string specStr = R"({
        "schemaVersion": 1,
        "id": "water-helper-test",
        "name": "喝水测试",
        "settings": [
            {"key": "goal", "label": "目标", "type": "number", "default": 8, "min": 1, "max": 20},
            {"key": "unit", "label": "单位", "type": "string", "default": "杯"}
        ],
        "initialState": {"cups": 0},
        "actions": {
            "add": {"op": "increment", "stateKey": "cups", "step": 1},
            "midnight": {"op": "resetDaily", "stateKey": "cups"}
        },
        "layouts": {"2x2": {"type": "text", "text": "{{state.cups}}/{{settings.goal}}"}}
    })";
    const auto parsed = parseAndValidateSpec(specStr);
    CHECK(parsed.ok);

    std::map<std::string, ScalarValue> mergedSettings;
    mergeInstanceSettings(parsed.spec, R"({"goal": 99, "unit": "ml"})", mergedSettings);
    CHECK(std::get<double>(mergedSettings["goal"]) == 20.0);
    CHECK(std::get<std::string>(mergedSettings["unit"]) == "ml");

    mergeInstanceSettings(parsed.spec, R"({"settings": {"goal": 12}})", mergedSettings);
    CHECK(std::get<double>(mergedSettings["goal"]) == 12.0);
    CHECK(std::get<std::string>(mergedSettings["unit"]) == "杯");

    std::map<std::string, ScalarValue> st = parsed.spec.initialState;
    st["cups"] = 6.0;
    CHECK(!applyDailyResetIfNeeded(parsed.spec, st, ""));
    CHECK(std::get<double>(st["cups"]) == 6.0);
    CHECK(applyDailyResetIfNeeded(parsed.spec, st, "2026-06-01"));
    CHECK(std::get<double>(st["cups"]) == 0.0);
    st["cups"] = 3.0;
    CHECK(!applyDailyResetIfNeeded(parsed.spec, st, "2026-06-01"));
    CHECK(std::get<double>(st["cups"]) == 3.0);
    CHECK(applyDailyResetIfNeeded(parsed.spec, st, "2026-06-02"));
    CHECK(std::get<double>(st["cups"]) == 0.0);
}

} // namespace

int main() {
    testValidSpecEvaluationAndActions();
    testSandboxSecurityRejectsDangerousSpecs();
    testStateJsonRoundtrip();
    testSharedContractVectorsAndRuntimeHelpers();
    if (gFailures != 0) {
        std::fprintf(stderr, "declarative_widget_core_test FAILED (%d)\n", gFailures);
        return 1;
    }
    std::printf("declarative_widget_core_test PASS\n");
    return 0;
}

