#include "fib.hpp"

#include <algorithm>
#include <array>
#include <cstring>
#include <stdexcept>

namespace spookycerberus {
namespace {

std::uint32_t u32(const std::uint8_t *p) { return p[0] | p[1] << 8u | p[2] << 16u | static_cast<std::uint32_t>(p[3]) << 24u; }

const std::array<std::uint32_t, 256> &crc_table() {
    static const std::array<std::uint32_t, 256> table = [] {
        std::array<std::uint32_t, 256> t{};
        for (std::uint32_t i = 0; i < 256u; ++i) {
            std::uint32_t c = i;
            for (int k = 0; k < 8; ++k) c = (c & 1u) ? 0xEDB88320u ^ (c >> 1u) : c >> 1u;
            t[i] = c;
        }
        return t;
    }();
    return table;
}

constexpr std::uint32_t kCompressed = 0x40000000u;  // the top bits of a size: 1 = packed
constexpr std::uint32_t kPiece = 0x8000u;           // big files are packed 32 KB at a time

}  // namespace

std::uint32_t FibArchive::hash(std::string_view name) {
    std::uint32_t crc = 0xFFFFFFFFu;
    for (char c : name) {
        unsigned char b = static_cast<unsigned char>(c);
        if (b >= 'A' && b <= 'Z') b = static_cast<unsigned char>(b - 'A' + 'a');
        if (b == '\\') b = '/';
        crc = crc_table()[(crc ^ b) & 0xFFu] ^ (crc >> 8u);
    }
    return crc;  // the usual CRC-32 flips the bits at the end; the archive keeps them as they are
}

// The file starts "FUSE1.00", then u32 count, u32 (0), u32 where the index is.
// The index: `count` entries of 12 bytes (hash, offset, size), sorted by hash;
// a file can be listed more than once (same place).
FibArchive::FibArchive(const std::filesystem::path &usrdir) : stream_(usrdir / "legoharrypotterpsp.fib", std::ios::binary) {
    std::uint8_t head[24]{};
    if (!stream_.read(reinterpret_cast<char *>(head), sizeof head) || std::memcmp(head, "FUSE1.00", 8) != 0)
        throw std::runtime_error("legoharrypotterpsp.fib is missing or is not the game's archive");
    const std::uint32_t count = u32(head + 8), index = u32(head + 16);
    std::vector<std::uint8_t> table(static_cast<std::size_t>(count) * 12u);
    stream_.seekg(index);
    if (count == 0u || count > 1000000u || !stream_.read(reinterpret_cast<char *>(table.data()), static_cast<std::streamsize>(table.size())))
        throw std::runtime_error("the archive's index cannot be read");
    for (std::uint32_t i = 0; i < count; ++i) {
        const std::uint8_t *e = table.data() + i * 12u;
        const FibEntry entry{u32(e), u32(e + 4), u32(e + 8) & 0x3FFFFFFFu, (u32(e + 8) >> 30u) == 1u};
        if (!entries_.empty() && entries_.back().hash == entry.hash) continue;
        entries_.push_back(entry);
    }
    std::sort(entries_.begin(), entries_.end(), [](const FibEntry &a, const FibEntry &b) { return a.hash < b.hash; });
}

const FibEntry *FibArchive::find(std::uint32_t hash) const {
    const auto at = std::lower_bound(entries_.begin(), entries_.end(), hash, [](const FibEntry &e, std::uint32_t h) { return e.hash < h; });
    return at != entries_.end() && at->hash == hash ? &*at : nullptr;
}

std::vector<std::uint8_t> FibArchive::read(std::string_view name) {
    const FibEntry *entry = find(name);
    return entry != nullptr ? read(*entry) : std::vector<std::uint8_t>{};
}

// A packed file is pieces of: u32 (0x40000000 | the piece's packed size), then
// that many bytes, each unpacking to 32 KB (the last one to the rest).
std::vector<std::uint8_t> FibArchive::read(const FibEntry &entry) {
    std::lock_guard lock(mutex_);
    std::vector<std::uint8_t> out;
    stream_.clear();
    stream_.seekg(entry.offset);
    if (!entry.compressed) {
        out.resize(entry.size);
        if (!stream_.read(reinterpret_cast<char *>(out.data()), static_cast<std::streamsize>(out.size()))) out.clear();
        return out;
    }
    out.reserve(entry.size);
    std::vector<std::uint8_t> piece;
    while (out.size() < entry.size) {
        std::uint8_t head[4];
        if (!stream_.read(reinterpret_cast<char *>(head), 4)) return {};
        const std::uint32_t word = u32(head), size = word & 0x3FFFFFFFu;
        if (size == 0u || size > 2u * kPiece) return {};
        piece.resize(size);
        if (!stream_.read(reinterpret_cast<char *>(piece.data()), size)) return {};
        if ((word & 0xC0000000u) == kCompressed) {
            if (!fuse_unpack(piece.data(), piece.size(), out)) return {};
        } else {
            const std::size_t take = std::min<std::size_t>(size, entry.size - out.size());
            out.insert(out.end(), piece.begin(), piece.begin() + static_cast<std::ptrdiff_t>(take));
        }
    }
    out.resize(entry.size);
    return out;
}

// Each step starts with a byte b0 that says how many bytes to copy as they are
// ("literals") and then how many to repeat from `distance` bytes back:
//   0xxxxxxx, 1 more byte:  literals (b0>>2)&3, length ((b0>>4)&7)+3,  distance ((b0&3)<<8 | b1)+1
//   10xxxxxx, 2 more:       literals b1>>6,     length (b0&0x3F)+4,    distance ((b1&0x3F)<<8 | b2)+1
//   110xxxxx, 3 more:       literals (b0>>3)&3, length (((b0>>1)&3)<<8 | b3)+5,
//                                                distance ((b0&1)<<16 | b1<<8 | b2)+1
//   111xxxxx: ((b0&0x1F)+1)*4 literals; from 0xFC up: b0&3 literals and the end.
bool fuse_unpack(const std::uint8_t *data, std::size_t size, std::vector<std::uint8_t> &out) {
    const std::size_t start = out.size();
    std::size_t i = 0;
    const auto copy_literals = [&](std::size_t count) {
        if (i + count > size) return false;
        out.insert(out.end(), data + i, data + i + count);
        i += count;
        return true;
    };
    while (i < size) {
        const unsigned b0 = data[i];
        std::size_t literals, length, distance;
        if (b0 < 0x80u) {
            if (i + 2 > size) return false;
            const unsigned b1 = data[i + 1];
            literals = (b0 >> 2u) & 3u, length = ((b0 >> 4u) & 7u) + 3u, distance = ((b0 & 3u) << 8u | b1) + 1u;
            i += 2;
        } else if (b0 < 0xC0u) {
            if (i + 3 > size) return false;
            const unsigned b1 = data[i + 1], b2 = data[i + 2];
            literals = b1 >> 6u, length = (b0 & 0x3Fu) + 4u, distance = ((b1 & 0x3Fu) << 8u | b2) + 1u;
            i += 3;
        } else if (b0 < 0xE0u) {
            if (i + 4 > size) return false;
            const unsigned b1 = data[i + 1], b2 = data[i + 2], b3 = data[i + 3];
            literals = (b0 >> 3u) & 3u, length = (((b0 >> 1u) & 3u) << 8u | b3) + 5u;
            distance = ((b0 & 1u) << 16u | b1 << 8u | b2) + 1u;
            i += 4;
        } else {
            ++i;
            if (b0 < 0xFCu) {
                if (!copy_literals(((b0 & 0x1Fu) + 1u) * 4u)) return false;
                continue;
            }
            return copy_literals(b0 & 3u);
        }
        if (!copy_literals(literals)) return false;
        if (distance > out.size() - start) return false;
        for (std::size_t k = 0; k < length; ++k) out.push_back(out[out.size() - distance]);
    }
    return false;  // no end mark
}

}  // namespace spookycerberus
