#include "fuzz_harness.h"
#include "netease_pe_parser.h"

#include <algorithm>
#include <cstdint>
#include <optional>
#include <span>
#include <string>
#include <utility>
#include <vector>

namespace {

class BufferMemoryReader final : public island::netease_pe::IMemoryReader {
public:
    BufferMemoryReader(uint64_t baseAddr, std::vector<uint8_t> bytes) : base_(baseAddr), bytes_(std::move(bytes)) {}

    [[nodiscard]] std::optional<std::vector<uint8_t>> read(uint64_t addr, size_t len) const override {
        if (len == 0u) return std::vector<uint8_t>{};
        if (addr < base_) return std::nullopt;
        const uint64_t off = addr - base_;
        if (off >= bytes_.size() || len > bytes_.size() - static_cast<size_t>(off)) return std::nullopt;
        const auto start = static_cast<std::ptrdiff_t>(off);
        return std::vector<uint8_t>(bytes_.begin() + start, bytes_.begin() + start + static_cast<std::ptrdiff_t>(len));
    }

private:
    uint64_t base_ = 0;
    std::vector<uint8_t> bytes_;
};

} // namespace

int main() {
    using namespace island::netease_pe;
    return island::fuzz::runFuzzSuite(
        "netease_pe", 0x9E7EA5E000000006ULL, 256u,
        [](const std::string& payload) {
            std::vector<uint8_t> raw(payload.begin(), payload.end());
            constexpr uint64_t kBase = 0x140000000ULL;
            BufferMemoryReader mem(kBase, raw);

            auto image = PeImage::parse(raw);
            if (image) {
                (void)image->section(0x1000u, 16u);
                (void)image->executable(0x1000u, 4u);
                (void)image->writable(0x2000u, 4u);
                (void)image->at(0x1000u, 16u);
                (void)image->rvaOf(image->base + 0x1000u);

                Layout layout{};
                layout.audio = 0x1000u;
                layout.info = 0x1020u;
                layout.secondary = 0x1040u;
                layout.secondaryOffset = 8u;
                layout.idFields = {16u, 48u};
                std::optional<std::pair<size_t, size_t>> link;
                std::optional<size_t> idField;
                (void)readIdentity(*image, kBase, layout, std::span<const uint8_t>(raw), mem, link, idField);
            }

            const std::span<const uint8_t> view(raw);
            (void)parsePlayId(view, 8u, mem);
            (void)parsePlayId(view, 4u, mem);
            if (raw.size() > 16u) {
                (void)parsePlayId(view.subspan(8u), 8u, mem);
            }
        },
        32768u);
}
