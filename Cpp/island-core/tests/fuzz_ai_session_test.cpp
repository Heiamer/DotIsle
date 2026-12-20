#include "ai_session.h"
#include "fuzz_harness.h"
#include "json_util.h"

#include <string>

int main() {
    using namespace island::ai_session;
    return island::fuzz::runFuzzSuite(
        "ai_session", 0xA15E551000000002ULL, 256u,
        [](const std::string& payload) {
            const auto parsedJson = island::json_util::parseJson(payload);
            (void)parsedJson;

            const auto genericSessions = parseGenericSessionJson(payload, SessionOrigin::WatchFile, 1700000000);
            (void)genericSessions;

            const auto claude = parseClaudeCodeSessionContent(payload, "fuzz-claude", 1700000000);
            (void)claude;

            const auto codex = parseCodexRolloutContent(payload, "fuzz-codex", 1700000000);
            (void)codex;

            const auto gemini = parseGeminiSessionContent(payload, "fuzz-gemini", 1700000000);
            (void)gemini;

            (void)sanitizeApprovalId(payload);
            (void)inferProvider(payload, payload);
            (void)statusFromString(payload);
        },
        32768u);
}
