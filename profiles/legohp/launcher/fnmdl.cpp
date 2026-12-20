#include "fnmdl.hpp"

#include <algorithm>
#include <cctype>
#include <cmath>
#include <cstring>

namespace spookycerberus {
namespace {

std::uint32_t u32(const std::uint8_t *p) { return p[0] | p[1] << 8u | p[2] << 16u | static_cast<std::uint32_t>(p[3]) << 24u; }
std::uint16_t u16(const std::uint8_t *p) { return static_cast<std::uint16_t>(p[0] | p[1] << 8u); }
float f32(const std::uint8_t *p) {
    const std::uint32_t bits = u32(p);
    float value;
    std::memcpy(&value, &bits, 4);
    return value;
}

// Where each part of a vertex is, for a GE vertex format (the VTYPE command):
// weights, uv, colour, normal, position, each aligned to its own size.
struct Layout {
    int tex = 0, col = 0, pos = 0;
    int at_t = 0, at_c = 0, at_p = 0, stride = 0;
};
Layout layout(std::uint32_t format) {
    static const int kSize[4] = {0, 1, 2, 4};
    Layout l;
    l.tex = format & 3u, l.col = (format >> 2u) & 7u, l.pos = (format >> 7u) & 3u;
    const int nrm = (format >> 5u) & 3u, wt = (format >> 9u) & 3u;
    const int weights = wt != 0 ? static_cast<int>((format >> 14u) & 7u) + 1 : 0;
    int offset = 0, widest = 1;
    const auto place = [&](int size, int count) {
        offset = (offset + size - 1) / size * size;
        const int at = offset;
        offset += size * count;
        widest = std::max(widest, size);
        return at;
    };
    if (wt != 0) place(kSize[wt], weights);
    if (l.tex != 0) l.at_t = place(kSize[l.tex], 2);
    if (l.col != 0) l.at_c = place(l.col == 7 ? 4 : 2, 1);
    if (nrm != 0) place(kSize[nrm], 3);
    if (l.pos != 0) l.at_p = place(kSize[l.pos], 3);
    l.stride = (offset + widest - 1) / widest * widest;
    return l;
}

float component(const std::uint8_t *p, int kind, bool is_signed) {
    if (kind == 1) return is_signed ? static_cast<std::int8_t>(p[0]) / 128.f : p[0] / 128.f;
    if (kind == 2) return is_signed ? static_cast<std::int16_t>(u16(p)) / 32768.f : u16(p) / 32768.f;
    return f32(p);
}

std::uint32_t colour_of(const std::uint8_t *p, int kind) {
    if (kind == 7) return u32(p);
    const std::uint32_t c = u16(p);
    const auto scale = [](std::uint32_t value, int bits) { return value * 255u / ((1u << bits) - 1u); };
    std::uint32_t r = 255, g = 255, b = 255, a = 255;
    if (kind == 4) r = scale(c & 31u, 5), g = scale((c >> 5) & 63u, 6), b = scale((c >> 11) & 31u, 5);
    else if (kind == 5) r = scale(c & 31u, 5), g = scale((c >> 5) & 31u, 5), b = scale((c >> 10) & 31u, 5), a = (c >> 15) ? 255u : 0u;
    else if (kind == 6) r = scale(c & 15u, 4), g = scale((c >> 4) & 15u, 4), b = scale((c >> 8) & 15u, 4), a = scale(c >> 12, 4);
    return r | g << 8u | b << 16u | a << 24u;
}

// The mesh header in front of a command list: u32 kind (3 or 4), u32 its size,
// u32 0x20, u32 the list's size (the vertices follow it), u32 the vertices' size.
std::size_t vertices_after(const std::uint8_t *data, std::size_t size, std::size_t list, std::size_t list_end) {
    for (std::size_t back = 0x20; back < 0x60 && back <= list; back += 4) {
        const std::uint8_t *h = data + list - back;
        const std::uint32_t kind = u32(h), whole = u32(h + 4), list_size = u32(h + 12), vertex_size = u32(h + 16);
        if (kind >= 1u && kind <= 16u && u32(h + 8) == 0x20u && list_size >= list_end - list && list + list_size <= size &&
            list_size + vertex_size <= whole + 0x40u)
            return list + list_size;
    }
    return (list_end + 15u) & ~std::size_t{15};
}

}  // namespace

// The header (0x64 bytes): u32 3, u32 file size, u32 0x50, u32 pixel bytes,
// u32 palette bytes, u32 format (4: 16 colours, 5: 256), ..., at 0x40 u16 width,
// u16 height. Pixels from 0x64, swizzled in blocks of 16 bytes x 8 rows; the
// palette (RGBA) right after them.
std::optional<Image> decode_btga(const std::uint8_t *data, std::size_t size) {
    if (size < 0x64u || u32(data) != 3u) return std::nullopt;
    const std::uint32_t pixels = u32(data + 12), palette = u32(data + 16), format = u32(data + 20);
    const int width = u16(data + 0x40), height = u16(data + 0x42);
    const int bits = format == 4u ? 4 : format == 5u ? 8 : 0;
    if (bits == 0 || width <= 0 || height <= 0 || width > 1024 || height > 1024) return std::nullopt;
    const std::size_t row = static_cast<std::size_t>(width) * bits / 8u;
    if (0x64u + static_cast<std::size_t>(pixels) + palette > size || row * height > pixels) return std::nullopt;
    const std::uint8_t *in = data + 0x64, *colours = in + pixels;
    std::vector<std::uint8_t> linear(row * height);
    if (row >= 16u && height >= 8) {
        const std::size_t blocks = row / 16u;
        std::size_t at = 0;
        for (int by = 0; by < height; by += 8)
            for (std::size_t bx = 0; bx < blocks; ++bx)
                for (int r = 0; r < 8; ++r, at += 16)
                    if (by + r < height) std::memcpy(&linear[(by + r) * row + bx * 16u], in + at, 16);
    } else {
        std::memcpy(linear.data(), in, linear.size());
    }
    Image image{width, height, std::vector<std::uint8_t>(static_cast<std::size_t>(width) * height * 4u)};
    const std::size_t count = palette / 4u;
    for (int y = 0; y < height; ++y)
        for (int x = 0; x < width; ++x) {
            const std::uint8_t byte = linear[y * row + (bits == 4 ? x / 2 : x)];
            const std::size_t index = bits == 4 ? ((x & 1) ? byte >> 4u : byte & 15u) : byte;
            std::uint8_t *out = &image.rgba[(static_cast<std::size_t>(y) * width + x) * 4u];
            if (index < count) std::memcpy(out, colours + index * 4u, 4);
            else out[0] = 255, out[1] = 0, out[2] = 255, out[3] = 255;
        }
    return image;
}

// The command lists start with VTYPE (0x12) and BASE 0 (0x10000000), then
// pairs of VADDR (0x01, from the first vertex) and PRIM (0x04: kind 3
// triangles, 4 a strip; count), and end with RET (0x0B000000). Other commands
// in them (0xD0, 0xC8) are filled in by the game as it draws.
std::optional<Model> decode_fnmdl(const std::uint8_t *data, std::size_t size, const TextureLookup &lookup, std::string &error) {
    if (size < 0x40u) {
        error = "too small for a model";
        return std::nullopt;
    }
    Model model;
    // The materials' texture names, in order.
    for (std::size_t i = 0; i + 5 <= size; ++i) {
        if (std::memcmp(data + i, ".tga", 4) != 0 || data[i + 4] != 0) continue;
        std::size_t start = i;
        while (start > 0 && (std::isalnum(data[start - 1]) || data[start - 1] == '_' || data[start - 1] == '-')) --start;
        if (start == i) continue;
        model.texture_names.emplace_back(reinterpret_cast<const char *>(data + start), i + 4 - start);
    }
    for (std::size_t i = 0; i < model.texture_names.size(); ++i) {
        std::optional<Image> image = lookup ? lookup(model.texture_names[i], i) : std::nullopt;
        if (!image) model.missing.push_back(model.texture_names[i]);
        model.textures.push_back(image ? std::move(*image) : Image{});
    }
    std::size_t mesh = 0;
    for (std::size_t at = 0; at + 12 <= size; at += 4) {
        if ((u32(data + at) >> 24u) != 0x12u || u32(data + at + 4) != 0x10000000u) continue;
        std::size_t end = at;
        while (end + 4 <= size && u32(data + end) != 0x0B000000u) end += 4;
        if (end + 4 > size) break;
        const std::size_t vertices = vertices_after(data, size, at, end + 4);
        Model::Batch batch;
        batch.texture = mesh < model.textures.size() && !model.textures[mesh].rgba.empty() ? static_cast<int>(mesh) : -1;
        Layout l = layout(u32(data + at) & 0xFFFFFFu);
        std::size_t vaddr = 0;
        for (std::size_t c = at; c < end; c += 4) {
            const std::uint32_t word = u32(data + c), command = word >> 24u, argument = word & 0xFFFFFFu;
            if (command == 0x12u) l = layout(argument);
            else if (command == 0x01u) vaddr = argument;
            else if (command == 0x04u) {
                const unsigned kind = (argument >> 16u) & 7u, count = argument & 0xFFFFu;
                if (l.pos == 0 || l.stride == 0 || vertices + vaddr + static_cast<std::size_t>(count) * l.stride > size) {
                    error = "a mesh's vertices run past the end of the file";
                    return std::nullopt;
                }
                const std::uint32_t first = static_cast<std::uint32_t>(model.vertices.size());
                for (unsigned k = 0; k < count; ++k) {
                    const std::uint8_t *v = data + vertices + vaddr + static_cast<std::size_t>(k) * l.stride;
                    Model::Vertex vertex{};
                    static const int kSize[4] = {0, 1, 2, 4};
                    vertex.x = component(v + l.at_p, l.pos, true);
                    vertex.y = component(v + l.at_p + kSize[l.pos], l.pos, true);
                    vertex.z = component(v + l.at_p + 2 * kSize[l.pos], l.pos, true);
                    if (l.tex != 0) {
                        vertex.u = component(v + l.at_t, l.tex, false);
                        vertex.v = component(v + l.at_t + kSize[l.tex], l.tex, false);
                    }
                    vertex.colour = l.col != 0 ? colour_of(v + l.at_c, l.col) : 0xFFFFFFFFu;
                    if (!std::isfinite(vertex.x) || !std::isfinite(vertex.y) || !std::isfinite(vertex.z)) vertex.x = vertex.y = vertex.z = 0.f;
                    model.vertices.push_back(vertex);
                }
                if (kind == 3u)
                    for (unsigned k = 0; k + 2 < count; k += 3) batch.triangles.insert(batch.triangles.end(), {first + k, first + k + 1, first + k + 2});
                else if (kind == 4u)
                    for (unsigned k = 0; k + 2 < count; ++k) {
                        if (k % 2u == 0u) batch.triangles.insert(batch.triangles.end(), {first + k, first + k + 1, first + k + 2});
                        else batch.triangles.insert(batch.triangles.end(), {first + k + 1, first + k, first + k + 2});
                    }
                vaddr += static_cast<std::size_t>(count) * l.stride;
            }
        }
        model.batches.push_back(std::move(batch));
        ++mesh;
        at = end;
    }
    if (model.vertices.empty()) {
        error = "no meshes found in it";
        return std::nullopt;
    }
    for (int k = 0; k < 3; ++k) model.min[k] = 1e30f, model.max[k] = -1e30f;
    for (const Model::Vertex &v : model.vertices) {
        const float p[3] = {v.x, v.y, v.z};
        for (int k = 0; k < 3; ++k) model.min[k] = std::min(model.min[k], p[k]), model.max[k] = std::max(model.max[k], p[k]);
    }
    return model;
}

}  // namespace spookycerberus
