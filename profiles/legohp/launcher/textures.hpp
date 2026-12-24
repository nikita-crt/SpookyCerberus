#pragma once
// The game's pictures, for the Textures gallery: every GIM texture (Sony's
// format, docs/formats/rengoku2.md) in the archive, whether a file of its own or
// packed inside the scenes ("MSCR"), the models ("OMG.") and the other files, and
// the archive's PNGs. A picture found several times is listed once.

#include "archive.hpp"
#include "fib.hpp"
#include "media.hpp"

#include <atomic>
#include <cstdint>
#include <optional>
#include <string>
#include <thread>
#include <vector>

namespace spookycerberus {

enum class TextureGroup { Screens, Scenes, Models, Other };

struct TextureEntry {
    std::string name;            // "Scene 2113 #5", or the name the file kept ("konami.tm2")
    TextureGroup group{};
    int number{};                // the archive file it is in (the first, when in several)
    std::uint32_t offset{};      // where it starts in that file
    std::uint32_t size{};
    int width{};
    int height{};
    std::string format;          // "16 colours", "256 colours", "16-bit", "32-bit", "PNG"
    int copies{1};               // how many times the archive holds it
    // Packed (lz.hpp): offset and size are the packed block's; the picture is at `inner` in it, `inner_size` long.
    bool packed{};
    std::uint32_t inner{}, inner_size{};
    // LEGO Harry Potter (.btga inside FUSE1.00 archive).
    bool is_btga{};
    std::uint32_t fib_hash{};
};

class TextureLibrary {
public:
    // Reads the whole archive on a thread of its own; `archive` must outlive it.
    explicit TextureLibrary(GameArchive &archive);
    explicit TextureLibrary(FibArchive &archive);
    ~TextureLibrary();
    [[nodiscard]] bool ready() const { return ready_; }
    [[nodiscard]] float progress() const { return progress_; }
    // Once ready: by group, then in archive order.
    [[nodiscard]] const std::vector<TextureEntry> &entries() const { return entries_; }
    // The picture, as RGBA. Empty when it cannot be decoded.
    [[nodiscard]] std::optional<Image> decode(const TextureEntry &entry) const;

private:
    void scan();
    void scan_fib();
    GameArchive *archive_{};
    FibArchive *fib_{};
    std::vector<TextureEntry> entries_;
    std::atomic<bool> ready_{false}, stop_{false};
    std::atomic<float> progress_{0.f};
    std::thread thread_;
};

// A GIM file in memory, as RGBA. Empty when it is not one this can read.
std::optional<Image> decode_gim(const std::uint8_t *data, std::size_t size);
// A PNG of `image`. Empty when it cannot be made.
std::vector<std::uint8_t> encode_png(const Image &image);

}  // namespace spookycerberus
