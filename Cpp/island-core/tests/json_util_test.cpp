#include "json_util.h"

#include <cmath>
#include <cstdio>
#include <cstdlib>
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

void testEscaping() {
    using island::json_util::appendJsonString;
    using island::json_util::escapeJsonString;

    CHECK(escapeJsonString("") == "\"\"");
    CHECK(escapeJsonString("hello") == "\"hello\"");
    CHECK(escapeJsonString("a\"b\\c\b\f\n\r\t") == "\"a\\\"b\\\\c\\b\\f\\n\\r\\t\"");

    std::string ctrl;
    ctrl.push_back('\x00');
    ctrl.push_back('\x01');
    ctrl.push_back('\x1f');
    CHECK(escapeJsonString(ctrl) == "\"\\u0000\\u0001\\u001f\"");

    std::string out = "key:";
    appendJsonString(out, "val\"1\n");
    CHECK(out == "key:\"val\\\"1\\n\"");

    // Non-ASCII UTF-8 bytes pass through untouched.
    const std::string cjk = "\xE7\x82\xB9\xE5\xB1\xBF"; // 点屿
    CHECK(escapeJsonString(cjk) == "\"" + cjk + "\"");
}

void testDomPrimitivesAndSurrogates() {
    using namespace island::json_util;

    const auto root = parseJson(R"({
        "nullVal": null,
        "boolT": true,
        "boolF": false,
        "intVal": -42,
        "floatVal": 3.5,
        "ascii": "hi\n\"\\\/",
        "bmp": "\u4E2D\u6587",
        "emoji": "\uD83D\uDE00",
        "loneHigh": "\uD83D",
        "loneLow": "\uDE00",
        "arr": [1, "two", {"nested": true}]
    })");
    CHECK(root.has_value());
    CHECK(root->isObject());
    CHECK(root->find("nullVal") != nullptr && root->find("nullVal")->isNull());
    CHECK(root->find("boolT")->isBool() && root->find("boolT")->asBool() == true);
    CHECK(root->find("boolF")->isBool() && root->find("boolF")->asBool() == false);
    CHECK(root->find("intVal")->isNumber() && std::fabs(root->find("intVal")->asNumber() - (-42.0)) < 1e-9);
    CHECK(std::fabs(root->find("floatVal")->asNumber() - 3.5) < 1e-9);
    CHECK(root->find("ascii")->asString() == "hi\n\"\\/");
    CHECK(root->find("bmp")->asString() == "\xE4\xB8\xAD\xE6\x96\x87"); // 中文
    CHECK(root->find("emoji")->asString() == "\xF0\x9F\x98\x80");       // 😀 (U+1F600)
    CHECK(!root->find("loneHigh")->asString().empty());
    CHECK(!root->find("loneLow")->asString().empty());

    const JsonValue* arr = root->find("arr");
    CHECK(arr != nullptr && arr->isArray() && arr->arrVal.size() == 3);
    CHECK(std::fabs(arr->arrVal[0].asNumber() - 1.0) < 1e-9);
    CHECK(arr->arrVal[1].asString() == "two");
    CHECK(arr->arrVal[2].find("nested") != nullptr && arr->arrVal[2].find("nested")->asBool());
}

void testDomOptionsAndLimits() {
    using namespace island::json_util;

    // UTF-8 BOM handling.
    const std::string withBom = "\xEF\xBB\xBF{\"k\": 123}";
    CHECK(!parseJson(withBom, ParseOptions{.stripBom = false}).has_value());
    const auto bomParsed = parseJson(withBom, ParseOptions{.stripBom = true});
    CHECK(bomParsed.has_value());
    CHECK(bomParsed->find("k") != nullptr && std::fabs(bomParsed->find("k")->asNumber() - 123.0) < 1e-9);

    // Duplicate key overwrites in place while preserving insertion order.
    const auto ordered = parseJson(R"({"a":1,"b":2,"a":3,"c":4})");
    CHECK(ordered.has_value());
    CHECK(ordered->objVal.size() == 3);
    CHECK(ordered->objVal[0].first == "a" && std::fabs(ordered->objVal[0].second.asNumber() - 3.0) < 1e-9);
    CHECK(ordered->objVal[1].first == "b" && std::fabs(ordered->objVal[1].second.asNumber() - 2.0) < 1e-9);
    CHECK(ordered->objVal[2].first == "c" && std::fabs(ordered->objVal[2].second.asNumber() - 4.0) < 1e-9);

    // requireEof behavior.
    CHECK(!parseJson("{\"a\":1} trailing", ParseOptions{.requireEof = true}).has_value());
    CHECK(parseJson("{\"a\":1} trailing", ParseOptions{.requireEof = false}).has_value());

    // lenientEscapes behavior.
    CHECK(!parseJson("\"\\a\"", ParseOptions{.lenientEscapes = false}).has_value());
    const auto lenient = parseJson("\"\\a\"", ParseOptions{.lenientEscapes = true});
    CHECK(lenient.has_value() && lenient->asString() == "a");

    // Depth guard (32 and 64).
    auto makeNested = [](int depth) {
        std::string s(static_cast<size_t>(depth), '[');
        s += "1";
        s.append(static_cast<size_t>(depth), ']');
        return s;
    };
    CHECK(parseJson(makeNested(32), ParseOptions{.maxDepth = 32}).has_value());
    CHECK(!parseJson(makeNested(33), ParseOptions{.maxDepth = 32}).has_value());
    CHECK(parseJson(makeNested(64), ParseOptions{.maxDepth = 64}).has_value());
    CHECK(!parseJson(makeNested(65), ParseOptions{.maxDepth = 64}).has_value());

    // Malformed inputs.
    CHECK(!parseJson("").has_value());
    CHECK(!parseJson("   ").has_value());
    CHECK(!parseJson("{\"a\":}").has_value());
    CHECK(!parseJson("{\"a\":1,}").has_value());
    CHECK(!parseJson("[1,2,]").has_value());
    CHECK(!parseJson("\"unterminated").has_value());
    CHECK(!parseJson("\"\\u123\"").has_value());
    CHECK(!parseJson("\"\\u123G\"").has_value());
}

