#include "archive.hpp"

#include <cstring>
#include <stdexcept>

namespace spookycerberus {
namespace {

namespace fs = std::filesystem;

std::uint32_t little32(const std::uint8_t *p) {
    return std::uint32_t{p[0]} | (std::uint32_t{p[1]} << 8u) | (std::uint32_t{p[2]} << 16u) | (std::uint32_t{p[3]} << 24u);
}

}  // namespace

// DATA000.BIN:
//   0x00  u32 where the entries start (0x60)   0x04  u32 parts (5)   0x08  u32 entries   0x0C  "MCD3"
//   0x10  the parts' file names, 16 bytes each ("DATA001.BIN")
//   then 16 bytes per entry: u16 flags (0x8000), u16 part, u32 size, u32 offset, u32 size again
GameArchive::GameArchive(const fs::path &usrdir) {
    std::ifstream index(usrdir / "DATA000.BIN", std::ios::binary);
    const std::vector<std::uint8_t> bytes{std::istreambuf_iterator<char>(index), std::istreambuf_iterator<char>()};
    if (bytes.size() < 16u || std::memcmp(bytes.data() + 12, "MCD3", 4) != 0)
        throw std::runtime_error("DATA000.BIN is missing or is not the game's archive index.");
    const std::uint32_t first = little32(bytes.data()), part_count = little32(bytes.data() + 4),
                        count = little32(bytes.data() + 8);
    if (part_count > 16u || 16u + part_count * 16u > bytes.size() || first + std::uint64_t{count} * 16u > bytes.size())
        throw std::runtime_error("The game's archive index is damaged.");
    for (std::uint32_t i = 0u; i < part_count; ++i) {
        const char *name = reinterpret_cast<const char *>(bytes.data() + 16u + i * 16u);
        parts_.push_back(usrdir / std::string(name, strnlen(name, 16u)));
        streams_.emplace_back(parts_.back(), std::ios::binary);
    }
    entries_.reserve(count);
    for (std::uint32_t i = 0u; i < count; ++i) {
        const std::uint8_t *at = bytes.data() + first + i * 16u;
        ArchiveEntry entry;
        entry.number = static_cast<int>(i);
        entry.part = at[2] | (at[3] << 8u);
        entry.size = little32(at + 4);
        entry.offset = little32(at + 8);
        if (entry.part >= static_cast<int>(part_count)) continue;
        std::ifstream &stream = streams_[entry.part];
        stream.clear();
        stream.seekg(static_cast<std::streamoff>(entry.offset));
        stream.read(entry.magic.data(), 4);
        entries_.push_back(entry);
    }
}

const ArchiveEntry *GameArchive::find(int number) const {
    for (const ArchiveEntry &entry : entries_)
        if (entry.number == number) return &entry;
    return nullptr;
}

std::vector<std::uint8_t> GameArchive::read(const ArchiveEntry &entry) { return read(entry, 0u, entry.size); }

std::vector<std::uint8_t> GameArchive::read(const ArchiveEntry &entry, std::uint32_t offset, std::uint32_t size) {
    if (offset > entry.size || size > entry.size - offset) return {};
    const std::lock_guard<std::mutex> lock(mutex_);
    std::vector<std::uint8_t> bytes(size);
    std::ifstream &stream = streams_[entry.part];
    stream.clear();
    stream.seekg(static_cast<std::streamoff>(entry.offset + offset));
    if (!stream.read(reinterpret_cast<char *>(bytes.data()), static_cast<std::streamsize>(bytes.size()))) return {};
    return bytes;
}

}  // namespace spookycerberus
