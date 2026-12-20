#pragma once
// LEGO Harry Potter's game archive (docs/formats/fib.md): USRDIR/legoharrypotterpsp.fib,
// "FUSE1.00". Its files have no names inside, only a number made from the name
// (FibArchive::hash), so the game asks for "models/x/x.bfnmdl" by that number,
// and so does the launcher. Most files are compressed in pieces of 32 KB with
// TT Fusion's own LZ (the game's decompressor is at 0x088F7E9C).

#include <cstdint>
#include <filesystem>
#include <fstream>
#include <mutex>
#include <string>
#include <string_view>
#include <vector>

namespace spookycerberus {

struct FibEntry {
    std::uint32_t hash{};
    std::uint32_t offset{};  // bytes into the archive
    std::uint32_t size{};    // once unpacked
    bool compressed{};
};

class FibArchive {
public:
    // Throws std::runtime_error when the archive cannot be read.
    explicit FibArchive(const std::filesystem::path &usrdir);
    // The number the archive keeps for a name: the CRC-32 of the name in lower
    // case with '/', bits flipped ("models/char_leech/char_leech.bfnmdl").
    static std::uint32_t hash(std::string_view name);
    [[nodiscard]] const std::vector<FibEntry> &entries() const { return entries_; }  // sorted by hash
    [[nodiscard]] const FibEntry *find(std::uint32_t hash) const;
    [[nodiscard]] const FibEntry *find(std::string_view name) const { return find(hash(name)); }
    // The whole file, unpacked. Empty when it cannot be read.
    [[nodiscard]] std::vector<std::uint8_t> read(const FibEntry &entry);
    [[nodiscard]] std::vector<std::uint8_t> read(std::string_view name);

private:
    std::ifstream stream_;
    std::vector<FibEntry> entries_;
    std::mutex mutex_;
};

// One piece of TT Fusion's LZ, appended to `out`. False when it runs past its data.
bool fuse_unpack(const std::uint8_t *data, std::size_t size, std::vector<std::uint8_t> &out);

}  // namespace spookycerberus
