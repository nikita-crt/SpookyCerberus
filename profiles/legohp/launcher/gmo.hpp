#pragma once
// Rengoku II's models: Sony's GMO format (docs/formats/rengoku2.md).
//
// After the 16-byte "OMG.00.1PSP" header come blocks: u16 kind, u16 header
// size (where its children or data start), u32 size; named ones (kind below
// 0x8000) have their name at +0x10 in the header. The file (0x02) holds a model
// (0x03), which holds bones (0x04), parts (0x05: meshes 0x06 and vertex arrays
// 0x07), materials (0x08, with layers 0x09), textures (0x0A) and motions
// (0x0B, with curves 0x0C). Kinds from 0x8000 up are commands with arguments,
// and refer to blocks as (kind << 16 | 0x1000 | index):
//   bone:   8041 parent, 8044 the bones it blends and 8045 their offset
//           matrices, 8048 move, 804B turn (quaternion x, y, z, w), 804C scale,
//           804E the part it draws
//   model:  8015 how vertices are packed: flags 0x180 position (centre x, y, z,
//           size x, y, z), flags 3 texture coordinates (offset u, v, scale u, v)
//   mesh:   8061 material, 8062 which of the drawing bone's blend bones its
//           weights are for, 8066 draw: arrays, primitive (3 triangles, 4 strip;
//           +0x100: no indices, a first vertex instead), count, how many, indices
//   arrays: u32 vertex format (the PSP GE's; its top byte is the vertex size),
//           u32 count, u32 morphs, u32, then the vertices
//   layer:  8091 texture;  texture: 8012 file name, 8013 the GIM itself
//   motion: 80B1 first and last frame, 80B3 animate (bone, 0x48 move / 0x4B
//           turn / 0x4C scale, 0, curve); curve: u32 kind (0 one value,
//           1 linear, 4 spherical), u32 values per key, u32 keys, u32, then at
//           +0x2C (from the block) each key: frame, values

#include "media.hpp"

#include <array>
#include <cstdint>
#include <functional>
#include <optional>
#include <string>
#include <vector>

namespace spookycerberus {

struct Animation {
    struct Channel {
        int bone = -1;
        int kind = 0;  // 0 move, 1 turn, 2 scale
        bool linear = true;
        std::vector<float> frames;
        std::vector<std::array<float, 4>> values;
    };
    std::string name;
    float first = 0.f, last = 0.f;  // frames
    float rate = 30.f;              // frames per second
    std::vector<Channel> channels;
    [[nodiscard]] float seconds() const { return (last - first) / rate; }
};

struct Model {
    struct Vertex {
        float x, y, z, u, v;
        std::uint32_t colour;  // RGBA, R in the low byte
    };
    struct Batch {
        std::vector<std::uint32_t> triangles;  // three vertices each
        int texture = -1;                      // into textures
        int group = 0;                         // levels: 0 the place, 1 its shadow
    };
    struct Bone {
        std::string name;
        int parent = -1;
        float move[3]{};
        float turn[4]{0.f, 0.f, 0.f, 1.f};  // x, y, z, w
        float scale[3]{1.f, 1.f, 1.f};
    };
    // A vertex follows bone `bone` (none: -1), as `offset` (4x4, columns first) and then the bone place it.
    struct Bind {
        int bone = -1;
        std::array<float, 16> offset{1, 0, 0, 0, 0, 1, 0, 0, 0, 0, 1, 0, 0, 0, 0, 1};
    };
    struct Skin {
        std::uint16_t bind[4]{};
        float weight[4]{};
    };
    std::string name;
    std::vector<Vertex> vertices;  // as drawn standing still
    std::vector<Batch> batches;
    std::vector<Image> textures;   // one per texture block; empty: not found
    std::vector<std::string> texture_names;
    std::vector<std::string> missing;
    float min[3]{}, max[3]{};
    std::vector<Bone> bones;
    std::vector<Bind> binds;
    std::vector<Skin> skin;                 // per vertex
    std::vector<std::array<float, 3>> raw;  // per vertex, before the bones
    bool skinned = false;                   // some vertex blends several bones
    std::vector<Animation> animations;
};

// A texture by its name ("map_wall02.tm2" asks for "map_wall02") and its place among the model's textures.
using TextureLookup = std::function<std::optional<Image>(const std::string &name, std::size_t index)>;

std::optional<Model> decode_gmo(const std::uint8_t *data, std::size_t size, const TextureLookup &lookup, std::string &error);
// The name of the model in a GMO ("" when it has none or it is not one).
std::string gmo_name(const std::uint8_t *data, std::size_t size);
// Every bone's place at `frame` of `animation` (null: standing still), as 4x4 matrices (columns first).
void pose_bones(const Model &model, const Animation *animation, float frame, std::vector<std::array<float, 16>> &places);
// The vertices with the bones at `places`.
void pose_model(const Model &model, const std::vector<std::array<float, 16>> &places, std::vector<Model::Vertex> &out);

}  // namespace spookycerberus