void testJsonCursor() {
    using namespace island::json_util;

    const std::string payload =
        R"( { "name": "DotIsle \uD83D\uDE00", "ok": true, "neg": -7, "u": 42, "f": 9.6, "skip": {"a":[1,2,null,false]}, "end": 5 } )";

    // Test brace initialization {src, 0} as used by calendar_sync / unread_inbox / clipboard.
    JsonCursor cur{payload, 0};
    CHECK(cur.consume('{'));

    std::string key;
    std::string name;
    bool ok = false;
    int64_t neg = 0;
    uint64_t u = 0;
    int64_t rounded = 0;
    int endVal = 0;

    CHECK(cur.parseString(key) && key == "name" && cur.consume(':') && cur.parseString(name));
    CHECK(name == "DotIsle \xF0\x9F\x98\x80");
    CHECK(cur.consume(','));

    CHECK(cur.parseString(key) && key == "ok" && cur.consume(':') && cur.parseBool(ok) && ok);
    CHECK(cur.consume(','));

    CHECK(cur.parseString(key) && key == "neg" && cur.consume(':') && cur.parseInt64(neg) && neg == -7);
    CHECK(cur.consume(','));

    CHECK(cur.parseString(key) && key == "u" && cur.consume(':') && cur.parseUint64(u) && u == 42u);
    CHECK(cur.consume(','));

    CHECK(cur.parseString(key) && key == "f" && cur.consume(':') && cur.parseInt64(rounded) && rounded == 10);
    CHECK(cur.consume(','));

    CHECK(cur.parseString(key) && key == "skip" && cur.consume(':') && cur.skipValue());
    CHECK(cur.consume(','));

    CHECK(cur.parseString(key) && key == "end" && cur.consume(':') && cur.parseInt(endVal) && endVal == 5);
    CHECK(cur.consume('}'));

    // Test cursor depth guard on skipValue.
    std::string deep(70, '[');
    deep += "0";
    deep.append(70, ']');
    JsonCursor deepCur(deep);
    CHECK(!deepCur.skipValue());

    // Test cursor rejects malformed number/string.
    JsonCursor badCur("{\"a\": \"unterminated");
    CHECK(badCur.consume('{'));
    CHECK(badCur.parseString(key) && badCur.consume(':'));
    CHECK(!badCur.skipValue());

    // Test cursor automatically strips leading UTF-8 BOM (\xEF\xBB\xBF).
    {
        const std::string bomJson = "\xEF\xBB\xBF  {\"bom\": true, \"num\": 42}";
        JsonCursor bomCur{bomJson, 0};
        CHECK(bomCur.pos == 3);
        CHECK(bomCur.consume('{'));
        std::string k;
        bool b = false;
        int n = 0;
        CHECK(bomCur.parseString(k) && k == "bom" && bomCur.consume(':') && bomCur.parseBool(b) && b);
        CHECK(bomCur.consume(','));
        CHECK(bomCur.parseString(k) && k == "num" && bomCur.consume(':') && bomCur.parseInt(n) && n == 42);
        CHECK(bomCur.consume('}'));

        // Default-constructed cursor with src assigned afterwards also strips BOM via skipWs().
        JsonCursor lateCur;
        lateCur.src = bomJson;
        CHECK(lateCur.consume('{'));

        // Short input (< 3 bytes) and non-zero startPos remain safe.
        JsonCursor shortCur("\xEF\xBB");
        CHECK(shortCur.pos == 0);
        CHECK(!shortCur.consume('{'));

        JsonCursor offsetCur(bomJson, 3);
        CHECK(offsetCur.pos == 3);
        CHECK(offsetCur.consume('{'));
    }
}

} // namespace

int main() {
    testEscaping();
    testDomPrimitivesAndSurrogates();
    testDomOptionsAndLimits();
    testJsonCursor();
    if (gFailures != 0) {
        std::fprintf(stderr, "json_util_test FAILED (%d failures)\n", gFailures);
        return 1;
    }
    std::printf("json_util_test PASSED\n");
    return 0;
}
