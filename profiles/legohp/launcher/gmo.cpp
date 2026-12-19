#include "gmo.hpp"

#include "textures.hpp"

#include <algorithm>
#include <cmath>
#include <cstring>
#include <map>

namespace spookycerberus {
namespace {

using Matrix = std::array<float, 16>;  // columns first: x' = m[0] x + m[4] y + m[8] z + m[12]

constexpr Matrix kIdentity{1, 0, 0, 0, 0, 1, 0, 0, 0, 0, 1, 0, 0, 0, 0, 1};

std::uint16_t u16(const std::uint8_t *p) { return static_cast<std::uint16_t>(p[0] | (p[1] << 8u)); }
std::uint32_t u32(const std::uint8_t *p) { return u16(p) | (std::uint32_t{u16(p + 2)} << 16u); }
float f32(const std::uint8_t *p) {
    const std::uint32_t bits = u32(p);
    float value;
    std::memcpy(&value, &bits, 4);
    return std::isfinite(value) ? value : 0.f;
}

Matrix multiply(const Matrix &a, const Matrix &b) {
    Matrix out{};
    for (int c = 0; c < 4; ++c)
        for (int r = 0; r < 4; ++r) {
            float sum = 0.f;
            for (int k = 0; k < 4; ++k) sum += a[k * 4 + r] * b[c * 4 + k];
            out[c * 4 + r] = sum;
        }
    return out;
}

// move * turn * scale.
Matrix place(const float move[3], const float turn[4], const float scale[3]) {
    float x = turn[0], y = turn[1], z = turn[2], w = turn[3];
    const float length = std::sqrt(x * x + y * y + z * z + w * w);
    if (length > 0.f) x /= length, y /= length, z /= length, w /= length;
    else w = 1.f;
    Matrix m{1 - 2 * (y * y + z * z), 2 * (x * y + z * w),     2 * (x * z - y * w),     0,
             2 * (x * y - z * w),     1 - 2 * (x * x + z * z), 2 * (y * z + x * w),     0,
             2 * (x * z + y * w),     2 * (y * z - x * w),     1 - 2 * (x * x + y * y), 0,
             move[0],                 move[1],                 move[2],                 1};
    for (int c = 0; c < 3; ++c)
        for (int r = 0; r < 3; ++r) m[c * 4 + r] *= scale[c];
    return m;
}

struct Block {
    std::uint16_t kind;
    std::uint32_t header, size;
    const std::uint8_t *at;
    [[nodiscard]] const std::uint8_t *args() const { return at + 8; }
    [[nodiscard]] std::string name() const {
        if (header <= 16u) return {};
        return {reinterpret_cast<const char *>(at + 16), strnlen(reinterpret_cast<const char *>(at + 16), header - 16u)};
    }
};

// The blocks inside [at, end), or nothing when one runs past the end.
std::vector<Block> children(const std::uint8_t *at, const std::uint8_t *end) {
    std::vector<Block> list;
    while (end - at >= 8) {
        Block block{u16(at), u16(at + 2), u32(at + 4), at};
        if (block.size < 8u || block.size > static_cast<std::size_t>(end - at)) break;
        if (block.kind < 0x8000u && (block.header < 8u || block.header > block.size)) break;
        list.push_back(block);
        at += block.size;
    }
    return list;
}

std::vector<Block> children(const Block &parent) { return children(parent.at + parent.header, parent.at + parent.size); }

int index_of(std::uint32_t ref) { return static_cast<int>(ref & 0xFFFu); }

struct Packing {
    float position[6]{0, 0, 0, 1, 1, 1};  // centre, size
    float uv[4]{0, 0, 1, 1};              // offset, scale
};

// One GE vertex array: positions, uv, colours and weights, unpacked.
struct Arrays {
    std::vector<std::array<float, 3>> positions;
    std::vector<std::array<float, 2>> uv;
    std::vector<std::uint32_t> colours;
    std::vector<std::array<float, 8>> weights;
    int weight_count = 0;
    int index_size = 0;  // 0 none, 1, 2
};

bool read_arrays(const Block &block, const Packing &packing, Arrays &out) {
    const std::uint8_t *data = block.at + block.header;
    const std::uint8_t *end = block.at + block.size;
    if (end - data < 16) return false;
    const std::uint32_t format = u32(data), count = u32(data + 4);
    const int tex = format & 3u, col = (format >> 2u) & 7u, nrm = (format >> 5u) & 3u, pos = (format >> 7u) & 3u;
    const int wt = (format >> 9u) & 3u, idx = (format >> 11u) & 3u;
    const int wc = wt != 0 ? static_cast<int>((format >> 14u) & 7u) + 1 : 0;
    static const int kSize[4] = {0, 1, 2, 4};
    if (pos == 0) return false;
    // GE layout: weights, uv, colour, normal, position, each aligned to its own size.
    int offset = 0, widest = 1, at_w = 0, at_t = 0, at_c = 0, at_p = 0;
    const auto align = [](int value, int to) { return (value + to - 1) / to * to; };
    if (wt != 0) offset = align(offset, kSize[wt]), at_w = offset, offset += kSize[wt] * wc, widest = std::max(widest, kSize[wt]);
    if (tex != 0) offset = align(offset, kSize[tex]), at_t = offset, offset += kSize[tex] * 2, widest = std::max(widest, kSize[tex]);
    if (col != 0) {
        const int size = col == 7 ? 4 : 2;
        offset = align(offset, size), at_c = offset, offset += size, widest = std::max(widest, size);
    }
    if (nrm != 0) offset = align(offset, kSize[nrm]), offset += kSize[nrm] * 3, widest = std::max(widest, kSize[nrm]);
    offset = align(offset, kSize[pos]), at_p = offset, offset += kSize[pos] * 3, widest = std::max(widest, kSize[pos]);
    const int stride = align(offset, widest);
    if (stride <= 0 || static_cast<std::size_t>(end - data - 16) < static_cast<std::size_t>(stride) * count) return false;
    out.weight_count = wc;
    out.index_size = idx == 1 ? 1 : idx == 2 ? 2 : 0;
    const auto component = [](const std::uint8_t *p, int kind, bool is_signed) -> float {
        if (kind == 1) return is_signed ? static_cast<std::int8_t>(p[0]) / 128.f : p[0] / 128.f;
        if (kind == 2) return is_signed ? static_cast<std::int16_t>(u16(p)) / 32768.f : u16(p) / 32768.f;
        return f32(p);
    };
    for (std::uint32_t i = 0; i < count; ++i) {
        const std::uint8_t *v = data + 16 + static_cast<std::size_t>(i) * stride;
        std::array<float, 3> p{};
        for (int k = 0; k < 3; ++k) {
            p[k] = component(v + at_p + k * kSize[pos], pos, true);
            if (pos != 3) p[k] = packing.position[k] + p[k] * packing.position[3 + k];
        }
        out.positions.push_back(p);
        std::array<float, 2> uv{};
        if (tex != 0)
            for (int k = 0; k < 2; ++k) {
                uv[k] = component(v + at_t + k * kSize[tex], tex, false);
                if (tex != 3) uv[k] = packing.uv[k] + uv[k] * packing.uv[2 + k];
            }
        out.uv.push_back(uv);
        std::uint32_t colour = 0xFFFFFFFFu;
        if (col != 0) {
            const std::uint32_t c = col == 7 ? u32(v + at_c) : u16(v + at_c);
            const auto scale = [](std::uint32_t value, int bits) { return value * 255u / ((1u << bits) - 1u); };
            std::uint32_t r = 255, g = 255, b = 255, a = 255;
            if (col == 4) r = scale(c & 31u, 5), g = scale((c >> 5) & 63u, 6), b = scale((c >> 11) & 31u, 5);
            else if (col == 5) r = scale(c & 31u, 5), g = scale((c >> 5) & 31u, 5), b = scale((c >> 10) & 31u, 5), a = (c >> 15) ? 255u : 0u;
            else if (col == 6) r = scale(c & 15u, 4), g = scale((c >> 4) & 15u, 4), b = scale((c >> 8) & 15u, 4), a = scale(c >> 12, 4);
            else if (col == 7) r = c & 255u, g = (c >> 8) & 255u, b = (c >> 16) & 255u, a = c >> 24;
            colour = r | (g << 8u) | (b << 16u) | (a << 24u);
        }
        out.colours.push_back(colour);
        std::array<float, 8> w{};
        for (int k = 0; k < wc; ++k) w[k] = component(v + at_w + k * kSize[wt], wt, false);
        out.weights.push_back(w);
    }
    return true;
}

}  // namespace

std::string gmo_name(const std::uint8_t *data, std::size_t size) {
    if (size < 48u || std::memcmp(data, "OMG.00.1PSP", 11) != 0) return {};
    for (const Block &file : children(data + 16, data + size))
        if (file.kind == 0x02u)
            for (const Block &model : children(file))
                if (model.kind == 0x03u) return model.name();
    return {};
}

std::optional<Model> decode_gmo(const std::uint8_t *data, std::size_t size, const TextureLookup &lookup, std::string &error) {
    if (size < 48u || std::memcmp(data, "OMG.00.1PSP", 11) != 0) {
        error = "not a GMO model";
        return std::nullopt;
    }
    const Block *model_block = nullptr;
    const std::vector<Block> top = children(data + 16, data + size);
    std::vector<Block> files;
    for (const Block &b : top)
        if (b.kind == 0x02u) files = children(b);
    for (const Block &b : files)
        if (b.kind == 0x03u) model_block = &b;
    if (model_block == nullptr) {
        error = "it has no model";
        return std::nullopt;
    }
    Model model;
    model.name = model_block->name();
    const std::vector<Block> parts = children(*model_block);

    // Packing, bones, materials and textures first: the parts need them.
    Packing packing;
    struct BoneInfo {
        std::vector<int> blend;              // bone indices
        std::vector<Matrix> offsets;
        std::vector<int> draws;              // part indices
    };
    std::vector<BoneInfo> bone_info;
    std::vector<int> material_texture;
    for (const Block &b : parts) {
        if (b.kind == 0x8015u && b.size >= 12u) {
            const std::uint32_t flags = u32(b.args());
            if (flags == 0x180u && b.size >= 36u)
                for (int k = 0; k < 6; ++k) packing.position[k] = f32(b.args() + 4 + 4 * k);
            if (flags == 3u && b.size >= 28u)
                for (int k = 0; k < 4; ++k) packing.uv[k] = f32(b.args() + 4 + 4 * k);
        } else if (b.kind == 0x04u) {
            Model::Bone bone;
            bone.name = b.name();
            BoneInfo info;
            for (const Block &c : children(b)) {
                const std::uint8_t *a = c.args();
                if (c.kind == 0x8041u && c.size >= 12u) bone.parent = u32(a) == 0xFFFFFFFFu ? -1 : index_of(u32(a));
                else if (c.kind == 0x8048u && c.size >= 20u) for (int k = 0; k < 3; ++k) bone.move[k] = f32(a + 4 * k);
                else if (c.kind == 0x804Bu && c.size >= 24u) for (int k = 0; k < 4; ++k) bone.turn[k] = f32(a + 4 * k);
                else if (c.kind == 0x804Cu && c.size >= 20u) for (int k = 0; k < 3; ++k) bone.scale[k] = f32(a + 4 * k);
                else if (c.kind == 0x804Eu && c.size >= 12u) info.draws.push_back(index_of(u32(a)));
                else if (c.kind == 0x8044u && c.size >= 12u) {
                    const std::uint32_t n = std::min<std::uint32_t>(u32(a), (c.size - 12u) / 4u);
                    for (std::uint32_t k = 0; k < n; ++k) info.blend.push_back(index_of(u32(a + 4 + 4 * k)));
                } else if (c.kind == 0x8045u && c.size >= 12u) {
                    const std::uint32_t n = std::min<std::uint32_t>(u32(a), (c.size - 12u) / 64u);
                    for (std::uint32_t k = 0; k < n; ++k) {
                        Matrix m;
                        for (int e = 0; e < 16; ++e) m[e] = f32(a + 4 + 64 * k + 4 * e);
                        info.offsets.push_back(m);
                    }
                }
            }
            model.bones.push_back(bone);
            bone_info.push_back(std::move(info));
        } else if (b.kind == 0x08u) {
            int texture = -1;
            for (const Block &layer : children(b))
                if (layer.kind == 0x09u)
                    for (const Block &c : children(layer))
                        if (c.kind == 0x8091u && c.size >= 12u && texture < 0) texture = index_of(u32(c.args()));
            material_texture.push_back(texture);
        } else if (b.kind == 0x0Au) {
            std::string name;
            std::optional<Image> image;
            for (const Block &c : children(b)) {
                if (c.kind == 0x8012u && c.size > 8u)
                    name.assign(reinterpret_cast<const char *>(c.args()), strnlen(reinterpret_cast<const char *>(c.args()), c.size - 8u));
                else if (c.kind == 0x8013u && c.size > 12u)  // its size (u32), then the GIM
                    image = decode_gim(c.args() + 4, std::min<std::size_t>(u32(c.args()), c.size - 12u));
            }
            if (!image && lookup) image = lookup(name.substr(0u, name.find('.')), model.textures.size());
            if (!image) model.missing.push_back(name.empty() ? "texture " + std::to_string(model.textures.size()) : name);
            model.textures.push_back(image ? std::move(*image) : Image{});
            model.texture_names.push_back(name);
        }
    }
    for (Model::Bone &bone : model.bones)
        if (bone.parent >= static_cast<int>(model.bones.size())) bone.parent = -1;

    // Which bone draws each part.
    std::vector<std::vector<int>> drawn_by;
    int part_index = 0;
    for (const Block &b : parts)
        if (b.kind == 0x05u) ++part_index;
    drawn_by.resize(static_cast<std::size_t>(part_index));
    for (std::size_t i = 0; i < bone_info.size(); ++i)
        for (const int part : bone_info[i].draws)
            if (part >= 0 && part < part_index) drawn_by[part].push_back(static_cast<int>(i));

    std::map<std::pair<int, int>, std::uint16_t> bind_of;  // (bone, blend slot or -1) -> binds
    const auto bind = [&](int bone, int slot) -> std::uint16_t {
        const auto key = std::make_pair(bone, slot);
        if (const auto found = bind_of.find(key); found != bind_of.end()) return found->second;
        Model::Bind entry;
        if (slot < 0) entry.bone = bone;
        else {
            const BoneInfo &info = bone_info[bone];
            entry.bone = info.blend[slot];
            if (static_cast<std::size_t>(slot) < info.offsets.size()) entry.offset = info.offsets[slot];
        }
        model.binds.push_back(entry);
        return bind_of[key] = static_cast<std::uint16_t>(model.binds.size() - 1u);
    };

    part_index = -1;
    for (const Block &part : parts) {
        if (part.kind != 0x05u) continue;
        ++part_index;
        std::vector<Arrays> arrays;
        std::vector<Block> meshes;
        for (const Block &c : children(part)) {
            if (c.kind == 0x07u) {
                Arrays a;
                read_arrays(c, packing, a);
                arrays.push_back(std::move(a));
            } else if (c.kind == 0x06u) {
                meshes.push_back(c);
            }
        }
        std::vector<int> drawers = drawn_by[part_index];
        if (drawers.empty()) drawers.push_back(-1);
        for (const int drawer : drawers) {
            const bool blends = drawer >= 0 && !bone_info[drawer].blend.empty();
            for (const Block &mesh : meshes) {
                Model::Batch batch;
                std::vector<int> subset;
                for (const Block &c : children(mesh)) {
                    const std::uint8_t *a = c.args();
                    if (c.kind == 0x8061u && c.size >= 12u) {
                        const int material = index_of(u32(a));
                        if (material >= 0 && material < static_cast<int>(material_texture.size())) batch.texture = material_texture[material];
                    } else if (c.kind == 0x8062u && c.size >= 12u) {
                        const std::uint32_t n = std::min<std::uint32_t>(u32(a), (c.size - 12u) / 4u);
                        for (std::uint32_t k = 0; k < n; ++k) subset.push_back(static_cast<int>(u32(a + 4 + 4 * k)));
                    } else if (c.kind == 0x8066u && c.size >= 24u) {
                        const int which = index_of(u32(a));
                        const std::uint32_t primitive = u32(a + 4), count = u32(a + 8), runs = u32(a + 12);
                        if (which < 0 || which >= static_cast<int>(arrays.size())) continue;
                        const Arrays &source = arrays[which];
                        if (source.positions.empty() || count == 0u || count > 65535u || runs > 65535u) continue;
                        // This draw's vertices, added once each.
                        std::map<std::uint32_t, std::uint32_t> added;
                        const auto vertex = [&](std::uint32_t i) -> std::uint32_t {
                            if (const auto found = added.find(i); found != added.end()) return found->second;
                            const std::uint32_t index = static_cast<std::uint32_t>(model.raw.size());
                            model.raw.push_back(source.positions[i]);
                            model.vertices.push_back({source.positions[i][0], source.positions[i][1], source.positions[i][2],
                                                      source.uv[i][0], source.uv[i][1], source.colours[i]});
                            Model::Skin skin;
                            if (blends && source.weight_count > 0) {
                                float total = 0.f;
                                int used = 0;
                                for (int k = 0; k < source.weight_count && used < 4; ++k) {
                                    const float w = source.weights[i][k];
                                    if (w <= 0.f) continue;
                                    const int slot = k < static_cast<int>(subset.size()) ? subset[k] : k;
                                    if (slot < 0 || slot >= static_cast<int>(bone_info[drawer].blend.size())) continue;
                                    skin.bind[used] = bind(drawer, slot);
                                    skin.weight[used++] = w;
                                    total += w;
                                }
                                if (used > 1) model.skinned = true;
                                if (total > 0.f)
                                    for (int k = 0; k < used; ++k) skin.weight[k] /= total;
                                else skin.bind[0] = bind(drawer, -1), skin.weight[0] = 1.f;
                            } else {
                                skin.bind[0] = bind(drawer, -1), skin.weight[0] = 1.f;
                            }
                            model.skin.push_back(skin);
                            return added[i] = index;
                        };
                        const bool indexed = (primitive & 0x100u) == 0u;
                        const std::uint8_t *indices = a + 16;
                        const std::size_t room = c.size - 24u;
                        const std::uint32_t first = indexed ? 0u : (room >= 4u ? u32(indices) : 0u);
                        const int index_size = source.index_size != 0 ? source.index_size : 2;
                        if (indexed && room < static_cast<std::size_t>(count) * runs * index_size) continue;
                        for (std::uint32_t r = 0; r < runs; ++r) {
                            std::vector<std::uint32_t> run;
                            for (std::uint32_t k = 0; k < count; ++k) {
                                const std::size_t n = static_cast<std::size_t>(r) * count + k;
                                std::uint32_t i = indexed ? (index_size == 1 ? indices[n] : u16(indices + 2 * n)) : first + static_cast<std::uint32_t>(n);
                                if (i >= source.positions.size()) i = 0;
                                run.push_back(i);
                            }
                            const auto triangle = [&](std::uint32_t p, std::uint32_t q, std::uint32_t s) {
                                if (p == q || q == s || p == s) return;
                                batch.triangles.insert(batch.triangles.end(), {vertex(p), vertex(q), vertex(s)});
                            };
                            if ((primitive & 0xFFu) == 4u)
                                for (std::size_t k = 2; k < run.size(); ++k)
                                    (k & 1u) != 0u ? triangle(run[k - 1], run[k - 2], run[k]) : triangle(run[k - 2], run[k - 1], run[k]);
                            else if ((primitive & 0xFFu) == 3u)
                                for (std::size_t k = 2; k < run.size(); k += 3) triangle(run[k - 2], run[k - 1], run[k]);
                        }
                    }
                }
                if (!batch.triangles.empty()) {
                    if (model.name.size() > 1u && model.name[0] == 's' && model.name[1] != 't') batch.group = 1;
                    model.batches.push_back(std::move(batch));
                }
            }
        }
    }

    // Motions.
    for (const Block &b : parts) {
        if (b.kind != 0x0Bu) continue;
        Animation animation;
        animation.name = b.name();
        std::vector<Block> curves;
        struct Use { int bone, kind, curve; };
        std::vector<Use> uses;
        for (const Block &c : children(b)) {
            const std::uint8_t *a = c.args();
            if (c.kind == 0x80B1u && c.size >= 16u) animation.first = f32(a), animation.last = f32(a + 4);
            else if (c.kind == 0x80B2u && c.size >= 12u && f32(a) > 0.f) animation.rate = f32(a);
            else if (c.kind == 0x80B3u && c.size >= 24u) {
                const std::uint32_t what = u32(a + 4);
                const int kind = what == 0x48u ? 0 : what == 0x4Bu ? 1 : what == 0x4Cu ? 2 : -1;
                if (kind >= 0) uses.push_back({index_of(u32(a)), kind, index_of(u32(a + 12))});
            } else if (c.kind == 0x0Cu) {
                curves.push_back(c);
            }
        }
        for (const Use &use : uses) {
            if (use.bone < 0 || use.bone >= static_cast<int>(model.bones.size()) || use.curve >= static_cast<int>(curves.size())) continue;
            const Block &curve = curves[use.curve];
            const std::uint8_t *head = curve.at + curve.header;
            if (curve.size < 0x2Cu || curve.header + 16u > curve.size) continue;
            const std::uint32_t interpolation = u32(head), dims = u32(head + 4), keys = u32(head + 8);
            if (dims == 0u || dims > 4u || keys == 0u || 0x2Cu + static_cast<std::size_t>(keys) * (1u + dims) * 4u > curve.size) continue;
            Animation::Channel channel;
            channel.bone = use.bone;
            channel.kind = use.kind;
            channel.linear = interpolation != 0u;
            for (std::uint32_t k = 0; k < keys; ++k) {
                const std::uint8_t *key = curve.at + 0x2C + static_cast<std::size_t>(k) * (1u + dims) * 4u;
                channel.frames.push_back(f32(key));
                std::array<float, 4> value{0.f, 0.f, 0.f, 1.f};
                for (std::uint32_t d = 0; d < dims; ++d) value[d] = f32(key + 4 + 4 * d);
                channel.values.push_back(value);
            }
            animation.channels.push_back(std::move(channel));
        }
        if (!animation.channels.empty()) model.animations.push_back(std::move(animation));
    }

    if (model.vertices.empty()) {
        error = "it has no triangles";
        return std::nullopt;
    }
    std::vector<Matrix> places;
    pose_bones(model, nullptr, 0.f, places);
    pose_model(model, places, model.vertices);
    for (int a = 0; a < 3; ++a) model.min[a] = 1e30f, model.max[a] = -1e30f;
    for (const Model::Vertex &v : model.vertices) {
        const float p[3] = {v.x, v.y, v.z};
        for (int a = 0; a < 3; ++a) model.min[a] = std::min(model.min[a], p[a]), model.max[a] = std::max(model.max[a], p[a]);
    }
    return model;
}

void pose_bones(const Model &model, const Animation *animation, float frame, std::vector<Matrix> &places) {
    std::vector<Model::Bone> bones = model.bones;
    if (animation != nullptr)
        for (const Animation::Channel &channel : animation->channels) {
            Model::Bone &bone = bones[channel.bone];
            const std::vector<float> &f = channel.frames;
            std::size_t k = 0;
            while (k + 1u < f.size() && f[k + 1u] <= frame) ++k;
            std::array<float, 4> value = channel.values[k];
            if (channel.linear && k + 1u < f.size() && f[k + 1u] > f[k] && frame > f[k]) {
                const float t = std::min(1.f, (frame - f[k]) / (f[k + 1u] - f[k]));
                std::array<float, 4> next = channel.values[k + 1u];
                if (channel.kind == 1) {  // turn the shorter way
                    const float dot = value[0] * next[0] + value[1] * next[1] + value[2] * next[2] + value[3] * next[3];
                    if (dot < 0.f)
                        for (float &c : next) c = -c;
                }
                for (int c = 0; c < 4; ++c) value[c] += (next[c] - value[c]) * t;
            }
            float *target = channel.kind == 0 ? bone.move : channel.kind == 1 ? bone.turn : bone.scale;
            for (int c = 0; c < (channel.kind == 1 ? 4 : 3); ++c) target[c] = value[c];
        }
    places.assign(bones.size(), kIdentity);
    std::vector<bool> done(bones.size(), false);
    const std::function<const Matrix &(std::size_t, int)> world = [&](std::size_t i, int depth) -> const Matrix & {
        if (done[i]) return places[i];
        const Model::Bone &bone = bones[i];
        Matrix local = place(bone.move, bone.turn, bone.scale);
        if (bone.parent >= 0 && static_cast<std::size_t>(bone.parent) != i && depth < 64)
            local = multiply(world(static_cast<std::size_t>(bone.parent), depth + 1), local);
        places[i] = local;
        done[i] = true;
        return places[i];
    };
    for (std::size_t i = 0; i < bones.size(); ++i) world(i, 0);
}

void pose_model(const Model &model, const std::vector<Matrix> &places, std::vector<Model::Vertex> &out) {
    out.resize(model.raw.size());
    std::vector<Matrix> binds(model.binds.size());
    for (std::size_t i = 0; i < binds.size(); ++i) {
        const Model::Bind &b = model.binds[i];
        binds[i] = b.bone >= 0 && static_cast<std::size_t>(b.bone) < places.size() ? multiply(places[b.bone], b.offset) : b.offset;
    }
    for (std::size_t i = 0; i < model.raw.size(); ++i) {
        const std::array<float, 3> &p = model.raw[i];
        const Model::Skin &s = model.skin[i];
        float q[3]{};
        for (int j = 0; j < 4; ++j) {
            if (s.weight[j] <= 0.f) continue;
            const Matrix &m = binds[s.bind[j]];
            for (int r = 0; r < 3; ++r) q[r] += s.weight[j] * (m[r] * p[0] + m[4 + r] * p[1] + m[8 + r] * p[2] + m[12 + r]);
        }
        out[i].x = q[0], out[i].y = q[1], out[i].z = q[2];
        if (i < model.vertices.size()) out[i].u = model.vertices[i].u, out[i].v = model.vertices[i].v, out[i].colour = model.vertices[i].colour;
    }
}

}  // namespace spookycerberus
