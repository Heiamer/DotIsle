#include "fuzz_harness.h"
#include "online_lyrics_codec.h"

#include <cstdint>
#include <string>
#include <vector>

int main() {
    using namespace island::lyrics_codec;
    return island::fuzz::runFuzzSuite(
        "online_lyrics", 0x1721C50000000003ULL, 256u,
        [](const std::string& payload) {
            const auto krc = decryptKrc(payload);
            if (krc && !krc->empty()) {
                const auto lines = parseWordLines(*krc, "Krc");
                (void)serializeToEnhancedLrc(lines);
            }

            const auto qrc = decryptQrc(payload);
            if (qrc && !qrc->empty()) {
                const auto lines = parseWordLines(*qrc, "Qrc");
                (void)serializeToEnhancedLrc(lines);
            }

            const auto lrcLines = parseLrcLines(payload);
            (void)serializeToEnhancedLrc(lrcLines);

            (void)parseWordLines(payload, "Krc");
            (void)parseWordLines(payload, "Qrc");
            (void)parseWordLines(payload, "Yrc");
            (void)decodeKrcToEnhancedLrc(payload);
            (void)unwrapQrcXml(payload);
            (void)base64Decode(payload);

            std::vector<uint8_t> raw(payload.begin(), payload.end());
            (void)zlibInflate(raw.data(), raw.size());
        },
        16384u);
}
