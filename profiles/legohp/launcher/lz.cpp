#include "lz.hpp"

namespace spookycerberus {

bool is_packed(const std::uint8_t *data, std::size_t size, std::size_t limit) {
    if (size < 7u || data[0] != 0x34u) return false;
    const std::size_t unpacked = data[1] | (data[2] << 8u) | (data[3] << 16u) | (std::size_t{data[4]} << 24u);
    return unpacked > 0u && unpacked <= limit;
}

std::vector<std::uint8_t> unpack(const std::uint8_t *data, std::size_t size, std::size_t *used) {
    if (!is_packed(data, size)) return {};
    const std::size_t total = data[1] | (data[2] << 8u) | (data[3] << 16u) | (std::size_t{data[4]} << 24u);
    std::vector<std::uint8_t> out;
    out.reserve(total);
    std::size_t at = 6u;
    unsigned control = data[5], left = 8u;
    bool short_of_input = false;
    const auto next = [&]() -> unsigned {
        if (at >= size) {
            short_of_input = true;
            return 0u;
        }
        return data[at++];
    };
    const auto bit = [&]() -> unsigned {
        const unsigned b = control & 1u;
        control >>= 1u;
        if (--left == 0u) control = next(), left = 8u;
        return b;
    };
    while (out.size() < total && !short_of_input) {
        const unsigned byte = next();
        if (byte < 0x80u || bit() == 0u) {
            out.push_back(static_cast<std::uint8_t>(byte));
            continue;
        }
        std::size_t back, count;
        if (bit() == 0u) {
            const unsigned b2 = next();
            back = ((256u - byte) << 4u) - (b2 >> 4u);
            count = (b2 & 15u) + 3u;
        } else {
            const unsigned b2 = next(), b3 = next();
            back = ((256u - byte) << 8u) - b2;
            count = b3 + 4u;
        }
        if (back == 0u || back > out.size()) return {};
        for (std::size_t i = 0; i < count && out.size() < total; ++i) out.push_back(out[out.size() - back]);
    }
    if (out.size() != total) return {};
    if (used != nullptr) *used = at;
    return out;
}

}  // namespace spookycerberus
