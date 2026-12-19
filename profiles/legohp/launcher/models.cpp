#include "models.hpp"

#include "lz.hpp"
#include "textures.hpp"

#include <algorithm>
#include <cmath>
#include <cstring>
#include <fstream>
#include <map>
#include <string_view>
#include <tuple>

namespace spookycerberus {
namespace {

constexpr std::string_view kGmoMagic{"OMG.00.1PSP", 11};

std::uint32_t u32(const std::uint8_t *p) { return p[0] | (p[1] << 8u) | (p[2] << 16u) | (std::uint32_t{p[3]} << 24u); }

bool starts(const std::string &text, const char *prefix) { return text.rfind(prefix, 0) == 0; }

// A loose GMO's size: its header and its file block.
std::size_t loose_size(const std::uint8_t *data, std::size_t room) {
    if (room < 24u) return 0u;
    const std::size_t size = 16u + u32(data + 20);
    return size <= room ? size : 0u;
}

// A robot part's name, "ch00_00B" -> "ch00_00 body".
std::string robot_label(const std::string &name) {
    static const std::pair<const char *, const char *> kParts[] = {
        {"AL", "left arm"}, {"AR", "right arm"}, {"B", "body"}, {"H", "head"}, {"L", "legs"}};
    const std::size_t cut = name.find_last_of("0123456789");
    if (cut == std::string::npos || cut + 1u >= name.size()) return name;
    const std::string base = name.substr(0, cut + 1u), part = name.substr(cut + 1u);
    for (const auto &[code, words] : kParts)
        if (part == code) return base + " " + words;
    return name;
}

// A level's name, "R2_F3_map02" -> "Floor 3, area 02".
std::string level_label(const std::string &name) {
    if (name.size() >= 6u && starts(name, "R2_F") && name[4] >= '0' && name[4] <= '9' && name[5] == '_') {
        const std::string rest = name.substr(6);
        const std::string floor = std::string("Floor ") + name[4];
        if (starts(rest, "map")) return floor + ", area " + rest.substr(3);
        if (rest == "boss") return floor + ", boss room";
    }
    if (starts(name, "R2_Fight_map")) return "Versus arena " + name.substr(12);
    return name;
}

bool is_level_name(const std::string &name) {
    return name.find("map") != std::string::npos || name.find("boss") != std::string::npos || starts(name, "heaven") ||
           starts(name, "ending") || starts(name, "BTL_") || starts(name, "R2_");
}

// Joins `extra` onto `model`, its batches in `group`.
void merge(Model &model, Model &&extra, int group) {
    const auto vertex_base = static_cast<std::uint32_t>(model.vertices.size());
    const auto bind_base = static_cast<std::uint16_t>(model.binds.size());
    const int texture_base = static_cast<int>(model.textures.size());
    const int bone_base = static_cast<int>(model.bones.size());
    for (Model::Bone bone : extra.bones) {
        if (bone.parent >= 0) bone.parent += bone_base;
        model.bones.push_back(std::move(bone));
    }
    for (Model::Bind bind : extra.binds) {
        if (bind.bone >= 0) bind.bone += bone_base;
        model.binds.push_back(bind);
    }
    for (Model::Skin skin : extra.skin) {
        for (std::uint16_t &b : skin.bind) b = static_cast<std::uint16_t>(b + bind_base);
        model.skin.push_back(skin);
    }
    model.vertices.insert(model.vertices.end(), extra.vertices.begin(), extra.vertices.end());
    model.raw.insert(model.raw.end(), extra.raw.begin(), extra.raw.end());
    for (Image &texture : extra.textures) model.textures.push_back(std::move(texture));
    for (std::string &name : extra.texture_names) model.texture_names.push_back(std::move(name));
    for (std::string &name : extra.missing) model.missing.push_back(std::move(name));
    for (Model::Batch batch : extra.batches) {
        for (std::uint32_t &i : batch.triangles) i += vertex_base;
        if (batch.texture >= 0) batch.texture += texture_base;
        batch.group = group;
        model.batches.push_back(std::move(batch));
    }
    for (int a = 0; a < 3; ++a) model.min[a] = std::min(model.min[a], extra.min[a]), model.max[a] = std::max(model.max[a], extra.max[a]);
}

}  // namespace

const char *group_name(ModelGroup group) {
    switch (group) {
    case ModelGroup::Robots: return "Robot parts";
    case ModelGroup::Bosses: return "Bosses";
    case ModelGroup::Items: return "Items";
    case ModelGroup::LevelPieces: return "Level pieces";
    case ModelGroup::Other: return "Other";
    case ModelGroup::Levels: return "Levels";
    }
    return "";
}

ModelLibrary::ModelLibrary(GameArchive &archive) : archive_(archive) { thread_ = std::thread([this] { scan(); }); }

ModelLibrary::~ModelLibrary() {
    stop_ = true;
    if (thread_.joinable()) thread_.join();
}

void ModelLibrary::scan() {
    std::map<std::pair<std::size_t, std::size_t>, std::size_t> seen;  // (hash, size) -> entries_
    const auto &files = archive_.entries();
    for (std::size_t f = 0u; f < files.size() && !stop_; ++f) {
        progress_ = static_cast<float>(f) / static_cast<float>(files.size());
        const ArchiveEntry &file = files[f];
        if (file.is("PSMF") || file.is("RIFF") || file.is("MIG.") || file.is("VAGp") || file.is("\x89PNG")) continue;
        const std::vector<std::uint8_t> bytes = archive_.read(file);
        if (bytes.empty()) continue;
        const std::string_view all(reinterpret_cast<const char *>(bytes.data()), bytes.size());

        // The pictures the scenes list by name (".TDL": count, then 24 bytes each: name, size, where from the list).
        for (std::size_t at = all.find(".TDL"); at != std::string_view::npos; at = all.find(".TDL", at + 1u)) {
            if (at + 16u > bytes.size()) break;
            const std::uint32_t count = u32(bytes.data() + at + 4);
            if (count == 0u || count > 4096u || at + 16u + 24u * count > bytes.size()) continue;
            for (std::uint32_t k = 0; k < count; ++k) {
                const std::uint8_t *row = bytes.data() + at + 16 + 24 * k;
                const std::string name(reinterpret_cast<const char *>(row), strnlen(reinterpret_cast<const char *>(row), 16));
                const std::uint32_t size = u32(row + 16), from = u32(row + 20);
                if (name.empty() || at + from + size > bytes.size()) continue;
                pictures_.push_back({name, {file.number, static_cast<std::uint32_t>(at + from), size}});
            }
        }

        // Packed picture lists (the robots' parts: one per model, in the models' order).
        std::vector<std::pair<std::uint32_t, std::uint32_t>> packed_lists;
        for (std::size_t at = all.find(".TDL"); at != std::string_view::npos; at = all.find(".TDL", at + 1u)) {
            if (at < 6u || !is_packed(bytes.data() + at - 6u, bytes.size() - at + 6u)) continue;
            std::size_t used = 0u;
            const std::vector<std::uint8_t> list = unpack(bytes.data() + at - 6u, bytes.size() - at + 6u, &used);
            if (list.size() >= 16u && std::memcmp(list.data(), ".TDL", 4) == 0)
                packed_lists.emplace_back(static_cast<std::uint32_t>(at - 6u), static_cast<std::uint32_t>(used));
        }
        std::size_t robot = 0;
        // The models, in the order the file has them.
        struct Found {
            std::string name;
            std::uint32_t offset, size;
            bool packed;
            std::size_t hash, length;
        };
        std::vector<Found> found;
        for (std::size_t at = all.find(kGmoMagic); at != std::string_view::npos; at = all.find(kGmoMagic, at + 1u)) {
            if (at >= 6u && is_packed(bytes.data() + at - 6u, bytes.size() - at + 6u)) {
                std::size_t used = 0u;
                const std::vector<std::uint8_t> gmo = unpack(bytes.data() + at - 6u, bytes.size() - at + 6u, &used);
                if (gmo.size() >= 16u && std::memcmp(gmo.data(), kGmoMagic.data(), kGmoMagic.size()) == 0) {
                    const std::string_view text(reinterpret_cast<const char *>(gmo.data()), gmo.size());
                    found.push_back({gmo_name(gmo.data(), gmo.size()), static_cast<std::uint32_t>(at - 6u),
                                     static_cast<std::uint32_t>(used), true, std::hash<std::string_view>{}(text), gmo.size()});
                    continue;
                }
            }
            const std::size_t size = loose_size(bytes.data() + at, bytes.size() - at);
            if (size == 0u) continue;
            found.push_back({gmo_name(bytes.data() + at, size), static_cast<std::uint32_t>(at), static_cast<std::uint32_t>(size), false,
                             std::hash<std::string_view>{}(all.substr(at, size)), size});
            at += size - 1u;
        }
        const bool scene = file.is("MSCR");
        std::size_t last_level = std::string::npos;  // in entries_
        for (std::size_t k = 0; k < found.size(); ++k) {
            const Found &model = found[k];
            ModelEntry entry{model.name, model.name, ModelGroup::Other, file.number, model.offset, model.size, model.packed, 1, -1};
            bool shadow = false;
            if (scene) {
                const std::string previous = k > 0u ? found[k - 1u].name : std::string();
                shadow = k > 0u && starts(model.name, "s") &&
                         (model.name == "s" + previous || (is_level_name(previous) && !starts(previous, "s") && model.name != "stdoor") ||
                          (starts(previous, "stmap") && is_level_name(previous)));
                if (!shadow && is_level_name(model.name)) entry.group = ModelGroup::Levels, entry.label = level_label(model.name);
                else if (!shadow) entry.group = ModelGroup::LevelPieces;
            } else if (starts(model.name, "ch")) {
                entry.group = ModelGroup::Robots, entry.label = robot_label(model.name);
                if (model.packed && robot < packed_lists.size()) std::tie(entry.list_offset, entry.list_size) = packed_lists[robot];
                ++robot;
            } else if (starts(model.name, "Boss")) {
                entry.group = ModelGroup::Bosses;
                entry.label = model.name.substr(0, model.name.find("_ALL"));
            } else if (file.is("PACK") && starts(model.name, "item")) {
                entry.group = ModelGroup::Items;
            } else if (entry.label.empty()) {
                entry.label = "File " + std::to_string(file.number);
            }
            if (shadow) {
                ModelEntry shade = entry;
                shade.group = ModelGroup::Levels;
                if (last_level != std::string::npos && entries_[last_level].shadow < 0) {
                    entries_[last_level].shadow = static_cast<int>(entries_.size());
                    shade.label.clear();  // not listed: shown with its level
                    entries_.push_back(shade);
                }
                continue;
            }
            const auto key = std::make_pair(model.hash, model.length);
            if (const auto known = seen.find(key); known != seen.end()) {
                ++entries_[known->second].copies;
                last_level = std::string::npos;
                // Its shadow is the same as before: still skip it.
                if (entries_[known->second].group == ModelGroup::Levels) last_level = known->second;
                continue;
            }
            seen.emplace(key, entries_.size());
            if (entry.group == ModelGroup::Levels) last_level = entries_.size();
            entries_.push_back(std::move(entry));
        }
    }
    std::sort(pictures_.begin(), pictures_.end(), [](const auto &a, const auto &b) { return a.first < b.first; });
    // By group (levels last), keeping the archive's order; shadows keep their place for the levels pointing at them.
    std::vector<std::size_t> order(entries_.size());
    for (std::size_t i = 0; i < order.size(); ++i) order[i] = i;
    std::stable_sort(order.begin(), order.end(), [&](std::size_t a, std::size_t b) {
        const auto rank = [&](std::size_t i) { return static_cast<int>(entries_[i].group) * 2 + (entries_[i].label.empty() ? 1 : 0); };
        return rank(a) < rank(b);
    });
    std::vector<int> where(entries_.size());
    for (std::size_t i = 0; i < order.size(); ++i) where[order[i]] = static_cast<int>(i);
    std::vector<ModelEntry> sorted;
    for (const std::size_t i : order) {
        ModelEntry entry = entries_[i];
        if (entry.shadow >= 0) entry.shadow = where[entry.shadow];
        sorted.push_back(std::move(entry));
    }
    entries_ = std::move(sorted);
    progress_ = 1.f;
    ready_ = true;
}

std::vector<std::uint8_t> ModelLibrary::bytes(const ModelEntry &entry) const {
    const ArchiveEntry *file = archive_.find(entry.number);
    if (file == nullptr) return {};
    std::vector<std::uint8_t> data = archive_.read(*file, entry.offset, entry.size);
    if (entry.packed) data = unpack(data.data(), data.size());
    return data;
}

std::optional<Model> ModelLibrary::load(const ModelEntry &entry, std::string &error) const {
    const std::vector<std::uint8_t> data = bytes(entry);
    if (data.empty()) {
        error = "The archive cannot be read.";
        return std::nullopt;
    }
    const int number = entry.number;
    // A robot part's own pictures, in order.
    std::vector<std::optional<Image>> own;
    if (entry.list_size != 0u)
        if (const ArchiveEntry *file = archive_.find(entry.number)) {
            const std::vector<std::uint8_t> packed = archive_.read(*file, entry.list_offset, entry.list_size);
            const std::vector<std::uint8_t> list = unpack(packed.data(), packed.size());
            if (list.size() >= 16u) {
                const std::uint32_t count = std::min<std::uint32_t>(u32(list.data() + 4), 64u);
                for (std::uint32_t k = 0; k < count && 16u + 24u * k + 24u <= list.size(); ++k) {
                    const std::uint8_t *row = list.data() + 16 + 24 * k;
                    const std::uint32_t size = u32(row + 16), from = u32(row + 20);
                    own.push_back(from + size <= list.size() ? decode_gim(list.data() + from, size) : std::nullopt);
                }
            }
        }
    const TextureLookup lookup = [this, number, &own](const std::string &name, std::size_t index) -> std::optional<Image> {
        if (index < own.size() && own[index]) return own[index];
        const auto low = std::lower_bound(pictures_.begin(), pictures_.end(), name,
                                          [](const auto &item, const std::string &key) { return item.first < key; });
        const Picture *best = nullptr;
        for (auto it = low; it != pictures_.end() && it->first == name; ++it)
            if (best == nullptr || it->second.number == number) best = &it->second;
        if (best == nullptr) return std::nullopt;
        const ArchiveEntry *file = archive_.find(best->number);
        if (file == nullptr) return std::nullopt;
        const std::vector<std::uint8_t> gim = archive_.read(*file, best->offset, best->size);
        return decode_gim(gim.data(), gim.size());
    };
    return decode_gmo(data.data(), data.size(), lookup, error);
}

std::optional<Model> ModelLibrary::load_level(const ModelEntry &entry, std::string &error) const {
    std::optional<Model> model = load(entry, error);
    if (model && entry.shadow >= 0 && static_cast<std::size_t>(entry.shadow) < entries_.size()) {
        std::string ignored;
        if (std::optional<Model> shadow = load(entries_[entry.shadow], ignored)) merge(*model, std::move(*shadow), 1);
    }
    return model;
}

void render_model(const Model &model, const ModelView &view, int width, int height, std::vector<std::uint8_t> &rgba,
                  const std::vector<Model::Vertex> *posed) {
    const std::vector<Model::Vertex> &vertices =
        posed != nullptr && posed->size() == model.vertices.size() ? *posed : model.vertices;
    rgba.assign(static_cast<std::size_t>(width) * height * 4u, 0u);
    std::vector<float> depth(static_cast<std::size_t>(width) * height, 1e30f);
    for (int y = 0; y < height; ++y)  // background: a soft vertical gradient
        for (int x = 0; x < width; ++x) {
            std::uint8_t *p = &rgba[(static_cast<std::size_t>(y) * width + x) * 4u];
            const float t = static_cast<float>(y) / static_cast<float>(height);
            if (view.stand) {  // a light studio backdrop
                p[0] = static_cast<std::uint8_t>(205 - 60 * t), p[1] = static_cast<std::uint8_t>(205 - 62 * t);
                p[2] = static_cast<std::uint8_t>(212 - 64 * t), p[3] = 255;
            } else {
                p[0] = static_cast<std::uint8_t>(34 + 20 * t), p[1] = static_cast<std::uint8_t>(44 + 30 * t);
                p[2] = static_cast<std::uint8_t>(70 + 40 * t), p[3] = 255;
            }
        }
    float centre[3], radius = 0.f;
    for (int a = 0; a < 3; ++a) {
        centre[a] = (model.min[a] + model.max[a]) * 0.5f;
        radius = std::max(radius, (model.max[a] - model.min[a]) * 0.5f);
    }
    if (radius <= 0.f) radius = 1.f;
    const float cy = std::cos(view.yaw), sy = std::sin(view.yaw), cp = std::cos(view.pitch), sp = std::sin(view.pitch);
    const float cut = view.cut >= 1.f ? 1e30f : model.min[1] + (model.max[1] - model.min[1]) * view.cut;
    const float distance = radius * 2.6f / std::max(view.zoom, 0.05f);
    const float focal = static_cast<float>(std::min(width, height)) * 1.2f;
    struct Projected {
        float x, y, z, u, v;
        std::uint32_t colour;
        bool ok;
    };
    std::vector<Projected> points(vertices.size());
    for (std::size_t i = 0u; i < vertices.size(); ++i) {
        const Model::Vertex &v = vertices[i];
        const float x = v.x - centre[0], y = v.y - centre[1], z = v.z - centre[2];
        const float x1 = x * cy + z * sy, z1 = -x * sy + z * cy;
        const float y2 = y * cp - z1 * sp, z2 = y * sp + z1 * cp;
        const float px = x1 - view.pan[0] * radius, py = y2 - view.pan[1] * radius, pz = distance - z2;
        Projected &p = points[i];
        p.ok = pz > radius * 0.02f;
        p.z = pz;
        p.x = width * 0.5f + px / pz * focal;
        p.y = height * 0.5f - py / pz * focal;
        p.u = v.u, p.v = v.v, p.colour = v.colour;
    }
    const auto plot_line = [&](const Projected &a, const Projected &b) {
        const int steps = static_cast<int>(std::max(std::fabs(b.x - a.x), std::fabs(b.y - a.y))) + 1;
        if (steps > 4 * (width + height)) return;
        for (int s = 0; s <= steps; ++s) {
            const float t = static_cast<float>(s) / static_cast<float>(steps);
            const int x = static_cast<int>(a.x + (b.x - a.x) * t), y = static_cast<int>(a.y + (b.y - a.y) * t);
            if (x < 0 || y < 0 || x >= width || y >= height) continue;
            std::uint8_t *p = &rgba[(static_cast<std::size_t>(y) * width + x) * 4u];
            p[0] = 255, p[1] = 220, p[2] = 90;
        }
    };
    // Shadows last, darkening what is under them.
    for (int pass = 0; pass < 2; ++pass)
        for (const Model::Batch &batch : model.batches) {
            if (((view.hidden >> batch.group) & 1u) != 0u || (batch.group == 1) != (pass == 1)) continue;
            const Image *texture = view.textured && batch.texture >= 0 && batch.texture < static_cast<int>(model.textures.size()) &&
                                           !model.textures[batch.texture].rgba.empty()
                                       ? &model.textures[batch.texture]
                                       : nullptr;
            if (pass == 1 && texture == nullptr && view.textured) continue;  // a shadow whose texture is not on the disc
            for (std::size_t k = 0u; k + 2u < batch.triangles.size(); k += 3u) {
                const std::uint32_t i0 = batch.triangles[k], i1 = batch.triangles[k + 1u], i2 = batch.triangles[k + 2u];
                if (i0 >= points.size() || i1 >= points.size() || i2 >= points.size()) continue;
                const Projected &a = points[i0], &b = points[i1], &c = points[i2];
                if (!a.ok || !b.ok || !c.ok) continue;
                const Model::Vertex &va = vertices[i0], &vb = vertices[i1], &vc = vertices[i2];
                if (std::max({va.y, vb.y, vc.y}) > cut) continue;  // the cut-away
                // Light: the face's normal (model space, turned like the camera) against the view.
                float shade = 1.f;
                if (view.lighting && pass == 0) {
                    const float e1[3]{vb.x - va.x, vb.y - va.y, vb.z - va.z}, e2[3]{vc.x - va.x, vc.y - va.y, vc.z - va.z};
                    const float n[3]{e1[1] * e2[2] - e1[2] * e2[1], e1[2] * e2[0] - e1[0] * e2[2], e1[0] * e2[1] - e1[1] * e2[0]};
                    const float length = std::sqrt(n[0] * n[0] + n[1] * n[1] + n[2] * n[2]);
                    if (length > 0.f) {
                        const float nz1 = -n[0] * sy + n[2] * cy;
                        const float nz2 = n[1] * sp + nz1 * cp;
                        const float floor = view.stand ? 0.55f : 0.45f;
                        shade = floor + (1.f - floor) * std::fabs(nz2 / length);
                    }
                }
                const float area = (b.x - a.x) * (c.y - a.y) - (c.x - a.x) * (b.y - a.y);
                if (std::fabs(area) < 1e-6f) continue;
                const int x0 = std::max(0, static_cast<int>(std::floor(std::min({a.x, b.x, c.x}))));
                const int x1 = std::min(width - 1, static_cast<int>(std::ceil(std::max({a.x, b.x, c.x}))));
                const int y0 = std::max(0, static_cast<int>(std::floor(std::min({a.y, b.y, c.y}))));
                const int y1 = std::min(height - 1, static_cast<int>(std::ceil(std::max({a.y, b.y, c.y}))));
                if (x0 > x1 || y0 > y1) continue;
                const float ia = 1.f / a.z, ib = 1.f / b.z, ic = 1.f / c.z;
                for (int y = y0; y <= y1; ++y)
                    for (int x = x0; x <= x1; ++x) {
                        const float px = x + 0.5f, py = y + 0.5f;
                        const float w0 = ((b.x - px) * (c.y - py) - (c.x - px) * (b.y - py)) / area;
                        const float w1 = ((c.x - px) * (a.y - py) - (a.x - px) * (c.y - py)) / area;
                        const float w2 = 1.f - w0 - w1;
                        if (w0 < 0.f || w1 < 0.f || w2 < 0.f) continue;
                        const float z = 1.f / (w0 * ia + w1 * ib + w2 * ic);
                        float &stored = depth[static_cast<std::size_t>(y) * width + x];
                        if (pass == 0 ? z >= stored : z > stored * 1.002f) continue;
                        const float p0 = w0 * ia * z, p1 = w1 * ib * z, p2 = w2 * ic * z;  // perspective-correct
                        float r = 1.f, g = 1.f, bl = 1.f, alpha = 1.f;
                        if (texture != nullptr) {
                            float u = p0 * a.u + p1 * b.u + p2 * c.u, v = p0 * a.v + p1 * b.v + p2 * c.v;
                            if (!std::isfinite(u) || !std::isfinite(v)) u = v = 0.f;
                            u -= std::floor(u), v -= std::floor(v);  // wrap
                            const int tx = std::min(texture->width - 1, static_cast<int>(u * texture->width));
                            const int ty = std::min(texture->height - 1, static_cast<int>(v * texture->height));
                            const std::uint8_t *t = &texture->rgba[(static_cast<std::size_t>(ty) * texture->width + tx) * 4u];
                            if (pass == 0 && t[3] < 96u) continue;  // alpha test
                            r = t[0] / 255.f, g = t[1] / 255.f, bl = t[2] / 255.f, alpha = t[3] / 255.f;
                        } else if (pass == 0) {
                            r = 0.80f, g = 0.79f, bl = 0.76f;
                        } else {
                            r = g = bl = 0.f, alpha = 0.35f;
                        }
                        const auto channel = [&](int s) {
                            return (p0 * (a.colour >> s & 255u) + p1 * (b.colour >> s & 255u) + p2 * (c.colour >> s & 255u)) / 255.f;
                        };
                        const float lit = pass == 0 ? view.bright : 1.f;
                        r *= std::min(1.f, channel(0) * lit) * shade, g *= std::min(1.f, channel(8) * lit) * shade, bl *= std::min(1.f, channel(16) * lit) * shade;
                        std::uint8_t *out = &rgba[(static_cast<std::size_t>(y) * width + x) * 4u];
                        if (pass == 0) {
                            stored = z;
                            out[0] = static_cast<std::uint8_t>(std::min(1.f, r) * 255.f);
                            out[1] = static_cast<std::uint8_t>(std::min(1.f, g) * 255.f);
                            out[2] = static_cast<std::uint8_t>(std::min(1.f, bl) * 255.f);
                        } else {  // a shadow multiplies what is there
                            alpha *= channel(24);
                            const float keep = 1.f - alpha;
                            out[0] = static_cast<std::uint8_t>(out[0] * (keep + alpha * std::min(1.f, r)));
                            out[1] = static_cast<std::uint8_t>(out[1] * (keep + alpha * std::min(1.f, g)));
                            out[2] = static_cast<std::uint8_t>(out[2] * (keep + alpha * std::min(1.f, bl)));
                        }
                    }
                if (view.wireframe) plot_line(a, b), plot_line(b, c), plot_line(c, a);
            }
        }
}

// ---- Export to glTF (.glb) ----

namespace {

std::string number(float value) {
    if (!std::isfinite(value)) value = 0.f;
    char text[32];
    std::snprintf(text, sizeof text, "%.6g", static_cast<double>(value));
    return text;
}

std::string json_string(const std::string &text) {
    std::string out = "\"";
    for (const unsigned char c : text) {
        if (c == '"' || c == '\\') out += '\\', out += static_cast<char>(c);
        else if (c < 0x20u || c >= 0x80u) {  // the game's names are not UTF-8: each byte as itself (Latin-1)
            char code[8];
            std::snprintf(code, sizeof code, "\\u%04x", c);
            out += code;
        } else out += static_cast<char>(c);
    }
    return out + "\"";
}

using Matrix = std::array<float, 16>;

// The inverse of a place (turn, scale and move; columns first).
Matrix inverse(const Matrix &m) {
    const float a = m[0], b = m[4], c = m[8], d = m[1], e = m[5], f = m[9], g = m[2], h = m[6], i = m[10];
    const float det = a * (e * i - f * h) - b * (d * i - f * g) + c * (d * h - e * g);
    if (std::fabs(det) < 1e-20f) return {1, 0, 0, 0, 0, 1, 0, 0, 0, 0, 1, 0, 0, 0, 0, 1};
    const float s = 1.f / det;
    Matrix r{};
    r[0] = (e * i - f * h) * s, r[4] = (c * h - b * i) * s, r[8] = (b * f - c * e) * s;
    r[1] = (f * g - d * i) * s, r[5] = (a * i - c * g) * s, r[9] = (c * d - a * f) * s;
    r[2] = (d * h - e * g) * s, r[6] = (b * g - a * h) * s, r[10] = (a * e - b * d) * s;
    for (int row = 0; row < 3; ++row) r[12 + row] = -(r[row] * m[12] + r[4 + row] * m[13] + r[8 + row] * m[14]);
    r[15] = 1.f;
    return r;
}

}  // namespace

std::string export_glb(const Model &model, unsigned hidden, const std::filesystem::path &file) {
    const auto &v = model.vertices;
    std::map<int, std::vector<std::uint32_t>> triangles;  // per texture
    std::vector<bool> used(v.size(), false);
    for (const Model::Batch &batch : model.batches) {
        if (((hidden >> batch.group) & 1u) != 0u) continue;
        std::vector<std::uint32_t> &list = triangles[batch.texture];
        for (const std::uint32_t i : batch.triangles)
            if (i < v.size()) list.push_back(i), used[i] = true;
    }
    std::erase_if(triangles, [](const auto &entry) { return entry.second.size() < 3u; });
    if (triangles.empty()) return "Nothing to export.";
    std::vector<std::uint32_t> remap(v.size(), 0u), kept;
    for (std::size_t i = 0; i < v.size(); ++i)
        if (used[i]) remap[i] = static_cast<std::uint32_t>(kept.size()), kept.push_back(static_cast<std::uint32_t>(i));

    std::vector<std::uint8_t> bin;
    const auto align = [&] { while (bin.size() % 4u != 0u) bin.push_back(0u); };
    const auto append = [&](const void *data, std::size_t size) {
        const auto *bytes = static_cast<const std::uint8_t *>(data);
        bin.insert(bin.end(), bytes, bytes + size);
    };
    std::string views, accessors;
    int view_count = 0, accessor_count = 0;
    const auto add_view = [&](std::size_t offset, std::size_t length, int target) {
        if (!views.empty()) views += ",";
        views += "{\"buffer\":0,\"byteOffset\":" + std::to_string(offset) + ",\"byteLength\":" + std::to_string(length) +
                 (target != 0 ? ",\"target\":" + std::to_string(target) : std::string()) + "}";
        return view_count++;
    };
    const auto add_accessor = [&](int view, int component, std::size_t count, const char *type, const std::string &extra) {
        if (!accessors.empty()) accessors += ",";
        accessors += "{\"bufferView\":" + std::to_string(view) + ",\"componentType\":" + std::to_string(component) +
                     ",\"count\":" + std::to_string(count) + ",\"type\":\"" + type + "\"" + extra + "}";
        return accessor_count++;
    };

    float low[3] = {1e30f, 1e30f, 1e30f}, high[3] = {-1e30f, -1e30f, -1e30f};
    std::size_t offset = bin.size();
    for (const std::uint32_t i : kept) {
        const float p[3] = {v[i].x, v[i].y, v[i].z};
        for (int k = 0; k < 3; ++k) low[k] = std::min(low[k], p[k]), high[k] = std::max(high[k], p[k]);
        append(p, sizeof p);
    }
    const int position = add_accessor(add_view(offset, bin.size() - offset, 34962), 5126, kept.size(), "VEC3",
                                      ",\"min\":[" + number(low[0]) + "," + number(low[1]) + "," + number(low[2]) +
                                          "],\"max\":[" + number(high[0]) + "," + number(high[1]) + "," + number(high[2]) + "]");
    offset = bin.size();
    for (const std::uint32_t i : kept) {
        const float uv[2] = {v[i].u, v[i].v};
        append(uv, sizeof uv);
    }
    const int uv = add_accessor(add_view(offset, bin.size() - offset, 34962), 5126, kept.size(), "VEC2", "");
    offset = bin.size();
    for (const std::uint32_t i : kept) append(&v[i].colour, 4u);
    const int colour = add_accessor(add_view(offset, bin.size() - offset, 34962), 5121, kept.size(), "VEC4", ",\"normalized\":true");

    // A skeleton: each vertex's bones (the binds' bones) and weights.
    const std::size_t bone_count = model.bones.size();
    const bool rigged = bone_count > 0u && model.skin.size() == v.size();
    int joints = -1, weights = -1;
    if (rigged) {
        offset = bin.size();
        std::vector<std::array<float, 4>> weight_list;
        for (const std::uint32_t i : kept) {
            const Model::Skin &skin = model.skin[i];
            std::uint16_t bone[4]{};
            std::array<float, 4> weight{};
            float total = 0.f;
            for (int j = 0; j < 4; ++j) {
                if (skin.weight[j] <= 0.f || skin.bind[j] >= model.binds.size()) continue;
                const int b = model.binds[skin.bind[j]].bone;
                if (b < 0 || static_cast<std::size_t>(b) >= bone_count) continue;
                bone[j] = static_cast<std::uint16_t>(b);
                weight[j] = skin.weight[j];
                total += weight[j];
            }
            if (total <= 0.f) weight = {1.f, 0.f, 0.f, 0.f}, bone[0] = 0, total = 1.f;
            for (float &w : weight) w /= total;
            append(bone, sizeof bone);
            weight_list.push_back(weight);
        }
        joints = add_accessor(add_view(offset, bin.size() - offset, 34962), 5123, kept.size(), "VEC4", "");
        offset = bin.size();
        for (const auto &weight : weight_list) append(weight.data(), sizeof(float) * 4u);
        weights = add_accessor(add_view(offset, bin.size() - offset, 34962), 5126, kept.size(), "VEC4", "");
    }

    std::string images, textures, materials, primitives;
    int image_count = 0, material_count = 0;
    for (const auto &[texture, list] : triangles) {
        std::string material = "{\"name\":";
        const bool has_texture = texture >= 0 && static_cast<std::size_t>(texture) < model.textures.size() &&
                                 !model.textures[texture].rgba.empty();
        const std::string texture_name = has_texture && static_cast<std::size_t>(texture) < model.texture_names.size()
                                             ? model.texture_names[texture] : std::string();
        if (has_texture) {
            const Image &picture = model.textures[texture];
            bool cut = false, blend = false;
            for (std::size_t p = 3; p < picture.rgba.size(); p += 4) {
                if (picture.rgba[p] == 0u) cut = true;
                else if (picture.rgba[p] != 255u) blend = true;
            }
            align();
            const std::vector<std::uint8_t> png = encode_png(picture);
            const std::size_t at = bin.size();
            append(png.data(), png.size());
            const int view = add_view(at, png.size(), 0);
            if (!images.empty()) images += ",", textures += ",";
            images += "{\"bufferView\":" + std::to_string(view) + ",\"mimeType\":\"image/png\"" +
                      (texture_name.empty() ? std::string() : ",\"name\":" + json_string(texture_name)) + "}";
            textures += "{\"sampler\":0,\"source\":" + std::to_string(image_count) + "}";
            material += json_string(texture_name.empty() ? "texture " + std::to_string(texture) : texture_name) +
                        ",\"pbrMetallicRoughness\":{\"baseColorTexture\":{\"index\":" + std::to_string(image_count) +
                        "},\"metallicFactor\":0,\"roughnessFactor\":1}";
            if (blend) material += ",\"alphaMode\":\"BLEND\"";
            else if (cut) material += ",\"alphaMode\":\"MASK\",\"alphaCutoff\":0.5";
            ++image_count;
        } else {
            material += "\"untextured\",\"pbrMetallicRoughness\":{\"metallicFactor\":0,\"roughnessFactor\":1}";
        }
        material += ",\"doubleSided\":true}";
        if (!materials.empty()) materials += ",";
        materials += material;
        align();
        const std::size_t at = bin.size();
        for (const std::uint32_t index : list) {
            const std::uint32_t renumbered = remap[index];
            append(&renumbered, 4u);
        }
        const int indices = add_accessor(add_view(at, bin.size() - at, 34963), 5125, list.size(), "SCALAR", "");
        if (!primitives.empty()) primitives += ",";
        primitives += "{\"attributes\":{\"POSITION\":" + std::to_string(position) + ",\"TEXCOORD_0\":" + std::to_string(uv) +
                      ",\"COLOR_0\":" + std::to_string(colour) +
                      (rigged ? ",\"JOINTS_0\":" + std::to_string(joints) + ",\"WEIGHTS_0\":" + std::to_string(weights) : std::string()) +
                      "},\"indices\":" + std::to_string(indices) + ",\"material\":" + std::to_string(material_count++) + "}";
    }
    align();

    // The bones: node 1 + i, each placed in its parent's room; the vertices stand
    // as the bones do still, so each one's inverse bind is the inverse of where it stands.
    std::string nodes = "{\"name\":" + json_string(model.name) + ",\"mesh\":0" + (rigged ? ",\"skin\":0" : "") + "}";
    std::string scene_nodes = "0", skins, animations;
    if (rigged) {
        std::vector<Matrix> places;
        pose_bones(model, nullptr, 0.f, places);
        std::vector<std::vector<std::size_t>> children(bone_count);
        std::string joint_list;
        for (std::size_t i = 0; i < bone_count; ++i) {
            if (model.bones[i].parent >= 0) children[model.bones[i].parent].push_back(i);
            else scene_nodes += "," + std::to_string(1u + i);
            joint_list += (i != 0u ? "," : "") + std::to_string(1u + i);
        }
        offset = bin.size();
        for (std::size_t i = 0; i < bone_count; ++i) {
            const Model::Bone &bone = model.bones[i];
            const Matrix inverse_bind = inverse(places[i]);
            append(inverse_bind.data(), sizeof(float) * 16u);
            nodes += ",{\"name\":" + json_string(bone.name.empty() ? "bone " + std::to_string(i) : bone.name) +
                     ",\"translation\":[" + number(bone.move[0]) + "," + number(bone.move[1]) + "," + number(bone.move[2]) + "]";
            float q[4] = {bone.turn[0], bone.turn[1], bone.turn[2], bone.turn[3]};
            float length = std::sqrt(q[0] * q[0] + q[1] * q[1] + q[2] * q[2] + q[3] * q[3]);
            if (length <= 0.f) q[3] = length = 1.f;
            nodes += ",\"rotation\":[" + number(q[0] / length) + "," + number(q[1] / length) + "," + number(q[2] / length) + "," +
                     number(q[3] / length) + "]";
            nodes += ",\"scale\":[" + number(bone.scale[0]) + "," + number(bone.scale[1]) + "," + number(bone.scale[2]) + "]";
            if (!children[i].empty()) {
                nodes += ",\"children\":[";
                for (std::size_t c = 0; c < children[i].size(); ++c) nodes += (c != 0u ? "," : "") + std::to_string(1u + children[i][c]);
                nodes += "]";
            }
            nodes += "}";
        }
        const int inverse_binds = add_accessor(add_view(offset, bin.size() - offset, 0), 5126, bone_count, "MAT4", "");
        skins = "\"skins\":[{\"name\":\"skeleton\",\"inverseBindMatrices\":" + std::to_string(inverse_binds) + ",\"joints\":[" +
                joint_list + "]}],";
        for (const Animation &animation : model.animations) {
            std::string channels, samplers;
            int sampler_count = 0;
            for (const Animation::Channel &channel : animation.channels) {
                if (channel.bone < 0 || static_cast<std::size_t>(channel.bone) >= bone_count || channel.frames.empty()) continue;
                std::size_t at = bin.size();
                float last = 0.f;
                for (const float frame : channel.frames) {
                    const float t = std::max(0.f, (frame - animation.first) / animation.rate);
                    last = std::max(last, t);
                    append(&t, 4u);
                }
                const int input = add_accessor(add_view(at, bin.size() - at, 0), 5126, channel.frames.size(), "SCALAR",
                                               ",\"min\":[0],\"max\":[" + number(last) + "]");
                at = bin.size();
                const int components = channel.kind == 1 ? 4 : 3;
                float previous[4] = {0.f, 0.f, 0.f, 1.f};
                for (const auto &value : channel.values) {
                    float out[4] = {value[0], value[1], value[2], value[3]};
                    if (channel.kind == 1) {
                        float length = std::sqrt(out[0] * out[0] + out[1] * out[1] + out[2] * out[2] + out[3] * out[3]);
                        if (length <= 0.f) out[3] = length = 1.f;
                        const float side = out[0] * previous[0] + out[1] * previous[1] + out[2] * previous[2] + out[3] * previous[3];
                        for (int c = 0; c < 4; ++c) out[c] = out[c] / length * (side < 0.f ? -1.f : 1.f), previous[c] = out[c];
                    }
                    append(out, sizeof(float) * components);
                }
                const int output = add_accessor(add_view(at, bin.size() - at, 0), 5126, channel.values.size(),
                                                components == 4 ? "VEC4" : "VEC3", "");
                if (!samplers.empty()) samplers += ",", channels += ",";
                samplers += "{\"input\":" + std::to_string(input) + ",\"output\":" + std::to_string(output) +
                            ",\"interpolation\":\"" + (channel.linear ? "LINEAR" : "STEP") + "\"}";
                static const char *kPaths[] = {"translation", "rotation", "scale"};
                channels += "{\"sampler\":" + std::to_string(sampler_count++) + ",\"target\":{\"node\":" +
                            std::to_string(1 + channel.bone) + ",\"path\":\"" + kPaths[channel.kind] + "\"}}";
            }
            if (channels.empty()) continue;
            if (!animations.empty()) animations += ",";
            animations += "{\"name\":" + json_string(animation.name) + ",\"channels\":[" + channels + "],\"samplers\":[" + samplers + "]}";
        }
    }

    std::string json = "{\"asset\":{\"version\":\"2.0\",\"generator\":\"Spooky Cerberus model viewer\"},\"scene\":0,"
                       "\"scenes\":[{\"nodes\":[" + scene_nodes + "]}],\"nodes\":[" + nodes + "],"
                       "\"meshes\":[{\"name\":" + json_string(model.name) + ",\"primitives\":[" + primitives + "]}],"
                       "\"materials\":[" + materials + "]," + skins +
                       (animations.empty() ? std::string() : "\"animations\":[" + animations + "],");
    if (image_count > 0)
        json += "\"images\":[" + images + "],\"textures\":[" + textures + "],\"samplers\":[{\"magFilter\":9728,"
                "\"minFilter\":9728,\"wrapS\":10497,\"wrapT\":10497}],";
    json += "\"accessors\":[" + accessors + "],\"bufferViews\":[" + views + "],\"buffers\":[{\"byteLength\":" +
            std::to_string(bin.size()) + "}]}";
    while (json.size() % 4u != 0u) json += ' ';

    std::vector<std::uint8_t> glb;
    const auto put32 = [&](std::uint32_t value) {
        for (int shift = 0; shift < 32; shift += 8) glb.push_back(static_cast<std::uint8_t>(value >> shift));
    };
    put32(0x46546C67u);  // "glTF"
    put32(2u);
    put32(static_cast<std::uint32_t>(12u + 8u + json.size() + 8u + bin.size()));
    put32(static_cast<std::uint32_t>(json.size()));
    put32(0x4E4F534Au);  // "JSON"
    glb.insert(glb.end(), json.begin(), json.end());
    put32(static_cast<std::uint32_t>(bin.size()));
    put32(0x004E4942u);  // "BIN"
    glb.insert(glb.end(), bin.begin(), bin.end());

    std::error_code error;
    std::filesystem::create_directories(file.parent_path(), error);
    std::ofstream out(file, std::ios::binary);
    out.write(reinterpret_cast<const char *>(glb.data()), static_cast<std::streamsize>(glb.size()));
    if (!out) return "Cannot write " + file.string() + ".";
    return {};
}

}  // namespace spookycerberus
