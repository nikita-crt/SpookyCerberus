#include "textures.hpp"

#include "fnmdl.hpp"

#include "lz.hpp"

#define STB_IMAGE_WRITE_IMPLEMENTATION
#define STBI_WRITE_NO_STDIO
#include <stb_image.h>
#include <stb_image_write.h>

#include <algorithm>
#include <cstring>
#include <functional>
#include <map>
#include <string_view>

namespace spookycerberus {
namespace {

constexpr char kGimMagic[] = "MIG.00.1PSP";

std::uint16_t u16(const std::uint8_t *p) { return static_cast<std::uint16_t>(p[0] | (p[1] << 8u)); }
std::uint32_t u32(const std::uint8_t *p) { return u16(p) | (std::uint32_t{u16(p + 2)} << 16u); }

// GIM pixel formats: 0-3 colours (RGBA 5650, 5551, 4444, 8888), 4-7 indexes into a palette (4, 8, 16, 32 bits).
int bits_of(int format) {
    static const int bits[] = {16, 16, 16, 32, 4, 8, 16, 32};
    return format >= 0 && format < 8 ? bits[format] : 0;
}

const char *format_name(int format) {
    switch (format) {
    case 0: case 1: case 2: return "16-bit";
    case 3: return "32-bit";
    case 4: return "16 colours";
    case 5: return "256 colours";
    default: return "palette";
    }
}

std::uint32_t colour(int format, const std::uint8_t *p) {  // RGBA, red in the low byte
    if (format == 3) return u32(p);
    const std::uint32_t v = u16(p);
    const auto scale = [](std::uint32_t value, int bits) { return (value * 255u + ((1u << bits) - 1u) / 2u) / ((1u << bits) - 1u); };
    std::uint32_t r, g, b, a;
    if (format == 0) r = scale(v & 31u, 5), g = scale((v >> 5u) & 63u, 6), b = scale((v >> 11u) & 31u, 5), a = 255u;
    else if (format == 1) r = scale(v & 31u, 5), g = scale((v >> 5u) & 31u, 5), b = scale((v >> 10u) & 31u, 5), a = (v >> 15u) ? 255u : 0u;
    else r = scale(v & 15u, 4), g = scale((v >> 4u) & 15u, 4), b = scale((v >> 8u) & 15u, 4), a = scale(v >> 12u, 4);
    return r | (g << 8u) | (b << 16u) | (a << 24u);
}

// One image or palette block: where its pixels are and how they are laid out.
struct Plane {
    int format{-1};
    bool swizzled{};
    int width{};
    int height{};
    int pitch_align{16};
    int height_align{1};
    const std::uint8_t *pixels{};
    std::size_t available{};
};

// The header of an image (0x04) or palette (0x05) block:
//   +0x04 format  +0x06 order (1 = swizzled)  +0x08 width  +0x0A height  +0x0E pitch alignment
//   +0x10 height alignment  +0x18 where the table of pixel offsets is   (all from the header's start)
bool read_plane(const std::uint8_t *header, const std::uint8_t *end, Plane &plane) {
    if (end - header < 0x30) return false;
    plane.format = u16(header + 4);
    plane.swizzled = u16(header + 6) == 1u;
    plane.width = u16(header + 8);
    plane.height = u16(header + 10);
    plane.pitch_align = std::max<int>(1, u16(header + 14));
    plane.height_align = std::max<int>(1, u16(header + 16));
    const std::uint32_t table = u32(header + 0x18);
    if (table + 4u > static_cast<std::size_t>(end - header)) return false;
    const std::uint32_t first = u32(header + table);
    if (first >= static_cast<std::size_t>(end - header)) return false;
    plane.pixels = header + first;
    plane.available = static_cast<std::size_t>(end - plane.pixels);
    return bits_of(plane.format) != 0 && plane.width > 0 && plane.height > 0;
}

// Blocks: u16 id, u16, u32 size (with this header), u32 next, u32 where its data starts.
// 0x02 the file, 0x03 a picture (holding 0x04 image and 0x05 palette), 0xFF file information.
struct Gim {
    Plane image, palette;
    std::string name;  // from the information block, when there is one
};

void walk(const std::uint8_t *at, const std::uint8_t *end, Gim &gim, int depth) {
    while (end - at >= 16 && depth < 4) {
        const std::uint16_t id = u16(at);
        const std::uint32_t size = u32(at + 4), data = u32(at + 12);
        if (size < 16u || size > static_cast<std::size_t>(end - at) || data > size) return;
        const std::uint8_t *block_end = at + size;
        if (id == 0x02u || id == 0x03u) walk(at + data, block_end, gim, depth + 1);
        else if (id == 0x04u && gim.image.format < 0) read_plane(at + data, block_end, gim.image);
        else if (id == 0x05u && gim.palette.format < 0) read_plane(at + data, block_end, gim.palette);
        else if (id == 0xFFu && data < size)
            gim.name.assign(reinterpret_cast<const char *>(at + data), strnlen(reinterpret_cast<const char *>(at + data), size - data));
        if (depth == 0 && id == 0x02u) return;  // the file block holds everything
        at = block_end;
    }
}

// The whole GIM's size: its header and the file block.
std::size_t gim_size(const std::uint8_t *data, std::size_t size) {
    if (size < 32u || std::memcmp(data, kGimMagic, 11) != 0 || u16(data + 16) != 0x02u) return 0u;
    const std::size_t total = 16u + u32(data + 20);
    return total <= size ? total : 0u;
}

// The value of each pixel, in reading order: palette indexes or colours. Swizzled
// planes are stored in tiles of 16 bytes by 8 rows, left to right, then down.
bool pixel_rows(const Plane &plane, std::vector<std::uint32_t> &values) {
    const int bits = bits_of(plane.format);
    const auto align = [](std::size_t value, std::size_t to) { return (value + to - 1u) / to * to; };
    const std::size_t row_bytes = align(static_cast<std::size_t>(plane.width) * bits / 8u, std::max(16, plane.pitch_align));
    const std::size_t rows = align(static_cast<std::size_t>(plane.height), plane.swizzled ? 8u : 1u);
    if (row_bytes * rows > plane.available) return false;
    std::vector<std::uint8_t> linear(row_bytes * rows);
    if (plane.swizzled) {
        const std::size_t tiles_across = row_bytes / 16u;
        for (std::size_t y = 0; y < rows; ++y)
            for (std::size_t tile = 0; tile < tiles_across; ++tile)
                std::memcpy(&linear[y * row_bytes + tile * 16u],
                            plane.pixels + ((y / 8u) * tiles_across + tile) * 128u + (y % 8u) * 16u, 16u);
    } else {
        std::memcpy(linear.data(), plane.pixels, linear.size());
    }
    values.resize(static_cast<std::size_t>(plane.width) * plane.height);
    for (int y = 0; y < plane.height; ++y)
        for (int x = 0; x < plane.width; ++x) {
            const std::uint8_t *row = &linear[static_cast<std::size_t>(y) * row_bytes];
            std::uint32_t &out = values[static_cast<std::size_t>(y) * plane.width + x];
            switch (bits) {
            case 4: out = (row[x / 2] >> ((x & 1) * 4)) & 15u; break;
            case 8: out = row[x]; break;
            case 16: out = plane.format <= 2 ? colour(plane.format, row + x * 2) : u16(row + x * 2); break;
            default: out = plane.format == 3 ? colour(3, row + x * 4) : u32(row + x * 4); break;
            }
        }
    return true;
}

// The full-screen pictures (the gallery's art) are kept in 512x512 textures, the picture at the top and black rows
// under it: drop those rows.
void trim_black_bottom(Image &image) {
    int height = image.height;
    const auto black_row = [&](int y) {
        for (int x = 0; x < image.width; ++x) {
            const std::uint8_t *p = &image.rgba[(static_cast<std::size_t>(y) * image.width + x) * 4u];
            if (p[0] != 0u || p[1] != 0u || p[2] != 0u) return false;
        }
        return true;
    };
    while (height > 1 && black_row(height - 1)) --height;
    if (height > image.height * 7 / 8) return;  // a picture with a dark edge, not padding
    image.height = height;
    image.rgba.resize(static_cast<std::size_t>(image.width) * height * 4u);
}

}  // namespace

std::optional<Image> decode_gim(const std::uint8_t *data, std::size_t size) {
    size = gim_size(data, size);
    if (size == 0u) return std::nullopt;
    Gim gim;
    walk(data + 16, data + size, gim, 0);
    std::vector<std::uint32_t> values;
    if (gim.image.format < 0 || !pixel_rows(gim.image, values)) return std::nullopt;
    if (gim.image.format >= 4) {  // indexes: look them up
        std::vector<std::uint32_t> palette;
        Plane colours = gim.palette;
        if (colours.format < 0 || colours.format > 3) return std::nullopt;
        colours.height = 1;
        if (!pixel_rows(colours, palette) || palette.empty()) return std::nullopt;
        for (std::uint32_t &value : values) value = palette[std::min<std::size_t>(value, palette.size() - 1u)];
    }
    const int width = gim.image.width, height = gim.image.height;
    Image image{width, height, std::vector<std::uint8_t>(static_cast<std::size_t>(width) * height * 4u)};
    std::memcpy(image.rgba.data(), values.data(), image.rgba.size());
    return image;
}

std::vector<std::uint8_t> encode_png(const Image &image) {
    std::vector<std::uint8_t> png;
    stbi_write_png_to_func(
        [](void *out, void *data, int size) {
            auto &bytes = *static_cast<std::vector<std::uint8_t> *>(out);
            bytes.insert(bytes.end(), static_cast<std::uint8_t *>(data), static_cast<std::uint8_t *>(data) + size);
        },
        &png, image.width, image.height, 4, image.rgba.data(), image.width * 4);
    return png;
}

TextureLibrary::TextureLibrary(GameArchive &archive) : archive_(&archive) { thread_ = std::thread([this] { scan(); }); }
TextureLibrary::TextureLibrary(FibArchive &archive) : fib_(&archive) { thread_ = std::thread([this] { scan_fib(); }); }

TextureLibrary::~TextureLibrary() {
    stop_ = true;
    if (thread_.joinable()) thread_.join();
}

void TextureLibrary::scan() {
    if (archive_ == nullptr) {
        ready_ = true;
        return;
    }
    std::map<std::pair<std::size_t, std::size_t>, std::size_t> seen;  // (hash, size) -> place in entries_
    const auto &files = archive_->entries();
    for (std::size_t f = 0u; f < files.size() && !stop_; ++f) {
        progress_ = static_cast<float>(f) / static_cast<float>(files.size());
        const ArchiveEntry &file = files[f];
        if (file.is("PSMF") || file.is("RIFF")) continue;  // movies and music
        const std::vector<std::uint8_t> bytes = archive_->read(file);
        if (bytes.empty()) continue;
        if (file.is("\x89PNG")) {
            int width = 0, height = 0, channels = 0;
            if (stbi_info_from_memory(bytes.data(), static_cast<int>(bytes.size()), &width, &height, &channels) == 0) continue;
            entries_.push_back({"Picture " + std::to_string(file.number), TextureGroup::Screens, file.number, 0u,
                                file.size, width, height, "PNG", 1});
            continue;
        }
        const TextureGroup group = file.is("MIG.") ? TextureGroup::Screens
                                 : file.is("MSCR") ? TextureGroup::Scenes
                                 : file.is("OMG.") ? TextureGroup::Models
                                                   : TextureGroup::Other;
        const char *kind = group == TextureGroup::Scenes ? "Scene " : group == TextureGroup::Models ? "Model " : "File ";
        int count = 0;
        const std::string_view all(reinterpret_cast<const char *>(bytes.data()), bytes.size());
        // Packed picture lists (the robots' parts' skins).
        std::vector<std::pair<std::size_t, std::size_t>> packed_ranges;  // not searched again below
        for (std::size_t at = all.find(".TDL"); at != std::string_view::npos; at = all.find(".TDL", at + 1u)) {
            if (at < 6u || !is_packed(bytes.data() + at - 6u, bytes.size() - at + 6u)) continue;
            std::size_t used = 0u;
            const std::vector<std::uint8_t> list = unpack(bytes.data() + at - 6u, bytes.size() - at + 6u, &used);
            if (list.size() < 16u || std::memcmp(list.data(), ".TDL", 4) != 0) continue;
            packed_ranges.emplace_back(at - 6u, at - 6u + used);
            const std::uint32_t entries = list[4] | (list[5] << 8u) | (list[6] << 16u);
            for (std::uint32_t k = 0; k < entries && 16u + 24u * k + 24u <= list.size(); ++k) {
                const std::uint8_t *row = list.data() + 16 + 24 * k;
                const std::uint32_t size = row[16] | (row[17] << 8u) | (row[18] << 16u), from = row[20] | (row[21] << 8u) | (row[22] << 16u);
                if (from + size > list.size() || gim_size(list.data() + from, size) == 0u) continue;
                Gim gim;
                walk(list.data() + from + 16, list.data() + from + size, gim, 0);
                if (gim.image.format < 0) continue;
                const std::string_view picture(reinterpret_cast<const char *>(list.data() + from), size);
                const auto key = std::make_pair(std::hash<std::string_view>{}(picture), static_cast<std::size_t>(size));
                if (const auto known = seen.find(key); known != seen.end()) {
                    ++entries_[known->second].copies;
                    continue;
                }
                seen.emplace(key, entries_.size());
                TextureEntry entry{std::string(reinterpret_cast<const char *>(row), strnlen(reinterpret_cast<const char *>(row), 16)),
                                   TextureGroup::Models, file.number, static_cast<std::uint32_t>(at - 6u), static_cast<std::uint32_t>(used),
                                   gim.image.width, gim.image.height, format_name(gim.image.format), 1, true, from, size};
                entries_.push_back(std::move(entry));
            }
            at += used > 6u ? used - 7u : 0u;
        }
        // The names the picture lists give (".TDL": count, then 24 bytes each: name, size, where from the list).
        std::map<std::size_t, std::string> listed;
        for (std::size_t at = all.find(".TDL"); at != std::string_view::npos; at = all.find(".TDL", at + 1u)) {
            if (at + 16u > bytes.size()) break;
            const std::uint8_t *head = bytes.data() + at;
            const std::uint32_t entries = head[4] | (head[5] << 8u) | (head[6] << 16u) | (std::uint32_t{head[7]} << 24u);
            if (entries == 0u || entries > 4096u || at + 16u + 24u * entries > bytes.size()) continue;
            for (std::uint32_t k = 0; k < entries; ++k) {
                const std::uint8_t *row = head + 16 + 24 * k;
                const std::uint32_t from = row[20] | (row[21] << 8u) | (row[22] << 16u) | (std::uint32_t{row[23]} << 24u);
                listed[at + from] = std::string(reinterpret_cast<const char *>(row), strnlen(reinterpret_cast<const char *>(row), 16));
            }
        }
        for (std::size_t at = all.find(kGimMagic); at != std::string_view::npos; at = all.find(kGimMagic, at + 1u)) {
            if (std::any_of(packed_ranges.begin(), packed_ranges.end(), [at](const auto &r) { return at >= r.first && at < r.second; })) continue;
            const std::size_t size = gim_size(bytes.data() + at, bytes.size() - at);
            if (size == 0u) continue;
            Gim gim;
            walk(bytes.data() + at + 16, bytes.data() + at + size, gim, 0);
            if (gim.image.format < 0) continue;
            ++count;
            const auto key = std::make_pair(std::hash<std::string_view>{}(all.substr(at, size)), size);
            if (const auto known = seen.find(key); known != seen.end()) {
                ++entries_[known->second].copies;
                continue;
            }
            std::string name = gim.name;
            if (name.empty())
                if (const auto found = listed.find(at); found != listed.end()) name = found->second + " (" + std::to_string(file.number) + ")";
            if (name.empty())
                name = group == TextureGroup::Screens && at == 0u ? "Picture " + std::to_string(file.number)
                                                                  : kind + std::to_string(file.number) + " #" + std::to_string(count);
            seen.emplace(key, entries_.size());
            TextureEntry entry{name, group, file.number, static_cast<std::uint32_t>(at), static_cast<std::uint32_t>(size),
                               gim.image.width, gim.image.height, format_name(gim.image.format), 1};
            if (group == TextureGroup::Screens)  // the size it is shown at
                if (std::optional<Image> picture = decode_gim(bytes.data() + at, size)) {
                    trim_black_bottom(*picture);
                    entry.height = picture->height;
                }
            entries_.push_back(std::move(entry));
            at += size - 1u;
        }
    }
    std::stable_sort(entries_.begin(), entries_.end(),
                     [](const TextureEntry &a, const TextureEntry &b) { return a.group < b.group; });
    progress_ = 1.f;
    ready_ = true;
}

void TextureLibrary::scan_fib() {
    if (fib_ == nullptr) {
        ready_ = true;
        return;
    }
    const std::vector<FibEntry> files = fib_->entries();
    for (std::size_t f = 0u; f < files.size() && !stop_; ++f) {
        progress_ = static_cast<float>(f) / static_cast<float>(files.size());
        const FibEntry &file = files[f];
        if (file.size < 0x64u) continue;
        const std::vector<std::uint8_t> bytes = fib_->read(file);
        if (bytes.size() < 0x64u) continue;
        const auto rd32 = [&](std::size_t at) -> std::uint32_t {
            return static_cast<std::uint32_t>(bytes[at]) | (static_cast<std::uint32_t>(bytes[at + 1u]) << 8u) |
                   (static_cast<std::uint32_t>(bytes[at + 2u]) << 16u) |
                   (static_cast<std::uint32_t>(bytes[at + 3u]) << 24u);
        };
        const auto rd16 = [&](std::size_t at) -> int {
            return static_cast<int>(bytes[at] | (bytes[at + 1u] << 8u));
        };
        if (rd32(0u) != 3u || rd32(8u) != 0x50u) continue;
        const std::uint32_t fmt = rd32(20u);
        if (fmt != 4u && fmt != 5u) continue;
        const int width = rd16(0x40u);
        const int height = rd16(0x42u);
        if (width <= 0 || height <= 0 || width > 1024 || height > 1024) continue;

        char hex[16];
        std::snprintf(hex, sizeof hex, "%08X", file.hash);
        const bool is_square = (width == height);
        const TextureGroup group = (width >= 256 && height >= 128 && !is_square)
                                       ? TextureGroup::Screens
                                       : (is_square ? TextureGroup::Models : TextureGroup::Other);
        TextureEntry entry;
        entry.name = std::string(hex);
        entry.group = group;
        entry.number = static_cast<int>(f);
        entry.size = file.size;
        entry.width = width;
        entry.height = height;
        entry.format = (fmt == 4u) ? "16 colours (.btga)" : "256 colours (.btga)";
        entry.copies = 1;
        entry.is_btga = true;
        entry.fib_hash = file.hash;
        entries_.push_back(std::move(entry));
    }
    std::stable_sort(entries_.begin(), entries_.end(),
                     [](const TextureEntry &a, const TextureEntry &b) { return a.group < b.group; });
    progress_ = 1.f;
    ready_ = true;
}

std::optional<Image> TextureLibrary::decode(const TextureEntry &entry) const {
    if (entry.is_btga) {
        if (fib_ == nullptr) return std::nullopt;
        const FibEntry *file = fib_->find(entry.fib_hash);
        if (file == nullptr) return std::nullopt;
        const std::vector<std::uint8_t> bytes = fib_->read(*file);
        if (bytes.empty()) return std::nullopt;
        return decode_btga(bytes.data(), bytes.size());
    }
    if (archive_ == nullptr) return std::nullopt;
    const ArchiveEntry *file = archive_->find(entry.number);
    if (file == nullptr) return std::nullopt;
    const std::vector<std::uint8_t> bytes = archive_->read(*file, entry.offset, entry.size);
    if (bytes.empty()) return std::nullopt;
    if (entry.format == "PNG") {
        int width = 0, height = 0, channels = 0;
        stbi_uc *pixels = stbi_load_from_memory(bytes.data(), static_cast<int>(bytes.size()), &width, &height, &channels, 4);
        if (pixels == nullptr) return std::nullopt;
        Image image{width, height, std::vector<std::uint8_t>(pixels, pixels + static_cast<std::size_t>(width) * height * 4u)};
        stbi_image_free(pixels);
        return image;
    }
    std::optional<Image> image;
    if (entry.packed) {
        const std::vector<std::uint8_t> list = unpack(bytes.data(), bytes.size());
        if (static_cast<std::size_t>(entry.inner) + entry.inner_size <= list.size()) image = decode_gim(list.data() + entry.inner, entry.inner_size);
    } else {
        image = decode_gim(bytes.data(), bytes.size());
    }
    if (image && entry.group == TextureGroup::Screens) trim_black_bottom(*image);
    return image;
}

}  // namespace spookycerberus
