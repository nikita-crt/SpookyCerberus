#pragma once
// Rengoku II's game archive (docs/formats/mcd3.md): USRDIR/DATA000.BIN is the
// index ("MCD3") of the files packed in DATA001-005.BIN. Files have no names:
// the game asks for them by number, and so does the launcher.

#include <array>
#include <cstdint>
#include <filesystem>
#include <fstream>
#include <mutex>
#include <string>
#include <vector>

namespace spookycerberus {

struct ArchiveEntry {
    int number{};                  // its place in the index, as the game counts
    int part{};                    // 0 = DATA001.BIN ... 4 = DATA005.BIN
    std::uint64_t offset{};        // bytes into that part
    std::uint32_t size{};
    std::array<char, 4> magic{};   // its first four bytes: "PSMF", "RIFF", "MIG."...
    [[nodiscard]] bool is(const char *four) const { return std::string(magic.data(), 4) == four; }
};

class GameArchive {
public:
    // Throws std::runtime_error when the index cannot be read.
    explicit GameArchive(const std::filesystem::path &usrdir);
    [[nodiscard]] const std::vector<ArchiveEntry> &entries() const { return entries_; }
    [[nodiscard]] const ArchiveEntry *find(int number) const;
    [[nodiscard]] const std::filesystem::path &part_path(const ArchiveEntry &entry) const { return parts_[entry.part]; }
    // The whole file. Empty when it cannot be read.
    [[nodiscard]] std::vector<std::uint8_t> read(const ArchiveEntry &entry);
    // `size` bytes of it, from `offset`. Empty when they cannot be read.
    [[nodiscard]] std::vector<std::uint8_t> read(const ArchiveEntry &entry, std::uint32_t offset, std::uint32_t size);

private:
    std::vector<std::filesystem::path> parts_;
    std::vector<std::ifstream> streams_;
    std::vector<ArchiveEntry> entries_;
    std::mutex mutex_;
};

}  // namespace spookycerberus
