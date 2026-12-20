#include "clipboard.h"
#include "fuzz_harness.h"

#include <string>

int main() {
    return island::fuzz::runFuzzSuite(
        "clipboard", 0xC119B0A200000005ULL, 256u,
        [](const std::string& payload) {
            island::ClipboardHistory history;
            if (history.loadPinnedJson(payload)) {
                const std::string serialized = history.serializePinnedJson();
                island::ClipboardHistory reloaded;
                (void)reloaded.loadPinnedJson(serialized);
            }
        },
        32768u);
}
